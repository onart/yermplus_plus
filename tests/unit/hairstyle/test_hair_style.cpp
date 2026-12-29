// 머리 스타일 애셋(spec-33 H3g, src/physvis/yr_hair_style_asset.cpp) 단위 시험. GPU·팩 없음.
// 본 것: 모든 칸을 바꾼 값의 쓰기 → 읽기 → 쓰기가 같은 글, 읽은 값으로 기른 머리가 바이트까지 같음, 빈 객체 = 기본값, 짧은 글이 안 되는 float,
// 거절(각 Result·JSON 줄, 실패하면 기본값), 로더 decode(기르기까지, 세부 값).
#include "../../../src/physvis/yr_hair_style_asset.h"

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
    a.grow.guideDensity = 200; a.grow.length = 3.0f + third; a.grow.frontLength = 1.3f; a.grow.gravity = -2.0f; a.grow.lift = 0.5f; a.grow.volume = 0.25f;
    a.scatter.strandDensity = 2000; a.scatter.clumpDensity = 150; a.scatter.seed = 0xFFFFFFFFFFFFFFFFull;
    a.shape.clump = 0.5f; a.shape.clumpPower = 0.9f; a.shape.splay = 1.0f; a.shape.clumpLengthVary = 0.1f; a.shape.strandLengthVary = 0.2f;
    a.shape.strandWidth = 0.01f * third; a.shape.merge = 0.4f; a.shape.mergeLow = 1.0f; a.shape.mergeHigh = 3.0f; a.shape.mergeWidth = 1.2f;
    a.motion.drag = 5.0f; a.motion.hold = 300.0f; a.motion.bend = 50.0f; a.motion.follow = 0.8f; a.motion.inertia = 0.7f;
    a.view.hairColor = vec3(0.1f, third, 0.9f); a.view.bandColor = vec3(0.8f, 0.1f, 0.2f); a.view.clumpTone = 0.1f; a.view.strandTone = 0.2f;
    a.view.gloss = 0.6f; a.view.glossPower = 20.0f; a.view.clumpRound = 0.5f; a.view.rootOrder = 0.05f;
    a.view.toon.enabled = true; a.view.toon.shadow = vec3(0.2f, third, 0.1f); a.view.toon.gloss = vec3(1.0f, 0.9f, 0.8f);
    a.view.toon.shadowEdge = 0.3f; a.view.toon.lightEdge = 0.7f; a.view.toon.glossEdge = 0.95f; a.view.toon.softness = 0.05f;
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
    CHECK(b.motion.drag == 5.0f && b.motion.hold == 300.0f && b.motion.bend == 50.0f && b.motion.follow == 0.8f && b.motion.inertia == 0.7f);
    CHECK(b.view.hairColor.y == a.view.hairColor.y && b.view.bandColor.x == 0.8f && b.view.glossPower == 20.0f && b.view.rootOrder == 0.05f);
    CHECK(b.view.clumpTone == 0.1f && b.view.strandTone == 0.2f && b.view.gloss == 0.6f && b.view.clumpRound == 0.5f);
    CHECK(b.view.toon.enabled && b.view.toon.shadow.y == a.view.toon.shadow.y && b.view.toon.gloss.x == 1.0f && b.view.toon.light.x == -1.0f);
    CHECK(b.view.toon.shadowEdge == 0.3f && b.view.toon.lightEdge == 0.7f && b.view.toon.glossEdge == 0.95f && b.view.toon.softness == 0.05f);
    CHECK(b.view.outlineColor.z == a.view.outlineColor.z && b.view.outlineWidth == 2.5f && b.view.outlineDepth == 0.1f);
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
    CHECK(a.grow.length == 1.0f && a.grow.frontLength == HairGrowOptions().frontLength && a.groom.ties.empty());
}

static void testRejects() {
    static const struct { const char* text; Result result; } CASES[] = {
        { "[]", Result::NOT_OBJECT },
        { "{ \"grwo\": {} }", Result::NOT_OBJECT },
        { "{ \"grow\": 3 }", Result::NOT_OBJECT },
        { "{ \"grow\": { \"lenght\": 3 } }", Result::NOT_OBJECT },
        { "{ \"ties\": [ 3 ] }", Result::NOT_OBJECT },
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
    testRejects();
    testLoader();
    if (failures == 0) { std::printf("hairstyle: all passed\n"); }
    return failures == 0 ? 0 : 1;
}
