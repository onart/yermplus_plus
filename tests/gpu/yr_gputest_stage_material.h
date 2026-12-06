#ifndef YR_GPUTEST_STAGE_MATERIAL_H_
#define YR_GPUTEST_STAGE_MATERIAL_H_

// 장 파일로 옮긴 블록(spec-12 J3: lighting·deferred·shadow, J4: motionvec·reproject·ssao·ssr·screenmsaa·probegi·probeconv,
// J4 묶음 2: contactshadow·contactlit·ssaolit·ssrlit·rtshadow·rtmask·rtmaskpath·rtmaskgi)의 시험 머티리얼.
// 애셋 글(tests/gpu/stages/mats/*)을 LitMaterial 로 만듭니다.
// 글: 수 아홉(바탕색 r g b a, 금속도, 거칠기, 방출 r g b) 뒤에 낱말을 빈칸으로 나눠 둘 수 있습니다(BLENDED 와 CUSTOM 은 함께 못 씀).
//   BLENDED       LitMode::BLENDED
//   CUSTOM        맥락의 윗단 조각 셰이더 넷(빌트인 forward 셰이더를 그대로 준 것, 블록이 만듦)으로 SOLID — forward 전용 종류
//   DOUBLE_SIDED  setDoubleSided(true)(J4 — 블록은 만든 바로 뒤에 불렀으나 다른 setter 와 차례가 바뀌어도 결과는 같음)
// 블록이 값을 코드로 넣던 것과 같은 setter 를 같은 차례로 부릅니다(이미지 차 0).
//   assets.addLoader<StageTestMaterial>(&context);   // context 는 블록 수명
//   stageContext.registerParts<StageTestMaterial>(registry);

#include "../../src/scene/yr_lit.h"

#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {

    class StageTestMaterial : public LitMaterial {};

    /// 로더 맥락: Lit 파이프라인과 CUSTOM 의 조각 셰이더(LitMaterial::create 의 넷, 없는 판은 nullptr).
    struct StageTestMaterialContext {
        const LitPipeline* lit = nullptr;
        const ShaderModule* custom[4] = {};
    };

    struct StageTestMaterialValues {
        float v[9] = {};
        bool blended = false;
        bool custom = false;
        bool doubleSided = false;
    };

    template<> struct AssetLoader<StageTestMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Context = const StageTestMaterialContext*;
        using Staged = StageTestMaterialValues;
        static bool checkContext(const Context& context) { return context && context->lit && context->lit->isCreated(); }
        static bool dependencies(const Context&, const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        /// detail: 1 수가 모자람, 2 모르는 낱말.
        static bool decode(const Context&, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const String text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const char* p = text.cStr();
            for (int i = 0; i < 9; ++i) {
                char* end = nullptr;
                out->v[i] = std::strtof(p, &end);
                if (end == p) { *detail = 1; return false; }
                p = end;
            }
            for (;;) {
                while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') { ++p; }
                if (!*p) { break; }
                const char* w = p;
                while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') { ++p; }
                const StringView word(w, size_t(p - w));
                if (word == "BLENDED") { out->blended = true; }
                else if (word == "CUSTOM") { out->custom = true; }
                else if (word == "DOUBLE_SIDED") { out->doubleSided = true; }
                else { *detail = 2; return false; }
            }
            if (out->blended && out->custom) { *detail = 2; return false; }
            return true;
        }
        /// detail: 3 만들기·setter 실패.
        template<bool MT> static bool create(const Context& context, Staged&& s, const detail::AssetDepsOf<MT>&, StageTestMaterial* out, uint32_t* detail) {
            bool ok = s.custom ? out->create(*context->lit, LitMode::SOLID, context->custom[0], context->custom[1], context->custom[2], context->custom[3])
                               : out->create(*context->lit, s.blended ? LitMode::BLENDED : LitMode::SOLID);
            ok = ok && out->setBaseColor(vec4(s.v[0], s.v[1], s.v[2], s.v[3])) && out->setMetallic(s.v[4]) && out->setRoughness(s.v[5]) &&
                 out->setEmissive(vec3(s.v[6], s.v[7], s.v[8]));
            ok = ok && (!s.doubleSided || out->setDoubleSided(true));
            *detail = ok ? 0 : 3;
            return ok;
        }
    };
}

#endif // YR_GPUTEST_STAGE_MATERIAL_H_
