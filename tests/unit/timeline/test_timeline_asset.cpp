// 타임라인 JSON 애셋(spec-41 TL4, src/scene/yr_timeline_asset.cpp) 단위 시험. GPU·팩 없음 — 하위는 손으로 attachSubs 에 줍니다.
// 본 것: timelineId(FNV-1a, 알려진 충돌 쌍), 읽은 것이 코드 빌더로 지은 것과 같은 dt 열에서 같은 hits 해시·같은 값, ms → ns 반올림,
// 값 수 하나/배열·보간·기울기, findSlot(하위까지·없음), 의존 목록(나온 순서·겹치지 않음·TIMELINE), 다시 묶기(실패하면 빈 정의·빌더 결과 지움), 거절(각 Result·JSON 줄),
// AssetLoader 의 dependencies·decode 직접 호출(detail 값).
#include "../../../src/scene/yr_timeline_asset.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

static int failures = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { if (!(__VA_ARGS__)) { ++failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static const uint64_t MS = 1000000ull;

static_assert(timelineId("") == 2166136261u, "FNV-1a 빈 글");
static_assert(timelineId("a") == 0xe40c292cu, "FNV-1a a");
static_assert(timelineId("costarring") == timelineId("liquid"), "알려진 FNV-1a 충돌 쌍");

static TimelineAsset::Result parse(const char* text, TimelineAsset* out, uint32_t* line = nullptr) {
    return TimelineAsset::parse(text, std::strlen(text), out, line);
}

/// dt 열로 재생하며 hits·값을 섞은 해시.
static uint64_t runHash(const Timeline& tl, uint32_t slotCount) {
    static const uint64_t DT[] = { 7 * MS, 13 * MS, 1 * MS, 40 * MS, 3 * MS, 90 * MS, 11 * MS, 250 * MS, 5 * MS, 17 * MS };
    TimelinePlayer p;
    p.setTimeline(&tl);
    p.play();
    uint64_t h = 1469598103934665603ull;
    for (int round = 0; round < 6; ++round) {
        for (uint64_t dt : DT) {
            p.update(dt);
            for (const TimelineHit& hit : p.hits()) {
                const uint64_t w = uint64_t(hit.kind) | (uint64_t(uint8_t(hit.direction)) << 8) | (uint64_t(hit.instance) << 16)
                                   | (uint64_t(hit.index) << 32) | (uint64_t(hit.id) << 40);
                h = (h ^ w) * 1099511628211ull;
            }
            for (uint32_t s = 0; s < slotCount; ++s) {
                float v[4] = {};
                const bool in = p.value(s, v);
                uint32_t bits[4];
                std::memcpy(bits, v, sizeof bits);
                h = (h ^ (in ? 1u : 0u) ^ (uint64_t(bits[0]) << 1) ^ (uint64_t(bits[1]) << 17) ^ (uint64_t(bits[2]) << 29) ^ (uint64_t(bits[3]) << 31))
                    * 1099511628211ull;
            }
            h = (h ^ p.time()) * 1099511628211ull;
        }
        p.setSpeed(round % 2 ? TimelinePlayer::SPEED_ONE : -TimelinePlayer::SPEED_ONE / 2);
    }
    return h;
}

static const char* SUB_JSON = R"({
  // 하위: 왕복, 사건 하나·트랙 하나(부모와 같은 이름 "alpha")
  "length_ms": 120, "loop": "pingpong",
  "events": [ { "name": "tick", "ms": 60 } ],
  "tracks": [ { "name": "alpha", "components": 2,
                "keys": [ { "ms": 0, "value": [0, 1], "interp": "step" }, { "ms": 100, "value": [2, 3] } ] } ]
})";

static const char* MAIN_JSON = R"({
  "length_ms": 1000, "loop": "repeat",
  "events": [ { "name": "hit", "ms": 0 }, { "name": "hit", "ms": 250.0000004 }, { "name": "door", "ms": 1000 } ],
  "clips": [ { "name": "door", "start_ms": 100, "end_ms": 400, "timeline": "t/sub" },
             { "name": "flash", "start_ms": 300, "end_ms": 300.5 },
             { "name": "again", "start_ms": 600, "end_ms": 900, "timeline": "t/sub" } ],
  "tracks": [ { "name": "alpha", "components": 1,
                "keys": [ { "ms": 0, "value": 0, "interp": "hermite", "out": 2 },
                          { "ms": 500, "value": [1], "in": [0], "interp": "linear" },
                          { "ms": 1000, "value": 0.25 } ] },
              { "name": "color", "components": 4,
                "keys": [ { "ms": 10, "value": [1, 0, 0, 1], "interp": "hermite", "in": [0, 0, 0, 0], "out": [1, 2, 3, 4] },
                          { "ms": 990, "value": [0, 0, 1, 1] } ] } ]
})";

