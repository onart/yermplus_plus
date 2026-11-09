#ifndef YR_SIMD_OPS_NEON_H_
#define YR_SIMD_OPS_NEON_H_

// yr_simd_ops.h 의 NEON 판(ARM64). 직접 포함하지 말고 yr_simd_ops.h 를 포함하십시오.
// 모든 함수는 들어올 때 vld1q, 나갈 때 vst1q 를 합니다. 다 읽은 뒤에 쓰므로 제자리도 됩니다.
// 외적은 FMA(vfmsq)를 씁니다. 컴파일러도 a*b+c 꼴을 FMA 로 합칠 수 있어(-ffp-contract 기본값) 다른 판과 끝자리가 다를 수 있습니다.
// swizzle 은 __builtin_shufflevector(clang·GCC)를 씁니다. ARM 대상은 android(clang)뿐입니다.

#include <arm_neon.h>
#include <cmath>
#include <cstdint>

#include "yr_const_divisor.h"

namespace yr::simd {

    // ------------------------------------------------------------ 채우기
    inline void set4(float* out, float a) { vst1q_f32(out, vdupq_n_f32(a)); }
    inline void set4(float* out, float x, float y, float z, float w) {
        float32x4_t v = vdupq_n_f32(x);
        v = vsetq_lane_f32(y, v, 1);
        v = vsetq_lane_f32(z, v, 2);
        v = vsetq_lane_f32(w, v, 3);
        vst1q_f32(out, v);
    }
    /// 정렬되지 않은 4칸을 읽어 옵니다.
    inline void loadu4(float* out, const float* p) { vst1q_f32(out, vld1q_f32(p)); }

