#include "yr_timeline.h"

#include "../core/yr_log.h"

namespace yr {

    namespace {
        /// 한 인스턴스의 지역 상태(시각·반 바퀴·마지막 지역 방향). 하위 클립의 상태는 부모 상태에서 바로 셉니다(따로 들지 않음).
        class Cursor {
        public:
            const Timeline* def = nullptr;
            uint64_t t = 0;
            uint8_t phase = 0;
            int8_t dir = 1;

            /// d 를 펼친 시각 u(0 부터, 반복을 펴 놓은 것)에 udir 쪽으로 와서 선 상태로 둡니다.
            /// REPEAT 은 앞으로 오면 [0, L), 거꾸로 오면 (0, L] 로 둡니다(L 과 0 은 같은 순간이지만 안에 있는 클립이 다름).
            /// PINGPONG 은 반 바퀴가 앞으로는 (hL, (h+1)L], 거꾸로는 [hL, (h+1)L) 를 덮습니다.
            void place(const Timeline* d, uint64_t u, int8_t udir) {
                def = d;
                const uint64_t L = d->length();
                const TimelineLoop loop = d->loop();
                if (loop == TimelineLoop::ONCE) {
                    t = u < L ? u : L;
                    phase = 0;
                    dir = udir;
                }
                else if (loop == TimelineLoop::REPEAT) {
                    t = u % L;
                    if (udir < 0 && t == 0 && u > 0) { t = L; }
                    phase = 0;
                    dir = udir;
                }
                else if (loop == TimelineLoop::PINGPONG) {
                    uint64_t half = 0;
                    if (udir > 0) { half = u == 0 ? 0 : (u - 1) / L; }
                    else { half = u / L; }
                    const uint64_t rel = u - half * L;
                    phase = uint8_t(half & 1);
                    t = phase ? L - rel : rel;
                    dir = phase ? int8_t(-udir) : udir;
                }
                else {
                    YR_DEBUG_ALERT("timeline: 모르는 반복 꼴");
                    t = 0;
                    phase = 0;
                    dir = udir;
                }
            }

            /// 클립 c 가 지금 안에 있음(앞으로는 [시작, 끝), 거꾸로는 (시작, 끝]).
            bool inside(const TimelineClip& c) const noexcept {
                return dir > 0 ? c.startNs <= t && t < c.endNs : c.startNs < t && t <= c.endNs;
            }

            /// 하위 클립 c 로 내려갑니다. c 가 안에 있지 않으면 false(그대로).
            bool descend(const TimelineClip& c) {
                if (!inside(c)) { return false; }
                place(c.sub, t - c.startNs, dir);
                return true;
            }

            /// 맨 위(base 0)에서 인스턴스 instance 까지 내려갑니다. 없거나 길에 안에 있지 않은 클립이 있으면 false.
            bool find(uint32_t instance) {
                uint32_t base = 0;
                while (base != instance) {
                    const TimelineClip* via = nullptr;
                    for (const TimelineClip& c : def->clips()) {
                        if (c.sub && instance >= base + c.instanceOffset && instance - base - c.instanceOffset < c.sub->instanceCount()) {
                            via = &c;
                            break;
                        }
                    }
                    if (!via || !descend(*via)) { return false; }
                    base += via->instanceOffset;
                }
                return true;
            }
        };
    }

    // ---------------------------------------------------------------- 정의

    const Timeline* Timeline::instance(uint32_t index) const noexcept {
        const Timeline* d = this;
        uint32_t base = 0;
        while (index < base + d->instanceCount_ && base != index) {
            const Timeline* next = nullptr;
            for (const TimelineClip& c : d->clips_) {
                if (c.sub && index >= base + c.instanceOffset && index - base - c.instanceOffset < c.sub->instanceCount_) {
                    next = c.sub;
                    base += c.instanceOffset;
                    break;
                }
            }
            if (!next) { return nullptr; }
            d = next;
        }
        return base == index ? d : nullptr;
    }

    uint32_t Timeline::findSlot(uint32_t trackId) const noexcept {
        for (uint32_t slot = 0; slot < slotCount_; ++slot) {
            if (slotTrack(slot)->id == trackId) { return slot; }
        }
        return NONE;
    }

