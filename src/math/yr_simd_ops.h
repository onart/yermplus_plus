#ifndef YR_SIMD_OPS_H_
#define YR_SIMD_OPS_H_

// vec4 가 쓰는 4칸 연산. 모두 float 배열(주소)을 받습니다.
//
//   add4(out, a, b)   out[i] = a[i] + b[i]
//
// 포인터는 16바이트 정렬된 4칸(vec4::entry)입니다. out 은 입력과 같은 자리여도 됩니다(제자리).
// SIMD 판은 함수 안에서 주소를 레지스터 타입으로 재해석해 load·store 하고, 연산이 이어지면 컴파일러가 가운데 load·store 를
// 지워 사용 시작에 load, 끝에 store 만 남습니다(16바이트 정렬 4칸에서 측정으로 확인. 12바이트 vec3 는 그렇게 안 되어 스칼라로 둠).
//
// 지금은 intrinsic·인라인 어셈 없는 판입니다. SSE2·NEON 판이 같은 이름으로 들어옵니다.
// 모든 함수는 inline 이라 단계별 cpp(<모듈>_<단계>.cpp)에서는 포함하지 마십시오(yr_hardware.h 참고).

#include <cmath>
#include <cstdint>

namespace yr {

    /// swizzle 의 칸 이름.
    enum class Swizzle : uint8_t { X = 0, Y = 1, Z = 2, W = 3 };

    namespace simd {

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
        // 역수·제곱근. 이 판은 정확한 값입니다. SIMD 판의 rcp4·rsqrt4 는 근사 명령(유효 약 12비트)일 수 있습니다.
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
        /// 앞 N칸의 내적(N = 2, 3, 4).
        template<int N>
        inline float dot4(const float* a, const float* b) {
            static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");
            if constexpr (N == 2) { return a[0] * b[0] + a[1] * b[1]; }
            else if constexpr (N == 3) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
            else if constexpr (N == 4) { return (a[0] * b[0] + a[1] * b[1]) + (a[2] * b[2] + a[3] * b[3]); }
            else { return 0.0f; }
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
}

#endif // YR_SIMD_OPS_H_
