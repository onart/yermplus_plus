// 광선 그림자 마스크 CPU 기준 모형의 단위 시험(spec-09d RTD-c, yr_raymask_model.h 머리말): 구획·비트 자리, 표시 비트 묶기, 미리 거름의
// 경우들, 팔면체 법선 풀기. 엔진과의 대조는 GPU 블록 rtmaskperf 의 model 구성이 합니다(같은 헤더).
#include "yr_raymask_model.h"   // 같은 폴더(돌연변이면 build.bat 이 사본 폴더의 이 파일을 컴파일)

#include <cmath>
#include <cstdint>
#include <cstdio>
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_map.h"

namespace {
    int g_checks = 0, g_failed = 0;
}
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); } } while (0)

int main() {
    using yr::RayMaskModel;
    using yr::RayMaskModelLight;

    // 구획 수: 빛 32 개마다 하나, 적어도 하나
    CHECK(RayMaskModel::layers(0) == 1);
    CHECK(RayMaskModel::layers(1) == 1);
    CHECK(RayMaskModel::layers(32) == 1);
    CHECK(RayMaskModel::layers(33) == 2);
    CHECK(RayMaskModel::layers(64) == 2);
    CHECK(RayMaskModel::layers(65) == 3);

    // 자리: (단어, 비트)가 빛·텍셀마다 하나뿐이고 버퍼 안(구획 × 평면)
    {
        const uint32_t plane = 7 * 5, lights = 97;
        yr::Set<yr::Pair<uint32_t, uint32_t>> seen;
        bool inside = true, oneBit = true;
        for (uint32_t b = 0; b < lights; ++b) {
            for (uint32_t t = 0; t < plane; ++t) {
                const uint32_t w = RayMaskModel::word(b, plane, t), m = RayMaskModel::bit(b);
                inside = inside && w < RayMaskModel::layers(lights) * plane;
                oneBit = oneBit && m != 0 && (m & (m - 1)) == 0;
                seen.insert(yr::Pair<uint32_t, uint32_t>{ w, m });
            }
        }
        CHECK(inside);
        CHECK(oneBit);
        CHECK(seen.size() == size_t(plane) * lights);
        CHECK(RayMaskModel::word(31, plane, 3) == 3 && RayMaskModel::word(32, plane, 3) == plane + 3);   // 33 번째 빛은 둘째 구획
        CHECK(RayMaskModel::bit(0) == 1u && RayMaskModel::bit(31) == 0x80000000u && RayMaskModel::bit(32) == 1u);
    }

    // 묶기: 표시 비트가 빛 번호의 자리에, 단어 수는 (n + 31) / 32
    {
        yr::Array<RayMaskModelLight> ls(70);
        for (uint32_t j = 0; j < 70; ++j) { ls[j].flagged = (j % 3 == 0) || j == 69; }
        yr::Array<uint32_t> words;
        RayMaskModel::pack(ls.data(), 70, words);
        CHECK(words.size() == 3);
        bool match = words.size() == 3;
        for (uint32_t j = 0; match && j < 96; ++j) {
            const bool set = (words[j >> 5] >> (j & 31u)) & 1u;
            match = set == (j < 70 && ls[j].flagged);
        }
        CHECK(match);
        RayMaskModel::pack(ls.data(), 0, words);
        CHECK(words.empty());
        RayMaskModel::pack(ls.data(), 32, words);
        CHECK(words.size() == 1);
    }

    // 미리 거름
    {
        const float up[3] = { 0, 1, 0 }, down[3] = { 0, -1, 0 }, at[3] = { 0, 0, 0 };
        RayMaskModelLight d;
        d.type = RayMaskModel::DIRECTIONAL;
        d.direction[0] = 0; d.direction[1] = -1; d.direction[2] = 0;   // 아래로 비춤
        d.intensity = 1;
        d.flagged = true;
        CHECK(RayMaskModel::shoots(d, at, up));
        CHECK(!RayMaskModel::shoots(d, at, down));   // 빛을 등짐
        RayMaskModelLight e = d;
        e.direction[0] = 1; e.direction[1] = 0;      // 옆으로 비춤: N·L = 0
        CHECK(!RayMaskModel::shoots(e, at, up));
        e = d; e.intensity = 0;
        CHECK(!RayMaskModel::shoots(e, at, up));
        e = d; e.color[0] = e.color[1] = e.color[2] = 0;
        CHECK(!RayMaskModel::shoots(e, at, up));
        e = d; e.color[0] = e.color[1] = 0; e.color[2] = 0.001f;   // 성분 하나만 남아도 쏨
        CHECK(RayMaskModel::shoots(e, at, up));
        e = d; e.flagged = false;
        CHECK(!RayMaskModel::shoots(e, at, up));

        RayMaskModelLight p;
        p.type = RayMaskModel::POINT;
        p.position[1] = 3;
        p.range = 5;
        p.intensity = 2;
        p.flagged = true;
        CHECK(RayMaskModel::shoots(p, at, up));
        CHECK(!RayMaskModel::shoots(p, at, down));
        RayMaskModelLight q = p;
        q.range = 3.0f;                                  // d == 범위: 창 0
        CHECK(!RayMaskModel::shoots(q, at, up));
        q.range = 3.001f;
        CHECK(RayMaskModel::shoots(q, at, up));
        q = p; q.position[1] = 0.005f;                    // 빛까지 거리 − 여유 ≤ 0(원점은 법선으로 0.01 밀림)
        CHECK(!RayMaskModel::shoots(q, at, up));
        q = p; q.position[0] = q.position[1] = q.position[2] = 0;   // 빛이 점 위: d = 0
        CHECK(!RayMaskModel::shoots(q, at, up));
        q = p; q.position[0] = 2.9f; q.position[1] = 0.1f;         // 거의 옆: N·L 작아도 > 0 이면 쏨
        CHECK(RayMaskModel::shoots(q, at, up));
        q.position[1] = -0.1f;                                      // 면 아래
        CHECK(!RayMaskModel::shoots(q, at, up));

        RayMaskModelLight s = p;
        s.type = RayMaskModel::SPOT;
        s.direction[0] = 0; s.direction[1] = -1; s.direction[2] = 0;
        s.cosOuter = std::cos(0.5f);
        CHECK(RayMaskModel::shoots(s, at, up));          // 원뿔 축 위
        const float side[3] = { 2.5f, 0, 0 };            // 축에서 atan(2.5 / 3) ≈ 0.69 > 0.5
        CHECK(!RayMaskModel::shoots(s, side, up));
        const float near_[3] = { 1.0f, 0, 0 };           // atan(1 / 3) ≈ 0.32 < 0.5
        CHECK(RayMaskModel::shoots(s, near_, up));
        RayMaskModelLight t = s;
        t.direction[1] = 1;                              // 위로 비춤: 점이 원뿔 뒤
        CHECK(!RayMaskModel::shoots(t, at, up));
        t = s; t.type = RayMaskModel::POINT;              // 같은 자리 점광은 원뿔을 보지 않음
        CHECK(RayMaskModel::shoots(t, side, up));
    }

    // 팔면체 풀기: 셰이더의 안내 부호화(ray_shadow_mask_main.glsl)로 싼 법선이 되돌아옴
    {
        const float dirs[8][3] = { { 0, 1, 0 }, { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 }, { 0.3f, -0.8f, 0.52f }, { -0.6f, 0.1f, -0.79f },
                                   { 0.577f, 0.577f, -0.577f }, { -0.2f, -0.3f, -0.93f } };
        bool close = true;
        for (const auto& d0 : dirs) {
            const float len = std::sqrt(d0[0] * d0[0] + d0[1] * d0[1] + d0[2] * d0[2]);
            const float n[3] = { d0[0] / len, d0[1] / len, d0[2] / len };
            const float s = std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]);
            float o[2] = { n[0] / s, n[1] / s };
            if (n[2] < 0.0f) {
                const float a = (1.0f - std::fabs(o[1])) * (o[0] >= 0.0f ? 1.0f : -1.0f), b = (1.0f - std::fabs(o[0])) * (o[1] >= 0.0f ? 1.0f : -1.0f);
                o[0] = a; o[1] = b;
            }
            float back[3];
            RayMaskModel::octDecode(o[0], o[1], back);
            for (int c = 0; c < 3; ++c) { close = close && std::fabs(back[c] - n[c]) < 1e-5f; }
        }
        CHECK(close);
    }

    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
