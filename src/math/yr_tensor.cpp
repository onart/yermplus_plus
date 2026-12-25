// 텐서(spec-13 A1): 뷰·Tensor·연산 앞면과 스칼라·SSE2·NEON 단계 커널, 단계 고르기.
// AVX2 단계는 yr_tensor_avx2.cpp 에 있습니다.
#include "yr_tensor.h"
#include "../core/yr_app.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <new>

#if defined(YR_SIMD_SSE2)
#   include <emmintrin.h>
#elif defined(YR_SIMD_NEON)
#   include <arm_neon.h>
#endif

// 스칼라·SSE2 단계는 곱한 뒤 더하는 것이 정의입니다. 컴파일러가 a * b + c 를 FMA 로 합치면(clang 기본 on)
// 같은 단계 안에서도 꼬리와 몸통이 달라지므로 끕니다. NEON 의 FMA 는 intrinsic·std::fma 로 명시합니다.
#if defined(__clang__)
#   pragma clang fp contract(off)
#endif

namespace yr {

    namespace {
        constexpr float QUIET_NAN = std::numeric_limits<float>::quiet_NaN();
        constexpr float INF = std::numeric_limits<float>::infinity();

        // ================================================================ 스칼라 단계(기준)

        void addScalarStage(float* out, const float* a, const float* b, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] + b[i]; }
        }
        void subScalarStage(float* out, const float* a, const float* b, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] - b[i]; }
        }
        void mulScalarStage(float* out, const float* a, const float* b, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] * b[i]; }
        }
        void divScalarStage(float* out, const float* a, const float* b, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] / b[i]; }
        }
        void minimumScalarStage(float* out, const float* a, const float* b, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] < b[i] ? a[i] : b[i]; }
        }
        void maximumScalarStage(float* out, const float* a, const float* b, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] > b[i] ? a[i] : b[i]; }
        }
        void addScalarScalarStage(float* out, const float* a, float s, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] + s; }
        }
        void subScalarScalarStage(float* out, const float* a, float s, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] - s; }
        }
        void scalarSubScalarStage(float* out, const float* a, float s, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = s - a[i]; }
        }
        void mulScalarScalarStage(float* out, const float* a, float s, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] * s; }
        }
        void divScalarScalarStage(float* out, const float* a, float s, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] / s; }
        }
        void scalarDivScalarStage(float* out, const float* a, float s, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = s / a[i]; }
        }
        void fmaScalarStage(float* out, const float* a, const float* b, const float* c, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] * b[i] + c[i]; }
        }
        void axpyScalarStage(float* out, float alpha, const float* x, const float* y, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = alpha * x[i] + y[i]; }
        }
        void lerpScalarStage(float* out, const float* a, const float* b, float t, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) { out[i] = a[i] + t * (b[i] - a[i]); }
        }
        float sumChunkScalarStage(const float* a, size_t begin, size_t end) {
            float s = 0.0f;
            for (size_t i = begin; i < end; ++i) { s += a[i]; }
            return s;
        }
        float maxChunkScalarStage(const float* a, size_t begin, size_t end) {
            float m = -INF;
            for (size_t i = begin; i < end; ++i) { m = m > a[i] ? m : a[i]; }
            return m;
        }
        float minChunkScalarStage(const float* a, size_t begin, size_t end) {
            float m = INF;
            for (size_t i = begin; i < end; ++i) { m = m < a[i] ? m : a[i]; }
            return m;
        }
        float dotChunkScalarStage(const float* a, const float* b, size_t begin, size_t end) {
            float s = 0.0f;
            for (size_t i = begin; i < end; ++i) { s += a[i] * b[i]; }
            return s;
        }
        void sumAxisScalarStage(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            for (size_t j = jBegin; j < jEnd; ++j) {
                float s = 0.0f;
                for (size_t k = kBegin; k < kEnd; ++k) { s += a[k * inner + j]; }
                out[j] = first ? s : out[j] + s;
            }
        }
        void maxAxisScalarStage(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            for (size_t j = jBegin; j < jEnd; ++j) {
                float m = -INF;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m > x ? m : x; }
                out[j] = first ? m : (out[j] > m ? out[j] : m);
            }
        }
        void minAxisScalarStage(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            for (size_t j = jBegin; j < jEnd; ++j) {
                float m = INF;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m < x ? m : x; }
                out[j] = first ? m : (out[j] < m ? out[j] : m);
            }
        }

        const detail::TensorKernels KERNELS_SCALAR = {
            addScalarStage, subScalarStage, mulScalarStage, divScalarStage, minimumScalarStage, maximumScalarStage,
            addScalarScalarStage, subScalarScalarStage, scalarSubScalarStage, mulScalarScalarStage, divScalarScalarStage, scalarDivScalarStage,
            fmaScalarStage, axpyScalarStage, lerpScalarStage,
            sumChunkScalarStage, maxChunkScalarStage, minChunkScalarStage, dotChunkScalarStage,
            sumAxisScalarStage, maxAxisScalarStage, minAxisScalarStage,
        };