static void testEquivalent() {
    TimelineAsset sub;
    CHECK(parse(SUB_JSON, &sub) == TimelineAsset::Result::OK);
    CHECK(sub.subCount() == 0 && sub.timeline().length() == 0);   // 묶기 전
    CHECK(sub.attachSubs(nullptr, 0) == TimelineAsset::Result::OK);
    TimelineAsset a;
    CHECK(parse(MAIN_JSON, &a) == TimelineAsset::Result::OK);
    CHECK(a.subCount() == 1 && StringView(a.subPath(0)) == StringView("t/sub"));   // 두 클립이 같은 경로 — 하나
    Array<AssetId> deps;
    a.dependencies(&deps);
    CHECK(deps.size() == 1 && deps[0].type == AssetType::TIMELINE);
    const Timeline* subs[1] = { &sub.timeline() };
    CHECK(a.attachSubs(subs, 1) == TimelineAsset::Result::OK);
    const Timeline& t = a.timeline();
    CHECK(t.length() == 1000 * MS && t.loop() == TimelineLoop::REPEAT);
    CHECK(t.events().size() == 3 && t.events()[1].timeNs == 250 * MS && t.events()[1].id == timelineId("hit"));   // 0.0000004 ms 는 0 ns
    CHECK(t.clips()[1].endNs == 300 * MS + 500000);
    CHECK(t.instanceCount() == 3 && t.slotCount() == 4);

    // 같은 것을 코드 빌더로
    TimelineBuilder sb(120 * MS, TimelineLoop::PINGPONG);
    sb.event(60 * MS, timelineId("tick"));
    const uint32_t st = sb.track(timelineId("alpha"), 2);
    const float s0[2] = {0, 1}, s1[2] = {2, 3};
    sb.key(st, 0, s0, TimelineInterp::STEP);
    sb.key(st, 100 * MS, s1, TimelineInterp::LINEAR);
    Timeline subB;
    CHECK(sb.build(&subB) == TimelineBuilder::Result::OK);
    TimelineBuilder b(1000 * MS, TimelineLoop::REPEAT);
    b.event(0, timelineId("hit"));
    b.event(250 * MS, timelineId("hit"));
    b.event(1000 * MS, timelineId("door"));
    b.clip(100 * MS, 400 * MS, timelineId("door"), &subB);
    b.clip(300 * MS, 300 * MS + 500000, timelineId("flash"));
    b.clip(600 * MS, 900 * MS, timelineId("again"), &subB);
    const uint32_t ta = b.track(timelineId("alpha"), 1);
    const float z[1] = {0}, o[1] = {1}, q[1] = {0.25f}, two[1] = {2}, zero[1] = {0};
    b.key(ta, 0, z, TimelineInterp::HERMITE, nullptr, two);
    b.key(ta, 500 * MS, o, TimelineInterp::LINEAR, zero, nullptr);
    b.key(ta, 1000 * MS, q, TimelineInterp::LINEAR);
    const uint32_t tc = b.track(timelineId("color"), 4);
    const float c0[4] = {1, 0, 0, 1}, c1[4] = {0, 0, 1, 1}, out4[4] = {1, 2, 3, 4};
    b.key(tc, 10 * MS, c0, TimelineInterp::HERMITE, nullptr, out4);
    b.key(tc, 990 * MS, c1, TimelineInterp::LINEAR);
    Timeline tb;
    CHECK(b.build(&tb) == TimelineBuilder::Result::OK);
    const uint64_t ha = runHash(t, 4), hb = runHash(tb, 4);
    CHECK(ha == hb);
    std::printf("asset hits hash %016llx\n", static_cast<unsigned long long>(ha));

    // findSlot: 자기 트랙 먼저, 하위 것은 그 뒤
    CHECK(t.findSlot(timelineId("alpha")) == 0 && t.findSlot(timelineId("color")) == 1 && t.findSlot(timelineId("tick")) == Timeline::NONE);
    CHECK(sub.timeline().findSlot(timelineId("alpha")) == 0);
    CHECK(t.slotTrack(2)->id == timelineId("alpha") && t.slotTrack(2)->components == 2);

    // 다시 묶기: 다시 지음(같은 결과)
    CHECK(a.attachSubs(subs, 1) == TimelineAsset::Result::OK && runHash(a.timeline(), 4) == ha);
}

