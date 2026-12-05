// 타임라인(spec-41 TL1, src/scene/yr_timeline.cpp) 단위 시험. GPU 없음.
// 본 것: 한 번·반복·왕복의 사건·클립 ENTER/EXIT 순서(같은 순간 순서 포함), 큰 dt 에서 빠짐 없음·바퀴 접기, 거꾸로 재생(방향·끝 쪽에서
// 들어감), REPEAT 끝·처음 같은 순간, 방향을 바꿀 때 다시 내지 않음, seek 냄/건너뜀, 고정소수 속도·나머지, 멈춤, 다시 play(닫고 엶),
// 하위 타임라인(합친 순서·머무는 ONCE 하위·값·인스턴스 질의·REPEAT 하위 접기), 보간 셋, 빌더 거절, 같은 dt 열 같은 hits.
#include "../../../src/scene/yr_timeline.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    // hits 를 "e0.3+ >0.10- <1.110+" 꼴로(e 사건·> 들어감·< 나감, 인스턴스.id, 방향).
    const char* text(const TimelinePlayer& p) {
        static char buf[4096];
        size_t n = 0;
        buf[0] = 0;
        for (const TimelineHit& h : p.hits()) {
            const char k = h.kind == TimelineHit::Kind::EVENT ? 'e' : (h.kind == TimelineHit::Kind::ENTER ? '>' : '<');
            n += size_t(std::snprintf(buf + n, sizeof(buf) - n, "%s%c%u.%u%c", n ? " " : "", k, h.instance, h.id, h.direction > 0 ? '+' : '-'));
        }
        return buf;
    }

    bool same(const TimelinePlayer& p, const char* want, const char* what) {
        const char* got = text(p);
        if (std::strcmp(got, want) != 0) {
            std::printf("FAIL %s\n  want [%s]\n  got  [%s]\n", what, want, got);
            ++failures;
            return false;
        }
        return true;
    }

    uint32_t countId(const TimelinePlayer& p, uint32_t id) {
        uint32_t c = 0;
        for (const TimelineHit& h : p.hits()) { if (h.kind == TimelineHit::Kind::EVENT && h.id == id) { ++c; } }
        return c;
    }

    bool near(float a, float b) { return a - b < 1e-4f && b - a < 1e-4f; }
}

