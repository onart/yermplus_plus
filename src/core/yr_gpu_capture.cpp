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

#if YR_GPU_CAPTURE && defined(__ANDROID__)
#   include <dlfcn.h>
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
            uint32_t recentFrames = 0;      // keepRecent: 돌려 둘 프레임 수(0 = 안 함). 다른 캡처가 없을 때 scope RECENT 로 열려 있음
            // ---- 내용(FC2) ----
            bool prepared = false;
            bool contents = false;          // 아래 넷은 걸어 둔 것·열린 것의 GpuCaptureOptions
            uint64_t maxBytes = 0;
            Array<String> resources, nodes;
            // ---- 그리기 제한(FC4c): 걸어 둔 것·열린 것의 GpuCaptureOptions ----
            String drawNode;                // 비면 제한 없음
            uint32_t drawCount = 0, drawStep = 0;   // drawCount 는 지금 프레임의 것(FRAME 이면 프레임마다 drawStep 씩 늚)
            bool drawNodeSeen = false;
            void* contentNode = nullptr;    // 지금 기록 중이고 내용을 담는 노드
            uint32_t epoch = 0;             // 캡처를 열 때마다 1 씩
            Array<detail::GpuCaptureTouch> touched;
            GfxReason result = GfxReason::NONE;      // 마지막 캡처의 결과
            // ---- 지금 도는 싱크 ----
            const ExecGraph* sink = nullptr;
            bool sinkInFrame = false;
            uint32_t runCount = 0;
#   ifdef _WIN32
            HMODULE module = nullptr;
