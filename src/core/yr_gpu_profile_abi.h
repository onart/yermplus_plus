#ifndef YR_GPU_PROFILE_ABI_H_
#define YR_GPU_PROFILE_ABI_H_

// GPU 측정의 모듈 경계 꼴(spec-29 GT): 엔진과 측정 모듈 yr_gpuprofile 이 함께 보는 평범한 구조체·함수 표만(엔진 헤더를 끌어오지 않음 —
// 모듈은 엔진에 링크하지 않음). 앱은 yr_gpu_profile.h 를 봅니다.

#include <cstdint>

namespace yr {

    /// 측정 한 줄(노드 이름 또는 구간 이름으로 묶음). 모듈과 엔진이 같은 꼴을 씁니다(평범한 구조체 — 모듈 경계를 그대로 넘음).
    struct GpuProfileEntry {
        /// 노드·구간 이름(널 끝, 63 바이트까지). 구간은 "<노드 이름>/<구간 이름>".
        char name[64] = {};
        /// 최근 1 초 창 평균·마지막 값(ms). 창에 값이 없으면 0.
        float averageMs = 0;
        float lastMs = 0;
        /// 창 안 값 수.
        uint32_t samples = 0;
        /// 1 이면 구간(GpuScope), 0 이면 노드.
        uint32_t scope = 0;
        /// 파이프라인 통계(spec-29 GT ②, 노드만): 최근 1 초 창 평균(한 번 돌 때 개수). statsReason 이 0(GfxReason::NONE)일 때만 뜻이 있음.
        /// 차례로 정점 셰이더 호출·조각 셰이더 호출·컴퓨트 호출·클리핑에 들어간 기본 도형·클리핑 뒤 기본 도형.
        double vertexInvocations = 0;
        double fragmentInvocations = 0;
        double computeInvocations = 0;
        double clippingInputPrimitives = 0;
        double clippingOutputPrimitives = 0;
        /// 통계가 없는 까닭(GfxReason 값): 구간 줄은 GPU_PROFILE_SCOPE_STATS, 장치가 못 하면 PIPELINE_STATISTICS 등.
        uint32_t statsReason = 0;
    };

    // ---- 모듈 경계(엔진 ↔ yr_gpuprofile). 앱은 쓰지 않습니다 -------------------------------------------------------
    /// 모듈 경계 판. 꼴이 바뀌면 올립니다(엔진·모듈이 다르면 진입이 거절).
    inline constexpr uint32_t GPU_PROFILE_ABI = 6;

    /// 자국을 다는 노드 종류(이름이 없을 때 자리표로 씀).
    enum class GpuProfileKind : uint32_t { PASS, SUBPASS, PRESENT, COMPUTE, TRANSFER };

    /// 디버그 이름을 다는 원래 핸들 종류(spec-29 GT ③, objectName). 모듈 백엔드가 자기 API 의 종류로 바꿈(Vulkan VkObjectType 등).
    /// handle 은 그 백엔드의 원래 핸들 값(Vulkan 64 비트 핸들, D3D COM 포인터, GL 이름, WebGPU 포인터).
    enum class GpuDebugObjectType : uint32_t {
        TEXTURE, TEXTURE_VIEW, BUFFER, SAMPLER, SHADER, PIPELINE, SET, RENDER_PASS, FRAMEBUFFER, ACCELERATION_STRUCTURE,
        /// ③c(ABI 5): WebGPU 는 렌더·컴퓨트 파이프라인의 이름 함수가 따로, GLES 의 MSAA 본체는 렌더버퍼(이름 공간이 텍스처와 다름).
        COMPUTE_PIPELINE, RENDERBUFFER
    };

