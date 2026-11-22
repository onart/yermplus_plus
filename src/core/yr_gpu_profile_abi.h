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
    };

    // ---- 모듈 경계(엔진 ↔ yr_gpuprofile). 앱은 쓰지 않습니다 -------------------------------------------------------
    /// 모듈 경계 판. 꼴이 바뀌면 올립니다(엔진·모듈이 다르면 진입이 거절).
    inline constexpr uint32_t GPU_PROFILE_ABI = 1;

    /// 자국을 다는 노드 종류(이름이 없을 때 자리표로 씀).
    enum class GpuProfileKind : uint32_t { PASS, SUBPASS, PRESENT, COMPUTE, TRANSFER };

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
    };

    /// 모듈이 채우는 함수 표. 비어 있는 칸은 부르지 않습니다. cmd 는 백엔드의 원래 명령 버퍼(Vulkan VkCommandBuffer).
    /// open·stamp·scope* 는 병렬 기록이면 작업 스레드에서도 불립니다(모듈이 맞춤). 나머지는 tick 스레드.
    struct GpuProfileHooks {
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
        /// 노드의 앞(end = false)·뒤(end = true) 자국. 렌더 패스 안팎 어디서나.
        void (*stamp)(void* cmd, uint32_t node, bool end) = nullptr;
        /// 구간 앞뒤. scopeBegin 이 칸이 없으면 GPU_PROFILE_NONE(그 까닭은 모듈이 한 번 알림 — GPU_PROFILE_SCOPE_FULL).
        uint32_t (*scopeBegin)(void* cmd, uint32_t node, const char* name) = nullptr;
        void (*scopeEnd)(void* cmd, uint32_t node, uint32_t scope) = nullptr;
        /// tick 마다(지난 프레임을 다 낸 뒤). 늦게 읽기·창 갱신.
        void (*frameEnd)() = nullptr;
        /// 결과. 많아야 capacity 줄을 out 에 쓰고 줄 수를 돌려줍니다. *reason 은 GfxReason 값, *tiled 는 타일 GPU 면 1.
        uint32_t (*query)(GpuProfileEntry* out, uint32_t capacity, uint32_t* reason, uint32_t* tiled) = nullptr;
    };
    inline constexpr uint32_t GPU_PROFILE_NONE = 0xFFFFFFFFu;
    /// 모듈이 내보내는 진입(extern "C" yrGpuProfileEntry). abi 가 다르면 false. hooks 를 채움.
    using GpuProfileEntryFn = bool (*)(uint32_t abi, GpuProfileHooks* hooks);

}

#endif // YR_GPU_PROFILE_ABI_H_