    const TimelineTrack* Timeline::slotTrack(uint32_t slot) const noexcept {
        const Timeline* d = this;
        uint32_t base = 0;
        while (slot - base >= d->tracks_.size()) {
            const Timeline* next = nullptr;
            for (const TimelineClip& c : d->clips_) {
                if (c.sub && slot >= base + c.slotOffset && slot - base - c.slotOffset < c.sub->slotCount_) {
                    next = c.sub;
                    base += c.slotOffset;
                    break;
                }
            }
            if (!next) { return nullptr; }
            d = next;
        }
        return &d->tracks_[slot - base];
    }

    TimelineBuilder::TimelineBuilder(uint64_t lengthNs, TimelineLoop loop) {
        t.lengthNs_ = lengthNs;
        t.loop_ = loop;
        if (lengthNs == 0) { error = Result::LENGTH; }
        else if (loop != TimelineLoop::ONCE && loop != TimelineLoop::REPEAT && loop != TimelineLoop::PINGPONG) { error = Result::LOOP; }
    }

    void TimelineBuilder::event(uint64_t timeNs, uint32_t id) {
        if (error != Result::OK) { return; }
        if (timeNs > t.lengthNs_) { error = Result::TIME; return; }
        // 같은 시각은 넣은 순서: 뒤에서부터 시각이 더 큰 것 앞에 끼움.
        size_t at = t.events_.size();
        while (at > 0 && t.events_[at - 1].timeNs > timeNs) { --at; }
        TimelineEvent e;
        e.timeNs = timeNs;
        e.id = id;
        t.events_.insert(t.events_.data() + at, e);
    }

    void TimelineBuilder::clip(uint64_t startNs, uint64_t endNs, uint32_t id, const Timeline* sub) {
        if (error != Result::OK) { return; }
        if (startNs >= endNs) { error = Result::CLIP_RANGE; return; }
        if (endNs > t.lengthNs_) { error = Result::TIME; return; }
        if (sub && (sub->length() == 0 || sub->depth() + 1 > Timeline::MAX_DEPTH)) { error = Result::SUB; return; }
        TimelineClip c;
        c.startNs = startNs;
        c.endNs = endNs;
        c.id = id;
        c.sub = sub;
        t.clips_.pushBack(c);
    }

    uint32_t TimelineBuilder::track(uint32_t id, uint32_t components) {
        const uint32_t index = uint32_t(t.tracks_.size());
        if (error != Result::OK) { return index; }
        if (components < 1 || components > 4) { error = Result::COMPONENTS; return index; }
        TimelineTrack tr;
        tr.id = id;
        tr.components = components;
        t.tracks_.pushBack(tr);
        trackKeys.pushBack(Array<TimelineKey>());
        return index;
    }

    void TimelineBuilder::key(uint32_t track, uint64_t timeNs, const float* value, TimelineInterp interp,
                              const float* inTangent, const float* outTangent) {
        if (error != Result::OK) { return; }
        if (track >= t.tracks_.size()) { error = Result::TRACK; return; }
        if (timeNs > t.lengthNs_) { error = Result::TIME; return; }
        if (interp != TimelineInterp::STEP && interp != TimelineInterp::LINEAR && interp != TimelineInterp::HERMITE) { error = Result::INTERP; return; }
        Array<TimelineKey>& keys = trackKeys[track];
        if (!keys.empty() && keys.back().timeNs >= timeNs) { error = Result::KEY_ORDER; return; }
        TimelineKey k;
        k.timeNs = timeNs;
        k.interp = interp;
        const uint32_t n = t.tracks_[track].components;
        for (uint32_t i = 0; i < n; ++i) {
            k.value[i] = value[i];
            k.inTangent[i] = inTangent ? inTangent[i] : 0.0f;
            k.outTangent[i] = outTangent ? outTangent[i] : 0.0f;
        }
        keys.pushBack(k);
    }

