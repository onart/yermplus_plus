// contactshadow 블록(spec-09c RT4f): 접촉 그림자 노드(ContactShadow)의 마스크를 CPU 걷기와 맞춥니다. 크기 256x144, 프레임 2 를 찍습니다.
//   장면  ssao 블록과 같은 카메라(눈 (0, 1.6, 0), +Z, 세로 시야 60°, near 0.1·far 100)·바닥·벽·상자 둘(모두 STATIC, 카메라 멈춤). 빛 다섯(등록 순서):
//           0 방향광 BY_TYPE(X 축 3π/4 — 아래·카메라 쪽으로)      → 채널 0
//           1 점광 ON((−0.5, 1.5, 5), 범위 10, 세기 5)            → 채널 1
//           2 방향광 OFF                                          → 채널 없음
//           3 점광 BY_TYPE((0, 3, 1), 세기 1)                     → 채널 없음(점광)
//           4 스폿 ON((2.25, 2.5, 5.8), 세기 2)                   → 채널 2(빛 고르기 점수: 세기 5 > 2 > 1)
//         채널 3 은 아무 빛도 받지 않아 모두 1.
//   노드  깊이·법선 선행(LitPipeline::depthNormalPrepass — 색 0 RG16F 팔면체·D32 깊이) → ContactShadow(OCTAHEDRAL, 길이 0.5·걸음 16·두께 0.2·
//         띄움 0.01) → 블록 타깃에 마스크 그대로(ssaolit_blit.frag).
//   기준  선행의 깊이·법선을 읽어(프레임 1 — 멈춘 장면) CPU 가 contact_shadow.frag 와 같은 걷기(읽은 행 = FragCoord 행)로 채널 0~2 를 짓습니다.
//         채널마다 GPU 와 다른 픽셀이 그린 픽셀의 0.5 % 이하(0·1 경계의 부동소수 차를 받음), 채널 3·먼 면은 모두 정확히 1. 뜻: 채널 0·1·2 의
//         가림(0) 픽셀이 각각 40·20·10 이상.
//   그 밖 조합 거절(CONTACT_SHADOW + RAY_QUERY·RAY_MASK → 조용히 false·CONTACT_RAY_SHADOW), setInput 빈 입력(놓기) → 다시 입력, memorySize,
//         손잡이·빛 설정 읽기.
//   알려진 빈틈 점광·스폿이 모두 면에서 길이(0.5)보다 멀어 걷기 길이를 빛까지 거리로 자르는 갈래는 보지 않음(돌연변이 C4, 사용자 2026-11-20).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_contact_shadow.h"
#include "subpass_full_vert_yrsh.h"
#include "ssaolit_blit_frag_yrsh.h"

