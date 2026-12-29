#ifndef YR_GFX_H_
#define YR_GFX_H_

#include "yr_exec_graph.h"
#include "yr_gfx_resource.h"
#include "../math/yr_projection.h"

#include <cstddef>
#include "yr_unique_ptr.h"
#include "yr_array.h"

// GPU 측정·디버그 이름 빌드 스위치 YR_GPU_PROFILE 는 yr_gfx_resource.h 가 정합니다(핸들의 디버그 이름 칸이 그 헤더에 있음).

// YR_GFX_VALIDATION_ERROR(...): 백엔드의 검증 계층·디버그 메시지 콜백이 오류를 받았을 때. gfxValidationErrorCount 를 올리고 YR_DEBUG_ALERT 로
// 알립니다(부르는 쪽이 yr_log.h 를 include).
#define YR_GFX_VALIDATION_ERROR(...) do { ::yr::detail::countGfxValidationError(); YR_DEBUG_ALERT(__VA_ARGS__); } while (0)

namespace yr {
    /// 빌드된 백엔드의 클립 공간 규약. 투영·역투영·절두체 함수에 넘깁니다(yr_projection.h).
    /// GL(4.6)은 glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE) 이라 STANDARD 입니다. UPPER_LEFT 는 렌더 타깃의 행 순서를 D3D 와 같게
    /// 만들고(오프스크린 결과를 샘플링해도 뒤집히지 않음), 화면 패스는 FBO 에 그린 뒤 위아래를 뒤집어 기본 프레임버퍼로 옮깁니다.
    /// GLES·WebGL 은 glClipControl 이 없어 Z_MINUS1 입니다. 다만 오프스크린 패스는 Z_MINUS1_Y_FLIPPED 이므로 패스에 그릴 투영은
    /// RenderPass::clipConvention() 으로 고르는 것이 기본입니다(이 상수는 화면 패스의 값).
#if defined(YR_USE_VULKAN)
    inline constexpr ClipConvention NATIVE_CLIP_CONVENTION = ClipConvention::Y_FLIPPED;
#elif defined(YR_USE_D3D11) || defined(YR_USE_D3D12) || defined(YR_USE_WEBGPU) || defined(YR_USE_GL3)
    inline constexpr ClipConvention NATIVE_CLIP_CONVENTION = ClipConvention::STANDARD;
#elif defined(YR_USE_GLES3) || defined(YR_USE_WEBGL)
    inline constexpr ClipConvention NATIVE_CLIP_CONVENTION = ClipConvention::Z_MINUS1;
#endif
    // 백엔드 표식이 없는 번역 단위(백엔드와 무관한 코드)에는 정의하지 않습니다 — 쓰면 컴파일 오류.

    /// 링크된 그래픽스 백엔드의 이름. src/gfx/<backend>/ 의 번역 단위가 정확히 하나 정의합니다.
    const char* backendName() noexcept;
    /// 링크된 백엔드가 읽는 셰이더 블롭 대상(1 << ShaderTarget 의 합 — Vulkan SPIRV, D3D11 DXBC, D3D12 DXIL, GL GLSL, GLES ESSL|ESSL_FETCH,
    /// WebGL ESSL, WebGPU WGSL). 곁 팩을 붙일 때 attachAssetPack(path, shaderTargets)에 넘깁니다(spec-26, platform/yr_file.h).
    uint32_t backendShaderTargets() noexcept;
    /// 지금까지 백엔드 검증 계층·디버그 메시지가 오류로 보낸 수(Vulkan severity ≥ ERROR, D3D12·D3D11 심각도 ≤ ERROR, GL DEBUG_TYPE_ERROR,
    /// WebGPU 잡히지 않은 오류). 엔진이 막지 못한 잘못된 사용입니다. 릴리스에서도 셉니다(검증 계층을 켰을 때). gputest 는 0 이 아니면 실패.
    /// 일부러 틀린 값을 넣어 거절을 보는 YR_DEBUG_ALERT 는 세지 않습니다(debugAlertCount 와 따로).
    uint32_t gfxValidationErrorCount() noexcept;

    namespace detail {
        /// recreateGraphicsDevice·restoreDevice 의 결과(spec-62). PENDING 은 웹처럼 브라우저가 돌려줄 때까지 기다리는 중(뒤의 tick 에 이어짐).
        enum class DeviceRecreate : uint8_t { DONE, PENDING, FAILED };

        /// YR_GFX_VALIDATION_ERROR 가 부릅니다(gfxValidationErrorCount 를 올림). 어느 스레드에서 불러도 됩니다.
        void countGfxValidationError() noexcept;
        /// 프레임 트리거가 싱크를 다 돈 뒤 부릅니다. 기록했지만 아직 내지 않은 병렬 노드(싱크가 표시하지 못해 조인하지 않은 것 등)를
        /// 도는 순서대로 냅니다. 링크된 백엔드가 정의합니다(직렬 백엔드는 빈 구현).
        void flushGraphicsFrame();

