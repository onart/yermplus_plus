#ifndef YR_UPDATE_H_
#define YR_UPDATE_H_

#include <cstdint>
#include "yr_time.h"

namespace yr {

    /// 스케줄링 상태를 담는 칸. Updatee 가 죽어도 이 칸은 남아(묘비) 스케줄러가 회수합니다.
    /// 키(due/priority/seq)가 소유자 사후에도 살아 있어야 힙 불변식이 유지됩니다.
    struct UpdateSlot;

    class Updator{
        public:
            /// 이번 프레임의 실측 경과 시간. 내부에서 음수와 상한으로 클램프합니다.
            /// idle 은 dt 가운데 대기 꼴 루프(spec-49 EL)가 다음 주기 작업 예정 시각을 향해 잔 시간입니다. 논리 시각은 이만큼을
            /// 상한 클램프 밖에서 나아갑니다(긴 주기 작업이 예정 시각에 깨어 바로 돌게). 프레임 작업이 받는 dt 는 그대로 dt 의 클램프입니다.
            /// 부르는 쪽이 계획한 잠 길이(예정 시각까지) 안으로 잘라 넘깁니다(절전 복귀 등에서 따라잡기가 몰리지 않게).
            static void update(Duration dt, Duration idle = Duration::zero());
            /// 모든 Updatee 가 파괴된 뒤에 부를 것.
            static void finalize();

            /// 지금 실행 중인 호출의 논리 시각(절대). 호출 밖에서는 마지막 프레임의 끝.
            /// 주기 작업 안에서는 그 스텝의 시각, 프레임 작업 안에서는 프레임의 끝입니다.
            static Duration now();

            /// 이번 프레임에 화면 표시(vsync 대기처럼 프레임을 자연스럽게 기다리게 하는 것)가 없었음을
            /// 알립니다. update 안에서 부르고, 그 update 가 끝날 때만 효력이 있습니다.
            /// 그러면 update 는 끝에서 **다음 주기 작업 예정 시각과 이번 update 시작 + 1/60초 중
            /// 이른 쪽까지** 잡니다. 최소화 등으로 아무것도 표시하지 않을 때 tick 이 최대 속도로
            /// 도는 것을 막습니다. 웹은 rAF 가 속도를 정하므로 자지 않습니다. 대기 꼴 앱(spec-49 EL)은 쥔 FrameHold 가
            /// 없으면 여기서 자지 않고(tick 앞의 대기가 맡음), 쥐었으면 이 알림이 없어도 표시가 없던 update 끝에서
            /// 잡니다(detail::notifyPresented 가 없었으면 — 표시 싱크가 하나도 없을 때).
            static void notifyNoPresent();

            /// 다음 주기 작업 예정 시각까지의 논리 시간(예정 시각 − now()). 주기 작업이 없으면 false.
            /// 대기 꼴 루프(spec-49 EL)가 이만큼 뒤에 깨려고 씁니다. 맨 앞의 묘비는 이때 걷어 냅니다. 이미 지났으면 0 이하.
            static bool nextDue(Duration* fromNow);
    };

    class Updatee{
        friend class Updator;
        public:
            virtual ~Updatee();
        protected:
            /// period 0  = 프레임당 1회. update 가 실측 dt 를 받습니다.
            /// period >0 = 고정 스텝. update 가 항상 period 를 받습니다.
            ///             넘긴 값은 기준 틱(현재 1ms)의 배수로 **내림**되며, 1틱 미만은 1틱이 됩니다.
            /// priority  = 전역 단계가 아니라 "같은 논리 시각 안에서의 순서". 작을수록 먼저.
            ///
            /// 첫 실행 시각은 Updator::now() + period 입니다. 콜백 안에서 등록하면
            /// 그 프레임 안에 발화할 수 있고, 그게 프레임 분할과 무관한 올바른 동작입니다.
            Updatee(Duration period = {}, int priority = 0);
        private:
            /// 주기 작업이면 dt 는 항상 period, 프레임 작업이면 실측 dt.
            /// 논리 시각이 필요하면 Updator::now().
            virtual void update(Duration dt) = 0;

        private:
            UpdateSlot* internal;
    };
}

#endif // YR_UPDATE_H_
