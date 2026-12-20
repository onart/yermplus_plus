// 시험용 가짜 DebugDraw3D(unit/physics3d, spec-59 PJ2). 진짜 소스는 구운 셰이더 헤더·GPU 가 있어야 해서 여기서 GPU 쪽 멤버만 정의합니다.
//   create  늘 true(머티리얼은 만들지 않음 — isCreated 는 false 그대로).
//   commit  모은 선·삼각형 수를 g_fake3dCommits 에 셈만 하고 true(모은 것은 그대로 — 시험이 lineCount·정점을 읽음).

#include "../../../src/scene/yr_debug_draw3d.h"

namespace yr {
    int g_fake3dCommits = 0;

    DebugDraw3D::~DebugDraw3D() = default;
    bool DebugDraw3D::create() { return true; }
    bool DebugDraw3D::addTo(Scene3D<>*) { return false; }
    void DebugDraw3D::removeFromScene() {}
    bool DebugDraw3D::commit() {
        ++g_fake3dCommits;
        return true;
    }
}
