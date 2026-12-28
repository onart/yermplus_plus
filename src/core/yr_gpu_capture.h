#ifndef YR_GPU_CAPTURE_H_
#define YR_GPU_CAPTURE_H_

// 프레임 캡처(spec-65 FC): 프로그램이 정한 순간에 나간 GPU 명령을 JSON 파일로 남깁니다. 엔진에는 고리(함수 표)만 있고 목록을 모아 쓰는 일은
// 캡처 모듈 yr_gpucapture(win DLL — 실행 파일 옆, android .so — APK 안, 웹은 앱에 정적 연결)가 합니다.
//   빌드 스위치  CMake YERM_GPU_CAPTURE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_GPU_CAPTURE(yr_gpu_capture_abi.h).
//   한 캡처      연 때부터 닫은 때까지 나간 것. 여는 법 셋: 다음 프레임(captureFrame)·구간(begin/end)·그래프 하나의 다음 실행(captureGraph).
//               자원 하나만 지금 상태로 남기는 것은 captureResource.
//               한 번에 하나만 — 겹치면 GPU_CAPTURE_BUSY.
//   최근 목록     keepRecent 로 켜 두면 최근 몇 프레임의 명령 목록을 메모리에 돌려 두고, 일이 난 뒤 saveRecent 로 남깁니다(내용은 없음).
//   담는 것      노드마다 명령(순번·인자·자원 이름과 번호)과, 노드 밖의 생성·갱신·해제·읽기. 검사에 걸려 나가지 않은 명령은 "skipped".
//               자원 번호는 처음 나온 차례라 같은 장면이면 같습니다. 실행마다 다를 수 있는 값은 "unstable" 칸에만 둡니다.
//   내용         GpuCaptureOptions::contents 면 자원의 바이트도 담습니다(JSON 옆의 .bin 하나 — JSON 의 "contents" 가 자리·크기를 가리킴).
//               노드 끝의 색·깊이 타깃, 묶은 유니폼 칸, 간접 인자, 이름으로 고른 텍스처·저장 버퍼·메시(그것을 쓴 노드의 끝마다). 못 담은 것은
//               "missing" 에 까닭. GPU 에서 읽어 오므로 닫은 뒤 몇 프레임 지나야 isDone 이 참입니다.
//               사슬(RenderPassChain)은 서브패스 사이를 끊지 않고 끝에 남은 첨부만 마지막 서브패스 노드에 적습니다.
//               내용을 담는 동안은 병렬 표시된 노드도 직렬로 기록합니다. 시간은 재지 마세요.
//   그리기 제한   GpuCaptureOptions::drawNode 의 노드에서 처음 몇 번째 그리기까지만 실제로 그립니다 — 어느 그리기가 그림을 바꿨는지 보는 데 씁니다.
//               잡는 동안 화면도 그만큼 덜 그려집니다. drawStep 으로 여러 프레임을 이어 잡아 견주려면 장면이 멈춰 있어야 합니다.
//               사슬의 서브패스면 남는 그림은 사슬 끝의 것뿐이고, 화면에 바로 그리는 노드는 그림을 담지 못합니다.
//   보기         python scripts/gpucapture.py <캡처>.json → 브라우저로 여는 HTML 한 장(--extract 폴더 면 PNG·원시 파일).
//   백엔드       모두 같은 꼴의 목록을 냅니다. android 는 앱이 쓸 수 있는 폴더의 경로를 주고 adb 로 가져옵니다. linux 는 모듈이 아직 없습니다.
// 모두 tick 스레드에서 부릅니다.

#include "yr_array.h"
#include "yr_gfx.h"
#include "yr_gfx_pass.h"
#include "yr_gpu_capture_abi.h"

namespace yr {

