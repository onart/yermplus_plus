#include "yr_gpu_capture.h"
#include "yr_app.h"
#include "yr_log.h"

#include <cstring>

#if YR_GPU_CAPTURE && defined(_WIN32)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#endif

#if YR_GPU_CAPTURE && defined(__EMSCRIPTEN__)
// 웹은 캡처 모듈을 앱에 정적 연결(백엔드 라이브러리가 yr_gpucapture_<백엔드> 를 함께 링크)
extern "C" bool yrGpuCaptureEntry(uint32_t abi, const yr::GpuCaptureHost* host, yr::GpuCaptureHooks* hooks);
#endif

// 프레임 캡처의 엔진 쪽(spec-65 FC): 모듈 올리기, 여닫기, 노드가 어느 실행에서 도는지. 목록은 모듈(src/gpucapture)이 듭니다.

namespace yr {

#if YR_GPU_CAPTURE
    namespace {
        struct CaptureState {
            GpuCaptureHooks hooks{};
            bool loaded = false;
            // ---- 여닫기 ----
            bool open = false;              // 새 노드·노드 밖 명령을 받음
            bool closing = false;           // 닫았으나 모듈이 아직 다 쓰지 않음
            GpuCaptureScope scope = GpuCaptureScope::FRAME;
            uint32_t framesLeft = 0;        // FRAME: 남은 프레임(지금 것 포함)
            uint32_t armedFrames = 0;       // 다음 tick 시작에 열 captureFrame(0 = 없음)
            const ExecGraph* armedGraph = nullptr;   // 다음에 돌 때 잡을 그래프
            String file;                    // 걸어 둔 것의 경로
            GfxReason result = GfxReason::NONE;      // 마지막 캡처의 결과
            // ---- 지금 도는 싱크 ----
            const ExecGraph* sink = nullptr;
            bool sinkInFrame = false;
            uint32_t runCount = 0;
#   ifdef _WIN32
            HMODULE module = nullptr;
#   endif
        } gCapture;

        void hostLog(const char* line) { LOGRAW("[gpucapture]", line); }

        /// 모듈이 마저 끝냈는지 보고 결과를 옮김.
        void pollCapture() {
            if(!gCapture.closing) return;
            switch(gCapture.hooks.poll()) {
                case GpuCapturePoll::IDLE:
                    gCapture.closing = false;
                    break;
                case GpuCapturePoll::CLOSING:
                    break;
                case GpuCapturePoll::DONE:
                    gCapture.closing = false;
                    gCapture.result = GfxReason::NONE;
                    break;
                case GpuCapturePoll::WRITE_FAILED:
                    gCapture.closing = false;
                    gCapture.result = GfxReason::GPU_CAPTURE_WRITE;
                    break;
            }
        }

        void openCapture(GpuCaptureScope scope) {
            GpuCaptureBegin info{ gCapture.file.cStr(), scope, uint64_t(Context::frameSN) };
            gCapture.hooks.begin(&info);
            gCapture.scope = scope;
            gCapture.open = true;
        }

        void closeCapture() {
            gCapture.open = false;
            gCapture.closing = true;
            gCapture.hooks.end();
            pollCapture();
        }

        GfxReason readyToOpen() {
            if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
            pollCapture();
            if(gCapture.open || gCapture.closing || gCapture.armedFrames || gCapture.armedGraph) return GfxReason::GPU_CAPTURE_BUSY;
            return GfxReason::NONE;
        }

        // ---- ExecGraph::run 이 부름(yr_exec_graph.h) ----
        void runBegin(const ExecGraph* graph, uint64_t frame, bool sink) {
            if(sink) {
                gCapture.sink = graph;
                gCapture.sinkInFrame = frame != 0 && frame == uint64_t(Context::frameSN);
                ++gCapture.runCount;
            }
            if(graph == gCapture.armedGraph && !gCapture.open) openCapture(GpuCaptureScope::GRAPH);
        }

        void runEnd(const ExecGraph* graph, bool sink) {
            if(graph == gCapture.armedGraph) {
                gCapture.armedGraph = nullptr;
                if(gCapture.open) closeCapture();
            }
            if(sink) gCapture.sink = nullptr;
        }

        void graphDestroyed(const ExecGraph* graph) {
            if(graph != gCapture.armedGraph) return;   // 걸어 둔 그래프가 돌지 않고 사라짐(주소가 다시 쓰여도 엉뚱한 것을 잡지 않게)
            gCapture.armedGraph = nullptr;
            gCapture.result = GfxReason::GPU_CAPTURE_NOT_OPEN;
        }