    TimelineBuilder::Result TimelineBuilder::build(Timeline* out) {
        if (error != Result::OK) { return error; }
        for (size_t i = 0; i < t.tracks_.size(); ++i) {
            if (trackKeys[i].empty()) { return Result::NO_KEYS; }
        }
        t.keys_.clear();
        for (size_t i = 0; i < t.tracks_.size(); ++i) {
            t.tracks_[i].firstKey = uint32_t(t.keys_.size());
            t.tracks_[i].keyCount = uint32_t(trackKeys[i].size());
            for (const TimelineKey& k : trackKeys[i]) { t.keys_.pushBack(k); }
        }
        t.instanceCount_ = 1;
        t.slotCount_ = uint32_t(t.tracks_.size());
        t.depth_ = 0;
        for (TimelineClip& c : t.clips_) {
            if (!c.sub) { continue; }
            c.instanceOffset = t.instanceCount_;
            c.slotOffset = t.slotCount_;
            t.instanceCount_ += c.sub->instanceCount();
            t.slotCount_ += c.sub->slotCount();
            if (c.sub->depth() + 1 > t.depth_) { t.depth_ = c.sub->depth() + 1; }
        }
        *out = static_cast<Timeline&&>(t);
        return Result::OK;
    }

    // ---------------------------------------------------------------- hits 모음

    namespace detail {
        void TimelineHitList::emit(TimelineHit::Kind kind, int8_t direction, uint32_t instance, uint32_t index, uint32_t id,
                                   uint64_t at, uint32_t depth, uint32_t own) {
            // 같은 순간 순서: 깊이마다 3 비트(맨 위가 높은 자리). 자기 자리는 EXIT 1·사건 2·ENTER 3·0 길이 통과의 EXIT 5.
            // 조상 자리는 호스트 클립이 이 순간에 들어오면 4(ENTER 3 뒤 — 같은 순간에 나가도 통과 EXIT 5 앞), 나가면 0(EXIT 1 앞),
            // 그 밖은 2(사건과 같은 자리 — 낸 순서로 부모 사건 뒤).
            uint64_t rank = uint64_t(own) << (3 * (Timeline::MAX_DEPTH - depth));
            for (uint32_t l = 1; l <= depth; ++l) {
                const uint64_t cls = at == hostEnter[l] ? 4 : (at == hostExit[l] ? 0 : 2);
                rank |= cls << (3 * (Timeline::MAX_DEPTH - (l - 1)));
            }
            Key k;
            k.at = at;
            k.rank = rank;
            k.hit = uint32_t(hits.size());
            keys.pushBack(k);
            TimelineHit h;
            h.kind = kind;
            h.direction = direction;
            h.instance = instance;
            h.index = index;
            h.id = id;
            hits.pushBack(h);
        }

        void TimelineHitList::sort() {
            const size_t n = keys.size();
            if (n < 2) { return; }
            // 아래에서 위로 합치는 안정 정렬(같은 열쇠는 낸 순서).
            scratch.resize(n);
            Key* a = keys.data();
            Key* b = scratch.data();
            for (size_t w = 1; w < n; w *= 2) {
                for (size_t lo = 0; lo < n; lo += 2 * w) {
                    const size_t mid = lo + w < n ? lo + w : n;
                    const size_t hi = lo + 2 * w < n ? lo + 2 * w : n;
                    size_t i = lo, j = mid, o = lo;
                    while (i < mid && j < hi) {
                        const bool right = a[j].at < a[i].at || (a[j].at == a[i].at && a[j].rank < a[i].rank);
                        b[o++] = right ? a[j++] : a[i++];
                    }
                    while (i < mid) { b[o++] = a[i++]; }
                    while (j < hi) { b[o++] = a[j++]; }
                }
                Key* swap = a;
                a = b;
                b = swap;
            }
            moved.clear();
            for (size_t i = 0; i < n; ++i) { moved.pushBack(hits[a[i].hit]); }
            Key* dst = keys.data();
            for (size_t i = 0; i < n; ++i) {
                dst[i].at = a[i].at;
                dst[i].rank = a[i].rank;
                dst[i].hit = uint32_t(i);
            }
            Array<TimelineHit> old(static_cast<Array<TimelineHit>&&>(hits));
            hits = static_cast<Array<TimelineHit>&&>(moved);
            moved = static_cast<Array<TimelineHit>&&>(old);
        }
    }

    // ---------------------------------------------------------------- 재생기

