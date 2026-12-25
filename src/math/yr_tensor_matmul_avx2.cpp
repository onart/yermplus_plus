// 텐서 행렬 곱(spec-13 A2) AVX2 + FMA 마이크로 커널. yr_apply_simd_flags 가 이 파일만 AVX2·FMA 플래그로 컴파일합니다.
// 여기서는 이 파일 안의 함수와 intrinsic 만 씁니다(yr_tensor.h 의 inline 함수는 쓰지 않음, yr_tensor_avx2.cpp 와 같은 까닭).
#include "yr_tensor.h"
#include "../core/yr_hardware.h"

#if defined(YR_SIMD_X86_DISPATCH)
#   include <immintrin.h>

#if defined(__clang__)
#   pragma clang fp contract(off)
#endif

namespace yr::detail {

    namespace {
        // 6 × 16 타일: 누산기 12 개(행마다 8 칸 둘) + B 둘 + A 방송 하나 = ymm 15 개.
        void microAvx2(const float* a, const float* b, size_t kc, float* c, size_t ldc, bool accumulate) {
            __m256 c00, c01, c10, c11, c20, c21, c30, c31, c40, c41, c50, c51;
            if (accumulate) {
                c00 = _mm256_loadu_ps(c);           c01 = _mm256_loadu_ps(c + 8);
                c10 = _mm256_loadu_ps(c + ldc);     c11 = _mm256_loadu_ps(c + ldc + 8);
                c20 = _mm256_loadu_ps(c + 2 * ldc); c21 = _mm256_loadu_ps(c + 2 * ldc + 8);
                c30 = _mm256_loadu_ps(c + 3 * ldc); c31 = _mm256_loadu_ps(c + 3 * ldc + 8);
                c40 = _mm256_loadu_ps(c + 4 * ldc); c41 = _mm256_loadu_ps(c + 4 * ldc + 8);
                c50 = _mm256_loadu_ps(c + 5 * ldc); c51 = _mm256_loadu_ps(c + 5 * ldc + 8);
            }
            else {
                c00 = c01 = c10 = c11 = c20 = c21 = c30 = c31 = c40 = c41 = c50 = c51 = _mm256_setzero_ps();
            }
            for (size_t k = 0; k < kc; ++k) {
                const __m256 b0 = _mm256_loadu_ps(b + k * 16);
                const __m256 b1 = _mm256_loadu_ps(b + k * 16 + 8);
                const float* ak = a + k * 6;
                __m256 av = _mm256_broadcast_ss(ak);
                c00 = _mm256_fmadd_ps(av, b0, c00); c01 = _mm256_fmadd_ps(av, b1, c01);
                av = _mm256_broadcast_ss(ak + 1);
                c10 = _mm256_fmadd_ps(av, b0, c10); c11 = _mm256_fmadd_ps(av, b1, c11);
                av = _mm256_broadcast_ss(ak + 2);
                c20 = _mm256_fmadd_ps(av, b0, c20); c21 = _mm256_fmadd_ps(av, b1, c21);
                av = _mm256_broadcast_ss(ak + 3);
                c30 = _mm256_fmadd_ps(av, b0, c30); c31 = _mm256_fmadd_ps(av, b1, c31);
                av = _mm256_broadcast_ss(ak + 4);
                c40 = _mm256_fmadd_ps(av, b0, c40); c41 = _mm256_fmadd_ps(av, b1, c41);
                av = _mm256_broadcast_ss(ak + 5);
                c50 = _mm256_fmadd_ps(av, b0, c50); c51 = _mm256_fmadd_ps(av, b1, c51);
            }
            _mm256_storeu_ps(c, c00);           _mm256_storeu_ps(c + 8, c01);
            _mm256_storeu_ps(c + ldc, c10);     _mm256_storeu_ps(c + ldc + 8, c11);
            _mm256_storeu_ps(c + 2 * ldc, c20); _mm256_storeu_ps(c + 2 * ldc + 8, c21);
            _mm256_storeu_ps(c + 3 * ldc, c30); _mm256_storeu_ps(c + 3 * ldc + 8, c31);
            _mm256_storeu_ps(c + 4 * ldc, c40); _mm256_storeu_ps(c + 4 * ldc + 8, c41);
            _mm256_storeu_ps(c + 5 * ldc, c50); _mm256_storeu_ps(c + 5 * ldc + 8, c51);
        }
    }

    const TensorMatmulKernel TENSOR_MATMUL_AVX2 = { 6, 16, microAvx2 };
}

#endif