    // ------------------------------------------------------------ 칸별 산술
    inline void add4(float* out, const float* a, const float* b) { vst1q_f32(out, vaddq_f32(vld1q_f32(a), vld1q_f32(b))); }
    inline void sub4(float* out, const float* a, const float* b) { vst1q_f32(out, vsubq_f32(vld1q_f32(a), vld1q_f32(b))); }
    inline void mul4(float* out, const float* a, const float* b) { vst1q_f32(out, vmulq_f32(vld1q_f32(a), vld1q_f32(b))); }
    inline void div4(float* out, const float* a, const float* b) { vst1q_f32(out, vdivq_f32(vld1q_f32(a), vld1q_f32(b))); }
    inline void add4(float* out, const float* a, float s) { vst1q_f32(out, vaddq_f32(vld1q_f32(a), vdupq_n_f32(s))); }
    inline void sub4(float* out, const float* a, float s) { vst1q_f32(out, vsubq_f32(vld1q_f32(a), vdupq_n_f32(s))); }
    inline void mul4(float* out, const float* a, float s) { vst1q_f32(out, vmulq_n_f32(vld1q_f32(a), s)); }
    inline void div4(float* out, const float* a, float s) { vst1q_f32(out, vdivq_f32(vld1q_f32(a), vdupq_n_f32(s))); }
    /// out[i] = s - a[i].
    inline void sub4(float* out, float s, const float* a) { vst1q_f32(out, vsubq_f32(vdupq_n_f32(s), vld1q_f32(a))); }
    inline void neg4(float* out, const float* a) { vst1q_f32(out, vnegq_f32(vld1q_f32(a))); }
    inline void abs4(float* out, const float* a) { vst1q_f32(out, vabsq_f32(vld1q_f32(a))); }
    /// 칸별 최소·최대. NaN 이 낀 칸의 결과는 판마다 다릅니다(보장 안 함).
    inline void min4(float* out, const float* a, const float* b) { vst1q_f32(out, vminq_f32(vld1q_f32(a), vld1q_f32(b))); }
    inline void max4(float* out, const float* a, const float* b) { vst1q_f32(out, vmaxq_f32(vld1q_f32(a), vld1q_f32(b))); }
    // 역수·역제곱근은 근사 명령(유효 약 8비트) 뒤 뉴턴-랩슨 두 번(vrecps·vrsqrts)입니다. 0·무한은 정확한 값(무한·0)입니다
    // (vrecps·vrsqrts 가 0×무한을 따로 처리). 비정규 수 근처의 결과는 판마다 다를 수 있습니다.
    /// out[i] = 1 / a[i].
    inline void rcp4(float* out, const float* a) {
        const float32x4_t v = vld1q_f32(a);
        const float32x4_t r0 = vrecpeq_f32(v);
        float32x4_t r = vmulq_f32(r0, vrecpsq_f32(v, r0));
        r = vmulq_f32(r, vrecpsq_f32(v, r));
        // 근사값이 무한(0, 아주 작은 비정규 수)이면 그대로: 비정규 수는 v×무한 = 무한이라 뉴턴이 부호를 뒤집음
        const uint32x4_t finite = vcltq_f32(vabsq_f32(r0), vdupq_n_f32(HUGE_VALF));
        vst1q_f32(out, vbslq_f32(finite, r, r0));
    }
    inline void sqrt4(float* out, const float* a) { vst1q_f32(out, vsqrtq_f32(vld1q_f32(a))); }
    /// out[i] = 1 / sqrt(a[i]).
    inline void rsqrt4(float* out, const float* a) {
        const float32x4_t v = vld1q_f32(a);
        float32x4_t r = vrsqrteq_f32(v);
        r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(r, r), v));   // r*r 를 먼저: 0 이면 무한×0 이 되어 vrsqrts 가 1.5 로 처리
        r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(r, r), v));
        vst1q_f32(out, r);
    }

    /// out[i] = a[P_i].
    template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3>
    inline void swizzle4(float* out, const float* a) {
        const float32x4_t v = vld1q_f32(a);
        vst1q_f32(out, __builtin_shufflevector(v, v, int(P0), int(P1), int(P2), int(P3)));
    }

    // ------------------------------------------------------------ 칸을 모으는 연산
    /// 앞 N칸의 내적(N = 2, 3, 4). 더하는 순서는 스칼라 판과 같습니다(쌍 더하기).
    template<int N>
    inline float dot4(const float* a, const float* b) {
        static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");
        const float32x4_t m = vmulq_f32(vld1q_f32(a), vld1q_f32(b));
        if constexpr (N == 2) { return vpadds_f32(vget_low_f32(m)); }
        else if constexpr (N == 3) { return vpadds_f32(vget_low_f32(m)) + vgetq_lane_f32(m, 2); }
        else if constexpr (N == 4) { return vaddvq_f32(m); }   // (m0+m1)+(m2+m3)
        else { return 0.0f; }
    }
    /// out[i] = dot4<4>(m + 4i, v). m 은 16칸(4행). out 은 v 와 같아도 됩니다.
    /// 곱 4번 뒤 쌍 더하기 3번(더하는 순서는 dot4<4> 와 같음: (x+y)+(z+w)).
    inline void dot4x4(float* out, const float* m, const float* v) {
        const float32x4_t vv = vld1q_f32(v);
        const float32x4_t p0 = vmulq_f32(vld1q_f32(m), vv), p1 = vmulq_f32(vld1q_f32(m + 4), vv);
        const float32x4_t p2 = vmulq_f32(vld1q_f32(m + 8), vv), p3 = vmulq_f32(vld1q_f32(m + 12), vv);
        vst1q_f32(out, vpaddq_f32(vpaddq_f32(p0, p1), vpaddq_f32(p2, p3)));
    }
    /// out[i] = dot4<4>(m + 4i, v) (i < 3), out[3] = 0. m 은 12칸(3행, 행마다 4칸). out 은 v 와 같아도 됩니다.
    inline void dot4x3(float* out, const float* m, const float* v) {
        const float32x4_t vv = vld1q_f32(v);
        const float32x4_t p0 = vmulq_f32(vld1q_f32(m), vv), p1 = vmulq_f32(vld1q_f32(m + 4), vv), p2 = vmulq_f32(vld1q_f32(m + 8), vv);
        vst1q_f32(out, vpaddq_f32(vpaddq_f32(p0, p1), vpaddq_f32(p2, vdupq_n_f32(0.0f))));
    }
    /// 3x3 전치. 행마다 4칸(넷째 칸은 패딩)이고, 결과의 넷째 칸은 0. out 은 m 과 같아도 됩니다.
    inline void transpose3x3(float* out, const float* m) {
        const float32x4_t r0 = vld1q_f32(m), r1 = vld1q_f32(m + 4), r2 = vld1q_f32(m + 8);
        const float32x4x2_t ab = vzipq_f32(r0, r1);                   // [a0 b0 a1 b1], [a2 b2 a3 b3]
        const float32x4x2_t c0 = vzipq_f32(r2, vdupq_n_f32(0.0f));    // [c0 0 c1 0], [c2 0 c3 0]
        vst1q_f32(out, vcombine_f32(vget_low_f32(ab.val[0]), vget_low_f32(c0.val[0])));
        vst1q_f32(out + 4, vcombine_f32(vget_high_f32(ab.val[0]), vget_high_f32(c0.val[0])));
        vst1q_f32(out + 8, vcombine_f32(vget_low_f32(ab.val[1]), vget_low_f32(c0.val[1])));
    }
    /// 16칸(4행)의 전치. out 은 m 과 같아도 됩니다. vld4q 가 읽으면서 칸을 나눠(= 전치) 줌.
    inline void transpose4x4(float* out, const float* m) {
        const float32x4x4_t t = vld4q_f32(m);
        vst1q_f32(out, t.val[0]);
        vst1q_f32(out + 4, t.val[1]);
        vst1q_f32(out + 8, t.val[2]);
        vst1q_f32(out + 12, t.val[3]);
    }
    /// 사원수 해밀턴 곱 out = a × b. 저장은 (x, y, z, w). out 은 a·b 와 같아도 됩니다.
    /// r = aw·b + ax·[bw, -bz, by, -bx] + ay·[bz, bw, -bx, -by] + az·[-by, bx, bw, -bz]. a 의 칸은 레인 곱(fmul by element)으로.
    inline void qmul4(float* out, const float* a, const float* b) {
        const float32x4_t va = vld1q_f32(a), vb = vld1q_f32(b);
        const auto flip = [](float32x4_t v, uint32_t s0, uint32_t s1, uint32_t s2, uint32_t s3) {
            const uint32_t s[4] = { s0, s1, s2, s3 };
            return vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(v), vld1q_u32(s)));
        };
        constexpr uint32_t N = 0x80000000u;
        const float32x4_t b1 = flip(__builtin_shufflevector(vb, vb, 3, 2, 1, 0), 0, N, 0, N);
        const float32x4_t b2 = flip(__builtin_shufflevector(vb, vb, 2, 3, 0, 1), 0, 0, N, N);
        const float32x4_t b3 = flip(__builtin_shufflevector(vb, vb, 1, 0, 3, 2), N, 0, 0, N);
        const float32x4_t s0 = vaddq_f32(vmulq_laneq_f32(vb, va, 3), vmulq_laneq_f32(b1, va, 0));
        const float32x4_t s1 = vaddq_f32(vmulq_laneq_f32(b2, va, 1), vmulq_laneq_f32(b3, va, 2));
        vst1q_f32(out, vaddq_f32(s0, s1));
    }
    /// 앞 3칸의 외적. 넷째 칸은 0.
    inline void cross3of4(float* out, const float* a, const float* b) {
        const float32x4_t va = vld1q_f32(a), vb = vld1q_f32(b);
        // 넷째 칸은 버리므로 셔플에서 "상관없음"(-1)으로 둠: 셔플 하나가 ext 2개로 줄어듦(3개 → 2개, 생성 코드 확인)
        const float32x4_t aYzx = __builtin_shufflevector(va, va, 1, 2, 0, -1);
        const float32x4_t bYzx = __builtin_shufflevector(vb, vb, 1, 2, 0, -1);
        const float32x4_t c = vfmsq_f32(vmulq_f32(va, bYzx), aYzx, vb);              // [z, x, y, _]
        vst1q_f32(out, vsetq_lane_f32(0.0f, __builtin_shufflevector(c, c, 1, 2, 0, -1), 3));   // 무한·NaN 이 있어도 넷째 칸은 0
    }
    /// 앞 N칸이 모두 |a - b| <= eps 면 참.
    template<int N>
    inline bool nearEqual4(const float* a, const float* b, float eps) {
        static_assert(N >= 1 && N <= 4, "nearEqual4<N>: N 은 1~4");
        const uint32x4_t ok = vcleq_f32(vabdq_f32(vld1q_f32(a), vld1q_f32(b)), vdupq_n_f32(eps));   // NaN 은 거짓
        if constexpr (N == 1) { return vgetq_lane_u32(ok, 0) != 0; }
        else if constexpr (N == 2) { return vminv_u32(vget_low_u32(ok)) != 0; }
        else if constexpr (N == 3) { return vminvq_u32(vsetq_lane_u32(~0u, ok, 3)) != 0; }   // 넷째 칸은 참으로
        else if constexpr (N == 4) { return vminvq_u32(ok) != 0; }
        else { return false; }
    }
    /// 앞 N칸이 모두 a <= b 면 참(NaN 칸은 거짓).
    template<int N>
    inline bool lessEqual4(const float* a, const float* b) {
        static_assert(N >= 1 && N <= 4, "lessEqual4<N>: N 은 1~4");
        const uint32x4_t ok = vcleq_f32(vld1q_f32(a), vld1q_f32(b));
        if constexpr (N == 1) { return vgetq_lane_u32(ok, 0) != 0; }
        else if constexpr (N == 2) { return vminv_u32(vget_low_u32(ok)) != 0; }
        else if constexpr (N == 3) { return vminvq_u32(vsetq_lane_u32(~0u, ok, 3)) != 0; }   // 넷째 칸은 참으로
        else if constexpr (N == 4) { return vminvq_u32(ok) != 0; }
        else { return false; }
    }
    /// 칸 i 가 a[i] <= b[i] 면 비트 i 가 1(NaN 칸은 0). 4칸 묶음 커널이 칸별 결과를 한 번에 꺼낼 때 씁니다.
    inline int lessEqualMask4(const float* a, const float* b) {
        static const uint32_t bit[4] = { 1, 2, 4, 8 };
        return int(vaddvq_u32(vandq_u32(vcleq_f32(vld1q_f32(a), vld1q_f32(b)), vld1q_u32(bit))));
    }
}

