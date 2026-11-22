// ssr 블록(spec-09c RT4e-a): SSR 노드(ScreenSpaceReflection)의 맞은 자리를 CPU 광선 기준과 맞춥니다. 크기 256x144, 프레임 1·8 을 찍습니다.
//   장면  원근 카메라(눈 (0, 1.6, 0), +Z, 세로 시야 60°, near 0.1·far 100)가 바닥(y = 0 — x < 0 은 거칠기 0, x ≥ 0 은 0.35), 벽(z = 6, 거칠기 0),
//         상자 둘(바닥 위 [-1.5, 0.5]×[0, 0.6]×[3, 4] 거칠기 0.8, 벽에 붙은 [1.5, 3]×[0, 1.2]×[5, 6] 거칠기 0)을 봅니다. 모두 STATIC, 카메라 멈춤.
//   노드  깊이·표면·모션 선행(LitPipeline::depthSurfaceMotionPrepass — 색 0 RGBA16F 표면·색 1 RG16F 모션·D32 깊이) → DepthPyramid(NEAREST) →
//         ScreenSpaceReflection(SURFACE_PREPASS·RG, 기본 손잡이) → 찍는 패스(ssaolit_blit.frag: 결과 그대로). history 는 픽셀 번호 무늬
//         (ssr_fill.frag: ((x + 0.5) / 256, (y + 0.5) / 144, 0.25, 1) — FragCoord 행)라 결과 rgb / a 가 맞은 픽셀의 가운데를 말합니다.
//   기준  CPU 가 픽셀 가운데의 카메라 광선으로 첫 면을 찾고(읽은 행 = FragCoord 행), 바닥이면 반사 광선의 첫 면 Q 를 화면에 투영합니다.
//         맞음 판정에 쓰는 픽셀(깨끗한 픽셀): 둘레 ±2(거친 바닥은 ±4) 픽셀이 모두 같은 바닥이고 그 반사가 모두 같은 면에 맞으며 Q 가 가장자리
//         폭(0.1) + 3 픽셀 안쪽. 매끈한 바닥: a ≥ 0.95 이고 rgb / a 가 Q 의 픽셀에서 2.5 픽셀 안 — 90 % 이상. 거친 바닥(0.35 → 거칠기 섞기
//         0.5): |a − 0.5| ≤ 0.05 이고 4.5 픽셀 안 — 85 % 이상. 상자 1(거칠기 0.8 ≥ 문턱)의 안쪽 픽셀은 모두 정확히 0.
//   판    매끈한 바닥 위 얇은 판(y = 0.05, x ∈ [-4, -3.2]·z ∈ [3.2, 3.8], 거칠기 0 — RT4g 가 M1 을 잡으려고 더함): 판 바로 앞 바닥의 반사 광선이
//         판 아래로 들어가 화면에서는 판 윗면을 뒤에서 지납니다(법선 n·R ≥ 0 — 맞음이 아님). CPU 반사가 판 아랫면에 먼저 닿는 바닥 픽셀
//         (아랫면 픽셀) ≥ 20 이고 그중 GPU 가 a > 0.5 로 판 윗면·바닥 픽셀(광선이 오르며 지나는 면 — n·R > 0)을 가리키는 것이 5 % 이하
//         (ssr_trace.glsl 의 법선 검사 — 빼면 바닥 맞음이 생김, 맞는 셰이더는 0).
//   가장자리 거친 바닥 가운데 ±2 이웃에 깊이가 20 % 넘게 다른 다른 면이 있는 픽셀(반사가 맞고 Q 가 안쪽): |a − 0.5| ≤ 0.1 이 80 % 이상·≥ 30
//         (ssr_resolve.frag 의 깊이 무게 — 빼면 이웃 면의 기록이 섞임, RT4g 가 M4 를 잡으려고 더함).
//   그 밖 프레임 1(기록 없음)과 8(누적 — 멈춘 장면이라 같음)이 0.002 안에서 같음, historyUsed(1 거짓·8 참), traceWidth·traceHeight(128×72),
//         memorySize, setInput 빈 입력(놓기) → 다시 입력, 손잡이 읽기.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "../../src/scene/yr_screen_reflection.h"
#include "subpass_full_vert_yrsh.h"
#include "ssaolit_blit_frag_yrsh.h"
#include "ssr_fill_frag_yrsh.h"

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
        float minf(float a, float b) { return a < b ? a : b; }
        float maxf(float a, float b) { return a > b ? a : b; }

        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, EYE_Y = 1.6f;
        constexpr uint32_t QUADS = 12;
        constexpr float BOX1[6] = { -1.5f, 0.0f, 3.0f, 0.5f, 0.6f, 4.0f }, BOX2[6] = { 1.5f, 0.0f, 5.0f, 3.0f, 1.2f, 6.0f };
        // 면 번호(CPU 광선): 0 없음, 1 매끈한 바닥, 2 거친 바닥, 3 벽, 4 판, 10 + k 상자 1 의 면 k, 20 + k 상자 2 의 면 k(k: 0 −x 1 +x 2 −y 3 +y 4 −z 5 +z)
        constexpr int SMOOTH_FLOOR = 1, ROUGH_FLOOR = 2, WALL = 3, PLATE = 4;
        constexpr float PLATE_Y = 0.05f, PLATE_X0 = -4.0f, PLATE_X1 = -3.2f, PLATE_Z0 = 3.2f, PLATE_Z1 = 3.8f;

        class SsrBlock final : public GpuTestBlock, public PassRecorder {
        public:
            SsrBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~SsrBlock() override {
                view.setScreenSpaceReflection(nullptr);
                if (prepassNode) { view.removeTarget(prepassNode.get()); }
                if (node) { node->setRecorder(nullptr); }
                if (fillNode) { fillNode->setRecorder(nullptr); }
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
                if (W != 256 || H != 144) { YR_LOG("[ssr] size must be 256x144\n"); return false; }
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[ssr] RG16_FLOAT is not a color target here\n"); return false; }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_MOTION_PREPASS)) {
                    YR_LOG("[ssr] LitPipeline::create\n");
                    return false;
                }
                const float roughness[3] = { 0.0f, 0.35f, 0.8f };   // 0 매끈한 바닥·벽·상자 2, 1 거친 바닥, 2 상자 1
                for (uint32_t i = 0; i < 3; ++i) {
                    const float r = roughness[i];
                    if (!materials[i].create(lit, LitMode::SOLID) || !materials[i].setDoubleSided(true) || !materials[i].setRoughness(r)) { YR_LOG("[ssr] material %u\n", i); return false; }
                }
                // 바닥 둘·벽·상자 둘(머리말 "장면")
                uint32_t q = 0;
                bool ok = addQuad(q++, 0, V3(-20, 0, 0.2f), V3(-20, 0, 30), V3(0, 0, 30), V3(0, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, 1, V3(0, 0, 0.2f), V3(0, 0, 30), V3(20, 0, 30), V3(20, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, 0, V3(-20, 0, 6), V3(-20, 20, 6), V3(20, 20, 6), V3(20, 0, 6), V3(0, 0, -1))
                    && addQuad(q++, 0, V3(PLATE_X0, PLATE_Y, PLATE_Z0), V3(PLATE_X0, PLATE_Y, PLATE_Z1), V3(PLATE_X1, PLATE_Y, PLATE_Z1), V3(PLATE_X1, PLATE_Y, PLATE_Z0), V3(0, 1, 0));
                for (int k = 0; k < 2; ++k) {
                    const float* b = k == 0 ? BOX1 : BOX2;
                    const uint32_t m = k == 0 ? 2u : 0u;
                    ok = ok && addQuad(q++, m, V3(b[0], b[4], b[2]), V3(b[0], b[4], b[5]), V3(b[3], b[4], b[5]), V3(b[3], b[4], b[2]), V3(0, 1, 0))
                        && addQuad(q++, m, V3(b[0], b[1], b[2]), V3(b[0], b[4], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[1], b[2]), V3(0, 0, -1))
                        && addQuad(q++, m, V3(b[0], b[1], b[2]), V3(b[0], b[1], b[5]), V3(b[0], b[4], b[5]), V3(b[0], b[4], b[2]), V3(-1, 0, 0))
                        && addQuad(q++, m, V3(b[3], b[1], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[4], b[5]), V3(b[3], b[1], b[5]), V3(1, 0, 0));
                }
                if (!ok || q != QUADS) { YR_LOG("[ssr] meshes %u\n", q); return false; }
                // 선행
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[ssr] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = makeUnique<PassGraph>(prepass);
                const ScenePass kind = lit.depthSurfaceMotionPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &kind, 1)) { YR_LOG("[ssr] addTarget\n"); return false; }
                // 피라미드(NEAREST)
                if (!pyramid.create(DepthPyramidReduce::NEAREST) || !pyramid.setSource(prepass.depthTarget())) {
                    YR_LOG("[ssr] pyramid (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                pyramid.setPredecessor(0, prepassNode.get());
                // history 무늬
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ ssr_fill_frag_yrsh, ssr_fill_frag_yrsh_size };
                fillFrag = vert ? Graphics::createShaderModule(fo) : ShaderModule();
                RenderPassCreationOptions ho;
                ho.width = W;
                ho.height = H;
                ho.color[0].format = TextureFormat::RGBA16_FLOAT;
                ho.color[0].sampledAfter = true;
                RenderPass historyPass = fillFrag ? Graphics::createRenderPass(ho) : RenderPass();
                PipelineCreationOptions fp;
                fp.vertexShader = &vert;
                fp.fragmentShader = &fillFrag;
                fp.cullMode = Culling::NONE;
                fp.targets = historyPass ? historyPass.targetLayout() : fp.targets;
                fill = historyPass ? Graphics::createPipeline(fp) : Pipeline();
                if (!fill) { YR_LOG("[ssr] history fill (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                fillNode = makeUnique<PassGraph>(historyPass, &fillRecorder);
                fillRecorder.pipeline = &fill;
                // SSR: 만들기 → 입력 → 빈 입력(놓기) → 다시 입력
                if (!ssr.create()) { YR_LOG("[ssr] create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                ScreenSpaceReflectionInput in;
                in.pyramid = &pyramid;
                in.surface = prepass.colorTarget(0);
                in.motion = prepass.colorTarget(1);
                in.history = historyPass.colorTarget(0);
                const bool firstOk = ssr.setInput(in);
                const bool releaseOk = ssr.setInput(ScreenSpaceReflectionInput()) && !ssr.output() && ssr.traceWidth() == 0 && ssr.memorySize() == 0;
                const bool againOk = ssr.setInput(in);
                const bool sameOk = ssr.setInput(in);
                const bool knobsOk = ssr.getMaxSteps() == 32 && ssr.getThickness() == 0.1f && ssr.getRoughnessCutoff() == 0.4f && ssr.getRoughnessFade() == 0.1f
                    && ssr.getEdgeFade() == 0.1f && ssr.getTemporalBlend() == 0.1f;
                metaOk = firstOk && releaseOk && againOk && sameOk && knobsOk && ssr.traceWidth() == 128 && ssr.traceHeight() == 72
                    && ssr.memorySize() == uint64_t(128) * 72 * 8 * 3 + uint64_t(W) * H * 8 && ssr.output().width() == W && ssr.output().height() == H;
                YR_LOG("[ssr] setInput first %d release %d again %d same %d knobs %d, trace %ux%u, memory %llu bytes, pyramid %s %u levels\n", firstOk, releaseOk,
                       againOk, sameOk, knobsOk, ssr.traceWidth(), ssr.traceHeight(), (unsigned long long)ssr.memorySize(),
                       pyramid.layout() == DepthPyramidLayout::ATLAS ? "ATLAS" : "MIPS", pyramid.levelCount());
                if (!againOk) { return false; }
                view.setScreenSpaceReflection(&ssr);
                ssr.setPredecessor(0, &pyramid);
                ssr.setPredecessor(1, fillNode.get());
                // 찍는 패스
                ShaderModuleCreationOptions so{ ssaolit_blit_frag_yrsh, ssaolit_blit_frag_yrsh_size };
                showFrag = Graphics::createShaderModule(so);
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &showFrag;
                sp.cullMode = Culling::NONE;
                sp.targets = target.getPass().targetLayout();
                show = showFrag ? Graphics::createPipeline(sp) : Pipeline();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = show ? Graphics::createSampler(sa) : Sampler();
                const Texture* ts[1] = { &ssr.output() };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &showFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                showSet = pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[ssr] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                target.setPredecessor(0, &ssr);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override { frameNow = frame; }

            void record(RenderPass& pass) override {
                if (frameNow < 16) { used[frameNow] = ssr.historyUsed() ? 1 : 0; }
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[ssr] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                Array<float>* out = frame == 1 ? &gpu[0] : (frame == 8 ? &gpu[1] : nullptr);
                if (!out) { return true; }
                out->resize(size_t(W) * H * 4);
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) for (uint32_t c = 0; c < 4; ++c) {
                    (*out)[(size_t(y) * W + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2);
                }
                return true;
            }

            bool passed() const override {
                if (gpu[0].size() != size_t(W) * H * 4 || gpu[1].size() != size_t(W) * H * 4) { YR_LOG("[ssr] frames 1/8 missing\n"); return false; }
                // CPU 기준(머리말 "기준"): 픽셀마다 첫 면·반사의 첫 면·Q 픽셀
                Array<int> primary(size_t(W) * H), reflected(size_t(W) * H);
                Array<float> depthT(size_t(W) * H);   // 첫 면의 뷰 깊이
                Array<float> qx(size_t(W) * H), qy(size_t(W) * H);
                Array<uint8_t> underside(size_t(W) * H);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const size_t i = size_t(y) * W + x;
                    const V3 eye(0.0f, EYE_Y, 0.0f);
                    V3 dir = rayDir(float(x) + 0.5f, float(y) + 0.5f);
                    V3 n;
                    float t = 0.0f;
                    primary[i] = castRay(eye, dir, &t, &n);
                    depthT[i] = t * dir.z;
                    reflected[i] = 0;
                    underside[i] = 0;
                    if (primary[i] != SMOOTH_FLOOR && primary[i] != ROUGH_FLOOR) { continue; }
                    const V3 P = eye + dir * t;
                    const V3 R(dir.x, -dir.y, dir.z);
                    float t2 = 0.0f;
                    V3 n2;
                    const int f = castRay(P + R * 1e-3f, R, &t2, &n2);
                    if (f == PLATE && !(dot3(R, n2) < 0.0f)) { underside[i] = 1; }
                    if (f == 0 || !(dot3(R, n2) < 0.0f)) { continue; }
                    const V3 Q = P + R * (t2 + 1e-3f);
                    if (!(Q.z > NEAR_Z)) { continue; }
                    pixel(Q, &qx[i], &qy[i]);
                    reflected[i] = f;
                }
                uint32_t smoothCount = 0, smoothOk = 0, roughCount = 0, roughOk = 0, boxCount = 0, boxOk = 0;
                float smoothWorst = 0.0f;
                const Array<float>& g = gpu[1];
                const float marginX = 0.1f * float(W) + 3.0f, marginY = 0.1f * float(H) + 3.0f;
                for (int y = 4; y < int(H) - 4; ++y) for (int x = 4; x < int(W) - 4; ++x) {
                    const size_t i = size_t(y) * W + uint32_t(x);
                    const int f = primary[i];
                    if (f >= 10 && f < 16) {   // 상자 1(거칠기 0.8): 둘레 1 픽셀이 모두 상자 1 이면 정확히 0
                        bool inner = true;
                        for (int dy = -1; dy <= 1 && inner; ++dy) for (int dx = -1; dx <= 1 && inner; ++dx) { const int h = primary[size_t(y + dy) * W + uint32_t(x + dx)]; inner = h >= 10 && h < 16; }
                        if (!inner) { continue; }
                        ++boxCount;
                        if (g[i * 4] == 0.0f && g[i * 4 + 1] == 0.0f && g[i * 4 + 2] == 0.0f && g[i * 4 + 3] == 0.0f) { ++boxOk; }
                        continue;
                    }
                    if (f != SMOOTH_FLOOR && f != ROUGH_FLOOR) { continue; }
                    const int reach = f == SMOOTH_FLOOR ? 2 : 4;
                    if (y - reach < 0 || x - reach < 0 || y + reach >= int(H) || x + reach >= int(W)) { continue; }
                    const int rf = reflected[i];
                    if (rf == 0) { continue; }
                    bool clean = qx[i] > marginX && qx[i] < float(W) - marginX && qy[i] > marginY && qy[i] < float(H) - marginY;
                    for (int dy = -reach; dy <= reach && clean; ++dy) for (int dx = -reach; dx <= reach && clean; ++dx) {
                        const size_t j = size_t(y + dy) * W + uint32_t(x + dx);
                        clean = primary[j] == f && reflected[j] == rf;
                    }
                    if (!clean) { continue; }
                    const float a = g[i * 4 + 3];
                    const float ex = (std::floor(qx[i]) + 0.5f) / float(W), ey = (std::floor(qy[i]) + 0.5f) / float(H);
                    const float gx = a > 0.0f ? g[i * 4] / a : -1.0f, gy = a > 0.0f ? g[i * 4 + 1] / a : -1.0f;
                    const float ox = std::fabs(gx - ex) * float(W), oy = std::fabs(gy - ey) * float(H);
                    if (f == SMOOTH_FLOOR) {
                        ++smoothCount;
                        const bool good = a >= 0.95f && ox <= 2.5f && oy <= 2.5f;
                        if (good) { ++smoothOk; smoothWorst = maxf(smoothWorst, maxf(ox, oy)); }
                        else if (smoothCount - smoothOk <= 3) { YR_LOG("[ssr] smooth floor (%d, %d): a %.3f got (%.1f, %.1f) want (%.1f, %.1f)\n", x, y, a, gx * W, gy * H, ex * W, ey * H); }
                    }
                    else {
                        ++roughCount;
                        const bool good = std::fabs(a - 0.5f) <= 0.05f && ox <= 4.5f && oy <= 4.5f;
                        if (good) { ++roughOk; }
                        else if (roughCount - roughOk <= 3) { YR_LOG("[ssr] rough floor (%d, %d): a %.3f got (%.1f, %.1f) want (%.1f, %.1f)\n", x, y, a, gx * W, gy * H, ex * W, ey * H); }
                    }
                }
                // 판(머리말 "판"): 아랫면 픽셀이 판 윗면을 가리키면 안 됨
                uint32_t underCount = 0, plateHits = 0, underWall = 0, underFloor = 0, underOther = 0;
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const size_t i = size_t(y) * W + x;
                    if (!underside[i] || primary[i] != SMOOTH_FLOOR) { continue; }
                    ++underCount;
                    const float a = g[i * 4 + 3];
                    if (!(a > 0.5f)) { continue; }
                    const int hx = int(g[i * 4] / a * float(W)), hy = int(g[i * 4 + 1] / a * float(H));
                    const int hf = hx >= 0 && hy >= 0 && hx < int(W) && hy < int(H) ? primary[size_t(hy) * W + uint32_t(hx)] : -1;
                    if (hf == PLATE) { ++plateHits; }
                    else if (hf == WALL) { ++underWall; }
                    else if (hf == SMOOTH_FLOOR || hf == ROUGH_FLOOR) { ++underFloor; }
                    else { ++underOther; }
                }
                // 가장자리(머리말 "가장자리"): 거친 바닥 옆에 깊이가 크게 다른 면
                uint32_t edgeCount = 0, edgeOk = 0;
                for (int y = 2; y < int(H) - 2; ++y) for (int x = 2; x < int(W) - 2; ++x) {
                    const size_t i = size_t(y) * W + uint32_t(x);
                    if (primary[i] != ROUGH_FLOOR || reflected[i] == 0) { continue; }
                    if (!(qx[i] > marginX && qx[i] < float(W) - marginX && qy[i] > marginY && qy[i] < float(H) - marginY)) { continue; }
                    bool edge = false;
                    for (int dy = -2; dy <= 2 && !edge; ++dy) for (int dx = -2; dx <= 2 && !edge; ++dx) {
                        const size_t j = size_t(y + dy) * W + uint32_t(x + dx);
                        edge = primary[j] != ROUGH_FLOOR && primary[j] != SMOOTH_FLOOR && std::fabs(depthT[j] - depthT[i]) > 0.2f * depthT[i];
                    }
                    if (!edge) { continue; }
                    ++edgeCount;
                    if (std::fabs(g[i * 4 + 3] - 0.5f) <= 0.1f) { ++edgeOk; }
                }
                const bool plateOk = underCount >= 20 && (plateHits + underFloor) * 20 <= underCount;
                const bool edgeGood = edgeCount >= 30 && edgeOk * 10 >= edgeCount * 8;
                YR_LOG("[ssr] plate underside %u px (hits: wall %u floor %u other %u), plate-top hits %u %s; rough edge %u px, a near 0.5 %u %s\n", underCount, underWall, underFloor, underOther, plateHits, plateOk ? "ok" : "FAIL",
                       edgeCount, edgeOk, edgeGood ? "ok" : "FAIL");
                float frameDiff = 0.0f;
                for (size_t i = 0; i < gpu[0].size(); ++i) { frameDiff = maxf(frameDiff, std::fabs(gpu[0][i] - gpu[1][i])); }
                const bool usedOk = used[1] == 0 && used[8] == 1;
                const bool ok = metaOk && usedOk && smoothCount >= 500 && smoothOk * 10 >= smoothCount * 9 && roughCount >= 200 && roughOk * 100 >= roughCount * 85
                    && boxCount >= 100 && boxOk == boxCount && frameDiff <= 0.002f && plateOk && edgeGood;
                YR_LOG("[ssr] smooth floor %u/%u (worst ok %.2f px), rough floor %u/%u, rough box zero %u/%u, frame 1 vs 8 max %.4f, history used 1:%d 8:%d, meta %s\n",
                       smoothOk, smoothCount, smoothWorst, roughOk, roughCount, boxOk, boxCount, frameDiff, used[1], used[8], metaOk ? "ok" : "WRONG");
                return ok;
            }

        private:
            /// history 무늬를 그리는 기록 콜백.
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.count = 3;
                    pass.record(d);
                }
            };

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, frameNow = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam;
            Transform3D<> places[QUADS];
            LitPipeline lit;
            LitMaterial materials[3];
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            UniquePtr<PassGraph> prepassNode, fillNode;
            FillRecorder fillRecorder;
            DepthPyramid pyramid;
            ScreenSpaceReflection ssr;
            ShaderModule vert, fillFrag, showFrag;
            Pipeline fill, show;
            Sampler pointSampler;
            ShaderResourceSet showSet;
            Array<float> gpu[2];
            int used[16] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
            bool metaOk = false;

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            bool addQuad(uint32_t i, uint32_t material, const V3& a, const V3& b, const V3& c, const V3& d, const V3& n) {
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
                it.setMaterial(&materials[material]);
                SceneGeometry g; g.mesh = meshes[i]; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(&places[i]);
                scene.add(&it);
                return true;
            }

            // ---------------------------------------------------------------- CPU 광선(읽은 행 좌표 — 행 0 = 위)

            /// 픽셀 → 카메라 광선 방향(정규화).
            V3 rayDir(float lx, float ly) const {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                const float nx = lx * 2.0f / float(W) - 1.0f, ny = 1.0f - ly * 2.0f / float(H);
                const V3 d(nx * aspect / g, ny / g, 1.0f);
                return d * (1.0f / len3(d));
            }

            /// 월드 → 픽셀(연속).
            void pixel(const V3& p, float* px, float* py) const {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                const float nx = (g / aspect) * p.x / p.z, ny = g * (p.y - EYE_Y) / p.z;
                *px = (nx + 1.0f) * 0.5f * float(W);
                *py = (1.0f - ny) * 0.5f * float(H);
            }

            /// 첫 면 번호(머리말 "기준"의 면 번호, 없으면 0)·거리·면 법선.
            static int castRay(const V3& o, const V3& d, float* tOut, V3* nOut) {
                float best = 1e30f;
                int face = 0;
                V3 bn;
                if (d.y < 0.0f) {   // 바닥 y = 0, z ∈ [0.2, 30], x ∈ [-20, 20]
                    const float t = -o.y / d.y;
                    const V3 p = o + d * t;
                    if (t > 0.0f && t < best && p.z >= 0.2f && p.z <= 30.0f && std::fabs(p.x) <= 20.0f) { best = t; face = p.x < 0.0f ? SMOOTH_FLOOR : ROUGH_FLOOR; bn = V3(0, 1, 0); }
                }
                if (std::fabs(d.y) > 1e-12f) {   // 판 y = PLATE_Y(양면 — 법선은 윗면 +y)
                    const float t = (PLATE_Y - o.y) / d.y;
                    const V3 p = o + d * t;
                    if (t > 0.0f && t < best && p.x >= PLATE_X0 && p.x <= PLATE_X1 && p.z >= PLATE_Z0 && p.z <= PLATE_Z1) { best = t; face = PLATE; bn = V3(0, 1, 0); }
                }
                if (d.z > 0.0f) {   // 벽 z = 6
                    const float t = (6.0f - o.z) / d.z;
                    const V3 p = o + d * t;
                    if (t > 0.0f && t < best && p.y >= 0.0f && p.y <= 20.0f && std::fabs(p.x) <= 20.0f) { best = t; face = WALL; bn = V3(0, 0, -1); }
                }
                for (int k = 0; k < 2; ++k) {
                    const float* b = k == 0 ? BOX1 : BOX2;
                    const float oc[3] = { o.x, o.y, o.z }, dc[3] = { d.x, d.y, d.z };
                    float t0 = 0.0f, t1 = 1e30f;
                    int axis = -1, side = 0;
                    bool hit = true;
                    for (int a = 0; a < 3 && hit; ++a) {
                        if (std::fabs(dc[a]) < 1e-12f) { hit = oc[a] >= b[a] && oc[a] <= b[a + 3]; continue; }
                        float ta = (b[a] - oc[a]) / dc[a], tb = (b[a + 3] - oc[a]) / dc[a];
                        int sa = 0;
                        if (ta > tb) { const float s = ta; ta = tb; tb = s; sa = 1; }
                        if (ta > t0) { t0 = ta; axis = a; side = sa; }
                        t1 = minf(t1, tb);
                        hit = t0 <= t1;
                    }
                    if (hit && axis >= 0 && t0 > 0.0f && t0 < best) {
                        best = t0;
                        face = (k == 0 ? 10 : 20) + axis * 2 + side;
                        const float sgn = side == 0 ? -1.0f : 1.0f;
                        bn = V3(axis == 0 ? sgn : 0.0f, axis == 1 ? sgn : 0.0f, axis == 2 ? sgn : 0.0f);
                    }
                }
                *tOut = best;
                *nOut = bn;
                return face;
            }
        };
    }

    GpuTestBlock* createSsrBlock() { return new SsrBlock; }
}