    void TimelinePlayer::setTimeline(const Timeline* timeline) {
        tl = timeline;
        t = 0;
        phase = 0;
        lastDir = 1;
        carry = 0;
        started = false;
        done = false;
        skipped = 0;
        list.clear();
    }

    void TimelinePlayer::setSpeed(int32_t speed) noexcept {
        if ((speed < 0) != (speed_ < 0)) { carry = 0; }
        speed_ = speed;
    }

    uint64_t TimelinePlayer::time() const noexcept {
        if (!tl) { return 0; }
        return tl->loop() == TimelineLoop::REPEAT && t == tl->length() ? 0 : t;
    }

    void TimelinePlayer::play() {
        list.clear();
        skipped = 0;
        if (!tl) { return; }
        if (started) {
            // 안에 있던 클립(하위까지)을 닫습니다: 제자리 이동 + 끝에서 모두 닫기.
            const int8_t udir = tl->loop() == TimelineLoop::PINGPONG && phase ? int8_t(-lastDir) : lastDir;
            advance(*tl, 0, 0, &t, &phase, &lastDir, 0, udir, false, true, 0);
        }
        const bool back = speed_ < 0;
        t = back ? tl->length() : 0;
        phase = 0;
        lastDir = back ? int8_t(-1) : int8_t(1);
        carry = 0;
        done = false;
        started = true;
        advance(*tl, 0, 0, &t, &phase, &lastDir, 0, lastDir, true, false, 0);
    }

    void TimelinePlayer::seek(uint64_t timeNs, bool emit) {
        list.clear();
        skipped = 0;
        if (!tl || !started) { return; }
        const uint64_t L = tl->length();
        const TimelineLoop loop = tl->loop();
        uint64_t target = timeNs;
        if (loop == TimelineLoop::REPEAT) { target %= L; }
        else if (target > L) { target = L; }
        if (!emit) {
            t = target;
            if (loop == TimelineLoop::REPEAT && t == 0 && lastDir < 0) { t = L; }
            done = loop == TimelineLoop::ONCE && ((t == L && lastDir > 0) || (t == 0 && lastDir < 0));
            return;
        }
        const uint64_t from = loop == TimelineLoop::REPEAT && t == L ? 0 : t;
        if (target == from) { return; }
        const int8_t local = target > from ? int8_t(1) : int8_t(-1);
        const uint64_t rem = target > from ? target - from : from - target;
        const int8_t udir = loop == TimelineLoop::PINGPONG && phase ? int8_t(-local) : local;
        done = false;
        advance(*tl, 0, 0, &t, &phase, &lastDir, rem, udir, false, false, 0);
    }

    void TimelinePlayer::update(uint64_t dtNs) {
        list.clear();
        skipped = 0;
        if (!tl || !started || paused || speed_ == 0) { return; }
        // dt × |속도| / 2^16 를 넘침 없이: (dt >> 16)·s + ((dt & 0xFFFF)·s + 나머지) >> 16.
        const uint64_t s = speed_ > 0 ? uint64_t(speed_) : uint64_t(-int64_t(speed_));
        const uint64_t high = dtNs >> 16;
        uint64_t rem = 0;
        if (high != 0 && high > ~0ull / s) { rem = ~0ull; }
        else {
            rem = high * s;
            const uint64_t low = (dtNs & 0xFFFFull) * s + carry;
            const uint64_t add = low >> 16;
            carry = uint32_t(low & 0xFFFFull);
            rem = rem > ~0ull - add ? ~0ull : rem + add;
        }
        if (rem == 0) { return; }
        done = false;
        advance(*tl, 0, 0, &t, &phase, &lastDir, rem, speed_ > 0 ? int8_t(1) : int8_t(-1), false, false, 0);
    }

