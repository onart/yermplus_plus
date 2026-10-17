#ifndef YR_SIMD_OPS_NEON_H_
#define YR_SIMD_OPS_NEON_H_

// yr_simd_ops.h 의 NEON 판(ARM64). 직접 포함하지 말고 yr_simd_ops.h 를 포함하십시오.
// 모든 함수는 들어올 때 vld1q, 나갈 때 vst1q 를 합니다. 다 읽은 뒤에 쓰므로 제자리도 됩니다.
// 외적은 FMA(vfmsq)를 씁니다. 컴파일러도 a*b+c 꼴을 FMA 로 합칠 수 있어(-ffp-contract 기본값) 다른 판과 끝자리가 다를 수 있습니다.
// swizzle 은 __builtin_shufflevector(clang·GCC)를 씁니다. ARM 대상은 android(clang)뿐입니다.

#include <arm_neon.h>
#include <cmath>
#include <cstdint>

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
}

#endif // YR_SIMD_OPS_NEON_H_