static void testRejects() {
    using R = TimelineAsset::Result;
    TimelineAsset a;
    uint32_t line = 99;
    CHECK(parse("{\n  \"length_ms\": 10,\n  oops\n}", &a, &line) == R::JSON && line == 3);
    line = 99;
    CHECK(parse("[]", &a, &line) == R::NOT_OBJECT && line == 0);
    CHECK(parse(R"({"length_ms": 10, "extra": 1})", &a) == R::NOT_OBJECT);
    CHECK(parse(R"({})", &a) == R::LENGTH);
    CHECK(parse(R"({"length_ms": 0})", &a) == R::LENGTH);
    CHECK(parse(R"({"length_ms": 0.0000001})", &a) == R::LENGTH);   // 0 ns 로 반올림
    CHECK(parse(R"({"length_ms": -5})", &a) == R::LENGTH);
    CHECK(parse(R"({"length_ms": 2e9})", &a) == R::LENGTH);
    CHECK(parse(R"({"length_ms": "10"})", &a) == R::LENGTH);
    CHECK(parse(R"({"length_ms": 1e9})", &a) == R::OK);
    CHECK(parse(R"({"length_ms": 10, "loop": "forever"})", &a) == R::LOOP);
    CHECK(parse(R"({"length_ms": 10, "loop": 1})", &a) == R::LOOP);
    CHECK(parse(R"({"length_ms": 10, "loop": "pingpong"})", &a) == R::OK);
    CHECK(parse(R"({"length_ms": 10, "events": {}})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [1]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [{"ms": 1}]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "", "ms": 1}]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": 3, "ms": 1}]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "e"}]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "e", "ms": -1}]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "e", "ms": 1, "x": 0}]})", &a) == R::BAD_EVENT);
    CHECK(parse(R"({"length_ms": 10, "clips": 1})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "start_ms": 1}]})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "end_ms": 1}]})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"start_ms": 1, "end_ms": 2}]})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "start_ms": 1, "end_ms": 2, "timeline": ""}]})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "start_ms": 1, "end_ms": 2, "timeline": 5}]})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "start_ms": 1, "end_ms": 2, "y": 5}]})", &a) == R::BAD_CLIP);
    CHECK(parse(R"({"length_ms": 10, "tracks": 1})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"components": 1, "keys": []}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 0, "keys": []}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 5, "keys": []}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1.5, "keys": []}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "keys": []}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [], "z": 0}]})", &a) == R::BAD_TRACK);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 4, "keys": []}]})", &a) == R::OK);   // 키 없음은 빌더가 봄
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [1]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"value": 1}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"ms": 0}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": 1}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": [1]}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": [1, "x"]}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": [1, 2, 3]}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"ms": 0, "value": 1e39}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": [1, 1e39]}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"ms": 0, "value": 1, "interp": "cubic"}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"ms": 0, "value": 1, "interp": 2}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": [1, 2], "in": [1]}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 2, "keys": [{"ms": 0, "value": [1, 2], "out": [1]}]}]})", &a) == R::BAD_KEY);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"ms": 0, "value": 1, "w": 0}]}]})", &a) == R::BAD_KEY);
    // 이름: 사건·클립·트랙이 같은 이름을 써도 되고, 다른 이름이 같은 id 면 거절(어느 종류끼리든)
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "x", "ms": 1}], "clips": [{"name": "x", "start_ms": 1, "end_ms": 2}],
                    "tracks": [{"name": "x", "components": 1, "keys": [{"ms": 0, "value": 0}]}]})", &a) == R::OK);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "costarring", "ms": 1}, {"name": "liquid", "ms": 2}]})", &a) == R::NAME_COLLISION);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "declinate", "ms": 1}],
                    "tracks": [{"name": "macallums", "components": 1, "keys": [{"ms": 0, "value": 0}]}]})", &a) == R::NAME_COLLISION);
    CHECK(a.timeline().length() == 0 && a.subCount() == 0);   // 실패하면 비움

    // 묶기
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "start_ms": 1, "end_ms": 2, "timeline": "s"}]})", &a) == R::OK);
    CHECK(a.attachSubs(nullptr, 0) == R::SUB);
    const Timeline* none[1] = { nullptr };
    CHECK(a.attachSubs(none, 1) == R::SUB);
    Timeline empty;
    const Timeline* emptySub[1] = { &empty };
    CHECK(a.attachSubs(emptySub, 1) == R::BUILD && a.builderResult() == TimelineBuilder::Result::SUB);
    // 같은 애셋을 다시 묶다 실패하면 정의는 비고 빌더 결과는 지워짐
    TimelineBuilder okb(5 * MS, TimelineLoop::ONCE);
    Timeline okSub;
    CHECK(okb.build(&okSub) == TimelineBuilder::Result::OK);
    const Timeline* okSubs[1] = { &okSub };
    CHECK(a.attachSubs(okSubs, 1) == R::OK && a.timeline().length() == 10 * MS && a.timeline().instanceCount() == 2);
    CHECK(a.attachSubs(emptySub, 1) == R::BUILD);
    CHECK(a.attachSubs(nullptr, 0) == R::SUB && a.builderResult() == TimelineBuilder::Result::OK);
    CHECK(a.attachSubs(okSubs, 1) == R::OK);
    CHECK(a.attachSubs(none, 1) == R::SUB && a.timeline().length() == 0);
    // ms → ns 는 반올림(0.6 ns → 1)
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "e", "ms": 0.0000006}]})", &a) == R::OK && a.attachSubs(nullptr, 0) == R::OK
          && a.timeline().events()[0].timeNs == 1);
    CHECK(parse(R"({"length_ms": 10, "events": [{"name": "e", "ms": 11}]})", &a) == R::OK);
    CHECK(a.attachSubs(nullptr, 0) == R::BUILD && a.builderResult() == TimelineBuilder::Result::TIME && a.timeline().length() == 0);
    CHECK(parse(R"({"length_ms": 10, "clips": [{"name": "c", "start_ms": 2, "end_ms": 2}]})", &a) == R::OK);
    CHECK(a.attachSubs(nullptr, 0) == R::BUILD && a.builderResult() == TimelineBuilder::Result::CLIP_RANGE);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": [{"ms": 5, "value": 0}, {"ms": 5, "value": 1}]}]})", &a) == R::OK);
    CHECK(a.attachSubs(nullptr, 0) == R::BUILD && a.builderResult() == TimelineBuilder::Result::KEY_ORDER);
    CHECK(parse(R"({"length_ms": 10, "tracks": [{"name": "t", "components": 1, "keys": []}]})", &a) == R::OK);
    CHECK(a.attachSubs(nullptr, 0) == R::BUILD && a.builderResult() == TimelineBuilder::Result::NO_KEYS);
    // 실패 뒤 다시 성공하면 builderResult 는 OK
    CHECK(parse(R"({"length_ms": 10})", &a) == R::OK && a.attachSubs(nullptr, 0) == R::OK && a.builderResult() == TimelineBuilder::Result::OK
          && a.timeline().length() == 10 * MS && a.timeline().loop() == TimelineLoop::ONCE);
}

