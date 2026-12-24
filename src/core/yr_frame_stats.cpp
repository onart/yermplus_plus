#include "yr_frame_stats.h"
#include "yr_algorithm.h"

namespace yr::detail {

    static Duration pendingWait{};   // 이번 tick 에 모인 표시 대기(tick 스레드만)
    static Duration pendingFence{};  // 이번 tick 에 모인 펜스 대기
    static bool fenceMeasured = false;               // 이번 tick 에 FENCE 를 쟀음

    FrameWait::~FrameWait() {
        const Duration d = TimePoint::now() - start;
        if (kind == FENCE) {
            pendingFence += d;
            fenceMeasured = true;
        }
        else { pendingWait += d; }
    }

    Duration FrameWait::take() {
        const Duration w = pendingWait;
        pendingWait = {};
        return w;
    }

    Duration FrameWait::takeFence() {
        const Duration w = fenceMeasured ? pendingFence : Duration::ns(-1);
        pendingFence = {};
        fenceMeasured = false;
        return w;
    }

    void FrameWindow::push(Duration end, Duration interval, Duration wait, Duration fence, Duration idle) {
        int64_t id = idle.nanoseconds();
        if (id < 0) { id = 0; }
        int64_t iv = interval.nanoseconds() - id;   // 잔 시간은 간격에서 뺌
        if (iv < 0) { iv = 0; }
        int64_t w = wait.nanoseconds();
        if (w < 0) { w = 0; }
        if (w > iv) { w = iv; }
        const int64_t fc = fence.nanoseconds();   // 음수 = 재지 않음
        if (count == frames.size() && count < CAPACITY) {
            // 처음이거나 가득 참: 칸을 늘리고, 고리에서 앞으로 돌아온 몫 [0, head) 을 옛 끝 뒤로 이어 붙임
            frames.resize(count ? count * 2 : FIRST);
            for (size_t i = 0; i < head; ++i) { frames[count + i] = frames[i]; }
        }
        else if (count == CAPACITY) {
            sumInterval -= frames[head].interval;
            sumWork -= frames[head].work;
            sumIdle -= frames[head].idle;
            if (frames[head].fence >= 0) { sumFence -= frames[head].fence; --fenceCount; }
            head = (head + 1) % frames.size();
            --count;
        }
        const size_t slot = (head + count) % frames.size();
        frames[slot] = { end.nanoseconds(), iv, iv - w, fc, id };
        ++count;
        sumInterval += iv;
        sumIdle += id;
        sumWork += iv - w;
        if (fc >= 0) { sumFence += fc; ++fenceCount; }
        // 창: 마지막 끝에서 SPAN 안에 끝난 것만(경계에 딱 걸린 것은 뺌)
        const int64_t from = end.nanoseconds() - SPAN.nanoseconds();
        while (count > 1 && frames[head].end <= from) {
            sumInterval -= frames[head].interval;
            sumWork -= frames[head].work;
            sumIdle -= frames[head].idle;
            if (frames[head].fence >= 0) { sumFence -= frames[head].fence; --fenceCount; }
            head = (head + 1) % frames.size();
            --count;
        }
    }

    FrameStats FrameWindow::stats() const {
        FrameStats s;
        if (count == 0) { return s; }
        const int64_t n = static_cast<int64_t>(count);
        if (sumInterval > 0) { s.fps = static_cast<float>(static_cast<double>(n) * 1e9 / static_cast<double>(sumInterval)); }
        s.frameTime = Duration::ns(sumWork / n);
        s.waitTime = Duration::ns((sumInterval - sumWork) / n);
        s.idleTime = Duration::ns(sumIdle / n);
        if (fenceCount) { s.fenceWaitTime = Duration::ns(sumFence / static_cast<int64_t>(fenceCount)); }
        // 최대와 백분위(최근 순위): 프레임 시간을 복사해 nthElement 두 번 — 90 자리 뒤쪽은 그보다 작지 않으므로 99 는 그 뒤에서만 찾음
        Array<int64_t> work(count);
        int64_t mx = 0;
        for (size_t i = 0; i < count; ++i) {
            const int64_t wk = frames[(head + i) % frames.size()].work;
            work[i] = wk;
            if (wk > mx) { mx = wk; }
        }
        s.maxFrameTime = Duration::ns(mx);
        const size_t k90 = (count * 90 + 99) / 100 - 1;
        const size_t k99 = (count * 99 + 99) / 100 - 1;
        yr::nthElement(work.data(), work.data() + k90, work.data() + count);
        s.p90FrameTime = Duration::ns(work[k90]);
        yr::nthElement(work.data() + k90, work.data() + k99, work.data() + count);
        s.p99FrameTime = Duration::ns(work[k99]);
        return s;
    }
}
