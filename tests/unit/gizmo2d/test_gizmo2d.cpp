// 툴 2D 기즈모 셈·툴 2D 카메라(spec-53 J2D-5, tool/ouroboros/yr_tool_gizmo2d.cpp·yr_tool_camera.cpp) 단위 시험. GPU·창·장 없음.
// 본 것: Affine2D(역·곱·뒤집을 수 없음), GizmoView2D(픽셀 ↔ 월드·한 픽셀 길이), 손잡이 맞히기(꼴마다·LOCAL 축·피벗 점·빈 곳),
// 끌기(옮기기 축·가운데·몸·확대된 보기, 돌리기 반 바퀴 넘김·스냅, 크기 축·가운데·스냅·0 막기, 피벗 새 원점·스냅), 시작 실패(NONE·고리 원점),
// 적용(부모 항등·돌린 부모·뒤집은 부모·크기 곱), ToolCamera2D(이동·커서 고정 확대·한계·잘못된 상태·맞추기·apply 행렬).
#include "yr_tool_gizmo2d.h"
#include "yr_tool_camera.h"

#include <cmath>
#include <cstdio>

using namespace yr;
using namespace yr::tool;

namespace {
    int failures = 0;
    int checks = 0;

    void expect(bool ok, const char* what) {
        ++checks;
        if (!ok) {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    bool near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
    bool near2(const vec2& v, float x, float y, float e = 1e-3f) { return near(v.x, x, e) && near(v.y, y, e); }

    constexpr float PI = 3.14159265f;

    /// 위치 pos(화면 왼쪽 위의 월드 점)·확대 zoom 의 보기(툴과 같은 꼴).
    GizmoView2D makeView(const vec2& pos, float zoom) {
        Affine2D w;
        w.x = vec2(zoom, 0);
        w.y = vec2(0, zoom);
        w.t = vec2(-pos.x * zoom, -pos.y * zoom);
        GizmoView2D v;
        v.set(w, vec2(640, 360));
        return v;
    }
}

int main() {
    // ---- Affine2D
    {
        Affine2D a;
        a.x = vec2(0, 2);
        a.y = vec2(-3, 0);
        a.t = vec2(5, 7);
        expect(near(a.det(), 6.0f), "affine: det");
        Affine2D inv;
        expect(a.inverse(&inv), "affine: 역 있음");
        expect(near2(inv.point(a.point(vec2(1.5f, -2))), 1.5f, -2), "affine: 역 왕복");
        expect(near2(a.point(vec2(1, 1)), 2, 9), "affine: 점");
        expect(near2(a.vector(vec2(1, 1)), -3, 2), "affine: 벡터는 이동 없음");
        const Affine2D ab = a * inv;
        expect(near2(ab.point(vec2(3, 4)), 3, 4), "affine: 곱 = 항등");
        Affine2D b;
        b.t = vec2(10, 0);
        expect(near2((b * a).point(vec2(0, 0)), 15, 7) && near2((a * b).point(vec2(0, 0)), 5, 27), "affine: 곱 차례(왼쪽이 나중)");
        Affine2D z;
        z.x = vec2(1, 2);
        z.y = vec2(2, 4);
        z.t = vec2(9, 9);
        expect(!z.inverse(&inv) && near2(inv.x, 1, 0) && near2(inv.y, 0, 1) && near2(inv.t, 0, 0), "affine: 뒤집을 수 없으면 false·항등");
        cmat3 m;
        m.entry[0] = 1;
        m.entry[1] = 2;
        m.entry[4] = 3;
        m.entry[5] = 4;
        m.entry[8] = 5;
        m.entry[9] = 6;
        const Affine2D f = Affine2D::from(m);
        expect(near2(f.x, 1, 2) && near2(f.y, 3, 4) && near2(f.t, 5, 6), "affine: cmat3 열 간격 4");
    }
    // ---- GizmoView2D
    {
        const GizmoView2D v = makeView(vec2(10, 20), 2.0f);
        expect(near2(v.toWorld.point(vec2(0, 0)), 10, 20) && near2(v.toWorld.point(vec2(20, 40)), 20, 40), "view: 픽셀 → 월드");
        expect(near2(v.toPixel.point(vec2(20, 40)), 20, 40), "view: 월드 → 픽셀");
        expect(near(v.worldPerPixel(), 0.5f), "view: 한 픽셀 = 0.5");
        GizmoView2D bad;
        Affine2D zero;
        zero.x = vec2(0, 0);
        expect(!bad.set(zero, vec2(1, 1)), "view: 뒤집을 수 없는 보기");
    }
    const GizmoView2D view = makeView(vec2(0, 0), 1.0f);
    const vec2 O(100, 100);
    // ---- 손잡이 맞히기
    {
        Gizmo2D g;
        g.place(O, 0.0f);
        g.mode = GizmoMode::MOVE;
        expect(g.hit(view, vec2(160, 100)) == Gizmo2DHandle::X, "hit move: X 화살");
        expect(g.hit(view, vec2(100, 160)) == Gizmo2DHandle::Y, "hit move: Y 화살");
        expect(g.hit(view, vec2(200, 104)) == Gizmo2DHandle::X && g.hit(view, vec2(220, 100)) == Gizmo2DHandle::NONE, "hit move: 화살 끝(1.15)까지");
        expect(g.hit(view, vec2(130, 130)) == Gizmo2DHandle::CENTER, "hit move: 사분면 네모");
        expect(g.hit(view, vec2(70, 70)) == Gizmo2DHandle::NONE, "hit move: 반대 사분면은 아님");
        expect(g.hit(view, vec2(130, 60)) == Gizmo2DHandle::NONE, "hit move: x 만 안이면 아님");
        expect(g.hit(view, O) == Gizmo2DHandle::NONE, "hit move: 피벗 끄면 원점은 빈 곳");
        g.pivotHandle = true;
        expect(g.hit(view, vec2(103, 102)) == Gizmo2DHandle::PIVOT, "hit move: 피벗 점");
        g.mode = GizmoMode::ROTATE;
        expect(g.hit(view, vec2(190, 100)) == Gizmo2DHandle::RING && g.hit(view, vec2(100, 14)) == Gizmo2DHandle::RING, "hit rotate: 고리");
        expect(g.hit(view, vec2(150, 100)) == Gizmo2DHandle::NONE, "hit rotate: 고리 안쪽은 빈 곳");
        expect(g.hit(view, O) == Gizmo2DHandle::PIVOT, "hit rotate: 피벗 점");
        g.mode = GizmoMode::SCALE;
        expect(g.hit(view, O) == Gizmo2DHandle::CENTER, "hit scale: 원점은 가운데 상자(피벗 없음)");
        expect(g.hit(view, vec2(193, 105)) == Gizmo2DHandle::X && g.hit(view, vec2(100, 188)) == Gizmo2DHandle::Y, "hit scale: 축 끝 상자");
        expect(g.hit(view, vec2(150, 103)) == Gizmo2DHandle::X, "hit scale: 축 선");
        expect(g.hit(view, vec2(300, 300)) == Gizmo2DHandle::NONE, "hit scale: 먼 곳");
        // LOCAL 90°: X 축이 화면 아래(y 아래 월드에서 +각)
        Gizmo2D l;
        l.place(O, PI * 0.5f);
        expect(near2(l.axis(0), 0, 1) && near2(l.axis(1), -1, 0), "axis: 90°");
        expect(l.hit(view, vec2(100, 160)) == Gizmo2DHandle::X && l.hit(view, vec2(40, 100)) == Gizmo2DHandle::Y, "hit: 돌린 축");
        // 확대된 보기에서도 손잡이는 화면 크기
        const GizmoView2D zoomed = makeView(vec2(50, 50), 4.0f);
        Gizmo2D z;
        z.place(vec2(100, 100), 0.0f);   // 화면 (200, 200)
        expect(z.hit(zoomed, vec2(260, 200)) == Gizmo2DHandle::X, "hit: 확대해도 픽셀 크기");
    }
    // ---- 옮기기
    {
        Gizmo2D g;
        g.place(O, 0.0f);
        expect(!g.beginDrag(Gizmo2DHandle::NONE, view, O) && !g.dragging(), "begin: NONE 은 거절");
        expect(g.beginDrag(Gizmo2DHandle::X, view, vec2(160, 100)) && g.dragging() && g.active() == Gizmo2DHandle::X, "begin: X");
        Gizmo2DDelta d = g.drag(view, vec2(180, 130), nullptr);
        expect(near2(d.move, 20, 0) && near(d.rotate, 0) && near2(d.scale, 1, 1), "move X: 축 성분만");
        GizmoSnap snap;
        snap.move = 8.0f;
        d = g.drag(view, vec2(166, 100), &snap);
        expect(near2(d.move, 8, 0), "move X: 스냅 8 (6 → 8)");
        d = g.drag(view, vec2(163, 100), &snap);
        expect(near2(d.move, 0, 0), "move X: 스냅 8 (3 → 0)");
        g.endDrag();
        expect(!g.dragging(), "endDrag");
        expect(g.beginDrag(Gizmo2DHandle::CENTER, view, vec2(130, 130)), "begin: CENTER");
        d = g.drag(view, vec2(140, 125), nullptr);
        expect(near2(d.move, 10, -5), "move center: 자유");
        snap.move = 4.0f;
        d = g.drag(view, vec2(141, 125), &snap);
        expect(near2(d.move, 12, -4), "move center: 축마다 스냅");
        g.endDrag();
        // 몸 끌기는 꼴과 무관하게 옮기기, 확대된 보기는 월드로
        g.mode = GizmoMode::ROTATE;
        const GizmoView2D zoomed = makeView(vec2(0, 0), 2.0f);
        expect(g.beginDrag(Gizmo2DHandle::BODY, zoomed, vec2(50, 50)), "begin: BODY");
        d = g.drag(zoomed, vec2(70, 60), nullptr);
        expect(near2(d.move, 10, 5) && near(d.rotate, 0), "body: 돌리기 꼴이어도 옮김(픽셀 20 = 월드 10)");
        g.endDrag();
        // LOCAL 축 끌기
        Gizmo2D l;
        l.place(O, PI * 0.5f);
        expect(l.beginDrag(Gizmo2DHandle::X, view, vec2(100, 160)), "begin: 돌린 X");
        d = l.drag(view, vec2(130, 175), nullptr);
        expect(near2(d.move, 0, 15), "move: 돌린 X 축 성분");
    }
    // ---- 돌리기
    {
        Gizmo2D g;
        g.place(O, 0.0f);
        g.mode = GizmoMode::ROTATE;
        expect(!g.beginDrag(Gizmo2DHandle::RING, view, O), "begin: 고리를 원점에서는 거절");
        expect(g.beginDrag(Gizmo2DHandle::RING, view, vec2(190, 100)), "begin: RING");
        Gizmo2DDelta d = g.drag(view, vec2(164, 164), nullptr);
        expect(near(d.rotate, PI * 0.25f), "rotate: 45°");
        d = g.drag(view, vec2(100, 190), nullptr);
        expect(near(d.rotate, PI * 0.5f) && near2(d.move, 0, 0), "rotate: 90°(y 아래 월드에서 시계)");
        d = g.drag(view, vec2(10, 101), nullptr);
        d = g.drag(view, vec2(100, 10), nullptr);
        expect(near(d.rotate, PI * 1.5f), "rotate: 반 바퀴 넘어 쌓임");
        d = g.drag(view, O, nullptr);
        expect(near(d.rotate, PI * 1.5f), "rotate: 원점이면 지난 값");
        g.endDrag();
        GizmoSnap snap;
        snap.rotate = 15.0f;
        expect(g.beginDrag(Gizmo2DHandle::RING, view, vec2(190, 100)), "begin: RING 다시");
        const float a = 50.0f * PI / 180.0f;
        d = g.drag(view, vec2(100 + 90 * std::cos(a), 100 + 90 * std::sin(a)), &snap);
        expect(near(d.rotate, 45.0f * PI / 180.0f), "rotate: 스냅 15° (50 → 45)");
        d = g.drag(view, vec2(100 + 90 * std::cos(-a), 100 + 90 * std::sin(-a)), &snap);
        expect(near(d.rotate, -45.0f * PI / 180.0f), "rotate: 거꾸로 −45");
    }
    // ---- 크기
    {
        Gizmo2D g;
        g.place(O, 0.0f);
        g.mode = GizmoMode::SCALE;
        expect(g.beginDrag(Gizmo2DHandle::X, view, vec2(190, 100)), "begin: scale X");
        Gizmo2DDelta d = g.drag(view, vec2(235, 120), nullptr);
        expect(near2(d.scale, 1.5f, 1.0f) && near2(d.move, 0, 0), "scale X: 시작 거리의 비");
        GizmoSnap snap;
        snap.scale = 0.1f;
        d = g.drag(view, vec2(232.3f, 100), &snap);
        expect(near2(d.scale, 1.5f, 1.0f), "scale X: 스냅 0.1 (1.47 → 1.5)");
        d = g.drag(view, vec2(100, 100), nullptr);
        expect(near(d.scale.x, 0.001f, 1e-6f), "scale X: 0 은 0.001 로 막음");
        d = g.drag(view, vec2(10, 100), nullptr);
        expect(near(d.scale.x, -1.0f), "scale X: 넘어가면 뒤집음");
        g.endDrag();
        expect(g.beginDrag(Gizmo2DHandle::Y, view, vec2(100, 190)), "begin: scale Y");
        d = g.drag(view, vec2(100, 145), nullptr);
        expect(near2(d.scale, 1.0f, 0.5f), "scale Y");
        g.endDrag();
        expect(g.beginDrag(Gizmo2DHandle::CENTER, view, O), "begin: scale center");
        d = g.drag(view, vec2(145, 80), nullptr);
        expect(near2(d.scale, 1.5f, 1.5f), "scale center: 화면 오른쪽 픽셀 / 90 + 1, 두 축 같게");
        // 원점 가까이에서 잡은 축: 시작 거리 대신 단위 길이로
        g.endDrag();
        expect(g.beginDrag(Gizmo2DHandle::X, view, vec2(102, 100)), "begin: 원점 가까운 X");
        d = g.drag(view, vec2(147, 100), nullptr);
        expect(near(d.scale.x, 1.5f), "scale X: 가까우면 1 + 끈 길이 / 단위");
    }
    // ---- 피벗
    {
        Gizmo2D g;
        g.place(O, 0.0f);
        g.pivotHandle = true;
        expect(g.beginDrag(Gizmo2DHandle::PIVOT, view, vec2(101, 99)), "begin: PIVOT");
        Gizmo2DDelta d = g.drag(view, vec2(111, 104), nullptr);
        expect(near2(d.pivotTo, 110, 105) && near2(d.move, 0, 0) && near2(d.scale, 1, 1), "pivot: 새 원점 = 원점 + 끈 만큼");
        GizmoSnap snap;
        snap.move = 4.0f;
        d = g.drag(view, vec2(112, 104), &snap);
        expect(near2(d.pivotTo, 112, 104), "pivot: 격자 스냅 (111, 105) → (112, 104)");
        g.endDrag();
        Gizmo2D other;
        other.place(vec2(7, 9), 0.0f);
        expect(other.beginDrag(Gizmo2DHandle::X, view, vec2(50, 9)), "begin: 피벗이 아닌 끌기");
        d = other.drag(view, vec2(60, 9), nullptr);
        expect(near2(d.pivotTo, 7, 9), "pivot: 다른 끌기에서는 원점 그대로");
    }
    // ---- 적용
    {
        Gizmo2D::Local s;
        s.position = vec2(3, 4);
        s.rotation = 0.25f;
        s.scale = vec2(2, 3);
        Gizmo2DDelta d;
        d.move = vec2(10, 0);
        d.rotate = 0.5f;
        d.scale = vec2(1.5f, 1);
        Gizmo2D::Local l = Gizmo2D::apply(s, Affine2D(), d);
        expect(near2(l.position, 13, 4) && near(l.rotation, 0.75f) && near2(l.scale, 3, 3), "apply: 부모 항등");
        Affine2D r;
        r.x = vec2(0, 2);
        r.y = vec2(-2, 0);
        r.t = vec2(100, 50);
        l = Gizmo2D::apply(s, r, d);
        expect(near2(l.position, 3, -1) && near(l.rotation, 0.75f), "apply: 돌리고 키운 부모 — 이동은 부모 공간으로");
        Affine2D m;
        m.x = vec2(-1, 0);
        m.y = vec2(0, 1);
        l = Gizmo2D::apply(s, m, d);
        expect(near2(l.position, -7, 4) && near(l.rotation, -0.25f), "apply: 뒤집은 부모는 회전 반대");
    }
    // ---- ToolCamera2D
    {
        ToolCamera2D c;
        expect(near2(c.state().position, 0, 0) && c.state().zoom == 1.0f, "camera2d: 기본(원점·1:1)");
        c.pan(10, 20);
        expect(near2(c.state().position, -10, -20), "camera2d: pan 은 장면이 커서를 따라옴");
        const vec2 before = c.toWorld(vec2(100, 50));
        c.zoomAt(1.0f, vec2(100, 50));
        expect(near(c.state().zoom, 1.15f) && near2(c.toWorld(vec2(100, 50)), before.x, before.y), "camera2d: zoomAt 커서 아래 점 고정");
        c.pan(30, 0);
        expect(near(c.state().position.x, -10.0f + (100.0f - 100.0f / 1.15f) - 30.0f / 1.15f, 1e-3f), "camera2d: 확대 뒤 pan 은 1/zoom");
        expect(near2(c.toPixel(c.toWorld(vec2(33, 44))), 33, 44), "camera2d: toPixel·toWorld 왕복");
        c.zoomAt(100.0f, vec2(0, 0));
        expect(c.state().zoom == ToolCamera2D::MAX_ZOOM, "camera2d: 확대 한계");
        c.zoomAt(-100.0f, vec2(0, 0));
        expect(c.state().zoom == ToolCamera2D::MIN_ZOOM, "camera2d: 축소 한계");
        ToolCamera2D::State bad;
        bad.position = vec2(NAN, 1);
        bad.zoom = 1000.0f;
        expect(!c.setState(bad) && near2(c.state().position, 0, 0) && c.state().zoom == ToolCamera2D::MAX_ZOOM, "camera2d: 잘못된 상태 고침");
        ToolCamera2D::State okState;
        okState.position = vec2(5, 6);
        okState.zoom = 2.0f;
        expect(c.setState(okState), "camera2d: 맞는 상태");
        expect(c.frame(vec2(0, 0), vec2(200, 100), vec2(640, 360)), "camera2d: frame");
        const float z = 640.0f / 220.0f;
        expect(near(c.state().zoom, z) && near2(c.toPixel(vec2(100, 50)), 320, 180), "camera2d: frame 은 가운데·여백 10%");
        expect(c.frame(vec2(7, 8), vec2(7, 8), vec2(640, 360)) && near(c.state().zoom, z) && near2(c.toPixel(vec2(7, 8)), 320, 180), "camera2d: 점이면 확대 그대로 가운데");
        expect(!c.frame(vec2(1, 1), vec2(0, 0), vec2(640, 360)) && !c.frame(vec2(0, 0), vec2(1, 1), vec2(0, 360)), "camera2d: 빈 상자·빈 화면 거절");
        expect(c.frame(vec2(0, 0), vec2(1, 100000), vec2(640, 360)) && c.state().zoom == ToolCamera2D::MIN_ZOOM, "camera2d: frame 도 한계 안");
        okState.position = vec2(-30, 40);
        okState.zoom = 4.0f;
        c.setState(okState);
        Transform2D<> t;
        c.apply(&t);
        Affine2D inv;
        expect(Affine2D::from(t.getGlobalTransform()).inverse(&inv), "camera2d: apply 행렬 역");
        expect(near2(inv.point(vec2(-20, 50)), 40, 40) && near2(c.toPixel(vec2(-20, 50)), 40, 40), "camera2d: apply 의 역 = toPixel");
    }

    if (failures) {
        std::printf("gizmo2d: %d failure(s) of %d checks\n", failures, checks);
        return 1;
    }
    std::printf("OK: %d checks, 0 failed\n", checks);
    return 0;
}
