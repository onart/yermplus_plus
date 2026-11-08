#ifndef YR_MATERIAL_ASSET_H_
#define YR_MATERIAL_ASSET_H_

// 머티리얼 속성 표(.yrmat, 꼴은 yr_material_format.h)의 애셋(spec-07b K6c Q7). 불변 속성 표이고 GPU 객체가 아닙니다. 텍스처를 부르지
// 않습니다(값에 구운 텍스처의 가상 경로만 있음). 키로 질의하고, 없으면 없음(nullptr)입니다.
//
//   assets.addLoader<MaterialAsset>();
//   assets.load<MaterialAsset>("model/materials/0_body", [](AssetRef<MaterialAsset> m, AssetLoadResult r, uint32_t detail) {
//       if (const MaterialProperty* p = m ? m->find("baseColorFactor") : nullptr) { ... p->number ... }   // detail 은 MaterialAsset::Result
//   });
//
// 표를 Material 로 만드는 것은 변환기입니다. 빌트인은 Lit 변환기(AssetLoader<LitMaterial>, scene/yr_lit_asset.h)이고, 사용자 파이프라인은
// 이 표를 받아 자기 변환기를 직접 부릅니다. 엔진이 머티리얼마다 변환기를 고르지 않습니다.

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "yr_asset_manager.h"
#include "yr_material_format.h"

namespace yr {

    /// TEXTURE 값(MaterialFileTexture 를 푼 것).
    struct MaterialTexture {
        /// 구운 KTX2 의 TEXTURE 애셋 가상 경로. 굽지 않았으면(쓰는 기술에 없는 키) 빈 문자열.
        std::string path;
        /// 원본 이미지 이름(알림·도구용).
        std::string source;
        bool baked = false;
        /// sRGB 로 구움(baked 일 때만 뜻이 있음).
        bool srgb = false;
        /// KHR_texture_transform 이 있음.
        bool transform = false;
        /// uv 칸(glTF texCoord).
        uint32_t texCoord = 0;
        /// glTF 샘플러 값(MaterialFileFilter·MaterialFileWrap, 0 은 지정 없음).
        uint32_t magFilter = 0, minFilter = 0, wrapS = MATERIAL_WRAP_REPEAT, wrapT = MATERIAL_WRAP_REPEAT;
        float offset[2] = { 0, 0 };
        float rotation = 0;
        float scale[2] = { 1, 1 };
        uint32_t transformTexCoord = 0;
    };

    /// 속성 하나.
    struct MaterialProperty {
        std::string key;
        MaterialValueType type = MaterialValueType::FLOAT;
        /// FLOAT·VEC2~4 의 성분(쓰지 않는 칸 0).
        float number[4] = { 0, 0, 0, 0 };
        /// INT 의 값, BOOL 이면 0·1.
        int32_t integer = 0;
        /// STRING 의 값.
        std::string text;
        /// TEXTURE 면 MaterialAsset::texture 번호.
        uint32_t texture = 0;
    };

    class MaterialAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// 머리·표·글자 칸이 파일보다 김.
            TRUNCATED,
            /// .yrmat 식별자가 아님.
            BAD_MAGIC,
            /// 모르는 형식 판. 다시 굽습니다.
            BAD_VERSION,
            /// 값이 맞지 않음(키가 사전순이 아님·겹침, 모르는 타입, 글자 칸 밖, 텍스처 번호 밖, 불이 0·1 밖, 굽기 표시와 경로가 어긋남,
            /// 모르는 텍스처 표시, 파일이 내용보다 김 등).
            CORRUPT,
        };

        MaterialAsset() = default;

        /// 바이트를 검사해 표를 꺼냅니다. 아무 스레드에서나 됩니다. 실패하면 out 은 그대로입니다.
        static Result open(const uint8_t* data, size_t size, MaterialAsset* out);

        /// 그 키의 속성. 없으면 nullptr(이분 탐색, 키는 바이트 사전순).
        const MaterialProperty* find(const char* key) const noexcept;
        /// TEXTURE 속성 key 의 텍스처. 없거나 TEXTURE 가 아니면 nullptr.
        const MaterialTexture* findTexture(const char* key) const noexcept;

        uint32_t propertyCount() const noexcept { return uint32_t(properties_.size()); }
        /// 키 사전순.
        const MaterialProperty& property(uint32_t i) const noexcept { return properties_[i]; }
        uint32_t textureCount() const noexcept { return uint32_t(textures_.size()); }
        const MaterialTexture& texture(uint32_t i) const noexcept { return textures_[i]; }

    private:
        std::vector<MaterialProperty> properties_;
        std::vector<MaterialTexture> textures_;
    };

    /// 실패의 세부 값은 MaterialAsset::Result.
    template<> struct AssetLoader<MaterialAsset> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = MaterialAsset;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const MaterialAsset::Result r = MaterialAsset::open(bytes.data(), bytes.size(), out);
            *detail = uint32_t(r);
            return r == MaterialAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, MaterialAsset* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_MATERIAL_ASSET_H_