        // ---- 읽기 표 (yr_gfx.cpp). 백엔드가 씁니다 ----
        /// 새 표를 냅니다. 콜백을 부를 때까지 "기다리는 표"로 남고, 그동안 읽기 펌프(PRIORITY_READBACK 의 Updatee)가 살아 있습니다.
        uint64_t issueReadbackTicket();
        /// 백엔드가 그 표의 콜백을 부른 직후에.
        void retireReadbackTicket(uint64_t id);
        /// 원본이 맞지 않는 등 바로 실패한 요청: 표를 내고, 다음 펌프에서 실패 결과로 콜백을 부릅니다.
        ReadbackTicket failReadback(ReadbackCallback callback, void* user, GfxResult result);
        /// 미뤄 둔 실패 콜백을 지금 부릅니다. 백엔드가 Graphics::free 에서 자기 것을 DEVICE_LOST 로 부른 뒤 부릅니다.
        void flushReadbackFailures();
        /// 읽기 펌프가 매 프레임 부릅니다. 펜스가 지난 읽기의 콜백을 부릅니다. 링크된 백엔드가 정의합니다.
        void pollReadbacks();

        // ---- 디바이스 잃음 (yr_gfx.cpp, spec-62). 흐름: 백엔드가 알아챔 → 다음 tick 맨 앞에서 회수 → DeviceListener 에 알림 ----
        /// 백엔드가 디바이스를 잃은 것을 알았을 때 부릅니다(어느 스레드에서나). 회수 전까지 여러 번 불러도 첫 번만 남기고, 다음 tick 을 깨웁니다.
        /// where 는 알아챈 호출 이름, code 는 백엔드 고유 값.
        void reportDeviceLost(const char* where, int64_t code) noexcept;
        /// 잃은 것을 알았고 아직 회수하지 않았는가. 이 동안 백엔드의 완료 번호는 믿을 수 없습니다(읽기는 DEVICE_LOST 로 답함).
        bool deviceLostPending() noexcept;
        /// 백엔드가 새 디바이스를 만든 직후에: 옛 디바이스에 대한 보고를 거둡니다(시작 때 GPU 를 바꾸는 길).
        void clearDeviceLost() noexcept;
        /// Context::tick 이 창 사건 뒤, 갱신 앞에 부릅니다. 잃었으면 회수하고 기다리던 읽기를 DEVICE_LOST 로 부른 뒤 onDeviceLost 를 알립니다.
        /// 되살리기를 기다리는 중이면(PENDING) 이어서 해 봅니다.
        void processDeviceLost();
        /// 회수한 디바이스를 다시 만들고 onDeviceRestored 를 알립니다(tick 스레드). DeviceLostPolicy::RECREATE 가 씁니다. 디바이스가 있거나 만들지 못하면
        /// FAILED. PENDING 이면 processDeviceLost 가 뒤의 tick 에 이어서 끝내고, 그동안 isDeviceReady 는 false 입니다.
        DeviceRecreate restoreDevice();
        /// 잃은 디바이스의 핸들 o 를 묶거나 그 내용을 고치려 함: 객체마다 한 번만 남깁니다(릴리스에서도). 빈 핸들(nullptr)이면 아무것도 안 함. 어느 스레드에서나.
        void logStaleHandle(const GfxObject* o, const char* kind) noexcept;

        // 링크된 백엔드가 정의합니다(아직 다루지 않는 백엔드는 빈 구현).
        /// GPU 자원을 모두 놓습니다: 노드 → 측정 모듈 → 핸들 자원 → 디바이스. 기다리던 읽기는 잃은 것으로 표시합니다.
        void reclaimGraphicsDevice();
        /// reclaimGraphicsDevice 뒤에 디바이스를 다시 만듭니다. PENDING 이면 다음 tick 에 다시 부르고, 준비되면 백엔드가 tick 을 깨웁니다.
        DeviceRecreate recreateGraphicsDevice();
        /// 되살리기에 쓸 재료(셰이더 바이트·파이프라인 옵션·버퍼 내용)를 CPU 에 남겨 둘까. 지금 정책이 RECREATE 면 true(백엔드의 생성 함수가 봄).
        bool keepsForRestore() noexcept;
        /// 잃은 디바이스의 객체인가(빈 핸들은 false). 링크된 백엔드가 정의합니다.
        bool isLostObject(const GfxObject* o) noexcept;
        /// recreateGraphicsDevice 뒤, 알리기 앞에: 재료가 남은 잃은 객체의 GPU 쪽을 제자리에 다시 만듭니다(버퍼 → 샘플러 → 패스의 타깃 → 셰이더·
        /// 작은 텍스처·데이터 없는 텍스처 → 파이프라인). 핸들은 객체를 가리키므로 복사된 것까지 모두 되살아납니다. 못 만든 것은 잃은 채로 둡니다.
        void reviveGraphicsObjects();
        /// 다른 자원을 든 것 중 그 자원이 모두 살아난 것을 되살립니다: 렌더 패스·사슬 → 복사 받는 쪽 → 가속 구조 → 자원 표 → 세트
        /// (주인이 자원을 다시 채운 뒤에도 불러야 해 따로 둠).
        void reviveResourceSets();
        /// fresh(지금 디바이스의 것, 참조 하나)의 내용을 같은 종류의 잃은 객체 lost 안으로 옮깁니다. fresh 는 빈 껍데기가 되어 곧 놓으면 됩니다.
        /// 맞지 않으면(종류·읽는 꼴이 다름, lost 가 잃은 것이 아님) 아무것도 안 하고 false.
        bool moveIntoLost(GfxObject* lost, GfxObject* fresh);
        /// moveIntoLost 뒤, 되살리는 중이 아니면 reviveResourceSets 까지. 주인이 텍스처·메시를 다시 채울 때 씁니다(Texture·Mesh·StorageBuffer::recreate, 애셋 로더).
        bool refillLost(GfxObject* lost, GfxObject* fresh);
        /// refillLost 가 채운 횟수. 메시는 디바이스를 되살린 뒤 몇 tick 늦게 채워질 수 있어(비동기 다시 읽기), 메시의 내용에서 만든 것(모양이 바뀌는
        /// BLAS)을 다시 만들 때를 이것으로 압니다. tick 스레드 전용.
        uint32_t lostRefillCount() noexcept;
#ifndef NDEBUG
        /// 시험용: 디바이스를 잃게(또는 잃은 것처럼) 합니다. 못 하는 백엔드는 false.
        bool simulateDeviceLost();
#endif
    }

