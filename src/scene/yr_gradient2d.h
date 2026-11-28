#ifndef YR_GRADIENT2D_H_
#define YR_GRADIENT2D_H_

// 2D 그라디언트 채움(spec-31 OS3a): 머티리얼 하나에 색 띠 하나(ShapeMaterial·PolylineMaterial·PolygonMaterial::setGradient, yr_shape2d.h).
// 그래픽스를 부르지 않습니다(colorAt 은 GPU 없이 단위 시험).
//
//   좌표   항목의 지역 좌표(묶음 안 모든 도형이 같은 띠를 나눔). y 아래(2D 씬과 같음).
//   종류   LINEAR  a = 시작점, b = 끝점(t = 0 → 1). a == b 는 안 됨.
//          RADIAL  a = 가운데, b = 반지름(x·y 축 따로 — 타원). t = |(p − a) / b|. 반지름은 양수.
//          ANGULAR a = 가운데, b.x = 시작 각(라디안, y 아래라 양의 쪽은 화면에서 시계 방향). t = 시작 각에서 시계 방향으로 돈 비율(0 ~ 1).
//   퍼짐   t 가 [0, 1] 밖일 때: PAD 끝 색 유지, REPEAT 되풀이, REFLECT 거울(0→1→0…). ANGULAR 는 늘 [0, 1).
//   멈춤   stopCount(1 ~ MAX_STOPS)개의 위치 stops(0 ~ 1, 줄지 않는 차례 — 같은 위치 둘은 뚝 끊김)와 색 colors(RGBA8, 0xAABBGGRR,
//          곱하지 않은 알파). 첫 멈춤 앞은 첫 색, 끝 멈춤 뒤는 끝 색. 사이는 미리 곱한 알파로 선형 보간(투명 멈춤에 검은 테가 없음),
//          값은 주어진 그대로(sRGB 상 값, CSS 와 같음).
//   결과   도형 색 × 띠 색(SDF 도형은 채움에만 — 테두리는 그대로). colorAt 은 셰이더(sprite/gradient.glsl)와 같은 식입니다.

#include "../math/yr_math.h"

#include <cstdint>

namespace yr {
    enum class GradientKind : uint8_t { LINEAR, RADIAL, ANGULAR };
    enum class GradientSpread : uint8_t { PAD, REPEAT, REFLECT };

    struct Gradient2D {
        static constexpr uint32_t MAX_STOPS = 8;

        GradientKind kind = GradientKind::LINEAR;
        GradientSpread spread = GradientSpread::PAD;
        /// 머리말 "종류".
        vec2 a{ 0, 0 };
        vec2 b{ 1, 0 };
        uint32_t stopCount = 2;
        float stops[MAX_STOPS] = { 0.0f, 1.0f };
        uint32_t colors[MAX_STOPS] = { 0xFF000000u, 0xFFFFFFFFu };

        /// 값이 맞는지(종류·퍼짐 범위, 멈춤 수, 위치가 유한·0~1·줄지 않음, LINEAR 의 두 점이 다름, RADIAL 반지름 양수, 모두 유한).
        bool isValid() const noexcept;
        /// 지역 점 p 의 띠 색(미리 곱한 알파, 0 ~ 1). 맞지 않는 값이면 (0, 0, 0, 0).
        vec4 colorAt(const vec2& p) const noexcept;
    };

    namespace detail {
        /// 셰이더 블록의 그라디언트 칸 수(vec4): 종류별 매개 하나, (종류, 퍼짐, 멈춤 수, 0) 하나, 위치 둘, 구간 역폭 둘, 미리 곱한 색 여덟.
        constexpr uint32_t GRADIENT_VECTORS = 14;
        /// g 를 블록 칸으로(맞지 않으면 false). colorAt 과 셰이더가 같은 칸을 읽습니다.
        bool packGradient(const Gradient2D& g, vec4 out[GRADIENT_VECTORS]) noexcept;
    }
}

#endif // YR_GRADIENT2D_H_
