// 스프라이트 시트·컷 애니메이션(spec-31 OS1c, src/scene/yr_sprite_sheet.cpp·yr_sprite_anim.cpp) 단위 시험. GPU 없음 — 텍스처는 가짜
// 포인터로 묶고(attachTexture 는 포인터를 들기만 함) 시트는 손으로 attachSheets 에 줍니다.
// 본 것: 시트 읽기·uv(뒤집힌 사각형)·pivot·텍스처 밖 거절, 애니 읽기·의존 목록(기본 시트 먼저, 겹치지 않음)·묶기(이름 → 번호),
// 거절(각 Result), 재생기(반복·한 번·왕복, 경계에서 정확히, 큰 dt 의 접은 바퀴, 들어간 컷·태그 순서, 속도·나머지, 멈춤, 다시 재생).
#include "../../../src/scene/yr_sprite_anim.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool same(const Array<uint32_t>& a, std::initializer_list<uint32_t> b) {
        if (a.size() != b.size()) { return false; }
        size_t i = 0;
        for (uint32_t v : b) { if (a[i++] != v) { return false; } }
        return true;
    }

    bool near(float a, float b) { return a - b < 1e-6f && b - a < 1e-6f; }

    const char* const SHEET_A = R"({ "texture": "t/a", "sprites": {
        "a0": { "rect": [0, 0, 8, 8], "origin": [4, 8] },
        "a1": { "rect": [16, 0, 8, 8], "origin": [4, 8] },
        "a2": { "rect": [24, 16, 32, 0] } } })";
    const char* const SHEET_B = R"({ "texture": "t/b", "sprites": { "b0": { "rect": [0, 0, 16, 16], "origin": [8, 8] } } })";
    const char* const ANIM = R"(// 주석 됨
    { "sheet": "s/a", "clips": [
        { "name": "walk", "cuts": [ { "sprite": "a0", "ms": 100 }, { "sprite": "a1", "ms": 100 }, { "sprite": "a2", "ms": 200 } ],
          "tags": [ { "name": "step", "cut": 1 }, { "name": "land", "cut": 2 }, { "name": "step2", "cut": 1 } ] },
        { "name": "pp", "loop": "pingpong", "cuts": [ { "sprite": "a0", "ms": 10 }, { "sprite": "b0", "ms": 20, "sheet": "s/b" }, { "sprite": "a2", "ms": 30 } ] },
        { "name": "once", "loop": "once", "cuts": [ { "sprite": "a2", "ms": 5 }, { "sprite": "b0", "ms": 5, "sheet": "s/b" } ] },
        { "name": "frac", "cuts": [ { "sprite": "a0", "ms": 0.0004 } ] } ] })";

    SpriteSheet::Result sheetResult(const char* text) {
        SpriteSheet s;
        return SpriteSheet::parse(text, std::strlen(text), &s, nullptr);
    }
    SpriteAnimation::Result animResult(const char* text) {
        SpriteAnimation a;
        return SpriteAnimation::parse(text, std::strlen(text), &a, nullptr);
    }
}