    class Context;
    class Window;                     // platform/yr_gui.h
    class PassRecorder;               // yr_gfx_pass.h
    class RenderPass;                 // yr_gfx_pass.h
    struct RenderPassCreationOptions; // yr_gfx_pass.h
    struct RenderPassChainCreationOptions; // yr_gfx_pass.h

    /// 디바이스를 만들 때의 설정. Context 가 앱 시작 때 채워 Graphics::init 에 넘깁니다(AudioConfig 와 같은 꼴).
    struct GraphicsConfig {
        /// 병렬 기록 노드(GfxGraph::setParallel)를 기록할 작업 스레드 수. tick 스레드도 같은 일 큐에서 일을 집습니다.
        /// 0 이면 병렬 표시를 무시하고 모두 직렬로 돕니다(supports(PARALLEL_RECORDING) 거짓). 기본 0 — 늘 윗단이 정해 넣습니다.
        uint32_t recordThreads = 0;
    };

    /// 디바이스를 잃어 GPU 자원을 모두 회수한 뒤 엔진이 할 일(spec-62). 어느 쪽이든 DeviceListener(yr_device_lost.h)로 알립니다.
    enum class DeviceLostPolicy : uint8_t {
        NOTIFY,     // 알리기만 함(기본). 디바이스 없이 남으므로 앱이 저장하고 닫거나 안내를 냄
        /// 이어서 디바이스를 다시 만들고 onDeviceRestored 를 알림. 만들지 못하면 NOTIFY 처럼 남음.
        /// 알리기 전에 엔진이 옛 핸들을 제자리에서 되살림(복사된 핸들까지). 그러려면 CPU 사본·재료가 필요해 이 정책인 동안 만든 것만
        /// 되살아나므로 자원을 만들기 전에 켭니다.
        ///   내용까지: 갱신 가능 버퍼·유니폼 버퍼(마지막 내용), 샘플러, 셰이더 모듈, 파이프라인(그리기·컴퓨트), 256 바이트 이하 텍스처, 자원 표,
        ///     TLAS 의 인스턴스.
        ///   내용 없이: GPU 가 쓴 것은 돌아오지 않습니다. 처음 내용 없이 만든 고정 저장 버퍼·저장 텍스처는 0 에서, 렌더 패스·사슬·렌더 타깃 텍스처는
        ///     처음 쓰는 패스가 LoadOp::LOAD 여도 지움 값에서 시작합니다. 쌓아 온 내용이 필요하면 onDeviceRestored 에서 다시 그리십시오.
        ///   주인이 다시 채움: 큰 텍스처·고정 메시·처음 내용을 준 고정 저장 버퍼는 Texture·Mesh·StorageBuffer::recreate 로(애셋은 관리자가 함).
        ///     이것을 든 세트는 그때 함께 살아나고, 고정 메시의 BLAS 는 그것을 든 TLAS 를 다음에 build 할 때 다시 빌드됩니다.
        RECREATE,
    };

    /// 그래픽스 디바이스. 구 yermplus 의 YRGraphics(yr_graphics_base.h)와 같은 꼴입니다.
    /// 정의는 링크된 백엔드의 번역 단위가 합니다.
    class Graphics {
        friend class Context;
        friend class GfxLowLevel;
        friend detail::DeviceRecreate detail::recreateGraphicsDevice();   // GLES: init 이 곧 디바이스 만들기
    public:
        /// CPU 가 GPU 보다 앞서 기록할 수 있는 프레임 수. 슬롯별 자원(펜스, 명령 버퍼 등)이 이만큼 있습니다.
        static constexpr uint32_t FRAMES_IN_FLIGHT = 2;
        /// 갱신 가능한 버퍼(UniformBuffer·StorageBuffer·Mesh)의 링 사본 상한. 사본은 1 개로 시작해 GPU 가 쓰는 중일 때만 늘어납니다.
        static constexpr uint32_t MAX_RING_COPIES = FRAMES_IN_FLIGHT + 1;

