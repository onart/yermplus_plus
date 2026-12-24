// 프레임 통계(yr_frame_stats.h) CPU 단위 시험. 창(FrameWindow)은 가짜 시계 — 끝 시각·간격·대기를 직접 넣습니다.
// FrameWait 는 진짜 시계로 잠을 감싸 모임·비움만 봅니다.

#include "yr_frame_stats.h"

#include <chrono>
#include <cstdio>
#include <thread>

using yr::Duration;
// 짧은 이름(가짜 시계 값)
static Duration ns(int64_t n) { return Duration::ns(n); }
static Duration us(int64_t n) { return Duration::us(n); }
static Duration ms(int64_t n) { return Duration::ms(n); }
static Duration sec(int64_t n) { return Duration::s(n); }
using yr::FrameStats;
using yr::detail::FrameWait;
using yr::detail::FrameWindow;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool near(float a, float b, float eps) { return a > b - eps && a < b + eps; }

// 가짜 시계로 같은 간격 프레임을 n 개 넣음(끝 시각은 *t 에서 이어 감).
static void run(FrameWindow& w, Duration* t, int n, Duration interval, Duration wait) {
    for (int i = 0; i < n; ++i) {
        *t += interval;
        w.push(*t, interval, wait);
    }
}

int main() {
    static FrameWindow w0;
    {
        const FrameStats s = w0.stats();   // 빈 창
        CHECK(s.fps == 0 && s.frameTime.nanoseconds() == 0 && s.waitTime.nanoseconds() == 0 && s.maxFrameTime.nanoseconds() == 0);
        CHECK(s.fenceWaitTime.nanoseconds() < 0);
        CHECK(s.p90FrameTime.nanoseconds() == 0 && s.p99FrameTime.nanoseconds() == 0);
    }
    {
        // 백분위(최근 순위 — 오름차순 ⌈p·n/100⌉ 번째): 하나면 그것, 1..100 us 백 개면 90·99 us, 뒤섞은 1..10 ms 열 개면 9·10 ms
        static FrameWindow w;
        w.push(ms(5), ms(5), ms(1));
        CHECK(w.stats().p90FrameTime == ms(4) && w.stats().p99FrameTime == ms(4));
        static FrameWindow w2;
        Duration t{};
        for (int i = 100; i >= 1; --i) { t += us(i); w2.push(t, us(i), {}); }
        const FrameStats s2 = w2.stats();
        CHECK(s2.p90FrameTime == us(90));
        CHECK(s2.p99FrameTime == us(99));
        CHECK(s2.maxFrameTime == us(100));
        static FrameWindow w3;
        const int order[10] = { 7, 2, 10, 4, 1, 9, 3, 8, 6, 5 };
        Duration t3{};
        for (int i = 0; i < 10; ++i) { t3 += ms(order[i]); w3.push(t3, ms(order[i]), {}); }
        CHECK(w3.stats().p90FrameTime == ms(9));
        CHECK(w3.stats().p99FrameTime == ms(10));
        // 대기는 빼고 셈: 간격 20 ms·대기 15 ms 아홉 개 + 간격 10 ms·대기 0 하나 → 프레임 시간 5 ms 아홉·10 ms 하나
        static FrameWindow w4;
        Duration t4{};
        for (int i = 0; i < 9; ++i) { t4 += ms(20); w4.push(t4, ms(20), ms(15)); }
        t4 += ms(10); w4.push(t4, ms(10), {});
        CHECK(w4.stats().p90FrameTime == ms(5));
        CHECK(w4.stats().p99FrameTime == ms(10));
    }
    {
        // 60 fps, 대기 10 ms: 프레임 시간 = 간격 − 대기
        static FrameWindow w;
        Duration t{};
        const Duration iv = ns(16'666'667), wt = ms(10);
        run(w, &t, 120, iv, wt);
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 60.0f, 0.05f));
        CHECK(s.frameTime == iv - wt);
        CHECK(s.waitTime == wt);
        CHECK(s.maxFrameTime == iv - wt);
        CHECK(s.fenceWaitTime.nanoseconds() < 0);   // 펜스를 재지 않은 프레임뿐
    }
    {
        // 펜스 대기: 잰 프레임만 평균, 프레임 시간에서 빼지 않음. 섞이면 잰 것만, 잰 것이 창에서 다 빠지면 다시 음수
        static FrameWindow w;
        Duration t{};
        for (int i = 0; i < 10; ++i) {
            t += ms(10);
            w.push(t, ms(10), ms(2), i % 2 ? ms(4) : ns(-1));
        }
        FrameStats s = w.stats();
        CHECK(s.fenceWaitTime == ms(4));
        CHECK(s.frameTime == ms(8));
        t += ms(10);
        w.push(t, ms(10), {}, ns(0));   // 0 도 잰 것
        s = w.stats();
        CHECK(s.fenceWaitTime == ns(20'000'000 / 6));
        run(w, &t, 200, ms(10), {});             // 1 초 넘게 펜스 없는 프레임
        s = w.stats();
        CHECK(s.fenceWaitTime.nanoseconds() < 0);
        // 칸이 가득 찰 때 빠지는 프레임의 펜스도 합에서 빠짐
        static FrameWindow f;
        Duration u{};
        const int n = static_cast<int>(FrameWindow::CAPACITY) + 10;
        for (int i = 0; i < n; ++i) {
            u += us(10);
            f.push(u, us(10), {}, i < 10 ? us(9) : us(1));
        }
        CHECK(f.stats().fenceWaitTime == us(1));
    }
    {
        // 창 경계: 1 초 넘게 지난 프레임은 빠짐. 100 ms 프레임 열 개 뒤에 10 ms 프레임 50 개(0.5 초)
        // → 창 = 마지막 끝에서 1 초 안: 10 ms 50 개 + 100 ms 다섯 개(끝이 경계에 딱 걸린 것은 뺌)
        static FrameWindow w;
        Duration t{};
        run(w, &t, 10, ms(100), {});
        run(w, &t, 50, ms(10), {});
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 55.0f / 1.0f, 0.01f));
        CHECK(s.maxFrameTime == ms(100));
        CHECK(s.frameTime == ns((5 * 100'000'000LL + 50 * 10'000'000LL) / 55));
        CHECK(s.p90FrameTime == ms(10));    // 55 개 중 10 ms 쉰·100 ms 다섯: 90 은 ⌈49.5⌉ = 50 번째(10 ms), 99 는 ⌈54.45⌉ = 55 번째
        CHECK(s.p99FrameTime == ms(100));
        // 0.5 초 더 지나면 100 ms 프레임은 다 빠짐
        run(w, &t, 50, ms(10), {});
        const FrameStats s2 = w.stats();
        CHECK(near(s2.fps, 100.0f, 0.01f));
        CHECK(s2.maxFrameTime == ms(10));
        CHECK(s2.p90FrameTime == ms(10) && s2.p99FrameTime == ms(10));
    }
    {
        // 경계에 딱: 끝 = 마지막 − 1 초인 프레임은 빠지고, 1 ns 안쪽이면 남음
        static FrameWindow w;
        w.push(ns(1'000), ns(1'000), {});
        w.push(ns(1'000 + 1'000'000'000), ms(1000), {});
        CHECK(w.stats().fps > 0.99f && w.stats().fps < 1.01f);   // 한 개만
        static FrameWindow w2;
        w2.push(ns(1'001), ns(1'001), {});
        w2.push(ns(1'000 + 1'000'000'000), ns(999'999'999), {});
        CHECK(near(w2.stats().fps, 2.0f, 0.01f));                  // 둘 다
    }
    {
        // 긴 멈춤 하나(창보다 긴 프레임)는 그 하나만 남음
        static FrameWindow w;
        Duration t{};
        run(w, &t, 30, ms(10), {});
        run(w, &t, 1, sec(3), ms(1));
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 1.0f / 3.0f, 0.001f));
        CHECK(s.maxFrameTime == sec(3) - ms(1));
        CHECK(s.waitTime == ms(1));
    }
    {
        // 대기가 간격보다 크면 간격으로 자름, 음수는 0
        static FrameWindow w;
        w.push(ms(10), ms(10), ms(15));
        FrameStats s = w.stats();
        CHECK(s.frameTime.nanoseconds() == 0 && s.waitTime == ms(10));
        w.push(ms(20), ms(10), ms(-5));
        s = w.stats();
        CHECK(s.frameTime == ms(5) && s.waitTime == ms(5));
        w.push(ms(30), ms(-10), {});
        s = w.stats();
        CHECK(s.maxFrameTime == ms(10));
        CHECK(s.waitTime == ns(10'000'000 / 3));   // 음수 간격은 0 으로(합 20 ms, 대기 10 ms)
        CHECK(near(s.fps, 150.0f, 0.01f));
    }
    {
        // 칸이 가득: 초당 CAPACITY 넘으면 오래된 것부터 빠짐(창은 1 초보다 짧아짐) — 합이 어긋나지 않는지
        static FrameWindow w;
        Duration t{};
        const int n = static_cast<int>(FrameWindow::CAPACITY) * 3 + 7;
        for (int i = 0; i < n; ++i) {
            const Duration iv = us(i % 2 ? 50 : 150);
            t += iv;
            w.push(t, iv, us(i % 2 ? 0 : 50));
        }
        const FrameStats s = w.stats();
        CHECK(near(s.fps, 10000.0f, 1.0f));   // 평균 간격 100 us
        CHECK(s.frameTime == us(75));
        CHECK(s.waitTime == us(25));
        CHECK(s.maxFrameTime == us(100));
        CHECK(s.p90FrameTime == us(100) && s.p99FrameTime == us(100));   // 반은 50 us, 반은 100 us
        // 가득 찬 뒤 느려지면 창 시간으로 다시 빠짐
        run(w, &t, 200, ms(10), {});
        const FrameStats s2 = w.stats();
        CHECK(near(s2.fps, 100.0f, 0.01f));
        CHECK(s2.maxFrameTime == ms(10));
    }
    {
        // 칸 늘리기: 고리가 돌아 head 가 가운데인 채로 가득 차 늘어나도 차례와 합이 그대로(FIRST 를 넘고 또 넘음)
        static FrameWindow w;
        Duration t{};
        run(w, &t, 230, ms(10), {});                // 창 100 개, head 는 돌아간 자리
        int64_t sum = 0;
        const int n = static_cast<int>(FrameWindow::FIRST) * 5;
        for (int i = 0; i < n; ++i) {               // 1..n us — 1 초 안이라 앞의 10 ms 프레임도 남음
            t += us(i + 1);
            w.push(t, us(i + 1), {}, ns(i));
            sum += (i + 1) * 1000LL;
        }
        // 1..640 us 의 합 205.12 ms → 10 ms 프레임은 끝이 마지막 − 1 초 뒤인 80 개(79.488 번째까지)
        const int old = static_cast<int>((1'000'000'000LL - sum + 10'000'000LL - 1) / 10'000'000LL);
        const FrameStats s = w.stats();
        CHECK(old == 80);
        CHECK(s.frameTime == ns((sum + old * 10'000'000LL) / (n + old)));
        CHECK(s.fenceWaitTime == ns((n - 1) / 2));  // 펜스는 새 프레임만 0..n-1 ns
        CHECK(s.maxFrameTime == ms(10));
        CHECK(s.p90FrameTime == ms(10));            // 720 개 중 648 번째(느린 80 개는 641 번째부터)
        // 창이 지나면 옛것부터 차례로 빠짐: 마지막 새 프레임과 이번 긴 프레임만 남음
        t += ns(1'000'000'000 - 1'000 * n);         // 창의 경계 = 끝에서 두 번째 새 프레임의 끝(딱 걸린 것은 빠짐)
        w.push(t, ns(1'000'000'000 - 1'000 * n), {});
        CHECK(w.stats().fenceWaitTime == ns(n - 1));
    }
    {
        // FrameWait: 감싼 시간이 모이고(잠 뒤의 빈 범위가 덮어쓰지 않음) take 가 비움
        FrameWait::take();
        {
            FrameWait a;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        {
            FrameWait b;
        }
        const Duration got = FrameWait::take();
        CHECK(got >= ms(20) && got < ms(300));
        CHECK(FrameWait::take().nanoseconds() == 0);
        CHECK(FrameWait::takeFence().nanoseconds() < 0);   // FENCE 를 재지 않음
        {
            FrameWait c(FrameWait::FENCE);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        const Duration fenced = FrameWait::takeFence();
        CHECK(fenced >= ms(15) && fenced < ms(300));
        CHECK(FrameWait::take().nanoseconds() == 0);        // 펜스는 표시 대기에 안 섞임
        CHECK(FrameWait::takeFence().nanoseconds() < 0);    // 비운 뒤 다시 음수
        {
            FrameWait d(FrameWait::FENCE);             // 잠 없는 범위: 앞의 15 ms 가 남아 있지 않아야 함
        }
        CHECK(FrameWait::takeFence() < ms(10));
    }
    std::printf("framestats: %d/%d\n", checks - failures, checks);
    return failures ? 1 : 0;
}
