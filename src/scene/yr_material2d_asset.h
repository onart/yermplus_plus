#ifndef YR_MATERIAL2D_ASSET_H_
#define YR_MATERIAL2D_ASSET_H_

// 2D 머티리얼 애셋(spec-53 J2D-1, 축 5): 2D 빌트인 머티리얼의 종류·모드·공용 매개변수를 적은 JSON 텍스트(.yrmat2d, 애셋 종류
// MATERIAL_2D — 굽지 않고 팩에 그대로)입니다. 색 텍스처는 없습니다(그리는 대상은 장 부품이 따로 듦). LIT 의 빛 입력 텍스처(법선·높이·
// 스페큘러)만 경로로 적습니다(J2D-4 — 색 텍스처와 uv 를 같이 쓰므로 그 그림 전용 머티리얼이 됨). GPU 객체가 아니고, 실제 머티리얼은
// 장 맥락(StageScene2DContext, yr_stage_scene2d.h)이 (머티리얼, 대상) 짝마다 하나 만들어 나눕니다.
//
//   {
//     "kind": "sprite",            // sprite · nineslice · shape · polyline · polygon · tile · text
//     "mode": "BLENDED",           // SOLID · BLENDED · LIT · PMA (없으면 BLENDED)
//     "color": [1, 1, 1, 1],       // 선형 RGBA, 대상 색에 곱함(없으면 1 1 1 1)
//     "height": 0,                 // LIT: 바닥 높이(월드 단위, 없으면 0)
//     "heightScale": 1,            // LIT: 높이 텍스처 배율(sprite·nineslice·tile 만, 없으면 1)
//     "specular": [0.5, 0.04],     // LIT: 거칠기·세기(0~1, 없으면 0.5 0.04)
//     "snap": true,                // text: 정수 픽셀 스냅(없으면 글꼴 굽기의 기본)
//     "filter": "NEAREST",         // sprite·nineslice·tile: LINEAR(텍스처 기본 샘플러)·NEAREST(픽셀 아트, J2D-2). 없으면 LINEAR
//     "normalTexture": "tex/hero_n",   // LIT sprite·nineslice·tile: 빛 입력 텍스처(애셋 경로, 의존 — SpriteMaterial::setLightTextures 의
//     "heightTexture": "tex/hero_h",   //   법선·높이·스페큘러). 없으면 그 칸 없음(J2D-4)
//     "specularTexture": "tex/hero_s"
//   }
//
//   커스텀     {"kind": "sprite", "custom": "materials/toon"} — 빌트인 대신 윗단 형식(StageScene2DContext::registerParts<M>, 첫 후보
//              DataMaterial)의 머티리얼 애셋을 씁니다(J2D-4). kind 와 custom 밖의 칸은 함께 적지 못합니다(BAD_VALUE). 텍스처는 그 형식의
//              것이고(부품의 그리는 대상을 넣지 않음) 짝 캐시를 쓰지 않습니다. 이 애셋은 경로만 들고, 받기는 장의 머티리얼 칸이 합니다.
//
//   종류·모드  sprite·nineslice·tile 은 SOLID·BLENDED·LIT·PMA(미리 곱한 알파 텍스처), shape·polyline·polygon 은 BLENDED·LIT(미리 곱한 블렌드 하나 + setLit),
//              text 는 BLENDED 만입니다. 맞지 않는 짝은 BAD_MODE 입니다.
//   칸         모르는 칸은 NOT_OBJECT, LIT 칸(height·heightScale·specular)을 LIT 아닌 모드에·heightScale 을 도형 종류에·snap 을 text 아닌
//              종류에·filter 와 *Texture 를 텍스처 없는 종류에 적으면 BAD_VALUE 입니다(쓰이지 않는 값을 조용히 버리지 않음).
//              *Texture 는 LIT 에만, 빈 문자열이 아닌 문자열이어야 합니다.
//   빌트인     "yr:<종류>-<모드>"(yr:sprite-blended · yr:shape-lit · yr:text-blended …, 모드는 소문자) 경로는 관리자에 주문하지 않고
//              builtin() 의 정적 애셋을 씁니다(나머지 칸은 기본값). 장의 머티리얼 칸이 비면 그 종류의 "<종류>-blended" 입니다.
//   스레드     parse 는 작업 스레드, builtin 은 어느 스레드에서나. 다 만든 뒤에는 읽기만.
//
// 실패의 세부 값: 낮은 8 비트가 Result, 그 위가 JSON 문법 오류의 줄(1 부터, 그 밖은 0).

#include <cstddef>
#include <cstdint>
#include <utility>
#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "../math/yr_math.h"
#include "yr_sprite.h"

namespace yr {

    /// 2D 빌트인 머티리얼의 종류(실제 머티리얼 클래스 하나씩).
    enum class Material2DKind : uint8_t {
        /// SpriteMaterial.
        SPRITE,
        /// NineSliceMaterial.
        NINE_SLICE,
        /// ShapeMaterial(SDF 도형).
        SHAPE,
        /// PolylineMaterial.
        POLYLINE,
        /// PolygonMaterial.
        POLYGON,
        /// TileMaterial.
        TILE,
        /// GlyphMaterial(글자).
        TEXT,
    };
    constexpr uint32_t MATERIAL2D_KIND_COUNT = 7;

