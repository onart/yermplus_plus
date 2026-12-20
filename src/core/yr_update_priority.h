#ifndef YR_UPDATE_PRIORITY_H_
#define YR_UPDATE_PRIORITY_H_

#include <climits>

namespace yr {

    /// 엔진이 예약한 Updatee 우선순위. 작을수록 먼저 돕니다(같은 논리 시각 안에서).
    ///
    /// scoped enum 이 아닌 것은 의도입니다. `PRIORITY_RENDER - 1` 처럼 **예약 자리 사이에
    /// 끼워 넣는** 산술을 응용단이 그대로 쓰게 하려는 것이라, 값 사이를 넓게 벌려 둡니다.
    ///
    /// 프레임 작업(주기 0)끼리의 순서:
    ///     Debug Parameter 반영 -> 애셋 넣기 -> 읽기 펌프 -> 응용단 기본(0) -> 행동 트리 패스 -> 2D 물리 tick 끝 -> 수거 -> 렌더(씬 갱신·보기는 그래프 안, scene/yr_scene.h)
    /// 애셋 넣기(AssetManager 의 프레임 맨 앞 펌프, core/yr_asset_manager.h)가 맨 앞이라, 다 된 애셋은 그 프레임의 모든 갱신이 씁니다.
    /// 읽기 펌프(Graphics::readback 의 콜백)가 응용단보다 앞이라, 응용단은 콜백 결과를 같은 tick 에 씁니다.
    /// 수거가 렌더보다 앞이라 이번 프레임에 죽은 엔티티는 그려지지 않고, 씬 갱신에서 죽은 렌더 항목이 이미 빠져 있습니다.
    /// 주기 작업은 프레임 작업보다 항상 먼저 돌므로(설계 01), 주기 작업인 트림의 값은
    /// 프레임 작업과의 순서에 영향이 없습니다.
    enum UpdatePriority : int {
        PRIORITY_EARLIEST = INT_MIN,
        PRIORITY_DEBUG_PARAM = INT_MIN + (1 << 26),   // Debug Parameter 의 바꾸기 반영(UI 가 모은 값·트리거, core/yr_debug_param.h)
        PRIORITY_ASSET    = INT_MIN + (1 << 27),   // 애셋 관리자의 넣기(다 된 주문의 콜백·수령 자리, GPU 생성)
        PRIORITY_READBACK = INT_MIN + (1 << 28),   // 펜스가 지난 GPU 읽기의 콜백(yr_gfx.h Graphics::readback)
        PRIORITY_PHYSICS2D = -(1 << 26), // 2D 물리 스텝(주기 작업, physics/yr_physics_world2d.h). 같은 시각의 응용단 기본보다 먼저라 그 로직이 이번 스텝 몫 이벤트를 봄
        PRIORITY_PHYSICS3D = -(1 << 26) + 1, // 3D 물리 스텝(physics/yr_physics_world3d.h). 2D 와 같은 자리, 둘 다 있으면 2D 다음
        PRIORITY_DEFAULT  = 0,          // 응용단 기본
        PRIORITY_BEHAVIOR = 1 << 27,    // 행동 트리 패스(끝난 잎·감시 칸 처리, core/yr_behavior.h). 잎은 이보다 앞에 돌아야 같은 프레임에 처리됨
        PRIORITY_PHYSICS2D_TICK = (1 << 27) + (1 << 26), // 2D 물리의 tick 누적 이벤트 비우기(프레임 작업 — 응용단·행동 트리가 읽은 뒤)
        PRIORITY_PHYSICS3D_TICK = (1 << 27) + (1 << 26) + 1, // 3D 물리의 tick 누적 이벤트 비우기(2D 와 같은 자리)
        PRIORITY_REAP     = 1 << 28,    // 컴포넌트 수거 패스
        PRIORITY_RENDER   = 1 << 29,    // 렌더 그래프의 싱크를 당기는 프레임 트리거
        PRIORITY_TRIM     = INT_MAX,    // 메모리 트림 패스(주기 작업)
    };
}

#endif // YR_UPDATE_PRIORITY_H_
