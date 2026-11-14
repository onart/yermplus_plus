#ifndef YR_LIT_ASSET_H_
#define YR_LIT_ASSET_H_

// 빌트인 Lit 변환기(spec-07b K6c Q7): 머티리얼 속성 표(.yrmat, MaterialAsset) + 텍스처 핸들 → LitMaterial. 애셋 관리자의 로더로 씁니다.
//
//   LitPipeline lit;  lit.create(LitOutput::HDR);                                   // 윗단이 만든 파이프라인
//   AssetRef<PipelineDescriptor> desc = ...;                                        // 윗단이 읽은 src/scene/lit.yrpipe(PIPELINE_DESC)
//   assets.addLoader<Texture>();                                                    // 텍스처 의존의 로더
//   assets.addLoader<LitMaterial>(LitMaterialLoading{ &lit, desc.get() });
//   assets.load<LitMaterial>("model/materials/0_body", [](AssetRef<LitMaterial> m, AssetLoadResult r, uint32_t detail) { ... });
//
// 문맥(LitMaterialLoading)의 파이프라인·기술은 등록한 동안(그 로더로 주문한 것이 다 끝날 때까지) 살아 있고 바뀌지 않아야 합니다(작업 스레드도
// 기술을 읽음). 등록 때 기술의 정점 꼴이 파이프라인의 정점 꼴(LitPipeline::getVertexFormat)로 읽히지 않으면 알린 뒤 등록하지 않습니다.
//
// 의존: 기술의 texture 줄 키 가운데 Lit 이 아는 넷(baseColorTexture·normalTexture·metallicRoughnessTexture·emissiveTexture)이고, 표에
//       구운 텍스처가 있는 것만 TEXTURE 애셋으로 냅니다(spec-07b Q7 (나)). 기술에 없는 키는 표에 있어도 부르지 않습니다.
// 값:   표 → 없으면 기술의 기본값(value 줄) → 없으면 glTF 기본값. 타입이 다른 표 값은 없는 것으로 봅니다.
//         baseColorFactor(vec4) → setBaseColor          metallicFactor·roughnessFactor(float) → setMetallic·setRoughness
//         emissiveFactor(vec3) × KHR_materials_emissive_strength.emissiveStrength(float) → setEmissive
//         normalTexture.scale(float) → setNormalScale   doubleSided(bool) → setDoubleSided
//         alphaMode(string) BLEND → LitMode::BLENDED, 그 밖(OPAQUE·MASK) → SOLID(MASK 의 자르기는 Lit 에 없어 버림)
//       Lit 에 없는 것(가림 텍스처, alphaCutoff, 텍스처별 샘플러·uv 칸·KHR_texture_transform, 확장 값)은 읽지 않습니다(표에는 남음).
// 실패의 세부 값: 표 읽기 실패는 MaterialAsset::Result(1~4), 그 밖은 LitMaterialLoadResult.

#include <cstdint>
#include <vector>

#include "yr_lit.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_material_asset.h"
#include "../core/yr_pipeline_descriptor.h"

namespace yr {

    /// AssetLoader<LitMaterial> 의 문맥(addLoader<LitMaterial>(문맥)).
    struct LitMaterialLoading {
        /// 머티리얼을 만들 파이프라인(만든 것이어야 함).
        const LitPipeline* pipeline = nullptr;
        /// 그 파이프라인의 기술(src/scene/lit.yrpipe 또는 lit_quantized.yrpipe — 정점 꼴이 파이프라인과 같은 것).
        const PipelineDescriptor* descriptor = nullptr;
    };

    /// AssetLoader<LitMaterial> 의 실패 세부 값(MaterialAsset::Result 와 겹치지 않는 번호).
    enum class LitMaterialLoadResult : uint32_t {
        /// 값이 Lit 범위 밖(기본색 성분이 음수·유한하지 않음, 금속도·거칠기 0~1 밖, 방출이 음수, 법선 배율이 유한하지 않음).
        BAD_VALUE = 16,
        /// LitMaterial::create 실패(Graphics::lastResult()·lastReason()) 또는 파이프라인을 만들기 전.
        GRAPHICS = 17,
    };

    /// decode → create 사이.
    struct LitMaterialStaged {
        MaterialAsset table;
        /// LitTexture 자리마다 의존 번호(없으면 ~0u).
        uint32_t textureDeps[LIT_TEXTURE_COUNT] = { ~0u, ~0u, ~0u, ~0u };
    };

    template<> struct AssetLoader<LitMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Context = LitMaterialLoading;
        using Staged = LitMaterialStaged;

        static bool checkContext(const Context& context);
        static bool dependencies(const Context& context, const std::vector<uint8_t>& bytes, std::vector<AssetId>* out, uint32_t* detail);
        static bool decode(const Context& context, std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail);
        template<bool MT> static bool create(const Context& context, Staged&& staged, const detail::AssetDepsOf<MT>& deps, LitMaterial* out,
                                             uint32_t* detail) {
            const Texture* textures[LIT_TEXTURE_COUNT] = {};
            detail::AssetRefOf<Texture, MT> held[LIT_TEXTURE_COUNT];
            for (uint32_t s = 0; s < LIT_TEXTURE_COUNT; ++s) {
                if (staged.textureDeps[s] == ~0u) { continue; }
                held[s] = deps.template get<Texture>(staged.textureDeps[s]);
                textures[s] = held[s].get();   // 의존이 다른 T 로 만들어졌으면 비어 빈 자리(흰색·평면 법선)
            }
            return build(context, staged, textures, out, detail);
        }
        /// create 의 타입과 무관한 몸통(yr_lit_asset.cpp). textures 는 LitTexture 자리마다(nullptr 이면 빈 자리).
        static bool build(const Context& context, const Staged& staged, const Texture* const* textures, LitMaterial* out, uint32_t* detail);
        /// 고쳐 쓰기(AssetManager::reload, spec-17 T4): LitMaterial 은 옮길 수 없어(항목이 주소로 듦) 값·양면·모드·텍스처·샘플러를 setter 로
        /// 맞바꿉니다(fresh 에 옛 것이 남음 — 다시 부르면 되돌림). 하나라도 실패하면 false.
        static bool replace(const Context& context, LitMaterial* live, LitMaterial&& fresh);
    };
}

#endif // YR_LIT_ASSET_H_
