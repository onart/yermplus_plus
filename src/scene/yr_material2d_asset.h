#ifndef YR_MATERIAL2D_ASSET_H_
#define YR_MATERIAL2D_ASSET_H_

// 2D 머티리얼 애셋(spec-53 J2D-1, 축 5): 2D 빌트인 머티리얼의 종류·모드·공용 매개변수를 적은 JSON 텍스트(.yrmat2d, 애셋 종류
// MATERIAL_2D — 굽지 않고 팩에 그대로)입니다. 텍스처는 없습니다(그리는 대상은 장 부품이 따로 듦). GPU 객체가 아니고, 실제 머티리얼은
// 장 맥락(StageScene2DContext, yr_stage_scene2d.h)이 (머티리얼, 대상) 짝마다 하나 만들어 나눕니다.
//
//   {
//     "kind": "sprite",            // sprite · nineslice · shape · polyline · polygon · tile · text
//     "mode": "BLENDED",           // SOLID · BLENDED · LIT (없으면 BLENDED)
//     "color": [1, 1, 1, 1],       // 선형 RGBA, 대상 색에 곱함(없으면 1 1 1 1)
//     "height": 0,                 // LIT: 바닥 높이(월드 단위, 없으면 0)
//     "heightScale": 1,            // LIT: 높이 텍스처 배율(sprite·nineslice·tile 만, 없으면 1)
//     "specular": [0.5, 0.04],     // LIT: 거칠기·세기(0~1, 없으면 0.5 0.04)
//     "snap": true,                // text: 정수 픽셀 스냅(없으면 글꼴 굽기의 기본)
//     "filter": "NEAREST"          // sprite·nineslice·tile: LINEAR(텍스처 기본 샘플러)·NEAREST(픽셀 아트, J2D-2). 없으면 LINEAR
//   }
//
//   종류·모드  sprite·nineslice·tile 은 SOLID·BLENDED·LIT, shape·polyline·polygon 은 BLENDED·LIT(미리 곱한 블렌드 하나 + setLit),
//              text 는 BLENDED 만입니다. 맞지 않는 짝은 BAD_MODE 입니다.
//   칸         모르는 칸은 NOT_OBJECT, LIT 칸(height·heightScale·specular)을 LIT 아닌 모드에·heightScale 을 도형 종류에·snap 을 text 아닌
//              종류에·filter 를 텍스처 없는 종류에 적으면 BAD_VALUE 입니다(쓰이지 않는 값을 조용히 버리지 않음).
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
    };

    template<> struct AssetLoader<Material2DAsset> {
        static constexpr AssetType TYPE = AssetType::MATERIAL_2D;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = Material2DAsset;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const Material2DAsset::Result r = Material2DAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == Material2DAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Material2DAsset* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_MATERIAL2D_ASSET_H_