#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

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
        float len3(const V3& a) { return std::sqrt(dot3(a, a)); }

        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, EYE_Y = 1.6f;
        constexpr float LENGTH = 0.5f, THICKNESS = 0.2f, OFFSET = 0.01f;
        constexpr uint32_t STEPS = 16, QUADS = 10, LIGHTS = 5, CAPTURE = 2;

        class ContactShadowBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ContactShadowBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~ContactShadowBlock() override {
                view.setContactShadow(nullptr);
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
                if (W != 256 || H != 144) { YR_LOG("[contactshadow] size must be 256x144\n"); return false; }
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[contactshadow] RG16_FLOAT is not a color target here\n"); return false; }
                // 조합 거절(spec-09c Q9)
                {
                    LitPipeline rq, rm;
                    const bool rqRejected = !rq.create(LitOutput::HDR, LitShadowMode::RAY_QUERY, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, {}, LitScreenSpace::CONTACT_SHADOW)
                        && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT && Graphics::lastReason() == GfxReason::CONTACT_RAY_SHADOW;
                    const bool rmRejected = !rm.create(LitOutput::HDR, LitShadowMode::RAY_MASK, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, {}, LitScreenSpace::CONTACT_SHADOW)
                        && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT && Graphics::lastReason() == GfxReason::CONTACT_RAY_SHADOW;
                    rejectOk = rqRejected && rmRejected && !rq.isCreated() && !rm.isCreated();
                    YR_LOG("[contactshadow] reject RAY_QUERY %d RAY_MASK %d\n", rqRejected, rmRejected);
                }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT)) { YR_LOG("[contactshadow] LitPipeline::create\n"); return false; }
                if (!material.create(lit, LitMode::SOLID) || !material.setDoubleSided(true)) { YR_LOG("[contactshadow] material\n"); return false; }
                // 바닥·벽·상자 둘(ssao 블록과 같음)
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
                if (!ok || q != QUADS) { YR_LOG("[contactshadow] meshes\n"); return false; }
                // 빛 다섯(머리말 "장면")
                const LightType types[LIGHTS] = { LightType::DIRECTIONAL, LightType::POINT, LightType::DIRECTIONAL, LightType::POINT, LightType::SPOT };
                const LightContactShadow modes[LIGHTS] = { LightContactShadow::BY_TYPE, LightContactShadow::ON, LightContactShadow::OFF,
                                                           LightContactShadow::BY_TYPE, LightContactShadow::ON };
                const float intensity[LIGHTS] = { 1.0f, 5.0f, 1.0f, 1.0f, 2.0f };
                const V3 pos[LIGHTS] = { V3(), V3(-0.5f, 1.5f, 5.0f), V3(), V3(0.0f, 3.0f, 1.0f), V3(2.25f, 2.5f, 5.8f) };
                const quat rot[LIGHTS] = { quat::rotation(vec3(1, 0, 0), PI * 0.75f), quat(), quat::rotation(vec3(1, 0, 0), PI / 3.0f), quat(),
                                           quat::rotation(vec3(1, 0, 0), PI * 0.5f) };
                lightOk = true;
                for (uint32_t i = 0; i < LIGHTS; ++i) {
                    lightT[i].setLocalPosition(vec3(pos[i].x, pos[i].y, pos[i].z));
                    lightT[i].setLocalRotation(rot[i]);
                    lights[i].setType(types[i]);
                    lights[i].setIntensity(intensity[i]);
                    lights[i].setRange(10.0f);
                    lightOk = lightOk && lights[i].getContactShadow() == LightContactShadow::BY_TYPE && lights[i].setContactShadow(modes[i])
                        && lights[i].getContactShadow() == modes[i];
                    lights[i].source.attachTo(&lightT[i]);
                    scene.addLight(&lights[i]);
                    const vec3 d = rot[i].rotate(vec3(0, 0, 1));
                    lightDir[i] = V3(d.x, d.y, d.z);
                    lightPos[i] = pos[i];
                }
                // 선행
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RG16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[0].copySource = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[contactshadow] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = makeUnique<PassGraph>(prepass);
                const ScenePass kind = lit.depthNormalPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &kind, 1)) { YR_LOG("[contactshadow] addTarget\n"); return false; }
                normalCopy = Graphics::createColorCopyTarget(prepass, 0, CopyTargetKind::BUFFER);
                depthCopy = Graphics::createDepthCopyTarget(prepass, CopyTargetKind::BUFFER);
                if (!normalCopy || !depthCopy) { YR_LOG("[contactshadow] copy targets (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                // 노드: 만들기 → 입력 → 빈 입력(놓기) → 다시 입력
                if (!contact.create()) { YR_LOG("[contactshadow] create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                ContactShadowInput in;
                in.depth = prepass.depthTarget();
                in.normal = prepass.colorTarget(0);
                const bool firstOk = contact.setInput(in);
                const bool releaseOk = contact.setInput(ContactShadowInput()) && !contact.output() && contact.memorySize() == 0;
                const bool againOk = contact.setInput(in);
                const bool sameOk = contact.setInput(in);
                contact.setLength(LENGTH);
                contact.setStepCount(STEPS);
                contact.setThickness(THICKNESS);
                contact.setNormalOffset(OFFSET);
                metaOk = firstOk && releaseOk && againOk && sameOk && contact.memorySize() == uint64_t(W) * H * 4 && contact.output().width() == W
                    && contact.output().height() == H && contact.getLength() == LENGTH && contact.getStepCount() == STEPS && contact.getThickness() == THICKNESS
                    && contact.getNormalOffset() == OFFSET && lightOk;
                YR_LOG("[contactshadow] setInput first %d release %d again %d same %d, memory %llu bytes, lights %d\n", firstOk, releaseOk, againOk, sameOk,
                       (unsigned long long)contact.memorySize(), lightOk);
                if (!againOk) { return false; }
                view.setContactShadow(&contact);
                contact.setPredecessor(0, prepassNode.get());
                // 찍는 패스: 마스크 그대로
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ ssaolit_blit_frag_yrsh, ssaolit_blit_frag_yrsh_size };
                blitFrag = vert ? Graphics::createShaderModule(fo) : ShaderModule();
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &blitFrag;
                sp.cullMode = Culling::NONE;
                sp.depthStencil.depthTest = false;
                sp.depthStencil.depthWrite = false;
                sp.targets = target.getPass().targetLayout();
                show = blitFrag ? Graphics::createPipeline(sp) : Pipeline();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = show ? Graphics::createSampler(sa) : Sampler();
                const Texture* ts[1] = { &contact.output() };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &blitFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                showSet = pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[contactshadow] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                target.setPredecessor(0, &contact);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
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
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[contactshadow] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                if (frame != CAPTURE) { return true; }
                gpu = Array<float>(size_t(W) * H * 4);
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) for (int c = 0; c < 4; ++c) {
                    gpu[(size_t(y) * W + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2);
                }
                return true;
            }

            bool busy() const override { return pending > 0; }

            bool passed() const override {
                if (depth.empty() || normal.empty() || gpu.empty()) { YR_LOG("[contactshadow] readback missing\n"); return false; }
                // 채널 → 빛(머리말 "장면")
                const uint32_t channelLight[3] = { 0, 1, 4 };
                uint32_t drawn = 0, bad[4] = {}, occluded[3] = {}, skyBad = 0;
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const size_t i = size_t(y) * W + x;
                    const float* g = &gpu[i * 4];
                    const float d = depth[i];
                    if (!(d > 0.0f)) {
                        if (g[0] != 1.0f || g[1] != 1.0f || g[2] != 1.0f || g[3] != 1.0f) { ++skyBad; }
                        continue;
                    }
                    ++drawn;
                    if (g[3] != 1.0f) { ++bad[3]; }
                    const V3 P = world(float(x) + 0.5f, float(y) + 0.5f, d);
                    float nx = normal[i * 2], ny = normal[i * 2 + 1], nz = 1.0f - std::fabs(nx) - std::fabs(ny);
                    if (nz < 0.0f) {
                        const float ox = nx, oy = ny;
                        nx = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
                        ny = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
                    }
                    const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                    const V3 n(nx / nl, ny / nl, nz / nl);
                    for (uint32_t c = 0; c < 3; ++c) {
                        const uint32_t k = channelLight[c];
                        V3 l;
                        float walk = LENGTH;
                        if (k == 0) { l = lightDir[k] * -1.0f; }
                        else {
                            const V3 t = lightPos[k] - P;
                            const float reach = len3(t);
                            l = t * (1.0f / (reach > 1e-6f ? reach : 1e-6f));
                            walk = reach < LENGTH ? reach : LENGTH;
                        }
                        float want = 1.0f;
                        if (dot3(n, l) > 0.0f) {
                            const V3 S = P + n * OFFSET;
                            for (uint32_t j = 1; j <= STEPS; ++j) {
                                const V3 Q = S + l * (walk * float(j) / float(STEPS));
                                if (!(Q.z > 0.0f)) { break; }
                                float px, py;
                                pixel(Q, &px, &py);
                                if (px < 0.0f || py < 0.0f || px >= float(W) || py >= float(H)) { break; }
                                const uint32_t qx = uint32_t(px), qy = uint32_t(py);
                                if (qx == x && qy == y) { continue; }
                                const float sd = depth[size_t(qy) * W + qx];
                                if (!(sd > 0.0f)) { continue; }
                                const float gap = Q.z - world(float(qx) + 0.5f, float(qy) + 0.5f, sd).z;
                                if (gap > 0.0f && gap < THICKNESS) { want = 0.0f; break; }
                            }
                        }
                        if (want == 0.0f) { ++occluded[c]; }
                        if (g[c] != want) {
                            if (bad[c] < 3) { YR_LOG("[contactshadow] channel %u pixel (%u, %u): got %g want %g\n", c, x, y, g[c], want); }
                            ++bad[c];
                        }
                    }
                }
                const uint32_t allowed = drawn / 200;
                const bool ok = drawn > W * H / 2 && bad[0] <= allowed && bad[1] <= allowed && bad[2] <= allowed && bad[3] == 0 && skyBad == 0
                    && occluded[0] >= 40 && occluded[1] >= 20 && occluded[2] >= 10 && metaOk && rejectOk;
                YR_LOG("[contactshadow] drawn %u, mismatch ch0 %u ch1 %u ch2 %u (allowed %u) ch3 %u sky %u, occluded %u %u %u, meta %s reject %s — %s\n",
                       drawn, bad[0], bad[1], bad[2], allowed, bad[3], skyBad, occluded[0], occluded[1], occluded[2], metaOk ? "ok" : "WRONG",
                       rejectOk ? "ok" : "WRONG", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            /// 픽셀 좌표(연속, 읽은 행 — 행 0 = 위)·저장 깊이 → 월드(STANDARD 역 Z 원근, 카메라는 옮김만 — ssao 블록과 같음).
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
                const float nx = (g / aspect) * p.x / p.z, ny = g * (p.y - EYE_Y) / p.z;
                *px = (nx + 1.0f) * 0.5f * float(W);
                *py = (1.0f - ny) * 0.5f * float(H);
            }

            bool addQuad(uint32_t i, const V3& a, const V3& b, const V3& c, const V3& d, const V3& n) {
                struct Vtx { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const V3 ps[4] = { a, b, c, d };
                Vtx vtx[4];
                float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
                for (int k = 0; k < 4; ++k) {
                    vtx[k] = { ps[k].x, ps[k].y, ps[k].z, n.x, n.y, n.z, 0, 0, 0, 0, 0, 0 };
                    const float c3[3] = { ps[k].x, ps[k].y, ps[k].z };
                    for (int j = 0; j < 3; ++j) {
                        lo[j] = c3[j] < lo[j] ? c3[j] : lo[j];
                        hi[j] = c3[j] > hi[j] ? c3[j] : hi[j];
                    }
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
                it.setRepresentativeColor(vec3(1, 1, 1), vec3(0, 0, 0));
                SceneGeometry g; g.mesh = meshes[i]; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(&places[i]);
                scene.add(&it);
                return true;
            }

            static void onNormal(const ReadbackResult& r, void* user) {
                ContactShadowBlock* self = static_cast<ContactShadowBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RG16_FLOAT) {
                    YR_LOG("[contactshadow] normal readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->normal = Array<float>(size_t(self->W) * self->H * 2);
                for (uint32_t y = 0; y < self->H; ++y) for (uint32_t x = 0; x < self->W; ++x) for (int c = 0; c < 2; ++c) {
                    self->normal[(size_t(y) * self->W + x) * 2 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + c * 2);
                }
            }

            static void onDepth(const ReadbackResult& r, void* user) {
                ContactShadowBlock* self = static_cast<ContactShadowBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[contactshadow] depth readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->depth = Array<float>(size_t(self->W) * self->H);
                for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&self->depth[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, pending = 0;
            bool metaOk = false, rejectOk = false, lightOk = false;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam;
            Transform3D<> places[QUADS];
            Transform3D<> lightT[LIGHTS];
            SceneLight<> lights[LIGHTS];
            V3 lightDir[LIGHTS], lightPos[LIGHTS];
            LitPipeline lit;
            LitMaterial material;
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            UniquePtr<PassGraph> prepassNode;
            CopyTarget normalCopy, depthCopy;
            ContactShadow contact;
            ShaderModule vert, blitFrag;
            Pipeline show;
            Sampler pointSampler;
            ShaderResourceSet showSet;
            Array<float> depth, normal, gpu;   // 읽은 행 순서
        };
    }

    GpuTestBlock* createContactShadowBlock() { return new ContactShadowBlock; }
}
