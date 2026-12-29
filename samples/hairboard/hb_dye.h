#ifndef HB_DYE_H_
#define HB_DYE_H_

// 헤어 보드의 물들인 머리: 응용이 제 셰이더로 헤어의 색을 정하는 예(HairMaterial, 셰이더는 shaders/hb_dye.glsl).
//   create   셰이더와 명암 색 띠 텍스처(세트 2)로 머티리얼을.
//   apply    이 머리를 물들임: 색, 물이 드는 자리(뿌리 0 ~ 끝 1), 브리지를 넣을 다발의 비율.

#include "../../src/core/yr_gfx_resource.h"
#include "../../src/math/yr_math.h"
#include "../../src/physvis/yr_hair_batch.h"

namespace yr::hb {

    class Dye {
    public:
        bool create();
        void apply(HairView* view, const vec3& color, float from, float streaks);

    private:
        HairMaterial material;
        Texture ramp;
    };
}

#endif // HB_DYE_H_
