#ifndef YR_SIMD_H_
#define YR_SIMD_H_

// SIMD 묶음 커널. 호출마다 Context::hardware.simd 를 보고 구현을 고릅니다(yr_hardware.h).
// 디스패치는 호출 하나에 분기 하나라, 원소 몇 개짜리 작은 연산이 아니라 배열을 통째로 다루는 커널에만 씁니다.
//
// 이 헤더는 단계별 cpp(yr_simd_avx2.cpp 등)도 포함하므로 **선언만** 둡니다. inline 함수·템플릿을 넣으면 그 단계로
// 컴파일된 사본이 링크에서 대표로 뽑혀 낮은 단계 CPU 에서 죽을 수 있습니다.

#include <cstddef>

namespace yr::simd {

    /// out[i] = a[i] * b[i] + c[i]  (i < n). 정렬은 필요 없습니다.
    /// out 은 a·b·c 중 어느 것과 같은 자리여도 되지만(제자리), 어긋나게 겹치면 안 됩니다.
    /// SSE2 단계·SIMD 없음은 곱한 뒤 더하며(반올림 두 번), AVX2·NEON 은 FMA(한 번)라 끝자리가 다를 수 있습니다.
    void mulAdd(float* out, const float* a, const float* b, const float* c, size_t n);

    namespace detail {
        // 단계별 cpp 에 있는 구현. 디스패치(yr_simd.cpp)만 부릅니다.
        void mulAddAvx2(float* out, const float* a, const float* b, const float* c, size_t n);
    }
}

#endif // YR_SIMD_H_
