// 텐서(spec-13 A1) AVX2 + FMA 단계 커널. yr_apply_simd_flags 가 이 파일만 AVX2·FMA 플래그로 컴파일합니다.
// 여기서는 이 파일 안의 함수와 intrinsic 만 씁니다. yr_tensor.h 의 inline 함수(뷰·Tensor 멤버)를 부르면 그 사본이
// AVX2 로 컴파일되어 링크에서 대표로 뽑힐 수 있으므로 쓰지 않습니다(커널 표 구조체 선언만 씀).
#include "yr_tensor.h"
#include "../core/yr_hardware.h"

#if defined(YR_SIMD_X86_DISPATCH)
#   include <immintrin.h>

// 몸통·꼬리가 같은 식이 되도록 FMA 는 intrinsic 으로만 씁니다(컴파일러 합치기는 끔).
#if defined(__clang__)
#   pragma clang fp contract(off)
#endif

namespace yr::detail {

    namespace {
        // 몸통은 8 개씩, 꼬리(7 개 이하)는 스칼라입니다. fma·axpy·lerp·dot 는 꼬리도 FMA(_mm_fmadd_ss)입니다.

        void addAvx2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_add_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] + b[i]; }
        }
        void subAvx2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_sub_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] - b[i]; }
        }
        void mulAvx2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_mul_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] * b[i]; }
        }
        void divAvx2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_div_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] / b[i]; }
        }
        void minimumAvx2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_min_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] < b[i] ? a[i] : b[i]; }
        }
        void maximumAvx2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_max_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] > b[i] ? a[i] : b[i]; }
        }
        void addScalarAvx2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m256 vs = _mm256_set1_ps(s);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_add_ps(_mm256_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] + s; }
        }
        void subScalarAvx2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m256 vs = _mm256_set1_ps(s);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_sub_ps(_mm256_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] - s; }
        }
        void scalarSubAvx2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m256 vs = _mm256_set1_ps(s);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_sub_ps(vs, _mm256_loadu_ps(a + i))); }
            for (; i < end; ++i) { out[i] = s - a[i]; }
        }
        void mulScalarAvx2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m256 vs = _mm256_set1_ps(s);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_mul_ps(_mm256_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] * s; }
        }
        void divScalarAvx2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m256 vs = _mm256_set1_ps(s);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_div_ps(_mm256_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] / s; }
        }
        void scalarDivAvx2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m256 vs = _mm256_set1_ps(s);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_div_ps(vs, _mm256_loadu_ps(a + i))); }
            for (; i < end; ++i) { out[i] = s / a[i]; }
        }
        void fmaAvx2(float* out, const float* a, const float* b, const float* c, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 8 <= end; i += 8) {
                _mm256_storeu_ps(out + i, _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), _mm256_loadu_ps(c + i)));
            }
            for (; i < end; ++i) { out[i] = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a[i]), _mm_set_ss(b[i]), _mm_set_ss(c[i]))); }
        }
        void axpyAvx2(float* out, float alpha, const float* x, const float* y, size_t begin, size_t end) {
            const __m256 va = _mm256_set1_ps(alpha);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) { _mm256_storeu_ps(out + i, _mm256_fmadd_ps(va, _mm256_loadu_ps(x + i), _mm256_loadu_ps(y + i))); }
            for (; i < end; ++i) { out[i] = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(alpha), _mm_set_ss(x[i]), _mm_set_ss(y[i]))); }
        }
        void lerpAvx2(float* out, const float* a, const float* b, float t, size_t begin, size_t end) {
            const __m256 vt = _mm256_set1_ps(t);
            size_t i = begin;
            for (; i + 8 <= end; i += 8) {
                const __m256 va = _mm256_loadu_ps(a + i);
                _mm256_storeu_ps(out + i, _mm256_fmadd_ps(vt, _mm256_sub_ps(_mm256_loadu_ps(b + i), va), va));
            }
            for (; i < end; ++i) { out[i] = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(t), _mm_set_ss(b[i] - a[i]), _mm_set_ss(a[i]))); }
        }

        // 덩어리 리덕션: 누산기 넷(32 개씩) → 남은 8 개씩은 첫 누산기 → (s0 + s1) + (s2 + s3)
        // → 칸 i 와 i + 4 → (0 + 1) + (2 + 3) → 꼬리를 차례로.
        float sumChunkAvx2(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            __m256 s0 = _mm256_setzero_ps(), s1 = _mm256_setzero_ps(), s2 = _mm256_setzero_ps(), s3 = _mm256_setzero_ps();
            size_t i = 0;
            for (; i + 32 <= n; i += 32) {
                s0 = _mm256_add_ps(s0, _mm256_loadu_ps(p + i));
                s1 = _mm256_add_ps(s1, _mm256_loadu_ps(p + i + 8));
                s2 = _mm256_add_ps(s2, _mm256_loadu_ps(p + i + 16));
                s3 = _mm256_add_ps(s3, _mm256_loadu_ps(p + i + 24));
            }
            for (; i + 8 <= n; i += 8) { s0 = _mm256_add_ps(s0, _mm256_loadu_ps(p + i)); }
            s0 = _mm256_add_ps(_mm256_add_ps(s0, s1), _mm256_add_ps(s2, s3));
            const __m128 h = _mm_add_ps(_mm256_castps256_ps128(s0), _mm256_extractf128_ps(s0, 1));
            const __m128 t = _mm_add_ps(h, _mm_shuffle_ps(h, h, _MM_SHUFFLE(2, 3, 0, 1)));
            float r = _mm_cvtss_f32(_mm_add_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r += p[i]; }
            return r;
        }
        float maxChunkAvx2(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            const float inf = __builtin_huge_valf();
            __m256 m0 = _mm256_set1_ps(-inf), m1 = m0, m2 = m0, m3 = m0;
            size_t i = 0;
            for (; i + 32 <= n; i += 32) {
                m0 = _mm256_max_ps(m0, _mm256_loadu_ps(p + i));
                m1 = _mm256_max_ps(m1, _mm256_loadu_ps(p + i + 8));
                m2 = _mm256_max_ps(m2, _mm256_loadu_ps(p + i + 16));
                m3 = _mm256_max_ps(m3, _mm256_loadu_ps(p + i + 24));
            }
            for (; i + 8 <= n; i += 8) { m0 = _mm256_max_ps(m0, _mm256_loadu_ps(p + i)); }
            m0 = _mm256_max_ps(_mm256_max_ps(m0, m1), _mm256_max_ps(m2, m3));
            const __m128 h = _mm_max_ps(_mm256_castps256_ps128(m0), _mm256_extractf128_ps(m0, 1));
            const __m128 t = _mm_max_ps(h, _mm_shuffle_ps(h, h, _MM_SHUFFLE(2, 3, 0, 1)));
            float r = _mm_cvtss_f32(_mm_max_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r = r > p[i] ? r : p[i]; }
            return r;
        }
        float minChunkAvx2(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            const float inf = __builtin_huge_valf();
            __m256 m0 = _mm256_set1_ps(inf), m1 = m0, m2 = m0, m3 = m0;
            size_t i = 0;
            for (; i + 32 <= n; i += 32) {
                m0 = _mm256_min_ps(m0, _mm256_loadu_ps(p + i));
                m1 = _mm256_min_ps(m1, _mm256_loadu_ps(p + i + 8));
                m2 = _mm256_min_ps(m2, _mm256_loadu_ps(p + i + 16));
                m3 = _mm256_min_ps(m3, _mm256_loadu_ps(p + i + 24));
            }
            for (; i + 8 <= n; i += 8) { m0 = _mm256_min_ps(m0, _mm256_loadu_ps(p + i)); }
            m0 = _mm256_min_ps(_mm256_min_ps(m0, m1), _mm256_min_ps(m2, m3));
            const __m128 h = _mm_min_ps(_mm256_castps256_ps128(m0), _mm256_extractf128_ps(m0, 1));
            const __m128 t = _mm_min_ps(h, _mm_shuffle_ps(h, h, _MM_SHUFFLE(2, 3, 0, 1)));
            float r = _mm_cvtss_f32(_mm_min_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r = r < p[i] ? r : p[i]; }
            return r;
        }
        float dotChunkAvx2(const float* a, const float* b, size_t begin, size_t end) {
            const float* p = a + begin;
            const float* q = b + begin;
            const size_t n = end - begin;
            __m256 s0 = _mm256_setzero_ps(), s1 = _mm256_setzero_ps(), s2 = _mm256_setzero_ps(), s3 = _mm256_setzero_ps();
            size_t i = 0;
            for (; i + 32 <= n; i += 32) {
                s0 = _mm256_fmadd_ps(_mm256_loadu_ps(p + i), _mm256_loadu_ps(q + i), s0);
                s1 = _mm256_fmadd_ps(_mm256_loadu_ps(p + i + 8), _mm256_loadu_ps(q + i + 8), s1);
                s2 = _mm256_fmadd_ps(_mm256_loadu_ps(p + i + 16), _mm256_loadu_ps(q + i + 16), s2);
                s3 = _mm256_fmadd_ps(_mm256_loadu_ps(p + i + 24), _mm256_loadu_ps(q + i + 24), s3);
            }
            for (; i + 8 <= n; i += 8) { s0 = _mm256_fmadd_ps(_mm256_loadu_ps(p + i), _mm256_loadu_ps(q + i), s0); }
            s0 = _mm256_add_ps(_mm256_add_ps(s0, s1), _mm256_add_ps(s2, s3));
            const __m128 h = _mm_add_ps(_mm256_castps256_ps128(s0), _mm256_extractf128_ps(s0, 1));
            const __m128 t = _mm_add_ps(h, _mm_shuffle_ps(h, h, _MM_SHUFFLE(2, 3, 0, 1)));
            __m128 r = _mm_add_ss(t, _mm_movehl_ps(t, t));
            for (; i < n; ++i) { r = _mm_fmadd_ss(_mm_set_ss(p[i]), _mm_set_ss(q[i]), r); }
            return _mm_cvtss_f32(r);
        }

        // 축 리덕션(안쪽 > 1): 안쪽 32 개 묶음마다 k 를 끝까지 → 남은 8 개씩 → 스칼라 꼬리. 칸마다 k 순서대로 더하므로
        // 스칼라·SSE2 단계와 비트가 같습니다.
        void sumAxisAvx2(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 32 <= jEnd; j += 32) {
                __m256 s0 = _mm256_setzero_ps(), s1 = _mm256_setzero_ps(), s2 = _mm256_setzero_ps(), s3 = _mm256_setzero_ps();
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    s0 = _mm256_add_ps(s0, _mm256_loadu_ps(row));
                    s1 = _mm256_add_ps(s1, _mm256_loadu_ps(row + 8));
                    s2 = _mm256_add_ps(s2, _mm256_loadu_ps(row + 16));
                    s3 = _mm256_add_ps(s3, _mm256_loadu_ps(row + 24));
                }
                if (!first) {
                    s0 = _mm256_add_ps(_mm256_loadu_ps(out + j), s0);
                    s1 = _mm256_add_ps(_mm256_loadu_ps(out + j + 8), s1);
                    s2 = _mm256_add_ps(_mm256_loadu_ps(out + j + 16), s2);
                    s3 = _mm256_add_ps(_mm256_loadu_ps(out + j + 24), s3);
                }
                _mm256_storeu_ps(out + j, s0);
                _mm256_storeu_ps(out + j + 8, s1);
                _mm256_storeu_ps(out + j + 16, s2);
                _mm256_storeu_ps(out + j + 24, s3);
            }
            for (; j + 8 <= jEnd; j += 8) {
                __m256 s = _mm256_setzero_ps();
                for (size_t k = kBegin; k < kEnd; ++k) { s = _mm256_add_ps(s, _mm256_loadu_ps(a + k * inner + j)); }
                if (!first) { s = _mm256_add_ps(_mm256_loadu_ps(out + j), s); }
                _mm256_storeu_ps(out + j, s);
            }
            for (; j < jEnd; ++j) {
                float s = 0.0f;
                for (size_t k = kBegin; k < kEnd; ++k) { s += a[k * inner + j]; }
                out[j] = first ? s : out[j] + s;
            }
        }
        void maxAxisAvx2(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            const float inf = __builtin_huge_valf();
            size_t j = jBegin;
            for (; j + 32 <= jEnd; j += 32) {
                __m256 m0 = _mm256_set1_ps(-inf), m1 = m0, m2 = m0, m3 = m0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    m0 = _mm256_max_ps(m0, _mm256_loadu_ps(row));
                    m1 = _mm256_max_ps(m1, _mm256_loadu_ps(row + 8));
                    m2 = _mm256_max_ps(m2, _mm256_loadu_ps(row + 16));
                    m3 = _mm256_max_ps(m3, _mm256_loadu_ps(row + 24));
                }
                if (!first) {
                    m0 = _mm256_max_ps(_mm256_loadu_ps(out + j), m0);
                    m1 = _mm256_max_ps(_mm256_loadu_ps(out + j + 8), m1);
                    m2 = _mm256_max_ps(_mm256_loadu_ps(out + j + 16), m2);
                    m3 = _mm256_max_ps(_mm256_loadu_ps(out + j + 24), m3);
                }
                _mm256_storeu_ps(out + j, m0);
                _mm256_storeu_ps(out + j + 8, m1);
                _mm256_storeu_ps(out + j + 16, m2);
                _mm256_storeu_ps(out + j + 24, m3);
            }
            for (; j + 8 <= jEnd; j += 8) {
                __m256 m = _mm256_set1_ps(-inf);
                for (size_t k = kBegin; k < kEnd; ++k) { m = _mm256_max_ps(m, _mm256_loadu_ps(a + k * inner + j)); }
                if (!first) { m = _mm256_max_ps(_mm256_loadu_ps(out + j), m); }
                _mm256_storeu_ps(out + j, m);
            }
            for (; j < jEnd; ++j) {
                float m = -inf;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m > x ? m : x; }
                out[j] = first ? m : (out[j] > m ? out[j] : m);
            }
        }
        void minAxisAvx2(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            const float inf = __builtin_huge_valf();
            size_t j = jBegin;
            for (; j + 32 <= jEnd; j += 32) {
                __m256 m0 = _mm256_set1_ps(inf), m1 = m0, m2 = m0, m3 = m0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    m0 = _mm256_min_ps(m0, _mm256_loadu_ps(row));
                    m1 = _mm256_min_ps(m1, _mm256_loadu_ps(row + 8));
                    m2 = _mm256_min_ps(m2, _mm256_loadu_ps(row + 16));
                    m3 = _mm256_min_ps(m3, _mm256_loadu_ps(row + 24));
                }
                if (!first) {
                    m0 = _mm256_min_ps(_mm256_loadu_ps(out + j), m0);
                    m1 = _mm256_min_ps(_mm256_loadu_ps(out + j + 8), m1);
                    m2 = _mm256_min_ps(_mm256_loadu_ps(out + j + 16), m2);
                    m3 = _mm256_min_ps(_mm256_loadu_ps(out + j + 24), m3);
                }
                _mm256_storeu_ps(out + j, m0);
                _mm256_storeu_ps(out + j + 8, m1);
                _mm256_storeu_ps(out + j + 16, m2);
                _mm256_storeu_ps(out + j + 24, m3);
            }
            for (; j + 8 <= jEnd; j += 8) {
                __m256 m = _mm256_set1_ps(inf);
                for (size_t k = kBegin; k < kEnd; ++k) { m = _mm256_min_ps(m, _mm256_loadu_ps(a + k * inner + j)); }
                if (!first) { m = _mm256_min_ps(_mm256_loadu_ps(out + j), m); }
                _mm256_storeu_ps(out + j, m);
            }
            for (; j < jEnd; ++j) {
                float m = inf;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m < x ? m : x; }
                out[j] = first ? m : (out[j] < m ? out[j] : m);
            }
        }
    }

    const TensorKernels TENSOR_KERNELS_AVX2 = {
        addAvx2, subAvx2, mulAvx2, divAvx2, minimumAvx2, maximumAvx2,
        addScalarAvx2, subScalarAvx2, scalarSubAvx2, mulScalarAvx2, divScalarAvx2, scalarDivAvx2,
        fmaAvx2, axpyAvx2, lerpAvx2,
        sumChunkAvx2, maxChunkAvx2, minChunkAvx2, dotChunkAvx2,
        sumAxisAvx2, maxAxisAvx2, minAxisAvx2,
    };
}

#endif