        const detail::ExecGraphWatch RUN_WATCH{ runBegin, runEnd, graphDestroyed };

        /// 핸들 공통: 번호·이름. 빈 핸들이거나 잃은 디바이스의 것이면 false(크기를 묻지 않음).
        template<class H>
        bool describeHandle(const H& h, GpuCaptureResourceType type, GpuCaptureResource* out) {
            out->type = type;
            const detail::GfxObject* o = h.get();
            if(!o) return false;
            out->serial = o->captureSerial;
            out->name = o->debugName.cStr();
            return !detail::isLostObject(o);
        }
    }

    namespace detail {
        void loadGpuCaptureModule() {
            if(gCapture.loaded) return;
            const GpuCaptureHost host{ hostLog, backendName() };
#   ifdef _WIN32
            // 실행 파일 옆의 yr_gpucapture.dll(빌드 출력 폴더가 같음)
            wchar_t path[MAX_PATH * 2];
            const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
            if(n == 0 || n >= MAX_PATH * 2) {
                LOGWITH("GPU capture: cannot get the executable path");
                return;
            }
            DWORD cut = n;
            while(cut > 0 && path[cut - 1] != L'\\' && path[cut - 1] != L'/') --cut;
            static const wchar_t NAME[] = L"yr_gpucapture.dll";
            if(cut + (sizeof(NAME) / sizeof(wchar_t)) > MAX_PATH * 2) return;
            std::memcpy(path + cut, NAME, sizeof(NAME));
            gCapture.module = LoadLibraryW(path);
            if(!gCapture.module) {
                LOGWITH("GPU capture: yr_gpucapture.dll not loaded, error", static_cast<unsigned>(GetLastError()));
                return;
            }
            auto entry = reinterpret_cast<GpuCaptureEntryFn>(reinterpret_cast<void*>(GetProcAddress(gCapture.module, "yrGpuCaptureEntry")));
            if(!entry || !entry(GPU_CAPTURE_ABI, &host, &gCapture.hooks)) {
                LOGWITH("GPU capture: yrGpuCaptureEntry missing or ABI mismatch (engine ABI", GPU_CAPTURE_ABI, ")");
                gCapture.hooks = GpuCaptureHooks{};
                FreeLibrary(gCapture.module);
                gCapture.module = nullptr;
                return;
            }
#   elif defined(__EMSCRIPTEN__)
            if(!yrGpuCaptureEntry(GPU_CAPTURE_ABI, &host, &gCapture.hooks)) {
                LOGWITH("GPU capture: yrGpuCaptureEntry ABI mismatch (engine ABI", GPU_CAPTURE_ABI, ")");
                gCapture.hooks = GpuCaptureHooks{};
                return;
            }
#   else
            (void)host;   // android·linux 는 아직 모듈이 없음(FC3) — 부르면 GPU_CAPTURE_MODULE
            return;
#   endif
            gCapture.loaded = true;
            execGraphWatch = &RUN_WATCH;
        }

        void unloadGpuCaptureModule() {
            if(!gCapture.loaded) return;
            pollCapture();   // 닫는 중이던 것은 마저 씀(그래픽스를 내린 뒤라 병렬 기록이 없음)
            if(gCapture.open || gCapture.closing) {
                LOGWITH("GPU capture: dropped, still open at shutdown");
                gCapture.hooks.abort();
            }
            execGraphWatch = nullptr;
#   ifdef _WIN32
            if(gCapture.module) FreeLibrary(gCapture.module);
#   endif
            gCapture = CaptureState{};
        }

        void gpuCaptureFrameEnd() {
            if(!gCapture.loaded) return;
            pollCapture();
            if(gCapture.open && gCapture.scope == GpuCaptureScope::FRAME && --gCapture.framesLeft == 0) closeCapture();
            if(gCapture.armedFrames && !gCapture.open && !gCapture.closing) {
                gCapture.framesLeft = gCapture.armedFrames;
                gCapture.armedFrames = 0;
                openCapture(GpuCaptureScope::FRAME);
            }
        }

