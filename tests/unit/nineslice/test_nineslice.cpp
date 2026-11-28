// 9-slice 좌표(spec-31 OS1d, src/scene/yr_sprite_sheet.cpp 의 "slice" 칸·안쪽 uv·SpriteSheet::nineSlice) 단위 시험. GPU 없음 — 텍스처는
// 가짜 포인터로 묶습니다(attachTexture 는 포인터를 들기만 함). 격자 펼치기(정점 셰이더)는 gpu/nineslice 가 봅니다.
// 본 것: slice 읽기(없으면 0, 되는 것, 음수·합이 크기보다 큼·수 개수·수 아님 거절), 안쪽 uv(보통·좌우·위아래 뒤집힘 — 텍스처 기준 여백이
// 거울로 따라감), nineSlice(그린 쪽 여백 맞바꿈·borderScale·pivot·크기·uv, 범위 밖 번호), sprite 는 그대로.
#include "../../../src/scene/yr_sprite_sheet.h"
#include "../../../src/scene/yr_nine_slice.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b) { return a - b < 1e-6f && b - a < 1e-6f; }
    bool near4(const vec4& v, float x, float y, float z, float w) { return near(v.x, x) && near(v.y, y) && near(v.z, z) && near(v.w, w); }

    SpriteSheet::Result sheetResult(const char* text) {
        SpriteSheet s;
        return SpriteSheet::parse(text, std::strlen(text), &s, nullptr);
    }

    const char* const SHEET = R"({ "texture": "t", "sprites": {
        "plain": { "rect": [0, 0, 8, 8] },
        "panel": { "rect": [0, 0, 32, 16], "slice": [5, 4, 7, 6], "origin": [8, 4] },
        "fx":    { "rect": [32, 0, 0, 16], "slice": [5, 4, 7, 6], "origin": [8, 4] },
        "fy":    { "rect": [0, 16, 32, 0], "slice": [5, 4, 7, 6] },
        "full":  { "rect": [0, 0, 10, 10], "slice": [4, 0, 6, 10] } } })";
}