    void TimelinePlayer::advance(const Timeline& def, uint32_t instance, uint32_t depth, uint64_t* time, uint8_t* ph, int8_t* dir,
                                 uint64_t rem, int8_t udir, bool enter, bool exitAtEnd, uint64_t at) {
        const uint64_t L = def.length();
        const TimelineLoop loop = def.loop();
        // 한 바퀴(왕복)의 두 배를 넘으면 가운데 바퀴를 접습니다(위상은 그대로, 접은 만큼 정렬 거리를 띄움).
        if (loop != TimelineLoop::ONCE) {
            const uint64_t period = loop == TimelineLoop::PINGPONG ? 2 * L : L;
            if (rem > period && rem - period > period) {
                const uint64_t k = rem / period - 1;
                rem -= k * period;
                at += k * period;
                if (depth == 0) { skipped = k > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(k); }
            }
        }
        const TimelineEvent* ev = def.events().data();
        const uint32_t evCount = uint32_t(def.events().size());
        const TimelineClip* clips = def.clips().data();
        const uint32_t clipCount = uint32_t(def.clips().size());
        const int8_t prevDir = *dir;
        uint64_t cur = *time;
        uint8_t phs = *ph;
        int8_t ld = loop == TimelineLoop::PINGPONG && phs ? int8_t(-udir) : udir;
        bool first = true;
        bool inclusive = enter;   // 사건: 구간 시작 자리를 넣음
        // 구간 하나 = 지역 시각이 한 방향으로 끝(0 또는 L)까지 가는 만큼. 끝에 닿으면 REPEAT 은 반대 끝에서(같은 순간), PINGPONG 은
        // 방향을 뒤집어(남은 이동이 있을 때만), ONCE 는 멈춤.
        for (;;) {
            const uint64_t dist = ld > 0 ? L - cur : cur;
            const uint64_t len = rem < dist ? rem : dist;
            const uint64_t te = ld > 0 ? cur + len : cur - len;
            rem -= len;
            const bool boundary = len == dist;
            const bool last = !boundary || loop == TimelineLoop::ONCE || (loop == TimelineLoop::PINGPONG && rem == 0);
            const bool closeAll = last && exitAtEnd;

            // ---- 사건: 앞으로 (cur, te], 거꾸로 [te, cur) — inclusive 면 cur 도.
            if (ld > 0) {
                uint32_t lo = 0, hi = evCount;
                while (lo < hi) {
                    const uint32_t mid = (lo + hi) / 2;
                    if (inclusive ? ev[mid].timeNs < cur : ev[mid].timeNs <= cur) { lo = mid + 1; }
                    else { hi = mid; }
                }
                for (uint32_t i = lo; i < evCount && ev[i].timeNs <= te; ++i) {
                    list.emit(TimelineHit::Kind::EVENT, 1, instance, i, ev[i].id, at + (ev[i].timeNs - cur), depth, 2);
                }
            }
            else {
                uint32_t lo = 0, hi = evCount;
                while (lo < hi) {
                    const uint32_t mid = (lo + hi) / 2;
                    if (inclusive ? ev[mid].timeNs <= cur : ev[mid].timeNs < cur) { lo = mid + 1; }
                    else { hi = mid; }
                }
                for (uint32_t i = lo; i > 0 && ev[i - 1].timeNs >= te; --i) {
                    list.emit(TimelineHit::Kind::EVENT, -1, instance, i - 1, ev[i - 1].id, at + (cur - ev[i - 1].timeNs), depth, 2);
                }
            }

            // ---- 클립: 앞(이 구간 시작에 안에 있었나), 지난 자리(시작 자리는 처음 구간이 아니거나 막 들어왔을 때만), 뒤.
            for (uint32_t ci = 0; ci < clipCount; ++ci) {
                const TimelineClip& c = clips[ci];
                const uint64_t s = c.startNs, e = c.endNs;
                const bool before = first && !enter && (prevDir > 0 ? s <= cur && cur < e : s < cur && cur <= e);
                const bool withStart = !first || enter;
                bool visited = false;
                uint64_t enterAt = 0;
                if (ld > 0) {
                    if (withStart || cur < te) {
                        const uint64_t from = withStart ? cur : cur + 1;
                        const uint64_t vlo = from > s ? from : s;
                        const uint64_t vhi = te < e - 1 ? te : e - 1;
                        visited = vlo <= vhi;
                        enterAt = vlo;
                    }
                }
                else {
                    if (withStart || cur > te) {
                        const uint64_t from = withStart ? cur : cur - 1;
                        const uint64_t vhi = from < e ? from : e;
                        const uint64_t vlo = te > s + 1 ? te : s + 1;
                        visited = vlo <= vhi;
                        enterAt = vhi;
                    }
                }
                if (!before && !visited) { continue; }
                const bool after = !closeAll && (ld > 0 ? s <= te && te < e : s < te && te <= e);
                uint64_t enterD = ~0ull, exitD = ~0ull, exitAt = 0;
                if (!before) {
                    enterD = at + (ld > 0 ? enterAt - cur : cur - enterAt);
                    list.emit(TimelineHit::Kind::ENTER, ld, instance, ci, c.id, enterD, depth, 3);
                }
                if (!after) {
                    if (ld > 0) { exitAt = e < cur ? cur : (e > te ? te : e); }
                    else { exitAt = s > cur ? cur : (s < te ? te : s); }
                    exitD = at + (ld > 0 ? exitAt - cur : cur - exitAt);
                    // 같은 순간에 들어갔다 나오면(0 길이 통과) 자기 ENTER 와 하위 첫 것 뒤(5), 그 밖은 같은 순간의 사건 앞(1).
                    list.emit(TimelineHit::Kind::EXIT, ld, instance, ci, c.id, exitD, depth, !before && exitD == enterD ? 5 : 1);
                }
                if (!c.sub) { continue; }

                // ---- 하위: 클립 안 시각 u = 지역 시각 − 시작. 상태는 부모에서 셈(앞에 안에 있었으면 마지막 방향으로 와서 선 자리,
                // 막 들어왔으면 들어온 자리). ONCE 하위는 길이 밖을 끝에 머문 것으로(머무는 동안은 움직이지 않음).
                const Timeline& sub = *c.sub;
                const uint64_t uS = before ? cur - s : enterAt - s;
                const uint64_t uE = after ? te - s : exitAt - s;
                uint64_t sS = uS, sE = uE;
                if (sub.loop() == TimelineLoop::ONCE) {
                    if (sS > sub.length()) { sS = sub.length(); }
                    if (sE > sub.length()) { sE = sub.length(); }
                }
                const uint64_t startD = at + (ld > 0 ? s + uS - cur : cur - (s + uS));
                const uint64_t hold = uS > sS ? uS - sS : 0;
                const uint64_t moveRem = sE > sS ? sE - sS : sS - sE;
                Cursor k;
                k.place(&sub, sS, before ? prevDir : ld);
                if (!before && hold > 0) {
                    // 거꾸로 들어왔는데 하위가 끝에 머무는 중: 들어온 순간에 그 자리를 내고, 머문 뒤부터 움직임.
                    list.hostEnter[depth + 1] = enterD;
                    list.hostExit[depth + 1] = ~0ull;
                    advance(sub, instance + c.instanceOffset, depth + 1, &k.t, &k.phase, &k.dir, 0, ld, true, false, startD);
                    list.hostEnter[depth + 1] = ~0ull;
                    list.hostExit[depth + 1] = after ? ~0ull : exitD;
                    advance(sub, instance + c.instanceOffset, depth + 1, &k.t, &k.phase, &k.dir, moveRem, ld, false, !after, startD + hold);
                }
                else {
                    list.hostEnter[depth + 1] = before ? ~0ull : enterD;
                    list.hostExit[depth + 1] = after ? ~0ull : exitD;
                    advance(sub, instance + c.instanceOffset, depth + 1, &k.t, &k.phase, &k.dir, moveRem, ld, !before, !after, startD + hold);
                }
            }

            at += len;
            cur = te;
            *dir = ld;
            if (!boundary) { break; }
            if (loop == TimelineLoop::ONCE) {
                if (depth == 0) { done = true; }
                break;
            }
            first = false;
            if (loop == TimelineLoop::REPEAT) {
                // 반대 끝(같은 순간)에서 이어 갑니다. 이번 구간이 0 길이였으면 그 순간은 이미 낸 것.
                cur = ld > 0 ? 0 : L;
                inclusive = len > 0;
                continue;
            }
            if (rem == 0) { break; }
            phs ^= 1;
            ld = int8_t(-ld);
            inclusive = false;
        }
        *time = cur;
        *ph = phs;
        if (depth == 0) { list.sort(); }
    }

