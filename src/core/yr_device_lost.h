#ifndef YR_DEVICE_LOST_H_
#define YR_DEVICE_LOST_H_

// 그래픽스 디바이스를 잃었을 때의 알림(spec-62). 흐름·정책은 yr_gfx.h(DeviceLostPolicy)에 있습니다.
// 백엔드·Graphics 에 기대지 않습니다: 그래픽스 없이도 링크되는 애셋 관리자가 이것으로 듣습니다.

#include <cstdint>

namespace yr {

    /// 디바이스를 잃었을 때와 되살렸을 때의 알림(spec-62). 상속해 살아 있는 동안 받습니다. tick 스레드 전용이고, 우선순위가 작을수록 먼저,
    /// 같으면 만든 순서로 부릅니다. 값은 yr_update_priority.h 의 순서를 따릅니다(애셋 관리자는 PRIORITY_ASSET, 앱의 기본은 0). 알리는 중에 만들거나 지워도 되고,
    /// 알리는 중에 만든 것은 다음 알림부터 받습니다.
    ///
    /// 잃으면 엔진이 GPU 자원을 모두 회수합니다. 그 전에 만든 핸들은 빈 껍데기가 되어, 묶으면 그 자리를 비우고(그 그리기는 건너뜀) 한 번
    /// 로그를 남깁니다. 내용을 고치는 함수(update·updateRange·updateRegion)는 같은 로그 뒤 false(lastResult 가 DEVICE_LOST)입니다. GPU 에만 있던 내용(쌓아 그린 캔버스 등)은 되살릴 수 없으므로, 필요하면 앱이 평소 CPU 사본을 남겨야 합니다.
    class DeviceListener {
    public:
        explicit DeviceListener(int priority = 0);
        virtual ~DeviceListener();
        DeviceListener(const DeviceListener&) = delete;
        DeviceListener& operator=(const DeviceListener&) = delete;
        /// GPU 자원을 모두 회수한 직후. 디바이스가 없으므로 여기서 GPU 자원을 만들면 DEVICE_LOST 로 실패합니다. 쥔 핸들은 놓아도 됩니다.
        virtual void onDeviceLost() {}
        /// 새 디바이스가 준비된 뒤. 같은 tick 이 아니라 나중에 올 수 있고, 디바이스를 다시 만들지 못하면 오지 않습니다.
        virtual void onDeviceRestored() {}
        int devicePriority() const noexcept { return priority; }
    private:
        int priority;
    };

    namespace detail {
        /// 받는 쪽 모두에 onDeviceLost / onDeviceRestored(yr_gfx.cpp 가 부름).
        void notifyDeviceLost();
        void notifyDeviceRestored();
        /// 지금까지 되살린 횟수(0 부터, 받는 쪽에 알리기 전에 늘어남). GPU 가 쓴 내용은 되살아나지 않으므로, 앞 프레임 것이나 한 번만 만든 것에 기대는
        /// 빌트인이 실행 때 지난번 값과 견줘 버리거나 다시 만듭니다. tick 스레드 전용.
        uint32_t deviceRestoreCount() noexcept;
        /// 이 스레드에서 그래픽스 생성 함수가 결과를 남긴 횟수. 애셋 관리자가 앞뒤 차이로 그 애셋이 GPU 자원을 만들었는지 봅니다.
        uint32_t gfxCallCount() noexcept;
        /// setGfxResult 가 부릅니다.
        void noteGfxCall() noexcept;
    }
}

#endif // YR_DEVICE_LOST_H_
