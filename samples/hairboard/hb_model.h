#ifndef HB_MODEL_H_
#define HB_MODEL_H_

// 헤어 보드의 사람 모델(머리카락 없는 흉상, models/bald_base.glb). 헤어를 실제로 얹을 머리에서 스타일을 보려고 둡니다.
//   load   엔진의 glTF 가져오기로 읽고, 고개를 돌릴 뼈(NECK_BONE) 하나만 열어 둠. 상체에서 끝나는 형상이라 다른 뼈는 움직이지 않음. 실패는 까닭을 남기고 false.
//   turn   그 뼈를 돌림. 목이 도는 자리가 머리 한가운데보다 아래라 머리가 옮겨지기도 함 — 그 만큼을 돌려줌.
//   node   뼈대를 따라 메시를 옮기는 계산(Skinning). draw 하는 패스 앞에 겁니다.
//   fit    머리의 겉면을 머리 모양에(HairGroom::setHeadMesh).
//          두피 끝(hairline)도 이 얼굴에 맞춤.
//   body   목·어깨·후드에 맞춘 미는 제한 BODY_LIMITS 개. position 은 몸의 자리. 고개를 돌리면 목은 머리를 따라 돌고 몸은 그대로.
//   draw   record 안에서. 헤어와 같은 보기(HairView)로 그림. position 은 body 와 같음.

#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/core/yr_gfx_resource.h"
#include "../../src/core/yr_mesh_asset.h"
#include "../../src/math/yr_math.h"
#include "../../src/scene/yr_anim_clip.h"
#include "../../src/scene/yr_skinning.h"

#include <cstdint>

namespace yr {
    class HairGroom;
    struct HairLimit;
    struct HairView;
}

namespace yr::hb {

    class HeadModel {
    public:
        static constexpr const char* NECK_BONE = "Bone_012";
        /// inVertex 면 컴퓨트 대신 정점 셰이더가 뼈대를 따라 옮김(컴퓨트 스키닝이 없는 백엔드는 저절로).
        bool load(const Array<uint8_t>& glb, bool inVertex);
        /// 머리 좌표의 회전. 돌려주는 값 = 머리 한가운데가 옮겨진 만큼.
        vec3 turn(const quat& rotation);
        ComputeGraph* node() noexcept { return &skinning; }
        bool fit(HairGroom* groom) const;
        static constexpr uint32_t BODY_LIMITS = 3;
        void body(const vec3& position, HairLimit* out) const;
        void draw(RenderPass& pass, const HairView& view, const vec3& position);

    private:
        Array<vec3> points;
        Array<uint32_t> indices;
        AssetRef<MeshAsset> source;
        AssetRef<Texture> color;
        AnimRig rig;
        AnimPlayer player;
        Skinning skinning;
        static constexpr uint32_t MAX_JOINTS = 64;   // hb_model_skin.vert
        bool vertexSkin = false;
        UniformBuffer palette;
        ShaderResourceSet paletteSet;
        uint32_t job = Skinning::NONE, neck = AnimPlayer::NONE;
        quat neckRest, neckParent;      // 뼈의 쉴 때 회전(부모 기준), 부모의 회전(모델 기준)
        vec3 pivot;                     // 뼈의 자리(머리 좌표)
        Sampler sampler;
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