    /// 무엇을 담을까. 이름은 setDebugName 의 것이고, 여는 함수가 복사합니다.
    struct GpuCaptureOptions {
        /// 자원의 바이트도 담음. 거짓이면 명령 목록만.
        bool contents = true;
        /// 내용을 담을 자원의 이름들(텍스처·저장 버퍼·메시). 타깃·유니폼·간접 인자는 고르지 않아도 담습니다.
        const char* const* resources = nullptr;
        uint32_t resourceCount = 0;
        /// 내용을 담을 노드의 이름들. 비면 모두. 명령 목록은 늘 모든 노드를 담습니다.
        const char* const* nodes = nullptr;
        uint32_t nodeCount = 0;
        /// 담는 내용의 상한(바이트). 넘는 것은 빼고 그렇게 적습니다.
        uint64_t maxBytes = 256ull << 20;
        /// 이 이름의 노드에서 앞에서부터 drawCount 번의 그리기만 냅니다(널이면 제한 없음). 나머지는 목록에 "limited" 로 남습니다. 같은 이름의 노드가
        /// 여럿이면 저마다 셉니다. 간접 그리기는 호출 하나가 한 번이고, 디스패치·검사에 걸린 그리기·저수준 접근은 세지 않습니다.
        /// nodes 가 비어 있으면 내용은 이 노드의 것만 담습니다.
        const char* drawNode = nullptr;
        uint32_t drawCount = 0;
        /// captureFrame 으로 여러 프레임을 잡을 때 프레임마다 더 그릴 수(k 번째 프레임은 drawCount + k * drawStep 번까지).
        uint32_t drawStep = 0;
    };

