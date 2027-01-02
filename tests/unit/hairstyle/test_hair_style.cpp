// 머리 스타일 애셋(spec-33 H3g, src/physvis/yr_hair_style_asset.cpp) 단위 시험. GPU·팩 없음.
// 본 것: 모든 칸을 바꾼 값의 쓰기 → 읽기 → 쓰기가 같은 글, 읽은 값으로 기른 머리가 바이트까지 같음, 빈 객체 = 기본값, 짧은 글이 안 되는 float,
// 다발 하나의 길이(그 다발만), 거절(각 Result·JSON 줄, 실패하면 기본값), 로더 decode(기르기까지, 세부 값),
// 뺀 빌드의 NOT_BUILT(YR_HAIR 없이 지은 판).
#include "../../../src/physvis/yr_hair_style_asset.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

static int failures = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { if (!(__VA_ARGS__)) { ++failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

using Result = HairStyleAsset::Result;

static Result parse(const char* text, HairStyleAsset* out, uint32_t* line = nullptr) {
    return HairStyleAsset::parse(text, std::strlen(text), out, line);
}

#if !defined(YR_HAIR)

int main() {
    HairStyleAsset a;
    uint32_t line = 9;
    CHECK(parse("{}", &a, &line) == Result::NOT_BUILT && line == 0);
    CHECK(!a.build() && a.write().empty());
    Array<uint8_t> bytes;
    bytes.pushBack('{');
    bytes.pushBack('}');
    uint32_t detail = 0;
    CHECK(!AssetLoader<HairStyleAsset>::decode(std::move(bytes), &a, &detail) && detail == uint32_t(Result::NOT_BUILT));
    if (failures == 0) { std::printf("hairstyle (not built): all passed\n"); }
    return failures == 0 ? 0 : 1;
}

#else

/// 모든 칸이 기본값과 다름. 1/3 꼴은 아홉 자리가 있어야 되돌아오는 값.
static HairStyleAsset changed() {
    HairStyleAsset a;
    const float third = 1.0f / 3.0f;
    a.groom.headRadii = vec3(0.9f, 1.1f, 1.0f + third);
    for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { a.groom.hairline[i] = -0.4f + 0.1f * float(i) * third * 3.1f; }
    a.groom.part = -0.17f;
    a.groom.bangs.start = 0.45f; a.groom.bangs.width = 0.6f; a.groom.bangs.length = 0.9f; a.groom.bangs.sweep = 0.3f;
    a.groom.bangs.guideDetail = 2.5f; a.groom.bangs.clumpDetail = 5.0f;
    HairTie t;
    t.region[0] = vec4(0.0f, 0.0f, -1.0f, -0.62f); t.region[1] = vec4(1.0f, 0.0f, 0.0f, -1e-6f);
    t.position = vec3(0.98f, third, -0.45f); t.axis = vec3(1.0f, 0.2f, -0.25f); t.radius = 0.14f; t.spread = 1.1f;
    a.groom.ties.pushBack(t);
    t.region[1].x = -1.0f; t.position.x = -0.98f; t.axis.x = -1.0f;
    a.groom.ties.pushBack(t);
    HairCut c;
    c.direction = vec3(0.6f, 0.0f, -0.8f); c.length = 0.3f + third;
    a.groom.cuts.pushBack(c);
    c.direction = vec3(-0.6f, 0.0f, -0.8f); c.length = 1.7f;
    a.groom.cuts.pushBack(c);
    HairPlant p;
    p.direction = vec3(0.0f, 0.8f, -0.6f); p.radius = 0.1f + third; p.strands = 77; p.form = HairPlant::Form::ROUND; p.length = 1.0f + third; p.comb = vec3(0.5f, third, -0.1f);
    a.groom.plants.pushBack(p);
    a.grow.guideDensity = 200; a.grow.length = 3.0f + third; a.grow.frontLength = 1.3f; a.grow.gravity = -2.0f; a.grow.lift = 0.5f; a.grow.volume = 0.25f;
    a.scatter.strandDensity = 2000; a.scatter.clumpDensity = 150; a.scatter.seed = 0xFFFFFFFFFFFFFFFFull;
    a.shape.clump = 0.5f; a.shape.clumpPower = 0.9f; a.shape.splay = 1.0f; a.shape.clumpLengthVary = 0.1f; a.shape.strandLengthVary = 0.2f;
    a.shape.strandWidth = 0.01f * third; a.shape.merge = 0.4f; a.shape.mergeLow = 1.0f; a.shape.mergeHigh = 3.0f; a.shape.mergeWidth = 1.2f;
    a.motion.drag = 5.0f; a.motion.hold = 300.0f; a.motion.bend = 50.0f; a.motion.follow = 0.8f; a.motion.inertia = 0.7f;
    a.view.hairColor = vec3(0.1f, third, 0.9f); a.view.bandColor = vec3(0.8f, 0.1f, 0.2f); a.view.clumpTone = 0.1f; a.view.strandTone = 0.2f;
    a.view.gloss = 0.6f; a.view.glossPower = 20.0f; a.view.clumpRound = 0.5f; a.view.rootOrder = 0.05f;
    a.view.toon.enabled = true; a.view.toon.shadow = vec3(0.2f, third, 0.1f); a.view.toon.gloss = vec3(1.0f, 0.9f, 0.8f);
    a.view.toon.shadowEdge = 0.3f; a.view.toon.lightEdge = 0.7f; a.view.toon.glossEdge = 0.95f; a.view.toon.softness = 0.05f;
    a.view.form = HairForm::LOCKS;
    a.view.paint.enabled = true; a.view.paint.bristle = 0.4f; a.view.paint.variety = 1.6f; a.view.paint.dry = 0.0f;
    a.view.outlineColor = vec3(0.1f, 0.0f, third); a.view.outlineWidth = 2.5f; a.view.outlineDepth = 0.1f;
    return a;
}

template<class T> static bool sameBytes(const Array<T>& a, const Array<T>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0;
}

static void testRoundTrip() {
    HairStyleAsset a = changed(), b;
    const String text = a.write();
    uint32_t line = 7;
    CHECK(HairStyleAsset::parse(text.data(), text.size(), &b, &line) == Result::OK);
    CHECK(line == 0);
    CHECK(b.write().view() == text.view());
    // 글만 같은 것이 아니라 값도(쓰기가 빠뜨린 칸은 글로는 안 보임).
    CHECK(b.shape == a.shape);
    CHECK(b.scatter.seed == a.scatter.seed && b.scatter.strandDensity == 2000 && b.grow.guideDensity == 200);
    CHECK(b.groom.ties.size() == 2 && b.groom.ties[1].region[1].w == -1e-6f && b.groom.ties[0].position.y == a.groom.ties[0].position.y);
    CHECK(b.groom.cuts.size() == 2 && b.groom.cuts[0].length == a.groom.cuts[0].length && b.groom.cuts[1].direction.x == -0.6f);
    CHECK(!b.groom.planted && b.groom.plants.size() == 1 && b.groom.plants[0].direction.z == -0.6f && b.groom.plants[0].radius == a.groom.plants[0].radius);
    CHECK(b.groom.plants[0].strands == 77 && b.groom.plants[0].length == a.groom.plants[0].length && b.groom.plants[0].form == HairPlant::Form::ROUND);
    CHECK((b.groom.plants[0].comb - a.groom.plants[0].comb).length() == 0.0f);
    CHECK(b.motion.drag == 5.0f && b.motion.hold == 300.0f && b.motion.bend == 50.0f && b.motion.follow == 0.8f && b.motion.inertia == 0.7f);
    CHECK(b.view.hairColor.y == a.view.hairColor.y && b.view.bandColor.x == 0.8f && b.view.glossPower == 20.0f && b.view.rootOrder == 0.05f);
    CHECK(b.view.clumpTone == 0.1f && b.view.strandTone == 0.2f && b.view.gloss == 0.6f && b.view.clumpRound == 0.5f);
    CHECK(b.view.toon.enabled && b.view.toon.shadow.y == a.view.toon.shadow.y && b.view.toon.gloss.x == 1.0f && b.view.toon.light.x == -1.0f);
    CHECK(b.view.toon.shadowEdge == 0.3f && b.view.toon.lightEdge == 0.7f && b.view.toon.glossEdge == 0.95f && b.view.toon.softness == 0.05f);
    CHECK(b.view.outlineColor.z == a.view.outlineColor.z && b.view.outlineWidth == 2.5f && b.view.outlineDepth == 0.1f);
    CHECK(b.view.form == HairForm::LOCKS && b.view.paint.enabled && b.view.paint.bristle == 0.4f && b.view.paint.variety == 1.6f && b.view.paint.dry == 0.0f);
    CHECK(a.build() && b.build());
    CHECK(a.groom.strands().size() > 500);
    CHECK(sameBytes(a.groom.guides(), b.groom.guides()));
    CHECK(sameBytes(a.groom.strands(), b.groom.strands()));
    CHECK(sameBytes(a.groom.clumps(), b.groom.clumps()));
}

static void testDefaults() {
    HairStyleAsset a;
    const String fresh = HairStyleAsset().write();
    CHECK(parse("{}", &a) == Result::OK);
    CHECK(a.write().view() == fresh.view());
    // 일부만 적으면 나머지는 기본값. 주석 됨.
    CHECK(parse("{ // 짧은 머리\n \"grow\": { \"length\": 1 } }", &a) == Result::OK);
    // 꼴과 그림체가 없던 때의 파일은 가닥, 꼴의 이름은 셋.
    CHECK(a.view.form == HairForm::STRANDS && !a.view.paint.enabled);
    static const char* const FORMS[] = { "strands", "clumps", "locks" };
    for (uint32_t i = 0; i < HAIR_FORM_COUNT; ++i) {
        HairStyleAsset f;
        const String text = String("{ \"look\": { \"form\": \"") + FORMS[i] + "\" } }";
        CHECK(parse(text.cStr(), &f) == Result::OK && f.view.form == HairForm(i));
    }
    CHECK(a.grow.length == 1.0f && a.grow.frontLength == HairGrowOptions().frontLength && a.groom.ties.empty());
}

/// 다발 하나의 길이: 그 다발만 바뀌고, 늘리면 기준 가닥이 길어지되 이웃 다발의 길이는 그대로.
static void testCuts() {
    constexpr uint32_t OWN = 40;
    HairStyleAsset plain;
    CHECK(plain.build());
    const Array<HairClump>& before = plain.groom.clumpPlaces();
    CHECK(before.size() == plain.groom.clumps().size() && before.size() > OWN);
    for (const HairClump& p : before) { CHECK(p.length == 1.0f && p.end == float(HairGuide::SEGMENTS)); }
    for (const HairRoot& r : plain.groom.strands()) { CHECK(r.count >> 8 == 65535); }
    for (const float length : { 0.5f, 2.0f }) {
        HairStyleAsset a;
        HairCut c;
        c.direction = before[OWN].direction;
        c.length = length;
        a.groom.cuts.pushBack(c);
        CHECK(a.build());
        const Array<HairClump>& after = a.groom.clumpPlaces();
        CHECK(after.size() == before.size());
        CHECK(sameBytes(a.groom.guides(), plain.groom.guides()) == (length <= 1.0f));
        for (uint32_t i = 0; i < uint32_t(after.size()); ++i) {
            CHECK(after[i].length == (i == OWN ? length : 1.0f));
            // 섞은 곡선에서 end 까지의 길이가 원래 길이의 몇 배인가.
            float natural = 0.0f, grown = 0.0f;
            const HairRoot& r = a.groom.clumps()[i];
            for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) {
                natural += float(r.weight[k]) * plain.groom.guides()[r.guide[k]].length;
                grown += float(r.weight[k]) * a.groom.guides()[r.guide[k]].length;
            }
            const float got = after[i].end / float(HairGuide::SEGMENTS) * grown / natural;
            CHECK(got > after[i].length - 0.01f && got < after[i].length + 0.01f);
        }
    }
}

/// 심은 머리: 빈 두피, 심은 것만 남, 옆에 더 심거나 차례를 바꿔도 그 다발은 바이트까지 그대로, 두피 밖은 나지 않음.
static void testPlants() {
    HairStyleAsset bare;
    CHECK(parse("{ \"scatter\": { \"planted\": true } }", &bare) == Result::OK);
    CHECK(bare.build() && bare.groom.strands().empty() && bare.groom.clumps().empty() && bare.groom.clumpPlaces().empty() && !bare.groom.guides().empty());
    HairPlant p, q, off;
    p.direction = vec3(0.0f, 0.8f, -0.6f);
    q.direction = vec3(0.6f, 0.8f, 0.0f); q.length = 0.5f; q.strands = 20;
    off.direction = vec3(0.0f, -1.0f, 0.0f);
    HairStyleAsset one, more;
    one.groom.planted = more.groom.planted = true;
    one.groom.plants.pushBack(p);
    more.groom.plants.pushBack(q); more.groom.plants.pushBack(off); more.groom.plants.pushBack(p);
    CHECK(one.build() && more.build());
    CHECK(one.groom.clumps().size() == 1 && one.groom.strands().size() == p.strands && one.groom.clumps()[0].count == p.strands);
    CHECK(more.groom.clumps().size() == 2 && more.groom.strands().size() == p.strands + q.strands);
    if (one.groom.strands().size() != p.strands || more.groom.strands().size() != p.strands + q.strands) { return; }
    for (uint32_t i = 0; i < p.strands; ++i) {
        HairRoot a = one.groom.strands()[i], b = more.groom.strands()[q.strands + i];
        CHECK(a.first == 0 && b.first == 1);
        b.first = 0;
        CHECK(std::memcmp(&a, &b, sizeof(HairRoot)) == 0);
        const vec3 R = one.groom.headRadii;
        CHECK(vec3(a.x / R.x, a.y / R.y, a.z / R.z).normal().dot(p.direction) > std::cos(p.radius * 1.2f));
    }
    // 단면은 다발의 값만 바꿈 — 가닥의 뿌리는 그대로.
    HairStyleAsset round;
    round.groom.planted = true;
    p.form = HairPlant::Form::ROUND;
    round.groom.plants.pushBack(p);
    CHECK(round.build() && sameBytes(round.groom.strands(), one.groom.strands()) && round.groom.clumpPlaces()[0].form == HairPlant::Form::ROUND);
    CHECK((round.groom.clumps()[0].count & 0xFFFF) == p.strands && round.groom.clumps()[0].count >> 16 == uint32_t(p.radius * 254.0f) + 1);
    CHECK(more.groom.clumpPlaces()[0].length == 0.5f && more.groom.clumpPlaces()[1].end == float(HairGuide::SEGMENTS));
}

/// 빗은 다발: 자기 기준 가닥 하나로 빗은 쪽을 따라가고, 옆 다발과 가닥의 뿌리는 그대로.
static void testComb() {
    HairPlant p, q;
    p.direction = vec3(0.0f, 0.6f, -0.8f);
    q.direction = vec3(0.6f, 0.8f, 0.0f);
    HairStyleAsset plain, combed;
    plain.groom.planted = combed.groom.planted = true;
    plain.groom.bangs.enabled = combed.groom.bangs.enabled = false;
    plain.groom.plants.pushBack(q); plain.groom.plants.pushBack(p);
    p.comb = vec3(0.7f, 0.0f, 0.0f);
    combed.groom.plants.pushBack(q); combed.groom.plants.pushBack(p);
    CHECK(plain.build() && combed.build());
    const uint32_t own = uint32_t(plain.groom.guides().size());
    CHECK(combed.groom.guides().size() == own + 1 && combed.groom.clumps().size() == 2);
    if (combed.groom.guides().size() != own + 1 || combed.groom.strands().size() != plain.groom.strands().size()) { CHECK(false); return; }
    const Array<HairRoot>& before = plain.groom.strands();
    const Array<HairRoot>& after = combed.groom.strands();
    for (uint32_t i = 0; i < uint32_t(after.size()); ++i) {
        CHECK(after[i].x == before[i].x && after[i].y == before[i].y && after[i].z == before[i].z && after[i].first == before[i].first);
        if (after[i].first == 0) { CHECK(std::memcmp(&after[i], &before[i], sizeof(HairRoot)) == 0); }
        else { CHECK(after[i].guide[0] == own && after[i].weight[0] == 65535 && after[i].weight[1] == 0); }
    }
    // 빗은 거리의 절반까지는 처지지 않고 옆으로, 끝은 아래로.
    const HairGuide& g = combed.groom.guides()[own];
    CHECK(g.laid > 0 && g.hung > g.laid && g.hung < HairGuide::SEGMENTS);
    CHECK(g.points[g.laid].x > 0.3f && std::fabs(g.points[g.laid].y - g.points[0].y) < 0.1f);
    CHECK(g.points[HairGuide::SEGMENTS].y < g.points[0].y - 1.0f);
    for (uint32_t i = 0; i < own; ++i) { CHECK(combed.groom.guides()[i].laid == 0 && combed.groom.guides()[i].hung == 0); }
    // 아주 조금 빗은 것은 빗지 않은 것.
    combed.groom.plants[1].comb = vec3(HairPlant::FAINTEST * 0.5f, 0.0f, 0.0f);
    CHECK(combed.build() && combed.groom.guides().size() == own && sameBytes(combed.groom.strands(), plain.groom.strands()));
    // 묶이는 자리는 묶음으로.
    combed.groom.plants[1].comb = vec3(0.7f, 0.0f, 0.0f);
    HairTie t;
    t.region[0] = vec4(0.0f, 0.0f, -1.0f, 0.0f);
    combed.groom.ties.pushBack(t);
    CHECK(combed.build() && combed.groom.guides().size() == own);
}

/// 머릿속에 놓인 묶음은 묶음 굵기만큼 뜬 자리로, 밖에 놓은 것은 그대로.
static void testSunkTie() {
    HairStyleAsset a;
    HairTie sunk, out;
    sunk.region[1] = vec4(1.0f, 0.0f, 0.0f, 0.5f);
    sunk.position = vec3(0.59f, 0.47f, 0.0f);
    sunk.axis = vec3(1.0f, 0.0f, 0.0f);
    sunk.radius = 0.11f;
    out.region[1] = vec4(-1.0f, 0.0f, 0.0f, 0.5f);
    out.position = vec3(-0.98f, 0.35f, -0.45f);
    out.axis = vec3(-1.0f, 0.0f, 0.0f);
    HairTie middle = sunk;
    middle.region[1] = vec4(0.0f, 0.0f, -1.0f, 0.8f);
    middle.position = vec3(0.0f, 0.0f, 0.0f);
    a.groom.ties.pushBack(sunk);
    a.groom.ties.pushBack(out);
    a.groom.ties.pushBack(middle);
    CHECK(a.build());
    const vec3 raised = a.groom.ties[0].position, kept = a.groom.ties[1].position;
    CHECK(std::fabs(a.groom.headDepth(raised) - 1.12f) < 1e-3f && raised.normal().dot(sunk.position.normal()) > 0.9999f);
    CHECK(kept.x == out.position.x && kept.y == out.position.y && kept.z == out.position.z);
    CHECK(std::fabs(a.groom.headDepth(a.groom.ties[2].position) - 1.12f) < 1e-3f);
}

static void testRejects() {
    static const struct { const char* text; Result result; } CASES[] = {
        { "[]", Result::NOT_OBJECT },
        { "{ \"grwo\": {} }", Result::NOT_OBJECT },
        { "{ \"grow\": 3 }", Result::NOT_OBJECT },
        { "{ \"grow\": { \"lenght\": 3 } }", Result::NOT_OBJECT },
        { "{ \"ties\": [ 3 ] }", Result::NOT_OBJECT },
        { "{ \"cuts\": [ 3 ] }", Result::NOT_OBJECT },
        { "{ \"cuts\": [ { \"at\": [0, 0, 1], \"length\": 4 } ] }", Result::BAD_VALUE },
        { "{ \"cuts\": [ { \"at\": [0, 0, 0], \"length\": 1 } ] }", Result::BAD_VALUE },
        { "{ \"plants\": [ 3 ] }", Result::NOT_OBJECT },
        { "{ \"plants\": [ { \"radius\": 2 } ] }", Result::BAD_VALUE },
        { "{ \"plants\": [ { \"at\": [0, 0, 0] } ] }", Result::BAD_VALUE },
        { "{ \"plants\": [ { \"strands\": 0 } ] }", Result::BAD_VALUE },
        { "{ \"plants\": [ { \"form\": \"square\" } ] }", Result::BAD_VALUE },
        { "{ \"plants\": [ { \"form\": 1 } ] }", Result::BAD_VALUE },
        { "{ \"plants\": [ { \"comb\": [2.5, 2.5, 0] } ] }", Result::BAD_VALUE },
        { "{ \"ties\": [ { \"size\": 3 } ] }", Result::NOT_OBJECT },
        { "{ \"ties\": {} }", Result::BAD_VALUE },
        { "{ \"ties\": [ {}, {}, {}, {}, {}, {}, {}, {}, {} ] }", Result::BAD_VALUE },
        { "{ \"ties\": [ { \"axis\": [0, 0, 0] } ] }", Result::BAD_VALUE },
        { "{ \"ties\": [ { \"radius\": 0 } ] }", Result::BAD_VALUE },
        { "{ \"grow\": { \"length\": 0 } }", Result::BAD_VALUE },
        { "{ \"grow\": { \"length\": \"3\" } }", Result::BAD_VALUE },
        { "{ \"grow\": { \"length\": 1e60 } }", Result::BAD_VALUE },
        { "{ \"grow\": { \"guides\": 5 } }", Result::BAD_VALUE },
        { "{ \"grow\": { \"guides\": 100.5 } }", Result::BAD_VALUE },
        { "{ \"scatter\": { \"strands\": 100000000 } }", Result::BAD_VALUE },
        { "{ \"scatter\": { \"seed\": -1 } }", Result::BAD_VALUE },
        { "{ \"head\": { \"hairline\": [0, 0, 0] } }", Result::BAD_VALUE },
        { "{ \"bangs\": { \"enabled\": 1 } }", Result::BAD_VALUE },
        { "{ \"look\": { \"hairColor\": [0, 0, 2] } }", Result::BAD_VALUE },
        { "{ \"look\": { \"form\": \"braid\" } }", Result::BAD_VALUE },
        { "{ \"paint\": { \"dry\": -1 } }", Result::BAD_VALUE },
        { "{ \"paint\": { \"wet\": 1 } }", Result::NOT_OBJECT },
    };
    for (const auto& c : CASES) {
        HairStyleAsset a = changed();
        const Result r = parse(c.text, &a);
        if (r != c.result) { std::printf("  %s -> %u\n", c.text, unsigned(r)); }
        CHECK(r == c.result);
        CHECK(a.groom.ties.empty() && a.grow.length == HairGrowOptions().length);
    }
    HairStyleAsset a;
    uint32_t line = 0;
    CHECK(parse("{\n\n \"grow\": }", &a, &line) == Result::JSON);
    CHECK(line == 3);
}

static bool decode(const char* text, HairStyleAsset* out, uint32_t* detail) {
    Array<uint8_t> bytes;
    for (const char* p = text; *p; ++p) { bytes.pushBack(uint8_t(*p)); }
    return AssetLoader<HairStyleAsset>::decode(std::move(bytes), out, detail);
}

static void testLoader() {
    HairStyleAsset a;
    uint32_t detail = 99;
    CHECK(decode("{ \"scatter\": { \"strands\": 1000 } }", &a, &detail));
    CHECK(detail == 0);
    CHECK(!a.groom.guides().empty() && !a.groom.strands().empty() && !a.groom.clumps().empty());
    CHECK(!decode("{\n x }", &a, &detail));
    CHECK(detail == (uint32_t(Result::JSON) | (2u << 8)));
    CHECK(!decode("{ \"grow\": { \"length\": -1 } }", &a, &detail));
    CHECK(detail == uint32_t(Result::BAD_VALUE));
}

int main() {
    testRoundTrip();
    testDefaults();
    testCuts();
    testPlants();
    testComb();
    testSunkTie();
    testRejects();
    testLoader();
    if (failures == 0) { std::printf("hairstyle: all passed\n"); }
    return failures == 0 ? 0 : 1;
}

#endif // YR_HAIR
