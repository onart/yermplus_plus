#ifndef YR_TEST_FAKE_DRAW2D_H_
#define YR_TEST_FAKE_DRAW2D_H_

// fake_draw2d.cpp 의 기록(시험이 읽음). 주인은 묶음·렌더러·머티리얼의 주소입니다.

#include "../../../src/scene/yr_nine_slice.h"
#include "../../../src/scene/yr_shape2d.h"
#include "../../../src/scene/yr_tile_map.h"
#include "../../../src/font/yr_glyph_run.h"
#include "../../../src/scene/yr_mask2d.h"

namespace yr {
    struct FakeDraw2DRecord {
        const void* owner = nullptr;
        /// 받은 횟수와 마지막 개수.
        uint32_t updates = 0;
        uint32_t count = 0;
        Sprite sprite;
        NineSlice slice;
        SdfShape shape;
        /// 선(points 는 nullptr — 점은 points 에)·다각형의 점.
        Polyline line;
        Array<vec2> points;
        /// 다각형·글자의 색, 글자의 페이지.
        uint32_t color = 0;
        uint16_t page = 0;
        /// 머티리얼에 준 띠.
        bool gradientOn = false;
        Gradient2D gradient;
        /// 머티리얼이 받은 마스크(J2D-4 — 주인은 머티리얼 주소)와 받은 횟수.
        bool maskOn = false;
        Mask2D mask;
        uint32_t maskSets = 0;
        /// 머티리얼이 받은 빛 텍스처(법선·높이·정반사).
        const Texture* light[3] = { nullptr, nullptr, nullptr };
        /// 타일맵 렌더러가 진행(tick)한 횟수(J2D-6 animate).
        uint32_t ticks = 0;
        /// 타일맵 렌더러의 가위(x, y, w, h).
        bool scissorOn = false;
        int32_t scissor[4] = { 0, 0, 0, 0 };
    };

    /// owner 의 마지막 기록(없으면 nullptr).
    const FakeDraw2DRecord* fakeDraw2D(const void* owner);
    /// 기록을 모두 지웁니다(주소가 다시 쓰이므로 장을 놓기 전에).
    void fakeDraw2DReset();
    /// owner 의 기록(없으면 만듦 — fake_sprite.cpp 가 씀).
    FakeDraw2DRecord& fakeDraw2DWrite(const void* owner);
}

#endif // YR_TEST_FAKE_DRAW2D_H_