        /// 디바이스가 하던 일을 전부 끝낼 때까지 기다립니다. 디바이스가 없으면 바로 돌아갑니다.
        static void waitDeviceIdle();

        // ---- 리소스 (yr_gfx_resource.h). tick 스레드 전용, 실패하면 빈 핸들 ---------------------
        static Mesh createMesh(const MeshCreationOptions& opts);
        static UniformBuffer createUniformBuffer(const UniformBufferCreationOptions& opts);
        /// 준고급(GfxFeature::STORAGE_BUFFER).
        static StorageBuffer createStorageBuffer(const StorageBufferCreationOptions& opts);
        /// gpuWritable 메시의 버퍼를 저장 버퍼로(spec-58 AN4): 같은 GPU 버퍼를 가리키는 핸들이고(메시와 함께 살아 있음), 정적·쓰는 칸 하나,
        /// 크기는 MeshByteLayout::size. 컴퓨트 셰이더가 정점(과 인덱스)을 그 배치대로 씁니다. 빈 핸들·gpuWritable 이 아닌 메시는
        /// INVALID_ARGUMENT, 컴퓨트가 없는 백엔드는 UNSUPPORTED·RESOURCE_TYPE.
        static StorageBuffer meshStorage(const Mesh& mesh);
        static Texture createTexture(const TextureCreationOptions& opts);
        /// 같은 옵션이면 이미 있는 샘플러를 돌려줍니다.
        static Sampler createSampler(const SamplerCreationOptions& opts);
        static ShaderModule createShaderModule(const ShaderModuleCreationOptions& opts);
        static Pipeline createPipeline(const PipelineCreationOptions& opts);
        /// 준고급(GfxFeature::COMPUTE).
        static ComputePipeline createComputePipeline(const ComputePipelineCreationOptions& opts);
        static ShaderResourceSet createShaderResourceSet(const ShaderResourceSetCreationOptions& opts);
        /// 준고급(GfxFeature::RAY_QUERY, yr_gfx_resource.h 의 가속 구조 절). 고정 메시의 삼각형 BLAS 를 만듭니다(빌드는 ComputePass::build).
        /// 위치 형식의 오프셋 + 크기가 정점 간격을 넘거나 범위가 메시 밖이면 INVALID_ARGUMENT, 갱신 가능 메시는 UNSUPPORTED(NOT_IMPLEMENTED).
        static AccelerationStructure createBottomLevel(const Mesh& mesh, const BottomLevelCreationOptions& opts = {});
        /// 준고급(GfxFeature::RAY_QUERY). 인스턴스 capacity 개까지의 TLAS 를 만듭니다(인스턴스 0 개로 시작). capacity 0 은 INVALID_ARGUMENT.
        static AccelerationStructure createTopLevel(uint32_t capacity, const TopLevelCreationOptions& opts = {});
        /// 준고급(GfxFeature::TEXTURE_TABLE, yr_gfx_resource.h 의 자원 표 절, spec-34 IBc). 칸이 모두 빈(기본 텍스처) 표를 만듭니다.
        static TextureTable createTextureTable(const TextureTableCreationOptions& opts);
        /// 오프스크린 패스(yr_gfx_pass.h). 타깃 이미지까지 만듭니다.
        static RenderPass createRenderPass(const RenderPassCreationOptions& opts);
        /// 렌더 패스 사슬(yr_gfx_pass.h, spec-06f S7a). 첨부 이미지까지 만듭니다. 구성이 틀리면 INVALID_ARGUMENT, 포맷은 createRenderPass 와 같은 검사
        /// (입력으로 읽는 첨부는 폴백에서 텍스처라 SAMPLED 도 봄).
        static RenderPassChain createRenderPassChain(const RenderPassChainCreationOptions& opts);

        /// 업로드 묶음을 엽니다. 닫을 때까지 이 스레드의 생성 함수가 올리는 전송을 명령 버퍼 하나에 모으고,
        /// 가장 바깥 endUploadBatch 에서 한 번에 제출합니다(중첩 가능). 묶음 안에서 만든 리소스는 제출 전까지
        /// 그리기에 쓸 수 없습니다. UploadBatch 로 감싸 쓰는 것을 권합니다.
        static void beginUploadBatch();
        /// 짝이 되는 beginUploadBatch 를 닫습니다. 가장 바깥이면 모은 전송을 제출합니다(CPU 는 기다리지 않음).
        /// 짝이 없으면 무시합니다. 제출 실패는 lastResult 로 봅니다.
        static void endUploadBatch();

