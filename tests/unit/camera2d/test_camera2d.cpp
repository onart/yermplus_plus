// 2D 카메라 보조(spec-31 OS1e, src/scene/yr_camera_rig2d.cpp) 단위 시험. GPU 없음 — yr_transform.cpp 와 함께 링크합니다.
// 본 것: 따라가기(점·Transform 부모 사슬·대상 소멸), 데드존(안·밖·offset·확대), 반감기(절반·쪼개도 같음·확대는 로그), 경계(자름·화면이
// 더 넓으면 가운데·확대로 넓이 바뀜), 흔들기(같은 시드 같은 열·다른 시드 다름·충격량 감소·세기 한도·작은 dt 에서 이어짐), 픽셀 맞춤,
// snap, transform 에 쓴 값(화면 점 → 월드 점), 잘못된 입력 무시.
#include "../../../src/scene/yr_camera_rig2d.h"

#include <cmath>
#include <cstdint>
#include <cstdio>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }
    bool near2(const vec2& v, float x, float y, float e = 1e-4f) { return near(v.x, x, e) && near(v.y, y, e); }

    constexpr uint64_t MS = 1000000ull;

    /// rig.transform 으로 화면 점 s 를 월드로(TransformTap 을 붙여 전역 행렬을 읽음).
    vec2 screenToWorld(CameraRig2D& rig, const vec2& s) {
        TransformTap<2> tap;
        tap.attachTo(&rig.transform);
        const cmat3 m = tap.getGlobalTransform();
        return vec2(m.at(0, 0) * s.x + m.at(0, 1) * s.y + m.at(0, 2), m.at(1, 0) * s.x + m.at(1, 1) * s.y + m.at(1, 2));
    }
}