    /// 엔진이 모듈에 넘기는 것. 백엔드마다 원래 핸들(모듈은 그래픽스 라이브러리에 링크하지 않고 이것으로 부름).
    struct GpuProfileHost {
        uint32_t abi = GPU_PROFILE_ABI;
        /// 로그 한 줄(yr_log 로 감). 모듈 출력은 모두 여기로.
        void (*log)(const char* line) = nullptr;
        /// 단조 시계(ns). 1 초 창에 씀.
        int64_t (*nowNs)() = nullptr;
        /// 프레임 슬롯 수(Graphics::FRAMES_IN_FLIGHT).
        uint32_t framesInFlight = 0;
        /// backendName().
        const char* backend = nullptr;
        // ---- Vulkan(장치가 만들어진 뒤 deviceCreated 에서만 채움) ----
        void* vkGetInstanceProcAddr = nullptr;   // PFN_vkGetInstanceProcAddr
        void* vkInstance = nullptr;
        void* vkPhysicalDevice = nullptr;
        void* vkDevice = nullptr;
        float vkTimestampPeriod = 0;             // ns / 틱
        uint32_t vkTimestampValidBits = 0;       // 그래픽스 큐 패밀리의 값(0 = 시각 질의 없음)
        uint32_t vkPipelineStatistics = 0;       // 장치에 pipelineStatisticsQuery 를 켰음(vulkanWants 가 원했고 장치가 됨)
        uint32_t vkDebugUtils = 0;               // 인스턴스에 VK_EXT_debug_utils 를 켰음(이름·패스 표시 — ABI 4)
        // ---- D3D11(장치를 만든 뒤): 즉시 컨텍스트에서만 기록(노드의 cmd 도 이 컨텍스트) ----
        void* d3d11Device = nullptr;             // ID3D11Device*
        void* d3d11Context = nullptr;            // ID3D11DeviceContext*
        // ---- D3D12(장치를 만든 뒤): 노드의 cmd 는 ID3D12GraphicsCommandList* ----
        void* d3d12Device = nullptr;             // ID3D12Device*
        void* d3d12Queue = nullptr;              // ID3D12CommandQueue*(그래픽스 — GetTimestampFrequency)
        // ---- GL(컨텍스트를 만든 뒤, tick 스레드에 현재): 노드의 cmd 는 GPU_PROFILE_IMMEDIATE ----
        void* (*glGetProcAddress)(const char* name) = nullptr;
        // ---- WebGPU(장치가 온 뒤, ABI 3): 노드의 cmd 는 GpuProfileWebGpuPass* ----
        void* webgpuDevice = nullptr;            // WGPUDevice
        void* webgpuQueue = nullptr;             // WGPUQueue
    };

    /// WebGPU 가 cmd 자리에 넘기는 것(spec-29 GT ②c). 시각은 패스 앞뒤(기술자의 timestampWrites)에만 찍을 수 있어, 엔진은 패스를 열기
    /// 전에 앞 자국(stamp end = false)을 부르고 모듈이 timestampWrites 를 채움 → 엔진이 그것을 패스 기술자에 넣고 엶 → 패스를 닫은 뒤
    /// 뒤 자국(stamp end = true — 모듈이 encoder 에 결과 옮기기를 기록). timestampWrites 는 그 패스의 WGPUPassTimestampWrites*.
    struct GpuProfileWebGpuPass {
        void* encoder = nullptr;                 // WGPUCommandEncoder
        void* timestampWrites = nullptr;         // WGPUPassTimestampWrites*(앞 자국이 querySet 을 채우면 엔진이 기술자에 넣음)
    };

    /// 즉시 기록 백엔드(GL)가 cmd 자리에 넘기는 값(널이 아님 — open 의 cmd 널은 「자리만」이라).
    inline void* const GPU_PROFILE_IMMEDIATE = reinterpret_cast<void*>(uintptr_t(1));

    /// 모듈이 Vulkan 장치를 만들기 전에 원하는 기능(vulkanWants 가 채움). 엔진은 장치가 되는 것만 켜고 결과를 host 에 돌려줌.
    struct GpuProfileVulkanWants {
        uint32_t pipelineStatisticsQuery = 0;
        uint32_t debugUtils = 0;                 // 인스턴스 확장 VK_EXT_debug_utils(검증 층과 따로 — 디버그 이름·패스 표시, ③)
    };

