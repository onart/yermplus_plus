// ssao 블록(spec-09c RT4d-a): SSAO 노드(AmbientOcclusion)를 CPU 기준과 맞춥니다. 크기 256x144, 프레임 1,5,6,7 을 찍습니다.
//   장면  원근 카메라(눈 (0, 1.6, 0), +Z, 세로 시야 60°, near 0.1·far 100)가 바닥(y = 0), 벽(z = 6), 상자 둘(바닥 위 [-1.5, 0.5]×[0, 0.6]×[3, 4],
//         벽에 붙은 [1.5, 3]×[0, 1.2]×[5, 6])을 봅니다 — 바닥·벽·상자 사이 안쪽 모서리. 모두 STATIC, 카메라 멈춤(모션 0).
//   노드  깊이·법선·모션 선행(LitPipeline::depthNormalMotionPrepass — 색 0 RG16F 법선·색 1 RG16F 모션·D32 깊이) → AmbientOcclusion(입력 셋,
//         OCTAHEDRAL·RG, 반지름 0.5·걸음 4·섞음 0.1) → 찍는 패스(ssao_show.frag: (가림, 가림, 가림, 1)).
//   기준  선행의 깊이·법선을 읽어(프레임 1, 장면이 멈춰 모든 프레임 같음) CPU 가 같은 식(ao_*.frag — GTAO·흐림·시간·업샘플, 읽은 행 = FragCoord 행, 중간
//         RG16F 는 반정밀도로 반올림, 결과는 R8)으로 프레임마다 짓습니다. 프레임 1 = 처음(기록 없음), 5 = 1~5 누적, 6 = cutHistory(기록 없음),
//         7 = 6~7 누적. 픽셀마다 |GPU − CPU| > 3/255 인 수가 0.1 % 이하·평균 차 ≤ 0.5/255 이면 맞음(삼각함수·바닥 내림 경계의 차를 받음).
//   뜻    프레임 5 의 GPU 값: 열린 바닥(상자 발자국에서 0.7 넘게, z < 5.2)의 평균 > 0.95, 벽 앞 바닥 모서리(z > 5.85, 상자 2 에서 0.7 넘게)의 평균 < 0.85.
//   그 밖 historyUsed 순서(1 거짓·5 참·6 거짓·7 참), aoWidth·aoHeight(128×72), memorySize, setInput 빈 입력(놓기) → 다시 입력.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "subpass_full_vert_yrsh.h"
#include "ssao_show_frag_yrsh.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        struct V3 {
            float x = 0, y = 0, z = 0;
            V3() = default;
            V3(float a, float b, float c) : x(a), y(b), z(c) {}
            V3 operator+(const V3& o) const { return V3(x + o.x, y + o.y, z + o.z); }
            V3 operator-(const V3& o) const { return V3(x - o.x, y - o.y, z - o.z); }
            V3 operator*(float s) const { return V3(x * s, y * s, z * s); }
        };
        float dot3(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        V3 cross3(const V3& a, const V3& b) { return V3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
        float len3(const V3& a) { return std::sqrt(dot3(a, a)); }

        /// float → 반정밀도 → float(가장 가까운 짝수로).
        float toHalf(float f) {
            if (!(std::fabs(f) < 65504.0f)) { return f; }
            if (f == 0.0f) { return 0.0f; }
            int e;
            std::frexp(f, &e);             // f = m × 2^e, 0.5 ≤ |m| < 1
            int q = e - 11;                // 가수 11 비트
            if (q < -24) { q = -24; }      // 비정규
            const float step = std::ldexp(1.0f, q);
            return std::nearbyint(f / step) * step;
        }

        float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
        float maxf(float a, float b) { return a > b ? a : b; }
        float minf(float a, float b) { return a < b ? a : b; }

        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, EYE_Y = 1.6f;
        constexpr float RADIUS = 0.5f, BLEND = 0.1f;
        constexpr uint32_t STEPS = 4, QUADS = 10;
        constexpr uint32_t CAPTURES[4] = { 1, 5, 6, 7 };

        class SsaoBlock final : public GpuTestBlock, public PassRecorder {
        public:
            SsaoBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~SsaoBlock() override {
                view.setAmbientOcclusion(nullptr);
                if (prepassNode) { view.removeTarget(prepassNode.get()); }
                if (node) { node->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W != 256 || H != 144) { YR_LOG("[ssao] size must be 256x144\n"); return false; }
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[ssao] RG16_FLOAT is not a color target here\n"); return false; }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::NORMAL_MOTION_PREPASS)) {
                    YR_LOG("[ssao] LitPipeline::create\n");
                    return false;
                }
                if (!material.create(lit, LitMode::SOLID) || !material.setDoubleSided(true)) { YR_LOG("[ssao] material\n"); return false; }
                // 바닥·벽·상자 둘(머리말 "장면")
                const float b1[6] = { -1.5f, 0.0f, 3.0f, 0.5f, 0.6f, 4.0f }, b2[6] = { 1.5f, 0.0f, 5.0f, 3.0f, 1.2f, 6.0f };
                uint32_t q = 0;
                bool ok = addQuad(q++, V3(-20, 0, 0.2f), V3(-20, 0, 30), V3(20, 0, 30), V3(20, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, V3(-20, 0, 6), V3(-20, 20, 6), V3(20, 20, 6), V3(20, 0, 6), V3(0, 0, -1));
                for (const float* b : { b1, b2 }) {
                    ok = ok && addQuad(q++, V3(b[0], b[4], b[2]), V3(b[0], b[4], b[5]), V3(b[3], b[4], b[5]), V3(b[3], b[4], b[2]), V3(0, 1, 0))
                        && addQuad(q++, V3(b[0], b[1], b[2]), V3(b[0], b[4], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[1], b[2]), V3(0, 0, -1))
                        && addQuad(q++, V3(b[0], b[1], b[2]), V3(b[0], b[1], b[5]), V3(b[0], b[4], b[5]), V3(b[0], b[4], b[2]), V3(-1, 0, 0))
                        && addQuad(q++, V3(b[3], b[1], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[4], b[5]), V3(b[3], b[1], b[5]), V3(1, 0, 0));
                }
                if (!ok || q != QUADS) { YR_LOG("[ssao] meshes\n"); return false; }
                // 선행
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RG16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[0].copySource = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[ssao] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = std::make_unique<PassGraph>(prepass);
                const ScenePass kind = lit.depthNormalMotionPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &kind, 1)) { YR_LOG("[ssao] addTarget\n"); return false; }
                normalCopy = Graphics::createColorCopyTarget(prepass, 0, CopyTargetKind::BUFFER);
                depthCopy = Graphics::createDepthCopyTarget(prepass, CopyTargetKind::BUFFER);
                if (!normalCopy || !depthCopy) { YR_LOG("[ssao] copy targets (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                // SSAO: 만들기 → 입력 → 빈 입력(놓기) → 다시 입력
                if (!ao.create()) { YR_LOG("[ssao] create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                AmbientOcclusionInput in;
                in.depth = prepass.depthTarget();
                in.normal = prepass.colorTarget(0);
                in.motion = prepass.colorTarget(1);
                const bool firstOk = ao.setInput(in);
                const bool releaseOk = ao.setInput(AmbientOcclusionInput()) && !ao.output() && ao.aoWidth() == 0 && ao.memorySize() == 0;
                const bool againOk = ao.setInput(in);
                const bool sameOk = ao.setInput(in);
                metaOk = firstOk && releaseOk && againOk && sameOk && ao.aoWidth() == 128 && ao.aoHeight() == 72
                    && ao.memorySize() == uint64_t(128) * 72 * 16 + uint64_t(W) * H && ao.output().width() == W && ao.output().height() == H;
                YR_LOG("[ssao] setInput first %d release %d again %d same %d, ao %ux%u, memory %llu bytes\n", firstOk, releaseOk, againOk, sameOk,
                       ao.aoWidth(), ao.aoHeight(), (unsigned long long)ao.memorySize());
                if (!againOk) { return false; }
                ao.setRadius(RADIUS);
                ao.setStepCount(STEPS);
                ao.setTemporalBlend(BLEND);
                view.setAmbientOcclusion(&ao);
                ao.setPredecessor(0, prepassNode.get());
                // 찍는 패스
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ ssao_show_frag_yrsh, ssao_show_frag_yrsh_size };
                showFrag = vert ? Graphics::createShaderModule(fo) : ShaderModule();
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &showFrag;
                sp.cullMode = Culling::NONE;
                sp.targets = target.getPass().targetLayout();
                show = showFrag ? Graphics::createPipeline(sp) : Pipeline();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = show ? Graphics::createSampler(sa) : Sampler();
                const Texture* ts[1] = { &ao.output() };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &showFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                showSet = pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[ssao] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                target.setPredecessor(0, &ao);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                frameNow = frame;
                if (frame == 6) { view.cutHistory(); }
                if (frame == 1) {
                    prepassNode->copyColorAfter(0, normalCopy);
                    prepassNode->copyDepthAfter(depthCopy);
                    pending = 2;
                }
                else if (frame == 2) {
                    Graphics::readback(normalCopy, onNormal, this);
                    Graphics::readback(depthCopy, onDepth, this);
                }
            }

            void record(RenderPass& pass) override {
                if (frameNow < 16) { used[frameNow] = ao.historyUsed() ? 1 : 0; }
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[ssao] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                for (uint32_t k = 0; k < 4; ++k) {
                    if (CAPTURES[k] != frame) { continue; }
                    gpu[k].resize(size_t(W) * H);
                    const uint8_t* p = static_cast<const uint8_t*>(r.data);
                    for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) { gpu[k][size_t(y) * W + x] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8); }
                }
                return true;
            }

            bool busy() const override { return pending > 0; }

            bool passed() const override {
                if (depth.empty() || normal.empty()) { YR_LOG("[ssao] depth/normal readback missing\n"); return false; }
                SsaoBlock* self = const_cast<SsaoBlock*>(this);
                // CPU: 프레임 1 ~ 7 의 흐림 결과, 시간 누적(머리말 "기준")
                std::vector<float> hist;
                uint32_t bad[4] = {}, captured = 0;
                float worst[4] = {}, mean[4] = {};
                for (uint32_t f = 1; f <= 7; ++f) {
                    std::vector<float> blurred = self->cpuBlur(self->cpuGtao(f - 1));
                    if (f == 1 || f == 6) { hist = blurred; }
                    else {
                        for (size_t i = 0; i < hist.size(); i += 2) {
                            const float c = blurred[i], cz = blurred[i + 1], h = hist[i], hz = hist[i + 1];
                            const bool ok = cz > 0.0f && hz > 0.0f && !(std::fabs(hz - cz) > 0.1f * cz);
                            hist[i] = ok ? toHalf(h * (1.0f - BLEND) + c * BLEND) : c;
                            hist[i + 1] = cz;
                        }
                    }
                    for (uint32_t k = 0; k < 4; ++k) {
                        if (CAPTURES[k] != f) { continue; }
                        if (gpu[k].size() != size_t(W) * H) { continue; }
                        ++captured;
                        const std::vector<float> want = self->cpuUpsample(hist);
                        double sum = 0.0;
                        for (size_t i = 0; i < want.size(); ++i) {
                            const float e = std::fabs(gpu[k][i] - want[i]);
                            sum += e;
                            if (e > worst[k]) { worst[k] = e; }
                            if (e > 3.0f / 255.0f) {
                                if (bad[k] < 3) { YR_LOG("[ssao] frame %u pixel (%zu, %zu): got %g want %g\n", f, i % W, i / W, gpu[k][i], want[i]); }
                                ++bad[k];
                            }
                        }
                        mean[k] = float(sum / double(want.size()));
                    }
                }
                // 뜻(프레임 5)
                double openSum = 0.0, cornerSum = 0.0;
                uint32_t openCount = 0, cornerCount = 0;
                for (uint32_t y = 0; y < H && gpu[1].size() == size_t(W) * H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float d = depth[size_t(y) * W + x];
                        if (d <= 0.0f) { continue; }
                        const V3 p = self->world(float(x) + 0.5f, float(y) + 0.5f, d);
                        const float ny = normal[(size_t(y) * W + x) * 2 + 1];
                        if (!(std::fabs(p.y) < 0.01f) || !(ny > 0.9f)) { continue; }   // 바닥만(팔면체 (0, 1, 0) → (0, 1))
                        const float d1 = rectDistance(p.x, p.z, -1.5f, 3.0f, 0.5f, 4.0f), d2 = rectDistance(p.x, p.z, 1.5f, 5.0f, 3.0f, 6.0f);
                        const float v = gpu[1][size_t(y) * W + x];
                        if (d1 > 0.7f && d2 > 0.7f && p.z < 5.2f) { openSum += v; ++openCount; }
                        if (p.z > 5.85f && d2 > 0.7f) { cornerSum += v; ++cornerCount; }
                    }
                }
                const float openMean = openCount ? float(openSum / openCount) : 0.0f, cornerMean = cornerCount ? float(cornerSum / cornerCount) : 1.0f;
                const bool usedOk = used[1] == 0 && used[5] == 1 && used[6] == 0 && used[7] == 1;
                bool ok = metaOk && usedOk && captured == 4 && openCount > 200 && cornerCount > 50 && openMean > 0.95f && cornerMean < 0.85f;
                for (uint32_t k = 0; k < 4; ++k) {
                    YR_LOG("[ssao] frame %u: over 3/255 %u of %u, max %.4f, mean %.5f\n", CAPTURES[k], bad[k], W * H, worst[k], mean[k]);
                    ok = ok && bad[k] <= W * H / 1000 && mean[k] <= 0.5f / 255.0f;
                }
                YR_LOG("[ssao] open floor %u px mean %.4f, wall corner %u px mean %.4f, history used 1:%d 5:%d 6:%d 7:%d, meta %s\n", openCount, openMean,
                       cornerCount, cornerMean, used[1], used[5], used[6], used[7], metaOk ? "ok" : "WRONG");
                return ok;
            }

        private:
            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, frameNow = 0, pending = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam;
            Transform3D<> places[QUADS];
            LitPipeline lit;
            LitMaterial material;
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            std::unique_ptr<PassGraph> prepassNode;
            CopyTarget normalCopy, depthCopy;
            AmbientOcclusion ao;
            ShaderModule vert, showFrag;
            Pipeline show;
            Sampler pointSampler;
            ShaderResourceSet showSet;
            std::vector<float> depth, normal;   // 읽은 행 순서, 법선은 RG
            std::vector<float> gpu[4];
            int used[16] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
            bool metaOk = false;

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            static float rectDistance(float x, float z, float x0, float z0, float x1, float z1) {
                const float dx = maxf(maxf(x0 - x, 0.0f), x - x1), dz = maxf(maxf(z0 - z, 0.0f), z - z1);
                return std::sqrt(dx * dx + dz * dz);
            }

            bool addQuad(uint32_t i, const V3& a, const V3& b, const V3& c, const V3& d, const V3& n) {
                struct Vtx { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const V3 ps[4] = { a, b, c, d };
                Vtx vtx[4];
                float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
                for (int k = 0; k < 4; ++k) {
                    vtx[k] = { ps[k].x, ps[k].y, ps[k].z, n.x, n.y, n.z, 0, 0, 0, 0, 0, 0 };
                    const float c3[3] = { ps[k].x, ps[k].y, ps[k].z };
                    for (int j = 0; j < 3; ++j) { lo[j] = minf(lo[j], c3[j]); hi[j] = maxf(hi[j], c3[j]); }
                }
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = vtx; mo.vertexCount = 4; mo.vertexStride = sizeof(Vtx);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                meshes[i] = Graphics::createMesh(mo);
                if (!meshes[i]) { return false; }
                RenderItem3D<>& it = items[i];
                it.setLocalAABB(AABB3D(vec4(lo[0] - 0.1f, lo[1] - 0.1f, lo[2] - 0.1f, 0), vec4(hi[0] + 0.1f, hi[1] + 0.1f, hi[2] + 0.1f, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(&material);
                SceneGeometry g; g.mesh = meshes[i]; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(&places[i]);
                scene.add(&it);
                return true;
            }

            static void onNormal(const ReadbackResult& r, void* user) {
                SsaoBlock* self = static_cast<SsaoBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RG16_FLOAT) {
                    YR_LOG("[ssao] normal readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->normal.resize(size_t(self->W) * self->H * 2);
                for (uint32_t y = 0; y < self->H; ++y) for (uint32_t x = 0; x < self->W; ++x) for (int c = 0; c < 2; ++c) {
                    self->normal[(size_t(y) * self->W + x) * 2 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + c * 2);
                }
            }

            static void onDepth(const ReadbackResult& r, void* user) {
                SsaoBlock* self = static_cast<SsaoBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[ssao] depth readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->depth.resize(size_t(self->W) * self->H);
                for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&self->depth[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
            }

            // ---------------------------------------------------------------- CPU 기준(ao_*.frag 와 같은 식, 읽은 행 좌표)

            /// 픽셀 좌표(연속, 읽은 행 — 행 0 = 위)·저장 깊이 → 월드(STANDARD 역 Z 원근, 카메라는 옮김만).
            V3 world(float lx, float ly, float d) const {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                const float A = -NEAR_Z / (FAR_Z - NEAR_Z), B = NEAR_Z * FAR_Z / (FAR_Z - NEAR_Z);
                const float nx = lx * 2.0f / float(W) - 1.0f, ny = 1.0f - ly * 2.0f / float(H);
                const float z = B / (d - A);
                return V3(nx * z * aspect / g, ny * z / g + EYE_Y, z);
            }

            /// 월드 → 픽셀(연속).
            void pixel(const V3& p, float* px, float* py) const {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                const float z = p.z;
                const float nx = (g / aspect) * p.x / z, ny = g * (p.y - EYE_Y) / z;
                *px = (nx + 1.0f) * 0.5f * float(W);
                *py = (1.0f - ny) * 0.5f * float(H);
            }

            float depthAt(int x, int y) const { return depth[size_t(y) * W + uint32_t(x)]; }

            static uint32_t hash(uint32_t x, uint32_t y, uint32_t frame) {
                uint32_t v = x * 1973u + y * 9277u + frame * 26699u;
                v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu; v ^= v >> 16;
                return v;
            }

            /// 반 해상도 (가림, 뷰 깊이) 쌍(ao_gtao.frag).
            std::vector<float> cpuGtao(uint32_t frame) const {
                const int hw = int(W + 1) / 2, hh = int(H + 1) / 2;
                std::vector<float> out(size_t(hw) * hh * 2);
                for (int ty = 0; ty < hh; ++ty) for (int tx = 0; tx < hw; ++tx) {
                    float* o = &out[(size_t(ty) * hw + tx) * 2];
                    const int lpx = tx * 2 + 1 < int(W) ? tx * 2 + 1 : int(W) - 1, lpy = ty * 2 + 1 < int(H) ? ty * 2 + 1 : int(H) - 1;
                    const float d = depthAt(lpx, lpy);
                    if (d <= 0.0f) { o[0] = 1.0f; o[1] = 0.0f; continue; }
                    const float cx = float(lpx) + 0.5f, cy = float(lpy) + 0.5f;
                    const V3 P = world(cx, cy, d);
                    const float viewDepth = P.z;
                    V3 V = world(cx, cy, 1.0f) - P;
                    const float vl = len3(V);
                    V = V * (1.0f / vl);
                    const float* e = &normal[(size_t(lpy) * W + uint32_t(lpx)) * 2];
                    V3 n(e[0], e[1], 1.0f - std::fabs(e[0]) - std::fabs(e[1]));
                    if (n.z < 0.0f) {
                        const float ox = n.x, oy = n.y;
                        n.x = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
                        n.y = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
                    }
                    n = n * (1.0f / len3(n));
                    V3 T = cross3(V, std::fabs(V.y) < 0.9f ? V3(0, 1, 0) : V3(1, 0, 0));
                    T = T * (1.0f / len3(T));
                    float ax, ay, bx, by;
                    pixel(P, &ax, &ay);
                    pixel(P + T * RADIUS, &bx, &by);
                    float rpx = std::sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
                    if (!(rpx >= 1.0f)) { o[0] = toHalf(1.0f); o[1] = toHalf(viewDepth); continue; }
                    rpx = minf(rpx, 128.0f);
                    const uint32_t h = hash(uint32_t(tx), uint32_t(ty), frame);
                    const float sliceNoise = float(h & 0xFFFFu) / 65536.0f, stepNoise = float(h >> 16) / 65536.0f;
                    float visibility = 0.0f;
                    for (int i = 0; i < 2; ++i) {
                        const float phi = (float(i) + sliceNoise) * (PI / 2.0f);
                        const float dx = std::cos(phi), dy = std::sin(phi);
                        const V3 D = world(cx + dx, cy + dy, d) - P;
                        V3 dirV = D - V * dot3(D, V);
                        const float dl = len3(dirV);
                        if (!(dl > 0.0f)) { visibility += 1.0f; continue; }
                        dirV = dirV * (1.0f / dl);
                        const V3 axis = cross3(dirV, V);
                        const V3 np = n - axis * dot3(n, axis);
                        const float npl = len3(np);
                        if (!(npl > 1e-6f)) { continue; }
                        const float cosN = clampf(dot3(np, V) / npl, -1.0f, 1.0f);
                        const float nAng = (dot3(np, dirV) >= 0.0f ? 1.0f : -1.0f) * std::acos(cosN);
                        const float low0 = std::cos(nAng + PI * 0.5f), low1 = std::cos(nAng - PI * 0.5f);
                        float hc0 = low0, hc1 = low1;
                        for (uint32_t j = 0; j < STEPS; ++j) {
                            const float s = 1.0f + (float(j) + stepNoise) / float(STEPS) * (rpx - 1.0f);
                            for (int k = 0; k < 2; ++k) {
                                const float sx = k == 0 ? dx : -dx, sy = k == 0 ? dy : -dy;
                                const int qx = int(std::floor(cx + sx * s)), qy = int(std::floor(cy + sy * s));
                                if (qx < 0 || qy < 0 || qx >= int(W) || qy >= int(H)) { continue; }
                                const float dq = depthAt(qx, qy);
                                if (dq <= 0.0f) { continue; }
                                const V3 Hv = world(float(qx) + 0.5f, float(qy) + 0.5f, dq) - P;
                                const float hl = len3(Hv);
                                if (!(hl > 1e-6f)) { continue; }
                                const float w = clampf((RADIUS - hl) / (0.4f * RADIUS), 0.0f, 1.0f);
                                const float shc = dot3(Hv, V) / hl;
                                if (k == 0) { hc0 = maxf(hc0, low0 + (shc - low0) * w); }
                                else { hc1 = maxf(hc1, low1 + (shc - low1) * w); }
                            }
                        }
                        float h0 = -std::acos(clampf(hc1, -1.0f, 1.0f)), h1 = std::acos(clampf(hc0, -1.0f, 1.0f));
                        h0 = nAng + maxf(h0 - nAng, -PI * 0.5f);
                        h1 = nAng + minf(h1 - nAng, PI * 0.5f);
                        const float sn = std::sin(nAng);
                        const float a0 = (cosN + 2.0f * h0 * sn - std::cos(2.0f * h0 - nAng)) * 0.25f;
                        const float a1 = (cosN + 2.0f * h1 * sn - std::cos(2.0f * h1 - nAng)) * 0.25f;
                        visibility += npl * (a0 + a1);
                    }
                    o[0] = toHalf(visibility / 2.0f);
                    o[1] = toHalf(viewDepth);
                }
                return out;
            }

            /// 5 × 5 깊이 가중 흐림(ao_blur.frag).
            std::vector<float> cpuBlur(const std::vector<float>& in) const {
                const int hw = int(W + 1) / 2, hh = int(H + 1) / 2;
                std::vector<float> out(in.size());
                for (int y = 0; y < hh; ++y) for (int x = 0; x < hw; ++x) {
                    const float* c = &in[(size_t(y) * hw + x) * 2];
                    float* o = &out[(size_t(y) * hw + x) * 2];
                    if (c[1] <= 0.0f) { o[0] = c[0]; o[1] = c[1]; continue; }
                    float sum = 0.0f, wsum = 0.0f;
                    for (int dy = -2; dy <= 2; ++dy) {
                        const int ly = y + dy;
                        if (ly < 0 || ly >= hh) { continue; }
                        for (int dx = -2; dx <= 2; ++dx) {
                            const int lx = x + dx;
                            if (lx < 0 || lx >= hw) { continue; }
                            const float* g = &in[(size_t(ly) * hw + lx) * 2];
                            if (g[1] <= 0.0f) { continue; }
                            const float w = maxf(0.0f, 1.0f - std::fabs(g[1] - c[1]) / (0.05f * c[1]));
                            sum += w * g[0];
                            wsum += w;
                        }
                    }
                    o[0] = toHalf(sum / wsum);
                    o[1] = c[1];
                }
                return out;
            }

            /// 전체 해상도 R8 가림(ao_upsample.frag).
            std::vector<float> cpuUpsample(const std::vector<float>& in) const {
                const int hw = int(W + 1) / 2, hh = int(H + 1) / 2;
                std::vector<float> out(size_t(W) * H);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const float d = depthAt(int(x), int(y));
                    if (d <= 0.0f) { out[size_t(y) * W + x] = 1.0f; continue; }
                    const float z = world(float(x) + 0.5f, float(y) + 0.5f, d).z;
                    const float ux = (float(x) - 1.0f) * 0.5f, uy = (float(y) - 1.0f) * 0.5f;
                    const float bx = std::floor(ux), by = std::floor(uy), fx = ux - bx, fy = uy - by;
                    float sum = 0.0f, total = 0.0f, bestFit = 0.0f, bestBilinear = -1.0f, fitValue = 1.0f, bilinearValue = 1.0f;
                    for (int k = 0; k < 4; ++k) {
                        int qx = int(bx) + (k & 1), qy = int(by) + (k >> 1);
                        qx = qx < 0 ? 0 : (qx > hw - 1 ? hw - 1 : qx);
                        qy = qy < 0 ? 0 : (qy > hh - 1 ? hh - 1 : qy);
                        const float* g = &in[(size_t(qy) * hw + qx) * 2];
                        const float bilinear = ((k & 1) ? fx : 1.0f - fx) * ((k >> 1) ? fy : 1.0f - fy);
                        const float fit = g[1] > 0.0f ? maxf(0.0f, 1.0f - std::fabs(g[1] - z) / (0.05f * z)) : 0.0f;
                        const float w = bilinear * fit;
                        sum += w * g[0];
                        total += w;
                        if (fit > bestFit) { bestFit = fit; fitValue = g[0]; }
                        if (bilinear > bestBilinear) { bestBilinear = bilinear; bilinearValue = g[0]; }
                    }
                    const float v = total > 1e-4f ? sum / total : (bestFit > 0.0f ? fitValue : bilinearValue);
                    out[size_t(y) * W + x] = std::nearbyint(clampf(v, 0.0f, 1.0f) * 255.0f) / 255.0f;
                }
                return out;
            }
        };
    }

    GpuTestBlock* createSsaoBlock() { return new SsaoBlock; }
}
