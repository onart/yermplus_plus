// 2D 그라디언트 띠(spec-31 OS3a, src/scene/yr_gradient2d.cpp 의 Gradient2D::colorAt·isValid·detail::packGradient) 단위 시험. GPU 없음 —
// 셰이더(sprite/gradient.glsl)와의 일치는 gpu/gradient2d 가 봅니다.
// 본 것: 선형(끝·가운데·투영·PAD 밖), REPEAT·REFLECT, 방사(타원 두 축), 각도(시작 각·시계 방향·[0, 1)), 멈춤 셋, 같은 위치(뚝 끊김), 멈춤 하나,
// 미리 곱한 알파 보간(투명 멈춤에 검은 테 없음), 거절(멈춤 수·차례·범위·두 점 같음·반지름 0·유한하지 않음·열거 밖), 블록 칸.
#include "../../../src/scene/yr_gradient2d.h"

#include <cmath>
#include <cstdint>
#include <cstdio>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b, float e = 1e-5f) { return std::fabs(a - b) <= e; }
    bool near4(const vec4& v, float x, float y, float z, float w, float e = 1e-5f) { return near(v.x, x, e) && near(v.y, y, e) && near(v.z, z, e) && near(v.w, w, e); }

    Gradient2D linear3() {
        Gradient2D g;
        g.kind = GradientKind::LINEAR;
        g.a = vec2(10, 0);
        g.b = vec2(110, 0);
        g.stopCount = 3;
        g.stops[0] = 0.0f; g.stops[1] = 0.5f; g.stops[2] = 1.0f;
        g.colors[0] = 0xFF0000FFu; g.colors[1] = 0xFF00FF00u; g.colors[2] = 0xFFFF0000u;   // 빨강 → 초록 → 파랑
        return g;
    }
}

