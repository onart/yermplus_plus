// AVX2 단계 구현. yr_apply_simd_flags 가 이 파일만 AVX2·FMA 플래그로 컴파일합니다.
// 여기서는 이 파일 안의 함수와 intrinsic 만 씁니다(yr_simd.h 참고).
#include "yr_simd.h"
#include "../core/yr_hardware.h"

#if defined(YR_SIMD_X86_DISPATCH)
#   include <immintrin.h>

namespace yr::simd::detail {

    void mulAddAvx2(float* out, const float* a, const float* b, const float* c, size_t n) {
        size_t i = 0;
        for (; i + 8 <= n; i += 8) {
            const __m256 r = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), _mm256_loadu_ps(c + i));
            _mm256_storeu_ps(out + i, r);
        }
        if (i + 4 <= n) {
            _mm_storeu_ps(out + i, _mm_fmadd_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i), _mm_loadu_ps(c + i)));
            i += 4;
        }
        // 꼬리도 FMA 로(컴파일러의 곱셈·덧셈 합치기 여부에 맡기지 않음)
        for (; i < n; ++i) {
            out[i] = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a[i]), _mm_set_ss(b[i]), _mm_set_ss(c[i])));
        }
    }
}

#endif
