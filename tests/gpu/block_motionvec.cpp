// motionvec 블록(spec-09c RT4g-a): 깊이 선행의 모션 벡터 타깃(LitPipeline::depthNormalMotionPrepass 색 1 RG16F)을 CPU 로 셈한 값과 픽셀마다 맞춥니다.
// 크기 256x144, 프레임 1~7 을 모두 읽고(블록이 직접), 찍는 프레임은 2·7(틀은 마지막 찍는 프레임 뒤로 그래프를 돌리지 않음 — 7 이 마지막이어야 함).
//   장면  원근 카메라(세로 시야 60°, near 0.1·far 100, Y 축 돌림 + 옮김)가 바닥(y = 0)·벽(z = 8 — 둘 다 STATIC)과 떠 있는 상자(반 크기 0.6,
//         DYNAMIC, 비스듬한 축 (1, 2, 0.5) 돌림 + 옮김 — 3×4 지난 model 의 모든 칸이 0 아님)를 봅니다.
//   프레임 (머리말 아래 POSES 표)
//           1  처음 — 지난 값 = 이번 값이라 모두 0
//           2  카메라·상자 둘 다 움직임
//           3  상자만(카메라 그대로 → STATIC 픽셀은 정확히 0 에 가까움)
//           4  지터 켬(Halton 1번) + 둘 다 움직임 — 모션은 지터를 빼고 셈(lit_motion.glsl)
//           5  지터 2번 + 카메라만(DYNAMIC 상자가 멈춤 → 지난 model = 이번)
//           6  cutHistory + 카메라 크게 옮김 + 상자 움직임 — 지난 viewProj = 이번이라 카메라 몫은 0, 상자 몫만
//           7  멈춤 + 지터 4번 — 모두 0 에 가까움(지난·이번 지터가 달라도)
//   기준  프레임마다 선행 깊이를 읽어 픽셀 가운데 − 이번 지터(물리 픽셀, FragCoord 행 = 읽은 행)를 지터 없는 이번 카메라로 되돌려 월드 점 P 를 얻고,
//         상자 지역 좌표 안이면 지난 상자 행렬로, 아니면 그대로 옮긴 뒤 지난 카메라(첫 프레임·끊김이면 이번 카메라)로 투영 → 모션 = 지난 픽셀 −
//         이번 픽셀. 깨끗한 픽셀(3×3 이웃이 모두 그려졌고 같은 물체)에서 |GPU − CPU| ≤ 0.01 + 0.002·|CPU| 를 넘는 수가 0. 먼 면(깊이 0)은 모션 정확히 0.
//   뜻    2: STATIC 픽셀 최대 |모션| > 1 px, 3·6: STATIC 픽셀 최대 |모션| < 0.001·상자 픽셀 중 |모션| > 0.5 px 가 300 이상, 7: 모든 픽셀 < 0.001.
//   알려진 빈틈 SEMI(다시 쓸 때만 지난 값을 옮김)는 보지 않음.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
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
        V3 toV3(const vec3& v) { return V3(v.x, v.y, v.z); }

        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, HALF = 0.6f;
        constexpr uint32_t FLOOR_WALL = 2, BOX_FACES = 6, FRAMES = 7, JITTER_FROM = 4, CUT_FRAME = 6;

        /// 프레임 1~7 의 자세: 카메라 (x, y, z, Y 축 각), 상자 (x, y, z, 비스듬한 축 각).
        struct Pose { float cx, cy, cz, yaw, bx, by, bz, angle; };
        constexpr Pose POSES[FRAMES] = {
            { 0.00f, 1.60f, 0.00f, 0.00f, 0.30f, 1.20f, 4.00f, 0.20f },
            { 0.15f, 1.60f, 0.10f, 0.03f, 0.40f, 1.25f, 4.00f, 0.28f },
            { 0.15f, 1.60f, 0.10f, 0.03f, 0.50f, 1.20f, 3.90f, 0.36f },
            { 0.25f, 1.62f, 0.20f, 0.05f, 0.55f, 1.15f, 3.90f, 0.42f },
            { 0.35f, 1.60f, 0.25f, 0.07f, 0.55f, 1.15f, 3.90f, 0.42f },
            { 1.00f, 1.60f, 0.50f, 0.15f, 0.60f, 1.20f, 3.85f, 0.50f },
            { 1.00f, 1.60f, 0.50f, 0.15f, 0.60f, 1.20f, 3.85f, 0.50f },
        };

        class MotionVecBlock final : public GpuTestBlock, public PassRecorder {
        public:
            MotionVecBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                pose(1);
            }
            ~MotionVecBlock() override {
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
                if (W != 256 || H != 144) { YR_LOG("[motionvec] size must be 256x144\n"); return false; }
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[motionvec] RG16_FLOAT is not a color target here\n"); return false; }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::NORMAL_MOTION_PREPASS)) {
                    YR_LOG("[motionvec] LitPipeline::create\n");
                    return false;
                }
                if (!material.create(lit, LitMode::SOLID) || !material.setDoubleSided(true)) { YR_LOG("[motionvec] material\n"); return false; }
                // 바닥·벽(STATIC, 월드 좌표) + 상자 면 여섯(DYNAMIC, 상자 지역 좌표)
                uint32_t q = 0;
                bool ok = addQuad(q++, V3(-30, 0, 0.2f), V3(-30, 0, 40), V3(30, 0, 40), V3(30, 0, 0.2f), V3(0, 1, 0), &places[0], SceneMotion::STATIC)
                    && addQuad(q++, V3(-30, 0, 8), V3(-30, 30, 8), V3(30, 30, 8), V3(30, 0, 8), V3(0, 0, -1), &places[1], SceneMotion::STATIC);
                const float h = HALF;
                ok = ok && addQuad(q++, V3(-h, h, -h), V3(-h, h, h), V3(h, h, h), V3(h, h, -h), V3(0, 1, 0), &boxT, SceneMotion::DYNAMIC)
                    && addQuad(q++, V3(-h, -h, -h), V3(h, -h, -h), V3(h, -h, h), V3(-h, -h, h), V3(0, -1, 0), &boxT, SceneMotion::DYNAMIC)
                    && addQuad(q++, V3(-h, -h, -h), V3(-h, h, -h), V3(h, h, -h), V3(h, -h, -h), V3(0, 0, -1), &boxT, SceneMotion::DYNAMIC)
                    && addQuad(q++, V3(-h, -h, h), V3(h, -h, h), V3(h, h, h), V3(-h, h, h), V3(0, 0, 1), &boxT, SceneMotion::DYNAMIC)
                    && addQuad(q++, V3(-h, -h, -h), V3(-h, -h, h), V3(-h, h, h), V3(-h, h, -h), V3(-1, 0, 0), &boxT, SceneMotion::DYNAMIC)
                    && addQuad(q++, V3(h, -h, -h), V3(h, h, -h), V3(h, h, h), V3(h, -h, h), V3(1, 0, 0), &boxT, SceneMotion::DYNAMIC);
                if (!ok || q != FLOOR_WALL + BOX_FACES) { YR_LOG("[motionvec] meshes\n"); return false; }
                // 선행(색 0 법선·색 1 모션·깊이)
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RG16_FLOAT;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.color[1].copySource = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.copySource = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[motionvec] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = makeUnique<PassGraph>(prepass);
                const ScenePass kind = lit.depthNormalMotionPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &kind, 1)) { YR_LOG("[motionvec] addTarget\n"); return false; }
                for (uint32_t f = 0; f < FRAMES; ++f) {
                    motionCopies[f] = Graphics::createColorCopyTarget(prepass, 1, CopyTargetKind::BUFFER);
                    depthCopies[f] = Graphics::createDepthCopyTarget(prepass, CopyTargetKind::BUFFER);
                    if (!motionCopies[f] || !depthCopies[f]) { YR_LOG("[motionvec] copy targets (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    readers[f * 2] = { this, f, false };
                    readers[f * 2 + 1] = { this, f, true };
                }
                pending = FRAMES * 2;
                // 찍는 패스: 모션 그대로(RG → (x, y, 0, 1))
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
                motionTex = prepass.colorTarget(1);
                const Texture* ts[1] = { &motionTex };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &blitFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                showSet = pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[motionvec] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                target.setPredecessor(0, prepassNode.get());
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (frame >= 1 && frame <= FRAMES) {
                    pose(frame);
                    if (frame == JITTER_FROM) { view.setJitter(true, 8); }
                    if (frame == CUT_FRAME) { view.cutHistory(); }
                    prepassNode->copyColorAfter(1, motionCopies[frame - 1]);
                    prepassNode->copyDepthAfter(depthCopies[frame - 1]);
                }
                if (frame >= 2 && frame <= FRAMES + 1) {
                    Graphics::readback(motionCopies[frame - 2], onReadback, &readers[(frame - 2) * 2]);
                    Graphics::readback(depthCopies[frame - 2], onReadback, &readers[(frame - 2) * 2 + 1]);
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
                    YR_LOG("[motionvec] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                return true;
            }

            bool busy() const override { return pending > 0; }

            bool passed() const override {
                bool ok = true;
                for (uint32_t f = 1; f <= FRAMES; ++f) { ok = checkFrame(f) && ok; }
                YR_LOG("[motionvec] %s\n", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            struct Reader { MotionVecBlock* self; uint32_t frame; bool depth; };

            /// 이번 지터(물리 픽셀) — View3D 의 Halton(2, 3) 과 같음(켠 프레임부터 번호 1, 2, …).
            static V3 jitterAt(uint32_t frame) {
                if (frame < JITTER_FROM) { return V3(); }
                const uint32_t n = frame - JITTER_FROM + 1;
                float hx = 0.0f, fx = 0.5f;
                for (uint32_t k = n; k > 0; k /= 2) { hx += fx * float(k % 2); fx *= 0.5f; }
                float hy = 0.0f, fy = 1.0f / 3.0f;
                for (uint32_t k = n; k > 0; k /= 3) { hy += fy * float(k % 3); fy /= 3.0f; }
                return V3(hx - 0.5f, hy - 0.5f, 0.0f);
            }

            static quat camRot(const Pose& p) { return quat::rotation(vec3(0, 1, 0), p.yaw); }
            static quat boxRot(const Pose& p) { return quat::rotation(vec3(1.0f, 2.0f, 0.5f), p.angle); }

            void pose(uint32_t frame) {
                const Pose& p = POSES[frame - 1];
                cam.setLocalPosition(vec3(p.cx, p.cy, p.cz));
                cam.setLocalRotation(camRot(p));
                boxT.setLocalPosition(vec3(p.bx, p.by, p.bz));
                boxT.setLocalRotation(boxRot(p));
            }

            /// 지터 없는 카메라로 월드 → 픽셀(연속, 읽은 행 — 행 0 = 위). 카메라 뒤면 거짓.
            bool project(const Pose& p, const V3& P, float* px, float* py) const {
                const quat r = camRot(p);
                const V3 d = P - V3(p.cx, p.cy, p.cz);
                const float vx = dot3(d, toV3(r.rotate(vec3(1, 0, 0)))), vy = dot3(d, toV3(r.rotate(vec3(0, 1, 0)))), vz = dot3(d, toV3(r.rotate(vec3(0, 0, 1))));
                if (!(vz > 1e-4f)) { return false; }
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                *px = ((g / aspect) * vx / vz + 1.0f) * 0.5f * float(W);
                *py = (1.0f - g * vy / vz) * 0.5f * float(H);
                return true;
            }

            /// 픽셀(연속, 지터 뺀)·저장 깊이(역 Z) → 월드.
            V3 unproject(const Pose& p, float px, float py, float d) const {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                const float A = -NEAR_Z / (FAR_Z - NEAR_Z), B = NEAR_Z * FAR_Z / (FAR_Z - NEAR_Z);
                const float nx = px * 2.0f / float(W) - 1.0f, ny = 1.0f - py * 2.0f / float(H);
                const float z = B / (d - A);
                const quat r = camRot(p);
                return V3(p.cx, p.cy, p.cz) + toV3(r.rotate(vec3(1, 0, 0))) * (nx * z * aspect / g) + toV3(r.rotate(vec3(0, 1, 0))) * (ny * z / g)
                    + toV3(r.rotate(vec3(0, 0, 1))) * z;
            }

            /// 프레임 f 의 픽셀 i 가 상자면 1, 바닥·벽이면 0, 먼 면이면 −1. local 에 상자 지역 좌표.
            int classify(uint32_t f, size_t i, V3* world, V3* local) const {
                const float d = depth[f - 1][i];
                if (!(d > 0.0f)) { return -1; }
                const Pose& p = POSES[f - 1];
                const V3 J = jitterAt(f);
                const uint32_t x = uint32_t(i % W), y = uint32_t(i / W);
                const V3 P = unproject(p, float(x) + 0.5f - J.x, float(y) + 0.5f - J.y, d);
                const V3 q = toV3(boxRot(p).conjugate().rotate(vec3(P.x - p.bx, P.y - p.by, P.z - p.bz)));
                *world = P;
                *local = q;
                const float m = HALF + 0.01f;
                return std::fabs(q.x) <= m && std::fabs(q.y) <= m && std::fabs(q.z) <= m ? 1 : 0;
            }

            bool checkFrame(uint32_t f) const {
                const Array<float>& mo = motion[f - 1];
                const Array<float>& de = depth[f - 1];
                if (mo.empty() || de.empty()) { YR_LOG("[motionvec] frame %u: readback missing\n", f); return false; }
                const Pose& now = POSES[f - 1];
                const bool fresh = f == 1 || f == CUT_FRAME;
                const Pose& prevCam = fresh ? now : POSES[f - 2];
                const Pose& prevBox = f == 1 ? now : POSES[f - 2];
                const V3 J = jitterAt(f);
                Array<int> cls(size_t(W) * H);
                Array<V3> worlds(size_t(W) * H), locals(size_t(W) * H);
                for (size_t i = 0; i < size_t(W) * H; ++i) { cls[i] = classify(f, i, &worlds[i], &locals[i]); }
                uint32_t clean = 0, bad = 0, skyBad = 0, boxMoving = 0, boxPixels = 0;
                float staticMax = 0.0f, allMax = 0.0f, worst = 0.0f;
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const size_t i = size_t(y) * W + x;
                    const float gx = mo[i * 2], gy = mo[i * 2 + 1];
                    const float gm = std::sqrt(gx * gx + gy * gy);
                    allMax = gm > allMax ? gm : allMax;
                    if (cls[i] < 0) {
                        if (gx != 0.0f || gy != 0.0f) { ++skyBad; }
                        continue;
                    }
                    if (cls[i] == 0) { staticMax = gm > staticMax ? gm : staticMax; }
                    else {
                        ++boxPixels;
                        if (gm > 0.5f) { ++boxMoving; }
                    }
                    bool edge = x == 0 || y == 0 || x + 1 == W || y + 1 == H;
                    for (int dy = -1; dy <= 1 && !edge; ++dy) for (int dx = -1; dx <= 1 && !edge; ++dx) {
                        edge = cls[size_t(int(y) + dy) * W + size_t(int(x) + dx)] != cls[i];
                    }
                    if (edge) { continue; }
                    ++clean;
                    const V3 prevWorld = cls[i] == 1 ? toV3(boxRot(prevBox).rotate(vec3(locals[i].x, locals[i].y, locals[i].z))) + V3(prevBox.bx, prevBox.by, prevBox.bz)
                                                     : worlds[i];
                    float ppx = 0.0f, ppy = 0.0f;
                    if (!project(prevCam, prevWorld, &ppx, &ppy)) { ++bad; continue; }
                    const float wx = ppx - (float(x) + 0.5f - J.x), wy = ppy - (float(y) + 0.5f - J.y);
                    const float tol = 0.01f + 0.002f * std::sqrt(wx * wx + wy * wy);
                    const float err = std::fabs(gx - wx) > std::fabs(gy - wy) ? std::fabs(gx - wx) : std::fabs(gy - wy);
                    worst = err > worst ? err : worst;
                    if (err > tol) {
                        if (bad < 3) { YR_LOG("[motionvec] frame %u pixel (%u, %u) %s: got (%g, %g) want (%g, %g)\n", f, x, y, cls[i] ? "box" : "static", gx, gy, wx, wy); }
                        ++bad;
                    }
                }
                bool meaning = true;
                if (f == 2) { meaning = staticMax > 1.0f; }
                if (f == 3 || f == CUT_FRAME) { meaning = staticMax < 1e-3f && boxMoving >= 300; }
                if (f == FRAMES) { meaning = allMax < 1e-3f; }
                const bool ok = bad == 0 && skyBad == 0 && clean > W * H / 2 && boxPixels > 1000 && meaning;
                YR_LOG("[motionvec] frame %u: clean %u, mismatch %u (worst %.5f px), sky %u, static max %.5f, box %u (moving %u), all max %.5f, meaning %s — %s\n",
                       f, clean, bad, worst, skyBad, staticMax, boxPixels, boxMoving, allMax, meaning ? "ok" : "WRONG", ok ? "ok" : "FAIL");
                return ok;
            }

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            bool addQuad(uint32_t i, const V3& a, const V3& b, const V3& c, const V3& d, const V3& n, Transform3D<>* place, SceneMotion motionKind) {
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
                it.setMotion(motionKind);
                it.setMaterial(&material);
                it.setRepresentativeColor(vec3(1, 1, 1), vec3(0, 0, 0));
                SceneGeometry g; g.mesh = meshes[i]; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(place);
                scene.add(&it);
                return true;
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                const Reader* rd = static_cast<const Reader*>(user);
                MotionVecBlock* self = rd->self;
                --self->pending;
                const TextureFormat want = rd->depth ? TextureFormat::D32_FLOAT : TextureFormat::RG16_FLOAT;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != want) {
                    YR_LOG("[motionvec] frame %u %s readback: result %u format %u\n", rd->frame + 1, rd->depth ? "depth" : "motion", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                if (rd->depth) {
                    Array<float>& out = self->depth[rd->frame];
                    out = Array<float>(size_t(self->W) * self->H);
                    for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&out[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
                }
                else {
                    Array<float>& out = self->motion[rd->frame];
                    out = Array<float>(size_t(self->W) * self->H * 2);
                    for (uint32_t y = 0; y < self->H; ++y) for (uint32_t x = 0; x < self->W; ++x) for (int c = 0; c < 2; ++c) {
                        out[(size_t(y) * self->W + x) * 2 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + c * 2);
                    }
                }
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, pending = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, boxT;
            Transform3D<> places[FLOOR_WALL];
            LitPipeline lit;
            LitMaterial material;
            Mesh meshes[FLOOR_WALL + BOX_FACES];
            RenderItem3D<> items[FLOOR_WALL + BOX_FACES];
            UniquePtr<PassGraph> prepassNode;
            CopyTarget motionCopies[FRAMES], depthCopies[FRAMES];
            Reader readers[FRAMES * 2];
            ShaderModule vert, blitFrag;
            Pipeline show;
            Sampler pointSampler;
            ShaderResourceSet showSet;
            Texture motionTex;
            Array<float> depth[FRAMES], motion[FRAMES];   // 읽은 행 순서
        };
    }

    GpuTestBlock* createMotionVecBlock() { return new MotionVecBlock; }
}
