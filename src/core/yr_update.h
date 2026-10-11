#ifndef YR_UPDATE_H_
#define YR_UPDATE_H_

#include <chrono>
#include <cstdint>

namespace yr {

    /// 스케줄링 상태를 담는 칸. Updatee 가 죽어도 이 칸은 남아(묘비) 스케줄러가 회수합니다.
    /// 키(due/priority/seq)가 소유자 사후에도 살아 있어야 힙 불변식이 유지됩니다.
    struct UpdateSlot;

    class Updator{
        public:
            /// 이번 프레임의 실측 경과 시간. 내부에서 음수와 상한으로 클램프합니다.
            static void update(std::chrono::nanoseconds dt);
            /// 모든 Updatee 가 파괴된 뒤에 부를 것.
            static void finalize();

            /// 지금 실행 중인 호출의 논리 시각(절대). 호출 밖에서는 마지막 프레임의 끝.
            /// 주기 작업 안에서는 그 스텝의 시각, 프레임 작업 안에서는 프레임의 끝입니다.
            static std::chrono::nanoseconds now();

            /// 이번 프레임에 화면 표시(vsync 대기처럼 프레임을 자연스럽게 기다리게 하는 것)가 없었음을
            /// 알립니다. update 안에서 부르고, 그 update 가 끝날 때만 효력이 있습니다.
            /// 그러면 update 는 끝에서 **다음 주기 작업 예정 시각과 이번 update 시작 + 1/60초 중
            /// 이른 쪽까지** 잡니다. 최소화 등으로 아무것도 표시하지 않을 때 tick 이 최대 속도로
            /// 도는 것을 막습니다. 웹은 rAF 가 속도를 정하므로 자지 않습니다.
            static void notifyNoPresent();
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
            Updatee(std::chrono::nanoseconds period = {}, int priority = 0);
        private:
            /// 주기 작업이면 dt 는 항상 period, 프레임 작업이면 실측 dt.
            /// 논리 시각이 필요하면 Updator::now().
            virtual void update(std::chrono::nanoseconds dt) = 0;

        private:
            UpdateSlot* internal;
    };
}

#endif // YR_UPDATE_H_
