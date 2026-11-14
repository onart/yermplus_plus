#ifndef YR_FRAME_STATS_H_
#define YR_FRAME_STATS_H_

// 프레임 통계(2026-11-14, 사용자 — 툴 상태 표시줄이 보이고 게임도 씀). 묻는 곳은 Context::frameStats()(yr_app.h).
//
// 프레임 = 메인 루프 tick 한 번(Context::tick). 프레임 간격 = tick 시작 사이. 그 가운데
//   대기 = 화면 표시가 막힌 시간(Vulkan acquire·present, D3D Present, GL·EGL 스왑 — 각 자리를 detail::FrameWait 로 감쌈)
//        + 표시가 없어 Updator 가 잔 시간(notifyNoPresent)
//        + tick 과 tick 사이(웹은 rAF 가 여기서 기다림, PC 는 거의 0).
//   프레임 시간 = 간격 − 대기. 프레임 슬롯 펜스 대기(GPU 가 밀려 CPU 가 막힘)는 대기로 빼지 않고(사용자 결정) 따로 셉니다 —
//   펜스를 명시적으로 기다리는 백엔드(Vulkan·D3D12)만 값이 있고, 아닌 곳(D3D11·GL·GLES·웹)은 음수(재지 않음)입니다. Vulkan 은 vsync 막힘이
//   이 펜스에서 일어나기도 해서(NVIDIA) 그때 프레임 시간에 vsync 가 들어가고 fenceWaitTime 이 그만큼을 보입니다.
// 평균은 최근 1 초 창(마지막 프레임 끝에서 1 초 안에 끝난 프레임들). 늘 켜져 있고 릴리스에도 남습니다(시계 몇 번).

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace yr {

    /// 최근 1 초 창의 값. 창에 프레임이 없으면(첫 tick 전) 모두 0.
    struct FrameStats {
        /// 창 안 프레임 수 / 그 프레임 간격의 합.
        float fps = 0;
        /// 평균 프레임 시간(대기 뺌).
        std::chrono::nanoseconds frameTime{};
        /// 평균 대기 시간.
        std::chrono::nanoseconds waitTime{};
        /// 창 안 가장 긴 프레임 시간(대기 뺌).
        std::chrono::nanoseconds maxFrameTime{};
        /// 평균 프레임 슬롯 펜스 대기(프레임 시간 안에 든 것). 음수 = 재지 않음(이 백엔드는 펜스를 기다리지 않음 — 창에 잰 프레임이 없음).
        std::chrono::nanoseconds fenceWaitTime{ -1 };
    };

    namespace detail {
        /// 대기 재기. 막히는 호출을 이 객체의 수명으로 감싸면 그 시간이 이번 tick 의 대기에 더해집니다. tick 스레드에서만.
        /// PRESENT = 화면 표시 대기(프레임 시간에서 뺌), FENCE = 프레임 슬롯 펜스 대기(빼지 않고 따로 셈).
        class FrameWait {
        public:
            enum Kind : uint8_t { PRESENT, FENCE };
            explicit FrameWait(Kind kind = PRESENT) : start(std::chrono::steady_clock::now()), kind(kind) {}
            ~FrameWait();
            FrameWait(const FrameWait&) = delete;
            FrameWait& operator=(const FrameWait&) = delete;
            /// 지금까지 모인 표시 대기를 돌려주고 비웁니다(Context::tick 이 부름).
            static std::chrono::nanoseconds take();
            /// 지금까지 모인 펜스 대기를 돌려주고 비웁니다. 그사이 FENCE 를 한 번도 재지 않았으면 음수.
            static std::chrono::nanoseconds takeFence();
        private:
            std::chrono::steady_clock::time_point start;
            Kind kind;
        };

        /// 최근 1 초 창. 시각은 아무 기준에서 잰 nanoseconds(엔진은 steady_clock, 시험은 가짜 시계).
        /// 창이 가득 차면(초당 CAPACITY 프레임 넘음) 가장 오래된 것부터 빠져 창이 1 초보다 짧아집니다.
        class FrameWindow {
        public:
            static constexpr size_t CAPACITY = 4096;
            static constexpr std::chrono::nanoseconds SPAN = std::chrono::seconds(1);
            /// 프레임 하나: end 에 끝났고 간격 interval, 그 안의 대기 wait(간격보다 크면 간격으로 자름), 펜스 대기 fence(음수 = 재지 않음).
            void push(std::chrono::nanoseconds end, std::chrono::nanoseconds interval, std::chrono::nanoseconds wait,
                      std::chrono::nanoseconds fence = std::chrono::nanoseconds(-1));
            FrameStats stats() const;
        private:
            struct Frame { int64_t end, interval, work, fence; };
            Frame frames[CAPACITY]{};
            size_t head = 0;    // 가장 오래된 칸
            size_t count = 0;
            int64_t sumInterval = 0, sumWork = 0, sumFence = 0;
            size_t fenceCount = 0;   // 창 안 펜스를 잰 프레임 수
        };
    }
}

#endif // YR_FRAME_STATS_H_
