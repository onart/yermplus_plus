// msaaresolve 블록(spec-04q G9b): MSAA 깊이 resolve 세 모드·색 표본 0 resolve·타깃 공유(노드 사이 깊이 LOAD)·실패 길을 봅니다.
//   찍는 패스(틀, 표본 YR_MSAA_SAMPLES 기본 4): 깊이 선행 패스 A(깊이만 그림, keepSamples) 의 MSAA 깊이 본체를 shareFrom 으로 빌린 주 패스 B.
//         B 는 깊이 LOAD·쓰기 없음·GTE 로 흰 기운 삼각형(깊이 0.8)을 먼저, 회색 뒤 사각형(0.2)을 다음에 그립니다. 이어받기가 맞으면 삼각형 표본에서
//         사각형이 지므로 결과 색은 한 패스로 같은 장면을 그린 기준 패스 R 과 픽셀 차 0 이어야 합니다(이어받지 못하면 사각형이 다 덮음).
//         B 의 깊이 결과(SAMPLE_ZERO — 어느 백엔드든 됨)도 찍어 백엔드 사이를 비교하고, 안쪽은 0.8·0.2 그대로, 가장자리는 둘 중 하나.
//   자기 읽기(프레임 1 에 복사, 2 에 읽기):
//         R(한 패스 기준) 색 — B 와 비교.
//         깊이 resolve 세 모드: 기운 삼각형(꼭짓점 깊이 0.35·0.9·0.6, 평면)과 뒤 사각형(0.2)을 GREATER 로 그린 패스 셋(NEAREST·SAMPLE_ZERO·FARTHEST)의
//           깊이 결과 — 표준 표본 위치(Vulkan·D3D·WebGPU)에서 표본마다 "삼각형 안이면 평면 깊이, 아니면 0.2" 의 최대·표본 0·최소와 2e-5 안.
//           GL 계열은 표본 위치가 구현이 정하므로 값이 0.2 이거나 픽셀 사각형 위 평면 범위 안이고, 픽셀마다 NEAREST ≥ SAMPLE_ZERO ≥ FARTHEST.
//         색 SAMPLE_ZERO: G9a 장면을 표본 0 resolve — 표준 위치면 표본 0 이 삼각형 안이면 255, 아니면 64(가장자리 위면 둘 중 하나), GL 계열은 값이 64·255 뿐.
//         표본 1 공유: 깊이 선행 A1 → B1(이미지 그대로 빌림, LOAD) 색이 표본 1 한 패스 R1 과 차 0.
//   GLES 3.0·WebGL2: DEPTH_RESOLVE_MODES·COLOR_RESOLVE_SAMPLE_ZERO 가 거짓이어야 하고, NEAREST·FARTHEST 깊이 결과·색 SAMPLE_ZERO 패스는
//         UNSUPPORTED + RESOLVE_MODE(그 판은 돌리지 않음). 깊이 SAMPLE_ZERO 는 blit 이라 GL 계열 규칙으로 봅니다.
//   setup 의 실패 길: 크기·표본 수 다른 공유, keepSamples 없는 본체 공유, 원본이 켜지 않은 용도(표본 1 sampledAfter), shareIndex 넘음 →
//         INVALID_ARGUMENT + SHARED_TARGET. keepSamples 없는 MSAA LOAD(색·깊이) → UNSUPPORTED + MULTISAMPLE_TARGET.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "msaa_vert_yrsh.h"
#include "msaa_frag_yrsh.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {
    namespace {
        struct Vtx { float clip[4]; float color[4]; };

        /// 표준 표본 위치(픽셀 안, 왼쪽 위 원점 — Vulkan standardSampleLocations·D3D 표준 패턴, WebGPU 4 표본도 같음).
        constexpr float POS2[2][2] = { { 0.75f, 0.75f }, { 0.25f, 0.25f } };
        constexpr float POS4[4][2] = { { 0.375f, 0.125f }, { 0.875f, 0.375f }, { 0.125f, 0.625f }, { 0.625f, 0.875f } };
        constexpr float POS8[8][2] = { { 0.5625f, 0.3125f }, { 0.4375f, 0.6875f }, { 0.8125f, 0.5625f }, { 0.3125f, 0.1875f },
                                       { 0.1875f, 0.8125f }, { 0.0625f, 0.4375f }, { 0.6875f, 0.9375f }, { 0.9375f, 0.0625f } };
        constexpr uint32_t BACK = 64, FRONT = 255;
        constexpr float BACK_DEPTH = 0.2f, FRONT_DEPTH = 0.8f;
        constexpr float SLOPE_DEPTH[3] = { 0.35f, 0.9f, 0.6f };
        constexpr double DEPTH_TOL = 2e-5;

        class MeshRecorder final : public PassRecorder {
        public:
            Pipeline pipeline;
            Mesh meshes[2];
            uint32_t meshCount = 0;
            void record(RenderPass& pass) override {
                pass.bindPipeline(pipeline);
                for(uint32_t i = 0; i < meshCount; ++i) pass.draw(&meshes[i]);
            }
        };

        class MsaaResolveBlock final : public GpuTestBlock {
        public:
            MsaaResolveBlock() {
                const char* s = std::getenv("YR_MSAA_SAMPLES");
                samples = s && s[0] ? uint32_t(std::atoi(s)) : 4u;
            }

            /// 틀의 패스: B 와 같은 구성(공유만 빼고). setup 이 같은 구성 + shareFrom 으로 B 를 만들어 노드에 갈아 끼웁니다(크기가 틀에서 정해지므로).
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.sampleCount = samples;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].clear[3] = 1.0f;
                o.depth.format = TextureFormat::D32_FLOAT;
                o.depth.store = StoreOp::STORE;
                o.depth.copySource = true;
                o.depth.resolve = DepthResolve::SAMPLE_ZERO;   // 어느 백엔드든 되는 모드라 찍은 깊이를 백엔드 사이에 비교(NEAREST 는 자기 읽기가 CPU 와 비교)
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if(W < 64 || H < 64) { YR_LOG("[msaaresolve] size must be at least 64x64\n"); return false; }
                glFamily = std::strcmp(backendName(), "opengl3") == 0 || std::strcmp(backendName(), "opengles3") == 0
                    || std::strcmp(backendName(), "webgl") == 0;
                const bool gles = std::strcmp(backendName(), "opengles3") == 0 || std::strcmp(backendName(), "webgl") == 0;
                depthModes = Graphics::supports(GfxFeature::DEPTH_RESOLVE_MODES);
                colorZero = Graphics::supports(GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO);
                YR_LOG("[msaaresolve] backend %s, samples %u, DEPTH_RESOLVE_MODES %u, COLOR_RESOLVE_SAMPLE_ZERO %u\n", backendName(), samples,
                    unsigned(depthModes), unsigned(colorZero));
                if(gles == (depthModes || colorZero)) { YR_LOG("[msaaresolve] resolve features must be false exactly on GLES/WebGL\n"); return false; }

                ShaderModuleCreationOptions vso{ msaa_vert_yrsh, msaa_vert_yrsh_size }, fso{ msaa_frag_yrsh, msaa_frag_yrsh_size };
                vs = Graphics::createShaderModule(vso);
                fs = Graphics::createShaderModule(fso);
                if(!vs || !fs) { YR_LOG("[msaaresolve] shader modules (%u)\n", unsigned(Graphics::lastResult())); return false; }

                // ---- 깊이 선행 A(표본 N, keepSamples 본체, 결과 없음) → 주 패스 B(틀의 노드) ----
                RenderPassCreationOptions ao = prepassOptions(samples);
                prepass = Graphics::createRenderPass(ao);
                if(!prepass) { YR_LOG("[msaaresolve] prepass (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                RenderPassCreationOptions bo = passOptions();
                bo.width = W; bo.height = H;
                bo.color[0].copySource = true;
                bo.depth.load = LoadOp::LOAD;
                bo.depth.shareFrom = prepass;
                RenderPass mainPass = Graphics::createRenderPass(bo);
                if(!mainPass) { YR_LOG("[msaaresolve] main pass with shareFrom (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                target.setPass(mainPass);
                pre.pipeline = pipelineFor(prepass.targetLayout(), CompareOp::GREATER, true);
                main.pipeline = pipelineFor(mainPass.targetLayout(), CompareOp::GTE, false);
                if(!pre.pipeline || !main.pipeline || !scene(prepass, &pre, false) || !scene(mainPass, &main, false)) return false;
                prepassNode = std::make_unique<PassGraph>(prepass, &pre);
                target.setRecorder(&main);
                target.setPredecessor(0, prepassNode.get());

                // ---- 한 패스 기준 R(표본 N) ----
                RenderPassCreationOptions ro = passOptions();
                ro.width = W; ro.height = H;
                ro.color[0].copySource = true;
                ro.depth.store = StoreOp::DISCARD;
                ro.depth.copySource = false;
                if(!ownPass(ro, CompareOp::GREATER, true, false, OwnKind::REF_COLOR, "reference")) return false;

                // ---- 깊이 resolve 세 모드(GL·WebGL 은 NEAREST·FARTHEST 가 RESOLVE_MODE 여야 함) ----
                const DepthResolve modes[3] = { DepthResolve::NEAREST, DepthResolve::SAMPLE_ZERO, DepthResolve::FARTHEST };
                for(int m = 0; m < 3; ++m) {
                    RenderPassCreationOptions dopt = prepassOptions(samples);
                    dopt.depth.keepSamples = false;
                    dopt.depth.store = StoreOp::STORE;
                    dopt.depth.copySource = true;
                    dopt.depth.resolve = modes[m];
                    if(!depthModes && modes[m] != DepthResolve::SAMPLE_ZERO) {
                        if(!expectFail(dopt, GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE, m == 0 ? "NEAREST depth on GLES" : "FARTHEST depth on GLES")) return false;
                        continue;
                    }
                    if(!ownPass(dopt, CompareOp::GREATER, true, true, OwnKind(int(OwnKind::DEPTH_NEAREST) + m), "depth mode")) return false;
                }

                // ---- 색 SAMPLE_ZERO ----
                {
                    RenderPassCreationOptions co = passOptions();
                    co.width = W; co.height = H;
                    co.color[0].copySource = true;
                    co.color[0].resolve = ColorResolve::SAMPLE_ZERO;
                    co.depth.store = StoreOp::DISCARD;
                    co.depth.copySource = false;
                    if(!colorZero) {
                        if(!expectFail(co, GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE, "SAMPLE_ZERO color on GLES")) return false;
                    }
                    else if(!ownPass(co, CompareOp::GREATER, true, false, OwnKind::COLOR_ZERO, "color SAMPLE_ZERO")) return false;
                }

                // ---- 표본 1 공유: A1 → B1, 기준 R1 ----
                {
                    RenderPassCreationOptions a1 = prepassOptions(1);
                    a1.depth.store = StoreOp::STORE;
                    prepass1 = Graphics::createRenderPass(a1);
                    if(!prepass1) { YR_LOG("[msaaresolve] 1-sample prepass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    pre1.pipeline = pipelineFor(prepass1.targetLayout(), CompareOp::GREATER, true);
                    if(!pre1.pipeline || !scene(prepass1, &pre1, false)) return false;
                    prepass1Node = std::make_unique<PassGraph>(prepass1, &pre1);
                    RenderPassCreationOptions b1 = passOptions();
                    b1.sampleCount = 1;
                    b1.width = W; b1.height = H;
                    b1.color[0].copySource = true;
                    b1.depth.load = LoadOp::LOAD;
                    b1.depth.store = StoreOp::DISCARD;
                    b1.depth.copySource = false;
                    b1.depth.shareFrom = prepass1;
                    if(!ownPass(b1, CompareOp::GTE, false, false, OwnKind::SHARED1, "1-sample shared")) return false;
                    owns.back()->node->setPredecessor(0, prepass1Node.get());
                    RenderPassCreationOptions r1 = b1;
                    r1.depth.load = LoadOp::CLEAR;
                    r1.depth.shareFrom = RenderPass{};
                    if(!ownPass(r1, CompareOp::GREATER, true, false, OwnKind::REF1, "1-sample reference")) return false;
                }

                // ---- 실패 길 ----
                bool fails = true;
                {
                    RenderPassCreationOptions o = passOptions();
                    o.width = W; o.height = H;
                    o.depth.load = LoadOp::LOAD;
                    o.depth.shareFrom = prepass;
                    o.width = 64; o.height = 64;
                    fails = expectFail(o, GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET, "shareFrom size") && fails;
                    o.width = W; o.height = H;
                    o.sampleCount = 1;   // 어느 백엔드든 되는 수(WebGPU 의 2·8 은 공유 검사 전에 MULTISAMPLE)
                    fails = expectFail(o, GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET, "shareFrom sample count") && fails;
                    o.sampleCount = samples;
                    RenderPassCreationOptions lazy = prepassOptions(samples);
                    lazy.depth.keepSamples = false;
                    RenderPass lazyPass = Graphics::createRenderPass(lazy);
                    o.depth.shareFrom = lazyPass;
                    fails = (lazyPass && expectFail(o, GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET, "shareFrom without keepSamples")) && fails;
                    o.depth.shareFrom = RenderPass{};
                    o.depth.load = LoadOp::CLEAR;
                    o.color[0].shareFrom = prepass;
                    o.color[0].shareIndex = 1;
                    fails = expectFail(o, GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET, "shareIndex out of range") && fails;
                    o.color[0].shareFrom = RenderPass{};
                    o.color[0].shareIndex = 0;
                    o.depth.load = LoadOp::LOAD;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA depth LOAD w/o keep") && fails;
                    o.depth.load = LoadOp::CLEAR;
                    o.color[0].load = LoadOp::LOAD;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA color LOAD w/o keep") && fails;
                    o.color[0].keepSamples = true;
                    RenderPass keptColor = Graphics::createRenderPass(o);
                    if(!keptColor) { YR_LOG("[msaaresolve] MSAA color LOAD with keepSamples failed (%u)\n", unsigned(Graphics::lastResult())); fails = false; }
                    o.color[0].keepSamples = false;
                    o.color[0].load = LoadOp::CLEAR;
                    // 표본 1: 원본이 켜지 않은 sampledAfter 는 빌릴 수 없음(이미지 용도는 원본이 정함)
                    RenderPassCreationOptions s1 = passOptions();
                    s1.sampleCount = 1;
                    s1.width = W; s1.height = H;
                    s1.depth.load = LoadOp::LOAD;
                    s1.depth.shareFrom = prepass1;
                    s1.depth.store = StoreOp::DISCARD;
                    s1.depth.copySource = false;
                    s1.depth.sampledAfter = true;
                    fails = expectFail(s1, GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET, "1-sample sampledAfter not in source") && fails;
                    // MSAA 깊이 결과를 sampledAfter 로 꺼낼 수 있음
                    RenderPassCreationOptions sd = passOptions();
                    sd.width = W; sd.height = H;
                    sd.depth.store = StoreOp::DISCARD;
                    sd.depth.copySource = false;
                    sd.depth.sampledAfter = true;
                    sd.depth.resolve = DepthResolve::SAMPLE_ZERO;
                    RenderPass sampledDepth = Graphics::createRenderPass(sd);
                    if(!sampledDepth || !sampledDepth.depthTarget()) {
                        YR_LOG("[msaaresolve] MSAA depth sampledAfter pass/depthTarget failed (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        fails = false;
                    }
                }
                if(!fails) return false;
                // 자기 읽기 노드는 B 앞에(순서만)
                uint32_t slot = 1;
                for(const std::unique_ptr<Own>& w : owns) if(w->kind != OwnKind::SHARED1) target.setPredecessor(slot++, w->node.get());
                for(const std::unique_ptr<Own>& w : owns) if(w->kind == OwnKind::SHARED1) target.setPredecessor(slot++, w->node.get());
                return true;
            }

            ~MsaaResolveBlock() override {
                if(node) { node->setRecorder(nullptr); }
            }

            void update(uint32_t frame) override {
                if(frame == 1) {
                    for(const std::unique_ptr<Own>& w : owns) {
                        if(w->depth) w->node->copyDepthAfter(w->copy);
                        else w->node->copyColorAfter(0, w->copy);
                    }
                }
                else if(frame == 2) {
                    pending = int(owns.size());
                    for(const std::unique_ptr<Own>& w : owns) Graphics::readback(w->copy, onOwn, w.get());
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[msaaresolve] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                framed.assign(p, p + size_t(W) * H * 4);
                return true;
            }

            bool checkDepth(uint32_t frame, const ReadbackResult& r) override {
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[msaaresolve] frame %u depth: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                // 평평한 장면의 깊이 결과: 안쪽은 0.8·0.2 그대로, 가장자리는 둘 중 하나
                const float* d = static_cast<const float*>(r.data);
                float t[3][2];
                triangle(t);
                uint32_t bad = 0;
                for(uint32_t y = 0; y < H; ++y) {
                    for(uint32_t x = 0; x < W; ++x) {
                        const int corners = cornersInside(t, x, y);
                        const float v = d[size_t(y) * W + x];
                        const bool isFront = std::fabs(v - FRONT_DEPTH) < DEPTH_TOL, isBack = std::fabs(v - BACK_DEPTH) < DEPTH_TOL;
                        const bool edge = corners != 0 && corners != 4;
                        const bool ok = edge ? (isFront || isBack) : corners == 4 ? isFront : isBack;
                        if(!ok) {
                            if(bad < 3) YR_LOG("[msaaresolve] frame %u depth (%u,%u) = %.6f (corners inside %d)\n", frame, x, y, v, corners);
                            ++bad;
                        }
                    }
                }
                YR_LOG("[msaaresolve] frame %u main pass depth result: bad %u\n", frame, bad);
                return bad == 0;
            }

            bool busy() const override { return pending > 0 || done < int(owns.size()); }

            bool passed() const override {
                bool ok = ownOk && done == int(owns.size());
                // B(이어받은 깊이) 색 == 한 패스 기준 R
                const Own* ref = find(OwnKind::REF_COLOR);
                ok = compareColor(framed, ref ? ref->color : std::vector<uint8_t>{}, "main pass (shared depth LOAD) vs one-pass reference") && ok;
                const Own* s1 = find(OwnKind::SHARED1);
                const Own* r1 = find(OwnKind::REF1);
                ok = compareColor(s1 ? s1->color : std::vector<uint8_t>{}, r1 ? r1->color : std::vector<uint8_t>{}, "1-sample shared vs reference") && ok;
                // GL 계열: 모드 순서 NEAREST ≥ SAMPLE_ZERO ≥ FARTHEST
                const Own* dn = find(OwnKind::DEPTH_NEAREST);
                const Own* dz = find(OwnKind::DEPTH_ZERO);
                const Own* df = find(OwnKind::DEPTH_FARTHEST);
                if(dn && dz && df && dn->depthValues.size() == dz->depthValues.size() && dz->depthValues.size() == df->depthValues.size()) {
                    uint32_t bad = 0;
                    for(size_t i = 0; i < dz->depthValues.size(); ++i) {
                        if(!(dn->depthValues[i] + DEPTH_TOL >= dz->depthValues[i] && dz->depthValues[i] + DEPTH_TOL >= df->depthValues[i])) ++bad;
                    }
                    YR_LOG("[msaaresolve] depth mode order NEAREST >= SAMPLE_ZERO >= FARTHEST: bad %u\n", bad);
                    ok = ok && bad == 0;
                }
                return ok;
            }

        private:
            enum class OwnKind { REF_COLOR, DEPTH_NEAREST, DEPTH_ZERO, DEPTH_FARTHEST, COLOR_ZERO, SHARED1, REF1 };
            struct Own {
                MsaaResolveBlock* self = nullptr;
                OwnKind kind = OwnKind::REF_COLOR;
                bool depth = false;
                RenderPass pass;
                MeshRecorder rec;
                std::unique_ptr<PassGraph> node;
                CopyTarget copy;
                std::vector<uint8_t> color;
                std::vector<float> depthValues;
            };

            uint32_t samples = 4;
            bool glFamily = false;
            bool depthModes = false, colorZero = false;
            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            ShaderModule vs, fs;
            RenderPass prepass, prepass1;
            MeshRecorder main, pre, pre1;
            std::unique_ptr<PassGraph> prepassNode, prepass1Node;
            std::vector<std::unique_ptr<Own>> owns;
            std::vector<uint8_t> framed;
            int pending = 0, done = 0;
            bool ownOk = true;

            /// 깊이 선행 패스 구성: 표본 n, 색은 쓰지 않는 RGBA8(버림), D32F 깊이 keepSamples(결과 없음).
            RenderPassCreationOptions prepassOptions(uint32_t n) const {
                RenderPassCreationOptions o;
                o.width = W; o.height = H;
                o.sampleCount = n;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].store = StoreOp::DISCARD;
                o.depth.format = TextureFormat::D32_FLOAT;
                o.depth.store = StoreOp::DISCARD;
                o.depth.keepSamples = true;
                return o;
            }

            const Own* find(OwnKind k) const {
                for(const std::unique_ptr<Own>& w : owns) if(w->kind == k) return w.get();
                return nullptr;
            }

            bool ownPass(const RenderPassCreationOptions& o, CompareOp compare, bool depthWrite, bool depth, OwnKind kind, const char* what) {
                auto w = std::make_unique<Own>();
                w->self = this;
                w->kind = kind;
                w->depth = depth;
                w->pass = Graphics::createRenderPass(o);
                if(!w->pass) { YR_LOG("[msaaresolve] %s pass (%u, reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                w->rec.pipeline = pipelineFor(w->pass.targetLayout(), compare, depthWrite);
                if(!w->rec.pipeline || !scene(w->pass, &w->rec, kind >= OwnKind::DEPTH_NEAREST && kind <= OwnKind::DEPTH_FARTHEST)) return false;
                w->node = std::make_unique<PassGraph>(w->pass, &w->rec);
                w->copy = depth ? Graphics::createDepthCopyTarget(w->pass, CopyTargetKind::BUFFER) : Graphics::createColorCopyTarget(w->pass, 0, CopyTargetKind::BUFFER);
                if(!w->copy) { YR_LOG("[msaaresolve] %s copy target (%u)\n", what, unsigned(Graphics::lastResult())); return false; }
                owns.push_back(std::move(w));
                return true;
            }

            static bool expectFail(const RenderPassCreationOptions& o, GfxResult result, GfxReason reason, const char* what) {
                RenderPass p = Graphics::createRenderPass(o);
                const bool ok = !p && Graphics::lastResult() == result && Graphics::lastReason() == reason;
                YR_LOG("[msaaresolve] fail path %-36s: %s (result %u, reason %u)\n", what, ok ? "ok" : "WRONG", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return ok;
            }

            Pipeline pipelineFor(const TargetLayout& targets, CompareOp compare, bool depthWrite) const {
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 4, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                p.vertexShader = &vs; p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.depthStencil.depthTest = true;
                p.depthStencil.depthWrite = depthWrite;
                p.depthStencil.comparison = compare;
                p.targets = targets;
                Pipeline out = Graphics::createPipeline(p);
                if(!out) { YR_LOG("[msaaresolve] pipeline (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
                return out;
            }

            /// 삼각형 꼭짓점(픽셀, 왼쪽 위 원점, 1/256 격자 — GPU 의 부분 픽셀 격자와 같게). msaa 블록과 같은 꼴.
            void triangle(float out[3][2]) const {
                out[0][0] = 0.063f * float(W) + 0.3137f; out[0][1] = 0.085f * float(H) + 0.7071f;
                out[1][0] = 0.94f * float(W) + 0.1414f;  out[1][1] = 0.25f * float(H) + 0.2236f;
                out[2][0] = 0.31f * float(W) + 0.6180f;  out[2][1] = 0.92f * float(H) + 0.4142f;
                for(int i = 0; i < 3; ++i) for(int c = 0; c < 2; ++c) out[i][c] = std::round(out[i][c] * 256.0f) / 256.0f;
            }

            /// 삼각형(앞: 평평한 0.8 흰색, 또는 기운 깊이)을 먼저, 뒤 사각형(0.2 회색)을 다음에.
            bool scene(const RenderPass& pass, MeshRecorder* rec, bool sloped) const {
                const ClipConvention conv = pass.clipConvention();
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                const bool zm1 = conv == ClipConvention::Z_MINUS1 || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                float t[3][2];
                triangle(t);
                Vtx v[4];
                for(int i = 0; i < 3; ++i) {
                    const float depth = sloped ? SLOPE_DEPTH[i] : FRONT_DEPTH;
                    const float yc = 1.0f - 2.0f * t[i][1] / float(H);
                    v[i] = { { 2.0f * t[i][0] / float(W) - 1.0f, flipY ? -yc : yc, zm1 ? 2.0f * depth - 1.0f : depth, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
                }
                MeshCreationOptions mo;
                mo.vertices = v; mo.vertexCount = 3; mo.vertexStride = sizeof(Vtx);
                rec->meshes[0] = Graphics::createMesh(mo);
                const float g = float(BACK) / 255.0f;
                for(int i = 0; i < 4; ++i) {
                    const float px = (i & 1) ? float(W) : 0.0f, py = (i & 2) ? float(H) : 0.0f;
                    const float yc = 1.0f - 2.0f * py / float(H);
                    v[i] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, zm1 ? 2.0f * BACK_DEPTH - 1.0f : BACK_DEPTH, 1.0f }, { g, g, g, 1.0f } };
                }
                const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                MeshCreationOptions qo;
                qo.vertices = v; qo.vertexCount = 4; qo.vertexStride = sizeof(Vtx);
                qo.indices = idx; qo.indexCount = 6; qo.indexSize = 2;
                rec->meshes[1] = Graphics::createMesh(qo);
                rec->meshCount = 2;
                if(!rec->meshes[0] || !rec->meshes[1]) { YR_LOG("[msaaresolve] scene meshes\n"); return false; }
                return true;
            }

            static bool inside(const float t[3][2], double x, double y, bool* tie = nullptr) {
                double s[3];
                for(int i = 0; i < 3; ++i) {
                    const float* a = t[i];
                    const float* b = t[(i + 1) % 3];
                    s[i] = (double(b[0]) - a[0]) * (y - a[1]) - (double(b[1]) - a[1]) * (x - a[0]);
                    if(tie && s[i] == 0.0) *tie = true;
                }
                return (s[0] > 0 && s[1] > 0 && s[2] > 0) || (s[0] < 0 && s[1] < 0 && s[2] < 0);
            }

            /// 픽셀 모서리 넷 가운데 삼각형 안인 수. 꼭짓점이 든 픽셀은 모서리가 다 밖이어도 표본이 안에 들 수 있어 가장자리(2)로 셉니다.
            static int cornersInside(const float t[3][2], uint32_t x, uint32_t y) {
                for(int i = 0; i < 3; ++i) if(uint32_t(t[i][0]) == x && uint32_t(t[i][1]) == y) return 2;
                int c = 0;
                for(int k = 0; k < 4; ++k) c += inside(t, double(x + (k & 1)), double(y + (k >> 1))) ? 1 : 0;
                return c;
            }

            /// 기운 삼각형 평면의 깊이(픽셀 좌표).
            static double planeDepth(const float t[3][2], double x, double y) {
                const double x0 = t[0][0], y0 = t[0][1], x1 = t[1][0], y1 = t[1][1], x2 = t[2][0], y2 = t[2][1];
                const double area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
                const double w1 = ((x - x0) * (y2 - y0) - (x2 - x0) * (y - y0)) / area;
                const double w2 = ((x1 - x0) * (y - y0) - (x - x0) * (y1 - y0)) / area;
                return double(SLOPE_DEPTH[0]) * (1.0 - w1 - w2) + double(SLOPE_DEPTH[1]) * w1 + double(SLOPE_DEPTH[2]) * w2;
            }

            bool checkDepthMode(const ReadbackResult& r, OwnKind kind, std::vector<float>* keep) const {
                const char* what = kind == OwnKind::DEPTH_NEAREST ? "depth NEAREST" : kind == OwnKind::DEPTH_ZERO ? "depth SAMPLE_ZERO" : "depth FARTHEST";
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[msaaresolve] %s: result %u %ux%u format %u\n", what, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const float* d = static_cast<const float*>(r.data);
                keep->assign(d, d + size_t(W) * H);
                const float (*pos)[2] = samples == 2 ? POS2 : samples == 4 ? POS4 : POS8;
                float t[3][2];
                triangle(t);
                uint32_t bad = 0, ties = 0;
                double worst = 0.0;
                for(uint32_t y = 0; y < H; ++y) {
                    for(uint32_t x = 0; x < W; ++x) {
                        const double v = d[size_t(y) * W + x];
                        if(glFamily) {
                            // 표본 위치를 모름: 0.2 이거나 픽셀 사각형 위 평면 범위(꼭짓점 넷의 평면 값 사이) 안
                            double lo = 1.0, hi = 0.0;
                            for(int k = 0; k < 4; ++k) {
                                const double z = planeDepth(t, double(x + (k & 1)), double(y + (k >> 1)));
                                lo = z < lo ? z : lo;
                                hi = z > hi ? z : hi;
                            }
                            const int corners = cornersInside(t, x, y);
                            const bool okBack = corners != 4 && std::fabs(v - BACK_DEPTH) < DEPTH_TOL;
                            const bool okPlane = corners != 0 && v >= lo - DEPTH_TOL && v <= hi + DEPTH_TOL;
                            bool vertex = false;
                            for(int i = 0; i < 3; ++i) vertex = vertex || (uint32_t(t[i][0]) == x && uint32_t(t[i][1]) == y);
                            if(!(okBack || okPlane || vertex)) {
                                if(bad < 3) YR_LOG("[msaaresolve] %s (%u,%u) = %.6f not 0.2 nor in [%.6f, %.6f]\n", what, x, y, v, lo, hi);
                                ++bad;
                            }
                            continue;
                        }
                        double want = kind == OwnKind::DEPTH_NEAREST ? -1.0 : 2.0;
                        bool tie = false;
                        for(uint32_t s = 0; s < samples; ++s) {
                            const double sx = double(x) + pos[s][0], sy = double(y) + pos[s][1];
                            const double z = inside(t, sx, sy, &tie) ? planeDepth(t, sx, sy) : double(BACK_DEPTH);
                            if(kind == OwnKind::DEPTH_ZERO) { if(s == 0) want = z; }
                            else if(kind == OwnKind::DEPTH_NEAREST) want = z > want ? z : want;
                            else want = z < want ? z : want;
                        }
                        if(tie) { ++ties; continue; }
                        const double e = std::fabs(v - want);
                        worst = e > worst ? e : worst;
                        if(e > DEPTH_TOL) {
                            if(bad < 3) YR_LOG("[msaaresolve] %s (%u,%u) = %.7f want %.7f\n", what, x, y, v, want);
                            ++bad;
                        }
                    }
                }
                YR_LOG("[msaaresolve] %s: bad %u, max err %.2e (tol %.0e), sample-on-edge pixels skipped %u%s\n", what, bad, worst, DEPTH_TOL, ties,
                    glFamily ? " (GL family: range check)" : "");
                return bad == 0;
            }

            bool checkColorZero(const ReadbackResult& r) const {
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[msaaresolve] color SAMPLE_ZERO: result %u %ux%u format %u\n", unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                const float (*pos)[2] = samples == 2 ? POS2 : samples == 4 ? POS4 : POS8;
                float t[3][2];
                triangle(t);
                uint32_t bad = 0, frontEdge = 0;
                for(uint32_t y = 0; y < H; ++y) {
                    for(uint32_t x = 0; x < W; ++x) {
                        const uint8_t v = p[(size_t(y) * W + x) * 4];
                        const int corners = cornersInside(t, x, y);
                        bool tie = false;
                        const bool in0 = inside(t, double(x) + pos[0][0], double(y) + pos[0][1], &tie);
                        bool ok = v == BACK || v == FRONT;
                        if(corners == 0) ok = ok && v == BACK;
                        else if(corners == 4) ok = ok && v == FRONT;
                        else if(!glFamily && !tie) ok = ok && v == (in0 ? FRONT : BACK);
                        if(corners != 0 && corners != 4 && v == FRONT) ++frontEdge;
                        if(!ok) {
                            if(bad < 3) YR_LOG("[msaaresolve] color SAMPLE_ZERO (%u,%u) = %u (sample 0 inside %u, corners %d)\n", x, y, v, unsigned(in0), corners);
                            ++bad;
                        }
                    }
                }
                YR_LOG("[msaaresolve] color SAMPLE_ZERO: bad %u (values only 64/255), edge pixels that took the triangle %u\n", bad, frontEdge);
                return bad == 0;
            }

            bool compareColor(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, const char* what) const {
                if(a.empty() || a.size() != b.size()) { YR_LOG("[msaaresolve] %s: missing image (%zu vs %zu bytes)\n", what, a.size(), b.size()); return false; }
                uint32_t diff = 0, gray = 0;
                for(size_t i = 0; i < a.size(); i += 4) {
                    if(std::memcmp(&a[i], &b[i], 4) != 0) ++diff;
                    if(a[i] == BACK) ++gray;
                }
                YR_LOG("[msaaresolve] %s: differing pixels %u (gray %u of %zu)\n", what, diff, gray, a.size() / 4);
                return diff == 0;
            }

            static void onOwn(const ReadbackResult& r, void* user) {
                Own* w = static_cast<Own*>(user);
                MsaaResolveBlock* s = w->self;
                --s->pending;
                ++s->done;
                bool ok = true;
                switch(w->kind) {
                    case OwnKind::REF_COLOR:
                    case OwnKind::SHARED1:
                    case OwnKind::REF1:
                        if(r.result != GfxResult::OK || r.format != TextureFormat::RGBA8_UNORM || r.width != s->W || r.height != s->H) ok = false;
                        else w->color.assign(static_cast<const uint8_t*>(r.data), static_cast<const uint8_t*>(r.data) + size_t(s->W) * s->H * 4);
                        break;
                    case OwnKind::DEPTH_NEAREST:
                    case OwnKind::DEPTH_ZERO:
                    case OwnKind::DEPTH_FARTHEST:
                        ok = s->checkDepthMode(r, w->kind, &w->depthValues);
                        break;
                    case OwnKind::COLOR_ZERO:
                        ok = s->checkColorZero(r);
                        break;
                }
                if(!ok) { s->ownOk = false; }
            }
        };
    }

    GpuTestBlock* createMsaaResolveBlock() { return new MsaaResolveBlock; }
}
