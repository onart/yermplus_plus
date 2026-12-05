#ifndef YR_TIMELINE_BEHAVIOR_H_
#define YR_TIMELINE_BEHAVIOR_H_

// 타임라인 ↔ 행동 트리(spec-41 TL3). 타임라인만 쓰는 쪽에 행동 트리가 끌려오지 않게 따로 둡니다.
//
// 블랙보드 묶기(TimelineBoard): 재생기의 지금 상태를 블랙보드 칸에 씁니다. 쓰기는 Blackboard::set 이라 감시 중단이 BT 를 깨웁니다.
//   board.bindValue(timeline, slot, valueSlot);   // 1 성분 트랙 → float 칸(트랙의 인스턴스가 안에 없으면 그대로)
//   board.bindEvent(id, countSlot);               // 그 id 의 사건(하위 것 포함)이 올 때마다 int32 칸 +1 — 값이 늘 바뀌어 매번 깨움.
//                                                 //   조건은 지난번 값과 견줘 새 사건을 압니다
//   board.bindClip(id, activeSlot);               // 그 id 의 클립이 어느 인스턴스에서든 하나라도 안이면 true
//   board.apply(player, agent->blackboard());     // update·play·seek 뒤에. 값 → 클립 → 사건(hits 순) 순서로 씀
//
// 재생 잎(TimelineLeaf): 타임라인을 타입에 박은 잎 상태입니다. 타임라인은 이름공간 범위(정적 저장)의 Timeline 이어야 합니다.
//   Timeline introTl;                             // 앱이 BT 를 시작하기 전에 TimelineBuilder 로 지음
//   struct Intro : TimelineLeaf<&introTl> {
//       void onEnter(const Entity& e) { timeline.bind<&Pos::v>(0, e.getComponent<Pos>()); board.bindEvent(7, hitCount); }
//   };
//   b.leaf<Intro>("intro");
//   - 붙은 순간이 0 입니다. 첫 tick 에서 play 하고(0 의 사건·클립이 이때 블랙보드에 들어감) 그 tick 의 dt 만큼 진행합니다.
//     onEnter 는 BT 를 걷는 도중이라 블랙보드에 쓰지 않습니다.
//   - tick 마다: player.update(dt) → 컴포넌트 칸 묶기(timeline.apply) → 블랙보드 묶기(board.apply).
//   - ONCE 는 끝에 닿은 tick 에 SUCCESS, 반복·왕복은 중단될 때까지 RUNNING.
//   - 뗄 때(끝·중단·엔티티 죽음) 클립 칸을 false 로 되돌립니다. 파생 타입이 onExit 를 두면 TimelineLeaf::onExit 를 불러야 합니다.
//   - 묶기는 잎이 붙을 때마다 새로 합니다(잎 상태는 붙을 때 새로 생김). 타임라인은 생성자가 이미 걸어 두어 onEnter 에서 bind 할 수 있습니다.
//   블랙보드는 그 엔티티의 BehaviorAgent 것입니다(tick 마다 찾음 — 없으면 블랙보드 묶기만 건너뜀).

#include <cstdint>

#include "yr_timeline.h"
#include "../core/yr_behavior.h"

namespace yr {

    /// 타임라인 → 블랙보드 칸 묶기. 이동만. tick 스레드 전용.
    class TimelineBoard {
    public:
        /// 1 성분 트랙을 float 칸에. slot 이 없거나 성분이 1 이 아니면 false.
        bool bindValue(const Timeline& timeline, uint32_t slot, BlackboardSlot<float> to) {
            const TimelineTrack* tr = timeline.slotTrack(slot);
            if (!tr || tr->components != 1) { return false; }
            values.pushBack(Value{ slot, to });
            return true;
        }
        /// 그 id 의 사건마다 int32 칸 +1.
        void bindEvent(uint32_t id, BlackboardSlot<int32_t> to) { events.pushBack(Event{ id, to }); }
        /// 그 id 의 클립이 하나라도 안이면 true(아니면 false).
        void bindClip(uint32_t id, BlackboardSlot<bool> to) { clips.pushBack(Clip{ id, to }); }
        void unbindAll() noexcept { values.clear(); events.clear(); clips.clear(); }
        uint32_t bindingCount() const noexcept { return uint32_t(values.size() + events.size() + clips.size()); }

        /// 재생기의 지금 값·클립·이번 hits 를 씁니다.
        void apply(const TimelinePlayer& player, Blackboard& board) const {
            for (size_t i = 0; i < values.size(); ++i) {
                float v[4];
                if (player.value(values[i].slot, v)) { board.set(values[i].to, v[0]); }
            }
            const Timeline* tl = player.timeline();
            for (size_t i = 0; i < clips.size(); ++i) {
                bool active = false;
                const uint32_t n = tl ? tl->instanceCount() : 0;
                for (uint32_t inst = 0; inst < n && !active; ++inst) {
                    const Array<TimelineClip>& cs = tl->instance(inst)->clips();
                    for (uint32_t c = 0; c < uint32_t(cs.size()); ++c) {
                        if (cs[c].id == clips[i].id && player.clipActive(inst, c)) { active = true; break; }
                    }
                }
                board.set(clips[i].to, active);
            }
            const Array<TimelineHit>& hits = player.hits();
            for (size_t h = 0; h < hits.size(); ++h) {
                if (hits[h].kind != TimelineHit::Kind::EVENT) { continue; }
                for (size_t i = 0; i < events.size(); ++i) {
                    if (events[i].id == hits[h].id) { board.set(events[i].to, board.get(events[i].to) + 1); }
                }
            }
        }
        /// 클립 칸을 모두 false 로(재생을 그만둘 때).
        void clear(Blackboard& board) const {
            for (size_t i = 0; i < clips.size(); ++i) { board.set(clips[i].to, false); }
        }

    private:
        struct Value { uint32_t slot; BlackboardSlot<float> to; };
        struct Event { uint32_t id; BlackboardSlot<int32_t> to; };
        struct Clip { uint32_t id; BlackboardSlot<bool> to; };
        Array<Value> values;
        Array<Event> events;
        Array<Clip> clips;
    };

    /// 타임라인 재생 잎 상태. 사용자 잎 타입이 상속합니다(b.leaf<Intro>()).
    template<const Timeline* TL>
    struct TimelineLeaf {
        /// 재생기 + 컴포넌트 칸 묶기.
        TimelineComponent timeline;
        /// 블랙보드 칸 묶기.
        TimelineBoard board;

        TimelineLeaf() { timeline.player.setTimeline(TL); }

        BehaviorStatus tick(uint64_t dtNs, const Entity& e) {
            Pointer<BehaviorAgent> agent = e.getComponent<BehaviorAgent>();
            if (!started) {
                started = true;
                timeline.player.play();
                if (agent) { board.apply(timeline.player, agent->blackboard()); }
            }
            timeline.player.update(dtNs);
            timeline.apply();
            if (agent) { board.apply(timeline.player, agent->blackboard()); }
            return timeline.player.finished() ? BehaviorStatus::SUCCESS : BehaviorStatus::RUNNING;
        }
        void onExit(const Entity& e, BehaviorStatus) {
            Pointer<BehaviorAgent> agent = e.getComponent<BehaviorAgent>();
            if (agent) { board.clear(agent->blackboard()); }
        }

    private:
        bool started = false;
    };
}

#endif // YR_TIMELINE_BEHAVIOR_H_
