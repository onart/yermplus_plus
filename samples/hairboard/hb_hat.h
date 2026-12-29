#ifndef HB_HAT_H_
#define HB_HAT_H_

// 헤어 보드의 2D 모자(깊이 제한 HairCover 를 보려고 코드로 그린 그림 둘 — 앞모습과 뒷모습). 깊이가 없는 판으로, 머리에 붙어 다닙니다.
//   create  그림을 그려 텍스처로.
//   cover   side 쪽 그림의 덮개. ownMask 면 화면 그림의 알파 대신 깃털을 빼고 챙 둘레를 넓힌 마스크 전용 그림.
//   sideOf  이 보기에서 보일 쪽(0 앞모습, 1 뒷모습).
//   draw    record 안에서, 헤어의 뒤와 앞 사이에.

#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/core/yr_gfx_resource.h"
#include "../../src/math/yr_math.h"

#include <cstdint>

namespace yr {
    struct HairCover;
    struct HairView;
}

namespace yr::hb {

    class PictureHat {
    public:
        static constexpr uint32_t SIDES = 2;
        bool create();
        HairCover cover(uint32_t side, bool ownMask) const;
        uint32_t sideOf(const HairView& view, const quat& rotation) const;
        void draw(RenderPass& pass, const HairView& view, const vec3& position, const quat& rotation);

    private:
        struct Side {
            Array<uint8_t> pixels, mask;   // RGBA8 과, 마스크 전용(바이트마다)
            Texture picture;
            ShaderResourceSet set;
        };
        Side sides[SIDES];
        ShaderModule vertex, fragment;
        /// 패스 배치마다(창, 찍기).
        struct Made {
            TargetLayout layout;
            Pipeline pipeline;
        };
        Array<Made> pipelines;
    };
}

#endif // HB_HAT_H_
