#ifndef YR_HAIR_MATERIAL_H_
#define YR_HAIR_MATERIAL_H_

// 헤어의 색(spec-33, STRUCTURE 노드 HAIR_BATCH): 가닥·머리 바탕·머리끈의 조각 셰이더를 응용의 것으로 갈아 끼웁니다. 시뮬, 가닥의 꼴(정점),
// 앞뒤 순서와 덮개, 외곽선은 그대로 HairBatch 의 것이라 색만 쓰면 됩니다.
//
//   셰이더   src/shaders/physvis 의 틀을 include 하고 색 함수 하나를 씁니다(쓰는 법은 hair_strand_surface.glsl 의 머리말).
//              가닥 hair_strand_surface.glsl strandColor · 바탕 hair_base_surface.glsl baseColor · 머리끈 hair_band_surface.glsl bandColor
//            굽기는 yr_add_shaders(... INCLUDE <엔진>/src/shaders/physvis <엔진>/src/shaders/include ...).
//   고르기   HairMaterialOptions o;  o.strand = &내셰이더;  material.create(o);
//            view.material = &material;  hair.show(head, view);          // 머리마다 다른 것을 골라도 됨
//   값       머리마다 다른 것은 HairView::custom(셰이더의 view.custom0·custom1), 함께 쓰는 텍스처·값은 세트 2(HairMaterialOptions::set).
//
// 콜은 한 group 안에서 머티리얼마다 따로입니다 — 머리 수가 아니라 쓰는 머티리얼 수만큼 늡니다. 텍스처만 다른 머리가 많으면 아틀라스·배열로 묶고
// custom 으로 고르십시오. 파이프라인은 처음 그릴 때 부분과 패스 배치마다 만들어 이 객체가 쥡니다.
//
// 수명: 이것을 고른 머리를 그리는 동안(HairBatch::draw 까지) 살아 있어야 합니다. 셰이더 모듈·세트는 핸들의 사본을 쥡니다. tick 스레드 전용.

#include "../core/yr_array.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>

namespace yr {
    struct HairMaterialOptions {
        /// 가닥의 색(필수, HAIR_SIDE 0).
        const ShaderModule* strand = nullptr;
        /// 앞뒤를 나눠 그릴 때의 가닥 색(HAIR_SIDE 1). 없으면 HairSide 를 나눈 그리기에서 가닥을 기본 음영으로 그리고 알립니다.
        const ShaderModule* strandSide = nullptr;
        /// 다발 띠(HairForm::CLUMPS)에 가닥의 결까지 넣는 색(HAIR_CLUMP 1)과 그 앞뒤를 나눠 그릴 때의 것(HAIR_SIDE 1 도). 없으면 strand·strandSide 로
        /// 결 없이 매끈하게 그림.
        const ShaderModule* clump = nullptr;
        const ShaderModule* clumpSide = nullptr;
        /// 덩어리(HairForm::LOCKS)의 색(HAIR_LOCK 1)과 그 앞뒤를 나눠 그릴 때의 것. 없으면 strand·strandSide 로.
        const ShaderModule* lock = nullptr;
        const ShaderModule* lockSide = nullptr;
        /// 머리 바탕(HAIR_BASE 0), 두피만 칠하는 바탕(HAIR_BASE 1), 머리끈. 없으면 기본 음영.
        const ShaderModule* head = nullptr;
        const ShaderModule* scalp = nullptr;
        const ShaderModule* band = nullptr;
        /// 세트 2(어느 부분이든 선언한 것이 함께 씀). 셰이더가 선언하지 않으면 nullptr. 동적 버퍼는 안 됨.
        const ShaderResourceSet* set = nullptr;
    };

    class HairMaterial {
    public:
        HairMaterial() = default;
        HairMaterial(const HairMaterial&) = delete;
        HairMaterial& operator=(const HairMaterial&) = delete;

        /// 셰이더를 받습니다. 다시 부르면 모두 바꿉니다. strand 가 없거나 빈 모듈이 있으면 알리고 false(앞의 것 그대로).
        bool create(const HairMaterialOptions& options);
        /// 세트 2 만 바꿉니다(같은 꼴의 것으로).
        void setSet(const ShaderResourceSet& set) { resources = set; }
        bool isCreated() const { return bool(shaders[STRAND]); }

    private:
        friend class HairBatch;
        enum Part : uint32_t { HEAD, SCALP, STRAND, STRAND_SIDE, BAND, CLUMP, CLUMP_SIDE, LOCK, LOCK_SIDE, PART_COUNT };
        /// 파이프라인은 부분마다 하나에, 가닥의 색을 다발 띠에 입힌 것 둘(결 없이).
        enum : uint32_t { SMOOTH = PART_COUNT, SMOOTH_SIDE, PIPELINE_COUNT };

        struct Pipelines {
            TargetLayout layout;
            Pipeline parts[PIPELINE_COUNT];
            bool made[PIPELINE_COUNT] = {};   // 실패한 것도 — 매 프레임 다시 만들지 않음
        };
        ShaderModule shaders[PART_COUNT];
        ShaderResourceSet resources;
        Array<Pipelines> pipelines;
    };
}

#endif
