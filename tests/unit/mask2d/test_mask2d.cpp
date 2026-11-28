// 2D 알파 마스크 사상(spec-31 OS3c, src/scene/yr_mask2d.cpp 의 Mask2D::fromRect·maskUv·isValid·detail::packMask) 단위 시험. GPU 없음 —
// 텍스처는 가짜 포인터(들기만 함). 표본·채널·뒤집기의 셰이더 결과는 gpu/mask2d 가 봅니다.
// 본 것: 기본 항등, fromRect(귀퉁이·가운데·밖), 넓이 없는 사각은 항등, 손으로 준 회전 사상, isValid(텍스처 없음·유한하지 않음·채널 밖), 블록 칸.
#include "../../../src/scene/yr_mask2d.h"

#include <cmath>
#include <cstdint>
#include <cstdio>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b) { return std::fabs(a - b) <= 1e-6f; }
    bool near2(const vec2& v, float x, float y) { return near(v.x, x) && near(v.y, y); }
    bool near4(const vec4& v, float x, float y, float z, float w) { return near(v.x, x) && near(v.y, y) && near(v.z, z) && near(v.w, w); }
}

int main() {
    const Texture* tex = reinterpret_cast<const Texture*>(&failures);
    {
        Mask2D m;
        expect(near2(m.maskUv(vec2(0.25f, 0.75f)), 0.25f, 0.75f), "기본 항등");
        expect(!m.isValid(), "텍스처 없음");
        m.texture = tex;
        expect(m.isValid() && m.channel == MaskChannel::ALPHA && !m.invert, "기본값");
    }
    {
        const Mask2D m = Mask2D::fromRect(tex, nullptr, AABB2D(vec2(32, 32), vec2(288, 160)));
        expect(near2(m.maskUv(vec2(32, 32)), 0, 0) && near2(m.maskUv(vec2(288, 160)), 1, 1) && near2(m.maskUv(vec2(160, 96)), 0.5f, 0.5f), "fromRect 귀퉁이·가운데");
        expect(near2(m.maskUv(vec2(0, 0)), -0.125f, -0.25f) && m.maskUv(vec2(300, 200)).x > 1.0f, "fromRect 밖");
        expect(m.texture == tex && m.sampler == nullptr && m.isValid(), "fromRect 텍스처");
        const Mask2D flat = Mask2D::fromRect(tex, nullptr, AABB2D(vec2(5, 5), vec2(5, 9)));
        expect(near2(flat.maskUv(vec2(3, 4)), 3, 4), "넓이 없는 사각 = 항등");
    }
    {
        Mask2D m;
        m.texture = tex;
        // 90° 돌린 사상: u = y / 10, v = 1 − x / 10.
        m.worldToMask.entry[0] = 0.0f; m.worldToMask.entry[1] = -0.1f;
        m.worldToMask.entry[4] = 0.1f; m.worldToMask.entry[5] = 0.0f;
        m.worldToMask.entry[8] = 0.0f; m.worldToMask.entry[9] = 1.0f;
        expect(near2(m.maskUv(vec2(2, 5)), 0.5f, 0.8f), "회전 사상");
        vec4 v[detail::MASK_VECTORS];
        m.channel = MaskChannel::RED;
        m.invert = true;
        detail::packMask(m, v);
        expect(near4(v[0], 0, 0.1f, 0, 0) && near4(v[1], -0.1f, 0, 1, 0) && near4(v[2], 0, 1, 0, 0), "블록 칸(RED·뒤집기)");
        m.channel = MaskChannel::ALPHA;
        m.invert = false;
        detail::packMask(m, v);
        expect(near4(v[2], 1, 0, 0, 0), "블록 칸(ALPHA)");
        m.worldToMask.entry[8] = NAN;
        expect(!m.isValid(), "유한하지 않음");
        m.worldToMask.entry[8] = 0.0f;
        m.worldToMask.entry[2] = NAN;   // 쓰지 않는 칸은 보지 않음
        expect(m.isValid(), "쓰지 않는 칸");
        m.channel = MaskChannel(5);
        expect(!m.isValid(), "채널 밖");
    }

    if (failures) { std::printf("mask2d: %d failure(s)\n", failures); return 1; }
    std::printf("mask2d: all passed\n");
    return 0;
}
