#ifndef YR_GPU_PROFILE_H_
#define YR_GPU_PROFILE_H_

// GPU 측정(spec-29 GT). 엔진에는 고리(함수 표)만 있고, 재는 일은 측정 모듈 yr_gpuprofile(win DLL — 실행 파일 옆)이 합니다.
//   빌드 스위치  CMake YERM_GPU_PROFILE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_GPU_PROFILE 1·0(yr_gfx.h). 끄면 고리·이름·구간이
//               모두 noop 이고 질의는 「없음」(GPU_PROFILE_BUILD_OFF)입니다.
//   모듈 올리기  스위치가 켜져 있으면 Context::startApp 이 그래픽스 초기화 **전에** 늘 올립니다(나중에 켜도 확장·기능이 있게).
//               못 찾거나 진입이 실패하면 「없음」(GPU_PROFILE_MODULE) — 앱은 그대로 돕니다.
//   켬/끔        기본 끔. Context::setGpuProfile(bool). 시작부터 켜려면 환경 변수 YR_GPU_PROFILE=1 이나 앱 start() 에서 setGpuProfile(true)
//               (모듈은 이미 올라 있으므로 처음 프레임부터 잼 — 사용자 2026-11-22).
//               끈 동안은 자국을 남기지 않습니다.
//   재는 단위    패스 그래프 노드마다 자동 앞뒤 자국(이름 = GfxGraph::setDebugName, 없으면 종류 자리표 "pass"·"present" 등) +
//               앱 구간 GpuScope(기록 중인 RenderPass 안). 이름이 같은 것은 한 줄로 묶습니다.
//   읽기         프레임 슬롯 링으로 몇 프레임 늦게(멈추지 않음). 값은 최근 1 초 창 평균 + 마지막 값(ms).
//   백엔드       ① Vulkan(timestamp query). 나머지 백엔드는 ② 까지 「없음」(NOT_IMPLEMENTED).

#include "yr_gfx.h"
#include "yr_gfx_pass.h"
#include "yr_gpu_profile_abi.h"

namespace yr {

    /// Context::gpuProfile() 의 결과. reason 이 NONE 이 아니면 측정 「없음」이고 그 까닭입니다(entries 는 비어 있음).
    struct GpuProfile {
        GfxReason reason = GfxReason::NONE;
        /// 타일 GPU 라 패스별 시간이 덜 정확함 — 값은 「타일 — 참고」로 봅니다.
        bool tiled = false;
        Array<GpuProfileEntry> entries;
    };

    /// 앱 구간. 수명 동안 기록 중인 패스에 앞뒤 자국을 남깁니다(RenderPass::beginGpuScope·endGpuScope 와 같음). 이름은 그대로 들고 있지
    /// 않고 바로 넘깁니다. 빌드 스위치가 꺼지면 아무것도 하지 않습니다.
    class GpuScope {
    public:
        GpuScope(RenderPass& pass, const char* name) : pass(pass) { pass.beginGpuScope(name); }
        ~GpuScope() { pass.endGpuScope(); }
        GpuScope(const GpuScope&) = delete;
        GpuScope& operator=(const GpuScope&) = delete;
    private:
        RenderPass& pass;
    };

    namespace detail {
#if YR_GPU_PROFILE
        /// 모듈의 함수 표(올리지 못했으면 nullptr). 백엔드가 고리를 부를 때 씀.
        const GpuProfileHooks* gpuProfileHooks() noexcept;
        /// 모듈 올리기·내리기(Context 가 그래픽스 초기화 앞·해제 뒤에 부름). 올릴 때 환경 변수 YR_GPU_PROFILE=1 이면 켬.
        void loadGpuProfileModule();
        void unloadGpuProfileModule();
        /// 백엔드: 장치를 만든 직후·없애기 직전(host 의 백엔드 칸을 채워 넘김).
        void gpuProfileDeviceCreated(GpuProfileHost& host);
        void gpuProfileDeviceDestroying();
        /// Context::tick 이 프레임마다.
        void gpuProfileFrameEnd();
#else
        inline const GpuProfileHooks* gpuProfileHooks() noexcept { return nullptr; }
        inline void loadGpuProfileModule() {}
        inline void unloadGpuProfileModule() {}
        inline void gpuProfileDeviceCreated(GpuProfileHost&) {}
        inline void gpuProfileDeviceDestroying() {}
        inline void gpuProfileFrameEnd() {}
#endif
    }
}

#endif // YR_GPU_PROFILE_H_
