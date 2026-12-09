// 대기 루프(spec-49 EL) CPU 단위 시험, 창 없음. YR_WAIT_LOOP 로 짓습니다(build.bat).
// - Updator: 잔 시간 몫(idle)은 상한 클램프 밖에서 논리 시각을 나아가게 해, 250ms 보다 긴 주기 작업이 예정 시각에 깨어 바로 돎.
//   프레임 작업이 받는 dt 는 그대로 클램프. nextDue 는 맨 앞 묘비를 건너뜀.
// - 깬 원인: wakeNextTick → wakePending → beginWakeReasons 가 비워 이번 tick 원인으로, 주기 작업은 TIMER, FrameHold 는 HOLD.
// - FrameWindow: 잔 시간은 간격에서 빼고 idleTime 으로 따로.
// - WakeSignal: 다른 스레드의 signal 이 시간 제한 안에서 깨움, 시간 제한 오차, 걸려 있던 신호는 바로 먹고 한 번뿐(자동 되돌림).

#include "yr_app.h"
#include "yr_bitflags.h"
#include "yr_update.h"
#include "yr_frame_stats.h"
#include "yr_system.h"
#include "yr_wake_signal.h"

#include <cstdio>
#include <thread>

using yr::Duration;
using yr::TimePoint;
using yr::Updator;
using yr::WakeReason;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static Duration ms(int64_t n) { return Duration::ms(n); }

struct Counter final : yr::Updatee {
    explicit Counter(Duration period) : Updatee(period) {}
    int calls = 0;
    Duration lastDt{};
    bool sawTimer = false;   // 이 호출에서 wakeReasons 에 TIMER 가 보였는가
private:
    void update(Duration dt) override {
        ++calls;
        lastDt = dt;
        sawTimer = yr::Context::wakeReasons().has(WakeReason::TIMER);
    }
};

static void testUpdatorIdle() {
    Counter frame(Duration::zero());
    Counter tick1s(Duration::s(1));
    Duration due{};
    CHECK(Updator::nextDue(&due) && due == Duration::s(1));

    // 한 프레임 16ms 일함 → 다음 예정까지 984ms
    yr::detail::beginWakeReasons();
    Updator::update(ms(16));
    CHECK(frame.calls == 1 && tick1s.calls == 0);
    CHECK(Updator::nextDue(&due) && due == ms(984));

    // 옛 길(잔 몫 없음): 1000ms 지나도 클램프 250ms 라 주기 작업이 안 돎 — 대기 루프에서 고친 까닭
    {
        Counter probe(Duration::s(1));   // 지금 + 1s
        yr::detail::beginWakeReasons();
        Updator::update(ms(1000));
        CHECK(probe.calls == 0);
        CHECK(frame.lastDt == ms(250));
    }
    // 위에서 논리 시각이 250ms 나아감 → tick1s 예정까지 734ms
    CHECK(Updator::nextDue(&due) && due == ms(734));

    // 대기 루프: 예정까지 734ms 를 잤고 앞뒤로 10ms 일함 → 주기 작업이 이번 tick 에 돌고 TIMER
    yr::detail::beginWakeReasons();
    CHECK(!yr::Context::wakeReasons().has(WakeReason::TIMER));
    Updator::update(ms(744), ms(734));
    CHECK(tick1s.calls == 1 && tick1s.lastDt == Duration::s(1));
    CHECK(frame.sawTimer);
    CHECK(yr::Context::wakeReasons().has(WakeReason::TIMER));
    CHECK(frame.lastDt == ms(250));   // 프레임 작업 dt 는 그대로 클램프

    // 잔 몫이 dt 보다 크면 dt 로 자름(논리 시각이 실측을 넘지 않음)
    const Duration before = Updator::now();
    yr::detail::beginWakeReasons();
    Updator::update(ms(5), ms(50));
    CHECK(Updator::now() - before == ms(5));
    CHECK(!yr::Context::wakeReasons().has(WakeReason::TIMER));

    // 묘비는 nextDue 를 당기지 않음
    {
        Counter soon(ms(100));
        CHECK(Updator::nextDue(&due) && due == ms(100));
    }
    CHECK(Updator::nextDue(&due) && due > ms(100));
}

static void testNoPeriodic() {
    Duration due = ms(7);
    CHECK(!Updator::nextDue(&due));
    CHECK(due == ms(7));   // 없으면 건드리지 않음
}