int main() {
    // ---- 점 따라가기, 반감기 0
    {
        CameraRig2D r;
        r.setViewSize(vec2(200, 100));
        r.follow(vec2(500, 300));
        r.update(16 * MS);
        expect(near2(r.getCenter(), 500, 300), "점: 바로 따라감");
        expect(near2(r.getTopLeft(), 400, 250), "왼쪽 위 = 가운데 − 화면/2");
        expect(near2(screenToWorld(r, vec2(100, 50)), 500, 300), "transform: 화면 가운데 → 대상");
        expect(near2(screenToWorld(r, vec2(0, 0)), 400, 250), "transform: 화면 왼쪽 위");
        r.setZoom(2.0f, true);
        r.update(0);
        expect(near2(r.getTopLeft(), 450, 275), "확대 2: 보이는 넓이 절반");
        expect(near2(screenToWorld(r, vec2(200, 100)), 550, 325), "확대 2: 화면 오른쪽 아래");
    }
    // ---- Transform 따라가기(부모 사슬), 대상 소멸
    {
        CameraRig2D r;
        r.setViewSize(vec2(100, 100));
        Transform2D<> parent;
        parent.setLocalPosition(vec2(1000, 0));
        {
            Transform2D<> child;
            parent.addChild(&child);
            child.setLocalPosition(vec2(5, 7));
            r.follow(&child);
            r.update(MS);
            expect(near2(r.getCenter(), 1005, 7), "Transform: 전역 자리");
            parent.setLocalPosition(vec2(2000, 0));
            r.update(MS);
            expect(near2(r.getCenter(), 2005, 7), "Transform: 부모가 움직이면 따라감");
        }
        r.update(MS);
        expect(near2(r.getCenter(), 2005, 7), "Transform: 대상이 소멸하면 머묾");
        r.follow(vec2(1, 2));
        r.update(MS);
        expect(near2(r.getCenter(), 1, 2), "점으로 바꾸면 점(나중 것이 이김)");
        r.stopFollowing();
        r.update(MS);
        expect(near2(r.getCenter(), 1, 2), "stopFollowing: 머묾");
    }
    // ---- 데드존
    {
        CameraRig2D r;
        r.setViewSize(vec2(200, 200));
        r.follow(vec2(0, 0));
        r.snap();
        r.setDeadZone(vec2(20, 10));
        r.follow(vec2(15, -8));
        r.update(MS);
        expect(near2(r.getCenter(), 0, 0), "데드존 안: 그대로");
        r.follow(vec2(50, -30));
        r.update(MS);
        expect(near2(r.getCenter(), 30, -20), "데드존 밖: 가장자리까지");
        r.setZoom(2.0f, true);
        r.follow(vec2(50, -30));
        r.update(MS);
        expect(near2(r.getCenter(), 40, -25), "확대 2: 월드 데드존 절반");
        CameraRig2D o;
        o.setViewSize(vec2(200, 200));
        o.setDeadZone(vec2(0, 0), vec2(-40, 30));
        o.follow(vec2(100, 100));
        o.update(MS);
        expect(near2(o.getCenter(), 140, 70), "offset: 대상이 화면 (60, 130) 에");
        expect(near2(screenToWorld(o, vec2(60, 130)), 100, 100), "offset: transform 으로도");
        o.snap();
        expect(near2(o.getCenter(), 140, 70), "snap: offset 자리");
    }
    // ---- 반감기
    {
        CameraRig2D a, b;
        for (CameraRig2D* r : { &a, &b }) {
            r->setViewSize(vec2(100, 100));
            r->follow(vec2(0, 0));
            r->snap();
            r->setHalfLife(0.1f);
            r->follow(vec2(80, -40));
            r->setZoom(4.0f);
        }
        a.update(100 * MS);
        expect(near2(a.getCenter(), 40, -20, 1e-3f), "반감기 뒤 차 절반");
        expect(near(a.getZoom(), 2.0f, 1e-4f), "확대: 로그에서 절반(기하 평균)");
        for (int i = 0; i < 10; ++i) { b.update(10 * MS); }
        expect(near2(b.getCenter(), a.getCenter().x, a.getCenter().y, 1e-3f) && near(b.getZoom(), a.getZoom(), 1e-4f), "쪼개도 같음");
        a.update(10000 * MS);
        expect(near2(a.getCenter(), 80, -40, 1e-3f) && near(a.getZoom(), 4.0f, 1e-4f), "오래 지나면 도달");
    }
    // ---- 경계
    {
        CameraRig2D r;
        r.setViewSize(vec2(200, 100));
        r.setBounds(AABB2D(vec2(0, 0), vec2(1000, 500)));
        r.follow(vec2(20, 480));
        r.update(MS);
        expect(near2(r.getCenter(), 100, 450), "경계: 자름");
        expect(near2(r.getGoal(), 100, 450), "경계: 목표도 자름(쌓인 차 없음)");
        r.setZoom(2.0f, true);
        r.update(MS);
        expect(near2(r.getCenter(), 50, 475), "경계: 확대로 보이는 넓이 바뀜");
        r.setBounds(AABB2D(vec2(0, 0), vec2(150, 60)));
        r.setZoom(1.0f, true);
        r.update(MS);
        expect(near2(r.getCenter(), 75, 30), "경계보다 넓은 화면: 가운데");
        r.setBounds(AABB2D());
        r.update(MS);
        expect(near2(r.getCenter(), 20, 480), "경계 끔");
    }
    // ---- 흔들기
    {
        CameraRig2D a, b, c;
        for (CameraRig2D* r : { &a, &b, &c }) {
            r->setViewSize(vec2(100, 100));
            r->follow(vec2(0, 0));
            r->setShake(vec2(10, 6), 0.1f, 12.0f, 0.5f, r == &c ? 7u : 3u);
        }
        for (CameraRig2D* r : { &a, &b, &c }) { r->update(MS); }
        expect(near2(a.getShakeOffset(), 0, 0) && a.getShakeAngle() == 0.0f, "충격량 0: 흔들림 없음");
        bool same = true, differs = false, bounded = true, smooth = true;
        float prevX = 0;
        for (CameraRig2D* r : { &a, &b, &c }) { r->addShake(1.0f); r->addShake(0.5f); }
        expect(a.getTrauma() == 1.0f, "충격량 1 에서 자름");
        for (int i = 0; i < 200; ++i) {
            for (CameraRig2D* r : { &a, &b, &c }) { r->update(MS); }
            same = same && a.getShakeOffset().x == b.getShakeOffset().x && a.getShakeOffset().y == b.getShakeOffset().y && a.getShakeAngle() == b.getShakeAngle();
            differs = differs || a.getShakeOffset().x != c.getShakeOffset().x;
            const float t2 = a.getTrauma() * a.getTrauma();
            bounded = bounded && std::fabs(a.getShakeOffset().x) <= 10 * t2 + 1e-4f && std::fabs(a.getShakeOffset().y) <= 6 * t2 + 1e-4f &&
                      std::fabs(a.getShakeAngle()) <= 0.1f * t2 + 1e-6f;
            if (i > 0) { smooth = smooth && std::fabs(a.getShakeOffset().x - prevX) < 1.5f; }   // 1 ms 에 12 Hz 잡음의 기울기 한도 안
            prevX = a.getShakeOffset().x;
        }
        expect(same, "같은 시드: 같은 열");
        expect(differs, "다른 시드: 다름");
        expect(bounded, "세기 ≤ 충격량² × 최대");
        expect(smooth, "작은 dt: 이어짐");
        expect(near(a.getTrauma(), 0.9f, 1e-4f), "충격량 감소(초당 0.5, 0.2 초)");
        a.update(5000 * MS);
        expect(a.getTrauma() == 0.0f && near2(a.getShakeOffset(), 0, 0), "다 줄면 0");
        expect(near2(a.getCenter(), 0, 0), "흔들기는 가운데를 바꾸지 않음");
    }
    // ---- 픽셀 맞춤
    {
        CameraRig2D r;
        r.setViewSize(vec2(101, 51));
        r.setZoom(2.0f, true);
        r.setPixelSnap(true);
        r.follow(vec2(10.3f, 7.77f));
        r.update(MS);
        const vec2 tl = r.getTopLeft();
        expect(near(tl.x * 2.0f, std::round(tl.x * 2.0f), 1e-4f) && near(tl.y * 2.0f, std::round(tl.y * 2.0f), 1e-4f), "픽셀 맞춤: 화면 픽셀 격자");
        expect(near2(r.getCenter(), 10.3f, 7.77f), "픽셀 맞춤: 안쪽 상태는 그대로");
    }
    // ---- 잘못된 입력
    {
        CameraRig2D r;
        r.setViewSize(vec2(-1, 5));
        r.setZoom(0.0f);
        r.setHalfLife(-1.0f);
        r.setDeadZone(vec2(-1, 0));
        r.setShake(vec2(1, 1), 0, 0, 1, 0);
        r.addShake(NAN);
        expect(near2(r.getViewSize(), 640, 360) && r.getZoom() == 1.0f && r.getHalfLife() == 0.0f && r.getTrauma() == 0.0f, "잘못된 입력 무시");
    }

    if (failures) { std::printf("camera2d: %d failure(s)\n", failures); return 1; }
    std::printf("camera2d: all passed\n");
    return 0;
}
