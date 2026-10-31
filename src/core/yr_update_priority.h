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
    ///     응용단 기본(0) -> 수거 -> 씬 갱신 -> 보기 컬링 -> 렌더
    /// 수거가 렌더보다 앞이라 이번 프레임에 죽은 엔티티는 그려지지 않습니다.
    /// 씬 갱신은 수거 뒤라 죽은 렌더 항목이 이미 빠져 있습니다. 응용단이 PRIORITY_RENDER - 1 처럼 씬 갱신 뒤에 끼워 넣은 일의
    /// Transform 변경은 이번 프레임 씬에 반영되지 않습니다(다음 프레임에 반영).
    /// 주기 작업은 프레임 작업보다 항상 먼저 돌므로(설계 01), 주기 작업인 트림의 값은
    /// 프레임 작업과의 순서에 영향이 없습니다.
    enum UpdatePriority : int {
        PRIORITY_EARLIEST = INT_MIN,
        PRIORITY_DEFAULT  = 0,          // 응용단 기본
        PRIORITY_REAP     = 1 << 28,    // 컴포넌트 수거 패스
        PRIORITY_SCENE    = (1 << 28) + (1 << 27),   // 렌더 씬 갱신(scene/yr_scene.h)
        PRIORITY_VIEW     = (1 << 28) + (1 << 27) + (1 << 26),   // 보기 컬링·세트 1(scene/yr_scene.h View3D). 씬 갱신 뒤
        PRIORITY_RENDER   = 1 << 29,    // 렌더 그래프의 싱크를 당기는 프레임 트리거
        PRIORITY_TRIM     = INT_MAX,    // 메모리 트림 패스(주기 작업)
    };
}

#endif // YR_UPDATE_PRIORITY_H_