        /// 준고급 기능을 이 백엔드·장치에서 쓸 수 있는가. 디바이스가 없으면 false.
        static bool supports(GfxFeature feature);
        /// 포맷을 그 용도로 쓸 수 있는가. 디바이스가 없으면 false.
        /// samples 는 표본 수 1·2·4·8 이고, 1 밖은 COLOR_TARGET·DEPTH_TARGET 에서만 참이 될 수 있습니다(다중 표본 텍스처를 샘플링·저장하는 길은 없음).
        /// WebGPU 는 4 만, GLES 3.0·WebGL2 는 렌더버퍼 한도(GL_MAX_SAMPLES·포맷마다 GL_SAMPLES)까지입니다. 엔진은 표본 수를 내리지 않습니다.
        static bool supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples = 1);
        /// 장치 한도(yr_gfx_resource.h 의 GfxLimits, spec-19). 디바이스가 없으면 모두 0 인 표.
        static const GfxLimits& limits();
        /// 장치가 있어 GPU 자원을 만들 수 있으면 true. WebGPU 는 장치가 비동기로 오므로 앱 시작 뒤 몇 프레임 동안 false 일 수 있고,
        /// 다른 백엔드는 init 이 성공하면 곧바로 true 입니다. 장치가 소실되었거나 free 뒤에는 false.
        /// 첫 GPU 자원을 만들기 전에 이것을 보고 기다리십시오(그 전의 생성은 DEVICE_LOST 로 실패).
        static bool isDeviceReady();
        /// 디바이스를 잃었을 때의 정책. 앱이 도는 동안 아무 때나(tick 스레드) 바꿀 수 있고, 디바이스가 없어도 됩니다.
        /// RECREATE 는 vulkan·d3d12·gles3 에서만 됩니다(그 밖의 백엔드는 잃은 것을 아직 다루지 않음). 되살린 디바이스를 10 초 안에 다시 잃는
        /// 일이 세 번 이어지면 더 만들지 않고 NOTIFY 처럼 남습니다.
        static void setDeviceLostPolicy(DeviceLostPolicy policy);

        // ---- 복사·읽기 (yr_gfx_resource.h 의 복사·읽기 절). tick 스레드 전용 ----------------------------
        /// 복사 받는 쪽을 원본에 맞춰 만듭니다. width·height 가 0 이면 원본 전체 크기입니다. 실패하면 빈 핸들(lastResult·lastReason).
        /// 패스 색 타깃 i 는 copySource 표시가 있어야 합니다(아니면 UNSUPPORTED, COPY_SOURCE). 화면 패스는 원본이 될 수 없습니다.
        static CopyTarget createColorCopyTarget(const RenderPass& pass, uint32_t colorIndex, CopyTargetKind kind, uint32_t width = 0, uint32_t height = 0);
        /// 패스 깊이 타깃(copySource 표시 필요). 받는 쪽 포맷은 CopyTarget::format 으로 봅니다(백엔드에 따라 변환된 포맷).
        static CopyTarget createDepthCopyTarget(const RenderPass& pass, CopyTargetKind kind, uint32_t width = 0, uint32_t height = 0);
        /// 저장 텍스처(TextureCreationOptions::storage) 원본의 밉 mip 하나(spec-04r G10b — 2D·2D 배열·3D, 배열은 층 하나·3D 는 z 조각 하나를
        /// TransferPass::copy 가 고름). width·height 가 0 이면 그 밉의 전체 크기. 밉이 밉 수 이상이거나 사각형이 그 밉보다 크면 INVALID_ARGUMENT.
        static CopyTarget createCopyTarget(const Texture& texture, CopyTargetKind kind, uint32_t width = 0, uint32_t height = 0, uint32_t mip = 0);
        /// 저장 버퍼 원본. 받는 쪽은 늘 BUFFER 이고, size 는 바이트 수(4 의 배수)입니다. 0 이면 버퍼 전체이고, 정적 버퍼는 칸 크기,
        /// 동적 버퍼는 칸 간격 × 칸 수입니다(간격은 장치의 오프셋 정렬이라 백엔드마다 다를 수 있음).
        static CopyTarget createCopyTarget(const StorageBuffer& buffer, uint64_t size = 0);

        /// 원본을 CPU 로 읽습니다. 요청한 순간까지 낸 GPU 일의 결과이고, 펜스가 지나면 읽기 펌프가 callback(result, user) 을 꼭 한 번 부릅니다.
        /// 원본이 맞지 않으면 다음 펌프에서 실패로 부르고 lastResult·lastReason 에도 남깁니다. callback 이 nullptr 이면 빈 표(아무것도 안 함).
        /// 직렬 노드의 기록 콜백 안에서 부르면 그 노드의 제출 앞에 실립니다(그 노드가 쓰는 것은 아직 들어 있지 않음).
        static ReadbackTicket readback(const CopyTarget& target, ReadbackCallback callback, void* user = nullptr);
        /// 저장 텍스처의 사각형 [x, x + width) × [y, y + height). width·height 가 0 이면 (x, y) 부터 끝까지.
        /// 배열·밉이 있으면 층 0·밉 0 이고, 3D 는 원본이 아닙니다(UNSUPPORTED, COPY_SOURCE) — 다른 (층, 밉)·z 조각은 TransferPass::copy 로
        /// 받는 쪽에 옮긴 뒤 읽습니다(spec-04r G10b).
        static ReadbackTicket readback(const Texture& texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
            ReadbackCallback callback, void* user = nullptr);
        /// 저장 버퍼의 [offset, offset + size) 바이트(4 의 배수). size 가 0 이면 끝까지.
        static ReadbackTicket readback(const StorageBuffer& buffer, uint64_t offset, uint64_t size, ReadbackCallback callback, void* user = nullptr);
        /// 그 표의 콜백을 이미 불렀는가. 빈 표는 true.
        static bool isReadbackDone(ReadbackTicket ticket);

