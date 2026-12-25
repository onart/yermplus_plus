#ifndef YR_GPU_CAPTURE_H_
#define YR_GPU_CAPTURE_H_

// 프레임 캡처(spec-65 FC): 프로그램이 정한 순간에 나간 GPU 명령을 JSON 파일로 남깁니다. 엔진에는 고리(함수 표)만 있고 목록을 모아 쓰는 일은
// 캡처 모듈 yr_gpucapture(win DLL — 실행 파일 옆, 웹은 앱에 정적 연결)가 합니다.
//   빌드 스위치  CMake YERM_GPU_CAPTURE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_GPU_CAPTURE(yr_gpu_capture_abi.h).
//   한 캡처      연 때부터 닫은 때까지 나간 것. 여는 법 셋: 다음 프레임(captureFrame)·구간(begin/end)·그래프 하나의 다음 실행(captureGraph).
//               한 번에 하나만 — 겹치면 GPU_CAPTURE_BUSY.
//   담는 것      노드마다 명령(순번·인자·자원 이름과 번호)과, 노드 밖의 생성·갱신·해제·읽기. 검사에 걸려 나가지 않은 명령은 "skipped".
//               자원 번호는 처음 나온 차례라 같은 장면이면 같습니다. 실행마다 다를 수 있는 값은 "unstable" 칸에만 둡니다.
//   백엔드       Vulkan·WebGL/GLES. 나머지는 노드·명령이 비어 있습니다(FC3).
// 모두 tick 스레드에서 부릅니다.

#include "yr_gfx.h"
#include "yr_gfx_pass.h"
#include "yr_gpu_capture_abi.h"

namespace yr {

    class GpuCapture {
    public:
        /// 다음 tick 시작부터 frames 프레임을 file(UTF-8 경로, 폴더는 있어야 함)에 잡습니다. 됐으면 GfxReason::NONE.
        static GfxReason captureFrame(StringView file, uint32_t frames = 1);
        /// 지금부터 end 까지. 화면 표시가 없어도, 프레임을 넘겨도 됩니다.
        static GfxReason begin(StringView file);
        /// begin 으로 연 것을 닫습니다. 아직 시작하지 않은 captureFrame·captureGraph 는 거둡니다. 닫을 것이 없으면 GPU_CAPTURE_NOT_OPEN.
        static GfxReason end();
        /// graph 가 다음에 돌 때 그 실행(끌려온 선행 포함)만 잡습니다. 프레임 트리에 걸리지 않은 그래프도 됩니다.
        static GfxReason captureGraph(const ExecGraph& graph, StringView file);
        /// 열렸거나 걸어 둔 캡처가 없고 파일까지 다 썼는가. 병렬 기록이 남았으면 end 뒤에도 잠시 거짓입니다.
        /// reason 에는 마지막 캡처의 결과(NONE = 파일이 있음).
        static bool isDone(GfxReason* reason = nullptr);
    };

    namespace detail {
#if YR_GPU_CAPTURE
        /// 모듈 올리기·내리기(Context 가 그래픽스 초기화 앞·해제 뒤에).
        void loadGpuCaptureModule();
        void unloadGpuCaptureModule();
        /// Context::tick 이 프레임마다(지난 프레임을 다 낸 뒤).
        void gpuCaptureFrameEnd();
        /// 디바이스를 회수한 뒤(병렬 기록이 모두 끝나 있음): 열린 캡처를 GPU_CAPTURE_DEVICE_LOST 로 버림.
        void gpuCaptureDeviceLost();

        /// 백엔드: 노드 기록 앞(tick, 도는 차례)·뒤. 안 잡는 중이면 nullptr.
        void* gpuCaptureNodeOpen(const ExecGraph* graph, GpuCaptureNodeKind kind, const char* name, bool parallel);
        void gpuCaptureNodeClose(void* node);
        /// 노드 머리의 TARGETS 한 줄: 그리는 패스와 타깃·불러오기·지울 값(tick 에서, nodeOpen 바로 뒤). node 가 nullptr 이면 아무것도 안 함.
        void gpuCaptureTargets(void* node, const RenderPass& pass, const RenderPassCreationOptions& o, const Texture* colors, uint32_t colorCount,
                               const Texture& depth);
        /// 노드 밖 명령의 node 값. 안 잡는 중이면 nullptr.
        void* gpuCaptureOutside() noexcept;

