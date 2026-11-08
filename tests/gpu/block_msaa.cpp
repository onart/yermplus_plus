// msaa 블록(spec-04q G9a): 패스 표본 수(MSAA)·패스 끝 resolve·MSAA 깊이·알파 투 커버리지·지원 질의·실패 길을 봅니다.
//   장면: 회색(64) 뒤 사각형(깊이 0.2)과 흰(255) 기운 삼각형(깊이 0.8)을 삼각형부터 그림(역 Z, GREATER) — 사각형이 삼각형 표본에서 깊이
//         시험에 져야 하므로 MSAA 깊이가 표본마다 도는지도 봅니다. 기대값은 표본마다 "삼각형 안이면 255, 아니면 64" 의 평균입니다.
//   찍는 패스(틀): 표본 수 YR_MSAA_SAMPLES(기본 4)로 그린 resolve 결과. 픽셀 네 모서리가 모두 같은 쪽(꼭짓점도 없음)인 픽셀은 표본 1 판과
//         같아야 하고(차 0), 가장자리 픽셀은 표준 표본 위치(Vulkan·D3D 공통 패턴)로 센 덮인 표본 수 k 의 (255k + 64(N−k)) / N 과 ±1 안
//         이어야 합니다. GL 계열은 표본 위치를 구현이 정하므로 가장자리는 표본 둘만큼 어긋나도 되고, 가장자리 중 절반 넘게 중간값이어야 합니다.
//   자기 읽기(프레임 1 에 복사, 2 에 읽기):
//         표본 1 판(같은 장면): 픽셀 중심 판정과 정확히 같아야 함.
//         알파 투 커버리지(표본 N): 왼쪽 반 알파 0.5·오른쪽 반 알파 1 인 흰 사각형(블렌드 없음) — 왼쪽 평균이 64~192, 오른쪽은 모두 255.
//         같은 파이프라인 설정을 표본 1 패스에(무시돼야 함): 왼쪽도 모두 255.
//   setup 의 질의·실패 길: supportsFormat(f, 쓰임, 2·4·8) 표를 남기고 WebGPU 는 2·8 거짓·4 참, 모든 백엔드에서 SAMPLED·표본 3 거짓,
//         표본 3 패스 INVALID_ARGUMENT, MSAA 색 LOAD·깊이 STORE·깊이 sampledAfter·깊이 copySource 는 UNSUPPORTED + MULTISAMPLE_TARGET,
//         WebGPU 의 표본 8 패스·파이프라인은 UNSUPPORTED + MULTISAMPLE.
//   YR_MSAA_SCREEN=1: 메인 창에 화면 패스(같은 표본 수, D32F 깊이)를 선행으로 붙여 같은 장면을 그립니다(화면은 읽지 못하므로 표시 상태 READY 와
//         기록 콜백이 불렸는지만 봄 — 검증·디버그 레이어 오류는 로그로).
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

namespace yr {
    namespace {
        struct Vtx { float clip[4]; float color[4]; };

        /// 표준 표본 위치(픽셀 안, 왼쪽 위 원점 — Vulkan standardSampleLocations·D3D 표준 패턴).
        constexpr float POS1[1][2] = { { 0.5f, 0.5f } };
        constexpr float POS2[2][2] = { { 0.75f, 0.75f }, { 0.25f, 0.25f } };
        constexpr float POS4[4][2] = { { 0.375f, 0.125f }, { 0.875f, 0.375f }, { 0.125f, 0.625f }, { 0.625f, 0.875f } };
        constexpr float POS8[8][2] = { { 0.5625f, 0.3125f }, { 0.4375f, 0.6875f }, { 0.8125f, 0.5625f }, { 0.3125f, 0.1875f },
                                       { 0.1875f, 0.8125f }, { 0.0625f, 0.4375f }, { 0.6875f, 0.9375f }, { 0.9375f, 0.0625f } };
        constexpr uint32_t BACK = 64, FRONT = 255;

        /// 장면(삼각형 → 뒤 사각형) 또는 알파 투 커버리지 사각형 둘을 그리는 기록 콜백.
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

