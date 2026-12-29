#ifndef HB_MODEL_H_
#define HB_MODEL_H_

// 헤어 보드의 사람 모델(머리카락 없는 흉상, models/bald_base.glb). 헤어를 실제로 얹을 머리에서 스타일을 보려고 둡니다.
//   load   .glb 를 읽어 헤어의 머리 좌표로 옮기고(고개가 돌아가 있던 것도 바로) 메시·색 텍스처를 만듦. 실패는 까닭을 남기고 false.
//   fit    머리의 겉면을 머리 모양에(HairGroom::setHeadMesh).
//          두피 끝(hairline)도 이 얼굴에 맞춤.
//   body   목·어깨·후드에 맞춘 미는 제한 BODY_LIMITS 개. 몸은 머리와 함께 옮겨지되 돌지 않음.
//   draw   record 안에서. 헤어와 같은 보기(HairView)로 그림.

#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/core/yr_gfx_resource.h"
#include "../../src/math/yr_math.h"

#include <cstdint>

namespace yr {
    class HairGroom;
    struct HairLimit;
    struct HairView;
}

namespace yr::hb {

    class HeadModel {
    public:
        bool load(const Array<uint8_t>& glb);
        bool fit(HairGroom* groom) const;
        static constexpr uint32_t BODY_LIMITS = 3;
        void body(const vec3& position, HairLimit* out) const;
        void draw(RenderPass& pass, const HairView& view, const vec3& position, const quat& rotation);

    private:
        Array<vec3> points;
        Array<uint32_t> indices;
        Mesh mesh;
        Texture color;
        ShaderModule vertex, fragment;
        ShaderResourceSet set;
        /// 패스 배치마다(창, 찍기).
        struct Made {
            TargetLayout layout;
            Pipeline pipeline;
        };
        Array<Made> pipelines;
    };
}

#endif // HB_MODEL_H_
