#ifndef YR_MASK2D_H_
#define YR_MASK2D_H_

// 2D 알파 마스크(spec-31 OS3c): 텍스처 하나를 월드 위 사각형에 깔고, 2D 빌트인의 결과 알파(도형 셋은 미리 곱한 색 전체)에 그 값을
// 곱합니다. 머티리얼마다 setMask(const Mask2D*) — ShapeMaterial·PolylineMaterial·PolygonMaterial(yr_shape2d.h)·SpriteMaterial(yr_sprite.h)·
// NineSliceMaterial(yr_nine_slice.h)·TileMaterial(yr_tile_map.h)·GlyphMaterial(font/yr_glyph_run.h). 켜면 *_mask 셰이더 변형을 씁니다.
// 이 파일은 그래픽스를 부르지 않습니다(maskUv 는 GPU 없이 단위 시험).
//
//   사상   worldToMask: 월드 점 p → 마스크 uv = (e0·x + e4·y + e8, e1·x + e5·y + e9)(cmat3 의 앞 두 행, 열 우선 entry). uv 가 [0, 1] 밖이면
//          값 0 입니다(invert 면 1). fromRect 는 월드 AABB 를 uv (0, 0)–(1, 1) 에 맞춥니다(y 아래라 사각의 위가 v 0).
//   값     channel 의 성분(RED 또는 ALPHA). invert 면 1 − 값. 표본의 샘플러는 머리말 "샘플러".
//   동적   앱이 그린 렌더 타깃 텍스처를 그대로 씁니다(화면 크기 타깃이면 사상은 카메라 역 — 화면 픽셀 → uv).
//   샘플러 도형 셋(ShapeMaterial·PolylineMaterial·PolygonMaterial)은 sampler 를 씁니다(nullptr 이면 마스크 텍스처의 기본 샘플러).
//          스프라이트·9-slice·타일·글자는 색 텍스처와 마스크를 한 세트의 텍스처 배열로 묶고 샘플러 하나를 나눕니다 — 세트마다 타입 하나
//          규칙에서 GL·GLES·WebGL 이 샘플러 배열을 결합 샘플러로 옮기지 못해서입니다(yr_shaderc). 그래서 거기서는 sampler 를 보지 않고
//          색 쪽 샘플러(setTexture 의 것, 없으면 SamplerCreationOptions{} — 텍스처 자신의 기본 샘플러가 아님, 글자는 LINEAR)로 마스크도 읽습니다.
//   수명   머티리얼은 텍스처·샘플러 핸들을 복사해 쥡니다(Mask2D 는 setMask 동안만 살아 있으면 됨).

#include "../math/yr_math.h"
#include "../math/yr_volume.h"

#include <cstdint>

namespace yr {
    class Texture;
    class Sampler;

    enum class MaskChannel : uint8_t { RED, ALPHA };

    struct Mask2D {
        const Texture* texture = nullptr;
        const Sampler* sampler = nullptr;
        /// 월드 → 마스크 uv(머리말 "사상"). 기본 항등.
        cmat3 worldToMask;
        MaskChannel channel = MaskChannel::ALPHA;
        bool invert = false;

        /// world(월드 AABB, 넓이 있음)를 uv (0, 0)–(1, 1) 에 맞춘 마스크. 넓이가 없으면 사상은 항등입니다.
        static Mask2D fromRect(const Texture* texture, const Sampler* sampler, const AABB2D& world);
        /// 월드 점의 마스크 uv(셰이더와 같은 식).
        vec2 maskUv(const vec2& world) const noexcept;
        /// 텍스처가 있고 사상이 유한하며 채널이 범위 안인지.
        bool isValid() const noexcept;
    };

    namespace detail {
        /// 셰이더 블록의 마스크 칸 수(vec4): u 행, v 행, (채널, 뒤집기, 0, 0).
        constexpr uint32_t MASK_VECTORS = 3;
        void packMask(const Mask2D& m, vec4 out[MASK_VECTORS]) noexcept;
    }
}

#endif // YR_MASK2D_H_
