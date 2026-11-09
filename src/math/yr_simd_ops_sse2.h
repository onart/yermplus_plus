#ifndef YR_SIMD_OPS_SSE2_H_
#define YR_SIMD_OPS_SSE2_H_

// yr_simd_ops.h 의 SSE2 판(x86-64, 웹 wasm SIMD128). 직접 포함하지 말고 yr_simd_ops.h 를 포함하십시오.
// 모든 함수는 들어올 때 _mm_load_ps, 나갈 때 _mm_store_ps 를 합니다. 다 읽은 뒤에 쓰므로 제자리도 됩니다.

#include <cmath>
#include <cstdint>
#include <emmintrin.h>

#include "yr_const_divisor.h"

namespace yr::simd {

    namespace detail {
        /// 칸마다 부호 비트만 켠 값(-0.0f).
        inline __m128 signMask4() { return _mm_set1_ps(-0.0f); }
        /// 칸마다 |e| < 무한이면 모든 비트를 켭니다(NaN 은 꺼짐).
        inline __m128 finiteMask4(__m128 e) { return _mm_cmplt_ps(_mm_andnot_ps(signMask4(), e), _mm_set1_ps(HUGE_VALF)); }
        /// mask 가 켜진 칸은 a, 꺼진 칸은 b.
        inline __m128 select4(__m128 mask, __m128 a, __m128 b) { return _mm_or_ps(_mm_and_ps(mask, a), _mm_andnot_ps(mask, b)); }
    }

    // ------------------------------------------------------------ 채우기
    inline void set4(float* out, float a) { _mm_store_ps(out, _mm_set1_ps(a)); }
    inline void set4(float* out, float x, float y, float z, float w) { _mm_store_ps(out, _mm_setr_ps(x, y, z, w)); }
    /// 정렬되지 않은 4칸을 읽어 옵니다.
    inline void loadu4(float* out, const float* p) { _mm_store_ps(out, _mm_loadu_ps(p)); }

    // ------------------------------------------------------------ 칸별 산술
    inline void add4(float* out, const float* a, const float* b) { _mm_store_ps(out, _mm_add_ps(_mm_load_ps(a), _mm_load_ps(b))); }
    inline void sub4(float* out, const float* a, const float* b) { _mm_store_ps(out, _mm_sub_ps(_mm_load_ps(a), _mm_load_ps(b))); }
    inline void mul4(float* out, const float* a, const float* b) { _mm_store_ps(out, _mm_mul_ps(_mm_load_ps(a), _mm_load_ps(b))); }
    inline void div4(float* out, const float* a, const float* b) { _mm_store_ps(out, _mm_div_ps(_mm_load_ps(a), _mm_load_ps(b))); }
    inline void add4(float* out, const float* a, float s) { _mm_store_ps(out, _mm_add_ps(_mm_load_ps(a), _mm_set1_ps(s))); }
    inline void sub4(float* out, const float* a, float s) { _mm_store_ps(out, _mm_sub_ps(_mm_load_ps(a), _mm_set1_ps(s))); }
    inline void mul4(float* out, const float* a, float s) { _mm_store_ps(out, _mm_mul_ps(_mm_load_ps(a), _mm_set1_ps(s))); }
    inline void div4(float* out, const float* a, float s) { _mm_store_ps(out, _mm_div_ps(_mm_load_ps(a), _mm_set1_ps(s))); }
    /// out[i] = s - a[i].
    inline void sub4(float* out, float s, const float* a) { _mm_store_ps(out, _mm_sub_ps(_mm_set1_ps(s), _mm_load_ps(a))); }
    inline void neg4(float* out, const float* a) { _mm_store_ps(out, _mm_xor_ps(_mm_load_ps(a), detail::signMask4())); }
    inline void abs4(float* out, const float* a) { _mm_store_ps(out, _mm_andnot_ps(detail::signMask4(), _mm_load_ps(a))); }
    /// 칸별 최소·최대. NaN 이 낀 칸의 결과는 판마다 다릅니다(보장 안 함).
    inline void min4(float* out, const float* a, const float* b) { _mm_store_ps(out, _mm_min_ps(_mm_load_ps(a), _mm_load_ps(b))); }
    inline void max4(float* out, const float* a, const float* b) { _mm_store_ps(out, _mm_max_ps(_mm_load_ps(a), _mm_load_ps(b))); }
    // 역수·역제곱근은 근사 명령(유효 약 12비트) 뒤 뉴턴-랩슨 한 번(상대 오차 3e-7 이하, 측정 최대 2.4e-7)입니다. 0·무한은 정확한 값(무한·0)이고,
    // 비정규 수 입력은 0 으로, 결과가 비정규 수 범위면 0 으로 나옵니다. 웹(wasm)에서는 근사 명령이 정확한 나눗셈이라 거의 정확합니다.
    /// out[i] = 1 / a[i].
    inline void rcp4(float* out, const float* a) {
        const __m128 v = _mm_load_ps(a);
        const __m128 r = _mm_rcp_ps(v);
        const __m128 e = _mm_mul_ps(v, r);
        const __m128 refined = _mm_mul_ps(r, _mm_sub_ps(_mm_set1_ps(2.0f), e));
        _mm_store_ps(out, detail::select4(detail::finiteMask4(e), refined, r));   // 0·무한이면 e 가 NaN·무한 → 근사값(무한·0)
    }
    inline void sqrt4(float* out, const float* a) { _mm_store_ps(out, _mm_sqrt_ps(_mm_load_ps(a))); }
    /// out[i] = 1 / sqrt(a[i]).
    inline void rsqrt4(float* out, const float* a) {
        const __m128 v = _mm_load_ps(a);
        const __m128 r = _mm_rsqrt_ps(v);
        const __m128 e = _mm_mul_ps(_mm_mul_ps(v, r), r);
        const __m128 refined = _mm_mul_ps(_mm_mul_ps(_mm_set1_ps(0.5f), r), _mm_sub_ps(_mm_set1_ps(3.0f), e));
        _mm_store_ps(out, detail::select4(detail::finiteMask4(e), refined, r));   // 0·무한이면 e 가 NaN·무한 → 근사값(무한·0)
    }