    /// 2D 머티리얼 애셋 하나.
    class Material2DAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위가 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// kind 가 없거나 모르는 이름.
            BAD_KIND,
            /// mode 가 모르는 이름이거나 종류와 맞지 않음.
            BAD_MODE,
            /// 값의 꼴·범위가 틀림(color 는 유한한 수 넷, height·heightScale 은 유한한 수, specular 는 0~1 수 둘, snap 은 불,
            /// filter 는 LINEAR·NEAREST),
            /// 또는 그 종류·모드에서 쓰이지 않는 칸.
            BAD_VALUE,
            /// 빛 입력 텍스처 의존을 얻지 못함(로더 create, J2D-4).
            TEXTURE_DEPENDENCY,
            /// mode 가 LIT 인데 2D 라이트 모듈을 짓지 않은 판(빌드 옵션 YERM_LIGHT2D OFF, 코드 정의 YR_LIGHT2D).
            NOT_BUILT,
        };

        /// 빌트인 경로 앞머리.
        static constexpr const char* PREFIX = "yr:";

        /// JSON 을 읽습니다. 실패하면 out 을 기본값으로 두고 line 이 있으면 JSON 문법 오류의 줄을 넣습니다(그 밖은 0).
        static Result parse(const char* text, size_t size, Material2DAsset* out, uint32_t* line);
        /// 빌트인 경로("yr:<종류>-<모드>")의 정적 애셋. 모르는 경로면 nullptr. 프로세스 수명입니다.
        static const Material2DAsset* builtin(StringView path);
        /// 종류의 기본 빌트인(<종류>-blended). 범위 밖 종류면 nullptr.
        static const Material2DAsset* defaultFor(Material2DKind kind);
        /// 종류·모드 짝이 되는지.
        static bool supports(Material2DKind kind, SpriteMode mode);
        /// 종류의 파일 이름(sprite·nineslice …). 범위 밖이면 "".
        static const char* kindName(Material2DKind kind);

        Material2DKind kind = Material2DKind::SPRITE;
        SpriteMode mode = SpriteMode::BLENDED;
        vec4 color{ 1, 1, 1, 1 };
        float height = 0.0f;
        float heightScale = 1.0f;
        float roughness = 0.5f;
        float specularIntensity = 0.04f;
        /// text: snap 칸을 적었는지와 그 값(안 적었으면 글꼴 굽기의 기본).
        bool snapSet = false;
        bool snap = false;
        /// sprite·nineslice·tile: NEAREST 샘플러로 읽음(filter 칸). 거짓이면 텍스처의 기본 샘플러.
        bool nearest = false;

        /// LIT 빛 입력 텍스처 칸 수와 차례(setLightTextures 의 인자 차례).
        static constexpr uint32_t LIGHT_TEXTURES = 3;
        enum LightTexture : uint32_t { NORMAL, HEIGHT, SPECULAR };
        /// 빛 입력 텍스처 경로(빈 것은 없음). 의존은 빈 것이 아닌 것만 이 차례로.
        String lightPaths[LIGHT_TEXTURES];
        /// 불러온 빛 입력 텍스처(없으면 nullptr, 로더 create 가 채움)와 그 의존 핸들.
        const Texture* lightTextures[LIGHT_TEXTURES] = {};
        UniquePtr<detail::ErasedRef> lightRefs[LIGHT_TEXTURES];

        /// 의존(빈 것이 아닌 빛 입력 텍스처 경로, LIGHT_TEXTURES 차례).
        void dependencies(Array<AssetId>* out) const;
        /// 커스텀 머티리얼 경로(custom 칸, 비면 빌트인).
        String customPath;

        /// 빛 입력 텍스처를 하나라도 적었는지.
        bool hasLightTextures() const noexcept;
    };

    template<> struct AssetLoader<Material2DAsset> {
        static constexpr AssetType TYPE = AssetType::MATERIAL_2D;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = Material2DAsset;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            Material2DAsset a;
            uint32_t line = 0;
            const Material2DAsset::Result r = Material2DAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &a, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != Material2DAsset::Result::OK) { return false; }
            a.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const Material2DAsset::Result r = Material2DAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == Material2DAsset::Result::OK;
        }
        /// 빛 입력 텍스처 의존이 비었으면(다른 T·불러오기 실패) false(세부 TEXTURE_DEPENDENCY).
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, Material2DAsset* out, uint32_t* detail) {
            *out = std::move(staged);
            uint32_t d = 0;
            for (uint32_t i = 0; i < Material2DAsset::LIGHT_TEXTURES; ++i) {
                if (out->lightPaths[i].empty()) { continue; }
                auto t = deps.template get<Texture>(d++);
                out->lightTextures[i] = t.get();
                if (!out->lightTextures[i]) {
                    *detail = uint32_t(Material2DAsset::Result::TEXTURE_DEPENDENCY);
                    return false;
                }
                out->lightRefs[i] = UniquePtr<detail::ErasedRef>(new detail::RefHolder<Texture, MT>(std::move(t)));
            }
            return true;
        }
    };
}

#endif // YR_MATERIAL2D_ASSET_H_