#if defined(YR_SIMD_SSE2)
        // ================================================================ SSE2 단계(x86-64 기본·웹 SIMD128)
        // 몸통은 4 개씩, 꼬리는 스칼라 단계와 같은 식입니다. FMA 가 없는 단계라 곱한 뒤 더합니다.
        // _mm_min_ps(a, b) 는 a < b ? a : b, _mm_max_ps(a, b) 는 a > b ? a : b 로 스칼라 단계와 같습니다.

        void addSse2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_add_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] + b[i]; }
        }
        void subSse2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_sub_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] - b[i]; }
        }
        void mulSse2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_mul_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] * b[i]; }
        }
        void divSse2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_div_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] / b[i]; }
        }
        void minimumSse2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_min_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] < b[i] ? a[i] : b[i]; }
        }
        void maximumSse2(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_max_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] > b[i] ? a[i] : b[i]; }
        }
        void addScalarSse2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m128 vs = _mm_set1_ps(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_add_ps(_mm_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] + s; }
        }
        void subScalarSse2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m128 vs = _mm_set1_ps(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_sub_ps(_mm_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] - s; }
        }
        void scalarSubSse2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m128 vs = _mm_set1_ps(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_sub_ps(vs, _mm_loadu_ps(a + i))); }
            for (; i < end; ++i) { out[i] = s - a[i]; }
        }
        void mulScalarSse2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m128 vs = _mm_set1_ps(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_mul_ps(_mm_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] * s; }
        }
        void divScalarSse2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m128 vs = _mm_set1_ps(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_div_ps(_mm_loadu_ps(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] / s; }
        }
        void scalarDivSse2(float* out, const float* a, float s, size_t begin, size_t end) {
            const __m128 vs = _mm_set1_ps(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_div_ps(vs, _mm_loadu_ps(a + i))); }
            for (; i < end; ++i) { out[i] = s / a[i]; }
        }
        void fmaSse2(float* out, const float* a, const float* b, const float* c, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) {
                _mm_storeu_ps(out + i, _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i)), _mm_loadu_ps(c + i)));
            }
            for (; i < end; ++i) { out[i] = a[i] * b[i] + c[i]; }
        }
        void axpySse2(float* out, float alpha, const float* x, const float* y, size_t begin, size_t end) {
            const __m128 va = _mm_set1_ps(alpha);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { _mm_storeu_ps(out + i, _mm_add_ps(_mm_mul_ps(va, _mm_loadu_ps(x + i)), _mm_loadu_ps(y + i))); }
            for (; i < end; ++i) { out[i] = alpha * x[i] + y[i]; }
        }
        void lerpSse2(float* out, const float* a, const float* b, float t, size_t begin, size_t end) {
            const __m128 vt = _mm_set1_ps(t);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) {
                const __m128 va = _mm_loadu_ps(a + i);
                _mm_storeu_ps(out + i, _mm_add_ps(va, _mm_mul_ps(vt, _mm_sub_ps(_mm_loadu_ps(b + i), va))));
            }
            for (; i < end; ++i) { out[i] = a[i] + t * (b[i] - a[i]); }
        }

        // 덩어리 리덕션: 누산기 넷(16 개씩) → 남은 4 개씩은 첫 누산기 → (s0 + s1) + (s2 + s3) → 칸 (0 + 1) + (2 + 3) → 꼬리를 차례로.
        float sumChunkSse2(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            __m128 s0 = _mm_setzero_ps(), s1 = _mm_setzero_ps(), s2 = _mm_setzero_ps(), s3 = _mm_setzero_ps();
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                s0 = _mm_add_ps(s0, _mm_loadu_ps(p + i));
                s1 = _mm_add_ps(s1, _mm_loadu_ps(p + i + 4));
                s2 = _mm_add_ps(s2, _mm_loadu_ps(p + i + 8));
                s3 = _mm_add_ps(s3, _mm_loadu_ps(p + i + 12));
            }
            for (; i + 4 <= n; i += 4) { s0 = _mm_add_ps(s0, _mm_loadu_ps(p + i)); }
            s0 = _mm_add_ps(_mm_add_ps(s0, s1), _mm_add_ps(s2, s3));
            const __m128 t = _mm_add_ps(s0, _mm_shuffle_ps(s0, s0, _MM_SHUFFLE(2, 3, 0, 1)));   // [0+1, 0+1, 2+3, 2+3]
            float r = _mm_cvtss_f32(_mm_add_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r += p[i]; }
            return r;
        }
        float maxChunkSse2(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            __m128 m0 = _mm_set1_ps(-INF), m1 = m0, m2 = m0, m3 = m0;
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                m0 = _mm_max_ps(m0, _mm_loadu_ps(p + i));
                m1 = _mm_max_ps(m1, _mm_loadu_ps(p + i + 4));
                m2 = _mm_max_ps(m2, _mm_loadu_ps(p + i + 8));
                m3 = _mm_max_ps(m3, _mm_loadu_ps(p + i + 12));
            }
            for (; i + 4 <= n; i += 4) { m0 = _mm_max_ps(m0, _mm_loadu_ps(p + i)); }
            m0 = _mm_max_ps(_mm_max_ps(m0, m1), _mm_max_ps(m2, m3));
            const __m128 t = _mm_max_ps(m0, _mm_shuffle_ps(m0, m0, _MM_SHUFFLE(2, 3, 0, 1)));
            float r = _mm_cvtss_f32(_mm_max_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r = r > p[i] ? r : p[i]; }
            return r;
        }
        float minChunkSse2(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            __m128 m0 = _mm_set1_ps(INF), m1 = m0, m2 = m0, m3 = m0;
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                m0 = _mm_min_ps(m0, _mm_loadu_ps(p + i));
                m1 = _mm_min_ps(m1, _mm_loadu_ps(p + i + 4));
                m2 = _mm_min_ps(m2, _mm_loadu_ps(p + i + 8));
                m3 = _mm_min_ps(m3, _mm_loadu_ps(p + i + 12));
            }
            for (; i + 4 <= n; i += 4) { m0 = _mm_min_ps(m0, _mm_loadu_ps(p + i)); }
            m0 = _mm_min_ps(_mm_min_ps(m0, m1), _mm_min_ps(m2, m3));
            const __m128 t = _mm_min_ps(m0, _mm_shuffle_ps(m0, m0, _MM_SHUFFLE(2, 3, 0, 1)));
            float r = _mm_cvtss_f32(_mm_min_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r = r < p[i] ? r : p[i]; }
            return r;
        }
        float dotChunkSse2(const float* a, const float* b, size_t begin, size_t end) {
            const float* p = a + begin;
            const float* q = b + begin;
            const size_t n = end - begin;
            __m128 s0 = _mm_setzero_ps(), s1 = _mm_setzero_ps(), s2 = _mm_setzero_ps(), s3 = _mm_setzero_ps();
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                s0 = _mm_add_ps(s0, _mm_mul_ps(_mm_loadu_ps(p + i), _mm_loadu_ps(q + i)));
                s1 = _mm_add_ps(s1, _mm_mul_ps(_mm_loadu_ps(p + i + 4), _mm_loadu_ps(q + i + 4)));
                s2 = _mm_add_ps(s2, _mm_mul_ps(_mm_loadu_ps(p + i + 8), _mm_loadu_ps(q + i + 8)));
                s3 = _mm_add_ps(s3, _mm_mul_ps(_mm_loadu_ps(p + i + 12), _mm_loadu_ps(q + i + 12)));
            }
            for (; i + 4 <= n; i += 4) { s0 = _mm_add_ps(s0, _mm_mul_ps(_mm_loadu_ps(p + i), _mm_loadu_ps(q + i))); }
            s0 = _mm_add_ps(_mm_add_ps(s0, s1), _mm_add_ps(s2, s3));
            const __m128 t = _mm_add_ps(s0, _mm_shuffle_ps(s0, s0, _MM_SHUFFLE(2, 3, 0, 1)));
            float r = _mm_cvtss_f32(_mm_add_ss(t, _mm_movehl_ps(t, t)));
            for (; i < n; ++i) { r += p[i] * q[i]; }
            return r;
        }

        // 축 리덕션(안쪽 > 1): 안쪽 16 개 묶음마다 k 를 끝까지 내려가며 누산 → 남은 4 개씩 → 스칼라 꼬리.
        // 칸마다 k 순서대로 하나씩 더하므로 스칼라 단계와 비트가 같습니다.
        void sumAxisSse2(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 16 <= jEnd; j += 16) {
                __m128 s0 = _mm_setzero_ps(), s1 = _mm_setzero_ps(), s2 = _mm_setzero_ps(), s3 = _mm_setzero_ps();
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    s0 = _mm_add_ps(s0, _mm_loadu_ps(row));
                    s1 = _mm_add_ps(s1, _mm_loadu_ps(row + 4));
                    s2 = _mm_add_ps(s2, _mm_loadu_ps(row + 8));
                    s3 = _mm_add_ps(s3, _mm_loadu_ps(row + 12));
                }
                if (!first) {
                    s0 = _mm_add_ps(_mm_loadu_ps(out + j), s0);
                    s1 = _mm_add_ps(_mm_loadu_ps(out + j + 4), s1);
                    s2 = _mm_add_ps(_mm_loadu_ps(out + j + 8), s2);
                    s3 = _mm_add_ps(_mm_loadu_ps(out + j + 12), s3);
                }
                _mm_storeu_ps(out + j, s0);
                _mm_storeu_ps(out + j + 4, s1);
                _mm_storeu_ps(out + j + 8, s2);
                _mm_storeu_ps(out + j + 12, s3);
            }
            for (; j + 4 <= jEnd; j += 4) {
                __m128 s = _mm_setzero_ps();
                for (size_t k = kBegin; k < kEnd; ++k) { s = _mm_add_ps(s, _mm_loadu_ps(a + k * inner + j)); }
                if (!first) { s = _mm_add_ps(_mm_loadu_ps(out + j), s); }
                _mm_storeu_ps(out + j, s);
            }
            for (; j < jEnd; ++j) {
                float s = 0.0f;
                for (size_t k = kBegin; k < kEnd; ++k) { s += a[k * inner + j]; }
                out[j] = first ? s : out[j] + s;
            }
        }
        void maxAxisSse2(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 16 <= jEnd; j += 16) {
                __m128 m0 = _mm_set1_ps(-INF), m1 = m0, m2 = m0, m3 = m0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    m0 = _mm_max_ps(m0, _mm_loadu_ps(row));
                    m1 = _mm_max_ps(m1, _mm_loadu_ps(row + 4));
                    m2 = _mm_max_ps(m2, _mm_loadu_ps(row + 8));
                    m3 = _mm_max_ps(m3, _mm_loadu_ps(row + 12));
                }
                if (!first) {
                    m0 = _mm_max_ps(_mm_loadu_ps(out + j), m0);
                    m1 = _mm_max_ps(_mm_loadu_ps(out + j + 4), m1);
                    m2 = _mm_max_ps(_mm_loadu_ps(out + j + 8), m2);
                    m3 = _mm_max_ps(_mm_loadu_ps(out + j + 12), m3);
                }
                _mm_storeu_ps(out + j, m0);
                _mm_storeu_ps(out + j + 4, m1);
                _mm_storeu_ps(out + j + 8, m2);
                _mm_storeu_ps(out + j + 12, m3);
            }
            for (; j + 4 <= jEnd; j += 4) {
                __m128 m = _mm_set1_ps(-INF);
                for (size_t k = kBegin; k < kEnd; ++k) { m = _mm_max_ps(m, _mm_loadu_ps(a + k * inner + j)); }
                if (!first) { m = _mm_max_ps(_mm_loadu_ps(out + j), m); }
                _mm_storeu_ps(out + j, m);
            }
            for (; j < jEnd; ++j) {
                float m = -INF;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m > x ? m : x; }
                out[j] = first ? m : (out[j] > m ? out[j] : m);
            }
        }
        void minAxisSse2(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 16 <= jEnd; j += 16) {
                __m128 m0 = _mm_set1_ps(INF), m1 = m0, m2 = m0, m3 = m0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    m0 = _mm_min_ps(m0, _mm_loadu_ps(row));
                    m1 = _mm_min_ps(m1, _mm_loadu_ps(row + 4));
                    m2 = _mm_min_ps(m2, _mm_loadu_ps(row + 8));
                    m3 = _mm_min_ps(m3, _mm_loadu_ps(row + 12));
                }
                if (!first) {
                    m0 = _mm_min_ps(_mm_loadu_ps(out + j), m0);
                    m1 = _mm_min_ps(_mm_loadu_ps(out + j + 4), m1);
                    m2 = _mm_min_ps(_mm_loadu_ps(out + j + 8), m2);
                    m3 = _mm_min_ps(_mm_loadu_ps(out + j + 12), m3);
                }
                _mm_storeu_ps(out + j, m0);
                _mm_storeu_ps(out + j + 4, m1);
                _mm_storeu_ps(out + j + 8, m2);
                _mm_storeu_ps(out + j + 12, m3);
            }
            for (; j + 4 <= jEnd; j += 4) {
                __m128 m = _mm_set1_ps(INF);
                for (size_t k = kBegin; k < kEnd; ++k) { m = _mm_min_ps(m, _mm_loadu_ps(a + k * inner + j)); }
                if (!first) { m = _mm_min_ps(_mm_loadu_ps(out + j), m); }
                _mm_storeu_ps(out + j, m);
            }
            for (; j < jEnd; ++j) {
                float m = INF;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m < x ? m : x; }
                out[j] = first ? m : (out[j] < m ? out[j] : m);
            }
        }

        const detail::TensorKernels KERNELS_SSE2 = {
            addSse2, subSse2, mulSse2, divSse2, minimumSse2, maximumSse2,
            addScalarSse2, subScalarSse2, scalarSubSse2, mulScalarSse2, divScalarSse2, scalarDivSse2,
            fmaSse2, axpySse2, lerpSse2,
            sumChunkSse2, maxChunkSse2, minChunkSse2, dotChunkSse2,
            sumAxisSse2, maxAxisSse2, minAxisSse2,
        };