        /// 화면 패스용(YR_MSAA_SCREEN): 배치·크기·규약이 바뀌면 파이프라인과 메시를 다시 만듭니다(yr_gfx.h 의 권고).
        class ScreenRecorder final : public PassRecorder {
        public:
            const ShaderModule* vs = nullptr;
            const ShaderModule* fs = nullptr;
            TargetLayout built;
            uint32_t builtW = 0, builtH = 0;
            Pipeline pipeline;
            Mesh tri, back;
            uint32_t calls = 0;
            bool failed = false;
            void record(RenderPass& pass) override;
        };

        class MsaaBlock final : public GpuTestBlock {
        public:
            MsaaBlock() {
                const char* s = std::getenv("YR_MSAA_SAMPLES");
                samples = s && s[0] ? uint32_t(std::atoi(s)) : 4u;
                const char* sc = std::getenv("YR_MSAA_SCREEN");
                screenMode = sc && sc[0] == '1';
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.sampleCount = samples;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].clear[3] = 1.0f;
                o.depth.format = TextureFormat::D32_FLOAT;
                o.depth.clearDepth = 0.0f;
                o.depth.store = StoreOp::DISCARD;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                W = pass.width();
                H = pass.height();
                if(W < 64 || H < 64) { YR_LOG("[msaa] size must be at least 64x64\n"); return false; }
                const bool webgpu = std::strcmp(backendName(), "webgpu") == 0;
                glFamily = std::strcmp(backendName(), "opengl3") == 0 || std::strcmp(backendName(), "opengles3") == 0
                    || std::strcmp(backendName(), "webgl") == 0;
                YR_LOG("[msaa] backend %s, samples %u, target layout samples %u\n", backendName(), samples, pass.targetLayout().samples);
                if(pass.targetLayout().samples != samples) { YR_LOG("[msaa] targetLayout().samples is not the pass sample count\n"); return false; }

