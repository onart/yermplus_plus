// gpucapturedata 블록(spec-65 FC2): 캡처가 담은 자원의 바이트가 답과 같은지 봅니다(파일은 임시 폴더에 쓰고 지움). 읽기는 JSON 의 "contents" 와 .bin.
//   장면  fd_early(prepare 앞에 만든 패스) · fd_fill(색 16x16, 병렬 표시) · fd_depth(깊이만 16x16) · fd_texture(2D 배열의 층 1 밉 1 에 그림) ·
//         fd_msaa(표본 4, 지우기만) · fd_sub0·fd_sub1(사슬: HDR 버림 → LDR 남음) · fd_compute(저장 버퍼에 씀) → 찍는 패스 fd_target(유니폼 둘·
//         텍스처·메시를 묶어 그림, 간접 그리기)
//   A     captureFrame + 고른 이름 셋(텍스처·메시·저장 버퍼): 노드마다 타깃, 묶은 유니폼 칸, 고른 자원, 간접 인자
//   B     captureResource 를 포맷·꼴마다(정수·실수·3D·큐브·압축·고정 메시·저장 버퍼·빈 핸들)
//   C     노드를 고르고 상한을 좁게: 고른 노드만, 넘는 것은 까닭
//   D     begin/end + attach, contents 거짓: 붙인 것만 담김
// 스위치를 끈 판은 새 함수가 모두 GPU_CAPTURE_BUILD_OFF 인지 보고 끝냅니다. 고리가 아직 없는 백엔드(FC3)는 notImplemented.
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_capture.h"
#include "../../src/core/yr_json.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_unique_ptr.h"
#include "capturedata_frag_yrsh.h"
#include "drawindirect_frag_yrsh.h"
#include "drawindirect_mesh_vert_yrsh.h"
#include "drawindirect_null_vert_yrsh.h"
#include "readbackorder_stamp_comp_yrsh.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_hdr_frag_yrsh.h"
#include "subpass_tone_frag_yrsh.h"
#include "texturetarget_depth_frag_yrsh.h"
#include "texturetarget_fill_frag_yrsh.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t SIZE = 16;   // 작은 타깃들의 한 변

        class GpuCaptureDataBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                static const char* const HOOKED[] = { "vulkan", "webgl", "gles3" };
                for (const char* b : HOOKED) { hooked = hooked || std::strcmp(backendName(), b) == 0; }
                for (const char* name : { "a", "b", "c", "d" }) { paths.pushBack(tempPath(name)); }
#if !YR_GPU_CAPTURE
                (void)target;
                hooked = false;
#else
                if (!hooked) { GpuTest::notImplemented("gpu_capture"); }
                RenderPass early = colorPass();
                want(GpuCapture::prepare() == GfxReason::NONE, "prepare");
                return early && buildScene(target, early) && buildResources();
