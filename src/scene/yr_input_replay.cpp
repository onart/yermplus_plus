#include "yr_input_replay.h"
#include "../platform/yr_input_record.h"
#include "../core/yr_log.h"

namespace yr {

    InputReplay::Result InputReplay::load(const InputRecording& recording, Window* w) {
        rec = nullptr;
        window = nullptr;
        player.setTimeline(nullptr);
        timeline = Timeline();
        frameStart.clear();
        if (!w) { return Result::NO_WINDOW; }

        const size_t frames = recording.frameDts.size();
        Array<uint64_t> starts;
        starts.resize(frames + 1);
        uint64_t t = 0;
        for (size_t f = 0; f < frames; ++f) {
            starts[f] = t;
            t += recording.frameDts[f];
        }
        starts[frames] = t;
        TimelineBuilder b(t ? t : 1, TimelineLoop::ONCE);
        uint32_t last = 0;
        for (size_t i = 0; i < recording.records.size(); ++i) {
            const uint32_t f = recording.records[i].frame;
            if (f < last || f > frames) { return Result::TIMELINE; }
            last = f;
            b.event(starts[f], uint32_t(i));
        }
        Timeline built;
        if (b.build(&built) != TimelineBuilder::Result::OK) { return Result::TIMELINE; }
        timeline = static_cast<Timeline&&>(built);
        frameStart.swap(starts);
        player.setTimeline(&timeline);
        rec = &recording;
        window = w;
        return Result::OK;
    }

    void InputReplay::play() {
        if (!rec) { return; }
        window->restoreInputState(*rec, 0);
        player.play();
        for (const TimelineHit& h : player.hits()) {
            if (h.kind == TimelineHit::Kind::EVENT && h.instance == 0) { detail::injectRecord(*window, *rec, h.id); }
        }
        // 길이 0 녹화(타임라인은 1 ns): 모든 레코드가 0 에 이미 나왔으니 바로 끝으로(사건 없음).
        if (frameStart[frameStart.size() - 1] == 0) { player.update(1); }
    }

    void InputReplay::update(uint64_t dtNs) {
        if (!rec) { return; }
        player.update(dtNs);
        for (const TimelineHit& h : player.hits()) {
            if (h.kind == TimelineHit::Kind::EVENT && h.instance == 0) { detail::injectRecord(*window, *rec, h.id); }
        }
    }

    void InputReplay::pause() { player.pause(); }
    void InputReplay::resume() { player.resume(); }

    void InputReplay::seek(uint64_t timeNs) {
        if (!rec) { return; }
        player.seek(timeNs, false);
        // 지금 시각까지 나온 사건 = 시각이 지금 이하인 레코드(update 는 (이전, 지금] 을 냄)
        const uint64_t now = player.time();
        uint32_t n = 0;
        while (n < rec->records.size() && frameStart[rec->records[n].frame] <= now) { ++n; }
        window->restoreInputState(*rec, n);
    }

    void InputReplay::setSpeed(int32_t speed) {
        if (speed < 0) {
            YR_DEBUG_ALERT("InputReplay::setSpeed: reverse playback is not supported", speed);
            return;
        }
        player.setSpeed(speed);
    }

    bool InputReplay::finished() const { return player.finished(); }
    uint64_t InputReplay::time() const { return rec ? player.time() : 0; }
    uint64_t InputReplay::length() const { return rec ? timeline.length() : 0; }
}