        /// 이 스레드(tick)에서 마지막으로 부른 생성 함수의 결과. 성공하면 OK 로 바뀝니다.
        static GfxResult lastResult();
        /// 그 결과의 백엔드 고유 값(VkResult, HRESULT, GLenum 등). 백엔드 호출에서 생긴 실패가 아니면 0.
        static int64_t backendResult();
        /// 그 결과의 구체적 원인(UNSUPPORTED·MISMATCH 일 때, yr_gfx_resource.h 의 GfxReason). 그 밖에는 NONE.
        static GfxReason lastReason();
    private:
        /// 디바이스를 만듭니다. Context 가 메인 창을 만든 직후 부르고, 실패하면 앱을 시작하지 않습니다.
        /// 이미 만들어져 있으면 true. **실패하면 아무것도 남기지 않습니다**(free 를 부를 필요 없음).
        static bool init(const GraphicsConfig& config);
        /// 디바이스 유휴를 기다린 뒤 전부 해제합니다. 두 번 불러도 됩니다.
        /// Context 가 ManagerManager::finalize 뒤, Updator::finalize 와 창 파괴 앞에 부릅니다.
        static void free();
    };

    /// 창의 vsync 를 켜거나 끕니다. 기본은 켜짐. **값만 기록**하고, 그 창의 present 노드가
    /// 자기 차례에 반영합니다(Vulkan 은 다음 스왑체인 재생성, D3D 는 다음 present 등).
    /// 끌 수 없는 환경(웹 등)이면 백엔드가 무시합니다. 유효하지 않은 창이면 무시합니다.
    void setVSync(const Window& window, bool on);

    /// present 노드의 마지막 프레임 결과. PresentGraph::surfaceStatus 로 묻습니다.
    enum class SurfaceStatus {
        READY,        // 정상 표시
        SUBOPTIMAL,   // 표시는 됐고 다음 기회에 재생성 예정
        RECREATED,    // 이번 프레임에 스왑체인을 다시 만들었고 표시는 건너뜀
        MINIMIZED,    // 크기 0. 표시 건너뜀
        LOST,         // 표면 없음(android TERM_WINDOW, 웹 컨텍스트 소실, WebGPU 준비 전 등). 표시 건너뜀
        DEVICE_LOST,  // 디바이스 소실. 다음 tick 에 GPU 자원을 모두 회수하고 DeviceListener 로 알림(spec-62)
    };

    /// 그래픽스 작업 노드. ExecGraph 의 실행 순서에 더해, **GfxGraph 끼리의 선행 연결마다
    /// 백엔드 동기화 객체**(Vulkan 세마포어 등)를 주고받습니다. 그런 게 필요 없는 백엔드는 빈 구현입니다.
    ///
    /// 선행 설정은 오버로드로 갈립니다.
    /// - GfxGraph* : 실행 순서 + 동기화 연결
    /// - ExecGraph*: 실행 순서만(CPU 작업 등). 같은 key 에 있던 gfx 연결은 먼저 정리합니다
    /// - nullptr   : 해제. gfx 연결이었으면 동기화도 정리합니다
    ///
    /// **GfxGraph 를 ExecGraph* 로 넘기거나, ExecGraph& 를 통해 setPredecessor 를 부르면
    /// 동기화 연결을 건너뜁니다. 금지입니다.** (정적 타입으로 오버로드가 갈리기 때문)
    ///
    /// 백엔드 부분은 불투명한 data 와 private 훅 넷이고, 정의는 링크된 백엔드의 번역 단위가
    /// 합니다. 빌드당 백엔드가 하나라 가상 디스패치를 쓰지 않습니다.
    ///
    /// 병렬 기록(setParallel): 병렬 노드는 execute 에서 제출 번호를 예약하고 기록을 작업 스레드에 넘긴 뒤 돌아옵니다. 어떤 노드든
    /// 제출하기 전에 먼저 돈 병렬 노드의 기록을 기다려(조인) 도는 순서대로 함께 냅니다. 그래서 제출 순서와 결과는 직렬과 같습니다.
    /// tick 쪽에서 리소스 상태를 바꾸는 호출(update, 핸들의 마지막 해제)은 진행 중인 병렬 기록이 끝나기를 기다린 뒤 돕니다.
    /// 전제: run 도중에는 노드 밖에서 그래픽스 큐에 내지 않습니다(그래프 실행 중 생성·업로드는 직렬 노드의 기록 콜백 안에서만 —
    /// 그 노드의 제출에 실립니다). 어기면 백엔드가 먼저 기록된 노드를 내고 나서 냅니다.
    class GfxGraph : public ExecGraph {
        friend class GfxLowLevel;
    public:
        GfxGraph();
        ~GfxGraph() override;

        void setPredecessor(int key, GfxGraph* pred);
        void setPredecessor(int key, ExecGraph* pred);
        void setPredecessor(int key, std::nullptr_t);

        /// 병렬 기록 표시(opt-in, 기본 꺼짐). 켜면 이 노드의 기록 콜백을 작업 스레드에서 부를 수 있고, 콜백 안에서 되는 일이 좁아집니다
        /// (yr_gfx_resource.h 머리의 스레드 절). 결과는 직렬과 같습니다 — 도는 순서가 곧 제출 순서이고, 병렬은 기록만 앞당깁니다.
        /// 직렬로만 도는 백엔드(supports(PARALLEL_RECORDING) 거짓)는 표시를 무시합니다. 빌트인 PassGraph·ComputeGraph 가 따릅니다.
        void setParallel(bool on) noexcept { parallel = on; }
        bool isParallel() const noexcept { return parallel; }

        /// 디버그 이름(spec-29 GT). GPU 측정이 노드를 이 이름으로 묶고(안 주면 종류 자리표 "pass"·"present" 등), 측정 모듈이 있으면
        /// 디버거 캡처의 패스 표시에도 씁니다(③). 63 바이트까지 복사합니다(넘으면 자름 — UTF-8 글자 가운데서 자르지 않음). 빌드 스위치
        /// YR_GPU_PROFILE·YR_GPU_CAPTURE(프레임 캡처의 노드 이름, spec-65 FC)가 모두 꺼지면 저장하지 않습니다.
#if YR_GPU_DEBUG_NAMES
        void setDebugName(StringView name) noexcept { debugName_.set(name); }
        const char* debugName() const noexcept { return debugName_.cStr(); }
#else
        void setDebugName(StringView) noexcept {}
        const char* debugName() const noexcept { return ""; }
#endif

    protected:
        /// 제출할 때 **기다릴** 동기화 객체들. gfx 선행 연결마다 하나, key 오름차순.
        /// f(void* sync). 연결마다 linkSync 가 준 값 그대로입니다.
        template<class F> void forEachWaitSync(F&& f) const {
            for(auto& kv : gfxPreds) f(kv.second.sync);
        }
        /// 제출할 때 **신호 줄** 동기화 객체들. gfx 후속 연결마다 하나. 순서는 정해져 있지 않습니다.
        template<class F> void forEachSignalSync(F&& f) const {
            for(auto& o : gfxSuccs) f(o.sync);
        }

        void* data{};   // 백엔드 소유
        bool parallel = false;
#if YR_GPU_DEBUG_NAMES
        detail::DebugName debugName_;
#endif

    private:
        struct GfxEdge {
            GfxGraph* pred;
            void* sync;   // linkSync 가 준 것. unlinkSync 에 그대로 돌려줌
        };
        struct GfxOut {
            GfxGraph* succ;
            void* sync;   // 같은 연결의 GfxEdge::sync 와 같은 값
        };

        /// key 에 gfx 연결이 있으면 동기화를 정리하고 목록에서 뺍니다. 실행 순서는 건드리지 않습니다.
        void dropGfxKey(int key);
        /// 이 노드의 gfx 후속 목록에서 (succ, sync) 연결 하나를 뺍니다.
        void eraseGfxSuccessor(GfxGraph* succ, void* sync);

        // ---- 백엔드가 정의 ----------------------------------------------------------
        void createBackend();                                            // 생성자에서. data 준비
        void destroyBackend();                                           // 소멸자에서. data 해제
        static void* linkSync(GfxGraph& pred, GfxGraph& succ);           // 연결 하나의 동기화 객체
        static void unlinkSync(GfxGraph& pred, GfxGraph& succ, void* sync);

        Map<int, GfxEdge> gfxPreds;   // ExecGraph 의 선행 중 GfxGraph 인 것만, 같은 key
        Array<GfxOut> gfxSuccs;      // 연결 하나당 한 칸
    };

    /// 창에 표시하는 싱크 노드. 구 FinalScene 자리입니다.
    ///
    /// 살아 있는 동안 프레임 트리거(PRIORITY_RENDER 의 Updatee)에 싱크로 등록되어, 매 프레임
    /// run(Context::frameSN) 으로 당겨집니다(yr_app.h, 1 부터 tick 마다 +1 이라 0 이 아님). 그래서 싱크 여럿이나 갈래 여럿이 공유한
    /// 노드도 프레임에 한 번 돕니다. 윗단이 다른 싱크를 직접 돌릴 때 같은 번호를 주면 이 그래프와 공유한 노드도 한 번입니다.
    ///
    /// execute 는 링크된 백엔드의 번역 단위가 정의합니다. 이미지를 얻고 화면 패스(스왑체인 이미지가 색 타깃 0 인 RenderPass)를 열어
    /// 기록 콜백을 부른 뒤 제출·present 합니다. 화면 패스는 스왑체인을 다시 만들거나 구성이 바뀌면 노드가 새로 만듭니다.
    /// 아직 구현하지 않은 백엔드는 빈 execute 라 상태가 LOST 로 남습니다.
    class PresentGraph : public GfxGraph {
    public:
        explicit PresentGraph(Window& window);
        ~PresentGraph() override;

        Window& getWindow() const noexcept { return *window; }

        /// 마지막 프레임의 표면 상태. 아직 한 번도 표시하지 않았으면 LOST.
        /// OUT_OF_DATE·SUBOPTIMAL 같은 재생성은 노드가 스스로 하므로, 알고 싶을 때만 묻습니다.
        SurfaceStatus surfaceStatus() const noexcept { return status; }

        /// 화면 패스의 기록 콜백(yr_gfx_pass.h). acquire 로 이미지를 얻은 뒤 화면 패스를 열고 부릅니다. 소유하지 않습니다.
        /// 없으면 지우기만 하고 표시합니다.
        PassRecorder* getRecorder() const noexcept { return recorder; }
        void setRecorder(PassRecorder* r) noexcept { recorder = r; }
        /// 화면 패스의 구성(yr_gfx_pass.h). 크기와 color[0] 의 포맷·sampledAfter·copySource 는 스왑체인을 따르므로 무시하고,
        /// color[1~3] 은 쓰지 않습니다(포맷을 주면 알림). 깊이 타깃은 스왑체인 크기로 노드가 만들고 다시 만듭니다.
        /// 다음 프레임부터 반영합니다(그때 디바이스 유휴를 기다림). 잘못되었거나 장치가 못 쓰는 깊이 타깃은 알리고 깊이 없이 그립니다.
        /// 기본: color[0] 지움(검정)·저장, 깊이 없음.
        /// sampleCount(spec-04q G9a)가 1 밖이면 MSAA 색(·깊이)에 그리고 표시 전에 스왑체인(GLES·WebGL 은 기본 프레임버퍼로 blit)으로 resolve 합니다.
        /// 그때 color[0] 의 LOAD 는 알리고 CLEAR 로, 깊이가 LOAD·STORE·sampledAfter·copySource 면 알리고 깊이 없이 그립니다. 장치가 그 표본 수를
        /// 못 하면(supportsFormat 거짓) 표본 수를 내리지 않고 알린 뒤 지우기·표시만 하며 기록 콜백을 부르지 않습니다(targetLayout 은 구성의 수).
        void setPassOptions(const RenderPassCreationOptions& opts);
        /// 화면 패스에서 쓸 파이프라인의 타깃 배치(스왑체인 포맷 + 깊이). 스왑체인을 아직 만들지 못했으면 색 포맷이 NONE 입니다.
        /// 표면이 붙어야 정해지고(android 는 앱 시작 뒤), 표면·스왑체인을 다시 만들 때 바뀔 수 있습니다. 그래서 화면용 파이프라인은
        /// 기록 콜백 안에서 pass.targetLayout() 을 보고, 마지막으로 만든 배치와 다르면 다시 만드는 것을 권합니다
        /// (record 는 화면 패스가 있을 때만 불리므로 그 안의 배치는 늘 확정된 값입니다).
        /// 링크된 백엔드의 번역 단위가 정의합니다.
        TargetLayout targetLayout() const;
        /// 마지막으로 만든 화면 패스의 너비·높이(논리, 회전 전)와 클립 공간 회전(RenderPass 의 width·height·rotationQuarters).
        /// 화면 패스가 아직 없으면 0. 클립 규약은 늘 NATIVE_CLIP_CONVENTION 입니다. tick 에서 투영을 미리 만들 때 씁니다.
        /// 스왑체인은 execute 안에서 다시 만들어지므로, 크기·회전이 바뀐 프레임에는 그 record 의 값과 다를 수 있습니다.
        /// 링크된 백엔드의 번역 단위가 정의합니다.
        uint32_t passWidth() const;
        uint32_t passHeight() const;
        uint32_t passRotationQuarters() const;

    protected:
        void execute() override;

        SurfaceStatus status = SurfaceStatus::LOST;   // execute 가 매 프레임 기록
        PassRecorder* recorder = nullptr;
        UniquePtr<RenderPassCreationOptions> passOptions;   // 화면 패스 구성(yr_gfx.cpp 에서 완전한 타입)
        uint32_t passOptionsVersion = 0;                          // setPassOptions 마다 +1. 백엔드가 바뀐 것을 알아챔

    private:
        /// 생성자에서 부릅니다. 스왑체인을 첫 제출이 아니라 노드 초기화 때 만들어 두는 백엔드 훅.
        /// 링크된 백엔드의 번역 단위가 정의합니다(필요 없는 백엔드는 빈 구현). 여기서 만들지 못하면
        /// execute 가 다시 시도합니다.
        void createSwapchain();

        Window* window;
    };
}

#endif