    /// out[i] = a[P_i].
    template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3>
    inline void swizzle4(float* out, const float* a) {
        const __m128 v = _mm_load_ps(a);
        _mm_store_ps(out, _mm_shuffle_ps(v, v, _MM_SHUFFLE(int(P3), int(P2), int(P1), int(P0))));
    }

    // ------------------------------------------------------------ 칸을 모으는 연산
    /// 앞 N칸의 내적(N = 2, 3, 4). 더하는 순서는 모든 판이 같습니다.
    template<int N>
    inline float dot4(const float* a, const float* b) {
        static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");
        const __m128 m = _mm_mul_ps(_mm_load_ps(a), _mm_load_ps(b));
        if constexpr (N == 2) { return _mm_cvtss_f32(_mm_add_ss(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(1, 1, 1, 1)))); }
        else if constexpr (N == 3) {
            const __m128 s = _mm_add_ss(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(1, 1, 1, 1)));   // m0 + m1
            return _mm_cvtss_f32(_mm_add_ss(s, _mm_movehl_ps(m, m)));                         // + m2
        }
        else if constexpr (N == 4) {
            const __m128 s = _mm_add_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1)));   // [m0+m1, _, m2+m3, _]
            return _mm_cvtss_f32(_mm_add_ss(s, _mm_movehl_ps(s, s)));
        }
        else { return 0.0f; }
    }
    /// out[i] = dot4<4>(m + 4i, v). m 은 16칸(4행). out 은 v 와 같아도 됩니다.
    /// 곱 4번 뒤 셔플로 모아 더함(더하는 순서는 dot4<4> 와 같음: (x+y)+(z+w)).
    inline void dot4x4(float* out, const float* m, const float* v) {
        const __m128 vv = _mm_load_ps(v);
        const __m128 p0 = _mm_mul_ps(_mm_load_ps(m), vv), p1 = _mm_mul_ps(_mm_load_ps(m + 4), vv);
        const __m128 p2 = _mm_mul_ps(_mm_load_ps(m + 8), vv), p3 = _mm_mul_ps(_mm_load_ps(m + 12), vv);
        const __m128 s01 = _mm_add_ps(_mm_shuffle_ps(p0, p1, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_ps(p0, p1, _MM_SHUFFLE(3, 1, 3, 1)));   // [0xy, 0zw, 1xy, 1zw]
        const __m128 s23 = _mm_add_ps(_mm_shuffle_ps(p2, p3, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_ps(p2, p3, _MM_SHUFFLE(3, 1, 3, 1)));
        _mm_store_ps(out, _mm_add_ps(_mm_shuffle_ps(s01, s23, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_ps(s01, s23, _MM_SHUFFLE(3, 1, 3, 1))));
    }
    /// out[i] = dot4<4>(m + 4i, v) (i < 3), out[3] = 0. m 은 12칸(3행, 행마다 4칸). out 은 v 와 같아도 됩니다.
    /// dot4x4 에서 넷째 행을 0 으로 둔 꼴(넷째 칸은 0+0 이라 정확히 0).
    inline void dot4x3(float* out, const float* m, const float* v) {
        const __m128 vv = _mm_load_ps(v), z = _mm_setzero_ps();
        const __m128 p0 = _mm_mul_ps(_mm_load_ps(m), vv), p1 = _mm_mul_ps(_mm_load_ps(m + 4), vv), p2 = _mm_mul_ps(_mm_load_ps(m + 8), vv);
        const __m128 s01 = _mm_add_ps(_mm_shuffle_ps(p0, p1, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_ps(p0, p1, _MM_SHUFFLE(3, 1, 3, 1)));
        const __m128 s2z = _mm_add_ps(_mm_shuffle_ps(p2, z, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_ps(p2, z, _MM_SHUFFLE(3, 1, 3, 1)));
        _mm_store_ps(out, _mm_add_ps(_mm_shuffle_ps(s01, s2z, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_ps(s01, s2z, _MM_SHUFFLE(3, 1, 3, 1))));
    }
    /// 3x3 전치. 행마다 4칸(넷째 칸은 패딩)이고, 결과의 넷째 칸은 0. out 은 m 과 같아도 됩니다.
    /// transpose4x4 에서 넷째 행을 0 으로 두고 세 행만 저장.
    inline void transpose3x3(float* out, const float* m) {
        const __m128 r0 = _mm_load_ps(m), r1 = _mm_load_ps(m + 4), r2 = _mm_load_ps(m + 8), z = _mm_setzero_ps();
        const __m128 t0 = _mm_unpacklo_ps(r0, r1), t1 = _mm_unpacklo_ps(r2, z);   // [a0 b0 a1 b1], [c0 0 c1 0]
        const __m128 t2 = _mm_unpackhi_ps(r0, r1), t3 = _mm_unpackhi_ps(r2, z);   // [a2 b2 a3 b3], [c2 0 c3 0]
        _mm_store_ps(out, _mm_movelh_ps(t0, t1));
        _mm_store_ps(out + 4, _mm_movehl_ps(t1, t0));
        _mm_store_ps(out + 8, _mm_movelh_ps(t2, t3));
    }
    /// 16칸(4행)의 전치. out 은 m 과 같아도 됩니다. unpack 4번 + movelh/movehl 4번.
    inline void transpose4x4(float* out, const float* m) {
        const __m128 r0 = _mm_load_ps(m), r1 = _mm_load_ps(m + 4), r2 = _mm_load_ps(m + 8), r3 = _mm_load_ps(m + 12);
        const __m128 t0 = _mm_unpacklo_ps(r0, r1), t1 = _mm_unpacklo_ps(r2, r3);   // [a0 b0 a1 b1], [c0 d0 c1 d1]
        const __m128 t2 = _mm_unpackhi_ps(r0, r1), t3 = _mm_unpackhi_ps(r2, r3);   // [a2 b2 a3 b3], [c2 d2 c3 d3]
        _mm_store_ps(out, _mm_movelh_ps(t0, t1));
        _mm_store_ps(out + 4, _mm_movehl_ps(t1, t0));
        _mm_store_ps(out + 8, _mm_movelh_ps(t2, t3));
        _mm_store_ps(out + 12, _mm_movehl_ps(t3, t2));
    }
    /// 사원수 해밀턴 곱 out = a × b. 저장은 (x, y, z, w). out 은 a·b 와 같아도 됩니다.
    /// r = aw·b + ax·[bw, -bz, by, -bx] + ay·[bz, bw, -bx, -by] + az·[-by, bx, bw, -bz], 더하는 순서 (aw·+ax·)+(ay·+az·).
    inline void qmul4(float* out, const float* a, const float* b) {
        const __m128 va = _mm_load_ps(a), vb = _mm_load_ps(b);
        const __m128 b1 = _mm_xor_ps(_mm_shuffle_ps(vb, vb, _MM_SHUFFLE(0, 1, 2, 3)), _mm_castsi128_ps(_mm_setr_epi32(0, INT32_MIN, 0, INT32_MIN)));
        const __m128 b2 = _mm_xor_ps(_mm_shuffle_ps(vb, vb, _MM_SHUFFLE(1, 0, 3, 2)), _mm_castsi128_ps(_mm_setr_epi32(0, 0, INT32_MIN, INT32_MIN)));
        const __m128 b3 = _mm_xor_ps(_mm_shuffle_ps(vb, vb, _MM_SHUFFLE(2, 3, 0, 1)), _mm_castsi128_ps(_mm_setr_epi32(INT32_MIN, 0, 0, INT32_MIN)));
        const __m128 s0 = _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(va, va, _MM_SHUFFLE(3, 3, 3, 3)), vb), _mm_mul_ps(_mm_shuffle_ps(va, va, _MM_SHUFFLE(0, 0, 0, 0)), b1));
        const __m128 s1 = _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(va, va, _MM_SHUFFLE(1, 1, 1, 1)), b2), _mm_mul_ps(_mm_shuffle_ps(va, va, _MM_SHUFFLE(2, 2, 2, 2)), b3));
        _mm_store_ps(out, _mm_add_ps(s0, s1));
    }
    /// 앞 3칸의 외적. 넷째 칸은 0.
    inline void cross3of4(float* out, const float* a, const float* b) {
        const __m128 va = _mm_load_ps(a), vb = _mm_load_ps(b);
        const __m128 aYzx = _mm_shuffle_ps(va, va, _MM_SHUFFLE(3, 0, 2, 1));
        const __m128 bYzx = _mm_shuffle_ps(vb, vb, _MM_SHUFFLE(3, 0, 2, 1));
        const __m128 c = _mm_sub_ps(_mm_mul_ps(va, bYzx), _mm_mul_ps(aYzx, vb));          // [z, x, y, 0]
        const __m128 keepXyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));           // 무한·NaN 이 있어도 넷째 칸은 0
        _mm_store_ps(out, _mm_and_ps(_mm_shuffle_ps(c, c, _MM_SHUFFLE(3, 0, 2, 1)), keepXyz));
    }
    /// 앞 N칸이 모두 |a - b| <= eps 면 참.
    template<int N>
    inline bool nearEqual4(const float* a, const float* b, float eps) {
        static_assert(N >= 1 && N <= 4, "nearEqual4<N>: N 은 1~4");
        const __m128 d = _mm_andnot_ps(detail::signMask4(), _mm_sub_ps(_mm_load_ps(a), _mm_load_ps(b)));
        const int ok = _mm_movemask_ps(_mm_cmple_ps(d, _mm_set1_ps(eps)));   // NaN 은 거짓
        return (ok & ((1 << N) - 1)) == ((1 << N) - 1);
    }
    /// 앞 N칸이 모두 a <= b 면 참(NaN 칸은 거짓).
    template<int N>
    inline bool lessEqual4(const float* a, const float* b) {
        static_assert(N >= 1 && N <= 4, "lessEqual4<N>: N 은 1~4");
        const int ok = _mm_movemask_ps(_mm_cmple_ps(_mm_load_ps(a), _mm_load_ps(b)));
        return (ok & ((1 << N) - 1)) == ((1 << N) - 1);
    }
    /// 칸 i 가 a[i] <= b[i] 면 비트 i 가 1(NaN 칸은 0). 4칸 묶음 커널이 칸별 결과를 한 번에 꺼낼 때 씁니다.
    inline int lessEqualMask4(const float* a, const float* b) { return _mm_movemask_ps(_mm_cmple_ps(_mm_load_ps(a), _mm_load_ps(b))); }
}