static void testLoader() {
    const char* json = R"({"length_ms": 5, "clips": [{"name": "a", "start_ms": 0, "end_ms": 1, "timeline": "p/one"},
                                                     {"name": "b", "start_ms": 1, "end_ms": 2, "timeline": "p/two"},
                                                     {"name": "c", "start_ms": 2, "end_ms": 3, "timeline": "p/one"}]})";
    Array<uint8_t> bytes;
    for (size_t i = 0; json[i]; ++i) { bytes.pushBack(uint8_t(json[i])); }
    Array<AssetId> deps;
    uint32_t detail = 77;
    CHECK(AssetLoader<TimelineAsset>::dependencies(bytes, &deps, &detail) && detail == 0);
    CHECK(deps.size() == 2 && StringView(deps[0].path) == StringView("p/one") && StringView(deps[1].path) == StringView("p/two"));
    TimelineAsset staged;
    CHECK(AssetLoader<TimelineAsset>::decode(static_cast<Array<uint8_t>&&>(bytes), &staged, &detail) && detail == 0 && staged.subCount() == 2);

    const char* bad = "{\n\n \"length_ms\": }";
    Array<uint8_t> badBytes;
    for (size_t i = 0; bad[i]; ++i) { badBytes.pushBack(uint8_t(bad[i])); }
    Array<AssetId> none;
    CHECK(!AssetLoader<TimelineAsset>::dependencies(badBytes, &none, &detail) && detail == (uint32_t(TimelineAsset::Result::JSON) | (3u << 8)));
    TimelineAsset s2;
    CHECK(!AssetLoader<TimelineAsset>::decode(static_cast<Array<uint8_t>&&>(badBytes), &s2, &detail) && (detail & 0xff) == uint32_t(TimelineAsset::Result::JSON));
}

int main() {
    testEquivalent();
    testRejects();
    testLoader();
    if (failures == 0) { std::printf("timeline asset: all passed\n"); }
    return failures == 0 ? 0 : 1;
}
