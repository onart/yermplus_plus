#ifndef YR_RAYMASK_MODEL_H_
#define YR_RAYMASK_MODEL_H_

// 광선 그림자 마스크의 CPU 기준 모형(spec-09d RTD-c 축 7 "CPU 단위 시험"). 엔진은 이 식을 셰이더(ray_shadow_mask_main.glsl·
// visibility_raymask.glsl·light_layout.glsl YR_RAY_MASK_WORD)와 보기 갱신 5단계(View3D, yr_scene.cpp Link::rayShadowBits)에 두고 이 헤더를
// 쓰지 않습니다(함수로 빼지 않음 — 사용자 2026-11-13 "GPU 리드백 대조"). 이 모형은 두 곳에서 씁니다:
//   tests/unit/raymask/test_raymask.cpp   모형 자체의 성질(구획·비트가 겹치지 않음, 묶기, 미리 거름의 경우들) — MSVC·ASan·돌연변이.
//   tests/gpu/block_rtmaskperf.cpp        model 구성: 엔진이 낸 깊이·법선 리드백으로 모형이 센 광선 수 = 마스크 세기 판의 카운터,
//                                         엔진의 표시 비트 버퍼 = 모형의 묶기(빛 번호 순서는 블록 번호).
// 식을 바꾸면 셰이더와 이 헤더를 함께 바꿉니다(둘이 어긋나면 rtmaskperf model 구성이 잡음).
// 헤더 하나, 엔진 헤더에 기대지 않습니다(단위 시험이 따로 컴파일).

#include <cmath>
#include <cstdint>
#include "../../../src/core/yr_array.h"

namespace yr {
    /// 빛 하나(엔진 SceneLightData 의 필요한 칸 — yr_scene.cpp writeLight). type 은 LightType(0 방향광·1 점·2 스폿).
    struct RayMaskModelLight {
        uint32_t type = 0;
        float position[3] = { 0, 0, 0 };
        float range = 0;
        float direction[3] = { 0, 0, 1 };   // 빛이 비추는 쪽(+Z, 단위)
        float cosOuter = -1;                // std::cos(바깥 각)
        float color[3] = { 1, 1, 1 };
        float intensity = 0;
        bool flagged = false;               // SceneLightBase::setRayShadow
    };

    /// 모형(머리말). 상태 없는 식 모음입니다.
    class RayMaskModel {
    public:
        static constexpr uint32_t DIRECTIONAL = 0, POINT = 1, SPOT = 2;
        /// ray_shadow_mask_main.glsl 의 YR_RAY_MASK_NORMAL_OFFSET·YR_RAY_MASK_LIGHT_MARGIN.
        static constexpr float NORMAL_OFFSET = 0.01f, LIGHT_MARGIN = 0.01f;

        /// 빛 수 → 구획 수(빛 32 개마다 하나, 적어도 하나 — RayShadowMask::update).
        static uint32_t layers(uint32_t lights) { return lights == 0 ? 1u : (lights + 31u) / 32u; }
        /// 빛 번호 b·구획 하나의 단어 수 plane(마스크 너비 × 높이)·텍셀 번호 → 단어 번호(yr_ray_shadow_mask.h 머리말 "자원").
        static uint32_t word(uint32_t light, uint32_t plane, uint32_t texel) { return (light >> 5) * plane + texel; }
        /// 빛 번호 b 의 비트.
        static uint32_t bit(uint32_t light) { return 1u << (light & 31u); }
        /// 표시 비트 묶기(Link::rayShadowBits, 블록 판): 빛 번호 순서의 빛 n 개 → 단어 (n + 31) / 32 개.
        static void pack(const RayMaskModelLight* lights, uint32_t n, Array<uint32_t>& out) {
            out.assign((n + 31u) / 32u, 0u);
            for (uint32_t j = 0; j < n; ++j) {
                if (lights[j].flagged) { out[j >> 5] |= 1u << (j & 31u); }
            }
        }

        /// 미리 거름(ray_shadow_mask_main.glsl 의 빛 고리): 점 world·단위 법선 n 에서 이 빛으로 광선을 쏘는가.
        /// 쏘지 않으면 그 비트는 1(빛이 닿음)로 남습니다.
        static bool shoots(const RayMaskModelLight& l, const float world[3], const float n[3]) {
            if (!l.flagged) { return false; }
            const float c[3] = { l.color[0] * l.intensity, l.color[1] * l.intensity, l.color[2] * l.intensity };
            if (std::fmax(c[0], std::fmax(c[1], c[2])) <= 0.0f) { return false; }
            float dir[3];
            if (l.type == DIRECTIONAL) {
                dir[0] = -l.direction[0]; dir[1] = -l.direction[1]; dir[2] = -l.direction[2];
            }
            else {
                const float t[3] = { l.position[0] - world[0], l.position[1] - world[1], l.position[2] - world[2] };
                const float d = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                if (d >= l.range || d <= 0.0f) { return false; }   // 범위 밖(창 0)
                dir[0] = t[0] / d; dir[1] = t[1] / d; dir[2] = t[2] / d;
                if (l.type == SPOT && -(dir[0] * l.direction[0] + dir[1] * l.direction[1] + dir[2] * l.direction[2]) <= l.cosOuter) { return false; }   // 원뿔 밖
                const float o[3] = { world[0] + n[0] * NORMAL_OFFSET - l.position[0], world[1] + n[1] * NORMAL_OFFSET - l.position[1],
                                     world[2] + n[2] * NORMAL_OFFSET - l.position[2] };
                if (std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]) - LIGHT_MARGIN <= 0.0f) { return false; }   // tMax ≤ 0
            }
            return n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2] > 0.0f;   // 빛을 등지면 쏘지 않음
        }

        /// 팔면체 법선 [-1, 1]² → 단위 법선(ray_shadow_mask_main.glsl, 입력 부호화 OCTAHEDRAL).
        static void octDecode(float x, float y, float out[3]) {
            float v[3] = { x, y, 1.0f - std::fabs(x) - std::fabs(y) };
            if (v[2] < 0.0f) {
                const float a = (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f), b = (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
                v[0] = a; v[1] = b;
            }
            const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            out[0] = v[0] / len; out[1] = v[1] / len; out[2] = v[2] / len;
        }
    };
}

#endif // YR_RAYMASK_MODEL_H_