int main() {
    int fakeTexture = 0;
    const Texture* tex = reinterpret_cast<const Texture*>(&fakeTexture);

    // ---- 시트
    SpriteSheet a, b;
    expect(SpriteSheet::parse(SHEET_A, std::strlen(SHEET_A), &a, nullptr) == SpriteSheet::Result::OK, "sheet A parse");
    expect(SpriteSheet::parse(SHEET_B, std::strlen(SHEET_B), &b, nullptr) == SpriteSheet::Result::OK, "sheet B parse");
    {
        Array<AssetId> deps;
        a.dependencies(&deps);
        expect(deps.size() == 1 && deps[0].type == AssetType::TEXTURE && StringView(deps[0].path) == StringView("t/a"), "sheet deps");
    }
    expect(a.attachTexture(tex, 16, 16) == SpriteSheet::Result::TEXTURE, "sheet: 텍스처 밖 거절");
    expect(a.texture() == nullptr, "sheet: 거절하면 묶지 않음");
    expect(a.attachTexture(tex, 32, 16) == SpriteSheet::Result::OK && b.attachTexture(tex, 16, 16) == SpriteSheet::Result::OK, "sheet attach");
    const uint32_t a0 = a.find("a0"), a1 = a.find("a1"), a2 = a.find("a2"), b0 = b.find("b0");
    expect(a0 == 0 && a1 == 1 && a2 == 2 && b0 == 0 && a.find("zz") == SpriteSheet::NONE, "sheet find");
    {
        const Sprite s1 = a.sprite(a1);   // 좌우 뒤집힘
        expect(near(s1.uv.x, 0.5f) && near(s1.uv.z, 0.25f) && near(s1.uv.y, 0.0f) && near(s1.uv.w, 0.5f), "a1 uv 뒤집힘");
        expect(near(s1.size.x, 8) && near(s1.size.y, 8) && near(s1.pivot.x, 0.5f) && near(s1.pivot.y, 1.0f), "a1 크기·pivot");
        const Sprite s2 = a.sprite(a2);   // 위아래 뒤집힘, 원점 기본 (0, 0)
        expect(near(s2.uv.y, 1.0f) && near(s2.uv.w, 0.0f) && near(s2.size.y, 16) && near(s2.pivot.x, 0) && near(s2.pivot.y, 0), "a2 uv·원점");
    }
    {
        uint32_t line = 0;
        SpriteSheet s;
        const char* bad = "{\n \"texture\": \"x\",\n \"sprites\": { ,\n } }";
        expect(SpriteSheet::parse(bad, std::strlen(bad), &s, &line) == SpriteSheet::Result::JSON && line == 3, "sheet JSON 줄");
    }
    expect(sheetResult("[1]") == SpriteSheet::Result::NOT_OBJECT, "sheet NOT_OBJECT");
    expect(sheetResult(R"({ "texture": "t", "sprites": {}, "x": 1 })") == SpriteSheet::Result::NOT_OBJECT, "sheet 모르는 칸");
    expect(sheetResult(R"({ "sprites": {} })") == SpriteSheet::Result::NO_TEXTURE, "sheet NO_TEXTURE");
    expect(sheetResult(R"({ "texture": "t" })") == SpriteSheet::Result::NO_SPRITES, "sheet NO_SPRITES");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "x": { "rect": [0, 0, 1] } } })") == SpriteSheet::Result::BAD_SPRITE, "sheet rect 셋");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "x": { "rect": [0, 0, 0, 4] } } })") == SpriteSheet::Result::BAD_SPRITE, "sheet 너비 0");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "x": { "rect": [0, 0, 1, 1], "flip": 1 } } })") == SpriteSheet::Result::BAD_SPRITE, "sheet 모르는 칸(flip)");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "x": { "rect": [0, 0, 1, 1], "origin": ["a", 0] } } })") == SpriteSheet::Result::BAD_SPRITE, "sheet origin 글");

    // ---- 애니메이션
    SpriteAnimation anim;
    expect(SpriteAnimation::parse(ANIM, std::strlen(ANIM), &anim, nullptr) == SpriteAnimation::Result::OK, "anim parse");
    {
        Array<AssetId> deps;
        anim.dependencies(&deps);
        expect(deps.size() == 2 && deps[0].type == AssetType::SPRITE_SHEET && StringView(deps[0].path) == StringView("s/a")
               && StringView(deps[1].path) == StringView("s/b"), "anim deps(기본 먼저, 겹치지 않음)");
    }
    {
        const SpriteSheet* one[1] = { &a };
        expect(anim.attachSheets(one, 1) == SpriteAnimation::Result::SHEET, "anim 시트 수 거절");
        const SpriteSheet* none[2] = { &a, nullptr };
        expect(anim.attachSheets(none, 2) == SpriteAnimation::Result::SHEET, "anim 빈 시트 거절");
        SpriteAnimation miss;
        const char* t = R"({ "sheet": "s/a", "clips": [ { "name": "x", "cuts": [ { "sprite": "nope", "ms": 1 } ] } ] })";
        expect(SpriteAnimation::parse(t, std::strlen(t), &miss, nullptr) == SpriteAnimation::Result::OK, "miss parse");
        expect(miss.attachSheets(one, 1) == SpriteAnimation::Result::SPRITE, "anim 없는 스프라이트 거절");
    }
    const SpriteSheet* sheets[2] = { &a, &b };
    expect(anim.attachSheets(sheets, 2) == SpriteAnimation::Result::OK, "anim attach");
    const uint32_t walk = anim.findClip("walk"), pp = anim.findClip("pp"), once = anim.findClip("once"), frac = anim.findClip("frac");
    expect(walk == 0 && pp == 1 && once == 2 && frac == 3 && anim.findClip("zz") == SpriteAnimation::NONE, "anim findClip");
    expect(anim.clips()[walk].durationNs == 400000000ull && anim.clips()[pp].loop == SpriteLoop::PINGPONG, "anim 클립 합·반복");
    expect(anim.cuts()[anim.clips()[pp].firstCut + 1].sheet == 1 && anim.cuts()[anim.clips()[pp].firstCut + 1].sprite == b0, "anim 컷 시트·번호");
    expect(anim.cuts()[anim.clips()[frac].firstCut].durationNs == 400, "anim ms → ns 반올림");

    expect(animResult(R"({ "clips": [] })") == SpriteAnimation::Result::NO_SHEET, "anim NO_SHEET");
    expect(animResult(R"({ "sheet": "s", "clips": [] })") == SpriteAnimation::Result::NO_CLIPS, "anim NO_CLIPS");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "loop": "back", "cuts": [ { "sprite": "a", "ms": 1 } ] } ] })") == SpriteAnimation::Result::BAD_CLIP, "anim loop 모름");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [] } ] })") == SpriteAnimation::Result::BAD_CLIP, "anim 빈 컷");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [ { "sprite": "a", "ms": 1 } ] }, { "name": "x", "cuts": [ { "sprite": "a", "ms": 1 } ] } ] })")
           == SpriteAnimation::Result::DUPLICATE_CLIP, "anim 같은 클립");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [ { "sprite": "a", "ms": 0 } ] } ] })") == SpriteAnimation::Result::BAD_CUT, "anim ms 0");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [ { "sprite": "a", "ms": 1, "tag": "x" } ] } ] })") == SpriteAnimation::Result::BAD_CUT, "anim 컷 모르는 칸(tag)");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [ { "sprite": "a", "ms": 1, "sheet": 3 } ] } ] })") == SpriteAnimation::Result::BAD_CUT, "anim 컷 sheet 수");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [ { "sprite": "a", "ms": 1 } ], "tags": [ { "name": "t", "cut": 1 } ] } ] })") == SpriteAnimation::Result::BAD_TAG, "anim 태그 범위 밖");
    expect(animResult(R"({ "sheet": "s", "clips": [ { "name": "x", "cuts": [ { "sprite": "a", "ms": 1 } ], "tags": [ { "name": "t", "cut": 0.5 } ] } ] })") == SpriteAnimation::Result::BAD_TAG, "anim 태그 정수 아님");

    // ---- 재생기
    const uint64_t MS = 1000000ull;
    SpriteAnimator r;
    r.setAnimation(&anim);
    expect(r.clip() == SpriteAnimator::NONE && r.currentCut() == nullptr && !r.play(9u) && !r.play("zz"), "animator 빈·없는 클립");
    expect(r.play("walk") && r.cut() == 0 && same(r.enteredCuts(), { 0 }) && r.enteredTags().size() == 0, "play 첫 컷");
    r.update(99 * MS);
    expect(r.cut() == 0 && r.enteredCuts().size() == 0 && r.cutTime() == 99 * MS, "99 ms: 그대로");
    r.update(1 * MS);
    expect(r.cut() == 1 && same(r.enteredCuts(), { 1 }) && same(r.enteredTags(), { 0, 2 }) && r.cutTime() == 0, "경계에서 정확히 다음 컷·태그 순서");
    r.update(300 * MS);
    expect(r.cut() == 0 && same(r.enteredCuts(), { 2, 0 }) && same(r.enteredTags(), { 1 }) && r.skippedLoops() == 0, "한 바퀴 돌아옴");
    r.update(4250 * MS);   // 바퀴 400: 접기 9, 남은 650 → 1 2 0 1 2, 컷 2 안 50
    expect(r.cut() == 2 && same(r.enteredCuts(), { 1, 2, 0, 1, 2 }) && r.skippedLoops() == 9 && r.cutTime() == 50 * MS, "큰 dt: 접은 바퀴·빠짐 없는 순서");
    r.pause();
    r.update(1000 * MS);
    expect(r.cut() == 2 && r.cutTime() == 50 * MS && r.enteredCuts().size() == 0 && r.isPaused(), "멈춤");
    r.resume();
    r.setSpeed(0.5f);
    r.update(301 * MS);   // 150.5 ms: 컷 2 의 남은 150 다 쓰고 0.5 ms
    expect(r.cut() == 0 && r.cutTime() == 500000ull && same(r.enteredCuts(), { 0 }), "속도 0.5");
    r.setSpeed(-1.0f);
    expect(r.speed() == 0.5f, "음수 속도 무시");
    r.setSpeed(1.0f);
    expect(r.play("walk", false) && r.cut() == 0 && r.cutTime() == 500000ull, "다시 재생 restart false: 그대로");
    expect(r.play("walk") && r.cutTime() == 0 && same(r.enteredCuts(), { 0 }), "다시 재생 restart: 처음부터");

    // 왕복: 0(10) 1(20) 2(30) 1(20) 0 … 바퀴 = 10 + 20 + 30 + 20 = 80
    expect(r.play("pp") && r.cut() == 0, "pp play");
    r.update(10 * MS);
    expect(r.cut() == 1 && r.currentCut()->sheet == 1, "pp → 1(시트 B)");
    r.update(50 * MS);
    expect(r.cut() == 1 && same(r.enteredCuts(), { 2, 1 }), "pp 끝에서 되돌아옴");
    r.update(20 * MS);
    expect(r.cut() == 0 && same(r.enteredCuts(), { 0 }), "pp 처음으로");
    r.update(80 * 5 * MS + 15 * MS);   // 바퀴 80: 415 > 160 → 접기 4, 남은 95 → 1 2 1 0 1, 컷 1 안 5
    expect(r.cut() == 1 && r.skippedLoops() == 4 && same(r.enteredCuts(), { 1, 2, 1, 0, 1 }) && r.cutTime() == 5 * MS, "pp 큰 dt");

    // 한 번: 5 + 5 → 끝남, 마지막 컷에 머묾
    expect(r.play("once"), "once play");
    r.update(7 * MS);
    expect(r.cut() == 1 && !r.finished(), "once 둘째 컷");
    r.update(100 * MS);
    expect(r.cut() == 1 && r.finished() && r.enteredCuts().size() == 0, "once 끝남·머묾");
    r.update(100 * MS);
    expect(r.cut() == 1 && r.finished(), "once 끝난 뒤 그대로");
    expect(r.play("once") && !r.finished() && r.cut() == 0, "once 다시");

    // 1 ns 아래 컷(400 ns), 큰 dt 의 접기
    expect(r.play("frac"), "frac play");
    r.update(1000000000ull);
    expect(r.cut() == 0 && r.skippedLoops() == 2499999 && r.enteredCuts().size() == 1, "frac 접기");

    if (failures) { std::printf("spriteanim: %d failure(s)\n", failures); return 1; }
    std::printf("spriteanim: all passed\n");
    return 0;
}
