#ifndef YR_TEMPORAL_H_
#define YR_TEMPORAL_H_

// 시간 기반 기법의 기록 핑퐁(spec-09c RT4a): 같은 꼴의 오프스크린 패스 둘을 프레임마다 번갈아 "이번에 그릴 것(current)"과 "지난 프레임
// 결과(previous)"로 씁니다. TAA(RT4b)·SSAO·SSR 의 시간 누적이 씁니다.
//   쓰는 법  노드(PassGraph) 하나를 두고 프레임마다 advance(옵션, 끊김) → node.setPass(history.current()) → 그 기록 콜백이 valid() 일 때만
//            previous().colorTarget(i) 를 세트에 넣어 읽습니다. 색 타깃은 sampledAfter 여야 합니다(다음 프레임에 읽으므로).
//   무효화  끊김(윗단이 View3D::cutHistory 를 부른 프레임에 cut = true), 크기·포맷·표본 수가 지난 advance 와 다름(패스를 다시 만듦), 처음,
//            invalidate() — 그 프레임은 valid() 가 거짓입니다(읽는 쪽은 기록 없이 이번 값만 씀). 엔진은 끊김을 추측하지 않습니다.
//   메모리   패스 둘만큼(타깃 × 2). 지울 값·load 는 옵션 그대로입니다(보통 기록은 다 덮어 그리므로 DONT_CARE).
// tick 스레드 전용입니다.

#include "../core/yr_gfx_pass.h"

#include <cstdint>

namespace yr {
    class TemporalHistory {
    public:
        /// 이번 프레임으로 넘깁니다. options 의 크기·색·깊이 포맷·표본 수가 지난번과 다르거나 처음이면 패스 둘을 새로 만들고, cut 이거나
        /// invalidate 뒤면 기록을 버립니다(둘 다 valid() 거짓). 아니면 current·previous 를 바꿉니다. 색 타깃 중 sampledAfter 가 아닌 것이 있거나
        /// 색이 없으면 알린 뒤 false(아무것도 안 바꿈). 패스를 만들지 못하면 false(원인은 Graphics::lastResult·lastReason, 기록은 비움).
        bool advance(const RenderPassCreationOptions& options, bool cut);
        /// 이번 프레임에 그릴 패스(advance 전이면 빈 핸들).
        const RenderPass& current() const noexcept { return passes[index]; }
        /// 지난 프레임에 그린 패스. valid() 일 때만 내용이 지난 프레임 결과입니다.
        const RenderPass& previous() const noexcept { return passes[index ^ 1u]; }
        /// previous() 가 바로 앞 프레임의 결과인가(처음·끊김·다시 만듦·invalidate 뒤 첫 프레임은 거짓).
        bool valid() const noexcept { return historyValid; }
        /// 다음 advance 에서 기록을 버립니다(그 프레임 valid() 거짓).
        void invalidate() noexcept { dropNext = true; }

    private:
        RenderPass passes[2];
        RenderPassCreationOptions shape;   // 지금 패스 둘의 옵션(꼴 비교)
        uint32_t index = 0;
        bool made = false;
        bool historyValid = false;
        bool dropNext = false;
    };
}

#endif
