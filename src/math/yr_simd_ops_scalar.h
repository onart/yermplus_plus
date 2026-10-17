#ifndef YR_SIMD_OPS_SCALAR_H_
#define YR_SIMD_OPS_SCALAR_H_

// yr_simd_ops.h 의 intrinsic 없는 판. 직접 포함하지 말고 yr_simd_ops.h 를 포함하십시오.

#include <cmath>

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
}

#endif // YR_SIMD_OPS_SCALAR_H_
