// chainmsaa 블록(spec-04q G9c): 사슬 MSAA — 표본 4 사슬(서브패스 0 HDR → 서브패스 1 표본마다 톤 매핑)의 결과를 셰이더 resolve 판(기준)과
// 견주고, 지원 질의·거절 길을 봅니다. 크기 256x144, 찍는 프레임 2.
//   사슬  첨부 0 RGBA16F(HDR, 사슬 안에서만 — 지움 색 B = (0.02, 0.1, 0.3)), 첨부 1 RGBA8_UNORM(sampledAfter·STORE — 사슬 끝 평균 resolve),
//         sampleCount 4. 서브패스 0 이 기운 삼각형을 정점 색 A = (4, 0.5, 0.05)(HDR)로 그리고(msaa.vert·msaa.frag), 서브패스 1 은 ToneMapper
//         (곡선 NONE·노출 1 — 자르기 + sRGB 인코딩)가 tonemap_input_ms 판으로 표본마다 톤 매핑합니다. 블록 타깃은 결과를 그대로 옮김(subpass_blit).
//   기준  같은 삼각형을 표본 4 보통 패스(RGBA8_UNORM, 평균 resolve)에 이미 톤 매핑·인코딩한 색 e(A)·지움 e(B)로 그림 — 표본마다 HDR 이 A 나 B
//         뿐이라 표본마다 톤 매핑한 뒤의 평균과 같은 값입니다. 모든 픽셀에서 |사슬 − 기준| ≤ 1/255(표본마다 양자화 경계).
//   뜻    가장자리에 빨강이 e(B).r 보다 크고 253 보다 작은 픽셀이 20 이상 — resolve 뒤에 톤 매핑하면 빨강 HDR 평균이 1 이상이라 255 가 됨.
//   거절  표본 4 사슬 서브패스 1 에 보통 입력 판(subpass_tone.frag)·표본 1 사슬에 다중 표본 판(tonemap_input_ms) 파이프라인 → MISMATCH·
//         INPUT_ATTACHMENTS. 결과 SAMPLE_ZERO → UNSUPPORTED·RESOLVE_MODE, keepSamples·깊이 결과 → UNSUPPORTED·MULTISAMPLE_TARGET.
//   없음  GfxFeature::CHAIN_MULTISAMPLE 이 거짓이면 표본 4 사슬이 UNSUPPORTED·CHAIN_MULTISAMPLE 인지만 보고, GLES(fetch 길 — G9c-c)는
//         notImplemented, 그 밖(WebGL2 — 다중 표본 텍스처 없음, 표본 단위 셰이딩 없는 장치)은 skipped.
//   꼭짓점 TRI 는 화면 위가 +y 인 NDC 를 패스의 클립 규약으로 옮겨 넣음(백엔드 사이 같은 그림).
//   YR_CHAIN_UNMERGED=1(Vulkan)이면 엮지 않는 판(서브패스마다 렌더 패스)으로 같은 검사.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "msaa_vert_yrsh.h"
#include "msaa_frag_yrsh.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "subpass_tone_frag_yrsh.h"
#include "scene/tonemap_input_ms_frag_yrsh.h"