int main() {
    int fakeTexture = 0;
    const Texture* tex = reinterpret_cast<const Texture*>(&fakeTexture);

    // ---- 읽기
    SpriteSheet s;
    expect(SpriteSheet::parse(SHEET, std::strlen(SHEET), &s, nullptr) == SpriteSheet::Result::OK, "parse");
    const uint32_t plain = s.find("plain"), panel = s.find("panel"), fx = s.find("fx"), fy = s.find("fy"), full = s.find("full");
    expect(plain != SpriteSheet::NONE && panel != SpriteSheet::NONE && fx != SpriteSheet::NONE && fy != SpriteSheet::NONE && full != SpriteSheet::NONE, "find");
    {
        const SpriteSheet::Entry& p = s.sprites()[plain];
        expect(p.sliceLeft == 0 && p.sliceTop == 0 && p.sliceRight == 0 && p.sliceBottom == 0, "slice 없으면 0");
        const SpriteSheet::Entry& e = s.sprites()[panel];
        expect(e.sliceLeft == 5 && e.sliceTop == 4 && e.sliceRight == 7 && e.sliceBottom == 6, "slice 읽기");
    }
    expect(sheetResult(R"({ "texture": "t", "sprites": { "a": { "rect": [0, 0, 8, 8], "slice": [-1, 0, 0, 0] } } })") == SpriteSheet::Result::BAD_SPRITE, "음수 거절");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "a": { "rect": [0, 0, 8, 8], "slice": [4, 0, 5, 0] } } })") == SpriteSheet::Result::BAD_SPRITE, "가로 합 > 너비 거절");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "a": { "rect": [8, 8, 0, 0], "slice": [0, 5, 0, 4] } } })") == SpriteSheet::Result::BAD_SPRITE, "세로 합 > 높이 거절(뒤집힘)");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "a": { "rect": [0, 0, 8, 8], "slice": [1, 1, 1] } } })") == SpriteSheet::Result::BAD_SPRITE, "수 셋 거절");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "a": { "rect": [0, 0, 8, 8], "slice": [1, 1, 1, "x"] } } })") == SpriteSheet::Result::BAD_SPRITE, "수 아님 거절");
    expect(sheetResult(R"({ "texture": "t", "sprites": { "a": { "rect": [0, 0, 8, 8], "slice": 2 } } })") == SpriteSheet::Result::BAD_SPRITE, "배열 아님 거절");

    // ---- 안쪽 uv(텍스처 64 × 32)
    expect(s.attachTexture(tex, 64, 32) == SpriteSheet::Result::OK, "attach");
    const auto& es = s.sprites();
    expect(near4(es[panel].uv, 0, 0, 32.0f / 64, 16.0f / 32), "panel uv");
    expect(near4(es[panel].innerUv, 5.0f / 64, 4.0f / 32, 25.0f / 64, 10.0f / 32), "panel 안쪽 uv");
    // 좌우 뒤집힘: 그린 왼쪽은 텍스처 x 32 쪽 → 그 안쪽은 32 − 오른 여백 7 = 25, 그린 오른쪽 안쪽은 0 + 왼 여백 5 = 5.
    expect(near4(es[fx].uv, 32.0f / 64, 0, 0, 16.0f / 32), "fx uv");
    expect(near4(es[fx].innerUv, 25.0f / 64, 4.0f / 32, 5.0f / 64, 10.0f / 32), "fx 안쪽 uv(거울)");
    // 위아래 뒤집힘: 그린 위는 텍스처 y 16 쪽 → 16 − 아래 6 = 10, 그린 아래 안쪽은 0 + 위 4 = 4.
    expect(near4(es[fy].innerUv, 5.0f / 64, 10.0f / 32, 25.0f / 64, 4.0f / 32), "fy 안쪽 uv(거울)");
    // 여백 합 = 크기(가운데 0): 안쪽 왼·오른이 한 자리(x 4), 위 0·아래 10 이라 안쪽 위·아래도 한 자리(y 0).
    expect(near4(es[full].innerUv, 4.0f / 64, 0, 4.0f / 64, 0), "full 안쪽 uv(가운데 0)");
    expect(near4(es[plain].innerUv, 0, 0, 8.0f / 64, 8.0f / 32), "plain 안쪽 uv = 바깥");

    // ---- nineSlice
    {
        const NineSlice n = s.nineSlice(panel, vec2(100, 50));
        expect(near(n.size.x, 100) && near(n.size.y, 50), "크기");
        expect(near(n.pivot.x, 8.0f / 32) && near(n.pivot.y, 4.0f / 16), "pivot = 원점 / 그린 크기");
        expect(near4(n.border, 5, 4, 7, 6), "그린 쪽 여백(보통)");
        expect(near4(n.uv, es[panel].uv.x, es[panel].uv.y, es[panel].uv.z, es[panel].uv.w) &&
               near4(n.innerUv, es[panel].innerUv.x, es[panel].innerUv.y, es[panel].innerUv.z, es[panel].innerUv.w), "uv 넘김");
        expect(near(n.position.x, 0) && near(n.position.y, 0) && n.angle == 0.0f && n.color == 0xFFFFFFFFu, "기본 자리·색");
    }
    expect(near4(s.nineSlice(fx, vec2(10, 10)).border, 7, 4, 5, 6), "좌우 뒤집힘: 왼·오른 맞바꿈");
    expect(near4(s.nineSlice(fy, vec2(10, 10)).border, 5, 6, 7, 4), "위아래 뒤집힘: 위·아래 맞바꿈");
    expect(near4(s.nineSlice(panel, vec2(10, 10), 2.5f).border, 12.5f, 10, 17.5f, 15), "borderScale");
    {
        const NineSlice d = s.nineSlice(99, vec2(10, 10));
        const NineSlice def;
        expect(near4(d.border, 0, 0, 0, 0) && near(d.size.x, def.size.x) && near4(d.uv, 0, 0, 1, 1), "범위 밖 번호 = 기본");
    }
    {
        const Sprite sp = s.sprite(panel);
        expect(near(sp.size.x, 32) && near(sp.size.y, 16) && near4(sp.uv, es[panel].uv.x, es[panel].uv.y, es[panel].uv.z, es[panel].uv.w), "sprite 그대로");
    }

    if (failures) { std::printf("nineslice: %d failure(s)\n", failures); return 1; }
    std::printf("nineslice: all passed\n");
    return 0;
}
