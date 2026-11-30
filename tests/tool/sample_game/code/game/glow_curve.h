#ifndef SAMPLE_GLOW_CURVE_H_
#define SAMPLE_GLOW_CURVE_H_

// 견본 굽기 단위 game 의 C++ 공개 헤더(spec-37 JIb): 생성기가 clang 으로 읽어 스텁을 만들고, 스크립트(parts/glow.yrs)는 이 타입을 불투명하게
// (@transient 멤버로) 씁니다.

namespace sample {

    /// 0~1 을 lo~hi 로 옮기는 곧은 곡선.
    struct GlowCurve {
        float lo = 0;
        float hi = 1;
        float at(float t) const { return lo + (hi - lo) * t; }
    };
}

#endif // SAMPLE_GLOW_CURVE_H_