#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr uint32_t SAMPLES = 4;
        constexpr float HDR_A[3] = { 4.0f, 0.5f, 0.05f }, HDR_B[3] = { 0.02f, 0.1f, 0.3f };
        constexpr float TRI[3][2] = { { -0.8f, -0.7f }, { 0.9f, -0.2f }, { -0.3f, 0.85f } };

        float encodeSrgb(float c) {
            c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
            return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        }

        class ChainMsaaBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~ChainMsaaBlock() override {
                tone.clearTarget();
                if (node) { node->setRecorder(nullptr); }
                if (sub0) { sub0->setRecorder(nullptr); }
                if (refNode) { refNode->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W != 256 || H != 144) { YR_LOG("[chainmsaa] size must be 256x144\n"); return false; }
                const bool supported = Graphics::supports(GfxFeature::CHAIN_MULTISAMPLE);
                const RenderPassChainCreationOptions co = chainOptions(SAMPLES);
                if (!supported) {
                    RenderPassChain c = Graphics::createRenderPassChain(co);
                    refusedOk = !c && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::CHAIN_MULTISAMPLE;
                    YR_LOG("[chainmsaa] CHAIN_MULTISAMPLE false on %s: 4-sample chain refused %d\n", backendName(), int(refusedOk));
                    // GLES 의 fetch 길은 아직 안 함(spec-04q G9c-c), WebGL2 는 다중 표본 텍스처가 없어 늘 거짓(장치에 없음)
                    if (std::strcmp(backendName(), "opengles3") == 0) { GpuTest::notImplemented("chain MSAA (spec-04q G9c-c)"); }
                    else { GpuTest::skipped("CHAIN_MULTISAMPLE"); }
                    unsupported = true;
                    target.setRecorder(this);
                    return true;
                }
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[chainmsaa] chain (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                YR_LOG("[chainmsaa] %s: 4-sample chain merged %u\n", backendName(), unsigned(chain.merged()));
                // 셰이더·파이프라인
                ShaderModuleCreationOptions vso{ msaa_vert_yrsh, msaa_vert_yrsh_size }, fso{ msaa_frag_yrsh, msaa_frag_yrsh_size };
                vs = Graphics::createShaderModule(vso);
                fs = vs ? Graphics::createShaderModule(fso) : ShaderModule();
                ShaderModuleCreationOptions fvo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size }, bo{ subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size };
                fullVs = fs ? Graphics::createShaderModule(fvo) : ShaderModule();
                blitFs = fullVs ? Graphics::createShaderModule(bo) : ShaderModule();
                if (!blitFs) { YR_LOG("[chainmsaa] shaders (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                chainTriangle = makeTrianglePipeline(chain.pass(0).targetLayout());
                // 사슬 노드: 서브패스 0(삼각형) → 서브패스 1(ToneMapper)
                sub0 = makeUnique<SubpassGraph>(chain, 0u, &sub0Recorder);
                sub1 = makeUnique<SubpassGraph>(chain, 1u);
                sub1->setPredecessor(1, sub0.get());
                if (!tone.create() || !tone.setTarget(sub1.get(), 0)) { YR_LOG("[chainmsaa] ToneMapper\n"); return false; }
                tone.setCurve(ToneMapCurve::NONE);
                tone.setExposure(1.0f);
                // 기준: 표본 4 보통 패스(평균 resolve)
                RenderPassCreationOptions ro;
                ro.width = W;
                ro.height = H;
                ro.sampleCount = SAMPLES;
                ro.color[0].format = TextureFormat::RGBA8_UNORM;
                ro.color[0].copySource = true;
                for (int c = 0; c < 3; ++c) { ro.color[0].clear[c] = encodeSrgb(HDR_B[c]); }
                ro.color[0].clear[3] = 1.0f;
                RenderPass refPass = Graphics::createRenderPass(ro);
                refTriangle = refPass ? makeTrianglePipeline(refPass.targetLayout()) : Pipeline();
                if (!chainTriangle || !refTriangle) { YR_LOG("[chainmsaa] triangle pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                if (!makeTriangle(&chainMesh, HDR_A, false, chain.pass(0).clipConvention()) || !makeTriangle(&refMesh, HDR_A, true, refPass.clipConvention())) { YR_LOG("[chainmsaa] meshes\n"); return false; }
                sub0Recorder.pipeline = &chainTriangle;
                sub0Recorder.mesh = &chainMesh;
                refRecorder.pipeline = &refTriangle;
                refRecorder.mesh = &refMesh;
                refNode = makeUnique<PassGraph>(refPass, &refRecorder);
                refCopy = Graphics::createColorCopyTarget(refPass, 0, CopyTargetKind::BUFFER);
                if (!refCopy) { YR_LOG("[chainmsaa] copy target\n"); return false; }
                // 찍는 패스: 사슬 결과(첨부 1) 그대로
                PipelineCreationOptions bp;
                bp.vertexShader = &fullVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = target.getPass().targetLayout();
                blit = Graphics::createPipeline(bp);
                const Texture result = chain.colorTarget(1);
                const Texture* ts[2] = { &result, &result };
                ShaderResourceSetCreationOptions so;
                so.shader = &blitFs;
                so.set = 0;
                so.textures = ts;
                so.textureCount = 2;
                blitSet = blit && result ? Graphics::createShaderResourceSet(so) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[chainmsaa] blit (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                rejectOk = checkRejections();
                target.setPredecessor(0, sub1.get());
                target.setPredecessor(1, refNode.get());
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (unsupported) { return; }
                if (frame == 1) { refNode->copyColorAfter(0, refCopy); }
                if (frame == 2) {
                    pending = 1;
                    Graphics::readback(refCopy, onRef, this);
                }
            }

            void record(RenderPass& pass) override {
                if (unsupported) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                d.count = 3;
                const int32_t half = int32_t(W);
                d.push = &half;
                d.pushSize = sizeof(half);
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[chainmsaa] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                if (frame == 2 && !unsupported) { copyRgba8(r, &gpu); }
                return true;
            }

            bool busy() const override { return pending > 0; }

            bool passed() const override {
                if (unsupported) { return refusedOk; }
                if (gpu.size() != size_t(W) * H * 4 || ref.size() != size_t(W) * H * 4) { YR_LOG("[chainmsaa] readback missing\n"); return false; }
                uint32_t bad = 0, edge = 0, maxDiff = 0;
                const int eB = int(std::nearbyint(encodeSrgb(HDR_B[0]) * 255.0f));
                for (size_t i = 0; i < size_t(W) * H; ++i) {
                    for (int c = 0; c < 3; ++c) {
                        const int d = std::abs(int(gpu[i * 4 + c]) - int(ref[i * 4 + c]));
                        maxDiff = d > int(maxDiff) ? uint32_t(d) : maxDiff;
                        if (d > 1) {
                            if (bad < 3) { YR_LOG("[chainmsaa] pixel (%zu, %zu) ch %d: chain %u reference %u\n", i % W, i / W, c, gpu[i * 4 + c], ref[i * 4 + c]); }
                            ++bad;
                        }
                    }
                    const int red = gpu[i * 4];
                    if (red > eB + 2 && red < 253) { ++edge; }
                }
                const bool ok = bad == 0 && edge >= 20 && rejectOk;
                YR_LOG("[chainmsaa] vs shader-resolve reference: over 1/255 %u (max %u), per-sample edge pixels %u, rejections %s — %s\n", bad, maxDiff, edge,
                       rejectOk ? "ok" : "WRONG", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            struct TriangleRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                const Mesh* mesh = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.mesh = mesh;
                    d.count = 3;
                    pass.record(d);
                }
            };
            struct Vtx { float clip[4]; float color[4]; };

            RenderPassChainCreationOptions chainOptions(uint32_t samples) const {
                RenderPassChainCreationOptions co;
                co.width = W;
                co.height = H;
                co.sampleCount = samples;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                for (int c = 0; c < 3; ++c) { co.color[0].clear[c] = HDR_B[c]; }
                co.color[0].clear[3] = 1.0f;
                co.color[1].format = TextureFormat::RGBA8_UNORM;
                co.color[1].load = LoadOp::DONT_CARE;
                co.color[1].store = StoreOp::STORE;
                co.color[1].sampledAfter = true;
                co.subpasses[0].colorMask = 0x1;
                co.subpasses[1].colorMask = 0x2;
                co.subpasses[1].inputMask = 0x1;
                co.subpassCount = 2;
                return co;
            }

            Pipeline makeTrianglePipeline(const TargetLayout& layout) {
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 4, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                p.vertexShader = &vs; p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.targets = layout;
                return Graphics::createPipeline(p);
            }

            /// TRI 는 화면 위가 +y 인 NDC — 패스의 클립 규약으로 옮김(백엔드 사이 같은 그림, msaa 블록과 같음).
            bool makeTriangle(Mesh* out, const float* hdr, bool encoded, ClipConvention conv) {
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                Vtx v[3];
                for (int i = 0; i < 3; ++i) {
                    v[i] = { { TRI[i][0], flipY ? -TRI[i][1] : TRI[i][1], 0.5f, 1.0f }, { 0, 0, 0, 1 } };
                    for (int c = 0; c < 3; ++c) { v[i].color[c] = encoded ? encodeSrgb(hdr[c]) : hdr[c]; }
                }
                MeshCreationOptions mo;
                mo.vertices = v; mo.vertexCount = 3; mo.vertexStride = sizeof(Vtx);
                *out = Graphics::createMesh(mo);
                return static_cast<bool>(*out);
            }

            bool checkRejections() {
                bool ok = true;
                // 표본 4 사슬 서브패스 1 에 보통 입력 판
                ShaderModuleCreationOptions to{ subpass_tone_frag_yrsh, subpass_tone_frag_yrsh_size };
                ShaderModule plain = Graphics::createShaderModule(to);
                PipelineCreationOptions p;
                p.vertexShader = &fullVs;
                p.fragmentShader = &plain;
                p.cullMode = Culling::NONE;
                p.targets = chain.pass(1).targetLayout();
                Pipeline bad = plain ? Graphics::createPipeline(p) : Pipeline();
                const bool plainRejected = !bad && Graphics::lastResult() == GfxResult::MISMATCH && Graphics::lastReason() == GfxReason::INPUT_ATTACHMENTS;
                // 표본 1 사슬에 다중 표본 판
                RenderPassChain one = Graphics::createRenderPassChain(chainOptions(1));
                ShaderModuleCreationOptions mo{ tonemap_input_ms_frag_yrsh, tonemap_input_ms_frag_yrsh_size };
                ShaderModule msm = Graphics::createShaderModule(mo);
                p.fragmentShader = &msm;
                p.targets = one ? one.pass(1).targetLayout() : TargetLayout();
                Pipeline bad2 = one && msm ? Graphics::createPipeline(p) : Pipeline();
                const bool msRejected = one && msm && !bad2 && Graphics::lastResult() == GfxResult::MISMATCH && Graphics::lastReason() == GfxReason::INPUT_ATTACHMENTS;
                // 결과 SAMPLE_ZERO, keepSamples, 깊이 결과
                RenderPassChainCreationOptions co = chainOptions(SAMPLES);
                co.color[1].resolve = ColorResolve::SAMPLE_ZERO;
                RenderPassChain z = Graphics::createRenderPassChain(co);
                const bool zeroRejected = !z && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::RESOLVE_MODE;
                co = chainOptions(SAMPLES);
                co.color[0].keepSamples = true;
                RenderPassChain k = Graphics::createRenderPassChain(co);
                const bool keepRejected = !k && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::MULTISAMPLE_TARGET;
                co = chainOptions(SAMPLES);
                co.depth.format = TextureFormat::D32_FLOAT;
                co.depth.sampledAfter = true;
                co.subpasses[0].depth = SubpassDepth::READ_WRITE;
                RenderPassChain dz = Graphics::createRenderPassChain(co);
                const bool depthRejected = !dz && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::MULTISAMPLE_TARGET;
                ok = plainRejected && msRejected && zeroRejected && keepRejected && depthRejected;
                YR_LOG("[chainmsaa] rejections: plain-in-MS %d MS-in-1 %d SAMPLE_ZERO %d keepSamples %d depth result %d\n", int(plainRejected), int(msRejected),
                       int(zeroRejected), int(keepRejected), int(depthRejected));
                return ok;
            }

            void copyRgba8(const ReadbackResult& r, Array<uint8_t>* out) const {
                *out = Array<uint8_t>(size_t(W) * H * 4);
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < H; ++y) std::memcpy(&(*out)[size_t(y) * W * 4], p + size_t(y) * r.rowBytes, size_t(W) * 4);
            }

            static void onRef(const ReadbackResult& r, void* user) {
                ChainMsaaBlock* self = static_cast<ChainMsaaBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[chainmsaa] reference readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                self->copyRgba8(r, &self->ref);
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, pending = 0;
            bool unsupported = false, refusedOk = false, rejectOk = false;
            RenderPassChain chain;
            UniquePtr<SubpassGraph> sub0, sub1;
            UniquePtr<PassGraph> refNode;
            TriangleRecorder sub0Recorder, refRecorder;
            ToneMapper tone;
            ShaderModule vs, fs, fullVs, blitFs;
            Pipeline chainTriangle, refTriangle, blit;
            ShaderResourceSet blitSet;
            Mesh chainMesh, refMesh;
            CopyTarget refCopy;
            Array<uint8_t> gpu, ref;
        };
    }

    GpuTestBlock* createChainMsaaBlock() { return new ChainMsaaBlock; }
}
