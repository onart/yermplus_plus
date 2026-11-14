#include "yr_frame_stats.h"

namespace yr::detail {

    static std::chrono::nanoseconds pendingWait{};   // 이번 tick 에 모인 표시 대기(tick 스레드만)
    static std::chrono::nanoseconds pendingFence{};  // 이번 tick 에 모인 펜스 대기
    static bool fenceMeasured = false;               // 이번 tick 에 FENCE 를 쟀음

    FrameWait::~FrameWait() {
        const auto d = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start);
        if (kind == FENCE) {
            pendingFence += d;
            fenceMeasured = true;
        }
        else { pendingWait += d; }
    }

    std::chrono::nanoseconds FrameWait::take() {
        const std::chrono::nanoseconds w = pendingWait;
        pendingWait = {};
        return w;
    }

    std::chrono::nanoseconds FrameWait::takeFence() {
        const std::chrono::nanoseconds w = fenceMeasured ? pendingFence : std::chrono::nanoseconds(-1);
        pendingFence = {};
        fenceMeasured = false;
        return w;
    }

    void FrameWindow::push(std::chrono::nanoseconds end, std::chrono::nanoseconds interval, std::chrono::nanoseconds wait, std::chrono::nanoseconds fence) {
        int64_t iv = interval.count();
        if (iv < 0) { iv = 0; }
        int64_t w = wait.count();
        if (w < 0) { w = 0; }
        if (w > iv) { w = iv; }
        const int64_t fc = fence.count();   // 음수 = 재지 않음
        if (count == CAPACITY) {
            sumInterval -= frames[head].interval;
            sumWork -= frames[head].work;
            if (frames[head].fence >= 0) { sumFence -= frames[head].fence; --fenceCount; }
            head = (head + 1) % CAPACITY;
            --count;
        }
        const size_t slot = (head + count) % CAPACITY;
        frames[slot] = { end.count(), iv, iv - w, fc };
        ++count;
        sumInterval += iv;
        sumWork += iv - w;
        if (fc >= 0) { sumFence += fc; ++fenceCount; }
        // 창: 마지막 끝에서 SPAN 안에 끝난 것만(경계에 딱 걸린 것은 뺌)
        const int64_t from = end.count() - SPAN.count();
        while (count > 1 && frames[head].end <= from) {
            sumInterval -= frames[head].interval;
            sumWork -= frames[head].work;
            if (frames[head].fence >= 0) { sumFence -= frames[head].fence; --fenceCount; }
            head = (head + 1) % CAPACITY;
            --count;
        }
    }

    FrameStats FrameWindow::stats() const {
        FrameStats s;
        if (count == 0) { return s; }
        const int64_t n = static_cast<int64_t>(count);
        if (sumInterval > 0) { s.fps = static_cast<float>(static_cast<double>(n) * 1e9 / static_cast<double>(sumInterval)); }
        s.frameTime = std::chrono::nanoseconds(sumWork / n);
        s.waitTime = std::chrono::nanoseconds((sumInterval - sumWork) / n);
        if (fenceCount) { s.fenceWaitTime = std::chrono::nanoseconds(sumFence / static_cast<int64_t>(fenceCount)); }
        int64_t mx = 0;
        for (size_t i = 0; i < count; ++i) {
            const int64_t wk = frames[(head + i) % CAPACITY].work;
            if (wk > mx) { mx = wk; }
        }
        s.maxFrameTime = std::chrono::nanoseconds(mx);
        return s;
    }
}
