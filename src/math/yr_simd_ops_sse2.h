#ifndef YR_SIMD_OPS_SSE2_H_
#define YR_SIMD_OPS_SSE2_H_

// yr_simd_ops.h 의 SSE2 판(x86-64, 웹 wasm SIMD128). 직접 포함하지 말고 yr_simd_ops.h 를 포함하십시오.
// 모든 함수는 들어올 때 _mm_load_ps, 나갈 때 _mm_store_ps 를 합니다. 다 읽은 뒤에 쓰므로 제자리도 됩니다.

#include <cmath>
#include <cstdint>
#include <emmintrin.h>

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
}

#endif // YR_SIMD_OPS_SSE2_H_