#endif

#if defined(YR_SIMD_NEON)
        // ================================================================ NEON 단계(ARM64)
        // 몸통은 4 개씩, 꼬리는 같은 식의 스칼라입니다. fma·axpy·lerp 는 FMA(꼬리는 std::fma)입니다.
        // vminq·vmaxq 는 NaN 을 퍼뜨리고 ±0 을 구분해 스칼라 단계와 그 경우만 다릅니다(헤더 주석).

        void addNeon(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vaddq_f32(vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] + b[i]; }
        }
        void subNeon(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vsubq_f32(vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] - b[i]; }
        }
        void mulNeon(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vmulq_f32(vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] * b[i]; }
        }
        void divNeon(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vdivq_f32(vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] / b[i]; }
        }
        void minimumNeon(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vminq_f32(vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] < b[i] ? a[i] : b[i]; }
        }
        void maximumNeon(float* out, const float* a, const float* b, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vmaxq_f32(vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = a[i] > b[i] ? a[i] : b[i]; }
        }
        void addScalarNeon(float* out, const float* a, float s, size_t begin, size_t end) {
            const float32x4_t vs = vdupq_n_f32(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vaddq_f32(vld1q_f32(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] + s; }
        }
        void subScalarNeon(float* out, const float* a, float s, size_t begin, size_t end) {
            const float32x4_t vs = vdupq_n_f32(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vsubq_f32(vld1q_f32(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] - s; }
        }
        void scalarSubNeon(float* out, const float* a, float s, size_t begin, size_t end) {
            const float32x4_t vs = vdupq_n_f32(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vsubq_f32(vs, vld1q_f32(a + i))); }
            for (; i < end; ++i) { out[i] = s - a[i]; }
        }
        void mulScalarNeon(float* out, const float* a, float s, size_t begin, size_t end) {
            const float32x4_t vs = vdupq_n_f32(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vmulq_f32(vld1q_f32(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] * s; }
        }
        void divScalarNeon(float* out, const float* a, float s, size_t begin, size_t end) {
            const float32x4_t vs = vdupq_n_f32(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vdivq_f32(vld1q_f32(a + i), vs)); }
            for (; i < end; ++i) { out[i] = a[i] / s; }
        }
        void scalarDivNeon(float* out, const float* a, float s, size_t begin, size_t end) {
            const float32x4_t vs = vdupq_n_f32(s);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vdivq_f32(vs, vld1q_f32(a + i))); }
            for (; i < end; ++i) { out[i] = s / a[i]; }
        }
        void fmaNeon(float* out, const float* a, const float* b, const float* c, size_t begin, size_t end) {
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vfmaq_f32(vld1q_f32(c + i), vld1q_f32(a + i), vld1q_f32(b + i))); }
            for (; i < end; ++i) { out[i] = std::fma(a[i], b[i], c[i]); }
        }
        void axpyNeon(float* out, float alpha, const float* x, const float* y, size_t begin, size_t end) {
            const float32x4_t va = vdupq_n_f32(alpha);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) { vst1q_f32(out + i, vfmaq_f32(vld1q_f32(y + i), va, vld1q_f32(x + i))); }
            for (; i < end; ++i) { out[i] = std::fma(alpha, x[i], y[i]); }
        }
        void lerpNeon(float* out, const float* a, const float* b, float t, size_t begin, size_t end) {
            const float32x4_t vt = vdupq_n_f32(t);
            size_t i = begin;
            for (; i + 4 <= end; i += 4) {
                const float32x4_t va = vld1q_f32(a + i);
                vst1q_f32(out + i, vfmaq_f32(va, vt, vsubq_f32(vld1q_f32(b + i), va)));
            }
            for (; i < end; ++i) { out[i] = std::fma(t, b[i] - a[i], a[i]); }
        }

        // 덩어리 리덕션: SSE2 와 같은 꼴(누산기 넷 → (s0 + s1) + (s2 + s3) → 칸 (0 + 1) + (2 + 3) → 꼬리).
        float sumChunkNeon(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            float32x4_t s0 = vdupq_n_f32(0.0f), s1 = s0, s2 = s0, s3 = s0;
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                s0 = vaddq_f32(s0, vld1q_f32(p + i));
                s1 = vaddq_f32(s1, vld1q_f32(p + i + 4));
                s2 = vaddq_f32(s2, vld1q_f32(p + i + 8));
                s3 = vaddq_f32(s3, vld1q_f32(p + i + 12));
            }
            for (; i + 4 <= n; i += 4) { s0 = vaddq_f32(s0, vld1q_f32(p + i)); }
            s0 = vaddq_f32(vaddq_f32(s0, s1), vaddq_f32(s2, s3));
            const float32x2_t h = vpadd_f32(vget_low_f32(s0), vget_high_f32(s0));   // [0+1, 2+3]
            float r = vget_lane_f32(h, 0) + vget_lane_f32(h, 1);
            for (; i < n; ++i) { r += p[i]; }
            return r;
        }
        float maxChunkNeon(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            float32x4_t m0 = vdupq_n_f32(-INF), m1 = m0, m2 = m0, m3 = m0;
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                m0 = vmaxq_f32(m0, vld1q_f32(p + i));
                m1 = vmaxq_f32(m1, vld1q_f32(p + i + 4));
                m2 = vmaxq_f32(m2, vld1q_f32(p + i + 8));
                m3 = vmaxq_f32(m3, vld1q_f32(p + i + 12));
            }
            for (; i + 4 <= n; i += 4) { m0 = vmaxq_f32(m0, vld1q_f32(p + i)); }
            m0 = vmaxq_f32(vmaxq_f32(m0, m1), vmaxq_f32(m2, m3));
            float r = vmaxvq_f32(m0);
            for (; i < n; ++i) { r = r > p[i] ? r : p[i]; }
            return r;
        }
        float minChunkNeon(const float* a, size_t begin, size_t end) {
            const float* p = a + begin;
            const size_t n = end - begin;
            float32x4_t m0 = vdupq_n_f32(INF), m1 = m0, m2 = m0, m3 = m0;
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                m0 = vminq_f32(m0, vld1q_f32(p + i));
                m1 = vminq_f32(m1, vld1q_f32(p + i + 4));
                m2 = vminq_f32(m2, vld1q_f32(p + i + 8));
                m3 = vminq_f32(m3, vld1q_f32(p + i + 12));
            }
            for (; i + 4 <= n; i += 4) { m0 = vminq_f32(m0, vld1q_f32(p + i)); }
            m0 = vminq_f32(vminq_f32(m0, m1), vminq_f32(m2, m3));
            float r = vminvq_f32(m0);
            for (; i < n; ++i) { r = r < p[i] ? r : p[i]; }
            return r;
        }
        float dotChunkNeon(const float* a, const float* b, size_t begin, size_t end) {
            const float* p = a + begin;
            const float* q = b + begin;
            const size_t n = end - begin;
            float32x4_t s0 = vdupq_n_f32(0.0f), s1 = s0, s2 = s0, s3 = s0;
            size_t i = 0;
            for (; i + 16 <= n; i += 16) {
                s0 = vfmaq_f32(s0, vld1q_f32(p + i), vld1q_f32(q + i));
                s1 = vfmaq_f32(s1, vld1q_f32(p + i + 4), vld1q_f32(q + i + 4));
                s2 = vfmaq_f32(s2, vld1q_f32(p + i + 8), vld1q_f32(q + i + 8));
                s3 = vfmaq_f32(s3, vld1q_f32(p + i + 12), vld1q_f32(q + i + 12));
            }
            for (; i + 4 <= n; i += 4) { s0 = vfmaq_f32(s0, vld1q_f32(p + i), vld1q_f32(q + i)); }
            s0 = vaddq_f32(vaddq_f32(s0, s1), vaddq_f32(s2, s3));
            const float32x2_t h = vpadd_f32(vget_low_f32(s0), vget_high_f32(s0));
            float r = vget_lane_f32(h, 0) + vget_lane_f32(h, 1);
            for (; i < n; ++i) { r = std::fma(p[i], q[i], r); }
            return r;
        }

        void sumAxisNeon(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 16 <= jEnd; j += 16) {
                float32x4_t s0 = vdupq_n_f32(0.0f), s1 = s0, s2 = s0, s3 = s0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    s0 = vaddq_f32(s0, vld1q_f32(row));
                    s1 = vaddq_f32(s1, vld1q_f32(row + 4));
                    s2 = vaddq_f32(s2, vld1q_f32(row + 8));
                    s3 = vaddq_f32(s3, vld1q_f32(row + 12));
                }
                if (!first) {
                    s0 = vaddq_f32(vld1q_f32(out + j), s0);
                    s1 = vaddq_f32(vld1q_f32(out + j + 4), s1);
                    s2 = vaddq_f32(vld1q_f32(out + j + 8), s2);
                    s3 = vaddq_f32(vld1q_f32(out + j + 12), s3);
                }
                vst1q_f32(out + j, s0);
                vst1q_f32(out + j + 4, s1);
                vst1q_f32(out + j + 8, s2);
                vst1q_f32(out + j + 12, s3);
            }
            for (; j + 4 <= jEnd; j += 4) {
                float32x4_t s = vdupq_n_f32(0.0f);
                for (size_t k = kBegin; k < kEnd; ++k) { s = vaddq_f32(s, vld1q_f32(a + k * inner + j)); }
                if (!first) { s = vaddq_f32(vld1q_f32(out + j), s); }
                vst1q_f32(out + j, s);
            }
            for (; j < jEnd; ++j) {
                float s = 0.0f;
                for (size_t k = kBegin; k < kEnd; ++k) { s += a[k * inner + j]; }
                out[j] = first ? s : out[j] + s;
            }
        }
        void maxAxisNeon(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 16 <= jEnd; j += 16) {
                float32x4_t m0 = vdupq_n_f32(-INF), m1 = m0, m2 = m0, m3 = m0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    m0 = vmaxq_f32(m0, vld1q_f32(row));
                    m1 = vmaxq_f32(m1, vld1q_f32(row + 4));
                    m2 = vmaxq_f32(m2, vld1q_f32(row + 8));
                    m3 = vmaxq_f32(m3, vld1q_f32(row + 12));
                }
                if (!first) {
                    m0 = vmaxq_f32(vld1q_f32(out + j), m0);
                    m1 = vmaxq_f32(vld1q_f32(out + j + 4), m1);
                    m2 = vmaxq_f32(vld1q_f32(out + j + 8), m2);
                    m3 = vmaxq_f32(vld1q_f32(out + j + 12), m3);
                }
                vst1q_f32(out + j, m0);
                vst1q_f32(out + j + 4, m1);
                vst1q_f32(out + j + 8, m2);
                vst1q_f32(out + j + 12, m3);
            }
            for (; j + 4 <= jEnd; j += 4) {
                float32x4_t m = vdupq_n_f32(-INF);
                for (size_t k = kBegin; k < kEnd; ++k) { m = vmaxq_f32(m, vld1q_f32(a + k * inner + j)); }
                if (!first) { m = vmaxq_f32(vld1q_f32(out + j), m); }
                vst1q_f32(out + j, m);
            }
            for (; j < jEnd; ++j) {
                float m = -INF;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m > x ? m : x; }
                out[j] = first ? m : (out[j] > m ? out[j] : m);
            }
        }
        void minAxisNeon(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first) {
            size_t j = jBegin;
            for (; j + 16 <= jEnd; j += 16) {
                float32x4_t m0 = vdupq_n_f32(INF), m1 = m0, m2 = m0, m3 = m0;
                for (size_t k = kBegin; k < kEnd; ++k) {
                    const float* row = a + k * inner + j;
                    m0 = vminq_f32(m0, vld1q_f32(row));
                    m1 = vminq_f32(m1, vld1q_f32(row + 4));
                    m2 = vminq_f32(m2, vld1q_f32(row + 8));
                    m3 = vminq_f32(m3, vld1q_f32(row + 12));
                }
                if (!first) {
                    m0 = vminq_f32(vld1q_f32(out + j), m0);
                    m1 = vminq_f32(vld1q_f32(out + j + 4), m1);
                    m2 = vminq_f32(vld1q_f32(out + j + 8), m2);
                    m3 = vminq_f32(vld1q_f32(out + j + 12), m3);
                }
                vst1q_f32(out + j, m0);
                vst1q_f32(out + j + 4, m1);
                vst1q_f32(out + j + 8, m2);
                vst1q_f32(out + j + 12, m3);
            }
            for (; j + 4 <= jEnd; j += 4) {
                float32x4_t m = vdupq_n_f32(INF);
                for (size_t k = kBegin; k < kEnd; ++k) { m = vminq_f32(m, vld1q_f32(a + k * inner + j)); }
                if (!first) { m = vminq_f32(vld1q_f32(out + j), m); }
                vst1q_f32(out + j, m);
            }
            for (; j < jEnd; ++j) {
                float m = INF;
                for (size_t k = kBegin; k < kEnd; ++k) { const float x = a[k * inner + j]; m = m < x ? m : x; }
                out[j] = first ? m : (out[j] < m ? out[j] : m);
            }
        }

        const detail::TensorKernels KERNELS_NEON = {
            addNeon, subNeon, mulNeon, divNeon, minimumNeon, maximumNeon,
            addScalarNeon, subScalarNeon, scalarSubNeon, mulScalarNeon, divScalarNeon, scalarDivNeon,
            fmaNeon, axpyNeon, lerpNeon,
            sumChunkNeon, maxChunkNeon, minChunkNeon, dotChunkNeon,
            sumAxisNeon, maxAxisNeon, minAxisNeon,
        };
