// reproject 블록(spec-09c RT4g-a): 움직이는 카메라에서 시간 누적 노드 셋(AmbientOcclusion·ScreenSpaceReflection·TemporalAA)의 재투영과
// 크기 바뀜 무효화를 봅니다. 블록 타깃 256x144, 찍는 프레임 6·8.
//   장면  ssr 블록과 같은 바닥 둘(x < 0 거칠기 0, x ≥ 0 거칠기 0.35)·벽(z = 6)·상자 둘(모두 STATIC). 원근 카메라(세로 시야 60°, near 0.1·far 100,
//         옮김만 — 돌리지 않음)가 프레임마다 EYES 표의 자리로 갑니다(−x 로 0.25 씩 — 매끈한 바닥 쪽, 맞은 자리 모션 판 A 5·판 B 4 픽셀).
//   크기  프레임 1~6 은 선행·HDR 이 256x144(판 A), 프레임 7 에 192x108(판 B)로 바꿉니다: 보기 타깃을 B 선행·B HDR 로 갈고 DepthPyramid::setSource·
//         AmbientOcclusion::setInput·ScreenSpaceReflection::setInput·TemporalAA::setSources 를 B 텍스처로 다시 부릅니다(새 조합이라 프레임 7 의
//         모션은 0).
//   노드  깊이·표면·모션 선행(LitPipeline::depthSurfaceMotionPrepass) → DepthPyramid(NEAREST) → ScreenSpaceReflection(기본 손잡이, history =
//         ssr_fill.frag 픽셀 번호 무늬 256x144) · AmbientOcclusion(같은 선행 — 표면 색 0 의 팔면체 xy, 반지름 0.5·걸음 4·섞음 0.1) ·
//         HDR opaque(선행 깊이 shareFrom·LOAD) → TemporalAA. AO 결과는 판마다 찍는 패스(ssao_show.frag)로, SSR 결과는 판 A 는 블록 타깃·판 B 는
//         옮기는 패스(ssaolit_blit.frag)로 읽습니다.
//   AO    프레임 1~8 마다 선행 깊이·표면·모션·AO 결과를 읽어, CPU 가 ao_*.frag 와 같은 사슬(GTAO 잡음 번호 = 프레임 − 1, 흐림, 시간 누적, 업샘플)을
//         되풀이합니다. 시간 누적은 GPU 가 읽은 모션으로 반 텍셀 t 의 대표 픽셀 모션 m 을 얻어 지난 기록을 t + 0.5 + m / 2 에서 쌍선형(가장자리
//         고정)으로 읽고, 화면 밖·깊이 10 % 넘게 다름·기록 없음(프레임 1·7)이면 이번 값만 씁니다(기록은 반정밀도로 반올림). 프레임마다 |GPU − CPU|
//         > 3/255 인 픽셀이 0.2 % 이하·평균 ≤ 0.5/255(ssao 블록과 같은 꼴, 쌍선형 무게의 하드웨어 정밀도 차를 받음).
//   SSR   프레임 6(판 A)·8(판 B)에 매끈한 바닥의 깨끗한 픽셀(ssr 블록과 같은 규칙)에서 결과 rgb / a 가 가리키는 history 자리(= 맞은 픽셀 + 그 픽셀의
//         모션)가 CPU 반사 첫 면 Q 를 지난 카메라로 투영한 자리에서 2.5 픽셀 안 — 90 % 이상(깨끗한 픽셀 ≥ 크기 / 120, 가장 큰 맞은 자리 모션 > 3.5 픽셀 —
//         모션을 빠뜨리면 그만큼 어긋나 잡힙니다).
//   기록  historyUsed: 세 노드 모두 프레임 1 거짓·2~6 참·7 거짓(크기 바뀜)·8 참. 판 B 의 출력 크기 192x108, memorySize 가 판마다 그 크기의 식.
//   알려진 빈틈 SSR 2 단계(시간 누적)의 재투영은 이번 걷기의 3 × 3 최소·최대 자르기에 가려 이 시험이 갈라내지 못함. TAA 의 움직임 재투영은 taa 블록
//         (B 단계)이 봄 — 여기서는 크기 바뀜 플래그만.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_screen_reflection.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "../../src/scene/yr_temporal.h"
#include "subpass_full_vert_yrsh.h"
#include "ssaolit_blit_frag_yrsh.h"
#include "ssao_show_frag_yrsh.h"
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
        V3 cross3(const V3& a, const V3& b) { return V3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
        float len3(const V3& a) { return std::sqrt(dot3(a, a)); }
        float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
        float maxf(float a, float b) { return a > b ? a : b; }
        float minf(float a, float b) { return a < b ? a : b; }

        /// float → 반정밀도 → float(가장 가까운 짝수로).
        float toHalf(float f) {
            if (!(std::fabs(f) < 65504.0f)) { return f; }
            if (f == 0.0f) { return 0.0f; }
            int e;
            std::frexp(f, &e);
            int q = e - 11;
            if (q < -24) { q = -24; }
            const float step = std::ldexp(1.0f, q);
            return std::nearbyint(f / step) * step;
        }

        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f;
        constexpr float RADIUS = 0.5f, BLEND = 0.1f;
        constexpr uint32_t STEPS = 4, QUADS = 11, FRAMES = 8, RESIZE_FRAME = 7, SSR_CHECKS[2] = { 6, 8 };
        constexpr uint32_t SIZES[2][2] = { { 256, 144 }, { 192, 108 } };
        constexpr float BOX1[6] = { -1.5f, 0.0f, 3.0f, 0.5f, 0.6f, 4.0f }, BOX2[6] = { 1.5f, 0.0f, 5.0f, 3.0f, 1.2f, 6.0f };
        constexpr int SMOOTH_FLOOR = 1, ROUGH_FLOOR = 2, WALL = 3;
        /// 프레임 1~8 의 눈 자리(x, y, z).
        constexpr float EYES[FRAMES][3] = { { 0.60f, 1.60f, 0.00f }, { 0.35f, 1.62f, 0.05f }, { 0.10f, 1.64f, 0.10f }, { -0.15f, 1.62f, 0.15f },
                                            { -0.40f, 1.60f, 0.20f }, { -0.65f, 1.58f, 0.25f }, { -0.90f, 1.60f, 0.30f }, { -1.15f, 1.62f, 0.35f } };

        /// 한 프레임의 읽은 값과 그 자리(CPU 가 그 크기·눈으로 셈).
        struct FrameData {
            uint32_t w = 0, h = 0;
            V3 eye;
            Array<float> depth, surface, motion, ao;   // 읽은 행 순서 — surface 4 칸, motion 2 칸, ao 는 찍는 패스의 R
            int pending = 0;
        };

        class ReprojectBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ReprojectBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(EYES[0][0], EYES[0][1], EYES[0][2]));
            }
            ~ReprojectBlock() override {
                view.setAmbientOcclusion(nullptr);
                view.setScreenSpaceReflection(nullptr);
                taa.clearTarget();
                for (uint32_t p = 0; p < 2; ++p) {
                    if (phases[p].attached) {
                        view.removeTarget(phases[p].preNode.get());
                        view.removeTarget(phases[p].hdrNode.get());
                    }
                    if (phases[p].aoShowNode) { phases[p].aoShowNode->setRecorder(nullptr); }
                    if (phases[p].ssrShowNode) { phases[p].ssrShowNode->setRecorder(nullptr); }
                }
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
                if (target.getPass().width() != 256 || target.getPass().height() != 144) { YR_LOG("[reproject] size must be 256x144\n"); return false; }
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[reproject] RG16_FLOAT is not a color target here\n"); return false; }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_MOTION_PREPASS)) {
                    YR_LOG("[reproject] LitPipeline::create\n");
                    return false;
                }
                const float roughness[3] = { 0.0f, 0.35f, 0.8f };
                for (uint32_t i = 0; i < 3; ++i) {
                    if (!materials[i].create(lit, LitMode::SOLID) || !materials[i].setDoubleSided(true) || !materials[i].setRoughness(roughness[i])) { YR_LOG("[reproject] material %u\n", i); return false; }
                }
                uint32_t q = 0;
                bool ok = addQuad(q++, 0, V3(-20, 0, 0.2f), V3(-20, 0, 30), V3(0, 0, 30), V3(0, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, 1, V3(0, 0, 0.2f), V3(0, 0, 30), V3(20, 0, 30), V3(20, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, 0, V3(-20, 0, 6), V3(-20, 20, 6), V3(20, 20, 6), V3(20, 0, 6), V3(0, 0, -1));
                for (int k = 0; k < 2; ++k) {
                    const float* b = k == 0 ? BOX1 : BOX2;
                    const uint32_t m = k == 0 ? 2u : 0u;
                    ok = ok && addQuad(q++, m, V3(b[0], b[4], b[2]), V3(b[0], b[4], b[5]), V3(b[3], b[4], b[5]), V3(b[3], b[4], b[2]), V3(0, 1, 0))
                        && addQuad(q++, m, V3(b[0], b[1], b[2]), V3(b[0], b[4], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[1], b[2]), V3(0, 0, -1))
                        && addQuad(q++, m, V3(b[0], b[1], b[2]), V3(b[0], b[1], b[5]), V3(b[0], b[4], b[5]), V3(b[0], b[4], b[2]), V3(-1, 0, 0))
                        && addQuad(q++, m, V3(b[3], b[1], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[4], b[5]), V3(b[3], b[1], b[5]), V3(1, 0, 0));
                }
                if (!ok || q != QUADS) { YR_LOG("[reproject] meshes %u\n", q); return false; }
                // 찍는 셰이더·샘플러
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions bo{ ssaolit_blit_frag_yrsh, ssaolit_blit_frag_yrsh_size };
                blitFrag = vert ? Graphics::createShaderModule(bo) : ShaderModule();
                ShaderModuleCreationOptions aoo{ ssao_show_frag_yrsh, ssao_show_frag_yrsh_size };
                aoFrag = blitFrag ? Graphics::createShaderModule(aoo) : ShaderModule();
                ShaderModuleCreationOptions fo{ ssr_fill_frag_yrsh, ssr_fill_frag_yrsh_size };
                fillFrag = aoFrag ? Graphics::createShaderModule(fo) : ShaderModule();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = fillFrag ? Graphics::createSampler(sa) : Sampler();
                if (!pointSampler) { YR_LOG("[reproject] shaders (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                // history 무늬(256x144 고정 — SSR 은 지난 픽셀 / 입력 크기로 읽으므로 무늬 값 = 그 uv)
                RenderPassCreationOptions ho;
                ho.width = 256;
                ho.height = 144;
                ho.color[0].format = TextureFormat::RGBA16_FLOAT;
                ho.color[0].sampledAfter = true;
                RenderPass historyPass = Graphics::createRenderPass(ho);
                fill = historyPass ? makePipeline(fillFrag, historyPass) : Pipeline();
                if (!fill) { YR_LOG("[reproject] history fill (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                fillNode = makeUnique<PassGraph>(historyPass, &fillRecorder);
                fillRecorder.pipeline = &fill;
                historyTexture = historyPass.colorTarget(0);
                // 판 A·B 의 패스(B 는 프레임 7 에 붙임)
                for (uint32_t p = 0; p < 2; ++p) {
                    if (!makePhase(p)) { return false; }
                }
                // 노드: 판 A 로 시작
                if (!pyramid.create(DepthPyramidReduce::NEAREST) || !ssr.create() || !ao.create() || !taa.create() || !taa.setView(&view)
                    || !taa.setRenderScale(1.0f)) {
                    YR_LOG("[reproject] node create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                ao.setRadius(RADIUS);
                ao.setStepCount(STEPS);
                ao.setTemporalBlend(BLEND);
                taaNode = makeUnique<PassGraph>(RenderPass());
                if (!taa.setTarget(taaNode.get(), 0)) { YR_LOG("[reproject] TemporalAA::setTarget\n"); return false; }
                if (!attach(0)) { return false; }
                view.setAmbientOcclusion(&ao);
                view.setScreenSpaceReflection(&ssr);
                ssr.setPredecessor(1, fillNode.get());
                // 블록 타깃: 판 A 의 SSR 결과
                showA = makePipeline(blitFrag, target.getPass());
                showSetA = showA ? makeSet(blitFrag, ssr.output()) : ShaderResourceSet();
                if (!showSetA) { YR_LOG("[reproject] block show (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                target.setRecorder(this);
                YR_LOG("[reproject] ready: pyramid %s, phase sizes %ux%u -> %ux%u\n", pyramid.layout() == DepthPyramidLayout::ATLAS ? "ATLAS" : "MIPS",
                       SIZES[0][0], SIZES[0][1], SIZES[1][0], SIZES[1][1]);
                return true;
            }

            void update(uint32_t frame) override {
                frameNow = frame;
                if (frame >= 2 && frame <= FRAMES + 1) {
                    // 지난 프레임 노드의 기록 플래그(그 프레임의 실행 뒤 값)·읽기
                    const uint32_t f = frame - 1;
                    used[f][0] = ao.historyUsed() ? 1 : 0;
                    used[f][1] = ssr.historyUsed() ? 1 : 0;
                    used[f][2] = taa.historyUsed() ? 1 : 0;
                    Phase& ph = phases[f < RESIZE_FRAME ? 0 : 1];
                    Reader* r = &readers[(f - 1) * 4];
                    Graphics::readback(ph.depthCopies[f - 1], onReadback, &r[0]);
                    Graphics::readback(ph.surfaceCopies[f - 1], onReadback, &r[1]);
                    Graphics::readback(ph.motionCopies[f - 1], onReadback, &r[2]);
                    Graphics::readback(ph.aoCopies[f - 1], onReadback, &r[3]);
                    if (f == SSR_CHECKS[1]) { Graphics::readback(ph.ssrCopy, onSsr, this); }
                }
                if (frame > FRAMES) { return; }
                cam.setLocalPosition(vec3(EYES[frame - 1][0], EYES[frame - 1][1], EYES[frame - 1][2]));
                if (frame == RESIZE_FRAME) {
                    detach(0);
                    if (!attach(1)) { resizeOk = false; }
                    metaB = ao.output().width() == SIZES[1][0] && ao.output().height() == SIZES[1][1] && ssr.output().width() == SIZES[1][0]
                        && ssr.output().height() == SIZES[1][1] && ao.memorySize() == uint64_t(96) * 54 * 16 + uint64_t(192) * 108
                        && ssr.memorySize() == uint64_t(96) * 54 * 8 * 3 + uint64_t(192) * 108 * 8;
                    YR_LOG("[reproject] resize to %ux%u: attach %d, sizes/memory %d (ao %llu, ssr %llu)\n", SIZES[1][0], SIZES[1][1], int(resizeOk), int(metaB),
                           (unsigned long long)ao.memorySize(), (unsigned long long)ssr.memorySize());
                }
                Phase& ph = phases[frame < RESIZE_FRAME ? 0 : 1];
                data[frame - 1].w = ph.w;
                data[frame - 1].h = ph.h;
                data[frame - 1].eye = V3(EYES[frame - 1][0], EYES[frame - 1][1], EYES[frame - 1][2]);
                data[frame - 1].pending = 4;
                ph.preNode->copyDepthAfter(ph.depthCopies[frame - 1]);
                ph.preNode->copyColorAfter(0, ph.surfaceCopies[frame - 1]);
                ph.preNode->copyColorAfter(1, ph.motionCopies[frame - 1]);
                ph.aoShowNode->copyColorAfter(0, ph.aoCopies[frame - 1]);
                if (frame == SSR_CHECKS[1]) { ph.ssrShowNode->copyColorAfter(0, ph.ssrCopy); }
            }

            void record(RenderPass& pass) override {
                if (frameNow >= RESIZE_FRAME) { return; }   // 판 B: 블록 타깃은 지운 색(SSR 결과는 판 B 의 옮기는 패스로 읽음)
                DrawItem d;
                d.pipeline = &showA;
                d.sets[0] = &showSetA;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != 256 || r.height != 144 || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[reproject] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                if (frame == SSR_CHECKS[0]) { readRgba16(r, &ssrGpu[0]); }
                return true;
            }

            bool busy() const override {
                for (uint32_t f = 0; f < FRAMES; ++f) { if (data[f].pending > 0) { return true; } }
                return ssrPending;
            }

            bool passed() const override {
                ReprojectBlock* self = const_cast<ReprojectBlock*>(this);
                bool ok = resizeOk && metaB;
                // AO: CPU 사슬(머리말 "AO")
                Array<float> hist;
                for (uint32_t f = 1; f <= FRAMES; ++f) {
                    const FrameData& fd = data[f - 1];
                    if (fd.depth.empty() || fd.surface.empty() || fd.motion.empty() || fd.ao.empty()) { YR_LOG("[reproject] frame %u readback missing\n", f); return false; }
                    Array<float> cur = self->cpuBlur(fd, self->cpuGtao(fd, f - 1));
                    if (f == 1 || f == RESIZE_FRAME) { hist = cur.clone(); }
                    else { hist = self->cpuTemporal(fd, cur, hist); }
                    const Array<float> want = self->cpuUpsample(fd, hist);
                    uint32_t bad = 0;
                    double sum = 0.0;
                    float worst = 0.0f;
                    for (size_t i = 0; i < want.size(); ++i) {
                        const float e = std::fabs(fd.ao[i] - want[i]);
                        sum += e;
                        worst = maxf(worst, e);
                        if (e > 3.0f / 255.0f) {
                            if (bad < 3) { YR_LOG("[reproject] AO frame %u pixel (%zu, %zu): got %g want %g\n", f, i % fd.w, i / fd.w, fd.ao[i], want[i]); }
                            ++bad;
                        }
                    }
                    const float mean = float(sum / double(want.size()));
                    const bool fok = bad * 500 <= uint32_t(want.size()) && mean <= 0.5f / 255.0f;
                    YR_LOG("[reproject] AO frame %u (%ux%u): over 3/255 %u, max %.4f, mean %.5f — %s\n", f, fd.w, fd.h, bad, worst, mean, fok ? "ok" : "FAIL");
                    ok = ok && fok;
                }
                // SSR(머리말 "SSR")
                for (uint32_t k = 0; k < 2; ++k) { ok = checkSsr(SSR_CHECKS[k], ssrGpu[k]) && ok; }
                // 기록 플래그
                bool flags = true;
                for (uint32_t f = 1; f <= FRAMES; ++f) {
                    const int want = f == 1 || f == RESIZE_FRAME ? 0 : 1;
                    for (int n = 0; n < 3; ++n) { flags = flags && used[f][n] == want; }
                }
                YR_LOG("[reproject] history used (ao ssr taa):");
                for (uint32_t f = 1; f <= FRAMES; ++f) { YR_LOG(" %u:%d%d%d", f, used[f][0], used[f][1], used[f][2]); }
                YR_LOG(" — %s; resize %s\n", flags ? "ok" : "WRONG", resizeOk && metaB ? "ok" : "WRONG");
                ok = ok && flags;
                YR_LOG("[reproject] %s\n", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            struct Reader { ReprojectBlock* self; uint32_t frame; int kind; };   // kind 0 깊이 1 표면 2 모션 3 AO
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.count = 3;
                    pass.record(d);
                }
            };
            /// 찍는 패스(텍스처 하나를 픽셀 그대로).
            struct ShowRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                const ShaderResourceSet* set = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.sets[0] = set;
                    d.count = 3;
                    pass.record(d);
                }
            };
            /// 판 하나(크기 하나)의 패스와 복사 대상.
            struct Phase {
                uint32_t w = 0, h = 0;
                bool attached = false;
                RenderPass prepass, hdrPass, aoShowPass, ssrShowPass;
                UniquePtr<PassGraph> preNode, hdrNode, aoShowNode, ssrShowNode;
                Pipeline aoShow, ssrShow;
                ShaderResourceSet aoSet, ssrSet;
                ShowRecorder aoRecorder, ssrRecorder;
                CopyTarget depthCopies[FRAMES], surfaceCopies[FRAMES], motionCopies[FRAMES], aoCopies[FRAMES], ssrCopy;
            };

            Pipeline makePipeline(const ShaderModule& frag, const RenderPass& pass) {
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &frag;
                sp.cullMode = Culling::NONE;
                sp.depthStencil.depthTest = false;
                sp.depthStencil.depthWrite = false;
                sp.targets = pass.targetLayout();
                return Graphics::createPipeline(sp);
            }

            ShaderResourceSet makeSet(const ShaderModule& frag, const Texture& tex) {
                const Texture* ts[1] = { &tex };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &frag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                return Graphics::createShaderResourceSet(s);
            }

            bool makePhase(uint32_t p) {
                Phase& ph = phases[p];
                ph.w = SIZES[p][0];
                ph.h = SIZES[p][1];
                RenderPassCreationOptions po;
                po.width = ph.w;
                po.height = ph.h;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[0].copySource = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.color[1].copySource = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                ph.prepass = Graphics::createRenderPass(po);
                RenderPassCreationOptions fo;
                fo.width = ph.w;
                fo.height = ph.h;
                fo.color[0].format = TextureFormat::RGBA16_FLOAT;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                fo.depth.load = LoadOp::LOAD;
                fo.depth.store = StoreOp::STORE;
                fo.depth.sampledAfter = true;
                fo.depth.shareFrom = ph.prepass;
                ph.hdrPass = ph.prepass ? Graphics::createRenderPass(fo) : RenderPass();
                RenderPassCreationOptions so;
                so.width = ph.w;
                so.height = ph.h;
                so.color[0].format = TextureFormat::RGBA16_FLOAT;
                so.color[0].copySource = true;
                ph.aoShowPass = ph.hdrPass ? Graphics::createRenderPass(so) : RenderPass();
                ph.ssrShowPass = ph.aoShowPass ? Graphics::createRenderPass(so) : RenderPass();
                if (!ph.ssrShowPass) { YR_LOG("[reproject] phase %u passes (result %u reason %u)\n", p, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                ph.preNode = makeUnique<PassGraph>(ph.prepass);
                ph.hdrNode = makeUnique<PassGraph>(ph.hdrPass);
                ph.aoShow = makePipeline(aoFrag, ph.aoShowPass);
                ph.ssrShow = makePipeline(blitFrag, ph.ssrShowPass);
                if (!ph.aoShow || !ph.ssrShow) { YR_LOG("[reproject] phase %u pipelines\n", p); return false; }
                ph.aoRecorder.pipeline = &ph.aoShow;
                ph.aoRecorder.set = &ph.aoSet;
                ph.ssrRecorder.pipeline = &ph.ssrShow;
                ph.ssrRecorder.set = &ph.ssrSet;
                ph.aoShowNode = makeUnique<PassGraph>(ph.aoShowPass, &ph.aoRecorder);
                ph.ssrShowNode = makeUnique<PassGraph>(ph.ssrShowPass, &ph.ssrRecorder);
                for (uint32_t f = 0; f < FRAMES; ++f) {
                    ph.depthCopies[f] = Graphics::createDepthCopyTarget(ph.prepass, CopyTargetKind::BUFFER);
                    ph.surfaceCopies[f] = Graphics::createColorCopyTarget(ph.prepass, 0, CopyTargetKind::BUFFER);
                    ph.motionCopies[f] = Graphics::createColorCopyTarget(ph.prepass, 1, CopyTargetKind::BUFFER);
                    ph.aoCopies[f] = Graphics::createColorCopyTarget(ph.aoShowPass, 0, CopyTargetKind::BUFFER);
                    if (!ph.depthCopies[f] || !ph.surfaceCopies[f] || !ph.motionCopies[f] || !ph.aoCopies[f]) { YR_LOG("[reproject] copy targets (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    readers[f * 4] = { this, f + 1, 0 };
                    readers[f * 4 + 1] = { this, f + 1, 1 };
                    readers[f * 4 + 2] = { this, f + 1, 2 };
                    readers[f * 4 + 3] = { this, f + 1, 3 };
                }
                ph.ssrCopy = Graphics::createColorCopyTarget(ph.ssrShowPass, 0, CopyTargetKind::BUFFER);
                return static_cast<bool>(ph.ssrCopy);
            }

            /// 판 p 를 보기·노드에 붙입니다(입력 다시 주기·찍는 세트·선행).
            bool attach(uint32_t p) {
                Phase& ph = phases[p];
                const ScenePass preKind = lit.depthSurfaceMotionPrepass();
                const ScenePass mainKind = lit.opaque();
                if (!view.addTarget(ph.preNode.get(), 0, &preKind, 1) || !view.addTarget(ph.hdrNode.get(), 0, &mainKind, 1)) { YR_LOG("[reproject] addTarget %u\n", p); return false; }
                ph.attached = true;
                ph.hdrNode->setPredecessor(1, ph.preNode.get());
                if (!pyramid.setSource(ph.prepass.depthTarget())) { YR_LOG("[reproject] pyramid setSource %u\n", p); return false; }
                pyramid.setPredecessor(0, ph.preNode.get());
                ScreenSpaceReflectionInput si;
                si.pyramid = &pyramid;
                si.surface = ph.prepass.colorTarget(0);
                si.motion = ph.prepass.colorTarget(1);
                si.history = historyTexture;
                AmbientOcclusionInput ai;
                ai.depth = ph.prepass.depthTarget();
                ai.normal = ph.prepass.colorTarget(0);
                ai.motion = ph.prepass.colorTarget(1);
                if (!ssr.setInput(si) || !ao.setInput(ai)) { YR_LOG("[reproject] setInput %u (result %u)\n", p, unsigned(Graphics::lastResult())); return false; }
                ssr.setPredecessor(0, &pyramid);
                ao.setPredecessor(0, ph.preNode.get());
                if (!taa.setSources(ph.hdrPass.colorTarget(0), ph.hdrPass.depthTarget(), ph.prepass.colorTarget(1), TemporalAAMotion::RG)) { YR_LOG("[reproject] taa setSources %u\n", p); return false; }
                taaNode->setPredecessor(1, ph.hdrNode.get());
                taaNode->setPredecessor(2, ph.preNode.get());
                ph.aoSet = makeSet(aoFrag, ao.output());
                ph.ssrSet = makeSet(blitFrag, ssr.output());
                if (!ph.aoSet || !ph.ssrSet) { YR_LOG("[reproject] show sets %u\n", p); return false; }
                ph.aoShowNode->setPredecessor(0, &ao);
                ph.ssrShowNode->setPredecessor(0, &ssr);
                node->setPredecessor(0, &ssr);
                node->setPredecessor(1, ph.aoShowNode.get());
                node->setPredecessor(2, ph.ssrShowNode.get());
                node->setPredecessor(3, taaNode.get());
                return true;
            }

            void detach(uint32_t p) {
                Phase& ph = phases[p];
                view.removeTarget(ph.preNode.get());
                view.removeTarget(ph.hdrNode.get());
                ph.attached = false;
            }

            void readRgba16(const ReadbackResult& r, Array<float>* out) const {
                *out = Array<float>(size_t(r.width) * r.height * 4);
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < r.height; ++y) for (uint32_t x = 0; x < r.width; ++x) for (uint32_t c = 0; c < 4; ++c) {
                    (*out)[(size_t(y) * r.width + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2);
                }
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                const Reader* rd = static_cast<const Reader*>(user);
                FrameData& fd = rd->self->data[rd->frame - 1];
                --fd.pending;
                const TextureFormat want = rd->kind == 0 ? TextureFormat::D32_FLOAT : rd->kind == 2 ? TextureFormat::RG16_FLOAT : TextureFormat::RGBA16_FLOAT;
                if (r.result != GfxResult::OK || !r.data || r.width != fd.w || r.height != fd.h || r.format != want) {
                    YR_LOG("[reproject] frame %u kind %d readback: result %u %ux%u format %u\n", rd->frame, rd->kind, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                const size_t n = size_t(fd.w) * fd.h;
                if (rd->kind == 0) {
                    fd.depth = Array<float>(n);
                    for (uint32_t y = 0; y < fd.h; ++y) std::memcpy(&fd.depth[size_t(y) * fd.w], p + size_t(y) * r.rowBytes, size_t(fd.w) * 4);
                }
                else if (rd->kind == 2) {
                    fd.motion = Array<float>(n * 2);
                    for (uint32_t y = 0; y < fd.h; ++y) for (uint32_t x = 0; x < fd.w; ++x) for (int c = 0; c < 2; ++c) {
                        fd.motion[(size_t(y) * fd.w + x) * 2 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + c * 2);
                    }
                }
                else {
                    Array<float> all;
                    rd->self->readRgba16(r, &all);
                    if (rd->kind == 1) { fd.surface = static_cast<Array<float>&&>(all); }
                    else {
                        fd.ao = Array<float>(n);
                        for (size_t i = 0; i < n; ++i) { fd.ao[i] = all[i * 4]; }
                    }
                }
            }

            static void onSsr(const ReadbackResult& r, void* user) {
                ReprojectBlock* self = static_cast<ReprojectBlock*>(user);
                self->ssrPending = false;
                if (r.result != GfxResult::OK || !r.data || r.width != SIZES[1][0] || r.height != SIZES[1][1] || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[reproject] SSR readback: result %u %ux%u format %u\n", unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return;
                }
                self->readRgba16(r, &self->ssrGpu[1]);
            }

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

            // ---------------------------------------------------------------- CPU(읽은 행 좌표 — 행 0 = 위, 카메라는 옮김만)

            /// 픽셀 좌표(연속)·저장 깊이 → 월드.
            static V3 world(const FrameData& fd, float lx, float ly, float d) {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(fd.w) / float(fd.h);
                const float A = -NEAR_Z / (FAR_Z - NEAR_Z), B = NEAR_Z * FAR_Z / (FAR_Z - NEAR_Z);
                const float nx = lx * 2.0f / float(fd.w) - 1.0f, ny = 1.0f - ly * 2.0f / float(fd.h);
                const float z = B / (d - A);
                return V3(nx * z * aspect / g, ny * z / g, z) + fd.eye;
            }

            /// 월드 → 픽셀(연속), 눈 eye·크기 w×h.
            static void pixel(const V3& eye, uint32_t w, uint32_t h, const V3& p, float* px, float* py) {
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(w) / float(h);
                const V3 v = p - eye;
                const float nx = (g / aspect) * v.x / v.z, ny = g * v.y / v.z;
                *px = (nx + 1.0f) * 0.5f * float(w);
                *py = (1.0f - ny) * 0.5f * float(h);
            }

            static float depthAt(const FrameData& fd, int x, int y) { return fd.depth[size_t(y) * fd.w + uint32_t(x)]; }

            static uint32_t hash(uint32_t x, uint32_t y, uint32_t frame) {
                uint32_t v = x * 1973u + y * 9277u + frame * 26699u;
                v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu; v ^= v >> 16;
                return v;
            }

            /// 반 해상도 (가림, 뷰 깊이) 쌍(ao_gtao.frag — ssao 블록과 같은 식).
            static Array<float> cpuGtao(const FrameData& fd, uint32_t frame) {
                const int W = int(fd.w), H = int(fd.h), hw = (W + 1) / 2, hh = (H + 1) / 2;
                Array<float> out(size_t(hw) * hh * 2);
                for (int ty = 0; ty < hh; ++ty) for (int tx = 0; tx < hw; ++tx) {
                    float* o = &out[(size_t(ty) * hw + tx) * 2];
                    const int lpx = tx * 2 + 1 < W ? tx * 2 + 1 : W - 1, lpy = ty * 2 + 1 < H ? ty * 2 + 1 : H - 1;
                    const float d = depthAt(fd, lpx, lpy);
                    if (d <= 0.0f) { o[0] = 1.0f; o[1] = 0.0f; continue; }
                    const float cx = float(lpx) + 0.5f, cy = float(lpy) + 0.5f;
                    const V3 P = world(fd, cx, cy, d);
                    const float viewDepth = (P - fd.eye).z;
                    V3 V = world(fd, cx, cy, 1.0f) - P;
                    V = V * (1.0f / len3(V));
                    const float* e = &fd.surface[(size_t(lpy) * fd.w + uint32_t(lpx)) * 4];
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
                    pixel(fd.eye, fd.w, fd.h, P, &ax, &ay);
                    pixel(fd.eye, fd.w, fd.h, P + T * RADIUS, &bx, &by);
                    float rpx = std::sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
                    if (!(rpx >= 1.0f)) { o[0] = toHalf(1.0f); o[1] = toHalf(viewDepth); continue; }
                    rpx = minf(rpx, 128.0f);
                    const uint32_t hs = hash(uint32_t(tx), uint32_t(ty), frame);
                    const float sliceNoise = float(hs & 0xFFFFu) / 65536.0f, stepNoise = float(hs >> 16) / 65536.0f;
                    float visibility = 0.0f;
                    for (int i = 0; i < 2; ++i) {
                        const float phi = (float(i) + sliceNoise) * (PI / 2.0f);
                        const float dx = std::cos(phi), dy = std::sin(phi);
                        const V3 D = world(fd, cx + dx, cy + dy, d) - P;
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
                                if (qx < 0 || qy < 0 || qx >= W || qy >= H) { continue; }
                                const float dq = depthAt(fd, qx, qy);
                                if (dq <= 0.0f) { continue; }
                                const V3 Hv = world(fd, float(qx) + 0.5f, float(qy) + 0.5f, dq) - P;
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
            static Array<float> cpuBlur(const FrameData& fd, const Array<float>& in) {
                const int hw = int(fd.w + 1) / 2, hh = int(fd.h + 1) / 2;
                Array<float> out(in.size());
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

            /// 시간 누적(ao_temporal.frag): 대표 픽셀 모션으로 지난 기록을 쌍선형(가장자리 고정)으로 읽어 섞음.
            static Array<float> cpuTemporal(const FrameData& fd, const Array<float>& cur, const Array<float>& hist) {
                const int W = int(fd.w), H = int(fd.h), hw = (W + 1) / 2, hh = (H + 1) / 2;
                Array<float> out(cur.size());
                for (int ty = 0; ty < hh; ++ty) for (int tx = 0; tx < hw; ++tx) {
                    const size_t t = size_t(ty) * hw + tx;
                    const float c = cur[t * 2], cz = cur[t * 2 + 1];
                    out[t * 2] = c;
                    out[t * 2 + 1] = cz;
                    if (cz <= 0.0f) { continue; }
                    const int lpx = tx * 2 + 1 < W ? tx * 2 + 1 : W - 1, lpy = ty * 2 + 1 < H ? ty * 2 + 1 : H - 1;
                    const float* m = &fd.motion[(size_t(lpy) * fd.w + uint32_t(lpx)) * 2];
                    const float px = float(tx) + 0.5f + m[0] * 0.5f, py = float(ty) + 0.5f + m[1] * 0.5f;
                    if (px < 0.0f || py < 0.0f || px > float(hw) || py > float(hh)) { continue; }
                    const float sx = px - 0.5f, sy = py - 0.5f;
                    const float bx = std::floor(sx), by = std::floor(sy), fx = sx - bx, fy = sy - by;
                    float hv = 0.0f, hz = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        int qx = int(bx) + (k & 1), qy = int(by) + (k >> 1);
                        qx = qx < 0 ? 0 : (qx > hw - 1 ? hw - 1 : qx);
                        qy = qy < 0 ? 0 : (qy > hh - 1 ? hh - 1 : qy);
                        const float w = ((k & 1) ? fx : 1.0f - fx) * ((k >> 1) ? fy : 1.0f - fy);
                        hv += w * hist[(size_t(qy) * hw + qx) * 2];
                        hz += w * hist[(size_t(qy) * hw + qx) * 2 + 1];
                    }
                    if (!(hz > 0.0f) || std::fabs(hz - cz) > 0.1f * cz) { continue; }
                    out[t * 2] = toHalf(hv * (1.0f - BLEND) + c * BLEND);
                }
                return out;
            }

            /// 전체 해상도 R8 가림(ao_upsample.frag).
            static Array<float> cpuUpsample(const FrameData& fd, const Array<float>& in) {
                const uint32_t W = fd.w, H = fd.h;
                const int hw = int(W + 1) / 2, hh = int(H + 1) / 2;
                Array<float> out(size_t(W) * H);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const float d = depthAt(fd, int(x), int(y));
                    if (d <= 0.0f) { out[size_t(y) * W + x] = 1.0f; continue; }
                    const float z = (world(fd, float(x) + 0.5f, float(y) + 0.5f, d) - fd.eye).z;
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

            /// 첫 면 번호(ssr 블록과 같음: 0 없음, 1 매끈한 바닥, 2 거친 바닥, 3 벽, 10 + k·20 + k 상자 면)·거리·면 법선.
            static int castRay(const V3& o, const V3& d, float* tOut, V3* nOut) {
                float best = 1e30f;
                int face = 0;
                V3 bn;
                if (d.y < 0.0f) {
                    const float t = -o.y / d.y;
                    const V3 p = o + d * t;
                    if (t > 0.0f && t < best && p.z >= 0.2f && p.z <= 30.0f && std::fabs(p.x) <= 20.0f) { best = t; face = p.x < 0.0f ? SMOOTH_FLOOR : ROUGH_FLOOR; bn = V3(0, 1, 0); }
                }
                if (d.z > 0.0f) {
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

            /// SSR 맞은 자리(머리말 "SSR"). f 프레임의 눈·크기, 지난 눈 = f − 1 프레임의 눈.
            bool checkSsr(uint32_t f, const Array<float>& g) const {
                const FrameData& fd = data[f - 1];
                const uint32_t W = fd.w, H = fd.h;
                if (g.size() != size_t(W) * H * 4) { YR_LOG("[reproject] SSR frame %u missing\n", f); return false; }
                const V3 eye = fd.eye, prevEye = data[f - 2].eye;
                const float gg = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                Array<int> primary(size_t(W) * H), reflected(size_t(W) * H);
                Array<float> qx(size_t(W) * H), qy(size_t(W) * H), cx(size_t(W) * H), cy(size_t(W) * H);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                    const size_t i = size_t(y) * W + x;
                    const float nx = (float(x) + 0.5f) * 2.0f / float(W) - 1.0f, ny = 1.0f - (float(y) + 0.5f) * 2.0f / float(H);
                    V3 dir(nx * aspect / gg, ny / gg, 1.0f);
                    dir = dir * (1.0f / len3(dir));
                    V3 n;
                    float t = 0.0f;
                    primary[i] = castRay(eye, dir, &t, &n);
                    reflected[i] = 0;
                    if (primary[i] != SMOOTH_FLOOR) { continue; }
                    const V3 P = eye + dir * t;
                    const V3 R(dir.x, -dir.y, dir.z);
                    float t2 = 0.0f;
                    V3 n2;
                    const int hitFace = castRay(P + R * 1e-3f, R, &t2, &n2);
                    if (hitFace == 0 || !(dot3(R, n2) < 0.0f)) { continue; }
                    const V3 Q = P + R * (t2 + 1e-3f);
                    if (!((Q - eye).z > NEAR_Z) || !((Q - prevEye).z > NEAR_Z)) { continue; }
                    pixel(eye, W, H, Q, &cx[i], &cy[i]);
                    pixel(prevEye, W, H, Q, &qx[i], &qy[i]);
                    reflected[i] = hitFace;
                }
                uint32_t count = 0, good = 0;
                float worst = 0.0f, moved = 0.0f;
                const float marginX = 0.1f * float(W) + 3.0f, marginY = 0.1f * float(H) + 3.0f;
                for (int y = 2; y < int(H) - 2; ++y) for (int x = 2; x < int(W) - 2; ++x) {
                    const size_t i = size_t(y) * W + uint32_t(x);
                    if (primary[i] != SMOOTH_FLOOR || reflected[i] == 0) { continue; }
                    bool clean = qx[i] > marginX && qx[i] < float(W) - marginX && qy[i] > marginY && qy[i] < float(H) - marginY
                        && cx[i] > marginX && cx[i] < float(W) - marginX && cy[i] > marginY && cy[i] < float(H) - marginY;
                    for (int dy = -2; dy <= 2 && clean; ++dy) for (int dx = -2; dx <= 2 && clean; ++dx) {
                        const size_t j = size_t(y + dy) * W + uint32_t(x + dx);
                        clean = primary[j] == SMOOTH_FLOOR && reflected[j] == reflected[i];
                    }
                    if (!clean) { continue; }
                    ++count;
                    moved = maxf(moved, maxf(std::fabs(qx[i] - cx[i]), std::fabs(qy[i] - cy[i])));
                    const float a = g[i * 4 + 3];
                    const float gx = a > 0.0f ? g[i * 4] / a * float(W) : -1e3f, gy = a > 0.0f ? g[i * 4 + 1] / a * float(H) : -1e3f;
                    const float ox = std::fabs(gx - qx[i]), oy = std::fabs(gy - qy[i]);
                    if (a >= 0.95f && ox <= 2.5f && oy <= 2.5f) { ++good; worst = maxf(worst, maxf(ox, oy)); }
                    else if (count - good <= 3) { YR_LOG("[reproject] SSR frame %u (%d, %d): a %.3f got (%.1f, %.1f) want (%.1f, %.1f), now (%.1f, %.1f)\n", f, x, y, a, gx, gy, qx[i], qy[i], cx[i], cy[i]); }
                }
                const bool ok = count >= W * H / 120 && good * 10 >= count * 9 && moved > 3.5f;
                YR_LOG("[reproject] SSR frame %u (%ux%u): smooth floor %u/%u (worst ok %.2f px), largest hit motion %.1f px — %s\n", f, W, H, good, count, worst, moved, ok ? "ok" : "FAIL");
                return ok;
            }

            PassGraph* node = nullptr;
            uint32_t frameNow = 0;
            bool resizeOk = true, metaB = false, ssrPending = true;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam;
            Transform3D<> places[QUADS];
            LitPipeline lit;
            LitMaterial materials[3];
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            ShaderModule vert, blitFrag, aoFrag, fillFrag;
            Sampler pointSampler;
            Pipeline fill, showA;
            ShaderResourceSet showSetA;
            UniquePtr<PassGraph> fillNode, taaNode;
            FillRecorder fillRecorder;
            Texture historyTexture;
            Phase phases[2];
            DepthPyramid pyramid;
            ScreenSpaceReflection ssr;
            AmbientOcclusion ao;
            TemporalAA taa;
            FrameData data[FRAMES];
            Reader readers[FRAMES * 4];
            Array<float> ssrGpu[2];
            int used[FRAMES + 1][3] = {};
        };
    }

    GpuTestBlock* createReprojectBlock() { return new ReprojectBlock; }
}