int main() {
    {
        Gradient2D g = linear3();
        expect(g.isValid(), "선형 맞음");
        expect(near4(g.colorAt(vec2(10, 5)), 1, 0, 0, 1) && near4(g.colorAt(vec2(60, -7)), 0, 1, 0, 1) && near4(g.colorAt(vec2(110, 0)), 0, 0, 1, 1), "끝·가운데(y 는 무관)");
        expect(near4(g.colorAt(vec2(35, 0)), 0.5f, 0.5f, 0, 1), "첫 구간 가운데");
        expect(near4(g.colorAt(vec2(-50, 0)), 1, 0, 0, 1) && near4(g.colorAt(vec2(300, 0)), 0, 0, 1, 1), "PAD 밖은 끝 색");
        g.spread = GradientSpread::REPEAT;
        expect(near4(g.colorAt(vec2(135, 0)), 0.5f, 0.5f, 0, 1) && near4(g.colorAt(vec2(-65, 0)), 0.5f, 0.5f, 0, 1), "REPEAT");
        g.spread = GradientSpread::REFLECT;
        expect(near4(g.colorAt(vec2(185, 0)), 0.5f, 0.5f, 0, 1, 1e-4f) && near4(g.colorAt(vec2(135, 0)), 0, 0.5f, 0.5f, 1, 1e-4f), "REFLECT(1 → 0 으로 거꾸로)");
        Gradient2D d = linear3();
        d.a = vec2(0, 0);
        d.b = vec2(30, 40);   // 길이 50
        expect(near4(d.colorAt(vec2(15, 20)), 0, 1, 0, 1) && near4(d.colorAt(vec2(15 + 40, 20 - 30)), 0, 1, 0, 1), "기운 선형: 투영(수직 방향은 같은 색)");
    }
    {
        Gradient2D g;
        g.kind = GradientKind::RADIAL;
        g.a = vec2(0, 0);
        g.b = vec2(100, 50);
        g.colors[0] = 0xFFFFFFFFu;
        g.colors[1] = 0xFF000000u;
        expect(near4(g.colorAt(vec2(0, 0)), 1, 1, 1, 1) && near4(g.colorAt(vec2(50, 0)), 0.5f, 0.5f, 0.5f, 1) && near4(g.colorAt(vec2(0, 25)), 0.5f, 0.5f, 0.5f, 1) &&
               near4(g.colorAt(vec2(0, 80)), 0, 0, 0, 1), "방사 타원(두 축)·PAD");
    }
    {
        Gradient2D g;
        g.kind = GradientKind::ANGULAR;
        g.a = vec2(0, 0);
        g.b = vec2(0, 0);   // 시작 각 0 = +x
        g.colors[0] = 0xFF000000u;
        g.colors[1] = 0xFFFFFFFFu;
        expect(near4(g.colorAt(vec2(10, 0.0001f)), 0, 0, 0, 1, 1e-3f) && near4(g.colorAt(vec2(0, 10)), 0.25f, 0.25f, 0.25f, 1, 1e-5f) &&
               near4(g.colorAt(vec2(-10, 0.0001f)), 0.5f, 0.5f, 0.5f, 1, 1e-3f) && near4(g.colorAt(vec2(0, -10)), 0.75f, 0.75f, 0.75f, 1, 1e-5f),
               "각도: y 아래 = 시계 방향 1/4");
        expect(near4(g.colorAt(vec2(10, -0.0001f)), 1, 1, 1, 1, 1e-3f), "각도: 한 바퀴 직전");
        g.b = vec2(1.5707964f, 0);   // 시작 +y
        expect(near4(g.colorAt(vec2(-10, 0)), 0.25f, 0.25f, 0.25f, 1, 1e-5f), "시작 각");
    }
    {
        Gradient2D g = linear3();
        g.stopCount = 4;
        g.stops[0] = 0.0f; g.stops[1] = 0.5f; g.stops[2] = 0.5f; g.stops[3] = 1.0f;
        g.colors[0] = 0xFF0000FFu; g.colors[1] = 0xFF0000FFu; g.colors[2] = 0xFFFF0000u; g.colors[3] = 0xFFFF0000u;
        expect(g.isValid() && near4(g.colorAt(vec2(59.9f, 0)), 1, 0, 0, 1) && near4(g.colorAt(vec2(60.1f, 0)), 0, 0, 1, 1), "같은 위치 = 뚝 끊김");
        Gradient2D one = linear3();
        one.stopCount = 1;
        one.colors[0] = 0x80FF8040u;
        const float al = 128.0f / 255.0f;
        expect(near4(one.colorAt(vec2(70, 0)), 64.0f / 255 * al, 128.0f / 255 * al, al, al), "멈춤 하나 = 한 색(미리 곱함)");
        Gradient2D t = linear3();
        t.stopCount = 2;
        t.stops[1] = 1.0f;
        t.colors[0] = 0xFF0000FFu;   // 빨강
        t.colors[1] = 0x00FFFFFFu;   // 투명 흰색
        expect(near4(t.colorAt(vec2(60, 0)), 0.5f, 0, 0, 0.5f), "투명 멈춤: 미리 곱해 보간(흰 색이 섞이지 않음)");
        Gradient2D late = linear3();
        late.stops[0] = 0.25f;
        expect(near4(late.colorAt(vec2(20, 0)), 1, 0, 0, 1), "첫 멈춤 앞은 첫 색");
    }
    {
        Gradient2D g = linear3();
        g.stopCount = 0;
        expect(!g.isValid(), "멈춤 0");
        g.stopCount = 9;
        expect(!g.isValid(), "멈춤 9");
        g = linear3();
        g.stops[1] = 0.9f; g.stops[2] = 0.8f;
        expect(!g.isValid(), "차례 거꾸로");
        g = linear3();
        g.stops[2] = 1.5f;
        expect(!g.isValid(), "위치 범위 밖");
        g = linear3();
        g.b = g.a;
        expect(!g.isValid() && near4(g.colorAt(vec2(0, 0)), 0, 0, 0, 0), "선형 두 점 같음 → 0");
        g = linear3();
        g.kind = GradientKind::RADIAL;
        g.b = vec2(10, 0);
        expect(!g.isValid(), "반지름 0");
        g = linear3();
        g.a.x = NAN;
        expect(!g.isValid(), "유한하지 않음");
        g = linear3();
        g.kind = GradientKind(7);
        expect(!g.isValid(), "종류 밖");
        g = linear3();
        g.spread = GradientSpread(9);
        expect(!g.isValid(), "퍼짐 밖");
    }
    {
        vec4 v[detail::GRADIENT_VECTORS];
        const Gradient2D g = linear3();
        expect(detail::packGradient(g, v), "packGradient");
        expect(near4(v[0], 10, 0, 0.01f, 0) && near4(v[1], 0, 0, 3, 0) && near4(v[2], 0, 0.5f, 1, 1) && near4(v[3], 1, 1, 1, 1) &&
               near4(v[4], 2, 2, 1e30f, 1e30f, 1e25f) && near4(v[6], 1, 0, 0, 1) && near4(v[8], 0, 0, 1, 1) && near4(v[13], 0, 0, 1, 1), "블록 칸");
        Gradient2D bad = g;
        bad.stopCount = 0;
        expect(!detail::packGradient(bad, v), "맞지 않으면 false");
    }

    if (failures) { std::printf("gradient2d: %d failure(s)\n", failures); return 1; }
    std::printf("gradient2d: all passed\n");
    return 0;
}