static void testReasons() {
    yr::detail::beginWakeReasons();   // 앞 시험의 것을 비움
    CHECK(!yr::detail::wakePending());
    CHECK(!yr::Context::wakeReasons().any());

    yr::detail::wakeNextTick(WakeReason::WAKE);
    yr::detail::wakeNextTick(WakeReason::ENGINE);
    CHECK(yr::detail::wakePending());
    CHECK(!yr::Context::wakeReasons().any());   // 다음 tick 몫 — 이번 것엔 안 섞임
    yr::detail::beginWakeReasons();
    CHECK(!yr::detail::wakePending());
    CHECK(yr::Context::wakeReasons() == (WakeReason::WAKE | WakeReason::ENGINE));

    yr::detail::addWakeReason(WakeReason::INPUT);   // 이번 tick 에 더함(pollEvents 의 창 사건 자리)
    CHECK(yr::Context::wakeReasons().has(WakeReason::INPUT));
    CHECK(!yr::detail::wakePending());

    {
        yr::FrameHold a;
        yr::FrameHold b;
        CHECK(yr::detail::frameHoldCount() == 2);
        yr::detail::beginWakeReasons();
        CHECK(yr::Context::wakeReasons() == yr::BitFlags<WakeReason>(WakeReason::HOLD));
    }
    CHECK(yr::detail::frameHoldCount() == 0);
    yr::detail::beginWakeReasons();
    CHECK(!yr::Context::wakeReasons().any());   // 대기 꼴: 홀드가 없으면 HOLD 없음

    // 다른 스레드에서 쌓기
    std::thread t([] { yr::detail::wakeNextTick(WakeReason::WAKE); });
    t.join();
    CHECK(yr::detail::wakePending());
    yr::detail::beginWakeReasons();
    CHECK(yr::Context::wakeReasons() == yr::BitFlags<WakeReason>(WakeReason::WAKE));
}

static void testFrameWindowIdle() {
    static yr::detail::FrameWindow w;
    // 990ms 자고 10ms(그 가운데 대기 2ms) 일한 프레임 하나
    w.push(Duration::s(10), Duration::s(1), ms(2), Duration::ns(-1), ms(990));
    const yr::FrameStats s = w.stats();
    CHECK(s.fps > 99.9f && s.fps < 100.1f);   // 잔 시간을 뺀 10ms 간격
    CHECK(s.frameTime == ms(8));
    CHECK(s.waitTime == ms(2));
    CHECK(s.idleTime == ms(990));
    // 안 잔 프레임 하나 더 → 평균 잔 시간 495ms
    w.push(Duration::s(10) + ms(10), ms(10), Duration::zero());
    CHECK(w.stats().idleTime == ms(495));
}

static void testWakeSignal() {
    yr::WakeSignal sig;
    // 시간 제한: 30ms 뒤 false. Windows 는 고해상도 타이머라 오차가 작음
    {
        const TimePoint t0 = TimePoint::now();
        const bool woke = sig.wait(t0 + ms(30), true);
        const Duration e = TimePoint::now() - t0;
        CHECK(!woke);
        CHECK(e >= ms(30) - Duration::us(100) && e < ms(45));
        std::printf("  timeout 30ms -> %.3f ms\n", double(e.nanoseconds()) * 1e-6);
    }
    // 다른 스레드가 20ms 뒤 깨움 — 2 초 제한 안에서 곧 돌아옴
    {
        const TimePoint t0 = TimePoint::now();
        std::thread t([&sig] { yr::sleepFor(ms(20)); sig.signal(); });
        const bool woke = sig.wait(t0 + Duration::s(2), true);
        const Duration e = TimePoint::now() - t0;
        t.join();
        CHECK(woke);
        CHECK(e >= ms(19) && e < ms(200));
        std::printf("  signal at 20ms -> %.3f ms\n", double(e.nanoseconds()) * 1e-6);
    }
    // 시간 제한 없이: 다른 스레드가 깨움
    {
        std::thread t([&sig] { yr::sleepFor(ms(5)); sig.signal(); });
        CHECK(sig.wait(TimePoint::now(), false));
        t.join();
    }
    // 걸려 있던 신호는 바로 먹고, 두 번 걸어도 한 번뿐(자동 되돌림)
    {
        sig.signal();
        sig.signal();
        const TimePoint t0 = TimePoint::now();
        CHECK(sig.wait(t0 + Duration::s(1), true));
        CHECK(TimePoint::now() - t0 < ms(5));
        CHECK(!sig.wait(TimePoint::now() + ms(5), true));
    }
    // 이미 지난 시각: 걸린 것이 없으면 바로 false, 있으면 true
    CHECK(!sig.wait(TimePoint::now() - ms(1), true));
    sig.signal();
    CHECK(sig.wait(TimePoint::now() - ms(1), true));
}

int main() {
    testNoPeriodic();
    testUpdatorIdle();
    testReasons();
    testFrameWindowIdle();
    testWakeSignal();
    Updator::finalize();
    std::printf("waitloop: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