#endif
                return true;
            }

            void update(uint32_t frame) override {
                if (finished) { return; }
#if !YR_GPU_CAPTURE
                (void)frame;
                const uint32_t bytes = 0;
                want(GpuCapture::prepare() == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: prepare");
                want(GpuCapture::captureResource(Texture(), paths[0]) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: captureResource(Texture)");
                want(GpuCapture::captureResource(StorageBuffer(), paths[0]) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: captureResource(StorageBuffer)");
                want(GpuCapture::captureResource(Mesh(), paths[0]) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: captureResource(Mesh)");
                want(GpuCapture::attach("x", &bytes, 4) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: attach");
                finished = true;
#else
                if (!hooked) { finished = true; return; }
                if (frame < 3) { return; }
                GfxReason r = GfxReason::NONE;
                if (waiting) {
                    if (!GpuCapture::isDone(&r)) {
                        if (frame > openedAt + 600) { want(false, "never closed"); finished = true; }
                        return;
                    }
                    waiting = false;
                    want(r == GfxReason::NONE, "capture result");
                    checkStep();
                    ++step;
                }
                openedAt = frame;
                waiting = true;
                if (step == 0) {
                    static const char* const NAMES[] = { "fd_layers", "fd_mesh", "fd_stamp" };
                    GpuCaptureOptions o;
                    o.resources = NAMES;
                    o.resourceCount = 3;
                    want(GpuCapture::captureFrame(paths[0], 1, o) == GfxReason::NONE, "arm A");
                }
                else if (step <= images.size()) { want(GpuCapture::captureResource(images[step - 1].texture, paths[1]) == GfxReason::NONE, "B texture"); }
                else if (step == images.size() + 1) { want(GpuCapture::captureResource(fixedMesh, paths[1]) == GfxReason::NONE, "B mesh"); }
                else if (step == images.size() + 2) { want(GpuCapture::captureResource(stamp, paths[1]) == GfxReason::NONE, "B buffer"); }
                else if (step == images.size() + 3) {
                    static const char* const NODES[] = { "fd_fill", "fd_depth" };
                    GpuCaptureOptions o;
                    o.nodes = NODES;
                    o.nodeCount = 2;
                    o.maxBytes = SIZE * SIZE * 4;   // 색 하나만 듦
                    want(GpuCapture::begin(paths[2], o) == GfxReason::NONE, "begin C");   // 찍을 프레임이 지나면 틀이 그래프를 돌리지 않아 직접
                    for (UniquePtr<GfxGraph>& n : nodes) { n->run(0); }
                    want(GpuCapture::end() == GfxReason::NONE, "end C");
                }
                else if (step == images.size() + 4) {
                    GpuCaptureOptions o;
                    o.contents = false;
                    const uint8_t pixels[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
                    want(GpuCapture::attach("early", pixels, 8) == GfxReason::GPU_CAPTURE_NOT_OPEN, "attach without a capture");
                    want(GpuCapture::begin(paths[3], o) == GfxReason::NONE, "begin D");
                    want(GpuCapture::attach("fd_answer", pixels, 8, TextureFormat::RGBA8_UNORM, 2, 1) == GfxReason::NONE, "attach");
                    if (nodes.size()) { nodes[0]->run(0); }
                    want(GpuCapture::end() == GfxReason::NONE, "end D");
                }
                else {
                    waiting = false;
                    finished = true;
                }
#endif
            }

            bool busy() const override { return !finished; }

            bool passed() const override {
                for (const String& p : paths) {
                    std::remove(p.cStr());
                    std::remove(binOf(p).cStr());
                }
                YR_LOG("[gpucapturedata] %s: %u checks, %u failed\n", backendName(), checks, wrong);
                return finished && wrong == 0;
            }

        private:
            struct Drawer final : PassRecorder {
                Pipeline pipeline;
                ShaderResourceSet set;
                float push[4] = {};
                bool hasPush = false;
                void record(RenderPass& pass) override {
                    if (!pipeline) { return; }
                    DrawItem d;
                    d.pipeline = &pipeline;
                    if (set) { d.sets[0] = &set; }
                    d.count = 3;
                    if (hasPush) {
                        d.push = push;
                        d.pushSize = sizeof(push);
                    }
                    pass.record(d);
                }
            };

            struct TargetRecorder final : PassRecorder {
                Pipeline pipeline, nullPipeline;
                ShaderResourceSet set;
                Mesh mesh;
                StorageBuffer args;
                void record(RenderPass& pass) override {
                    const float push[8] = { 0.5f, 0.25f, 0, 1, -1, 1, 0, 0 }, right[8] = { 0, 0, 1, 1, 0.5f, 0.5f, 0, 0 };
                    const uint32_t slot = 2;
                    pass.bindPipeline(pipeline);
                    pass.bindSet(0, set, &slot, 1);
                    pass.push(push, sizeof(push));
                    pass.draw(&mesh);
                    pass.draw(&mesh, 0, 3);   // 같은 노드에서 두 번 써도 내용은 하나
                    if (args) {
                        pass.bindPipeline(nullPipeline);
                        pass.push(right, sizeof(right));
                        pass.drawIndirect(nullptr, args, sizeof(DrawIndirectArgs));
                    }
                }
            };

            struct StampRecorder final : ComputeRecorder {
                ComputePipeline pipe;
                ShaderResourceSet set;
                void record(ComputePass& pass) override {
                    const uint32_t push[4] = { 77, 0, 0, 0 };
                    pass.bindPipeline(pipe);
                    pass.bindSet(0, set);
                    pass.push(push, sizeof(push));
                    pass.dispatch(1);
                }
            };

            /// captureResource 로 볼 텍스처. data 는 createTexture 에 준 그대로(층마다 밉 0, 1, … / 3D 는 밉마다 조각들).
            struct Image {
                Texture texture;
                const char* name;
                const char* format;
                uint32_t width, height, layers, depth, mips, texelBytes;   // texelBytes 0 = 압축(까닭만)
                Array<uint8_t> data;
            };

            static bool failed(const char* what) {
                YR_LOG("[gpucapturedata] %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return false;
            }

            static RenderPass colorPass() {
                RenderPassCreationOptions o;
                o.width = o.height = SIZE;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return Graphics::createRenderPass(o);
            }

            static bool pipelineOf(Pipeline* out, const ShaderModule& vs, const ShaderModule& fs, const TargetLayout& layout) {
                PipelineCreationOptions p;
                p.vertexShader = &vs;
                p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.targets = layout;
                if (layout.depthStencil != TextureFormat::NONE) {
                    p.depthStencil.depthTest = true;
                    p.depthStencil.depthWrite = true;
                    p.depthStencil.comparison = CompareOp::ALWAYS;
                }
                *out = Graphics::createPipeline(p);
                return bool(*out);
            }

            PassGraph* addNode(const RenderPass& pass, Drawer* drawer, const char* name) {
                auto n = makeUnique<PassGraph>(pass, drawer);
                n->setDebugName(name);
                PassGraph* raw = n.get();
                nodes.pushBack(UniquePtr<GfxGraph>(n.release()));
                return raw;
            }

            bool buildScene(PassGraph& target, const RenderPass& early) {
                const ShaderModuleCreationOptions sources[] = {
                    { subpass_full_vert_yrsh, subpass_full_vert_yrsh_size }, { texturetarget_fill_frag_yrsh, texturetarget_fill_frag_yrsh_size },
                    { texturetarget_depth_frag_yrsh, texturetarget_depth_frag_yrsh_size }, { subpass_hdr_frag_yrsh, subpass_hdr_frag_yrsh_size },
                    { subpass_tone_frag_yrsh, subpass_tone_frag_yrsh_size }, { drawindirect_mesh_vert_yrsh, drawindirect_mesh_vert_yrsh_size },
                    { capturedata_frag_yrsh, capturedata_frag_yrsh_size }, { drawindirect_null_vert_yrsh, drawindirect_null_vert_yrsh_size },
                    { drawindirect_frag_yrsh, drawindirect_frag_yrsh_size } };
                ShaderModule m[9];
                for (uint32_t i = 0; i < 9; ++i) {
                    m[i] = Graphics::createShaderModule(sources[i]);
                    if (!m[i]) { return failed("shader"); }
                }
                const ShaderModule &full = m[0], &fill = m[1], &depthFill = m[2], &hdr = m[3], &tone = m[4], &meshVert = m[5], &data = m[6];

                RenderPass fillPass = colorPass();
                RenderPassCreationOptions dep;
                dep.width = dep.height = SIZE;
                dep.depth.format = TextureFormat::D32_FLOAT;
                dep.depth.store = StoreOp::STORE;
                dep.depth.sampledAfter = true;
                RenderPass depthPass = Graphics::createRenderPass(dep);
                TextureCreationOptions to;
                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.width = to.height = SIZE * 2;
                to.arrayLayers = 3;
                to.mipLevels = 2;
                to.renderTarget = true;
                Texture drawn = Graphics::createTexture(to);
                RenderPassCreationOptions txo;
                txo.width = txo.height = SIZE;
                txo.color[0].format = TextureFormat::RGBA8_UNORM;
                txo.color[0].texture = drawn;
                txo.color[0].layer = 1;
                txo.color[0].mip = 1;
                RenderPass texturePass = Graphics::createRenderPass(txo);
                RenderPassCreationOptions mo;
                mo.width = mo.height = SIZE;
                mo.sampleCount = 4;
                mo.color[0].format = TextureFormat::RGBA8_UNORM;
                const float clear[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
                std::memcpy(mo.color[0].clear, clear, sizeof(clear));
                mo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass msaaPass = Graphics::createRenderPass(mo);
                if (!fillPass || !depthPass || !drawn || !texturePass || !msaaPass) { return failed("passes"); }
                drawn.setDebugName("fd_drawn");

                RenderPassChainCreationOptions co;
                co.width = co.height = SIZE;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                co.color[0].store = StoreOp::DISCARD;
                co.color[1].format = TextureFormat::RGBA8_UNORM;
                co.color[1].sampledAfter = true;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0x1;
                co.subpasses[1].colorMask = 0x2;
                co.subpasses[1].inputMask = 0x1;
                RenderPassChain chain = Graphics::createRenderPassChain(co);
                if (!chain) { return failed("chain"); }
                ShaderResourceSetCreationOptions inputs;
                inputs.shader = &tone;
                inputs.inputChain = &chain;
                inputs.inputSubpass = 1;
                chainTone.set = Graphics::createShaderResourceSet(inputs);
                if (!chainTone.set || !pipelineOf(&fillDraw.pipeline, full, fill, fillPass.targetLayout())
                    || !pipelineOf(&depthDraw.pipeline, full, depthFill, depthPass.targetLayout())
                    || !pipelineOf(&chainHdr.pipeline, full, hdr, chain.pass(0).targetLayout())
                    || !pipelineOf(&chainTone.pipeline, full, tone, chain.pass(1).targetLayout())) { return failed("pipelines"); }
                textureDraw.pipeline = fillDraw.pipeline;
                earlyDraw.pipeline = fillDraw.pipeline;
                fillDraw.push[0] = 2;
                depthDraw.push[0] = 1;
                textureDraw.push[0] = 3;
                textureDraw.push[1] = 1;
                fillDraw.hasPush = depthDraw.hasPush = textureDraw.hasPush = earlyDraw.hasPush = true;

                addNode(fillPass, &fillDraw, "fd_fill")->setParallel(true);
                addNode(early, &earlyDraw, "fd_early");
                addNode(depthPass, &depthDraw, "fd_depth");
                addNode(texturePass, &textureDraw, "fd_texture");
                addNode(msaaPass, &idle, "fd_msaa");
                auto s0 = makeUnique<SubpassGraph>(chain, 0, &chainHdr);
                auto s1 = makeUnique<SubpassGraph>(chain, 1, &chainTone);
                s0->setDebugName("fd_sub0");
                s1->setDebugName("fd_sub1");
                s1->setPredecessor(0, s0.get());
                nodes.pushBack(UniquePtr<GfxGraph>(s1.release()));
                sub0 = static_cast<UniquePtr<SubpassGraph>&&>(s0);

                // 찍는 패스
                layerData.resize(2 * (16 + 4 + 1) * 4);
                for (size_t i = 0; i < layerData.size(); ++i) { layerData[i] = uint8_t(i * 3 + 1); }
                to = TextureCreationOptions();
                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.width = to.height = 4;
                to.arrayLayers = 2;
                to.mipLevels = 3;
                to.data = layerData.data();
                layers = Graphics::createTexture(to);
                UniformBufferCreationOptions uo;
                uo.size = 16;
                fixedUniform = Graphics::createUniformBuffer(uo);
                uo.dynamic = true;
                uo.count = 3;
                dynamicUniform = Graphics::createUniformBuffer(uo);
                MeshCreationOptions mesh;
                mesh.vertices = VERTICES;
                mesh.vertexCount = 4;
                mesh.vertexStride = 8;
                mesh.indices = INDICES;
                mesh.indexCount = 6;
                mesh.indexSize = 2;
                fixedMesh = Graphics::createMesh(mesh);
                mesh.fixed = false;
                targetRecorder.mesh = Graphics::createMesh(mesh);
                if (!layers || !fixedUniform || !dynamicUniform || !fixedMesh || !targetRecorder.mesh) { return failed("resources"); }
                layers.setDebugName("fd_layers");
                targetRecorder.mesh.setDebugName("fd_mesh");
                fixedMesh.setDebugName("fd_fixed");
                bool ok = fixedUniform.update(SCALE);
                for (uint32_t i = 0; i < 3; ++i) { ok = dynamicUniform.update(TINTS[i], i) && ok; }
                want(ok, "uniform updates");
                const Texture* textures[1] = { &layers };
                const UniformBuffer *fixedList[1] = { &fixedUniform }, *dynamicList[1] = { &dynamicUniform };
                ShaderResourceSetCreationOptions so;
                so.shader = &data;
                so.textures = textures;
                so.textureCount = 1;
                so.uniformBuffers = fixedList;
                so.uniformBufferCount = 1;
                so.dynamicUniformBuffers = dynamicList;
                so.dynamicUniformBufferCount = 1;
                targetRecorder.set = Graphics::createShaderResourceSet(so);
                PipelineCreationOptions p;
                p.vertexShader = &meshVert;
                p.fragmentShader = &data;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                const VertexAttribute position[1] = { { 0, 0, 2, VertexType::F32, false } };
                p.vertexAttributes = position;
                p.vertexAttributeCount = 1;
                p.vertexStride = 8;
                targetRecorder.pipeline = Graphics::createPipeline(p);
                if (!targetRecorder.set || !targetRecorder.pipeline || !pipelineOf(&targetRecorder.nullPipeline, m[7], m[8], target.getPass().targetLayout())) {
                    return failed("target pipeline");
                }

                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) { GpuTest::skipped("STORAGE_BUFFER"); }
                else {
                    StorageBufferCreationOptions bo;
                    bo.size = 16;
                    bo.writable = true;
                    stamp = Graphics::createStorageBuffer(bo);
                    bo.writable = false;
                    bo.size = sizeof(ARGS);
                    bo.indirect = true;
                    bo.initialData = ARGS;
                    targetRecorder.args = Graphics::createStorageBuffer(bo);
                    const ShaderModuleCreationOptions cs{ readbackorder_stamp_comp_yrsh, readbackorder_stamp_comp_yrsh_size };
                    ShaderModule comp = Graphics::createShaderModule(cs);
                    ComputePipelineCreationOptions po;
                    po.computeShader = &comp;
                    stampRecorder.pipe = Graphics::createComputePipeline(po);
                    const StorageBuffer* buffers[1] = { &stamp };
                    ShaderResourceSetCreationOptions sso;
                    sso.shader = &comp;
                    sso.storageBuffers = buffers;
                    sso.storageBufferCount = 1;
                    stampRecorder.set = Graphics::createShaderResourceSet(sso);
                    if (!stamp || !targetRecorder.args || !stampRecorder.pipe || !stampRecorder.set) { return failed("compute"); }
                    stamp.setDebugName("fd_stamp");
                    targetRecorder.args.setDebugName("fd_args");
                    auto c = makeUnique<ComputeGraph>();
                    c->setRecorder(&stampRecorder);
                    c->setDebugName("fd_compute");
                    nodes.pushBack(UniquePtr<GfxGraph>(c.release()));
                }
                target.setRecorder(&targetRecorder);
                target.setDebugName("fd_target");
                for (uint32_t i = 0; i < nodes.size(); ++i) { target.setPredecessor(i, nodes[i].get()); }
                return true;
            }

            bool addImage(const char* name, TextureType type, TextureFormat format, const char* formatText, uint32_t texelBytes, uint32_t layerCount = 1,
                          uint32_t depth = 1, uint32_t mips = 1) {
                if (!Graphics::supportsFormat(format, FormatUsage::SAMPLED)) {
                    YR_LOG("[gpucapturedata] %s is not sampled here\n", formatText);
                    return true;
                }
                Image im{ {}, name, formatText, 4, 4, layerCount, depth, mips, texelBytes, {} };
                size_t bytes = 0;
                for (uint32_t m = 0; m < mips; ++m) { bytes += texelBytes ? size_t(4u >> m) * (4u >> m) * texelBytes * yr::max(depth >> m, 1u) : 16; }
                im.data.resize(bytes * layerCount);
                for (size_t i = 0; i < im.data.size(); ++i) { im.data[i] = uint8_t(i * 37 + 11); }
                if (format == TextureFormat::RGBA16_FLOAT || format == TextureFormat::RG16_FLOAT || format == TextureFormat::R32_FLOAT) {
                    for (size_t i = 0; i < im.data.size() / 2; ++i) {   // NaN 이 아닌 값: 반정밀 1.0~ / 단정밀은 위 반이 0x3F80~ 이 되게
                        const uint16_t v = format == TextureFormat::R32_FLOAT ? uint16_t(i & 1 ? 0xBF80 + i : i * 257) : uint16_t(0x3C00 + i * 13);
                        std::memcpy(im.data.data() + i * 2, &v, 2);
                    }
                }
                TextureCreationOptions o;
                o.type = type;
                o.format = format;
                o.width = o.height = 4;
                o.arrayLayers = type == TextureType::TEXTURE_2D_ARRAY ? layerCount : 1;
                o.depth = depth;
                o.mipLevels = mips;
                o.data = im.data.data();
                im.texture = Graphics::createTexture(o);
                if (!im.texture) { return failed(name); }
                im.texture.setDebugName(name);
                images.pushBack(static_cast<Image&&>(im));
                return true;
            }

            bool buildResources() {
                using T = TextureType;
                using F = TextureFormat;
                return addImage("srgb", T::TEXTURE_2D, F::RGBA8_SRGB, "RGBA8_SRGB", 4) && addImage("bgra", T::TEXTURE_2D, F::BGRA8_UNORM, "BGRA8_UNORM", 4)
                    && addImage("r8", T::TEXTURE_2D, F::R8_UNORM, "R8_UNORM", 1) && addImage("rg8", T::TEXTURE_2D, F::RG8_UNORM, "RG8_UNORM", 2)
                    && addImage("half4", T::TEXTURE_2D, F::RGBA16_FLOAT, "RGBA16_FLOAT", 8) && addImage("half2", T::TEXTURE_2D, F::RG16_FLOAT, "RG16_FLOAT", 4)
                    && addImage("float1", T::TEXTURE_2D, F::R32_FLOAT, "R32_FLOAT", 4) && addImage("uint1", T::TEXTURE_2D, F::R32_UINT, "R32_UINT", 4)
                    && addImage("int1", T::TEXTURE_2D, F::R32_SINT, "R32_SINT", 4) && addImage("uint2", T::TEXTURE_2D, F::RG32_UINT, "RG32_UINT", 8)
                    && addImage("cube", T::CUBE, F::RGBA8_UNORM, "RGBA8_UNORM", 4, 6, 1, 2)
                    && addImage("volume", T::TEXTURE_3D, F::RGBA8_UNORM, "RGBA8_UNORM", 4, 1, 4, 3)
                    && addImage("bc7", T::TEXTURE_2D, F::BC7_UNORM, "BC7_UNORM", 0) && addImage("etc2", T::TEXTURE_2D, F::ETC2_RGBA8_UNORM, "ETC2_RGBA8_UNORM", 0);
            }

            // ---- 보기 ----

            void want(bool ok, const char* what, const char* detail = "") {
                ++checks;
                if (!ok) {
                    ++wrong;
                    YR_LOG("[gpucapturedata] WRONG: %s %s\n", what, detail);
                }
            }

            String tempPath(const char* name) const {
                const char* base = std::getenv("TEMP");
                return String(base ? base : "/tmp") + "/yr_gpucapturedata_" + backendName() + "_" + String::number(uint32_t(uintptr_t(this) >> 4)) + "_" + name + ".json";
            }

            static String binOf(const String& path) { return String(path.cStr(), path.size() - 5) + ".bin"; }

            template<class T>
            static Array<T> readFile(const String& path) {
                Array<T> out;
                if (std::FILE* f = std::fopen(path.cStr(), "rb")) {
                    T buffer[4096];
                    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) { out.insert(out.end(), buffer, buffer + n); }
                    std::fclose(f);
                }
                return out;
            }

            static bool textIs(const Json* j, const char* expected) { return j && j->isString() && std::strcmp(j->asString(), expected) == 0; }

            const Json* nodeOf(const char* name) const {
                const Json* list = file.find("nodes");
                for (size_t i = 0; list && i < list->size(); ++i) { if (textIs(list->at(i).find("name"), name)) { return &list->at(i); } }
                return nullptr;
            }

            /// 이 노드(널이면 노드 밖 첫 갈래)의 내용 가운데 하나. 같은 것이 여럿이면 수를 found 에.
            const Json* contentOf(const char* node, const char* kind, uint32_t slot, uint32_t layer, uint32_t mip, uint32_t* found = nullptr) const {
                const Json* n = node ? nodeOf(node) : file.find("nodes") && file.find("nodes")->size() ? &file.find("nodes")->at(0) : nullptr;
                const Json* list = n ? n->find("contents") : nullptr;
                const Json* got = nullptr;
                uint32_t count = 0;
                for (size_t i = 0; list && i < list->size(); ++i) {
                    const Json& c = list->at(i);
                    if (!textIs(c.find("kind"), kind) || uint32_t(c.value("slot", 0)) != slot || uint32_t(c.value("layer", 0)) != layer
                        || uint32_t(c.value("mip", 0)) != mip) { continue; }
                    got = got ? got : &c;
                    ++count;
                }
                if (found) { *found = count; }
                return got;
            }

            /// 바이트(없거나 크기가 다르면 까닭을 찍고 nullptr).
            const uint8_t* bytesOf(const Json* c, size_t size, const char* what) {
                const bool ok = c && c->find("at") && size_t(c->value("size", 0)) == size && size_t(c->value("at", 0)) + size <= bin.size();
                const Json* missing = c ? c->find("missing") : nullptr;
                want(ok, what, missing ? missing->asString() : c ? "size" : "no such content");
                return ok ? bin.data() + size_t(c->value("at", 0)) : nullptr;
            }

            void wantBytes(const Json* c, const void* expected, size_t size, const char* what) {
                const uint8_t* p = bytesOf(c, size, what);
                if (p) { want(std::memcmp(p, expected, size) == 0, what, "bytes"); }
            }

            void wantMissing(const Json* c, const char* expected, const char* what) {
                const Json* m = c ? c->find("missing") : nullptr;
                want(m && !c->contains("at") && (!expected || textIs(m, expected)), what, m ? m->asString() : c ? "has bytes" : "no such content");
            }

            bool resourceIs(const Json* c, const char* name) const {
                const Json* id = c ? c->find("resource") : nullptr;
                const Json* list = file.find("resources");
                return id && list && size_t(id->asInt64()) < list->size() && textIs(list->at(size_t(id->asInt64())).find("name"), name);
            }

            /// 내용이 달린 명령의 이름.
            bool commandIs(const char* node, const Json* c, const char* op) const {
                const Json* n = nodeOf(node);
                const Json* list = n ? n->find("commands") : nullptr;
                const int at = c ? c->value("command", -1) : -1;
                return list && at >= 0 && size_t(at) < list->size() && textIs(list->at(size_t(at)).find("op"), op);
            }

            /// texturetarget_fill 이 그린 것.
            void wantFill(const Json* c, uint32_t id, uint32_t mip, const char* what) {
                const uint8_t* p = bytesOf(c, SIZE * SIZE * 4, what);
                if (!p) { return; }
                uint32_t bad = 0;
                for (uint32_t y = 0; y < SIZE; ++y) {
                    for (uint32_t x = 0; x < SIZE; ++x, p += 4) {
                        const uint32_t answer[4] = { 40 * id + 20 * mip, x * 8, y * 8, 255 };
                        for (int k = 0; k < 4; ++k) { bad += p[k] != answer[k]; }
                    }
                }
                want(bad == 0, what, "pixels");
            }

            void checkStep() {
                const size_t tail = images.size();
                const String& path = paths[step == 0 ? 0 : step <= tail + 2 ? 1 : step == tail + 3 ? 2 : 3];
                const Array<char> text = readFile<char>(path);
                file = Json::parse(text.data(), text.size());
                bin = readFile<uint8_t>(binOf(path));
                want(file.isObject() && file.value("format", 0) == 2, "file parses");
                if (!file.isObject()) { return; }
                if (step == 0) { checkFrame(); }
                else if (step <= tail) { checkImage(images[step - 1]); }
                else if (step == tail + 1) {
                    wantBytes(contentOf(nullptr, "vertices", 0, 0, 0), VERTICES, sizeof(VERTICES), "fixed mesh vertices");
                    const Json* c = contentOf(nullptr, "indices", 0, 0, 0);
                    if (std::strcmp(backendName(), "vulkan") == 0) { wantBytes(c, INDICES, sizeof(INDICES), "fixed mesh indices"); }
                    else { wantMissing(c, "an index buffer without a CPU copy cannot be read here", "fixed mesh indices"); }
                }
                else if (step == tail + 2) {
                    const Json* c = contentOf(nullptr, "buffer", 0, 0, 0);
                    if (stamp) { wantBytes(c, STAMP, sizeof(STAMP), "captureResource buffer"); }
                    else { wantMissing(c, "empty handle", "captureResource of an empty handle"); }
                }
                else if (step == tail + 3) {
                    wantFill(contentOf("fd_fill", "color", 0, 0, 0), 2, 0, "C fill");
                    wantMissing(contentOf("fd_depth", "depth", 0, 0, 0), "over the size limit", "C depth over the limit");
                    want(file["data"].value("dropped", 0) == 1, "C dropped count");
                    for (const char* name : { "fd_early", "fd_texture", "fd_sub1" }) {
                        const Json* n = nodeOf(name);
                        want(n && !n->contains("contents") && n->find("commands") && n->find("commands")->size(), "C other nodes list commands only", name);
                    }
                }
                else {
                    const uint8_t pixels[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
                    const Json* c = contentOf(nullptr, "attachment", 0, 0, 0);
                    wantBytes(c, pixels, 8, "D attachment");
                    want(c && textIs(c->find("name"), "fd_answer") && textIs(c->find("format"), "RGBA8_UNORM") && c->value("width", 0) == 2 && c->value("height", 0) == 1,
                         "D attachment info");
                    const Json* n = nodeOf("fd_fill");
                    want(n && !n->contains("contents"), "D lists only");
                }
            }

            void checkImage(const Image& im) {
                const Json* first = contentOf(nullptr, "texture", 0, 0, 0);
                if (!im.texelBytes) {
                    wantMissing(first, "a compressed format", im.name);
                    return;
                }
                want(first && textIs(first->find("format"), im.format) && resourceIs(first, im.name), "B format and name", im.name);
                size_t at = 0;
                for (uint32_t l = 0; l < im.layers; ++l) {
                    for (uint32_t m = 0; m < im.mips; ++m) {
                        const uint32_t side = 4u >> m;
                        for (uint32_t z = 0; z < yr::max(im.depth >> m, 1u); ++z) {
                            const size_t size = size_t(side) * side * im.texelBytes;
                            wantBytes(contentOf(nullptr, "texture", 0, im.depth > 1 ? z : l, m), im.data.data() + at, size, im.name);
                            at += size;
                        }
                    }
                }
                want(at == im.data.size(), "B whole texture", im.name);
            }

            void checkFrame() {
                const bool vulkan = std::strcmp(backendName(), "vulkan") == 0;
                wantFill(contentOf("fd_fill", "color", 0, 0, 0), 2, 0, "A fill");
                want(nodeOf("fd_fill") && nodeOf("fd_fill")->find("unstable") && !nodeOf("fd_fill")->find("unstable")->value("parallel", true), "A recorded serially");
                if (vulkan) { wantMissing(contentOf("fd_early", "color", 0, 0, 0), "created before GpuCapture::prepare, or its contents are discarded", "A early pass"); }
                else { wantFill(contentOf("fd_early", "color", 0, 0, 0), 0, 0, "A early pass"); }

                if (const uint8_t* p = bytesOf(contentOf("fd_depth", "depth", 0, 0, 0), SIZE * SIZE * 4, "A depth")) {
                    float worst = 0;
                    for (uint32_t y = 0; y < SIZE; ++y) {
                        for (uint32_t x = 0; x < SIZE; ++x, p += 4) {
                            float d;
                            std::memcpy(&d, p, 4);
                            const float e = std::fabs(d - (40.0f + 2.0f * float(x) + (float(y) + 0.5f) / 32.0f) / 255.0f);
                            worst = e > worst || e != e ? e : worst;
                        }
                    }
                    want(worst < 1e-6f, "A depth values");
                }
                want(contentOf("fd_depth", "depth", 0, 0, 0) && textIs(contentOf("fd_depth", "depth", 0, 0, 0)->find("format"), "D32_FLOAT"), "A depth format");

                const Json* drawn = contentOf("fd_texture", "color", 0, 1, 1);
                wantFill(drawn, 3, 1, "A texture target");
                want(resourceIs(drawn, "fd_drawn"), "A texture target name");

                if (const uint8_t* p = bytesOf(contentOf("fd_msaa", "color", 0, 0, 0), SIZE * SIZE * 4, "A msaa color")) {
                    const uint8_t answer[4] = { 51, 102, 153, 255 };
                    uint32_t bad = 0;
                    for (uint32_t i = 0; i < SIZE * SIZE; ++i) { bad += std::memcmp(p + size_t(i) * 4, answer, 4) != 0; }
                    want(bad == 0, "A msaa pixels");
                }
                wantMissing(contentOf("fd_msaa", "depth", 0, 0, 0), nullptr, "A msaa depth");

                wantMissing(contentOf("fd_sub1", "color", 0, 0, 0), "discarded at the end of the chain", "A chain HDR");
                want(nodeOf("fd_sub0") && !nodeOf("fd_sub0")->contains("contents"), "A chain writes at its last subpass");
                if (const uint8_t* p = bytesOf(contentOf("fd_sub1", "color", 1, 0, 0), SIZE * SIZE * 4, "A chain LDR")) {
                    int worst = 0;
                    for (uint32_t y = 0; y < SIZE; ++y) {
                        for (uint32_t x = 0; x < SIZE; ++x, p += 4) {
                            const uint32_t v[3] = { (x * 7 + y * 13) & 255, (x ^ (y * 3)) & 255, ((x >> 2) * 29 + (y >> 1) * 5) & 255 };   // subpass_hdr.frag
                            for (int k = 0; k < 3; ++k) {
                                const float h = float(v[k]) / 255.0f * 6.0f;
                                const int d = std::abs(int(p[k]) - int(h / (1.0f + h) * 255.0f + 0.5f));
                                worst = d > worst ? d : worst;
                            }
                        }
                    }
                    want(worst <= 1, "A chain values");
                }

                const Json* c = contentOf("fd_target", "uniform", 0, 0, 0);
                wantBytes(c, SCALE, 16, "A static uniform");
                want(commandIs("fd_target", c, "bindSet"), "A uniform belongs to bindSet");
                c = contentOf("fd_target", "uniform", 1, 0, 0);
                wantBytes(c, TINTS[2], 16, "A dynamic uniform");
                want(c && c->value("element", 0) == 2, "A dynamic element");

                size_t at = 0;
                for (uint32_t l = 0; l < 2; ++l) {
                    for (uint32_t m = 0; m < 3; ++m) {
                        const size_t size = size_t(4u >> m) * (4u >> m) * 4;
                        uint32_t found = 0;
                        c = contentOf("fd_target", "texture", 0, l, m, &found);
                        wantBytes(c, layerData.data() + at, size, "A picked texture");
                        want(found == 1 && resourceIs(c, "fd_layers"), "A picked texture once");
                        at += size;
                    }
                }
                uint32_t found = 0;
                wantBytes(contentOf("fd_target", "vertices", 0, 0, 0, &found), VERTICES, sizeof(VERTICES), "A picked mesh vertices");
                want(found == 1, "A picked mesh once");
                const Json* list = file.find("resources");
                for (size_t i = 0; list && i < list->size(); ++i) {
                    const Json& r = list->at(i);
                    if (!textIs(r.find("name"), "fd_mesh")) { continue; }
                    want(r.value("vertices", 0) == 4 && r.value("stride", 0) == 8 && r.value("indices", 0) == 6 && r.value("indexSize", 0) == 2, "A mesh size");
                }
                wantBytes(contentOf("fd_target", "indices", 0, 0, 0), INDICES, sizeof(INDICES), "A picked mesh indices");
                if (stamp) {
                    wantBytes(contentOf("fd_compute", "buffer", 0, 0, 0), STAMP, sizeof(STAMP), "A written buffer");
                    c = contentOf("fd_target", "indirect", 0, 0, 0);
                    wantBytes(c, ARGS + 4, 16, "A indirect arguments");
                    want(c && c->value("offset", 0) == 16 && commandIs("fd_target", c, "drawIndirect"), "A indirect place");
                }
            }

            static constexpr float VERTICES[8] = { 0, -1, 1, -1, 1, 1, 0, 1 };
            static constexpr uint16_t INDICES[6] = { 0, 1, 2, 0, 2, 3 };
            static constexpr float SCALE[4] = { 0.5f, 0.25f, 0.125f, 1.0f };
            static constexpr float TINTS[3][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0.5f, 0.75f, 1.0f, 0.25f } };
            static constexpr uint32_t ARGS[8] = { 0, 0, 0, 0, 6, 1, 0, 0 };
            static constexpr uint32_t STAMP[4] = { 77, 77 * 3 + 1, ~77u, 0x5EADBAC0u };

            bool hooked = false, finished = false, waiting = false;
            uint32_t step = 0, openedAt = 0;
            uint32_t checks = 0, wrong = 0;
            Array<String> paths;
            Json file;
            Array<uint8_t> bin, layerData;
            Array<Image> images;
            Texture layers;
            UniformBuffer fixedUniform, dynamicUniform;
            Mesh fixedMesh;
            StorageBuffer stamp;
            Drawer fillDraw, earlyDraw, depthDraw, textureDraw, idle, chainHdr, chainTone;
            TargetRecorder targetRecorder;
            StampRecorder stampRecorder;
            UniquePtr<SubpassGraph> sub0;
            Array<UniquePtr<GfxGraph>> nodes;
        };
    }

    GpuTestBlock* createGpuCaptureDataBlock() { return new GpuCaptureDataBlock; }
}
