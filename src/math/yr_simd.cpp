#include "yr_simd.h"
#include "../core/yr_app.h"
#include "../core/yr_log.h"

#include <cmath>

#if defined(YR_SIMD_SSE2)
#   include <emmintrin.h>
#elif defined(YR_SIMD_NEON)
#   include <arm_neon.h>
#endif

namespace yr::simd {

    namespace {
        void mulAddScalar(float* out, const float* a, const float* b, const float* c, size_t n) {
            for (size_t i = 0; i < n; ++i) { out[i] = a[i] * b[i] + c[i]; }
        }

#if defined(YR_SIMD_SSE2)
        // x86-64 기본·웹(wasm SIMD128). FMA 가 없는 단계라 곱한 뒤 더합니다.
        void mulAddSse2(float* out, const float* a, const float* b, const float* c, size_t n) {
            size_t i = 0;
            for (; i + 4 <= n; i += 4) {
                const __m128 r = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i)), _mm_loadu_ps(c + i));
                _mm_storeu_ps(out + i, r);
            }
            mulAddScalar(out + i, a + i, b + i, c + i, n - i);
        }
#endif

#if defined(YR_SIMD_NEON)
        void mulAddNeon(float* out, const float* a, const float* b, const float* c, size_t n) {
            size_t i = 0;
            for (; i + 4 <= n; i += 4) {
                vst1q_f32(out + i, vfmaq_f32(vld1q_f32(c + i), vld1q_f32(a + i), vld1q_f32(b + i)));
            }
            for (; i < n; ++i) { out[i] = std::fma(a[i], b[i], c[i]); }   // 꼬리도 FMA 로 맞춤
        }
#endif
    }

    void mulAdd(float* out, const float* a, const float* b, const float* c, size_t n) {
        switch (Context::hardware.simd) {
#if defined(YR_SIMD_X86_DISPATCH)
        case SimdLevel::AVX2:
            detail::mulAddAvx2(out, a, b, c, n);
            return;
#endif
#if defined(YR_SIMD_SSE2)
        case SimdLevel::SSE2:
        case SimdLevel::SSE3:
        case SimdLevel::SSSE3:
        case SimdLevel::SSE4_1:
        case SimdLevel::SSE4_2:
        case SimdLevel::AVX:
            mulAddSse2(out, a, b, c, n);
            return;
#endif
#if defined(YR_SIMD_NEON)
        case SimdLevel::NEON:
            mulAddNeon(out, a, b, c, n);
            return;
#endif
        case SimdLevel::NONE:
            mulAddScalar(out, a, b, c, n);
            return;
        default:
            break;
        }
        // 이 타겟에서 나올 수 없는 단계. 결과는 맞게 스칼라로 냅니다.
        YR_DEBUG_ALERT("SIMD level not built for this target", int(Context::hardware.simd));
        mulAddScalar(out, a, b, c, n);
    }
}