// ================================================================ 정수 4칸(int32_t·uint32_t)
// 덧셈·뺄셈·곱·부호 바꾸기는 2의 보수 감싸기. 나눗셈은 yr_math.cpp(detail::div4·mod4).
// float → 정수 변환은 포화: int 는 범위 밖이면 INT_MAX·INT_MIN, uint 는 음수면 0·너무 크면 UINT_MAX, NaN 은 0.
// SSE2 에는 32비트 곱(하위)·min·max·부호 없는 비교·부호 없는 변환이 없어 조합으로 만듭니다.
namespace yr::simd {

    namespace detail {
        inline __m128i loadi(const void* p) { return _mm_load_si128(static_cast<const __m128i*>(p)); }
        inline void storei(void* p, __m128i v) { _mm_store_si128(static_cast<__m128i*>(p), v); }
        /// 32비트 곱의 하위 32비트(부호 무관). 짝수 칸·홀수 칸을 _mm_mul_epu32 로 따로 곱해 모음.
        inline __m128i mullo32(__m128i a, __m128i b) {
            const __m128i even = _mm_mul_epu32(a, b);
            const __m128i odd = _mm_mul_epu32(_mm_srli_epi64(a, 32), _mm_srli_epi64(b, 32));
            return _mm_unpacklo_epi32(_mm_shuffle_epi32(even, _MM_SHUFFLE(0, 0, 2, 0)), _mm_shuffle_epi32(odd, _MM_SHUFFLE(0, 0, 2, 0)));
        }
        /// mask 가 켜진 칸은 a, 꺼진 칸은 b.
        inline __m128i selecti(__m128i mask, __m128i a, __m128i b) { return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b)); }
        /// 부호 없는 비교를 부호 있는 비교로: 최상위 비트를 뒤집음.
        inline __m128i flipSign(__m128i a) { return _mm_xor_si128(a, _mm_set1_epi32(INT32_MIN)); }
        /// 버림 변환(cvttps)을 포화로: 범위 밖은 cvttps 가 0x80000000 을 주므로 x >= 2^31 칸은 뒤집어 INT_MAX, NaN 칸은 0.
        inline __m128i saturateInt(__m128i t, __m128 x) {
            t = _mm_xor_si128(t, _mm_castps_si128(_mm_cmpge_ps(x, _mm_set1_ps(2147483648.0f))));
            return _mm_and_si128(t, _mm_castps_si128(_mm_cmpord_ps(x, x)));
        }
        /// SSE2 에는 roundps 가 없어 버림 변환으로 floor·ceil 을 만듭니다. |x| >= 2^23 이면 이미 정수(또는 무한·NaN)라 그대로.
        inline __m128 floorPs(__m128 x) {
            const __m128 small = _mm_cmplt_ps(_mm_andnot_ps(_mm_set1_ps(-0.0f), x), _mm_set1_ps(8388608.0f));
            __m128 t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x));
            t = _mm_sub_ps(t, _mm_and_ps(_mm_cmpgt_ps(t, x), _mm_set1_ps(1.0f)));
            return _mm_or_ps(_mm_and_ps(small, t), _mm_andnot_ps(small, x));
        }
        inline __m128 ceilPs(__m128 x) {
            const __m128 small = _mm_cmplt_ps(_mm_andnot_ps(_mm_set1_ps(-0.0f), x), _mm_set1_ps(8388608.0f));
            __m128 t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x));
            t = _mm_add_ps(t, _mm_and_ps(_mm_cmplt_ps(t, x), _mm_set1_ps(1.0f)));
            return _mm_or_ps(_mm_and_ps(small, t), _mm_andnot_ps(small, x));
        }
    }