        // 자원 설명(빈 핸들은 serial 0). 기록 스레드에서도 불리므로 핸들을 복사하지 않습니다.
        void gpuCaptureDescribe(const Mesh& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const UniformBuffer& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const StorageBuffer& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const Sampler& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const Texture& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const CopyTarget& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const ShaderModule& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const Pipeline& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const ComputePipeline& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const ShaderResourceSet& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const AccelerationStructure& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const TextureTable& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const RenderPass& h, GpuCaptureResource* out);
        void gpuCaptureDescribe(const RenderPassChain& h, GpuCaptureResource* out);

        /// 백엔드 함수 하나의 기록. 함수 머리에서 만들고(node 가 nullptr 이면 아무것도 안 함) 인자를 넣은 뒤, 검사를 지나 실제로 내면 sent().
        /// sent 를 부르지 않고 빠지면 「건너뜀」으로 남습니다.
        class GpuCaptureCommand {
        public:
            GpuCaptureCommand(void* node, GpuCaptureOp op) { if(node) open(node, op); }
            GpuCaptureCommand(const GpuCaptureCommand&) = delete;
            GpuCaptureCommand& operator=(const GpuCaptureCommand&) = delete;

            GpuCaptureCommand& uintArg(const char* key, uint64_t v) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::UINT, 1, {} }; a.u = v; put(a); }
                return *this;
            }
            GpuCaptureCommand& intArg(const char* key, int64_t v) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::INT, 1, {} }; a.i = v; put(a); }
                return *this;
            }
            GpuCaptureCommand& realArg(const char* key, double v) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::REAL, 1, {} }; a.real = v; put(a); }
                return *this;
            }
            GpuCaptureCommand& textArg(const char* key, const char* v) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::TEXT, 1, {} }; a.pointer = v; put(a); }
                return *this;
            }
            GpuCaptureCommand& bytesArg(const char* key, const void* v, uint32_t bytes) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::BYTES, v ? bytes : 0, {} }; a.pointer = v; put(a); }
                return *this;
            }
            GpuCaptureCommand& uintsArg(const char* key, const uint32_t* v, uint32_t count) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::UINTS, v ? count : 0, {} }; a.pointer = v; put(a); }
                return *this;
            }
            GpuCaptureCommand& realsArg(const char* key, const float* v, uint32_t count) {
                if(token.node) { GpuCaptureArg a{ key, GpuCaptureArgKind::REALS, v ? count : 0, {} }; a.pointer = v; put(a); }
                return *this;
            }
            template<class H>
            GpuCaptureCommand& resourceArg(const char* key, const H& handle) {
                if(token.node) putResource(key, GpuCaptureArgKind::RESOURCE, handle);
                return *this;
            }
            /// 같은 key 로 거듭 부르면 배열.
            template<class H>
            GpuCaptureCommand& resourcesArg(const char* key, const H& handle) {
                if(token.node) putResource(key, GpuCaptureArgKind::RESOURCES, handle);
                return *this;
            }
            // 만들기(CREATE)의 옵션: "type" 과 주요 칸. 데이터는 담지 않습니다.
            void options(const MeshCreationOptions& o);
            void options(const UniformBufferCreationOptions& o);
            void options(const StorageBufferCreationOptions& o);
            void options(const SamplerCreationOptions& o);
            void options(const TextureCreationOptions& o);
            void options(const ShaderModuleCreationOptions& o);
            void options(const PipelineCreationOptions& o);
            void options(const ComputePipelineCreationOptions& o);
            void options(const ShaderResourceSetCreationOptions& o);
            void options(const TextureTableCreationOptions& o);
            void options(const RenderPassCreationOptions& o);
            void options(const RenderPassChainCreationOptions& o);
            void sent() { if(token.node) markSent(); }
            bool active() const noexcept { return token.node != nullptr; }

        private:
            void open(void* node, GpuCaptureOp op);
            void put(const GpuCaptureArg& arg);
            void markSent();
            template<class H>
            void putResource(const char* key, GpuCaptureArgKind kind, const H& handle) {
                GpuCaptureResource r;
                gpuCaptureDescribe(handle, &r);
                GpuCaptureArg a{ key, kind, 1, {} };
                a.pointer = &r;
                put(a);
            }
            GpuCaptureToken token;
        };
#else
        inline void loadGpuCaptureModule() {}
        inline void unloadGpuCaptureModule() {}
        inline void gpuCaptureFrameEnd() {}
        inline void gpuCaptureDeviceLost() {}
#endif
    }
}

/// 캡처 고리 한 줄(백엔드용). 빌드 스위치가 꺼지면 통째로 사라집니다.
#if YR_GPU_CAPTURE
#   define YR_CAPTURE(...) __VA_ARGS__
#else
#   define YR_CAPTURE(...)
#endif

#endif // YR_GPU_CAPTURE_H_