// ================================================================ 정수 4칸(int32_t·uint32_t)
// 덧셈·뺄셈·곱·부호 바꾸기는 2의 보수 감싸기. 나눗셈은 yr_math.cpp(detail::div4·mod4).
// float → 정수 변환은 포화(NEON 변환 명령이 그대로 포화·NaN 은 0).
namespace yr::simd {

#define YR_DETAIL_INT4_OPS(T, S)                                                                                                \
    inline void set4(T* out, T a) { vst1q_##S(out, vdupq_n_##S(a)); }                                                          \
    inline void set4(T* out, T x, T y, T z, T w) { const T t[4] = { x, y, z, w }; vst1q_##S(out, vld1q_##S(t)); }               \
    inline void loadu4(T* out, const T* p) { vst1q_##S(out, vld1q_##S(p)); }                                                   \
    inline void add4(T* out, const T* a, const T* b) { vst1q_##S(out, vaddq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline void sub4(T* out, const T* a, const T* b) { vst1q_##S(out, vsubq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline void mul4(T* out, const T* a, const T* b) { vst1q_##S(out, vmulq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline void add4(T* out, const T* a, T s) { vst1q_##S(out, vaddq_##S(vld1q_##S(a), vdupq_n_##S(s))); }                     \
    inline void sub4(T* out, const T* a, T s) { vst1q_##S(out, vsubq_##S(vld1q_##S(a), vdupq_n_##S(s))); }                     \
    inline void mul4(T* out, const T* a, T s) { vst1q_##S(out, vmulq_n_##S(vld1q_##S(a), s)); }                                \
    inline void neg4(T* out, const T* a) { vst1q_##S(out, vsubq_##S(vdupq_n_##S(0), vld1q_##S(a))); }                          \
    inline void and4(T* out, const T* a, const T* b) { vst1q_##S(out, vandq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline void or4(T* out, const T* a, const T* b) { vst1q_##S(out, vorrq_##S(vld1q_##S(a), vld1q_##S(b))); }                 \
    inline void xor4(T* out, const T* a, const T* b) { vst1q_##S(out, veorq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline void not4(T* out, const T* a) { vst1q_##S(out, vmvnq_##S(vld1q_##S(a))); }                                          \
    /** 왼쪽 시프트. n >= 32 면 0(sshl·ushl 은 칸 폭 이상 시프트를 0 으로). */                                                   \
    inline void shl4(T* out, const T* a, uint32_t n) { vst1q_##S(out, vshlq_##S(vld1q_##S(a), vdupq_n_s32(n >= 32 ? 32 : int32_t(n)))); } \
    inline void min4(T* out, const T* a, const T* b) { vst1q_##S(out, vminq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline void max4(T* out, const T* a, const T* b) { vst1q_##S(out, vmaxq_##S(vld1q_##S(a), vld1q_##S(b))); }                \
    inline bool equal4(const T* a, const T* b) { return vminvq_u32(vceqq_##S(vld1q_##S(a), vld1q_##S(b))) != 0; }               \
    /** 앞 N칸의 내적(감싸기). */                                                                                              \
    template<int N> inline T dot4(const T* a, const T* b) {                                                                   \
        static_assert(N >= 2 && N <= 4, "dot4<N>: N 은 2~4");                                                                  \
        const auto p = vmulq_##S(vld1q_##S(a), vld1q_##S(b));                                                                 \
        if constexpr (N == 2) { return T(uint32_t(vgetq_lane_##S(p, 0)) + uint32_t(vgetq_lane_##S(p, 1))); }                                      \
        else if constexpr (N == 3) { return T(uint32_t(vgetq_lane_##S(p, 0)) + uint32_t(vgetq_lane_##S(p, 1)) + uint32_t(vgetq_lane_##S(p, 2))); } \
        else if constexpr (N == 4) { return vaddvq_##S(p); }                                                                  \
        else { return T(0); }                                                                                                 \
    }

    YR_DETAIL_INT4_OPS(int32_t, s32)
    YR_DETAIL_INT4_OPS(uint32_t, u32)
#undef YR_DETAIL_INT4_OPS

    /// 산술 오른쪽 시프트(부호 채움). n >= 32 면 부호 비트로 채움(음수 sshl 이 칸 폭 이상이면 부호 채움).
    inline void shr4(int32_t* out, const int32_t* a, uint32_t n) { vst1q_s32(out, vshlq_s32(vld1q_s32(a), vdupq_n_s32(n >= 32 ? -32 : -int32_t(n)))); }
    /// 논리 오른쪽 시프트. n >= 32 면 0.
    inline void shr4(uint32_t* out, const uint32_t* a, uint32_t n) { vst1q_u32(out, vshlq_u32(vld1q_u32(a), vdupq_n_s32(n >= 32 ? -32 : -int32_t(n)))); }
    /// INT_MIN 은 그대로(abs, 포화하는 qabs 가 아님).
    inline void abs4(int32_t* out, const int32_t* a) { vst1q_s32(out, vabsq_s32(vld1q_s32(a))); }

    // ------------------------------------------------------------ 미리 셈한 제수(spec-15, ConstDivisor)
    // MAGIC: 아래·위 두 칸씩 |a|·m 을 64비트로 곱해(umull·umull2, m 의 아래·위 32비트를 따로 곱해 더함) s 만큼 밀고 좁힙니다.
    // checked() 면 한 칸이라도 |a| > limit 일 때 그 벡터만 칸별 스칼라(ConstDivisor::div·mod). 부호는 XOR·빼기로 분기 없이.
    inline void div4(uint32_t* out, const uint32_t* a, const ConstDivisor<uint32_t>& d) {
        using P = ConstDivisor<uint32_t>::Path;
        const uint32x4_t va = vld1q_u32(a);
        switch (d.path()) {
        case P::MAGIC: {
            if (d.checked() && vmaxvq_u32(vcgtq_u32(va, vdupq_n_u32(d.limit()))) != 0) {
                const uint32_t r[4] = { d.div(a[0]), d.div(a[1]), d.div(a[2]), d.div(a[3]) };
                vst1q_u32(out, vld1q_u32(r));
                return;
            }
            const uint32_t mlo = uint32_t(d.magic()), mhi = uint32_t(d.magic() >> 32);
            const int64x2_t sh = vdupq_n_s64(-int64_t(d.shift()));
            const uint64x2_t pl = vaddq_u64(vmull_u32(vget_low_u32(va), vdup_n_u32(mlo)), vshlq_n_u64(vmull_u32(vget_low_u32(va), vdup_n_u32(mhi)), 32));
            const uint64x2_t ph = vaddq_u64(vmull_high_u32(va, vdupq_n_u32(mlo)), vshlq_n_u64(vmull_high_u32(va, vdupq_n_u32(mhi)), 32));
            vst1q_u32(out, vcombine_u32(vmovn_u64(vshlq_u64(pl, sh)), vmovn_u64(vshlq_u64(ph, sh))));
            return;
        }
        case P::POW2: vst1q_u32(out, vshlq_u32(va, vdupq_n_s32(-int32_t(d.shift())))); return;
        case P::UNIT: vst1q_u32(out, va); return;
        default: vst1q_u32(out, vdupq_n_u32(0)); return;
        }
    }
    inline void mod4(uint32_t* out, const uint32_t* a, const ConstDivisor<uint32_t>& d) {
        using P = ConstDivisor<uint32_t>::Path;
        const uint32x4_t va = vld1q_u32(a);
        switch (d.path()) {
        case P::MAGIC: {
            if (d.checked() && vmaxvq_u32(vcgtq_u32(va, vdupq_n_u32(d.limit()))) != 0) {
                const uint32_t r[4] = { d.mod(a[0]), d.mod(a[1]), d.mod(a[2]), d.mod(a[3]) };
                vst1q_u32(out, vld1q_u32(r));
                return;
            }
            const uint32_t mlo = uint32_t(d.magic()), mhi = uint32_t(d.magic() >> 32);
            const int64x2_t sh = vdupq_n_s64(-int64_t(d.shift()));
            const uint64x2_t pl = vaddq_u64(vmull_u32(vget_low_u32(va), vdup_n_u32(mlo)), vshlq_n_u64(vmull_u32(vget_low_u32(va), vdup_n_u32(mhi)), 32));
            const uint64x2_t ph = vaddq_u64(vmull_high_u32(va, vdupq_n_u32(mlo)), vshlq_n_u64(vmull_high_u32(va, vdupq_n_u32(mhi)), 32));
            const uint32x4_t q = vcombine_u32(vmovn_u64(vshlq_u64(pl, sh)), vmovn_u64(vshlq_u64(ph, sh)));
            vst1q_u32(out, vmlsq_n_u32(va, q, d.absDivisor()));
            return;
        }
        case P::POW2: vst1q_u32(out, vandq_u32(va, vdupq_n_u32(d.absDivisor() - 1))); return;
        case P::UNIT: vst1q_u32(out, vdupq_n_u32(0)); return;
        default: vst1q_u32(out, va); return;
        }
    }
    inline void div4(int32_t* out, const int32_t* a, const ConstDivisor<int32_t>& d) {
        using P = ConstDivisor<int32_t>::Path;
        const int32x4_t va = vld1q_s32(a);
        const int32x4_t ds = vdupq_n_s32(int32_t(d.divisorSign()));
        switch (d.path()) {
        case P::MAGIC: {
            const int32x4_t sa = vshrq_n_s32(va, 31);
            const uint32x4_t ua = vreinterpretq_u32_s32(vsubq_s32(veorq_s32(va, sa), sa));
            if (d.checked() && vmaxvq_u32(vcgtq_u32(ua, vdupq_n_u32(d.limit()))) != 0) {
                const int32_t r[4] = { d.div(a[0]), d.div(a[1]), d.div(a[2]), d.div(a[3]) };
                vst1q_s32(out, vld1q_s32(r));
                return;
            }
            const uint32_t mlo = uint32_t(d.magic()), mhi = uint32_t(d.magic() >> 32);
            const int64x2_t sh = vdupq_n_s64(-int64_t(d.shift()));
            const uint64x2_t pl = vaddq_u64(vmull_u32(vget_low_u32(ua), vdup_n_u32(mlo)), vshlq_n_u64(vmull_u32(vget_low_u32(ua), vdup_n_u32(mhi)), 32));
            const uint64x2_t ph = vaddq_u64(vmull_high_u32(ua, vdupq_n_u32(mlo)), vshlq_n_u64(vmull_high_u32(ua, vdupq_n_u32(mhi)), 32));
            const int32x4_t q = vreinterpretq_s32_u32(vcombine_u32(vmovn_u64(vshlq_u64(pl, sh)), vmovn_u64(vshlq_u64(ph, sh))));
            const int32x4_t qs = veorq_s32(sa, ds);
            vst1q_s32(out, vsubq_s32(veorq_s32(q, qs), qs));
            return;
        }
        case P::POW2: {
            const int32x4_t t = vaddq_s32(va, vandq_s32(vshrq_n_s32(va, 31), vdupq_n_s32(int32_t(d.absDivisor() - 1))));
            const int32x4_t q = vshlq_s32(t, vdupq_n_s32(-int32_t(d.shift())));
            vst1q_s32(out, vsubq_s32(veorq_s32(q, ds), ds));
            return;
        }
        case P::UNIT: vst1q_s32(out, vsubq_s32(veorq_s32(va, ds), ds)); return;
        default: vst1q_s32(out, vdupq_n_s32(0)); return;
        }
    }
    inline void mod4(int32_t* out, const int32_t* a, const ConstDivisor<int32_t>& d) {
        using P = ConstDivisor<int32_t>::Path;
        const int32x4_t va = vld1q_s32(a);
        switch (d.path()) {
        case P::MAGIC: {
            const int32x4_t sa = vshrq_n_s32(va, 31);
            const uint32x4_t ua = vreinterpretq_u32_s32(vsubq_s32(veorq_s32(va, sa), sa));
            if (d.checked() && vmaxvq_u32(vcgtq_u32(ua, vdupq_n_u32(d.limit()))) != 0) {
                const int32_t r[4] = { d.mod(a[0]), d.mod(a[1]), d.mod(a[2]), d.mod(a[3]) };
                vst1q_s32(out, vld1q_s32(r));
                return;
            }
            const uint32_t mlo = uint32_t(d.magic()), mhi = uint32_t(d.magic() >> 32);
            const int64x2_t sh = vdupq_n_s64(-int64_t(d.shift()));
            const uint64x2_t pl = vaddq_u64(vmull_u32(vget_low_u32(ua), vdup_n_u32(mlo)), vshlq_n_u64(vmull_u32(vget_low_u32(ua), vdup_n_u32(mhi)), 32));
            const uint64x2_t ph = vaddq_u64(vmull_high_u32(ua, vdupq_n_u32(mlo)), vshlq_n_u64(vmull_high_u32(ua, vdupq_n_u32(mhi)), 32));
            const uint32x4_t q = vcombine_u32(vmovn_u64(vshlq_u64(pl, sh)), vmovn_u64(vshlq_u64(ph, sh)));
            const int32x4_t r = vreinterpretq_s32_u32(vmlsq_n_u32(ua, q, d.absDivisor()));
            vst1q_s32(out, vsubq_s32(veorq_s32(r, sa), sa));
            return;
        }
        case P::POW2: {
            const int32x4_t mask = vdupq_n_s32(int32_t(d.absDivisor() - 1));
            const int32x4_t t = vaddq_s32(va, vandq_s32(vshrq_n_s32(va, 31), mask));
            vst1q_s32(out, vsubq_s32(va, vbicq_s32(t, mask)));
            return;
        }
        case P::UNIT: vst1q_s32(out, vdupq_n_s32(0)); return;
        default: vst1q_s32(out, va); return;
        }
    }

    // ------------------------------------------------------------ 변환
    /// 0 쪽으로 버림.
    inline void truncToInt4(int32_t* out, const float* a) { vst1q_s32(out, vcvtq_s32_f32(vld1q_f32(a))); }
    /// 가까운 쪽, 반이면 짝수(fcvtns — 다른 판의 기본 반올림 모드와 같음).
    inline void roundToInt4(int32_t* out, const float* a) { vst1q_s32(out, vcvtnq_s32_f32(vld1q_f32(a))); }
    inline void floorToInt4(int32_t* out, const float* a) { vst1q_s32(out, vcvtmq_s32_f32(vld1q_f32(a))); }
    inline void ceilToInt4(int32_t* out, const float* a) { vst1q_s32(out, vcvtpq_s32_f32(vld1q_f32(a))); }
    inline void truncToUint4(uint32_t* out, const float* a) { vst1q_u32(out, vcvtq_u32_f32(vld1q_f32(a))); }
    inline void toFloat4(float* out, const int32_t* a) { vst1q_f32(out, vcvtq_f32_s32(vld1q_s32(a))); }
    inline void toFloat4(float* out, const uint32_t* a) { vst1q_f32(out, vcvtq_f32_u32(vld1q_u32(a))); }
}

#endif // YR_SIMD_OPS_NEON_H_
