#ifndef LAB_MATERIAL_H_
#define LAB_MATERIAL_H_

// 실험장 머티리얼(spec-27 축 3): 장의 RenderItem·모델 칸이 부르는 MATERIAL 애셋을 LitMaterial 로 만드는 앱 전용 로더.
// 받는 꼴 둘(머리 4 바이트로 가름):
//   글     samples/lightlab/stages/mats/*.txt — 수 아홉(바탕색 r g b a, 금속도, 거칠기, 방출 r g b) 뒤에 낱말 하나를 둘 수 있음
//          (BLENDED = LitMode::BLENDED). 시험 로더(tests/gpu/yr_gputest_stage_material.h)와 같은 글 꼴.
//   .yrmat glTF 에서 구운 표(모델의 칸, MATERIAL_FILE_MAGIC) — 엔진 Lit 변환기(AssetLoader<LitMaterial>, scene/yr_lit_asset.h)에 그대로 넘김.
// 길을 바꿀 때(새 LitPipeline) 앱이 LitMaterial::create(새 파이프라인, getMode()) 를 다시 부릅니다(값·텍스처는 남음 — yr_lit.h).
//   LabMaterialContext ctx{ &lit, desc.get() };   // 등록 동안 그대로
//   assets.addLoader<Texture>();                   // .yrmat 의 텍스처 의존
//   assets.addLoader<LabMaterial>(&ctx);
//   stageContext.registerParts<LabMaterial>(registry);

#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_lit_asset.h"

namespace yr::lab {

    class LabMaterial : public LitMaterial {};

    /// 로더 맥락: 만들 파이프라인과 그 기술(.yrmat 꼴이 씀 — src/scene/lit.yrpipe).
    struct LabMaterialContext {
        const LitPipeline* lit = nullptr;
        const PipelineDescriptor* descriptor = nullptr;
    };

    /// decode → create 사이. text 면 values·blended, 아니면 table(엔진 Lit 변환기의 중간 결과).
    struct LabMaterialStaged {
        bool text = false;
        float values[9] = {};
        bool blended = false;
        LitMaterialStaged table;
    };

    /// 글 꼴인가(.yrmat 식별자가 아님 — lab_material.cpp).
    bool labMaterialIsText(const Array<uint8_t>& bytes);
    /// 글 꼴 풀기. detail: 1 수가 모자람, 2 모르는 낱말.
    bool labMaterialParseText(const Array<uint8_t>& bytes, LabMaterialStaged* out, uint32_t* detail);
    /// 글 꼴 값으로 만들기. detail 3 은 만들기·setter 실패.
    bool labMaterialBuildText(const LitPipeline& lit, const LabMaterialStaged& staged, LabMaterial* out, uint32_t* detail);
}

namespace yr {
    template<> struct AssetLoader<lab::LabMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Context = const lab::LabMaterialContext*;
        using Staged = lab::LabMaterialStaged;

        static LitMaterialLoading litContext(const Context& c) { return LitMaterialLoading{ c->lit, c->descriptor }; }

        static bool checkContext(const Context& c) {
            return c && c->lit && c->lit->isCreated() && c->descriptor && AssetLoader<LitMaterial>::checkContext(litContext(c));
        }
        static bool dependencies(const Context& c, const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            if (lab::labMaterialIsText(bytes)) { return true; }
            return AssetLoader<LitMaterial>::dependencies(litContext(c), bytes, out, detail);
        }
        static bool decode(const Context& c, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            if (lab::labMaterialIsText(bytes)) { return lab::labMaterialParseText(bytes, out, detail); }
            out->text = false;
            return AssetLoader<LitMaterial>::decode(litContext(c), std::move(bytes), &out->table, detail);
        }
        template<bool MT> static bool create(const Context& c, Staged&& staged, const detail::AssetDepsOf<MT>& deps, lab::LabMaterial* out,
                                             uint32_t* detail) {
            if (staged.text) { return lab::labMaterialBuildText(*c->lit, staged, out, detail); }
            return AssetLoader<LitMaterial>::create<MT>(litContext(c), std::move(staged.table), deps, out, detail);
        }
    };
}

#endif // LAB_MATERIAL_H_