                // ---- 지원 질의 표 ----
                const TextureFormat colors[] = { TextureFormat::RGBA8_UNORM, TextureFormat::RGBA8_SRGB, TextureFormat::BGRA8_UNORM, TextureFormat::R8_UNORM,
                                                 TextureFormat::RG8_UNORM, TextureFormat::RGBA16_FLOAT, TextureFormat::R32_FLOAT };
                const char* colorNames[] = { "RGBA8", "RGBA8_SRGB", "BGRA8", "R8", "RG8", "RGBA16F", "R32F" };
                for(size_t i = 0; i < std::size(colors); ++i) {
                    YR_LOG("[msaa] supportsFormat %-10s COLOR  1:%u 2:%u 4:%u 8:%u\n", colorNames[i],
                        unsigned(Graphics::supportsFormat(colors[i], FormatUsage::COLOR_TARGET)), unsigned(Graphics::supportsFormat(colors[i], FormatUsage::COLOR_TARGET, 2)),
                        unsigned(Graphics::supportsFormat(colors[i], FormatUsage::COLOR_TARGET, 4)), unsigned(Graphics::supportsFormat(colors[i], FormatUsage::COLOR_TARGET, 8)));
                }
                const TextureFormat depths[] = { TextureFormat::D24_UNORM_S8_UINT, TextureFormat::D32_FLOAT };
                const char* depthNames[] = { "D24S8", "D32F" };
                for(size_t i = 0; i < std::size(depths); ++i) {
                    YR_LOG("[msaa] supportsFormat %-10s DEPTH  1:%u 2:%u 4:%u 8:%u\n", depthNames[i],
                        unsigned(Graphics::supportsFormat(depths[i], FormatUsage::DEPTH_TARGET)), unsigned(Graphics::supportsFormat(depths[i], FormatUsage::DEPTH_TARGET, 2)),
                        unsigned(Graphics::supportsFormat(depths[i], FormatUsage::DEPTH_TARGET, 4)), unsigned(Graphics::supportsFormat(depths[i], FormatUsage::DEPTH_TARGET, 8)));
                }
                bool queries = !Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::SAMPLED, 4)
                    && !Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, 3)
                    && !Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::STORAGE, 4);
                if(webgpu) {
                    queries = queries && !Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, 2)
                        && Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, 4)
                        && !Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, 8)
                        && !Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::DEPTH_TARGET, 8);
                }
                if(!queries) { YR_LOG("[msaa] supportsFormat answers are wrong (SAMPLED/STORAGE/3 samples must be false; WebGPU 2/8 false, 4 true)\n"); return false; }

                // ---- 실패 길(표본 수 4 로 — 어느 백엔드든 RGBA8·D32F 4 는 됨) ----
                bool fails = true;
                {
                    RenderPassCreationOptions o = passOptions();
                    o.width = 64; o.height = 64;
                    o.sampleCount = 3;
                    fails = expectFail(o, GfxResult::INVALID_ARGUMENT, GfxReason::NONE, "3 samples") && fails;
                    o.sampleCount = 4;
                    o.color[0].load = LoadOp::LOAD;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA color LOAD") && fails;
                    o.color[0].load = LoadOp::CLEAR;
                    o.depth.store = StoreOp::STORE;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA depth STORE") && fails;
                    o.depth.store = StoreOp::DISCARD;
                    o.depth.sampledAfter = true;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA depth sampledAfter") && fails;
                    o.depth.sampledAfter = false;
                    o.depth.copySource = true;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA depth copySource") && fails;
                    o.depth.copySource = false;
                    o.depth.load = LoadOp::LOAD;
                    fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET, "MSAA depth LOAD") && fails;
                    o.depth.load = LoadOp::CLEAR;
                    if(webgpu) {
                        o.sampleCount = 8;
                        fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE, "WebGPU 8 samples") && fails;
                        o.sampleCount = 2;
                        fails = expectFail(o, GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE, "WebGPU 2 samples") && fails;
                    }
                    // 정상 4 표본 패스는 만들어지고 resolve 결과를 sampledAfter 로 꺼낼 수 있음
                    o.sampleCount = 4;
                    o.color[0].sampledAfter = true;
                    RenderPass ok4 = Graphics::createRenderPass(o);
                    if(!ok4 || !ok4.colorTarget(0) || ok4.targetLayout().samples != 4) { YR_LOG("[msaa] a valid 4-sample pass failed (%u, reason %u)\n",
                        unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); fails = false; }
                }
                if(!fails) return false;

                // ---- 셰이더·파이프라인 ----
                ShaderModuleCreationOptions vso{ msaa_vert_yrsh, msaa_vert_yrsh_size }, fso{ msaa_frag_yrsh, msaa_frag_yrsh_size };
                vs = Graphics::createShaderModule(vso);
                fs = Graphics::createShaderModule(fso);
                if(!vs || !fs) { YR_LOG("[msaa] shader modules (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if(webgpu) {   // 표본 8 파이프라인은 WebGPU 에서 MULTISAMPLE
                    TargetLayout t8 = pass.targetLayout();
                    t8.samples = 8;
                    Pipeline p8 = pipelineFor(t8, false, true);
                    if(p8 || Graphics::lastResult() != GfxResult::UNSUPPORTED || Graphics::lastReason() != GfxReason::MULTISAMPLE) {
                        YR_LOG("[msaa] WebGPU 8-sample pipeline: want UNSUPPORTED/MULTISAMPLE, got %u/%u\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                }

                // ---- 찍는 패스: 장면 ----
                main.pipeline = pipelineFor(pass.targetLayout(), false, true);
                if(!main.pipeline || !sceneMeshes(pass, &main)) return false;
                target.setRecorder(&main);

                // ---- 표본 1 판 ----
                RenderPassCreationOptions ro = passOptions();
                ro.width = W; ro.height = H;
                ro.sampleCount = 1;
                ro.color[0].copySource = true;
                refPass = Graphics::createRenderPass(ro);
                if(!refPass) { YR_LOG("[msaa] 1-sample pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                ref.pipeline = pipelineFor(refPass.targetLayout(), false, true);
                if(!ref.pipeline || !sceneMeshes(refPass, &ref)) return false;
                refNode = std::make_unique<PassGraph>(refPass, &ref);
                refCopy = Graphics::createColorCopyTarget(refPass, 0, CopyTargetKind::BUFFER);

                // ---- 알파 투 커버리지: 표본 N 과 표본 1(무시돼야 함). 깊이 없음 ----
                for(int k = 0; k < 2; ++k) {
                    RenderPassCreationOptions ao;
                    ao.width = W; ao.height = H;
                    ao.sampleCount = k == 0 ? samples : 1;
                    ao.color[0].format = TextureFormat::RGBA8_UNORM;
                    ao.color[0].clear[3] = 1.0f;
                    ao.color[0].copySource = true;
                    a2cPass[k] = Graphics::createRenderPass(ao);
                    if(!a2cPass[k]) { YR_LOG("[msaa] alpha-to-coverage pass %d (%u)\n", k, unsigned(Graphics::lastResult())); return false; }
                    a2c[k].pipeline = pipelineFor(a2cPass[k].targetLayout(), true, false);
                    if(!a2c[k].pipeline) return false;
                    const ClipConvention conv = a2cPass[k].clipConvention();
                    const float half = float(W / 2);
                    a2c[k].meshes[0] = quad(conv, 0.0f, 0.0f, half, float(H), 0.5f, 1.0f, 1.0f, 1.0f, 0.5f);
                    a2c[k].meshes[1] = quad(conv, half, 0.0f, float(W), float(H), 0.5f, 1.0f, 1.0f, 1.0f, 1.0f);
                    a2c[k].meshCount = 2;
                    if(!a2c[k].meshes[0] || !a2c[k].meshes[1]) { YR_LOG("[msaa] alpha-to-coverage meshes\n"); return false; }
                    a2cNode[k] = std::make_unique<PassGraph>(a2cPass[k], &a2c[k]);
                    a2cCopy[k] = Graphics::createColorCopyTarget(a2cPass[k], 0, CopyTargetKind::BUFFER);
                }
                if(!refCopy || !a2cCopy[0] || !a2cCopy[1]) { YR_LOG("[msaa] copy targets\n"); return false; }
                target.setPredecessor(0, refNode.get());
                target.setPredecessor(1, a2cNode[0].get());
                target.setPredecessor(2, a2cNode[1].get());

                // ---- 화면 패스(YR_MSAA_SCREEN=1) ----
                if(screenMode) {
                    screen = std::make_unique<PresentGraph>(Window::getMainWindow());
                    RenderPassCreationOptions so;
                    so.sampleCount = samples;
                    so.color[0].clear[3] = 1.0f;
                    so.depth.format = std::strcmp(backendName(), "opengles3") == 0 || std::strcmp(backendName(), "webgl") == 0
                        ? TextureFormat::D24_UNORM_S8_UINT : TextureFormat::D32_FLOAT;   // GLES·WebGL 화면 패스는 D24S8 만
                    so.depth.store = StoreOp::DISCARD;
                    screen->setPassOptions(so);
                    screenRec.vs = &vs;
                    screenRec.fs = &fs;
                    screen->setRecorder(&screenRec);
                    target.setPredecessor(3, screen.get());
                }
                return true;
            }

            ~MsaaBlock() override {
                if(node) { node->setRecorder(nullptr); }
            }

            void update(uint32_t frame) override {
                if(screen && screen->surfaceStatus() == SurfaceStatus::READY) ++screenReady;
                if(frame == 1) {
                    refNode->copyColorAfter(0, refCopy);
                    a2cNode[0]->copyColorAfter(0, a2cCopy[0]);
                    a2cNode[1]->copyColorAfter(0, a2cCopy[1]);
                }
                else if(frame == 2) {
                    own[0] = { this, 0 }; own[1] = { this, 1 }; own[2] = { this, 2 };
                    pending = 3;
                    Graphics::readback(refCopy, onOwn, &own[0]);
                    Graphics::readback(a2cCopy[0], onOwn, &own[1]);
                    Graphics::readback(a2cCopy[1], onOwn, &own[2]);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                return checkScene(r, samples, ("frame " + std::to_string(frame) + " " + std::to_string(samples) + "-sample").c_str());
            }
            bool busy() const override { return pending > 0 || done < 3; }
            bool passed() const override {
                bool ok = ownOk && done == 3;
                if(screen) {
                    YR_LOG("[msaa] screen pass: READY frames %u, recorder calls %u, recorder failed %u\n", screenReady, screenRec.calls, unsigned(screenRec.failed));
                    ok = ok && screenReady > 0 && screenRec.calls > 0 && !screenRec.failed;
                }
                return ok;
            }

        private:
            struct Own { MsaaBlock* self; int which; };

            uint32_t samples = 4;
            bool screenMode = false;
            bool glFamily = false;
            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            ShaderModule vs, fs;
            MeshRecorder main, ref, a2c[2];
            RenderPass refPass, a2cPass[2];
            std::unique_ptr<PassGraph> refNode, a2cNode[2];
            CopyTarget refCopy, a2cCopy[2];
            std::unique_ptr<PresentGraph> screen;
            ScreenRecorder screenRec;
            uint32_t screenReady = 0;
            Own own[3];
            int pending = 0, done = 0;
            bool ownOk = true;

            static bool expectFail(const RenderPassCreationOptions& o, GfxResult result, GfxReason reason, const char* what) {
                RenderPass p = Graphics::createRenderPass(o);
                const bool ok = !p && Graphics::lastResult() == result && Graphics::lastReason() == reason;
                YR_LOG("[msaa] fail path %-24s: %s (result %u, reason %u)\n", what, ok ? "ok" : "WRONG", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return ok;
            }

            Pipeline pipelineFor(const TargetLayout& targets, bool alphaToCoverage, bool depth) const {
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 4, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                p.vertexShader = &vs; p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.depthStencil.depthTest = depth;
                p.depthStencil.depthWrite = depth;
                p.alphaToCoverage = alphaToCoverage;
                p.targets = targets;
                Pipeline out = Graphics::createPipeline(p);
                if(!out && targets.samples != 8) { YR_LOG("[msaa] pipeline (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
                return out;
            }

        public:
            /// 삼각형 꼭짓점(픽셀, 왼쪽 위 원점). 가장자리가 픽셀 격자·표본 위치에 걸치지 않게 소수를 섞음.
            /// GPU 는 꼭짓점을 부분 픽셀 격자(보통 1/256)에 맞추므로 CPU 기준과 같게 1/256 격자 위에 둡니다.
            static void triangle(uint32_t W, uint32_t H, float out[3][2]) {
                out[0][0] = 0.063f * float(W) + 0.3137f; out[0][1] = 0.085f * float(H) + 0.7071f;
                out[1][0] = 0.94f * float(W) + 0.1414f;  out[1][1] = 0.25f * float(H) + 0.2236f;
                out[2][0] = 0.31f * float(W) + 0.6180f;  out[2][1] = 0.92f * float(H) + 0.4142f;
                for(int i = 0; i < 3; ++i) for(int c = 0; c < 2; ++c) out[i][c] = std::round(out[i][c] * 256.0f) / 256.0f;
            }

            static Mesh triangleMesh(ClipConvention conv, uint32_t W, uint32_t H, float depth, float gray) {
                float t[3][2];
                triangle(W, H, t);
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                const bool zm1 = conv == ClipConvention::Z_MINUS1 || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                Vtx v[3];
                for(int i = 0; i < 3; ++i) {
                    const float yc = 1.0f - 2.0f * t[i][1] / float(H);
                    v[i] = { { 2.0f * t[i][0] / float(W) - 1.0f, flipY ? -yc : yc, zm1 ? 2.0f * depth - 1.0f : depth, 1.0f }, { gray, gray, gray, 1.0f } };
                }
                MeshCreationOptions mo;
                mo.vertices = v; mo.vertexCount = 3; mo.vertexStride = sizeof(Vtx);
                return Graphics::createMesh(mo);
            }

            static Mesh quadMesh(ClipConvention conv, uint32_t W, uint32_t H, float x0, float y0, float x1, float y1, float depth,
                                 float r, float g, float b, float a) {
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                const bool zm1 = conv == ClipConvention::Z_MINUS1 || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                Vtx v[4];
                for(int i = 0; i < 4; ++i) {
                    const float px = (i & 1) ? x1 : x0, py = (i & 2) ? y1 : y0;
                    const float yc = 1.0f - 2.0f * py / float(H);
                    v[i] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, zm1 ? 2.0f * depth - 1.0f : depth, 1.0f }, { r, g, b, a } };
                }
                const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                MeshCreationOptions mo;
                mo.vertices = v; mo.vertexCount = 4; mo.vertexStride = sizeof(Vtx);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

        private:
            Mesh quad(ClipConvention conv, float x0, float y0, float x1, float y1, float depth, float r, float g, float b, float a) const {
                return quadMesh(conv, W, H, x0, y0, x1, y1, depth, r, g, b, a);
            }

            /// 삼각형(앞, 깊이 0.8, 흰색)을 먼저, 뒤 사각형(깊이 0.2, 회색)을 다음에.
            bool sceneMeshes(const RenderPass& pass, MeshRecorder* rec) const {
                const ClipConvention conv = pass.clipConvention();
                rec->meshes[0] = triangleMesh(conv, W, H, 0.8f, float(FRONT) / 255.0f);
                rec->meshes[1] = quad(conv, 0.0f, 0.0f, float(W), float(H), 0.2f, float(BACK) / 255.0f, float(BACK) / 255.0f, float(BACK) / 255.0f, 1.0f);
                rec->meshCount = 2;
                if(!rec->meshes[0] || !rec->meshes[1]) { YR_LOG("[msaa] scene meshes\n"); return false; }
                return true;
            }

            /// 표본이 삼각형 안인가. 가장자리 위에 정확히 놓이면(채움 규칙에 달림) *tie 를 켭니다.
            static bool inside(const float t[3][2], float x, float y, bool* tie = nullptr) {
                double s[3];
                for(int i = 0; i < 3; ++i) {
                    const float* a = t[i];
                    const float* b = t[(i + 1) % 3];
                    s[i] = (double(b[0]) - a[0]) * (double(y) - a[1]) - (double(b[1]) - a[1]) * (double(x) - a[0]);
                    if(tie && s[i] == 0.0) *tie = true;
                }
                return (s[0] > 0 && s[1] > 0 && s[2] > 0) || (s[0] < 0 && s[1] < 0 && s[2] < 0);
            }

            /// 찍은 장면을 CPU 기준과 비교합니다(n 은 그 패스의 표본 수).
            bool checkScene(const ReadbackResult& r, uint32_t n, const char* what) const {
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[msaa] %s: result %u %ux%u format %u\n", what, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const float (*pos)[2] = n == 1 ? POS1 : n == 2 ? POS2 : n == 4 ? POS4 : POS8;
                float t[3][2];
                triangle(W, H, t);
                const bool standard = !glFamily || n == 1;   // 표본 1 은 어느 백엔드든 픽셀 중심
                const int tol = standard ? 1 : int((FRONT - BACK) * 2 / n) + 1;
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t badInner = 0, badEdge = 0, edges = 0, partial = 0, partialMid = 0;
                int worst = 0;
                for(uint32_t y = 0; y < H; ++y) {
                    for(uint32_t x = 0; x < W; ++x) {
                        int corners = 0;
                        for(int c = 0; c < 4; ++c) corners += inside(t, float(x + (c & 1)), float(y + (c >> 1))) ? 1 : 0;
                        bool vertex = false;
                        for(int i = 0; i < 3; ++i) vertex = vertex || (uint32_t(t[i][0]) == x && uint32_t(t[i][1]) == y);
                        uint32_t k = 0;
                        bool tie = false;
                        for(uint32_t s = 0; s < n; ++s) k += inside(t, float(x) + pos[s][0], float(y) + pos[s][1], &tie) ? 1 : 0;
                        const uint8_t* g = p + (size_t(y) * W + x) * 4;
                        const bool edge = vertex || (corners != 0 && corners != 4);
                        if(!edge) {
                            const uint32_t want = corners == 4 ? FRONT : BACK;
                            if(g[0] != want || g[1] != want || g[2] != want || g[3] != 255) {
                                if(badInner < 3) YR_LOG("[msaa] %s: inner (%u,%u) got %u %u %u %u want %u\n", what, x, y, g[0], g[1], g[2], g[3], want);
                                ++badInner;
                            }
                            continue;
                        }
                        ++edges;
                        const int want = int(std::lround(double(FRONT * k + BACK * (n - k)) / double(n)));
                        const int e = std::abs(int(g[0]) - want);
                        worst = e > worst ? e : worst;
                        const int tieTol = tie ? int((FRONT - BACK) / n) + 1 : 0;   // 가장자리 위 표본은 채움 규칙에 따라 하나 차이
                        if(e > tol + tieTol || g[0] != g[1] || g[0] != g[2]) {
                            if(badEdge < 3) YR_LOG("[msaa] %s: edge (%u,%u) got %u %u %u want %d (k %u)\n", what, x, y, g[0], g[1], g[2], want, k);
                            ++badEdge;
                        }
                        if(k != 0 && k != n) {
                            ++partial;
                            if(g[0] > BACK && g[0] < FRONT) ++partialMid;
                        }
                    }
                }
                // 표본이 여럿이면 덮임이 일부인 가장자리 픽셀은 중간값이어야 함(GL 계열은 절반 넘게 — 표본 위치가 다르므로)
                const bool mixed = n == 1 || (standard ? partialMid == partial : partialMid * 2 > partial);
                YR_LOG("[msaa] %s: inner bad %u, edge pixels %u bad %u (max err %d, tol %d), partly covered %u of which in-between %u\n",
                    what, badInner, edges, badEdge, worst, tol, partial, partialMid);
                return badInner == 0 && badEdge == 0 && mixed;
            }

            bool checkA2C(const ReadbackResult& r, bool multisampled) const {
                const char* what = multisampled ? "alpha-to-coverage N" : "alpha-to-coverage 1";
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[msaa] %s: result %u %ux%u format %u\n", what, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                const uint32_t half = W / 2;
                double leftSum = 0;
                uint32_t leftMin = 255, leftMax = 0, rightBad = 0;
                for(uint32_t y = 0; y < H; ++y) {
                    for(uint32_t x = 0; x < W; ++x) {
                        const uint8_t v = p[(size_t(y) * W + x) * 4];
                        if(x < half) {
                            leftSum += v;
                            leftMin = v < leftMin ? v : leftMin;
                            leftMax = v > leftMax ? v : leftMax;
                        }
                        else if(v != 255) ++rightBad;
                    }
                }
                const double mean = leftSum / double(half * H);
                YR_LOG("[msaa] %s: left (alpha 0.5) mean %.1f min %u max %u, right (alpha 1) not 255: %u\n", what, mean, leftMin, leftMax, rightBad);
                if(rightBad) return false;
                if(multisampled && samples > 1) return mean >= 64.0 && mean <= 192.0;
                return leftMin == 255;   // 표본 1: 무시(알파는 커버리지에 들지 않음)
            }

            static void onOwn(const ReadbackResult& r, void* user) {
                Own* o = static_cast<Own*>(user);
                MsaaBlock* s = o->self;
                --s->pending;
                ++s->done;
                bool ok = false;
                switch(o->which) {
                    case 0: ok = s->checkScene(r, 1, "1-sample reference"); break;
                    case 1: ok = s->checkA2C(r, true); break;
                    case 2: ok = s->checkA2C(r, false); break;
                    default: YR_DEBUG_ALERT("msaa: unknown readback"); break;
                }
                if(!ok) { s->ownOk = false; }
            }
        };

        void ScreenRecorder::record(RenderPass& pass) {
            ++calls;
            const TargetLayout t = pass.targetLayout();
            if(!pipeline || t != built || pass.width() != builtW || pass.height() != builtH) {
                built = t;
                builtW = pass.width();
                builtH = pass.height();
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 4, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                p.vertexShader = vs; p.fragmentShader = fs;
                p.cullMode = Culling::NONE;
                p.depthStencil.depthTest = true;
                p.depthStencil.depthWrite = true;
                p.targets = t;
                pipeline = Graphics::createPipeline(p);
                const ClipConvention conv = pass.clipConvention();
                tri = MsaaBlock::triangleMesh(conv, builtW, builtH, 0.8f, float(FRONT) / 255.0f);
                back = MsaaBlock::quadMesh(conv, builtW, builtH, 0.0f, 0.0f, float(builtW), float(builtH), 0.2f,
                    float(BACK) / 255.0f, float(BACK) / 255.0f, float(BACK) / 255.0f, 1.0f);
                if(!pipeline || !tri || !back) {
                    YR_LOG("[msaa] screen pipeline/meshes (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    failed = true;
                    return;
                }
            }
            pass.bindPipeline(pipeline);
            pass.draw(&tri);
            pass.draw(&back);
        }
    }

    GpuTestBlock* createMsaaBlock() { return new MsaaBlock; }
}