#endif

        /// 이 기기의 단계에 맞는 커널 표. 호출마다 고릅니다(분기 하나).
        const detail::TensorKernels& kernels() {
            switch (Context::hardware.simd) {
#if defined(YR_SIMD_X86_DISPATCH)
            case SimdLevel::AVX2:
                return detail::TENSOR_KERNELS_AVX2;
#endif
#if defined(YR_SIMD_SSE2)
            case SimdLevel::SSE2:
            case SimdLevel::SSE3:
            case SimdLevel::SSSE3:
            case SimdLevel::SSE4_1:
            case SimdLevel::SSE4_2:
            case SimdLevel::AVX:
                return KERNELS_SSE2;
#endif
#if defined(YR_SIMD_NEON)
            case SimdLevel::NEON:
                return KERNELS_NEON;
#endif
            case SimdLevel::NONE:
                return KERNELS_SCALAR;
            default:
                break;
            }
            // 이 타겟에서 나올 수 없는 단계. 결과는 맞게 스칼라로 냅니다.
            YR_DEBUG_ALERT("tensor: SIMD level not built for this target", int(Context::hardware.simd));
            return KERNELS_SCALAR;
        }

        /// 축 리덕션의 (바깥, 축, 안쪽) 3단 접기와 out 모양 검사.
        struct AxisFold {
            size_t outer = 0;
            size_t len = 0;
            size_t inner = 0;
            bool ok = false;

            AxisFold(TensorView out, TensorView a, uint32_t axis) {
                if (axis >= a.ndim()) {
                    YR_DEBUG_ALERT("tensor: axis out of range", axis, a.ndim());
                    return;
                }
                if (out.ndim() != a.ndim()) {
                    YR_DEBUG_ALERT("tensor: axis reduction out rank mismatch", out.ndim(), a.ndim());
                    return;
                }
                outer = 1;
                inner = 1;
                for (uint32_t i = 0; i < a.ndim(); ++i) {
                    const size_t want = i == axis ? 1 : a.dim(i);
                    if (out.dim(i) != want) {
                        YR_DEBUG_ALERT("tensor: axis reduction out shape mismatch", i, out.dim(i), want);
                        return;
                    }
                    if (i < axis) { outer *= a.dim(i); }
                    if (i > axis) { inner *= a.dim(i); }
                }
                len = a.dim(axis);
#ifndef NDEBUG
                if (out.overlapsPartly(a.data(), a.count())) {
                    YR_DEBUG_ALERT("tensor: out partly overlaps input");
                    return;
                }
#endif
                ok = true;
            }
        };

        // ---------------------------------------------------------------- 나눠 맡기는 작업(yr_tensor_pool.cpp 가 조각마다 부름)

        struct BinaryTask {
            void (*fn)(float*, const float*, const float*, size_t, size_t);
            float* o;
            const float* a;
            const float* b;
            static void run(void* ctx, size_t begin, size_t end) {
                const BinaryTask* t = static_cast<const BinaryTask*>(ctx);
                t->fn(t->o, t->a, t->b, begin, end);
            }
        };

        struct ScalarTask {
            void (*fn)(float*, const float*, float, size_t, size_t);
            float* o;
            const float* a;
            float s;
            static void run(void* ctx, size_t begin, size_t end) {
                const ScalarTask* t = static_cast<const ScalarTask*>(ctx);
                t->fn(t->o, t->a, t->s, begin, end);
            }
        };

        struct TernaryTask {
            void (*fn)(float*, const float*, const float*, const float*, size_t, size_t);
            float* o;
            const float* a;
            const float* b;
            const float* c;
            static void run(void* ctx, size_t begin, size_t end) {
                const TernaryTask* t = static_cast<const TernaryTask*>(ctx);
                t->fn(t->o, t->a, t->b, t->c, begin, end);
            }
        };

        struct AxpyTask {
            void (*fn)(float*, float, const float*, const float*, size_t, size_t);
            float* o;
            float alpha;
            const float* x;
            const float* y;
            static void run(void* ctx, size_t begin, size_t end) {
                const AxpyTask* t = static_cast<const AxpyTask*>(ctx);
                t->fn(t->o, t->alpha, t->x, t->y, begin, end);
            }
        };

        struct LerpTask {
            void (*fn)(float*, const float*, const float*, float, size_t, size_t);
            float* o;
            const float* a;
            const float* b;
            float t;
            static void run(void* ctx, size_t begin, size_t end) {
                const LerpTask* k = static_cast<const LerpTask*>(ctx);
                k->fn(k->o, k->a, k->b, k->t, begin, end);
            }
        };

        /// 덩어리 [begin, end) 마다 부분 결과를 part[덩어리]에(a 는 n 원소).
        struct ChunkTask {
            float (*fn)(const float*, size_t, size_t);
            const float* a;
            size_t n;
            float* part;
            static void run(void* ctx, size_t begin, size_t end) {
                const ChunkTask* t = static_cast<const ChunkTask*>(ctx);
                for (size_t c = begin; c < end; ++c) {
                    const size_t b = c * TENSOR_REDUCE_CHUNK;
                    const size_t e = t->n - b < TENSOR_REDUCE_CHUNK ? t->n : b + TENSOR_REDUCE_CHUNK;
                    t->part[c] = t->fn(t->a, b, e);
                }
            }
        };

        struct DotChunkTask {
            float (*fn)(const float*, const float*, size_t, size_t);
            const float* a;
            const float* b;
            size_t n;
            float* part;
            static void run(void* ctx, size_t begin, size_t end) {
                const DotChunkTask* t = static_cast<const DotChunkTask*>(ctx);
                for (size_t c = begin; c < end; ++c) {
                    const size_t s = c * TENSOR_REDUCE_CHUNK;
                    const size_t e = t->n - s < TENSOR_REDUCE_CHUNK ? t->n : s + TENSOR_REDUCE_CHUNK;
                    t->part[c] = t->fn(t->a, t->b, s, e);
                }
            }
        };

        /// 축 리덕션 하나(검사를 마친 3단 접기). 단일 스레드든 나누든 원소마다 같은 순서로 계산합니다.
        ///   안쪽 1: 줄마다 덩어리 부분 결과를 앞에서부터 합침. 줄이 넉넉하면 줄을 나누고, 줄이 적으면 줄마다 덩어리를 나눔.
        ///   안쪽 > 1: (줄, 안쪽 JB 칸 묶음) 하나가 한 작업. 칸마다 k 순서대로 더하므로 묶음 경계와 무관합니다.
        struct AxisTask {
            enum class Op : uint8_t { SUM, MAX, MIN, MEAN };
            static constexpr size_t JB = 256;

            const detail::TensorKernels* k;
            Op op;
            float* o;
            const float* p;
            size_t outer;
            size_t len;
            size_t inner;
            const float* rowBase = nullptr;   // 줄 하나의 덩어리를 나눌 때
            float* part = nullptr;

            float (*chunkFn() const)(const float*, size_t, size_t) {
                return op == Op::MAX ? k->maxChunk : op == Op::MIN ? k->minChunk : k->sumChunk;
            }

            /// 덩어리 부분 결과 하나를 앞 결과에 합침(첫 덩어리는 그대로).
            float fold(float acc, float x, bool first) const {
                if (first) { return x; }
                if (op == Op::MAX) { return acc > x ? acc : x; }
                if (op == Op::MIN) { return acc < x ? acc : x; }
                return acc + x;
            }

            float reduceRow(const float* base) const {
                float (*fn)(const float*, size_t, size_t) = chunkFn();
                float acc = 0.0f;
                for (size_t c = 0; c < len; c += TENSOR_REDUCE_CHUNK) {
                    const size_t e = len - c < TENSOR_REDUCE_CHUNK ? len : c + TENSOR_REDUCE_CHUNK;
                    acc = fold(acc, fn(base, c, e), c == 0);
                }
                return op == Op::MEAN ? acc / float(len) : acc;
            }

            static void runRows(void* ctx, size_t begin, size_t end) {
                const AxisTask* t = static_cast<const AxisTask*>(ctx);
                for (size_t r = begin; r < end; ++r) { t->o[r] = t->reduceRow(t->p + r * t->len); }
            }

            static void runRowChunks(void* ctx, size_t begin, size_t end) {
                const AxisTask* t = static_cast<const AxisTask*>(ctx);
                float (*fn)(const float*, size_t, size_t) = t->chunkFn();
                for (size_t c = begin; c < end; ++c) {
                    const size_t b = c * TENSOR_REDUCE_CHUNK;
                    const size_t e = t->len - b < TENSOR_REDUCE_CHUNK ? t->len : b + TENSOR_REDUCE_CHUNK;
                    t->part[c] = fn(t->rowBase, b, e);
                }
            }

            static void runInner(void* ctx, size_t begin, size_t end) {
                const AxisTask* t = static_cast<const AxisTask*>(ctx);
                void (*fn)(float*, const float*, size_t, size_t, size_t, size_t, size_t, bool) =
                    t->op == Op::MAX ? t->k->maxAxis : t->op == Op::MIN ? t->k->minAxis : t->k->sumAxis;
                const size_t nj = (t->inner + JB - 1) / JB;
                for (size_t item = begin; item < end; ++item) {
                    const size_t r = item / nj;
                    const size_t j0 = (item % nj) * JB;
                    const size_t j1 = t->inner - j0 < JB ? t->inner : j0 + JB;
                    float* row = t->o + r * t->inner;
                    const float* base = t->p + r * t->len * t->inner;
                    for (size_t c = 0; c < t->len; c += TENSOR_REDUCE_CHUNK) {
                        const size_t e = t->len - c < TENSOR_REDUCE_CHUNK ? t->len : c + TENSOR_REDUCE_CHUNK;
                        fn(row, base, t->inner, j0, j1, c, e, c == 0);
                    }
                    if (t->op == Op::MEAN) { t->k->divScalar(row, row, float(t->len), j0, j1); }
                }
            }

            void execute() {
                // out 이 a 와 시작 주소가 같고 축이 1 보다 길면 out 줄이 다른 줄의 아직 안 읽은 a 위에 놓일 수 있어 나누지 않습니다.
                const bool par = (o != p || len == 1) && detail::tensorShouldParallelize(TensorWork::REDUCE, outer * len * inner);
                if (inner == 1) {
                    if (!par) { runRows(this, 0, outer); return; }
                    if (outer > tensor::workerCount()) { detail::tensorParallelFor(0, outer, 1, runRows, this); return; }
                    // 줄이 적고 길면 줄마다 덩어리를 나누고, 부분 결과를 같은 순서로 합침.
                    const size_t chunks = (len + TENSOR_REDUCE_CHUNK - 1) / TENSOR_REDUCE_CHUNK;
                    part = detail::tensorScratch(chunks);
                    for (size_t r = 0; r < outer; ++r) {
                        rowBase = p + r * len;
                        detail::tensorParallelFor(0, chunks, 1, runRowChunks, this);
                        float acc = 0.0f;
                        for (size_t c = 0; c < chunks; ++c) { acc = fold(acc, part[c], c == 0); }
                        o[r] = op == Op::MEAN ? acc / float(len) : acc;
                    }
                    return;
                }
                const size_t items = outer * ((inner + JB - 1) / JB);
                if (!par) { runInner(this, 0, items); return; }
                detail::tensorParallelFor(0, items, 1, runInner, this);
            }
        };
    }

    // ==================================================================== 뷰

    TensorView::TensorView(const float* data, std::initializer_list<size_t> shape) {
        if (shape.size() > TENSOR_MAX_DIMS) {
            YR_DEBUG_ALERT("tensor: too many dimensions", shape.size());
            return;
        }
        data_ = data;
        ndim_ = uint32_t(shape.size());
        uint32_t i = 0;
        for (size_t d : shape) { dims_[i++] = d; }
    }

    TensorView::TensorView(const float* data, const size_t* shape, uint32_t ndim) {
        if (ndim > TENSOR_MAX_DIMS) {
            YR_DEBUG_ALERT("tensor: too many dimensions", ndim);
            return;
        }
        data_ = data;
        ndim_ = ndim;
        for (uint32_t i = 0; i < ndim; ++i) { dims_[i] = shape[i]; }
    }

    size_t TensorView::count() const {
        if (ndim_ == 0) { return 0; }
        size_t n = 1;
        for (uint32_t i = 0; i < ndim_; ++i) { n *= dims_[i]; }
        return n;
    }

    bool TensorView::sameShape(const TensorView& other) const {
        if (ndim_ != other.ndim_) { return false; }
        for (uint32_t i = 0; i < ndim_; ++i) {
            if (dims_[i] != other.dims_[i]) { return false; }
        }
        return true;
    }

    bool TensorView::overlapsPartly(const float* p, size_t n) const {
        if (p == data_) { return false; }
        const size_t mine = count();
        if (mine == 0 || n == 0) { return false; }
        // 서로 다른 배열의 포인터 비교는 정수로 합니다.
        const uintptr_t a0 = uintptr_t(data_), a1 = a0 + mine * sizeof(float);
        const uintptr_t b0 = uintptr_t(p), b1 = b0 + n * sizeof(float);
        return a0 < b1 && b0 < a1;
    }

    TensorMutView::TensorMutView(float* data, std::initializer_list<size_t> shape) : view_(data, shape) {}
    TensorMutView::TensorMutView(float* data, const size_t* shape, uint32_t ndim) : view_(data, shape, ndim) {}

    // ==================================================================== Tensor

    Tensor::Tensor(std::initializer_list<size_t> shape) { resize(shape); }
    Tensor::Tensor(const size_t* shape, uint32_t ndim) { resize(shape, ndim); }

    Tensor::Tensor(const Tensor& other) {
        resize(other.view_.dims_, other.view_.ndim_);
        if (other.count() > 0) { std::memcpy(data(), other.data(), other.count() * sizeof(float)); }
    }

    Tensor& Tensor::operator=(const Tensor& other) {
        if (this == &other) { return *this; }
        resize(other.view_.dims_, other.view_.ndim_);
        if (other.count() > 0) { std::memcpy(data(), other.data(), other.count() * sizeof(float)); }
        return *this;
    }

    Tensor::Tensor(Tensor&& other) noexcept : view_(other.view_), capacity_(other.capacity_) {
        other.view_ = TensorView();
        other.capacity_ = 0;
    }

    Tensor& Tensor::operator=(Tensor&& other) noexcept {
        if (this == &other) { return *this; }
        if (view_.data_) { ::operator delete(const_cast<float*>(view_.data_), std::align_val_t(64)); }
        view_ = other.view_;
        capacity_ = other.capacity_;
        other.view_ = TensorView();
        other.capacity_ = 0;
        return *this;
    }

    Tensor::~Tensor() {
        if (view_.data_) { ::operator delete(const_cast<float*>(view_.data_), std::align_val_t(64)); }
    }

    void Tensor::reshape(std::initializer_list<size_t> shape) {
        const TensorView v(view_.data_, shape);
        if (v.ndim() != shape.size()) { return; }   // 차원이 너무 많음(뷰가 알림)
        reshape(v.dims_, v.ndim_);
    }

    void Tensor::reshape(const size_t* shape, uint32_t ndim) {
        const TensorView v(view_.data_, shape, ndim);
        if (v.ndim() != ndim) { return; }
        if (v.count() != count()) {
            YR_DEBUG_ALERT("tensor: reshape changes element count", v.count(), count());
            return;
        }
        view_ = v;
    }

    void Tensor::resize(std::initializer_list<size_t> shape) {
        const TensorView v(nullptr, shape);
        if (v.ndim() != shape.size()) { return; }
        resize(v.dims_, v.ndim_);
    }

    void Tensor::resize(const size_t* shape, uint32_t ndim) {
        TensorView v(view_.data_, shape, ndim);
        if (v.ndim() != ndim) { return; }
        const size_t n = v.count();
        if (n > capacity_) {
            // 64 바이트 단위로 올려 잡습니다(정렬). 올린 몫도 용량에 넣습니다.
            const size_t bytes = (n * sizeof(float) + 63) & ~size_t(63);
            if (view_.data_) { ::operator delete(const_cast<float*>(view_.data_), std::align_val_t(64)); }
            v.data_ = static_cast<float*>(::operator new(bytes, std::align_val_t(64)));
            capacity_ = bytes / sizeof(float);
        }
        view_ = v;
    }

    Tensor& Tensor::operator+=(TensorView b) { tensor::add(*this, *this, b); return *this; }
    Tensor& Tensor::operator-=(TensorView b) { tensor::sub(*this, *this, b); return *this; }
    Tensor& Tensor::operator*=(TensorView b) { tensor::mul(*this, *this, b); return *this; }
    Tensor& Tensor::operator/=(TensorView b) { tensor::div(*this, *this, b); return *this; }
    Tensor& Tensor::operator+=(float s) { tensor::add(*this, *this, s); return *this; }
    Tensor& Tensor::operator-=(float s) { tensor::sub(*this, *this, s); return *this; }
    Tensor& Tensor::operator*=(float s) { tensor::mul(*this, *this, s); return *this; }
    Tensor& Tensor::operator/=(float s) { tensor::div(*this, *this, s); return *this; }

    // ==================================================================== 편의 연산자(할당 있음)

    Tensor operator+(TensorView a, TensorView b) {
        if (!a.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return Tensor(); }
        Tensor r(a.dims(), a.ndim());
        tensor::add(r, a, b);
        return r;
    }
    Tensor operator-(TensorView a, TensorView b) {
        if (!a.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return Tensor(); }
        Tensor r(a.dims(), a.ndim());
        tensor::sub(r, a, b);
        return r;
    }
    Tensor operator*(TensorView a, TensorView b) {
        if (!a.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return Tensor(); }
        Tensor r(a.dims(), a.ndim());
        tensor::mul(r, a, b);
        return r;
    }
    Tensor operator/(TensorView a, TensorView b) {
        if (!a.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return Tensor(); }
        Tensor r(a.dims(), a.ndim());
        tensor::div(r, a, b);
        return r;
    }
    Tensor operator+(TensorView a, float s) { Tensor r(a.dims(), a.ndim()); tensor::add(r, a, s); return r; }
    Tensor operator-(TensorView a, float s) { Tensor r(a.dims(), a.ndim()); tensor::sub(r, a, s); return r; }
    Tensor operator*(TensorView a, float s) { Tensor r(a.dims(), a.ndim()); tensor::mul(r, a, s); return r; }
    Tensor operator/(TensorView a, float s) { Tensor r(a.dims(), a.ndim()); tensor::div(r, a, s); return r; }
    Tensor operator+(float s, TensorView a) { Tensor r(a.dims(), a.ndim()); tensor::add(r, a, s); return r; }
    Tensor operator-(float s, TensorView a) { Tensor r(a.dims(), a.ndim()); tensor::sub(r, s, a); return r; }
    Tensor operator*(float s, TensorView a) { Tensor r(a.dims(), a.ndim()); tensor::mul(r, a, s); return r; }
    Tensor operator/(float s, TensorView a) { Tensor r(a.dims(), a.ndim()); tensor::div(r, s, a); return r; }

    // ==================================================================== 연산

    namespace tensor {

        void add(TensorMutView out, TensorView a, TensorView b) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                BinaryTask task{ k.add, out.data(), a.data(), b.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, BinaryTask::run, &task);
                return;
            }
            k.add(out.data(), a.data(), b.data(), 0, n);
        }

        void sub(TensorMutView out, TensorView a, TensorView b) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                BinaryTask task{ k.sub, out.data(), a.data(), b.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, BinaryTask::run, &task);
                return;
            }
            k.sub(out.data(), a.data(), b.data(), 0, n);
        }

        void mul(TensorMutView out, TensorView a, TensorView b) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                BinaryTask task{ k.mul, out.data(), a.data(), b.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, BinaryTask::run, &task);
                return;
            }
            k.mul(out.data(), a.data(), b.data(), 0, n);
        }

        void div(TensorMutView out, TensorView a, TensorView b) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                BinaryTask task{ k.div, out.data(), a.data(), b.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, BinaryTask::run, &task);
                return;
            }
            k.div(out.data(), a.data(), b.data(), 0, n);
        }

        void minimum(TensorMutView out, TensorView a, TensorView b) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                BinaryTask task{ k.minimum, out.data(), a.data(), b.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, BinaryTask::run, &task);
                return;
            }
            k.minimum(out.data(), a.data(), b.data(), 0, n);
        }

        void maximum(TensorMutView out, TensorView a, TensorView b) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                BinaryTask task{ k.maximum, out.data(), a.data(), b.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, BinaryTask::run, &task);
                return;
            }
            k.maximum(out.data(), a.data(), b.data(), 0, n);
        }

        void add(TensorMutView out, TensorView a, float s) {
            const TensorView o = out;
            if (!o.sameShape(a)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                ScalarTask task{ k.addScalar, out.data(), a.data(), s };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, ScalarTask::run, &task);
                return;
            }
            k.addScalar(out.data(), a.data(), s, 0, n);
        }

        void sub(TensorMutView out, TensorView a, float s) {
            const TensorView o = out;
            if (!o.sameShape(a)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                ScalarTask task{ k.subScalar, out.data(), a.data(), s };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, ScalarTask::run, &task);
                return;
            }
            k.subScalar(out.data(), a.data(), s, 0, n);
        }

        void sub(TensorMutView out, float s, TensorView a) {
            const TensorView o = out;
            if (!o.sameShape(a)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                ScalarTask task{ k.scalarSub, out.data(), a.data(), s };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, ScalarTask::run, &task);
                return;
            }
            k.scalarSub(out.data(), a.data(), s, 0, n);
        }

        void mul(TensorMutView out, TensorView a, float s) {
            const TensorView o = out;
            if (!o.sameShape(a)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                ScalarTask task{ k.mulScalar, out.data(), a.data(), s };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, ScalarTask::run, &task);
                return;
            }
            k.mulScalar(out.data(), a.data(), s, 0, n);
        }

        void div(TensorMutView out, TensorView a, float s) {
            const TensorView o = out;
            if (!o.sameShape(a)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                ScalarTask task{ k.divScalar, out.data(), a.data(), s };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, ScalarTask::run, &task);
                return;
            }
            k.divScalar(out.data(), a.data(), s, 0, n);
        }

        void div(TensorMutView out, float s, TensorView a) {
            const TensorView o = out;
            if (!o.sameShape(a)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                ScalarTask task{ k.scalarDiv, out.data(), a.data(), s };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, ScalarTask::run, &task);
                return;
            }
            k.scalarDiv(out.data(), a.data(), s, 0, n);
        }

        void fma(TensorMutView out, TensorView a, TensorView b, TensorView c) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b) || !o.sameShape(c)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n) || o.overlapsPartly(c.data(), n)) {
                YR_DEBUG_ALERT("tensor: out partly overlaps input");
                return;
            }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                TernaryTask task{ k.fma, out.data(), a.data(), b.data(), c.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, TernaryTask::run, &task);
                return;
            }
            k.fma(out.data(), a.data(), b.data(), c.data(), 0, n);
        }

        void axpy(TensorMutView out, float alpha, TensorView x, TensorView y) {
            const TensorView o = out;
            if (!o.sameShape(x) || !o.sameShape(y)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(x.data(), n) || o.overlapsPartly(y.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                AxpyTask task{ k.axpy, out.data(), alpha, x.data(), y.data() };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, AxpyTask::run, &task);
                return;
            }
            k.axpy(out.data(), alpha, x.data(), y.data(), 0, n);
        }

        void lerp(TensorMutView out, TensorView a, TensorView b, float t) {
            const TensorView o = out;
            if (!o.sameShape(a) || !o.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return; }
            const size_t n = o.count();
#ifndef NDEBUG
            if (o.overlapsPartly(a.data(), n) || o.overlapsPartly(b.data(), n)) { YR_DEBUG_ALERT("tensor: out partly overlaps input"); return; }
#endif
            const detail::TensorKernels& k = kernels();
            if (detail::tensorShouldParallelize(TensorWork::ELEMENTWISE, n)) {
                LerpTask task{ k.lerp, out.data(), a.data(), b.data(), t };
                detail::tensorParallelFor(0, n, TENSOR_REDUCE_CHUNK, LerpTask::run, &task);
                return;
            }
            k.lerp(out.data(), a.data(), b.data(), t, 0, n);
        }

        // 전체 리덕션: 덩어리마다 부분 결과 → 앞에서부터 차례로 합침(단계·스레드 수와 무관한 식).
        // 나눌 때는 덩어리 부분 결과를 부른 스레드의 임시에 모은 뒤 같은 순서로 합칩니다.

        float sum(TensorView a) {
            const detail::TensorKernels& k = kernels();
            const size_t n = a.count();
            float total = 0.0f;
            if (detail::tensorShouldParallelize(TensorWork::REDUCE, n)) {
                const size_t chunks = (n + TENSOR_REDUCE_CHUNK - 1) / TENSOR_REDUCE_CHUNK;
                ChunkTask task{ k.sumChunk, a.data(), n, detail::tensorScratch(chunks) };
                detail::tensorParallelFor(0, chunks, 1, ChunkTask::run, &task);
                for (size_t c = 0; c < chunks; ++c) { total += task.part[c]; }
                return total;
            }
            for (size_t c = 0; c < n; c += TENSOR_REDUCE_CHUNK) {
                const size_t e = n - c < TENSOR_REDUCE_CHUNK ? n : c + TENSOR_REDUCE_CHUNK;
                total += k.sumChunk(a.data(), c, e);
            }
            return total;
        }

        float max(TensorView a) {
            const size_t n = a.count();
            if (n == 0) { YR_DEBUG_ALERT("tensor: max of empty tensor"); return QUIET_NAN; }
            const detail::TensorKernels& k = kernels();
            float m = -INF;
            if (detail::tensorShouldParallelize(TensorWork::REDUCE, n)) {
                const size_t chunks = (n + TENSOR_REDUCE_CHUNK - 1) / TENSOR_REDUCE_CHUNK;
                ChunkTask task{ k.maxChunk, a.data(), n, detail::tensorScratch(chunks) };
                detail::tensorParallelFor(0, chunks, 1, ChunkTask::run, &task);
                for (size_t c = 0; c < chunks; ++c) { const float x = task.part[c]; m = m > x ? m : x; }
                return m;
            }
            for (size_t c = 0; c < n; c += TENSOR_REDUCE_CHUNK) {
                const size_t e = n - c < TENSOR_REDUCE_CHUNK ? n : c + TENSOR_REDUCE_CHUNK;
                const float x = k.maxChunk(a.data(), c, e);
                m = m > x ? m : x;
            }
            return m;
        }

        float min(TensorView a) {
            const size_t n = a.count();
            if (n == 0) { YR_DEBUG_ALERT("tensor: min of empty tensor"); return QUIET_NAN; }
            const detail::TensorKernels& k = kernels();
            float m = INF;
            if (detail::tensorShouldParallelize(TensorWork::REDUCE, n)) {
                const size_t chunks = (n + TENSOR_REDUCE_CHUNK - 1) / TENSOR_REDUCE_CHUNK;
                ChunkTask task{ k.minChunk, a.data(), n, detail::tensorScratch(chunks) };
                detail::tensorParallelFor(0, chunks, 1, ChunkTask::run, &task);
                for (size_t c = 0; c < chunks; ++c) { const float x = task.part[c]; m = m < x ? m : x; }
                return m;
            }
            for (size_t c = 0; c < n; c += TENSOR_REDUCE_CHUNK) {
                const size_t e = n - c < TENSOR_REDUCE_CHUNK ? n : c + TENSOR_REDUCE_CHUNK;
                const float x = k.minChunk(a.data(), c, e);
                m = m < x ? m : x;
            }
            return m;
        }

        float dot(TensorView a, TensorView b) {
            if (!a.sameShape(b)) { YR_DEBUG_ALERT("tensor: shape mismatch"); return 0.0f; }
            const detail::TensorKernels& k = kernels();
            const size_t n = a.count();
            float total = 0.0f;
            if (detail::tensorShouldParallelize(TensorWork::REDUCE, n)) {
                const size_t chunks = (n + TENSOR_REDUCE_CHUNK - 1) / TENSOR_REDUCE_CHUNK;
                DotChunkTask task{ k.dotChunk, a.data(), b.data(), n, detail::tensorScratch(chunks) };
                detail::tensorParallelFor(0, chunks, 1, DotChunkTask::run, &task);
                for (size_t c = 0; c < chunks; ++c) { total += task.part[c]; }
                return total;
            }
            for (size_t c = 0; c < n; c += TENSOR_REDUCE_CHUNK) {
                const size_t e = n - c < TENSOR_REDUCE_CHUNK ? n : c + TENSOR_REDUCE_CHUNK;
                total += k.dotChunk(a.data(), b.data(), c, e);
            }
            return total;
        }

        // 축 리덕션. 계산은 AxisTask(안쪽이 1 이면 줄마다 덩어리 꼴, 아니면 축 커널로 k 덩어리마다 out 줄에 합침).
        // out 이 a 와 시작 주소가 같아도 됩니다: 단일 스레드 순서에서 out 줄 o 는 a 의 이미 다 읽은 앞쪽에만 놓입니다
        // (그래서 이 경우 축이 1 보다 길면 나누지 않음, AxisTask::execute).

        void sumAxis(TensorMutView out, TensorView a, uint32_t axis) {
            const AxisFold f(out, a, axis);
            if (!f.ok) { return; }
            float* o = out.data();
            if (f.outer * f.inner == 0) { return; }
            if (f.len == 0) {
                for (size_t i = 0; i < f.outer * f.inner; ++i) { o[i] = 0.0f; }
                return;
            }
            AxisTask task{ &kernels(), AxisTask::Op::SUM, o, a.data(), f.outer, f.len, f.inner };
            task.execute();
        }

        void maxAxis(TensorMutView out, TensorView a, uint32_t axis) {
            const AxisFold f(out, a, axis);
            if (!f.ok) { return; }
            float* o = out.data();
            if (f.outer * f.inner == 0) { return; }
            if (f.len == 0) {
                YR_DEBUG_ALERT("tensor: max over empty axis");
                for (size_t i = 0; i < f.outer * f.inner; ++i) { o[i] = QUIET_NAN; }
                return;
            }
            AxisTask task{ &kernels(), AxisTask::Op::MAX, o, a.data(), f.outer, f.len, f.inner };
            task.execute();
        }

        void minAxis(TensorMutView out, TensorView a, uint32_t axis) {
            const AxisFold f(out, a, axis);
            if (!f.ok) { return; }
            float* o = out.data();
            if (f.outer * f.inner == 0) { return; }
            if (f.len == 0) {
                YR_DEBUG_ALERT("tensor: min over empty axis");
                for (size_t i = 0; i < f.outer * f.inner; ++i) { o[i] = QUIET_NAN; }
                return;
            }
            AxisTask task{ &kernels(), AxisTask::Op::MIN, o, a.data(), f.outer, f.len, f.inner };
            task.execute();
        }

        void meanAxis(TensorMutView out, TensorView a, uint32_t axis) {
            const AxisFold f(out, a, axis);
            if (!f.ok) { return; }
            float* o = out.data();
            if (f.outer * f.inner == 0) { return; }
            if (f.len == 0) {
                for (size_t i = 0; i < f.outer * f.inner; ++i) { o[i] = QUIET_NAN; }
                return;
            }
            AxisTask task{ &kernels(), AxisTask::Op::MEAN, o, a.data(), f.outer, f.len, f.inner };
            task.execute();
        }
    }
}
