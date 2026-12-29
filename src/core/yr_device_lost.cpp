#include "yr_device_lost.h"
#include "yr_algorithm.h"
#include "yr_array.h"

namespace yr {

    namespace {
        uint32_t restores = 0;

        /// 우선순위 순(같으면 만든 순서)으로 늘어놓은 받는 쪽. 알리는 중에는 자리를 옮기지 않습니다: 지운 것은 칸만 비우고, 새것은 added 에 모읍니다.
        /// 함수 안 정적이라 전역 객체로 만든 받는 쪽보다 먼저 생기고 나중에 사라집니다.
        struct DeviceListeners {
            Array<DeviceListener*> sorted;
            Array<DeviceListener*> added;
            bool notifying = false;

            static DeviceListeners& get() {
                static DeviceListeners l;
                return l;
            }
            void insert(DeviceListener* l) {
                size_t i = sorted.size();
                while(i > 0 && sorted[i - 1]->devicePriority() > l->devicePriority()) --i;
                sorted.insert(sorted.begin() + static_cast<ptrdiff_t>(i), l);
            }
            void notify(void (DeviceListener::*call)()) {
                notifying = true;
                for(size_t i = 0; i < sorted.size(); ++i) if(sorted[i]) (sorted[i]->*call)();
                notifying = false;
                sorted.erase(yr::removeIf(sorted.begin(), sorted.end(), [](const auto& l) { return l == nullptr; }), sorted.end());
                for(DeviceListener* l : added) insert(l);
                added.clear();
            }
        };
    }

    DeviceListener::DeviceListener(int p) : priority(p) {
        DeviceListeners& l = DeviceListeners::get();
        if(l.notifying) l.added.pushBack(this);
        else l.insert(this);
    }

    DeviceListener::~DeviceListener() {
        DeviceListeners& l = DeviceListeners::get();
        auto a = yr::find(l.added.begin(), l.added.end(), this);
        if(a != l.added.end()) { l.added.erase(a); return; }
        auto it = yr::find(l.sorted.begin(), l.sorted.end(), this);
        if(it == l.sorted.end()) return;
        if(l.notifying) *it = nullptr;
        else l.sorted.erase(it);
    }

    void detail::notifyDeviceLost() { DeviceListeners::get().notify(&DeviceListener::onDeviceLost); }
    void detail::notifyDeviceRestored() {
        ++restores;
        DeviceListeners::get().notify(&DeviceListener::onDeviceRestored);
    }
    uint32_t detail::deviceRestoreCount() noexcept { return restores; }

    namespace {
        thread_local uint32_t gfxCalls = 0;
    }
    uint32_t detail::gfxCallCount() noexcept { return gfxCalls; }
    void detail::noteGfxCall() noexcept { ++gfxCalls; }
}