#   elif defined(__ANDROID__)
            void* module = nullptr;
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
            GpuCaptureBegin info{ gCapture.file.cStr(), scope, uint64_t(Context::frameSN), gCapture.maxBytes,
                                  scope == GpuCaptureScope::RECENT ? gCapture.recentFrames : 0 };
            gCapture.hooks.begin(&info);
            gCapture.scope = scope;
            gCapture.open = true;
            gCapture.drawNodeSeen = false;
            gCapture.touched.clear();
            ++gCapture.epoch;
        }

        void closeCapture() {
            gCapture.open = false;
            if(!gCapture.drawNode.empty() && !gCapture.drawNodeSeen) LOGWITH("GPU capture: drawNode did not run:", gCapture.drawNode);
            if(gCapture.contents) gCapture.contentNode = nullptr;   // 목록만이면 늘 비어 있음(기록 스레드가 읽는 중일 수 있어 쓰지 않음)
            gCapture.touched.clear();   // 닫히지 않은 사슬에서 쓴 것(내용을 뜰 자리가 오지 않음)
            gCapture.closing = true;
            gCapture.hooks.end();
            pollCapture();
        }

        /// 최근 목록만 돌고 있는가. 다른 캡처는 이것을 버리고 엽니다.
        bool recentOpen() noexcept { return gCapture.open && gCapture.scope == GpuCaptureScope::RECENT; }
        bool captureOpen() noexcept { return gCapture.open && gCapture.scope != GpuCaptureScope::RECENT; }

        /// 다른 캡처가 없으면 최근 목록을 빈 채로 (다시) 시작.
        void startRecent() {
            if(!gCapture.recentFrames || gCapture.open || gCapture.closing || gCapture.armedFrames || gCapture.armedGraph) return;
            gCapture.contents = false;
            openCapture(GpuCaptureScope::RECENT);
        }

        GfxReason readyToOpen() {
            if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
            pollCapture();
            if(captureOpen() || gCapture.closing || gCapture.armedFrames || gCapture.armedGraph) return GfxReason::GPU_CAPTURE_BUSY;
            return GfxReason::NONE;
        }

        void keepOptions(StringView file, const GpuCaptureOptions& o) {
            gCapture.file = String(file);
            gCapture.contents = o.contents;
            gCapture.maxBytes = o.maxBytes;
            gCapture.resources.clear();
            for(uint32_t i = 0; o.resources && i < o.resourceCount; ++i) gCapture.resources.pushBack(String(o.resources[i]));
            gCapture.nodes.clear();
            for(uint32_t i = 0; o.nodes && i < o.nodeCount; ++i) gCapture.nodes.pushBack(String(o.nodes[i]));
            gCapture.drawNode = o.drawNode ? String(o.drawNode) : String();
            gCapture.drawCount = o.drawCount;
            gCapture.drawStep = o.drawStep;
            if(!gCapture.drawNode.empty() && gCapture.nodes.empty()) gCapture.nodes.pushBack(String(o.drawNode));
        }

        /// 고른 이름이고 이 노드에서 처음이면 목록에 칸을 만들어 돌려줌.
        detail::GpuCaptureTouch* newTouch(GpuCaptureToken at, const detail::GfxObject* o) {
            if(!o || detail::isLostObject(o) || o->debugName.empty()) return nullptr;
            bool picked = false;
            for(const String& name : gCapture.resources) picked = picked || std::strcmp(name.cStr(), o->debugName.cStr()) == 0;
            if(!picked) return nullptr;
            for(const detail::GpuCaptureTouch& t : gCapture.touched) {
                if(t.at.node == at.node && !t.indirect && (t.texture.get() == o || t.buffer.get() == o || t.mesh.get() == o)) return nullptr;
            }
            gCapture.touched.pushBack(detail::GpuCaptureTouch{});
            detail::GpuCaptureTouch& t = gCapture.touched.back();
            t.at.node = at.node;
            t.at.index = GPU_CAPTURE_NODE_LEVEL;
            return &t;
        }

        /// 자원 하나: 여닫기를 한자리에서. slot 은 목록 칸에서 이 핸들이 들어갈 자리.
        template<class H>
        GfxReason captureOne(const H& h, StringView file, H detail::GpuCaptureTouch::* slot) {
            const GfxReason r = readyToOpen();
            if(r != GfxReason::NONE) return r;
            GpuCaptureOptions o;
            o.maxBytes = UINT64_MAX;
            keepOptions(file, o);
            openCapture(GpuCaptureScope::RESOURCE);
            {
                detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CAPTURE_RESOURCE);
                cap.resourceArg("resource", h);
                if(h && !detail::isLostObject(h.get()) && detail::gpuCaptureReadNow) {
                    gCapture.touched.pushBack(detail::GpuCaptureTouch{});
                    gCapture.touched.back().at = cap.at();
                    gCapture.touched.back().*slot = h;
                    detail::gpuCaptureReadNow();
                    cap.sent();
                }
                else {
                    GpuCaptureResource d;
                    detail::gpuCaptureDescribe(h, &d);
                    GpuCaptureContent c;
                    c.resource = &d;
                    c.missing = !h ? "empty handle" : detail::gpuCaptureReadNow ? "the device was lost" : "this backend cannot read contents yet";
                    detail::gpuCaptureContentAdd(cap.at(), c);
                }
            }
            closeCapture();
            return GfxReason::NONE;
        }

        // ---- ExecGraph::run 이 부름(yr_exec_graph.h) ----
        void runBegin(const ExecGraph* graph, uint64_t frame, bool sink) {
            if(sink) {
                gCapture.sink = graph;
                gCapture.sinkInFrame = frame != 0 && frame == uint64_t(Context::frameSN);
                ++gCapture.runCount;
            }
            if(graph == gCapture.armedGraph && !captureOpen()) openCapture(GpuCaptureScope::GRAPH);
        }

        void runEnd(const ExecGraph* graph, bool sink) {
            if(graph == gCapture.armedGraph) {
                gCapture.armedGraph = nullptr;
                if(captureOpen()) closeCapture();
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
#   elif defined(__ANDROID__)
            // APK 의 네이티브 라이브러리 폴더의 libyr_gpucapture.so(앱 .so 와 함께 들어감 — 이름만 주면 링커가 그 폴더에서 찾음)
            gCapture.module = dlopen("libyr_gpucapture.so", RTLD_NOW | RTLD_LOCAL);
            if(!gCapture.module) {
                const char* why = dlerror();
                LOGWITH("GPU capture: libyr_gpucapture.so not loaded:", why ? why : "?");
                return;
            }
            auto entry = reinterpret_cast<GpuCaptureEntryFn>(dlsym(gCapture.module, "yrGpuCaptureEntry"));
            if(!entry || !entry(GPU_CAPTURE_ABI, &host, &gCapture.hooks)) {
                LOGWITH("GPU capture: yrGpuCaptureEntry missing or ABI mismatch (engine ABI", GPU_CAPTURE_ABI, ")");
                gCapture.hooks = GpuCaptureHooks{};
                dlclose(gCapture.module);
                gCapture.module = nullptr;
                return;
            }
#   else
            (void)host;   // linux 는 아직 모듈이 없음 — 부르면 GPU_CAPTURE_MODULE
            return;
#   endif
            gCapture.loaded = true;
            execGraphWatch = &RUN_WATCH;
        }

        void unloadGpuCaptureModule() {
            if(!gCapture.loaded) return;
            pollCapture();   // 닫는 중이던 것은 마저 씀(그래픽스를 내린 뒤라 병렬 기록이 없음)
            if(gCapture.open || gCapture.closing) {
                if(!recentOpen()) LOGWITH("GPU capture: dropped, still open at shutdown");
                gCapture.hooks.abort();
            }
            execGraphWatch = nullptr;
#   ifdef _WIN32
            if(gCapture.module) FreeLibrary(gCapture.module);
#   elif defined(__ANDROID__)
            if(gCapture.module) dlclose(gCapture.module);
#   endif
            gCapture = CaptureState{};
        }

        void gpuCaptureFrameEnd() {
            if(!gCapture.loaded) return;
            pollCapture();
            if(gCapture.open && gCapture.scope == GpuCaptureScope::FRAME && --gCapture.framesLeft == 0) closeCapture();
            else if(gCapture.open && (gCapture.scope == GpuCaptureScope::FRAME || gCapture.scope == GpuCaptureScope::RECENT)) {
                gCapture.hooks.frame(uint64_t(Context::frameSN));
                const uint64_t next = uint64_t(gCapture.drawCount) + gCapture.drawStep;
                gCapture.drawCount = next < GPU_CAPTURE_NO_DRAW_LIMIT ? uint32_t(next) : GPU_CAPTURE_NO_DRAW_LIMIT;
            }
            if(gCapture.armedFrames && !captureOpen() && !gCapture.closing) {
                gCapture.framesLeft = gCapture.armedFrames;
                gCapture.armedFrames = 0;
                openCapture(GpuCaptureScope::FRAME);
            }
            startRecent();
        }

        void gpuCaptureDeviceLost() {
            if(!gCapture.loaded || (!gCapture.open && !gCapture.closing)) return;
            if(gCapture.scope == GpuCaptureScope::RECENT) return;   // 목록뿐이라 디바이스와 무관 — 잃기 앞의 명령을 저장할 수 있게 남김
            gCapture.hooks.abort();
            if(gCapture.contents) gCapture.contentNode = nullptr;
            gCapture.touched.clear();
            gCapture.open = false;
            gCapture.closing = false;
            gCapture.result = GfxReason::GPU_CAPTURE_DEVICE_LOST;
            LOGWITH("GPU capture: dropped, the graphics device was lost");
        }

        void* gpuCaptureNodeOpen(const ExecGraph* graph, GpuCaptureNodeKind kind, const char* name, bool parallel) {
            if(!gCapture.open) return nullptr;
            const bool limited = captureOpen() && !gCapture.drawNode.empty() && name && std::strcmp(gCapture.drawNode.cStr(), name) == 0;
            gCapture.drawNodeSeen = gCapture.drawNodeSeen || limited;
            const GpuCaptureNode info{ kind, name, gCapture.runCount, gCapture.sinkInFrame, graph == gCapture.sink, parallel,
                                       limited ? gCapture.drawCount : GPU_CAPTURE_NO_DRAW_LIMIT };
            void* const node = gCapture.hooks.nodeOpen(&info);
            if(gpuCaptureContents()) {
                bool wanted = gCapture.nodes.empty();
                for(const String& n : gCapture.nodes) wanted = wanted || (name && std::strcmp(n.cStr(), name) == 0);
                gCapture.contentNode = wanted ? node : nullptr;
            }
            return node;
        }

        void gpuCaptureNodeClose(void* node) {
            if(node) gCapture.hooks.nodeClose(node);
        }

        bool gpuCapturePrepared() noexcept { return gCapture.prepared; }
        bool gpuCaptureContents() noexcept { return captureOpen() && gCapture.contents; }
        bool gpuCaptureWants(void* node) noexcept { return node && node == gCapture.contentNode; }
        uint32_t gpuCaptureEpoch() noexcept { return gCapture.open ? gCapture.epoch : 0; }
        Array<GpuCaptureTouch>& gpuCaptureTouched() noexcept { return gCapture.touched; }

        const char* gpuCaptureFormatName(TextureFormat format) noexcept {
            switch(format) {
                case TextureFormat::NONE: return "NONE";
                case TextureFormat::RGBA8_UNORM: return "RGBA8_UNORM";
                case TextureFormat::RGBA8_SRGB: return "RGBA8_SRGB";
                case TextureFormat::BGRA8_UNORM: return "BGRA8_UNORM";
                case TextureFormat::BGRA8_SRGB: return "BGRA8_SRGB";
                case TextureFormat::R8_UNORM: return "R8_UNORM";
                case TextureFormat::RG8_UNORM: return "RG8_UNORM";
                case TextureFormat::RGBA16_FLOAT: return "RGBA16_FLOAT";
                case TextureFormat::R32_FLOAT: return "R32_FLOAT";
                case TextureFormat::D24_UNORM_S8_UINT: return "D24_UNORM_S8_UINT";
                case TextureFormat::D32_FLOAT: return "D32_FLOAT";
                case TextureFormat::BC4_UNORM: return "BC4_UNORM";
                case TextureFormat::BC7_UNORM: return "BC7_UNORM";
                case TextureFormat::BC7_SRGB: return "BC7_SRGB";
                case TextureFormat::EAC_R11_UNORM: return "EAC_R11_UNORM";
                case TextureFormat::ETC2_RGBA8_UNORM: return "ETC2_RGBA8_UNORM";
                case TextureFormat::ETC2_RGBA8_SRGB: return "ETC2_RGBA8_SRGB";
                case TextureFormat::ASTC_4X4_UNORM: return "ASTC_4X4_UNORM";
                case TextureFormat::ASTC_4X4_SRGB: return "ASTC_4X4_SRGB";
                case TextureFormat::RG16_FLOAT: return "RG16_FLOAT";
                case TextureFormat::R32_UINT: return "R32_UINT";
                case TextureFormat::R32_SINT: return "R32_SINT";
                case TextureFormat::RG32_UINT: return "RG32_UINT";
                case TextureFormat::RGBA32_UINT: return "RGBA32_UINT";
            }
            return "UNKNOWN";
        }

        uint32_t gpuCaptureContentAdd(GpuCaptureToken at, const GpuCaptureContent& info, const void* data) {
            return gCapture.open ? gCapture.hooks.contentAdd(at, &info, data) : 0;
        }

        void gpuCaptureArrived(const ReadbackResult& result, void* user) {
            if(!gCapture.loaded) return;
            const char* missing = nullptr;
            if(result.result == GfxResult::DEVICE_LOST) missing = "the device was lost";
            else if(result.result != GfxResult::OK) missing = "the readback failed";
            gCapture.hooks.contentData(uint32_t(uintptr_t(user)), result.data, result.size, missing);
        }

        void gpuCaptureTouch(GpuCaptureToken at, const Texture& h) {
            if(GpuCaptureTouch* t = newTouch(at, h.get())) t->texture = h;
        }
        void gpuCaptureTouch(GpuCaptureToken at, const StorageBuffer& h) {
            if(GpuCaptureTouch* t = newTouch(at, h.get())) t->buffer = h;
        }
        void gpuCaptureTouch(GpuCaptureToken at, const Mesh& h) {
            if(GpuCaptureTouch* t = newTouch(at, h.get())) t->mesh = h;
        }

        void GpuCaptureCommand::indirect(const StorageBuffer& args, uint64_t offset, uint64_t size) {
            if(!wantsContents()) return;
            gCapture.touched.pushBack(GpuCaptureTouch{});
            GpuCaptureTouch& t = gCapture.touched.back();
            t.at = token;
            t.buffer = args;
            t.indirect = true;
            t.offset = offset;
            t.size = size;
        }

        void* gpuCaptureOutside() noexcept { return gCapture.open ? GPU_CAPTURE_OUTSIDE : nullptr; }

        void GpuCaptureCommand::open(void* node, GpuCaptureOp op) { token = gCapture.hooks.commandBegin(node, op); }
        void GpuCaptureCommand::put(const GpuCaptureArg& arg) { gCapture.hooks.commandArg(token, &arg); }
        void GpuCaptureCommand::markSent() { gCapture.hooks.commandSent(token); }
        bool GpuCaptureCommand::markDrawn() { return gCapture.hooks.commandDraw(token); }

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
            if(gpuCaptureMeshSize) gpuCaptureMeshSize(h, out->size);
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

    GfxReason GpuCapture::prepare() {
        if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
        gCapture.prepared = true;
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::captureFrame(StringView file, uint32_t frames, const GpuCaptureOptions& options) {
        const GfxReason r = readyToOpen();
        if(r != GfxReason::NONE) return r;
        keepOptions(file, options);
        gCapture.armedFrames = frames ? frames : 1;
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::begin(StringView file, const GpuCaptureOptions& options) {
        const GfxReason r = readyToOpen();
        if(r != GfxReason::NONE) return r;
        keepOptions(file, options);
        openCapture(GpuCaptureScope::RANGE);
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::end() {
        if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
        if(captureOpen()) {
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

    GfxReason GpuCapture::captureGraph(const ExecGraph& graph, StringView file, const GpuCaptureOptions& options) {
        const GfxReason r = readyToOpen();
        if(r != GfxReason::NONE) return r;
        keepOptions(file, options);
        gCapture.armedGraph = &graph;
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::keepRecent(uint32_t frames) {
        if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
        gCapture.recentFrames = frames;
        if(recentOpen()) {   // 모으던 것은 버림
            if(frames) openCapture(GpuCaptureScope::RECENT);
            else {
                gCapture.open = false;
                const GpuCaptureBegin none{ "", GpuCaptureScope::RANGE, 0, 0, 0 };   // 기록 중인 노드가 있을 수 있어 abort 대신
                gCapture.hooks.begin(&none);
            }
        }
        else startRecent();
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::saveRecent(StringView file) {
        if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
        pollCapture();
        if(captureOpen() || gCapture.closing || gCapture.armedFrames || gCapture.armedGraph) return GfxReason::GPU_CAPTURE_BUSY;
        if(!recentOpen()) return GfxReason::GPU_CAPTURE_NOT_OPEN;
        const String path(file);
        gCapture.open = false;
        gCapture.closing = true;
        gCapture.hooks.save(path.cStr());
        pollCapture();
        return GfxReason::NONE;
    }

    GfxReason GpuCapture::captureResource(const Texture& h, StringView file) { return captureOne(h, file, &detail::GpuCaptureTouch::texture); }
    GfxReason GpuCapture::captureResource(const StorageBuffer& h, StringView file) { return captureOne(h, file, &detail::GpuCaptureTouch::buffer); }
    GfxReason GpuCapture::captureResource(const Mesh& h, StringView file) { return captureOne(h, file, &detail::GpuCaptureTouch::mesh); }

    GfxReason GpuCapture::attach(StringView name, const void* data, size_t size, TextureFormat format, uint32_t width, uint32_t height) {
        if(!gCapture.loaded) return GfxReason::GPU_CAPTURE_MODULE;
        if(!captureOpen()) return GfxReason::GPU_CAPTURE_NOT_OPEN;
        const String text(name);
        detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::ATTACH);
        cap.textArg("name", text.cStr());
        const bool image = format != TextureFormat::NONE && width && height;
        // 그림이면 크기가 맞아야 함. 안 맞으면 그냥 바이트로 담음(건너뜀으로 표시)
        const bool fits = !image || (!isCompressedFormat(format) && uint64_t(width) * height * formatBytes(format) == size);
        GpuCaptureContent c;
        c.kind = GpuCaptureContentKind::ATTACHMENT;
        c.name = text.cStr();
        if(image && fits) {
            c.format = detail::gpuCaptureFormatName(format);
            c.width = width;
            c.height = height;
        }
        c.size = data ? size : 0;
        if(!c.size) c.missing = "no data";
        detail::gpuCaptureContentAdd(cap.at(), c, data);
        if(fits && c.size) cap.sent();
        return GfxReason::NONE;
    }

    bool GpuCapture::isDone(GfxReason* reason) {
        if(gCapture.loaded) pollCapture();
        if(reason) *reason = gCapture.loaded ? gCapture.result : GfxReason::GPU_CAPTURE_MODULE;
        return !captureOpen() && !gCapture.closing && !gCapture.armedFrames && !gCapture.armedGraph;
    }
#else
    GfxReason GpuCapture::prepare() { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::captureFrame(StringView, uint32_t, const GpuCaptureOptions&) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::begin(StringView, const GpuCaptureOptions&) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::end() { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::captureGraph(const ExecGraph&, StringView, const GpuCaptureOptions&) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::keepRecent(uint32_t) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::saveRecent(StringView) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::captureResource(const Texture&, StringView) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::captureResource(const StorageBuffer&, StringView) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::captureResource(const Mesh&, StringView) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    GfxReason GpuCapture::attach(StringView, const void*, size_t, TextureFormat, uint32_t, uint32_t) { return GfxReason::GPU_CAPTURE_BUILD_OFF; }
    bool GpuCapture::isDone(GfxReason* reason) {
        if(reason) *reason = GfxReason::GPU_CAPTURE_BUILD_OFF;
        return true;
    }
#endif
}