    class GpuCapture {
    public:
        /// 이 뒤에 만드는 렌더 패스의 타깃을 캡처가 읽을 수 있게 합니다(타깃 메모리와 타일 GPU 비용이 늚, 되돌리지 않음). 앞에 만든 패스의 타깃은
        /// 내용 없이 까닭만 남습니다. 앱에서 보이는 옵션·검사는 그대로입니다. WebGL/GLES 는 타깃은 없어도 되고 유니폼 내용에만 듭니다.
        static GfxReason prepare();
        /// 다음 tick 시작부터 frames 프레임을 file(UTF-8 경로, 폴더는 있어야 함)에 잡습니다. 됐으면 GfxReason::NONE.
        static GfxReason captureFrame(StringView file, uint32_t frames = 1, const GpuCaptureOptions& options = {});
        /// 지금부터 end 까지. 화면 표시가 없어도, 프레임을 넘겨도 됩니다.
        static GfxReason begin(StringView file, const GpuCaptureOptions& options = {});
        /// begin 으로 연 것을 닫습니다. 아직 시작하지 않은 captureFrame·captureGraph 는 거둡니다. 닫을 것이 없으면 GPU_CAPTURE_NOT_OPEN.
        static GfxReason end();
        /// graph 가 다음에 돌 때 그 실행(끌려온 선행 포함)만 잡습니다. 프레임 트리에 걸리지 않은 그래프도 됩니다.
        static GfxReason captureGraph(const ExecGraph& graph, StringView file, const GpuCaptureOptions& options = {});
        /// 최근 frames 프레임의 명령 목록을 메모리에 돌려 둡니다(0 이면 그만둠). 명령마다 CPU 시간과 메모리가 듭니다. 다른 캡처를 여는 동안은 쉬고, 그것과
        /// saveRecent 가 끝나면 빈 채로 다시 모읍니다. 이미 켜져 있을 때 부르면 모은 것을 버리고 새로 시작합니다.
        static GfxReason keepRecent(uint32_t frames);
        /// 돌려 둔 목록(지금 프레임의 여기까지 포함)을 파일로. 디바이스를 잃은 뒤에도 됩니다 — 명령이 없는 프레임은 세지 않아 잃기 앞의 것이 남아 있습니다.
        /// 디바이스를 다시 만들어 계속 그리면(DeviceLostPolicy::RECREATE) 곧 밀려나므로 잃은 알림(onDeviceLost)에서 부릅니다.
        /// 끝났는지는 isDone. keepRecent 를 안 켰으면 GPU_CAPTURE_NOT_OPEN, 다른 캡처가 있으면 GPU_CAPTURE_BUSY.
        static GfxReason saveRecent(StringView file);
        /// 자원 하나의 지금 내용만(텍스처는 모든 밉·층). 노드를 기록하는 중에는 부르지 않습니다.
        static GfxReason captureResource(const Texture& resource, StringView file);
        static GfxReason captureResource(const StorageBuffer& resource, StringView file);
        static GfxReason captureResource(const Mesh& resource, StringView file);
        /// 열린 캡처에 앱의 바이트를 붙입니다(견줄 정답·입력 등). format 과 크기를 주면 그림으로 봅니다(행 사이 패딩 없음). 열린 것이 없으면
        /// GPU_CAPTURE_NOT_OPEN. contents 가 거짓이어도 담습니다.
        static GfxReason attach(StringView name, const void* data, size_t size, TextureFormat format = TextureFormat::NONE, uint32_t width = 0,
                                uint32_t height = 0);
        /// 열렸거나 걸어 둔 캡처가 없고 파일까지 다 썼는가(돌려 두는 최근 목록은 치지 않음). 병렬 기록이나 읽어 오는 내용이 남았으면 end 뒤에도 잠시 거짓입니다(tick 이 돌아야 참이 됨).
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
        // ---- 내용(FC2). 담는 동안은 모든 노드가 직렬이라 tick 에서만 불립니다 ----
        /// prepare 를 불렀는가(백엔드가 타깃을 만들 때 봄).
        bool gpuCapturePrepared() noexcept;
        /// 열린 캡처가 내용을 담는가 — 그동안 백엔드는 병렬 노드를 직렬로 기록합니다.
        bool gpuCaptureContents() noexcept;
        /// 이 노드의 내용을 담는가. 아니면 백엔드는 아무것도 하지 않습니다.
        bool gpuCaptureWants(void* node) noexcept;
        /// 노드가 닫힌 뒤(사슬)에 내용을 달 때: 열 때 받아 둔 값과 지금이 같으면 그 노드가 아직 살아 있음. 닫힌 캡처면 0.
        uint32_t gpuCaptureEpoch() noexcept;
        const char* gpuCaptureFormatName(TextureFormat format) noexcept;
        /// 모듈의 contentAdd. 0 이 아니면 그 번호를 user 로 한 gpuCaptureArrived 읽기를 겁니다.
        uint32_t gpuCaptureContentAdd(GpuCaptureToken at, const GpuCaptureContent& info, const void* data = nullptr);
        /// ReadbackCallback 꼴.
        void gpuCaptureArrived(const ReadbackResult& result, void* user);
        /// 노드가 쓴 고른 자원과 간접 인자 범위. 핸들이 하나만 차 있습니다.
        struct GpuCaptureTouch {
            GpuCaptureToken at;
            Texture texture;
            StorageBuffer buffer;
            Mesh mesh;
            bool indirect = false;      // buffer 의 [offset, offset + size)
            uint64_t offset = 0, size = 0;
        };
        /// 백엔드가 노드 끝(사슬은 사슬 끝)에서 내용을 뜨고 비웁니다.
        Array<GpuCaptureTouch>& gpuCaptureTouched() noexcept;
        /// 노드 밖에서 gpuCaptureTouched 를 지금 뜨고 비우는 백엔드 함수(captureResource). 내용을 못 뜨는 백엔드는 비워 둡니다.
        inline void (*gpuCaptureReadNow)() = nullptr;
        /// 메시의 크기(정점 수·보폭·인덱스 수·인덱스 크기, 만들 때의 용량). 고리가 있는 백엔드가 init 에서 채웁니다(Mesh::byteLayout 은 없는 백엔드가 있음).
        inline void (*gpuCaptureMeshSize)(const Mesh& mesh, uint32_t (&out)[4]) = nullptr;
        // 고른 이름이면 gpuCaptureTouched 에(노드마다 한 번).
        void gpuCaptureTouch(GpuCaptureToken at, const Texture& h);
        void gpuCaptureTouch(GpuCaptureToken at, const StorageBuffer& h);
        void gpuCaptureTouch(GpuCaptureToken at, const Mesh& h);
        template<class H> void gpuCaptureTouch(GpuCaptureToken, const H&) {}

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
            /// 그리기: sent 대신, 실제 호출 바로 앞에서. 거짓이면 그리지 말고 빠짐(그리기 제한).
            bool drawn() { return !token.node || markDrawn(); }
            bool active() const noexcept { return token.node != nullptr; }
            /// 이 명령에 내용을 다는가.
            bool wantsContents() const noexcept { return token.node && gpuCaptureWants(token.node); }
            GpuCaptureToken at() const noexcept { return token; }
            /// 세트·표를 거쳐 쓴 자원.
            template<class H> void touch(const H& handle) { gpuCaptureTouch(token, handle); }
            /// 간접 인자의 읽는 범위.
            void indirect(const StorageBuffer& args, uint64_t offset, uint64_t size);

        private:
            void open(void* node, GpuCaptureOp op);
            void put(const GpuCaptureArg& arg);
            void markSent();
            bool markDrawn();
            template<class H>
            void putResource(const char* key, GpuCaptureArgKind kind, const H& handle) {
                GpuCaptureResource r;
                gpuCaptureDescribe(handle, &r);
                GpuCaptureArg a{ key, kind, 1, {} };
                a.pointer = &r;
                put(a);
                if(gpuCaptureWants(token.node)) gpuCaptureTouch(token, handle);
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