        void gpuCaptureDeviceLost() {
            if(!gCapture.loaded || (!gCapture.open && !gCapture.closing)) return;
            gCapture.hooks.abort();
            gCapture.open = false;
            gCapture.closing = false;
            gCapture.result = GfxReason::GPU_CAPTURE_DEVICE_LOST;
            LOGWITH("GPU capture: dropped, the graphics device was lost");
        }

        void* gpuCaptureNodeOpen(const ExecGraph* graph, GpuCaptureNodeKind kind, const char* name, bool parallel) {
            if(!gCapture.open) return nullptr;
            const GpuCaptureNode info{ kind, name, gCapture.runCount, gCapture.sinkInFrame, graph == gCapture.sink, parallel };
            return gCapture.hooks.nodeOpen(&info);
        }

        void gpuCaptureNodeClose(void* node) {
            if(node) gCapture.hooks.nodeClose(node);
        }

        void* gpuCaptureOutside() noexcept { return gCapture.open ? GPU_CAPTURE_OUTSIDE : nullptr; }

        void GpuCaptureCommand::open(void* node, GpuCaptureOp op) { token = gCapture.hooks.commandBegin(node, op); }
        void GpuCaptureCommand::put(const GpuCaptureArg& arg) { gCapture.hooks.commandArg(token, &arg); }
        void GpuCaptureCommand::markSent() { gCapture.hooks.commandSent(token); }