    bool TimelinePlayer::instanceTime(uint32_t instance, uint64_t* timeNs) const {
        if (!tl || !started) { return false; }
        Cursor k;
        k.def = tl;
        k.t = t;
        k.phase = phase;
        k.dir = lastDir;
        if (!k.find(instance)) { return false; }
        *timeNs = k.def->loop() == TimelineLoop::REPEAT && k.t == k.def->length() ? 0 : k.t;
        return true;
    }

    bool TimelinePlayer::clipActive(uint32_t instance, uint32_t clip) const {
        if (!tl || !started) { return false; }
        Cursor k;
        k.def = tl;
        k.t = t;
        k.phase = phase;
        k.dir = lastDir;
        if (!k.find(instance)) { return false; }
        if (clip >= k.def->clips().size()) { return false; }
        return k.inside(k.def->clips()[clip]);
    }

    bool TimelinePlayer::value(uint32_t slot, float* out) const {
        if (!tl || !started) { return false; }
        Cursor k;
        k.def = tl;
        k.t = t;
        k.phase = phase;
        k.dir = lastDir;
        uint32_t base = 0;
        // slot 을 따라 내려갑니다(자기 트랙 먼저, 그다음 하위 클립 순서).
        while (slot - base >= k.def->tracks().size()) {
            const TimelineClip* via = nullptr;
            for (const TimelineClip& c : k.def->clips()) {
                if (c.sub && slot >= base + c.slotOffset && slot - base - c.slotOffset < c.sub->slotCount()) {
                    via = &c;
                    break;
                }
            }
            if (!via || !k.descend(*via)) { return false; }
            base += via->slotOffset;
        }
        const TimelineTrack& tr = k.def->tracks()[slot - base];
        const TimelineKey* keys = k.def->keys().data() + tr.firstKey;
        const uint32_t n = tr.keyCount;
        const uint32_t comps = tr.components;
        // 시각이 지금 이하인 마지막 키.
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            const uint32_t mid = (lo + hi) / 2;
            if (keys[mid].timeNs <= k.t) { lo = mid + 1; }
            else { hi = mid; }
        }
        if (lo == 0 || lo == n) {
            const TimelineKey& only = keys[lo == 0 ? 0 : n - 1];
            for (uint32_t i = 0; i < comps; ++i) { out[i] = only.value[i]; }
            return true;
        }
        const TimelineKey& a = keys[lo - 1];
        const TimelineKey& b = keys[lo];
        const double f = double(k.t - a.timeNs) / double(b.timeNs - a.timeNs);
        if (a.interp == TimelineInterp::STEP) {
            for (uint32_t i = 0; i < comps; ++i) { out[i] = a.value[i]; }
        }
        else if (a.interp == TimelineInterp::LINEAR) {
            for (uint32_t i = 0; i < comps; ++i) { out[i] = float(double(a.value[i]) + (double(b.value[i]) - double(a.value[i])) * f); }
        }
        else if (a.interp == TimelineInterp::HERMITE) {
            const double span = double(b.timeNs - a.timeNs) * 1e-9;
            const double f2 = f * f, f3 = f2 * f;
            const double h00 = 2 * f3 - 3 * f2 + 1, h10 = f3 - 2 * f2 + f, h01 = -2 * f3 + 3 * f2, h11 = f3 - f2;
            for (uint32_t i = 0; i < comps; ++i) {
                out[i] = float(h00 * a.value[i] + h10 * span * a.outTangent[i] + h01 * b.value[i] + h11 * span * b.inTangent[i]);
            }
        }
        else {
            YR_DEBUG_ALERT("timeline: 모르는 보간");
            for (uint32_t i = 0; i < comps; ++i) { out[i] = a.value[i]; }
        }
        return true;
    }

    // ---------------------------------------------------------------- 컴포넌트

    void TimelineComponent::apply() {
        for (UniquePtr<detail::TimelineBindingBase>& b : bindings) {
            float v[4] = {};
            if (player.value(b->slot, v)) { b->write(v); }
        }
    }

    void TimelineComponent::update(size_t dtNs, const Entity&) {
        player.update(uint64_t(dtNs));
        apply();
    }
}
