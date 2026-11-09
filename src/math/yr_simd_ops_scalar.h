#ifndef YR_SIMD_OPS_SCALAR_H_
#define YR_SIMD_OPS_SCALAR_H_

// yr_simd_ops.h 의 intrinsic 없는 판. 직접 포함하지 말고 yr_simd_ops.h 를 포함하십시오.

#include <cmath>
#include <cstdint>

#include "yr_const_divisor.h"

namespace yr::simd {

    // ------------------------------------------------------------ 채우기
    inline void set4(float* out, float a) { out[0] = a; out[1] = a; out[2] = a; out[3] = a; }
    inline void set4(float* out, float x, float y, float z, float w) { out[0] = x; out[1] = y; out[2] = z; out[3] = w; }
    /// 정렬되지 않은 4칸을 읽어 옵니다.
    inline void loadu4(float* out, const float* p) { out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3]; }

    // ------------------------------------------------------------ 칸별 산술
    inline void add4(float* out, const float* a, const float* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] + b[i]; } }
    inline void sub4(float* out, const float* a, const float* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] - b[i]; } }
    inline void mul4(float* out, const float* a, const float* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] * b[i]; } }
    inline void div4(float* out, const float* a, const float* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] / b[i]; } }
    inline void add4(float* out, const float* a, float s) { for (int i = 0; i < 4; ++i) { out[i] = a[i] + s; } }
    inline void sub4(float* out, const float* a, float s) { for (int i = 0; i < 4; ++i) { out[i] = a[i] - s; } }
    inline void mul4(float* out, const float* a, float s) { for (int i = 0; i < 4; ++i) { out[i] = a[i] * s; } }
    inline void div4(float* out, const float* a, float s) { for (int i = 0; i < 4; ++i) { out[i] = a[i] / s; } }
    /// out[i] = s - a[i].
    inline void sub4(float* out, float s, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = s - a[i]; } }
    inline void neg4(float* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = -a[i]; } }
    inline void abs4(float* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = std::fabs(a[i]); } }
    /// 칸별 최소·최대. NaN 이 낀 칸의 결과는 판마다 다릅니다(보장 안 함).
    inline void min4(float* out, const float* a, const float* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] < b[i] ? a[i] : b[i]; } }
    inline void max4(float* out, const float* a, const float* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] > b[i] ? a[i] : b[i]; } }
    // 역수·제곱근. 이 판은 정확한 값입니다.
    /// out[i] = 1 / a[i].
    inline void rcp4(float* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = 1.0f / a[i]; } }
    inline void sqrt4(float* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = std::sqrt(a[i]); } }
    /// out[i] = 1 / sqrt(a[i]).
    inline void rsqrt4(float* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = 1.0f / std::sqrt(a[i]); } }

    /// out[i] = a[P_i].
    template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3>
    inline void swizzle4(float* out, const float* a) {
        const float t0 = a[int(P0)], t1 = a[int(P1)], t2 = a[int(P2)], t3 = a[int(P3)];   // 제자리 대비
        out[0] = t0; out[1] = t1; out[2] = t2; out[3] = t3;
    }

    // ------------------------------------------------------------ 칸을 모으는 연산
    /// 앞 N칸의 내적(N = 2, 3, 4). 더하는 순서는 모든 판이 같습니다.
    template<int N>
    inline float dot4(const float* a, const float* b) {
        static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");
        if constexpr (N == 2) { return a[0] * b[0] + a[1] * b[1]; }
        else if constexpr (N == 3) { return (a[0] * b[0] + a[1] * b[1]) + a[2] * b[2]; }
        else if constexpr (N == 4) { return (a[0] * b[0] + a[1] * b[1]) + (a[2] * b[2] + a[3] * b[3]); }
        else { return 0.0f; }
    }
    /// out[i] = dot4<4>(m + 4i, v). m 은 16칸(4행). out 은 v 와 같아도 됩니다.
    inline void dot4x4(float* out, const float* m, const float* v) {
        float t[4];   // 제자리 대비
        for (int i = 0; i < 4; ++i) { t[i] = (m[i * 4] * v[0] + m[i * 4 + 1] * v[1]) + (m[i * 4 + 2] * v[2] + m[i * 4 + 3] * v[3]); }
        out[0] = t[0]; out[1] = t[1]; out[2] = t[2]; out[3] = t[3];
    }
    /// out[i] = dot4<4>(m + 4i, v) (i < 3), out[3] = 0. m 은 12칸(3행, 행마다 4칸). out 은 v 와 같아도 됩니다.
    inline void dot4x3(float* out, const float* m, const float* v) {
        float t[3];   // 제자리 대비
        for (int i = 0; i < 3; ++i) { t[i] = (m[i * 4] * v[0] + m[i * 4 + 1] * v[1]) + (m[i * 4 + 2] * v[2] + m[i * 4 + 3] * v[3]); }
        out[0] = t[0]; out[1] = t[1]; out[2] = t[2]; out[3] = 0.0f;
    }
    /// 3x3 전치. 행마다 4칸(넷째 칸은 패딩)이고, 결과의 넷째 칸은 0. out 은 m 과 같아도 됩니다.
    inline void transpose3x3(float* out, const float* m) {
        float t[9];   // 제자리 대비
        for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) { t[j * 3 + i] = m[i * 4 + j]; } }
        for (int i = 0; i < 3; ++i) { out[i * 4] = t[i * 3]; out[i * 4 + 1] = t[i * 3 + 1]; out[i * 4 + 2] = t[i * 3 + 2]; out[i * 4 + 3] = 0.0f; }
    }
    /// 16칸(4행)의 전치. out 은 m 과 같아도 됩니다.
    inline void transpose4x4(float* out, const float* m) {
        float t[16];   // 제자리 대비
        for (int i = 0; i < 4; ++i) { for (int j = 0; j < 4; ++j) { t[j * 4 + i] = m[i * 4 + j]; } }
        for (int i = 0; i < 16; ++i) { out[i] = t[i]; }
    }
    /// 사원수 해밀턴 곱 out = a × b. 저장은 (x, y, z, w). out 은 a·b 와 같아도 됩니다.
    /// 칸마다 (aw·b + ax·…) + (ay·… + az·…) 순서로 더합니다.
    inline void qmul4(float* out, const float* a, const float* b) {
        const float ax = a[0], ay = a[1], az = a[2], aw = a[3], bx = b[0], by = b[1], bz = b[2], bw = b[3];   // 제자리 대비
        out[0] = (aw * bx + ax * bw) + (ay * bz - az * by);
        out[1] = (aw * by - ax * bz) + (ay * bw + az * bx);
        out[2] = (aw * bz + ax * by) + (az * bw - ay * bx);
        out[3] = (aw * bw - ax * bx) + (-(ay * by) - az * bz);
    }
    /// 앞 3칸의 외적. 넷째 칸은 0.
    inline void cross3of4(float* out, const float* a, const float* b) {
        const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];   // 제자리 대비
        out[0] = x; out[1] = y; out[2] = z; out[3] = 0.0f;
    }
    /// 앞 N칸이 모두 |a - b| <= eps 면 참.
    template<int N>
    inline bool nearEqual4(const float* a, const float* b, float eps) {
        static_assert(N >= 1 && N <= 4, "nearEqual4<N>: N 은 1~4");
        for (int i = 0; i < N; ++i) { if (!(std::fabs(a[i] - b[i]) <= eps)) { return false; } }
        return true;
    }
    /// 앞 N칸이 모두 a <= b 면 참(NaN 칸은 거짓).
    template<int N>
    inline bool lessEqual4(const float* a, const float* b) {
        static_assert(N >= 1 && N <= 4, "lessEqual4<N>: N 은 1~4");
        for (int i = 0; i < N; ++i) { if (!(a[i] <= b[i])) { return false; } }
        return true;
    }
    /// 칸 i 가 a[i] <= b[i] 면 비트 i 가 1(NaN 칸은 0). 4칸 묶음 커널이 칸별 결과를 한 번에 꺼낼 때 씁니다.
    inline int lessEqualMask4(const float* a, const float* b) {
        int m = 0;
        for (int i = 0; i < 4; ++i) { m |= (a[i] <= b[i]) ? (1 << i) : 0; }
        return m;
    }
}