        void GpuCaptureCommand::options(const MeshCreationOptions& o) {
            textArg("type", "mesh").uintArg("vertexCount", o.vertexCount).uintArg("vertexStride", o.vertexStride).uintArg("indexCount", o.indexCount)
                .uintArg("fixed", o.fixed).uintArg("gpuWritable", o.gpuWritable);
        }
        void GpuCaptureCommand::options(const UniformBufferCreationOptions& o) {
            textArg("type", "uniformBuffer").uintArg("size", o.size).uintArg("count", o.count).uintArg("dynamic", o.dynamic).uintArg("fixed", o.fixed);
        }
        void GpuCaptureCommand::options(const StorageBufferCreationOptions& o) {
            textArg("type", "storageBuffer").uintArg("size", o.size).uintArg("count", o.count).uintArg("dynamic", o.dynamic).uintArg("fixed", o.fixed)
                .uintArg("writable", o.writable).uintArg("indirect", o.indirect);
        }
        void GpuCaptureCommand::options(const SamplerCreationOptions&) { textArg("type", "sampler"); }
        void GpuCaptureCommand::options(const TextureCreationOptions& o) {
            textArg("type", "texture").uintArg("textureType", uint32_t(o.type)).uintArg("format", uint32_t(o.format)).uintArg("width", o.width)
                .uintArg("height", o.height).uintArg("mipLevels", o.mipLevels).uintArg("arrayLayers", o.arrayLayers).uintArg("depth", o.depth)
                .uintArg("storage", o.storage).uintArg("renderTarget", o.renderTarget).uintArg("generateMips", o.generateMips)
                .uintArg("updatable", o.updatable);
        }
        void GpuCaptureCommand::options(const ShaderModuleCreationOptions& o) { textArg("type", "shader").uintArg("bytes", o.size); }
        void GpuCaptureCommand::options(const PipelineCreationOptions& o) {
            textArg("type", "pipeline");
            if(o.vertexShader) resourceArg("vertexShader", *o.vertexShader);
            if(o.fragmentShader) resourceArg("fragmentShader", *o.fragmentShader);
            uintArg("topology", uint32_t(o.topology)).uintArg("vertexStride", o.vertexStride).uintArg("instanceStride", o.instanceStride)
                .uintArg("cullMode", uint32_t(o.cullMode)).uintArg("frontFace", uint32_t(o.frontFace)).uintArg("samples", o.targets.samples);
        }
        void GpuCaptureCommand::options(const ComputePipelineCreationOptions& o) {
            textArg("type", "computePipeline");
            if(o.computeShader) resourceArg("computeShader", *o.computeShader);
        }
        void GpuCaptureCommand::options(const ShaderResourceSetCreationOptions& o) {
            textArg("type", "set");
            if(!active()) return;
            if(!o.layout && o.shader) resourceArg("shader", *o.shader).uintArg("set", o.set);
            for(uint32_t i = 0; o.uniformBuffers && i < o.uniformBufferCount; ++i) if(o.uniformBuffers[i]) resourcesArg("uniformBuffers", *o.uniformBuffers[i]);
            for(uint32_t i = 0; o.dynamicUniformBuffers && i < o.dynamicUniformBufferCount; ++i) {
                if(o.dynamicUniformBuffers[i]) resourcesArg("dynamicUniformBuffers", *o.dynamicUniformBuffers[i]);
            }
            for(uint32_t i = 0; o.textures && i < o.textureCount; ++i) if(o.textures[i]) resourcesArg("textures", *o.textures[i]);
            for(uint32_t i = 0; o.samplers && i < o.samplerCount; ++i) if(o.samplers[i]) resourcesArg("samplers", *o.samplers[i]);
            for(uint32_t i = 0; o.storageBuffers && i < o.storageBufferCount; ++i) if(o.storageBuffers[i]) resourcesArg("storageBuffers", *o.storageBuffers[i]);
            for(uint32_t i = 0; o.dynamicStorageBuffers && i < o.dynamicStorageBufferCount; ++i) {
                if(o.dynamicStorageBuffers[i]) resourcesArg("dynamicStorageBuffers", *o.dynamicStorageBuffers[i]);
            }
            for(uint32_t i = 0; o.storageTextures && i < o.storageTextureCount; ++i) if(o.storageTextures[i]) resourcesArg("storageTextures", *o.storageTextures[i]);
            if(o.storageTextureMips) uintsArg("storageTextureMips", o.storageTextureMips, o.storageTextureCount);
            for(uint32_t i = 0; o.accelerationStructures && i < o.accelerationStructureCount; ++i) {
                if(o.accelerationStructures[i]) resourcesArg("accelerationStructures", *o.accelerationStructures[i]);
            }
            if(o.inputChain) resourceArg("inputChain", *o.inputChain).uintArg("inputSubpass", o.inputSubpass);
        }
        void GpuCaptureCommand::options(const TextureTableCreationOptions& o) { textArg("type", "table").uintArg("slotCount", o.slotCount); }
        void GpuCaptureCommand::options(const RenderPassCreationOptions& o) {
            uint32_t formats[TargetLayout::MAX_COLOR_TARGETS];
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) formats[i] = uint32_t(o.color[i].format);
            textArg("type", "pass").uintArg("width", o.width).uintArg("height", o.height).uintArg("samples", o.sampleCount)
                .uintsArg("colorFormats", formats, TargetLayout::MAX_COLOR_TARGETS).uintArg("depthFormat", uint32_t(o.depth.format));
        }
        void GpuCaptureCommand::options(const RenderPassChainCreationOptions& o) {
            uint32_t formats[TargetLayout::MAX_COLOR_TARGETS];
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) formats[i] = uint32_t(o.color[i].format);
            textArg("type", "passChain").uintArg("width", o.width).uintArg("height", o.height).uintArg("samples", o.sampleCount)
                .uintArg("subpasses", o.subpassCount).uintsArg("colorFormats", formats, TargetLayout::MAX_COLOR_TARGETS)
                .uintArg("depthFormat", uint32_t(o.depth.format));
        }

        void gpuCaptureTargets(void* node, const RenderPass& pass, const RenderPassCreationOptions& o, const Texture* colors, uint32_t colorCount,
                               const Texture& depth) {
            GpuCaptureCommand cap(node, GpuCaptureOp::TARGETS);
            if(!cap.active()) return;
            uint32_t load[TargetLayout::MAX_COLOR_TARGETS], store[TargetLayout::MAX_COLOR_TARGETS];
            float clear[TargetLayout::MAX_COLOR_TARGETS * 4];
            cap.resourceArg("pass", pass);
            for(uint32_t i = 0; i < colorCount; ++i) {
                cap.resourcesArg("colors", colors[i]);
                load[i] = uint32_t(o.color[i].load);
                store[i] = uint32_t(o.color[i].store);
                std::memcpy(clear + size_t(i) * 4, o.color[i].clear, sizeof(float) * 4);
            }
            cap.uintsArg("load", load, colorCount).uintsArg("store", store, colorCount).realsArg("clear", clear, colorCount * 4);
            if(o.depth.format != TextureFormat::NONE) {
                cap.resourceArg("depth", depth).uintArg("depthLoad", uint32_t(o.depth.load)).uintArg("depthStore", uint32_t(o.depth.store))
                    .realArg("clearDepth", o.depth.clearDepth).uintArg("clearStencil", o.depth.clearStencil);
            }
            cap.sent();
        }

        void gpuCaptureDescribe(const Mesh& h, GpuCaptureResource* out) {
            if(!describeHandle(h, GpuCaptureResourceType::MESH, out)) return;
            const MeshByteLayout l = h.byteLayout();
            out->size[0] = l.vertexCount;
            out->size[1] = l.vertexStride;
            out->size[2] = l.indexCount;
            out->size[3] = l.indexSize;
        }
        void gpuCaptureDescribe(const UniformBuffer& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::UNIFORM_BUFFER, out); }
        void gpuCaptureDescribe(const StorageBuffer& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::STORAGE_BUFFER, out); }
        void gpuCaptureDescribe(const Sampler& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::SAMPLER, out); }
        void gpuCaptureDescribe(const Texture& h, GpuCaptureResource* out) {
            if(!describeHandle(h, GpuCaptureResourceType::TEXTURE, out)) return;
            out->size[0] = h.width();
            out->size[1] = h.height();
        }
        void gpuCaptureDescribe(const CopyTarget& h, GpuCaptureResource* out) {
            if(!describeHandle(h, GpuCaptureResourceType::COPY_TARGET, out)) return;
            out->size[0] = h.width();
            out->size[1] = h.height();
        }
        void gpuCaptureDescribe(const ShaderModule& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::SHADER, out); }
        void gpuCaptureDescribe(const Pipeline& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::PIPELINE, out); }
        void gpuCaptureDescribe(const ComputePipeline& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::COMPUTE_PIPELINE, out); }
        void gpuCaptureDescribe(const ShaderResourceSet& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::SET, out); }
        void gpuCaptureDescribe(const AccelerationStructure& h, GpuCaptureResource* out) {
            describeHandle(h, GpuCaptureResourceType::ACCELERATION_STRUCTURE, out);
        }
        void gpuCaptureDescribe(const TextureTable& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::TABLE, out); }
        void gpuCaptureDescribe(const RenderPass& h, GpuCaptureResource* out) {
            if(!describeHandle(h, GpuCaptureResourceType::PASS, out)) return;
            out->size[0] = h.width();
            out->size[1] = h.height();
        }
        void gpuCaptureDescribe(const RenderPassChain& h, GpuCaptureResource* out) { describeHandle(h, GpuCaptureResourceType::PASS_CHAIN, out); }
    }

    GfxReason GpuCapture::captureFrame(StringView file, uint32_t frames) {
        const GfxReason r = readyToOpen();
        if(r != GfxReason::NONE) return r;
        gCapture.file = String(file);
        gCapture.armedFrames = frames ? frames : 1;
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::begin(StringView file) {
        const GfxReason r = readyToOpen();
        if(r != GfxReason::NONE) return r;
        gCapture.file = String(file);
        openCapture(GpuCaptureScope::RANGE);
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::end() {
        if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
        if(gCapture.open) {
            if(gCapture.scope != GpuCaptureScope::RANGE) return GfxReason::GPU_CAPTURE_BUSY;   // 프레임·그래프 캡처는 저절로 닫힘
            closeCapture();
            return GfxReason::NONE;
        }
        if(gCapture.armedFrames || gCapture.armedGraph) {
            gCapture.armedFrames = 0;
            gCapture.armedGraph = nullptr;
            gCapture.result = GfxReason::GPU_CAPTURE_NOT_OPEN;
            return GfxReason::NONE;
        }
        return GfxReason::GPU_CAPTURE_NOT_OPEN;
    }

    GfxReason GpuCapture::captureGraph(const ExecGraph& graph, StringView file) {
        const GfxReason r = readyToOpen();
        if(r != GfxReason::NONE) return r;
        gCapture.file = String(file);
        gCapture.armedGraph = &graph;
        return GfxReason::NONE;
    }

    bool GpuCapture::isDone(GfxReason* reason) {
        if(gCapture.loaded) pollCapture();
        if(reason) *reason = gCapture.loaded ? gCapture.result : GfxReason::GPU_CAPTURE_MODULE;
        return !gCapture.open && !gCapture.closing && !gCapture.armedFrames && !gCapture.armedGraph;
    }
#else
    GfxReason GpuCapture::captureFrame(StringView, uint32_t) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::begin(StringView) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::end() { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::captureGraph(const ExecGraph&, StringView) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    bool GpuCapture::isDone(GfxReason* reason) {
        if(reason) *reason = GfxReason::GPU_CAPTURE_BUILD_OFF;
        return true;
    }
#endif
}