int main() {
    const int32_t ONE = TimelinePlayer::SPEED_ONE;

    // ---- ONCE: 순서·같은 순간(EXIT → 사건 → ENTER)·끝·거꾸로
    {
        TimelineBuilder b(100, TimelineLoop::ONCE);
        b.event(50, 2);
        b.event(0, 1);
        b.event(100, 3);
        b.event(50, 4);     // 같은 시각은 넣은 순서(2 → 4)
        b.clip(20, 60, 10);
        b.clip(60, 100, 11);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "once build");
        expect(tl.events()[1].id == 2 && tl.events()[2].id == 4, "같은 시각 넣은 순서");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.update(10);
        same(p, "", "play 전 update 는 아무것도");
        p.play();
        same(p, "e0.1+", "once play");
        p.update(20);
        same(p, ">0.10+", "once 20");
        expect(p.clipActive(0, 0) && !p.clipActive(0, 1), "once 20 active");
        p.update(40);
        same(p, "e0.2+ e0.4+ <0.10+ >0.11+", "once 60");
        p.update(1000);
        same(p, "<0.11+ e0.3+", "once 끝(EXIT 이 같은 순간 사건 앞)");
        expect(p.finished() && p.time() == 100, "once finished");
        p.update(10);
        same(p, "", "once 끝난 뒤");
        p.setSpeed(-ONE);
        p.update(30);
        same(p, ">0.11-", "once 거꾸로: 끝 쪽에서 들어감, 100 의 사건 다시 안 냄");
        expect(!p.finished() && p.time() == 70, "once 거꾸로 시각");
        p.update(1000);
        same(p, "<0.11- >0.10- e0.4- e0.2- <0.10- e0.1-", "once 거꾸로 끝까지");
        expect(p.finished() && p.time() == 0, "once 거꾸로 finished");
    }

    // ---- 길이 1 클립에서 돌아섬: 거꾸로 시작에 닿아 나온 뒤 앞으로 가면 다시 들어가지 않음(시작 자리는 이미 선 곳)
    {
        TimelineBuilder b(100, TimelineLoop::ONCE);
        b.clip(50, 51, 30);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "short build");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.play();
        p.update(60);
        same(p, ">0.30+ <0.30+", "길이 1 통과");
        p.setSpeed(-ONE);
        p.update(10);
        same(p, ">0.30- <0.30-", "길이 1 거꾸로 시작에 닿음");
        p.setSpeed(ONE);
        p.update(5);
        same(p, "", "길이 1 시작에서 돌아섬");
    }

    // ---- REPEAT: 끝과 처음 같은 순간, 접기, 거꾸로, 방향 바꿀 때 다시 안 냄
    {
        TimelineBuilder b(100, TimelineLoop::REPEAT);
        b.event(0, 1);
        b.event(100, 2);
        b.event(30, 3);
        b.clip(0, 40, 10);
        b.clip(80, 100, 11);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "repeat build");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.play();
        same(p, "e0.1+ >0.10+", "repeat play");
        p.update(100);
        same(p, "e0.3+ <0.10+ >0.11+ <0.11+ e0.2+ e0.1+ >0.10+", "repeat 한 바퀴(L 과 0 둘 다)");
        expect(p.time() == 0 && p.skippedLoops() == 0, "repeat 한 바퀴 시각");
        p.update(250);
        same(p, "e0.3+ <0.10+ >0.11+ <0.11+ e0.2+ e0.1+ >0.10+ e0.3+ <0.10+", "repeat 접기");
        expect(p.skippedLoops() == 1 && p.time() == 50, "repeat 접은 수·시각");
        p.setSpeed(-ONE);
        p.update(50);
        same(p, ">0.10- e0.3- <0.10- e0.1- e0.2- >0.11-", "repeat 거꾸로 0 에 닿음(0 과 L 둘 다)");
        expect(p.time() == 0 && p.clipActive(0, 1) && !p.clipActive(0, 0), "repeat 거꾸로 선 자리(L 쪽)");
        p.setSpeed(ONE);
        p.update(10);
        same(p, "<0.11+ >0.10+", "repeat 앞으로 돌아섬: 0 의 사건 다시 안 냄");
        // 잘게 나눠도 빠짐 없음: 50 의 사건 1 개를 1000 동안 7 씩.
        TimelineBuilder b2(100, TimelineLoop::REPEAT);
        b2.event(50, 9);
        Timeline tl2;
        expect(b2.build(&tl2) == TimelineBuilder::Result::OK, "repeat2 build");
        TimelinePlayer q;
        q.setTimeline(&tl2);
        q.play();
        uint32_t total = 0;
        for (uint32_t i = 0; i < 1000 / 7; ++i) { q.update(7); total += countId(q, 9); }
        q.update(1000 - (1000 / 7) * 7);
        total += countId(q, 9);
        expect(total == 10, "repeat 잘게 나눠 빠짐 없음");
        q.setSpeed(-ONE);
        total = 0;
        for (uint32_t i = 0; i < 1000 / 3; ++i) { q.update(3); total += countId(q, 9); }
        q.update(1000 - (1000 / 3) * 3);
        total += countId(q, 9);
        expect(total == 10 && q.time() == 0, "repeat 거꾸로 잘게");
    }

    // ---- PINGPONG: 양 끝 한 번씩, 돌아설 때 EXIT·ENTER
    {
        TimelineBuilder b(100, TimelineLoop::PINGPONG);
        b.event(0, 1);
        b.event(100, 2);
        b.event(50, 3);
        b.clip(60, 100, 10);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "pingpong build");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.play();
        same(p, "e0.1+", "pingpong play");
        p.update(100);
        same(p, "e0.3+ >0.10+ <0.10+ e0.2+", "pingpong 끝에 닿음");
        p.update(30);
        same(p, ">0.10-", "pingpong 돌아섬: 끝 쪽에서 들어감, 100 다시 안 냄");
        expect(p.time() == 70, "pingpong 시각");
        p.update(100);
        same(p, "<0.10- e0.3- e0.1-", "pingpong 0 에서 돌아섬");
        expect(p.time() == 30, "pingpong 다시 앞으로");
        TimelineBuilder b2(10, TimelineLoop::PINGPONG);
        b2.event(0, 1);
        b2.event(10, 2);
        Timeline tl2;
        expect(b2.build(&tl2) == TimelineBuilder::Result::OK, "pingpong2 build");
        TimelinePlayer q;
        q.setTimeline(&tl2);
        q.play();
        uint32_t zero = countId(q, 1), end = 0;
        for (int i = 0; i < 100; ++i) { q.update(1); zero += countId(q, 1); end += countId(q, 2); }
        expect(zero == 6 && end == 5, "pingpong 양 끝 한 번씩(시작 포함)");
    }

    // ---- seek
    {
        TimelineBuilder b(100, TimelineLoop::ONCE);
        b.event(10, 1);
        b.event(20, 2);
        b.event(90, 3);
        b.clip(15, 50, 10);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "seek build");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.play();
        same(p, "", "seek play");
        p.seek(30, true);
        same(p, "e0.1+ >0.10+ e0.2+", "seek 냄");
        p.seek(5, false);
        same(p, "", "seek 건너뜀");
        expect(p.time() == 5 && !p.clipActive(0, 0), "seek 건너뜀 자리");
        p.seek(95, true);
        same(p, "e0.1+ >0.10+ e0.2+ <0.10+ e0.3+", "seek 냄 2");
        p.seek(500, true);
        expect(p.finished() && p.time() == 100, "seek 끝(L 로 자름)");
        p.seek(0, true);
        same(p, "e0.3- >0.10- e0.2- <0.10- e0.1-", "seek 거꾸로 냄");
        expect(p.finished(), "seek 거꾸로 끝");
    }

    // ---- 속도·나머지·멈춤·다시 play
    {
        TimelineBuilder b(10000, TimelineLoop::ONCE);
        b.clip(0, 50, 10);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "speed build");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.setSpeed(ONE + ONE / 2);
        p.play();
        same(p, ">0.10+", "speed play");
        p.update(3);
        expect(p.time() == 4, "1.5 배 3 → 4(나머지 0.5)");
        p.update(3);
        expect(p.time() == 9, "1.5 배 나머지 이월");
        p.pause();
        p.update(100);
        expect(p.time() == 9 && p.hits().empty(), "멈춤");
        p.resume();
        p.setSpeed(ONE / 3);   // 21845/65536
        uint64_t before = p.time();
        for (int i = 0; i < 3000; ++i) { p.update(1); }
        expect(p.time() - before == (3000ull * 21845) >> 16, "1/3 배 나머지 누적이 정확");
        p.setSpeed(ONE);
        p.seek(10, false);
        p.play();
        same(p, "<0.10+ >0.10+", "다시 play: 닫고 엶");
        p.setSpeed(0);
        p.update(100);
        expect(p.time() == 0 && p.hits().empty(), "속도 0");
    }

    // ---- 하위 타임라인
    {
        TimelineBuilder cb(10, TimelineLoop::ONCE);
        cb.event(0, 100);
        cb.event(10, 101);
        cb.clip(2, 8, 110);
        const uint32_t tr = cb.track(7, 1);
        const float v0[1] = {0.0f}, v10[1] = {10.0f};
        cb.key(tr, 0, v0, TimelineInterp::LINEAR);
        cb.key(tr, 10, v10, TimelineInterp::LINEAR);
        Timeline child;
        expect(cb.build(&child) == TimelineBuilder::Result::OK, "child build");
        TimelineBuilder pb(100, TimelineLoop::ONCE);
        pb.clip(0, 20, 11);
        pb.clip(20, 40, 10, &child);
        pb.event(20, 1);
        Timeline parent;
        expect(pb.build(&parent) == TimelineBuilder::Result::OK, "parent build");
        expect(parent.instanceCount() == 2 && parent.slotCount() == 1 && parent.depth() == 1, "parent 셈");
        expect(parent.instance(0) == &parent && parent.instance(1) == &child && parent.instance(2) == nullptr, "instance()");
        expect(parent.clips()[1].instanceOffset == 1 && parent.clips()[1].slotOffset == 0, "offset");
        TimelinePlayer p;
        p.setTimeline(&parent);
        p.play();
        same(p, ">0.11+", "sub play");
        float v[1] = {-1.0f};
        expect(!p.value(0, v) && v[0] == -1.0f, "sub 밖이면 값 없음");
        p.update(25);
        same(p, "<0.11+ e0.1+ >0.10+ e1.100+ >1.110+", "sub 들어감(호스트 ENTER 뒤에 하위 첫 것)");
        uint64_t it = 0;
        expect(p.value(0, v) && near(v[0], 5.0f), "sub 값");
        expect(p.instanceTime(1, &it) && it == 5 && p.clipActive(1, 0), "sub 인스턴스 질의");
        p.update(20);
        same(p, "<1.110+ e1.101+ <0.10+", "sub 나옴");
        expect(!p.value(0, v) && !p.instanceTime(1, &it), "sub 나온 뒤");
        p.setSpeed(-ONE);
        p.update(10);
        same(p, ">0.10- e1.101-", "sub 거꾸로 들어감(ONCE 하위는 끝에 머묾)");
        expect(p.value(0, v) && near(v[0], 10.0f), "sub 머문 값");
        p.update(30);
        same(p, ">1.110- <1.110- e1.100- <0.10- e0.1- >0.11-", "sub 거꾸로 나옴(하위 마지막 것이 호스트 EXIT 앞)");

        // REPEAT 하위: 접기(수는 세지 않음), 호스트가 닫히면 열린 하위 클립도 닫힘.
        TimelineBuilder rb(10, TimelineLoop::REPEAT);
        rb.event(5, 200);
        rb.clip(0, 10, 210);
        Timeline rep;
        expect(rb.build(&rep) == TimelineBuilder::Result::OK, "rep build");
        TimelineBuilder hb(1000, TimelineLoop::ONCE);
        hb.clip(0, 500, 20, &rep);
        Timeline host;
        expect(hb.build(&host) == TimelineBuilder::Result::OK, "host build");
        TimelinePlayer q;
        q.setTimeline(&host);
        q.play();
        same(q, ">0.20+ >1.210+", "rep play");
        q.update(15);
        expect(countId(q, 200) == 2, "rep 하위 사건 둘");
        q.update(100);
        expect(countId(q, 200) == 1 && q.skippedLoops() == 0, "rep 하위 접기(맨 위 수는 그대로)");
        q.update(1000);
        expect(q.hits().size() >= 2 && q.hits()[q.hits().size() - 2].kind == TimelineHit::Kind::EXIT && q.hits()[q.hits().size() - 2].id == 210
               && q.hits().back().id == 20, "호스트가 닫히면 하위 클립 먼저 닫힘");
    }

    // ---- 보간
    {
        TimelineBuilder b(2000000000ull, TimelineLoop::ONCE);
        const uint32_t a = b.track(1, 2);
        const float k0[2] = {0, 0}, k1[2] = {10, 20}, k2[2] = {20, 0}, k3[2] = {30, 10};
        b.key(a, 100, k0, TimelineInterp::STEP);
        b.key(a, 110, k1, TimelineInterp::LINEAR);
        b.key(a, 120, k2, TimelineInterp::HERMITE);
        b.key(a, 130, k3, TimelineInterp::LINEAR);
        const uint32_t h = b.track(2, 1);
        const float z[1] = {0}, one[1] = {1};
        b.key(h, 0, z, TimelineInterp::HERMITE, nullptr, one);
        b.key(h, 1000000000ull, z, TimelineInterp::LINEAR);
        Timeline tl;
        expect(b.build(&tl) == TimelineBuilder::Result::OK, "interp build");
        TimelinePlayer p;
        p.setTimeline(&tl);
        p.play();
        float v[2] = {};
        expect(p.value(0, v) && near(v[0], 0) && near(v[1], 0), "첫 키 앞");
        p.seek(105, false);
        expect(p.value(0, v) && near(v[0], 0) && near(v[1], 0), "계단");
        p.seek(115, false);
        expect(p.value(0, v) && near(v[0], 15) && near(v[1], 10), "선형");
        p.seek(125, false);
        expect(p.value(0, v) && near(v[0], 25) && near(v[1], 5), "에르미트 기울기 0");
        p.seek(110, false);
        expect(p.value(0, v) && near(v[0], 10) && near(v[1], 20), "키 위");
        p.seek(500, false);
        expect(p.value(0, v) && near(v[0], 30) && near(v[1], 10), "마지막 키 뒤");
        p.seek(500000000ull, false);
        expect(p.value(1, v) && near(v[0], 0.125f), "에르미트 나가는 기울기(값/초)");
        expect(!p.value(2, v), "없는 slot");
    }

    // ---- 빌더 거절
    {
        Timeline out;
        { TimelineBuilder b(0, TimelineLoop::ONCE); expect(b.build(&out) == TimelineBuilder::Result::LENGTH, "LENGTH"); }
        { TimelineBuilder b(10, TimelineLoop::ONCE); b.event(11, 0); expect(b.build(&out) == TimelineBuilder::Result::TIME, "TIME 사건"); }
        { TimelineBuilder b(10, TimelineLoop::ONCE); b.clip(0, 11, 0); expect(b.build(&out) == TimelineBuilder::Result::TIME, "TIME 클립"); }
        { TimelineBuilder b(10, TimelineLoop::ONCE); b.clip(5, 5, 0); expect(b.build(&out) == TimelineBuilder::Result::CLIP_RANGE, "CLIP_RANGE"); }
        { TimelineBuilder b(10, TimelineLoop::ONCE); b.track(0, 5); expect(b.build(&out) == TimelineBuilder::Result::COMPONENTS, "COMPONENTS"); }
        { TimelineBuilder b(10, TimelineLoop::ONCE); const float x[1] = {0}; b.key(0, 0, x, TimelineInterp::STEP); expect(b.build(&out) == TimelineBuilder::Result::TRACK, "TRACK"); }
        {
            TimelineBuilder b(10, TimelineLoop::ONCE);
            const uint32_t t = b.track(0, 1);
            const float x[1] = {0};
            b.key(t, 5, x, TimelineInterp::STEP);
            b.key(t, 5, x, TimelineInterp::STEP);
            expect(b.build(&out) == TimelineBuilder::Result::KEY_ORDER, "KEY_ORDER");
        }
        { TimelineBuilder b(10, TimelineLoop::ONCE); b.track(0, 1); expect(b.build(&out) == TimelineBuilder::Result::NO_KEYS, "NO_KEYS"); }
        {
            TimelineBuilder b(10, TimelineLoop::ONCE);
            const uint32_t t = b.track(0, 1);
            const float x[1] = {0};
            b.key(t, 0, x, TimelineInterp(9));
            expect(b.build(&out) == TimelineBuilder::Result::INTERP, "INTERP");
        }
        { TimelineBuilder b(10, TimelineLoop(9)); expect(b.build(&out) == TimelineBuilder::Result::LOOP, "LOOP"); }
        { TimelineBuilder b(10, TimelineLoop::ONCE); b.event(1, 0); b.clip(0, 11, 0); b.event(2, 0); expect(b.build(&out) == TimelineBuilder::Result::TIME && out.length() == 0, "처음 잘못을 기억·out 그대로"); }
        // 깊이 한도: 깊이 16 인 것을 하위로 두면 거절.
        static Timeline chain[Timeline::MAX_DEPTH + 1];
        for (uint32_t d = 0; d <= Timeline::MAX_DEPTH; ++d) {
            TimelineBuilder b(10, TimelineLoop::ONCE);
            if (d > 0) { b.clip(0, 10, d, &chain[d - 1]); }
            expect(b.build(&chain[d]) == TimelineBuilder::Result::OK && chain[d].depth() == d, "chain");
        }
        TimelineBuilder b(10, TimelineLoop::ONCE);
        b.clip(0, 10, 0, &chain[Timeline::MAX_DEPTH]);
        expect(b.build(&out) == TimelineBuilder::Result::SUB, "SUB 깊이");
        TimelinePlayer p;
        p.setTimeline(&chain[Timeline::MAX_DEPTH]);
        p.play();
        expect(p.hits().size() == Timeline::MAX_DEPTH && p.hits().back().instance == Timeline::MAX_DEPTH - 1, "깊이 16 재생");
    }

    // ---- 같은 dt 열이면 같은 hits(왕복 안 반복 안 한 번, 속도 바꿈 섞음)
    {
        TimelineBuilder ib(7, TimelineLoop::ONCE);
        ib.event(0, 1);
        ib.event(7, 2);
        ib.clip(1, 6, 3);
        Timeline inner;
        expect(ib.build(&inner) == TimelineBuilder::Result::OK, "inner");
        TimelineBuilder mb(23, TimelineLoop::REPEAT);
        mb.event(4, 10);
        mb.clip(2, 20, 11, &inner);
        mb.clip(10, 23, 12);
        Timeline mid;
        expect(mb.build(&mid) == TimelineBuilder::Result::OK, "mid");
        TimelineBuilder ob(101, TimelineLoop::PINGPONG);
        ob.event(50, 20);
        ob.clip(5, 95, 21, &mid);
        ob.clip(0, 101, 22, &inner);
        Timeline outer;
        expect(ob.build(&outer) == TimelineBuilder::Result::OK, "outer");
        TimelinePlayer a, c;
        a.setTimeline(&outer);
        c.setTimeline(&outer);
        a.play();
        c.play();
        uint32_t seed = 12345;
        uint64_t hash = 1469598103934665603ull;
        bool equal = true;
        uint32_t enters = 0, exits = 0;
        for (int i = 0; i < 20000; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const uint64_t dt = (seed >> 8) % 40;
            if ((seed & 0xFF) == 7) {
                const int32_t sp = int32_t((seed >> 4) % 5) * (ONE / 2) - ONE;
                a.setSpeed(sp);
                c.setSpeed(sp);
            }
            a.update(dt);
            c.update(dt);
            if (a.hits().size() != c.hits().size() || a.time() != c.time()) { equal = false; }
            for (size_t j = 0; j < a.hits().size(); ++j) {
                const TimelineHit& x = a.hits()[j];
                const TimelineHit& y = c.hits()[j];
                if (j < c.hits().size() && (x.kind != y.kind || x.instance != y.instance || x.index != y.index || x.direction != y.direction)) { equal = false; }
                hash = (hash ^ (uint64_t(x.kind) | uint64_t(x.instance) << 8 | uint64_t(x.index) << 24 | uint64_t(uint8_t(x.direction)) << 40)) * 1099511628211ull;
                if (x.kind == TimelineHit::Kind::ENTER) { ++enters; }
                if (x.kind == TimelineHit::Kind::EXIT) { ++exits; }
            }
        }
        expect(equal, "같은 dt 열 같은 hits");
        // ENTER 와 EXIT 의 차는 지금 열린 클립 수(인스턴스마다 질의한 것과 같아야 함). 처음 play 의 ENTER 도 더함.
        uint32_t open = 0;
        for (uint32_t inst = 0; inst < outer.instanceCount(); ++inst) {
            const Timeline* d = outer.instance(inst);
            for (uint32_t ci = 0; ci < d->clips().size(); ++ci) { if (a.clipActive(inst, ci)) { ++open; } }
        }
        TimelinePlayer z;
        z.setTimeline(&outer);
        z.play();
        uint32_t startEnters = 0;
        for (const TimelineHit& x : z.hits()) { if (x.kind == TimelineHit::Kind::ENTER) { ++startEnters; } }
        expect(enters + startEnters - exits == open, "ENTER − EXIT = 열린 클립");
        // 정수 시간이라 플랫폼·빌드가 달라도 같은 값(MSVC release·asan·clang-cl 에서 잼).
        expect(hash == 0x963dd5224a668d60ull, "hits 해시 고정");
        std::printf("hits hash %016llx (enters %u exits %u open %u)\n", (unsigned long long)hash, enters, exits, open);
    }

    if (failures == 0) { std::printf("timeline: all passed\n"); }
    return failures == 0 ? 0 : 1;
}