    /// 모듈이 채우는 함수 표. 비어 있는 칸은 부르지 않습니다. cmd 는 백엔드의 원래 명령 버퍼(Vulkan VkCommandBuffer, D3D12
    /// ID3D12GraphicsCommandList*, D3D11 ID3D11DeviceContext*, GL·WebGL GPU_PROFILE_IMMEDIATE, WebGPU GpuProfileWebGpuPass*).
    /// open·stamp·scope* 는 병렬 기록이면 작업 스레드에서도 불립니다(모듈이 맞춤). 나머지는 tick 스레드.
    struct GpuProfileHooks {
        /// Vulkan 장치를 만들기 전에(그래픽스 초기화 안). 원하는 기능을 채움.
        void (*vulkanWants)(GpuProfileVulkanWants* wants) = nullptr;
        /// 장치를 만든 직후(host 에 원래 핸들이 채워짐)·없애기 직전.
        void (*deviceCreated)(const GpuProfileHost* host) = nullptr;
        void (*deviceDestroying)() = nullptr;
        /// 켬/끔(끈 동안 open 은 GPU_PROFILE_NONE).
        void (*setEnabled)(bool on) = nullptr;
        /// 노드 한 번의 자국 자리를 잡고 비웁니다 — **렌더 패스 밖**에서. 못 잡거나 꺼졌으면 GPU_PROFILE_NONE.
        /// cmd 가 nullptr 이면 자리만 잡고 비우기는 뒤에 reset 으로(서브패스: 보조 명령 버퍼를 기록하기 전에 tick 에서 잡고, 사슬을 닫는
        /// 1 차 명령 버퍼가 렌더 패스 앞에서 비움).
        uint32_t (*open)(void* cmd, GpuProfileKind kind, const char* name) = nullptr;
        void (*reset)(void* cmd, uint32_t node) = nullptr;
        /// 노드의 앞(end = false)·뒤(end = true) 자국. 렌더 패스 안팎 어디서나(Vulkan 서브패스는 그 보조 명령 버퍼 안).
        void (*stamp)(void* cmd, uint32_t node, bool end) = nullptr;
        /// 구간 앞뒤. scopeBegin 이 칸이 없으면 GPU_PROFILE_NONE(그 까닭은 모듈이 한 번 알림 — GPU_PROFILE_SCOPE_FULL).
        uint32_t (*scopeBegin)(void* cmd, uint32_t node, const char* name) = nullptr;
        void (*scopeEnd)(void* cmd, uint32_t node, uint32_t scope) = nullptr;
        /// tick 마다(지난 프레임을 다 낸 뒤). 늦게 읽기·창 갱신.
        void (*frameEnd)() = nullptr;
        /// 결과. 많아야 capacity 줄을 out 에 쓰고 줄 수를 돌려줍니다. *reason 은 GfxReason 값, *tiled 는 타일 GPU 면 1.
        uint32_t (*query)(GpuProfileEntry* out, uint32_t capacity, uint32_t* reason, uint32_t* tiled) = nullptr;
        // ---- 디버그 이름(spec-29 GT ③, ABI 4): 측정 켬/끔과 무관하게 모듈이 있으면 늘 ----
        /// 패스 표시 시작·끝(노드 이름 — 디버거 캡처의 구간). cmd 는 자국과 같음. 짝을 맞춰 부름.
        void (*labelBegin)(void* cmd, const char* name) = nullptr;
        void (*labelEnd)(void* cmd) = nullptr;
        /// 원래 핸들 하나에 이름(tick 스레드, 병렬 기록이면 작업 스레드에서도 — 모듈이 맞춤).
        void (*objectName)(GpuDebugObjectType type, uint64_t handle, const char* name) = nullptr;
        /// 디버그 이름을 할 수 있으면 0, 아니면 GfxReason 값(GPU_DEBUG_NAMES 등). 장치가 생긴 뒤 뜻이 있음.
        uint32_t (*debugNamesReason)() = nullptr;
        // ---- 비교 판(spec-29 GT, ABI 6) ----
        /// 0 끔, 1 프레임 앞뒤에서 GPU 를 비우고 "frame" 줄(present 는 밖), 2 노드 앞마다도 비움. 못 비우는 백엔드는 무시하고 한 번 로그.
        void (*setCompare)(uint32_t mode) = nullptr;
        /// 비교 판의 최근 1 초 창 클럭 평균(MHz). 못 주면 0 과 GfxReason 값(GPU_PROFILE_CLOCK)을 돌려줌, 주면 0.
        uint32_t (*clocks)(float* gpuMHz, float* memoryMHz) = nullptr;
    };
    inline constexpr uint32_t GPU_PROFILE_NONE = 0xFFFFFFFFu;
    /// 모듈이 내보내는 진입(extern "C" yrGpuProfileEntry). abi 가 다르면 false. hooks 를 채움.
    using GpuProfileEntryFn = bool (*)(uint32_t abi, GpuProfileHooks* hooks);

}

#endif // YR_GPU_PROFILE_ABI_H_
