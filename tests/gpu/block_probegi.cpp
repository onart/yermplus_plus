// probegi 블록(spec-09b RT3b~d): 표면 프로브 GI 의 HW ray query 추적. RAY_QUERY 가 없는 백엔드는 건너뜁니다(setAccel 의 거절은 디버그 알림이라
// 블록에서 부르지 않음).
//   장면  "바닥" F = 평면 z = 0(법선 −Z, 카메라 쪽, 알베도 1), "천장" W = 평면 y = 2(법선 −Y, x ∈ [−20, 20], z ∈ [−20, 0], 알베도 1),
//         가림판 B = 평면 y = −5(x ∈ [−20, 0], z ∈ [−20, 0], 알베도 0). 방향광은 +Y 로 나아가(세기 2) W 의 아랫면을 비추고, B 가 x ≤ 0 쪽 W 에
//         그림자를 드리웁니다(맞은 점의 그림자 광선). 반구 환경광은 위·아래 같은 c = 0.2. 정사영 카메라((0, 0, −5), +Z, 높이 3)는 F 만 봅니다
//         (W·B 는 보기 밖·옆면). F 에는 직접광이 없고(법선 ⟂ 빛) F 자신의 맞은 점 radiance 도 0 이라, F 픽셀의 출력 = F 위 프로브의 E(−Z) / π.
//   기준  CPU 가 F 위 점에서 −Z 반구를 코사인 가중 층별 표본(200²)으로 적분: W 에 맞으면 x > 0 이면 I / π(그림자 없음) 아니면 0, B 에 맞으면 0,
//         빗나가면 c. 표본 점 15 곳(x = ±0.4·±1.2·2.0 쪽 피함, y = −1, 0, 1)에서 3×3 픽셀 평균을 상대 8 % + 0.01 로 비교하고, 그림자 쪽(x < 0)이
//         빛 쪽보다 어두운지 봅니다. 결과는 W 의 기하 법선(기하 풀)·그림자 광선·환경광 빗나감·히스테리시스 수렴·재투영(정지 카메라)을 함께 봅니다.
//   gfx   기하 풀(SceneGeometryAccess::POOL, ComputePass::copyMesh): 3 프레임에 풀을 읽어 메시 셋(추가 차례, 16 바이트 정렬)의 정점·인덱스
//         바이트와 같은지 봅니다.
//   요청  5 프레임에 덧예산 요청 하나(결과는 같은 허용 안). 실패 길은 디버그 알림이라 보지 않습니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_scene.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        constexpr float AMBIENT = 0.2f, LIGHT = 2.0f, PI_F = 3.14159265358979f;
        constexpr float ORTHO_HEIGHT = 3.0f;
        constexpr uint32_t POOL_FRAME = 3, FOCUS_FRAME = 5;

        struct LitVtx { float pos[3]; float normal[3]; float uv[2]; float tangent[4]; };

        class ProbeGIBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~ProbeGIBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (preNode) { view.removeTarget(preNode.get()); }
                if (mainNode) { view.removeTarget(mainNode.get()); }
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64) { YR_LOG("[probegi] size must be at least 64x64\n"); return false; }
                ProbeGIOptions po;
                if (!probe.create(po)) {
                    skipped = true;
                    YR_LOG("[probegi] ProbeGI::create failed (result %u reason %u) — skipped\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return !Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D) || !Graphics::supports(GfxFeature::COMPUTE);
                }
                accel.setGeometryAccess(SceneGeometryAccess::POOL);
                if (!Graphics::supports(GfxFeature::RAY_QUERY)) {
                    skipped = true;
                    YR_LOG("[probegi] no RAY_QUERY — skipped\n");
                    return true;
                }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::PROBES)) {
                    YR_LOG("[probegi] LitPipeline PROBES (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (!buildScene() || !buildPasses(node)) { return false; }
                ProbeGIBudget b;
                b.updateFraction = 1.0f;   // 기본 10 프레임 안에 수렴(0.5^9)
                b.hysteresis = 0.5f;
                if (!probe.setBudget(b)) { YR_LOG("[probegi] setBudget\n"); return false; }
                node.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == POOL_FRAME && accel.geometryPool()) {
                    poolPending = true;
                    Graphics::readback(accel.geometryPool(), 0, 0, onPool, this);
                }
                if (frame == FOCUS_FRAME) {
                    ProbeFocusRequest r;
                    r.shape = ProbeFocusShape::SPHERE;
                    r.a = vec3(0.5f, 0.5f, 0.0f);
                    r.radius = 1.0f;
                    r.frames = 5;
                    r.extraRays = 64 * 16;
                    focusOk = probe.requestFocus(r) && probe.focusCount() == 1;
                }
            }

            bool busy() const override { return poolPending; }
            bool passed() const override { return poolOk; }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push = int32_t(W);   // 왼쪽 절반 = 전체(두 텍스처가 같음)
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[probegi] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                const float aspect = float(W) / float(H);
                const float xs[5] = { -1.2f, -0.4f, 0.4f, 1.2f, 2.0f }, ys[3] = { -1.0f, 0.0f, 1.0f };
                bool ok = true;
                float shadowSum = 0.0f, litSum = 0.0f;
                for (float wy : ys) {
                    for (float wx : xs) {
                        if (std::abs(wx) > 0.5f * ORTHO_HEIGHT * aspect - 0.2f) { continue; }
                        // 월드 → 픽셀(정사영, 카메라 +Z 를 봄, 화면 오른쪽 = +X·위 = +Y)
                        const float u = 0.5f + wx / (ORTHO_HEIGHT * aspect), v = 0.5f - wy / ORTHO_HEIGHT;
                        const uint32_t px = uint32_t(u * float(W)), py = uint32_t(v * float(H));
                        float got = 0.0f;
                        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { got += value(px + dx, py + dy, 1); }
                        got /= 9.0f;
                        const float want = expected(wx, wy);
                        const float tol = 0.01f + 0.08f * want;
                        const bool good = std::abs(got - want) <= tol;
                        YR_LOG("[probegi] frame %u world (%.1f, %.1f) pixel (%u, %u): got %.4f want %.4f (mirrored x %.4f)%s\n", frame, double(wx), double(wy),
                               px, py, double(got), double(want), double(expected(-wx, wy)), good ? "" : "  <-- over");
                        ok = ok && good;
                        (wx < 0 ? shadowSum : litSum) += got;
                    }
                }
                const bool contrast = shadowSum < litSum;
                YR_LOG("[probegi] frame %u: shadow side %.4f < lit side %.4f %s, focus request %s, pool %s\n", frame, double(shadowSum), double(litSum),
                       contrast ? "ok" : "WRONG", focusOk ? "ok" : "WRONG", poolOk ? "ok" : "WRONG");
                return ok && contrast && focusOk && poolOk;
            }

        private:
            /// F 위 점 (x, y, 0) 의 E(−Z) / π(머리말 "기준").
            static float expected(float x, float y) {
                constexpr int M = 200;
                double sum = 0.0;
                for (int i = 0; i < M; ++i) {
                    for (int j = 0; j < M; ++j) {
                        const double u1 = (i + 0.5) / M, u2 = (j + 0.5) / M;
                        const double r = std::sqrt(u1), phi = 2.0 * 3.141592653589793 * u2;
                        const double dx = r * std::cos(phi), dy = r * std::sin(phi), dz = -std::sqrt(1.0 - u1);
                        double L = AMBIENT;
                        if (dy > 0.0) {   // W(y = 2)
                            const double t = (2.0 - y) / dy, hx = x + t * dx, hz = t * dz;
                            if (hx >= -20.0 && hx <= 20.0 && hz >= -20.0 && hz <= 0.0) { L = hx > 0.0 ? LIGHT / 3.141592653589793 : 0.0; }
                        }
                        else if (dy < 0.0) {   // B(y = −5)
                            const double t = (-5.0 - y) / dy, hx = x + t * dx, hz = t * dz;
                            if (hx >= -20.0 && hx <= 0.0 && hz >= -20.0 && hz <= 0.0) { L = 0.0; }
                        }
                        sum += L;
                    }
                }
                return float(sum / (double(M) * M));   // 코사인 가중 표본: E = π × 평균, 출력 = E / π
            }

            static void onPool(const ReadbackResult& r, void* user) {
                auto* self = static_cast<ProbeGIBlock*>(user);
                self->poolPending = false;
                if (r.result != GfxResult::OK || !r.data) {
                    YR_LOG("[probegi] pool readback result %u\n", unsigned(r.result));
                    self->poolOk = false;
                    return;
                }
                const uint8_t* bytes = static_cast<const uint8_t*>(r.data);
                const uint32_t meshBytes = 4 * sizeof(LitVtx), indexOffset = meshBytes, total = indexOffset + 12;
                const uint32_t stride = (total + 15) & ~15u;
                bool ok = r.size >= size_t(stride) * 3;
                for (uint32_t m = 0; ok && m < 3; ++m) {
                    ok = std::memcmp(bytes + m * stride, self->vertices[m], meshBytes) == 0
                        && std::memcmp(bytes + m * stride + indexOffset, self->indices, 12) == 0;
                    if (!ok) { YR_LOG("[probegi] pool mesh %u differs\n", m); }
                }
                YR_LOG("[probegi] geometry pool %zu bytes, meshes %s\n", r.size, ok ? "same" : "DIFFERENT");
                self->poolOk = ok;
            }

            bool buildScene() {
                // F, W, B — 사각형마다 메시 하나(첫 정점 → (b − a) × (c − a) 가 법선)
                const float quads[3][4][3] = {
                    { { -20, -20, 0 }, { 20, -20, 0 }, { -20, 20, 0 }, { 20, 20, 0 } },     // F
                    { { -20, 2, -20 }, { 20, 2, -20 }, { -20, 2, 0 }, { 20, 2, 0 } },       // W
                    { { -20, -5, -20 }, { 0, -5, -20 }, { -20, -5, 0 }, { 0, -5, 0 } },     // B
                };
                const float normals[3][3] = { { 0, 0, -1 }, { 0, -1, 0 }, { 0, 1, 0 } };
                const float albedo[3] = { 1.0f, 1.0f, 0.0f };
                const uint16_t idx[6] = { 0, 2, 1, 1, 2, 3 };
                std::memcpy(indices, idx, sizeof(idx));
                for (uint32_t k = 0; k < 3; ++k) {
                    for (int v = 0; v < 4; ++v) {
                        LitVtx& q = vertices[k][v];
                        std::memcpy(q.pos, quads[k][v], sizeof(q.pos));
                        std::memcpy(q.normal, normals[k], sizeof(q.normal));
                        q.uv[0] = float(v & 1);
                        q.uv[1] = float(v >> 1);
                        q.tangent[0] = q.tangent[1] = q.tangent[2] = q.tangent[3] = 0.0f;
                    }
                    MeshCreationOptions mc;
                    mc.vertices = vertices[k]; mc.vertexCount = 4; mc.vertexStride = sizeof(LitVtx);
                    mc.indices = idx; mc.indexCount = 6; mc.indexSize = 2;
                    meshes[k] = Graphics::createMesh(mc);
                    if (!meshes[k]) { YR_LOG("[probegi] mesh %u\n", k); return false; }
                    mats[k].create(lit, LitMode::SOLID);
                    mats[k].setBaseColor(vec4(albedo[k], albedo[k], albedo[k], 1));
                    mats[k].setDoubleSided(true);
                    float lo[3], hi[3];
                    for (int a = 0; a < 3; ++a) {
                        lo[a] = std::min(quads[k][0][a], quads[k][3][a]) - 0.01f;
                        hi[a] = std::max(quads[k][0][a], quads[k][3][a]) + 0.01f;
                    }
                    items[k].setLocalAABB(AABB3D(vec4(lo[0], lo[1], lo[2], 0), vec4(hi[0], hi[1], hi[2], 0)));
                    items[k].setMaterial(&mats[k]);
                    items[k].setRepresentativeColor(vec3(albedo[k], albedo[k], albedo[k]), vec3(0, 0, 0));
                    SceneGeometry g; g.mesh = meshes[k]; g.count = 6;
                    items[k].setGeometry(g);
                    items[k].source.attachTo(&itemT);
                    scene.add(&items[k]);
                }
                scene.setAmbient(vec3(AMBIENT, AMBIENT, AMBIENT), vec3(AMBIENT, AMBIENT, AMBIENT));
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), -0.5f * PI_F));   // 빛의 +Z(나아가는 쪽) → +Y
                light.setType(LightType::DIRECTIONAL);
                light.setIntensity(LIGHT);
                light.setColor(vec3(1, 1, 1));
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                cam.setLocalPosition(vec3(0, 0, -5.0f));
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setOrthographic(ORTHO_HEIGHT, 0.1f, 100.0f);
                if (!accel.setScene(&scene)) { YR_LOG("[probegi] SceneAccelBuilder::setScene\n"); return false; }
                return true;
            }

            bool buildPasses(PassGraph& node) {
                RenderPassCreationOptions pre;
                pre.width = W;
                pre.height = H;
                pre.color[0].format = TextureFormat::RG16_FLOAT;
                pre.color[0].sampledAfter = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass prePass = Graphics::createRenderPass(pre);
                RenderPassCreationOptions mo;
                mo.width = W;
                mo.height = H;
                mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                mo.color[0].sampledAfter = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prePass;
                RenderPass mainPass = prePass ? Graphics::createRenderPass(mo) : RenderPass();
                if (!mainPass) { YR_LOG("[probegi] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                preNode = std::make_unique<PassGraph>(prePass);
                mainNode = std::make_unique<PassGraph>(mainPass);
                view.setProbeGI(&probe);
                ProbeGIInput in;
                in.depth = prePass.depthTarget();
                in.normal = prePass.colorTarget(0);
                in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                if (!probe.setInput(in) || !probe.setAccel(&accel) || probe.getAccel() != &accel) { YR_LOG("[probegi] setInput / setAccel\n"); return false; }
                const ScenePass preKind = lit.depthNormalPrepass(), mainKind = lit.opaque();
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(mainNode.get(), 0, &mainKind, 1)) {
                    YR_LOG("[probegi] view addTarget\n");
                    return false;
                }
                // 그래프: 씬 → 빌더, 선행 → ProbeGI(빌더 뒤) → 주 → 블록 타깃
                probe.setPredecessor(0, preNode.get());
                probe.setPredecessor(1, &accel);
                mainNode->setPredecessor(1, &probe);   // 키 0 은 보기(addTarget)
                node.setPredecessor(1, mainNode.get());

                ShaderModuleCreationOptions so{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                blitVs = Graphics::createShaderModule(so);
                so = { subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                PipelineCreationOptions bp;
                bp.vertexShader = &blitVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = blitVs && blitFs ? Graphics::createPipeline(bp) : Pipeline();
                const Texture result = mainPass.colorTarget(0);
                const Texture* list[2] = { &result, &result };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[probegi] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            bool skipped = false, poolPending = false, poolOk = true, focusOk = false;
            LitVtx vertices[3][4]{};
            uint16_t indices[6]{};
            Scene3D<> scene;
            View3D view;
            Transform3D<> cam, itemT, lightT;
            RenderItem3D<> items[3];
            SceneLight<> light;
            Mesh meshes[3];
            LitPipeline lit;
            LitMaterial mats[3];
            ProbeGI probe;
            SceneAccelBuilder accel;
            std::unique_ptr<PassGraph> preNode, mainNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createProbeGIBlock() { return new ProbeGIBlock; }
}
