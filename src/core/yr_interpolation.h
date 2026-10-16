#ifndef YR_INTERPOLATION_H_
#define YR_INTERPOLATION_H_

// 띄엄띄엄 있는 표본 사이를 메우는 식. 오디오 샘플링(재생 비율)과 앞으로의 애니메이션 등이 같이 씁니다.
// 멤버의 뜻은 여기서 고정하고, 어떤 멤버를 받는지는 쓰는 쪽이 각자 문서에 적습니다.
// 식이 다른 것(예: 키마다 기울기를 든 Hermite, 앞 키를 붙드는 계단)은 같은 이름에 얹지 말고 멤버를 새로 둡니다.

namespace yr {

    enum class Interpolation {
        /// 가까운 쪽 표본(t < 0.5 면 p1, 아니면 p2). 가장 싸고 계단이 집니다.
        NEAREST,
        /// p1 과 p2 사이 직선.
        LINEAR,
        /// p0 ~ p3 을 지나는 3차 곡선(Catmull-Rom). 기울기는 이웃에서 정해집니다.
        CUBIC,
    };

    /// p1 과 p2 사이 t(0 이상 1 미만) 위치의 값. p0 은 p1 앞, p3 은 p2 뒤 표본이며 식이 쓰지 않는 탭에는 아무 값이나 넘겨도 됩니다.
    /// t == 0 이면 셋 다 정확히 p1 입니다. 열거형에 없는 값이면 0.
    template<Interpolation I>
    constexpr float interpolate([[maybe_unused]] float p0, float p1, float p2, [[maybe_unused]] float p3, float t) {
        if constexpr (I == Interpolation::NEAREST) {
            return t < 0.5f ? p1 : p2;
        }
        else if constexpr (I == Interpolation::LINEAR) {
            return p1 + (p2 - p1) * t;
        }
        else if constexpr (I == Interpolation::CUBIC) {
            return p1 + 0.5f * t * ((p2 - p0) + t * ((2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) + t * (3.0f * (p1 - p2) + p3 - p0)));
        }
        else {
            return 0.0f;   // 열거형에 없는 값
        }
    }
}

#endif // YR_INTERPOLATION_H_