#define YR_DETAIL_INT4_OPS(T)                                                                                                   \
    inline void set4(T* out, T a) { detail::storei(out, _mm_set1_epi32(int(a))); }                                             \
    inline void set4(T* out, T x, T y, T z, T w) { detail::storei(out, _mm_setr_epi32(int(x), int(y), int(z), int(w))); }      \
    inline void loadu4(T* out, const T* p) { detail::storei(out, _mm_loadu_si128(reinterpret_cast<const __m128i*>(p))); }      \
    inline void add4(T* out, const T* a, const T* b) { detail::storei(out, _mm_add_epi32(detail::loadi(a), detail::loadi(b))); } \
    inline void sub4(T* out, const T* a, const T* b) { detail::storei(out, _mm_sub_epi32(detail::loadi(a), detail::loadi(b))); } \
    inline void mul4(T* out, const T* a, const T* b) { detail::storei(out, detail::mullo32(detail::loadi(a), detail::loadi(b))); } \
    inline void add4(T* out, const T* a, T s) { detail::storei(out, _mm_add_epi32(detail::loadi(a), _mm_set1_epi32(int(s)))); } \
    inline void sub4(T* out, const T* a, T s) { detail::storei(out, _mm_sub_epi32(detail::loadi(a), _mm_set1_epi32(int(s)))); } \
    inline void mul4(T* out, const T* a, T s) { detail::storei(out, detail::mullo32(detail::loadi(a), _mm_set1_epi32(int(s)))); } \
    inline void neg4(T* out, const T* a) { detail::storei(out, _mm_sub_epi32(_mm_setzero_si128(), detail::loadi(a))); }        \
    inline void and4(T* out, const T* a, const T* b) { detail::storei(out, _mm_and_si128(detail::loadi(a), detail::loadi(b))); } \
    inline void or4(T* out, const T* a, const T* b) { detail::storei(out, _mm_or_si128(detail::loadi(a), detail::loadi(b))); }  \
    inline void xor4(T* out, const T* a, const T* b) { detail::storei(out, _mm_xor_si128(detail::loadi(a), detail::loadi(b))); } \
    inline void not4(T* out, const T* a) { const __m128i v = detail::loadi(a); detail::storei(out, _mm_xor_si128(v, _mm_cmpeq_epi32(v, v))); } \
    /** 왼쪽 시프트. n >= 32 면 0(psll 이 그렇게 함). */                                                                       \
    inline void shl4(T* out, const T* a, uint32_t n) { detail::storei(out, _mm_sll_epi32(detail::loadi(a), _mm_cvtsi32_si128(int(n)))); } \
    inline bool equal4(const T* a, const T* b) { return _mm_movemask_epi8(_mm_cmpeq_epi32(detail::loadi(a), detail::loadi(b))) == 0xFFFF; } \
    /** 앞 N칸의 내적(감싸기 — 정수 덧셈은 순서와 무관). */                                                                    \
    template<int N> inline T dot4(const T* a, const T* b) {                                                                   \
        static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");                                                                  \
        const __m128i p = detail::mullo32(detail::loadi(a), detail::loadi(b));                                                \
        const __m128i s = _mm_add_epi32(p, _mm_shuffle_epi32(p, _MM_SHUFFLE(2, 3, 0, 1)));   /* [p0+p1, _, p2+p3, _] */       \
        if constexpr (N == 2) { return T(_mm_cvtsi128_si32(s)); }                                                             \
        else if constexpr (N == 3) { return T(_mm_cvtsi128_si32(_mm_add_epi32(s, _mm_shuffle_epi32(p, _MM_SHUFFLE(2, 2, 2, 2))))); } \
        else if constexpr (N == 4) { return T(_mm_cvtsi128_si32(_mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(1, 0, 3, 2))))); } \
        else { return T(0); }                                                                                                 \
    }

    YR_DETAIL_INT4_OPS(int32_t)
    YR_DETAIL_INT4_OPS(uint32_t)
#undef YR_DETAIL_INT4_OPS

    /// 산술 오른쪽 시프트(부호 채움). n >= 32 면 부호 비트로 채움(psrad 가 그렇게 함).
    inline void shr4(int32_t* out, const int32_t* a, uint32_t n) { detail::storei(out, _mm_sra_epi32(detail::loadi(a), _mm_cvtsi32_si128(int(n)))); }
    /// 논리 오른쪽 시프트. n >= 32 면 0.
    inline void shr4(uint32_t* out, const uint32_t* a, uint32_t n) { detail::storei(out, _mm_srl_epi32(detail::loadi(a), _mm_cvtsi32_si128(int(n)))); }
    inline void min4(int32_t* out, const int32_t* a, const int32_t* b) {
        const __m128i va = detail::loadi(a), vb = detail::loadi(b);
        detail::storei(out, detail::selecti(_mm_cmpgt_epi32(va, vb), vb, va));
    }
    inline void max4(int32_t* out, const int32_t* a, const int32_t* b) {
        const __m128i va = detail::loadi(a), vb = detail::loadi(b);
        detail::storei(out, detail::selecti(_mm_cmpgt_epi32(vb, va), vb, va));
    }
    inline void min4(uint32_t* out, const uint32_t* a, const uint32_t* b) {
        const __m128i va = detail::loadi(a), vb = detail::loadi(b);
        detail::storei(out, detail::selecti(_mm_cmpgt_epi32(detail::flipSign(va), detail::flipSign(vb)), vb, va));
    }
    inline void max4(uint32_t* out, const uint32_t* a, const uint32_t* b) {
        const __m128i va = detail::loadi(a), vb = detail::loadi(b);
        detail::storei(out, detail::selecti(_mm_cmpgt_epi32(detail::flipSign(vb), detail::flipSign(va)), vb, va));
    }
    /// INT_MIN 은 그대로(감싸기). (a ^ s) - s, s = a >> 31.
    inline void abs4(int32_t* out, const int32_t* a) {
        const __m128i v = detail::loadi(a), s = _mm_srai_epi32(v, 31);
        detail::storei(out, _mm_sub_epi32(_mm_xor_si128(v, s), s));
    }

    // ------------------------------------------------------------ 미리 셈한 제수(spec-15, ConstDivisor)
    // MAGIC: 짝·홀 칸을 64비트 두 칸씩 |a|·m 으로 곱해(m 의 아래·위 32비트를 따로 곱해 더함) s 만큼 밀고 아래 32비트를 모읍니다.
    // checked() 면 한 칸이라도 |a| > limit 일 때 그 벡터만 칸별 스칼라(ConstDivisor::div·mod). 부호는 XOR·빼기로 분기 없이.
    inline void div4(uint32_t* out, const uint32_t* a, const ConstDivisor<uint32_t>& d) {
        using P = ConstDivisor<uint32_t>::Path;
        const __m128i va = detail::loadi(a);
        switch (d.path()) {
        case P::MAGIC: {
            if (d.checked() && _mm_movemask_epi8(_mm_cmpgt_epi32(detail::flipSign(va), _mm_set1_epi32(int(d.limit() ^ 0x80000000u)))) != 0) {
                alignas(16) const uint32_t r[4] = { d.div(a[0]), d.div(a[1]), d.div(a[2]), d.div(a[3]) };
                detail::storei(out, detail::loadi(r));
                return;
            }
            const __m128i mlo = _mm_set1_epi32(int(uint32_t(d.magic()))), mhi = _mm_set1_epi32(int(uint32_t(d.magic() >> 32)));
            const __m128i cnt = _mm_cvtsi32_si128(int(d.shift()));
            const __m128i vo = _mm_srli_epi64(va, 32);
            const __m128i qe = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(va, mlo), _mm_slli_epi64(_mm_mul_epu32(va, mhi), 32)), cnt);
            const __m128i qo = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(vo, mlo), _mm_slli_epi64(_mm_mul_epu32(vo, mhi), 32)), cnt);
            detail::storei(out, _mm_unpacklo_epi32(_mm_shuffle_epi32(qe, _MM_SHUFFLE(0, 0, 2, 0)), _mm_shuffle_epi32(qo, _MM_SHUFFLE(0, 0, 2, 0))));
            return;
        }
        case P::POW2: detail::storei(out, _mm_srl_epi32(va, _mm_cvtsi32_si128(int(d.shift())))); return;
        case P::UNIT: detail::storei(out, va); return;
        default: detail::storei(out, _mm_setzero_si128()); return;
        }
    }
    inline void mod4(uint32_t* out, const uint32_t* a, const ConstDivisor<uint32_t>& d) {
        using P = ConstDivisor<uint32_t>::Path;
        const __m128i va = detail::loadi(a);
        switch (d.path()) {
        case P::MAGIC: {
            if (d.checked() && _mm_movemask_epi8(_mm_cmpgt_epi32(detail::flipSign(va), _mm_set1_epi32(int(d.limit() ^ 0x80000000u)))) != 0) {
                alignas(16) const uint32_t r[4] = { d.mod(a[0]), d.mod(a[1]), d.mod(a[2]), d.mod(a[3]) };
                detail::storei(out, detail::loadi(r));
                return;
            }
            const __m128i mlo = _mm_set1_epi32(int(uint32_t(d.magic()))), mhi = _mm_set1_epi32(int(uint32_t(d.magic() >> 32)));
            const __m128i cnt = _mm_cvtsi32_si128(int(d.shift()));
            const __m128i vo = _mm_srli_epi64(va, 32);
            const __m128i qe = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(va, mlo), _mm_slli_epi64(_mm_mul_epu32(va, mhi), 32)), cnt);
            const __m128i qo = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(vo, mlo), _mm_slli_epi64(_mm_mul_epu32(vo, mhi), 32)), cnt);
            const __m128i q = _mm_unpacklo_epi32(_mm_shuffle_epi32(qe, _MM_SHUFFLE(0, 0, 2, 0)), _mm_shuffle_epi32(qo, _MM_SHUFFLE(0, 0, 2, 0)));
            detail::storei(out, _mm_sub_epi32(va, detail::mullo32(q, _mm_set1_epi32(int(d.absDivisor())))));
            return;
        }
        case P::POW2: detail::storei(out, _mm_and_si128(va, _mm_set1_epi32(int(d.absDivisor() - 1)))); return;
        case P::UNIT: detail::storei(out, _mm_setzero_si128()); return;
        default: detail::storei(out, va); return;
        }
    }
    inline void div4(int32_t* out, const int32_t* a, const ConstDivisor<int32_t>& d) {
        using P = ConstDivisor<int32_t>::Path;
        const __m128i va = detail::loadi(a);
        const __m128i ds = _mm_set1_epi32(int(d.divisorSign()));
        switch (d.path()) {
        case P::MAGIC: {
            const __m128i sa = _mm_srai_epi32(va, 31);
            const __m128i ua = _mm_sub_epi32(_mm_xor_si128(va, sa), sa);
            if (d.checked() && _mm_movemask_epi8(_mm_cmpgt_epi32(detail::flipSign(ua), _mm_set1_epi32(int(d.limit() ^ 0x80000000u)))) != 0) {
                alignas(16) const int32_t r[4] = { d.div(a[0]), d.div(a[1]), d.div(a[2]), d.div(a[3]) };
                detail::storei(out, detail::loadi(r));
                return;
            }
            const __m128i mlo = _mm_set1_epi32(int(uint32_t(d.magic()))), mhi = _mm_set1_epi32(int(uint32_t(d.magic() >> 32)));
            const __m128i cnt = _mm_cvtsi32_si128(int(d.shift()));
            const __m128i uo = _mm_srli_epi64(ua, 32);
            const __m128i qe = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(ua, mlo), _mm_slli_epi64(_mm_mul_epu32(ua, mhi), 32)), cnt);
            const __m128i qo = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(uo, mlo), _mm_slli_epi64(_mm_mul_epu32(uo, mhi), 32)), cnt);
            const __m128i q = _mm_unpacklo_epi32(_mm_shuffle_epi32(qe, _MM_SHUFFLE(0, 0, 2, 0)), _mm_shuffle_epi32(qo, _MM_SHUFFLE(0, 0, 2, 0)));
            const __m128i qs = _mm_xor_si128(sa, ds);
            detail::storei(out, _mm_sub_epi32(_mm_xor_si128(q, qs), qs));
            return;
        }
        case P::POW2: {
            const __m128i t = _mm_add_epi32(va, _mm_and_si128(_mm_srai_epi32(va, 31), _mm_set1_epi32(int(d.absDivisor() - 1))));
            const __m128i q = _mm_sra_epi32(t, _mm_cvtsi32_si128(int(d.shift())));
            detail::storei(out, _mm_sub_epi32(_mm_xor_si128(q, ds), ds));
            return;
        }
        case P::UNIT: detail::storei(out, _mm_sub_epi32(_mm_xor_si128(va, ds), ds)); return;
        default: detail::storei(out, _mm_setzero_si128()); return;
        }
    }
    inline void mod4(int32_t* out, const int32_t* a, const ConstDivisor<int32_t>& d) {
        using P = ConstDivisor<int32_t>::Path;
        const __m128i va = detail::loadi(a);
        switch (d.path()) {
        case P::MAGIC: {
            const __m128i sa = _mm_srai_epi32(va, 31);
            const __m128i ua = _mm_sub_epi32(_mm_xor_si128(va, sa), sa);
            if (d.checked() && _mm_movemask_epi8(_mm_cmpgt_epi32(detail::flipSign(ua), _mm_set1_epi32(int(d.limit() ^ 0x80000000u)))) != 0) {
                alignas(16) const int32_t r[4] = { d.mod(a[0]), d.mod(a[1]), d.mod(a[2]), d.mod(a[3]) };
                detail::storei(out, detail::loadi(r));
                return;
            }
            const __m128i mlo = _mm_set1_epi32(int(uint32_t(d.magic()))), mhi = _mm_set1_epi32(int(uint32_t(d.magic() >> 32)));
            const __m128i cnt = _mm_cvtsi32_si128(int(d.shift()));
            const __m128i uo = _mm_srli_epi64(ua, 32);
            const __m128i qe = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(ua, mlo), _mm_slli_epi64(_mm_mul_epu32(ua, mhi), 32)), cnt);
            const __m128i qo = _mm_srl_epi64(_mm_add_epi64(_mm_mul_epu32(uo, mlo), _mm_slli_epi64(_mm_mul_epu32(uo, mhi), 32)), cnt);
            const __m128i q = _mm_unpacklo_epi32(_mm_shuffle_epi32(qe, _MM_SHUFFLE(0, 0, 2, 0)), _mm_shuffle_epi32(qo, _MM_SHUFFLE(0, 0, 2, 0)));
            const __m128i r = _mm_sub_epi32(ua, detail::mullo32(q, _mm_set1_epi32(int(d.absDivisor()))));
            detail::storei(out, _mm_sub_epi32(_mm_xor_si128(r, sa), sa));
            return;
        }
        case P::POW2: {
            const __m128i mask = _mm_set1_epi32(int(d.absDivisor() - 1));
            const __m128i t = _mm_add_epi32(va, _mm_and_si128(_mm_srai_epi32(va, 31), mask));
            detail::storei(out, _mm_sub_epi32(va, _mm_andnot_si128(mask, t)));
            return;
        }
        case P::UNIT: detail::storei(out, _mm_setzero_si128()); return;
        default: detail::storei(out, va); return;
        }
    }

    // ------------------------------------------------------------ 변환
    /// 0 쪽으로 버림.
    inline void truncToInt4(int32_t* out, const float* a) { const __m128 x = _mm_load_ps(a); detail::storei(out, detail::saturateInt(_mm_cvttps_epi32(x), x)); }
    /// 현재 반올림 모드(기본: 가까운 쪽, 반이면 짝수).
    inline void roundToInt4(int32_t* out, const float* a) { const __m128 x = _mm_load_ps(a); detail::storei(out, detail::saturateInt(_mm_cvtps_epi32(x), x)); }
    inline void floorToInt4(int32_t* out, const float* a) { const __m128 f = detail::floorPs(_mm_load_ps(a)); detail::storei(out, detail::saturateInt(_mm_cvttps_epi32(f), f)); }
    inline void ceilToInt4(int32_t* out, const float* a) { const __m128 c = detail::ceilPs(_mm_load_ps(a)); detail::storei(out, detail::saturateInt(_mm_cvttps_epi32(c), c)); }
    /// 2^31 이상은 2^31 을 빼고 변환한 뒤 최상위 비트를 다시 켬. 2^32 이상은 UINT_MAX, 0 이하·NaN 은 0.
    inline void truncToUint4(uint32_t* out, const float* a) {
        const __m128 x = _mm_load_ps(a), two31 = _mm_set1_ps(2147483648.0f);
        const __m128 hi = _mm_cmpge_ps(x, two31);
        __m128i r = _mm_cvttps_epi32(_mm_sub_ps(x, _mm_and_ps(hi, two31)));
        r = _mm_xor_si128(r, _mm_and_si128(_mm_castps_si128(hi), _mm_set1_epi32(INT32_MIN)));
        r = _mm_or_si128(r, _mm_castps_si128(_mm_cmpge_ps(x, _mm_set1_ps(4294967296.0f))));
        detail::storei(out, _mm_and_si128(r, _mm_castps_si128(_mm_cmpgt_ps(x, _mm_setzero_ps()))));
    }
    inline void toFloat4(float* out, const int32_t* a) { _mm_store_ps(out, _mm_cvtepi32_ps(detail::loadi(a))); }
    /// 상위·하위 16비트를 따로 변환(둘 다 정확)한 뒤 한 번 더해 한 번만 반올림.
    inline void toFloat4(float* out, const uint32_t* a) {
        const __m128i v = detail::loadi(a);
        const __m128 lo = _mm_cvtepi32_ps(_mm_and_si128(v, _mm_set1_epi32(0xFFFF)));
        const __m128 hi = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srli_epi32(v, 16)), _mm_set1_ps(65536.0f));
        _mm_store_ps(out, _mm_add_ps(hi, lo));
    }
}

#endif // YR_SIMD_OPS_SSE2_H_