// ================================================================ 정수 4칸(int32_t·uint32_t)
// 덧셈·뺄셈·곱·부호 바꾸기는 2의 보수 감싸기(부호 있는 쪽도 unsigned 로 계산해 UB 를 피함). 나눗셈은 yr_math.cpp(detail::div4·mod4).
// float → 정수 변환은 포화: int 는 범위 밖이면 INT_MAX·INT_MIN, uint 는 음수면 0·너무 크면 UINT_MAX, NaN 은 0.
namespace yr::simd {

    namespace detail {
        template<class T> inline T wrapAdd(T a, T b) { return T(uint32_t(a) + uint32_t(b)); }
        template<class T> inline T wrapSub(T a, T b) { return T(uint32_t(a) - uint32_t(b)); }
        template<class T> inline T wrapMul(T a, T b) { return T(uint32_t(a) * uint32_t(b)); }
        /// 이미 정수값(또는 버릴 값)인 x 를 포화 변환.
        inline int32_t saturateToInt(float x) {
            if (!(x == x)) { return 0; }
            if (x >= 2147483648.0f) { return INT32_MAX; }
            if (x < -2147483648.0f) { return INT32_MIN; }
            return static_cast<int32_t>(x);
        }
        inline uint32_t saturateToUint(float x) {
            if (!(x > 0.0f)) { return 0; }   // 음수·0·NaN
            if (x >= 4294967296.0f) { return UINT32_MAX; }
            return static_cast<uint32_t>(x);
        }
    }

#define YR_DETAIL_INT4_OPS(T)                                                                                                   \
    inline void set4(T* out, T a) { out[0] = a; out[1] = a; out[2] = a; out[3] = a; }                                         \
    inline void set4(T* out, T x, T y, T z, T w) { out[0] = x; out[1] = y; out[2] = z; out[3] = w; }                          \
    inline void loadu4(T* out, const T* p) { out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3]; }                   \
    inline void add4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapAdd(a[i], b[i]); } } \
    inline void sub4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapSub(a[i], b[i]); } } \
    inline void mul4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapMul(a[i], b[i]); } } \
    inline void add4(T* out, const T* a, T s) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapAdd(a[i], s); } }          \
    inline void sub4(T* out, const T* a, T s) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapSub(a[i], s); } }          \
    inline void mul4(T* out, const T* a, T s) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapMul(a[i], s); } }          \
    inline void neg4(T* out, const T* a) { for (int i = 0; i < 4; ++i) { out[i] = detail::wrapSub(T(0), a[i]); } }            \
    inline void and4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] & b[i]; } }                \
    inline void or4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] | b[i]; } }                 \
    inline void xor4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] ^ b[i]; } }                \
    inline void not4(T* out, const T* a) { for (int i = 0; i < 4; ++i) { out[i] = ~a[i]; } }                                 \
    /** 왼쪽 시프트. n >= 32 면 0. */                                                                                          \
    inline void shl4(T* out, const T* a, uint32_t n) { for (int i = 0; i < 4; ++i) { out[i] = n >= 32 ? T(0) : T(uint32_t(a[i]) << n); } } \
    inline void min4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = b[i] < a[i] ? b[i] : a[i]; } }  \
    inline void max4(T* out, const T* a, const T* b) { for (int i = 0; i < 4; ++i) { out[i] = a[i] < b[i] ? b[i] : a[i]; } }  \
    /** 네 칸이 모두 같으면 참. */                                                                                             \
    inline bool equal4(const T* a, const T* b) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]; }       \
    /** 앞 N칸의 내적(감싸기). */                                                                                              \
    template<int N> inline T dot4(const T* a, const T* b) {                                                                   \
        static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");                                                                  \
        T s = detail::wrapMul(a[0], b[0]);                                                                                    \
        for (int i = 1; i < N; ++i) { s = detail::wrapAdd(s, detail::wrapMul(a[i], b[i])); }                                  \
        return s;                                                                                                             \
    }

    YR_DETAIL_INT4_OPS(int32_t)
    YR_DETAIL_INT4_OPS(uint32_t)
#undef YR_DETAIL_INT4_OPS

    /// 산술 오른쪽 시프트(부호 채움). n >= 32 면 부호 비트로 채움.
    inline void shr4(int32_t* out, const int32_t* a, uint32_t n) { for (int i = 0; i < 4; ++i) { out[i] = a[i] >> (n >= 32 ? 31 : n); } }
    /// 논리 오른쪽 시프트. n >= 32 면 0.
    inline void shr4(uint32_t* out, const uint32_t* a, uint32_t n) { for (int i = 0; i < 4; ++i) { out[i] = n >= 32 ? 0u : a[i] >> n; } }
    /// INT_MIN 은 그대로(감싸기).
    inline void abs4(int32_t* out, const int32_t* a) { for (int i = 0; i < 4; ++i) { out[i] = a[i] < 0 ? detail::wrapSub(0, a[i]) : a[i]; } }

    // ------------------------------------------------------------ 미리 셈한 제수(spec-15, ConstDivisor)
    // 칸마다 ConstDivisor::div·mod. 다 셈한 뒤 쓰므로 제자리도 됩니다.
    inline void div4(uint32_t* out, const uint32_t* a, const ConstDivisor<uint32_t>& d) { const uint32_t r[4] = { d.div(a[0]), d.div(a[1]), d.div(a[2]), d.div(a[3]) }; for (int i = 0; i < 4; ++i) { out[i] = r[i]; } }
    inline void mod4(uint32_t* out, const uint32_t* a, const ConstDivisor<uint32_t>& d) { const uint32_t r[4] = { d.mod(a[0]), d.mod(a[1]), d.mod(a[2]), d.mod(a[3]) }; for (int i = 0; i < 4; ++i) { out[i] = r[i]; } }
    inline void div4(int32_t* out, const int32_t* a, const ConstDivisor<int32_t>& d) { const int32_t r[4] = { d.div(a[0]), d.div(a[1]), d.div(a[2]), d.div(a[3]) }; for (int i = 0; i < 4; ++i) { out[i] = r[i]; } }
    inline void mod4(int32_t* out, const int32_t* a, const ConstDivisor<int32_t>& d) { const int32_t r[4] = { d.mod(a[0]), d.mod(a[1]), d.mod(a[2]), d.mod(a[3]) }; for (int i = 0; i < 4; ++i) { out[i] = r[i]; } }

    // ------------------------------------------------------------ 변환
    /// 0 쪽으로 버림.
    inline void truncToInt4(int32_t* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = detail::saturateToInt(a[i]); } }
    /// 현재 반올림 모드(기본: 가까운 쪽, 반이면 짝수).
    inline void roundToInt4(int32_t* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = detail::saturateToInt(std::nearbyint(a[i])); } }
    inline void floorToInt4(int32_t* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = detail::saturateToInt(std::floor(a[i])); } }
    inline void ceilToInt4(int32_t* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = detail::saturateToInt(std::ceil(a[i])); } }
    inline void truncToUint4(uint32_t* out, const float* a) { for (int i = 0; i < 4; ++i) { out[i] = detail::saturateToUint(a[i]); } }
    inline void toFloat4(float* out, const int32_t* a) { for (int i = 0; i < 4; ++i) { out[i] = float(a[i]); } }
    inline void toFloat4(float* out, const uint32_t* a) { for (int i = 0; i < 4; ++i) { out[i] = float(a[i]); } }
}

#endif // YR_SIMD_OPS_SCALAR_H_
