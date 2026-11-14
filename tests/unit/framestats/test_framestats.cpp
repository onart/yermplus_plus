// 프레임 통계(yr_frame_stats.h) CPU 단위 시험. 창(FrameWindow)은 가짜 시계 — 끝 시각·간격·대기를 직접 넣습니다.
// FrameWait 는 진짜 시계로 잠을 감싸 모임·비움만 봅니다.

#include "yr_frame_stats.h"

#include <chrono>
#include <cstdio>
#include <thread>

using namespace std::chrono;
using yr::FrameStats;
using yr::detail::FrameWait;
using yr::detail::FrameWindow;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool near(float a, float b, float eps) { return a > b - eps && a < b + eps; }

// 가짜 시계로 같은 간격 프레임을 n 개 넣음(끝 시각은 *t 에서 이어 감).
static void run(FrameWindow& w, nanoseconds* t, int n, nanoseconds interval, nanoseconds wait) {
    for (int i = 0; i < n; ++i) {
        *t += interval;
        w.push(*t, interval, wait);
    }
}

int main() {
    static FrameWindow w0;   // 칸이 커서 static
    {
        const FrameStats s = w0.stats();   // 빈 창
        CHECK(s.fps == 0 && s.frameTime.count() == 0 && s.waitTime.count() == 0 && s.maxFrameTime.count() == 0);
        CHECK(s.fenceWaitTime.count() < 0);
    }
    {
        // 60 fps, 대기 10 ms: 프레임 시간 = 간격 − 대기
        static FrameWindow w;
        nanoseconds t{};
        const nanoseconds iv = nanoseconds(16'666'667), wt = milliseconds(10);
        run(w, &t, 120, iv, wt);
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 60.0f, 0.05f));
        CHECK(s.frameTime == iv - wt);
        CHECK(s.waitTime == wt);
        CHECK(s.maxFrameTime == iv - wt);
        CHECK(s.fenceWaitTime.count() < 0);   // 펜스를 재지 않은 프레임뿐
    }
    {
        // 펜스 대기: 잰 프레임만 평균, 프레임 시간에서 빼지 않음. 섞이면 잰 것만, 잰 것이 창에서 다 빠지면 다시 음수
        static FrameWindow w;
        nanoseconds t{};
        for (int i = 0; i < 10; ++i) {
            t += milliseconds(10);
            w.push(t, milliseconds(10), milliseconds(2), i % 2 ? milliseconds(4) : nanoseconds(-1));
        }
        FrameStats s = w.stats();
        CHECK(s.fenceWaitTime == milliseconds(4));
        CHECK(s.frameTime == milliseconds(8));
        t += milliseconds(10);
        w.push(t, milliseconds(10), {}, nanoseconds(0));   // 0 도 잰 것
        s = w.stats();
        CHECK(s.fenceWaitTime == nanoseconds(20'000'000 / 6));
        run(w, &t, 200, milliseconds(10), {});             // 1 초 넘게 펜스 없는 프레임
        s = w.stats();
        CHECK(s.fenceWaitTime.count() < 0);
        // 칸이 가득 찰 때 빠지는 프레임의 펜스도 합에서 빠짐
        static FrameWindow f;
        nanoseconds u{};
        const int n = static_cast<int>(FrameWindow::CAPACITY) + 10;
        for (int i = 0; i < n; ++i) {
            u += microseconds(10);
            f.push(u, microseconds(10), {}, i < 10 ? microseconds(9) : microseconds(1));
        }
        CHECK(f.stats().fenceWaitTime == microseconds(1));
    }
    {
        // 창 경계: 1 초 넘게 지난 프레임은 빠짐. 100 ms 프레임 열 개 뒤에 10 ms 프레임 50 개(0.5 초)
        // → 창 = 마지막 끝에서 1 초 안: 10 ms 50 개 + 100 ms 다섯 개(끝이 경계에 딱 걸린 것은 뺌)
        static FrameWindow w;
        nanoseconds t{};
        run(w, &t, 10, milliseconds(100), {});
        run(w, &t, 50, milliseconds(10), {});
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 55.0f / 1.0f, 0.01f));
        CHECK(s.maxFrameTime == milliseconds(100));
        CHECK(s.frameTime == nanoseconds((5 * 100'000'000LL + 50 * 10'000'000LL) / 55));
        // 0.5 초 더 지나면 100 ms 프레임은 다 빠짐
        run(w, &t, 50, milliseconds(10), {});
        const FrameStats s2 = w.stats();
        CHECK(near(s2.fps, 100.0f, 0.01f));
        CHECK(s2.maxFrameTime == milliseconds(10));
    }
    {
        // 경계에 딱: 끝 = 마지막 − 1 초인 프레임은 빠지고, 1 ns 안쪽이면 남음
        static FrameWindow w;
        w.push(nanoseconds(1'000), nanoseconds(1'000), {});
        w.push(nanoseconds(1'000 + 1'000'000'000), milliseconds(1000), {});
        CHECK(w.stats().fps > 0.99f && w.stats().fps < 1.01f);   // 한 개만
        static FrameWindow w2;
        w2.push(nanoseconds(1'001), nanoseconds(1'001), {});
        w2.push(nanoseconds(1'000 + 1'000'000'000), nanoseconds(999'999'999), {});
        CHECK(near(w2.stats().fps, 2.0f, 0.01f));                  // 둘 다
    }
    {
        // 긴 멈춤 하나(창보다 긴 프레임)는 그 하나만 남음
        static FrameWindow w;
        nanoseconds t{};
        run(w, &t, 30, milliseconds(10), {});
        run(w, &t, 1, seconds(3), milliseconds(1));
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 1.0f / 3.0f, 0.001f));
        CHECK(s.maxFrameTime == seconds(3) - milliseconds(1));
        CHECK(s.waitTime == milliseconds(1));
    }
    {
        // 대기가 간격보다 크면 간격으로 자름, 음수는 0
        static FrameWindow w;
        w.push(milliseconds(10), milliseconds(10), milliseconds(15));
        FrameStats s = w.stats();
        CHECK(s.frameTime.count() == 0 && s.waitTime == milliseconds(10));
        w.push(milliseconds(20), milliseconds(10), milliseconds(-5));
        s = w.stats();
        CHECK(s.frameTime == milliseconds(5) && s.waitTime == milliseconds(5));
        w.push(milliseconds(30), milliseconds(-10), {});
        s = w.stats();
        CHECK(s.maxFrameTime == milliseconds(10));
        CHECK(s.waitTime == nanoseconds(10'000'000 / 3));   // 음수 간격은 0 으로(합 20 ms, 대기 10 ms)
        CHECK(near(s.fps, 150.0f, 0.01f));
    }
    {
        // 칸이 가득: 초당 CAPACITY 넘으면 오래된 것부터 빠짐(창은 1 초보다 짧아짐) — 합이 어긋나지 않는지
        static FrameWindow w;
        nanoseconds t{};
        const int n = static_cast<int>(FrameWindow::CAPACITY) * 3 + 7;
        for (int i = 0; i < n; ++i) {
            const nanoseconds iv = microseconds(i % 2 ? 50 : 150);
            t += iv;
            w.push(t, iv, microseconds(i % 2 ? 0 : 50));
        }
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 10000.0f, 1.0f));   // 평균 간격 100 us
        CHECK(s.frameTime == microseconds(75));
        CHECK(s.waitTime == microseconds(25));
        CHECK(s.maxFrameTime == microseconds(100));
        // 가득 찬 뒤 느려지면 창 시간으로 다시 빠짐
        run(w, &t, 200, milliseconds(10), {});
        const FrameStats s2 = w.stats();
        CHECK(near(s2.fps, 100.0f, 0.01f));
        CHECK(s2.maxFrameTime == milliseconds(10));
    }
    {
        // FrameWait: 감싼 시간이 모이고(잠 뒤의 빈 범위가 덮어쓰지 않음) take 가 비움
        FrameWait::take();
        {
            FrameWait a;
            std::this_thread::sleep_for(milliseconds(20));
        }
        {
            FrameWait b;
        }
        const nanoseconds got = FrameWait::take();
        CHECK(got >= milliseconds(20) && got < milliseconds(300));
        CHECK(FrameWait::take().count() == 0);
        CHECK(FrameWait::takeFence().count() < 0);   // FENCE 를 재지 않음
        {
            FrameWait c(FrameWait::FENCE);
            std::this_thread::sleep_for(milliseconds(15));
        }
        const nanoseconds fenced = FrameWait::takeFence();
        CHECK(fenced >= milliseconds(15) && fenced < milliseconds(300));
        CHECK(FrameWait::take().count() == 0);        // 펜스는 표시 대기에 안 섞임
        CHECK(FrameWait::takeFence().count() < 0);    // 비운 뒤 다시 음수
        {
            FrameWait d(FrameWait::FENCE);             // 잠 없는 범위: 앞의 15 ms 가 남아 있지 않아야 함
        }
        CHECK(FrameWait::takeFence() < milliseconds(10));
    }
    std::printf("framestats: %d/%d\n", checks - failures, checks);
    return failures ? 1 : 0;
}
