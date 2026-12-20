// 시험용 가짜 스키닝 노드(test_stage_scene, spec-58 AN4). yr_skinning.cpp 는 구운 셰이더 헤더(skin_comp_yrsh.h)가 있어야
// 컴파일되므로, Animator3D 가 부르는 멤버 함수만 여기서 정의합니다(fake_sprite.cpp 와 같은 길). 가짜 gfx 에는 컴퓨트가 없어
// supported() 가 false 이고 add 는 늘 거절합니다(Animator3D 는 스킨 노드를 건너뜀 — TRS 길만 봄).

#include "../../../src/scene/yr_skinning.h"

namespace yr {
    Skinning::Skinning() : ComputeGraph(this) {}
    Skinning::~Skinning() {}
    bool Skinning::supported() { return false; }
    uint32_t Skinning::add(const Mesh&, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return NONE; }
    const Mesh& Skinning::output(uint32_t) const noexcept { static const Mesh empty; return empty; }
    bool Skinning::setPalette(uint32_t, const float*, uint32_t) { return false; }
    void Skinning::remove(uint32_t) {}
    void Skinning::record(ComputePass&) {}
}
