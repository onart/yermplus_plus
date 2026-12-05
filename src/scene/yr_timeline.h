#ifndef YR_TIMELINE_H_
#define YR_TIMELINE_H_

// 타임라인(spec-41 TL1): 시간축 위에 사건·구간(클립)·값 트랙을 늘어놓고 dt(ns 정수)로 재생합니다.
//
// 정의(Timeline): TimelineBuilder 로 만드는 읽기 전용 평평한 배열입니다. 여러 재생기가 나눠 씁니다(재생기가 쓰는 동안 살아 있어야 함 —
// 감지하지 않음). 길이 L(ns, 0 보다 큼)과 반복 꼴(TimelineLoop) 하나를 가집니다.
//   사건    시각(0 ≤ t ≤ L)과 사용자 번호(id). 같은 시각은 넣은 순서.
//   클립    [시작, 끝)(시작 < 끝 ≤ L)과 id. 하위 타임라인을 가리키면 그 타임라인을 클립 안 시각(지금 − 시작)으로 재생합니다(하위의 반복
//           꼴대로 — 한 번이면 끝에 머묾). 하위는 이미 만든 Timeline 이라 순환이 생길 수 없고, 깊이는 MAX_DEPTH 까지.
//   값 트랙 성분 1~4 개(float·vec2·vec3·vec4·색). 키는 시각이 늘어나는 순서이고, 키마다 다음 키까지의 보간(계단·선형·에르미트)을
//           고릅니다. 에르미트는 키의 나가는 기울기와 다음 키의 들어오는 기울기(값/초)를 씁니다. 첫 키 앞은 첫 값, 마지막 키 뒤는 마지막 값.
//
// 재생기(TimelinePlayer): 받은 dt 로 시각을 옮기는 상태 기계입니다. 사건은 힙 없이 받는 쪽이 폴링합니다(SpriteAnimator 꼴, 사건마다
// 할당·콜백 없음) — update·play·seek 한 번 동안 일어난 일을 hits() 에 시간 순으로 모읍니다(하위 타임라인 것까지 한 목록).
//   시간    ns 정수. 속도는 16.16 고정소수 정수(SPEED_ONE = 1 배, 음수면 거꾸로), 1 ns 아래 나머지는 정수로 넘김 — 같은 dt 열이면
//           플랫폼·빌드가 달라도 같은 시각·같은 hits 열입니다(값 트랙의 float 보간만 같은 빌드·같은 기계 선).
//   사건    재생 머리가 닿는 순간에 냅니다: 앞으로는 (이전, 지금], 거꾸로는 [지금, 이전). 떠날 때는 다시 내지 않습니다.
//           그래서 update 가 끝나는 바로 그 시각의 사건은 그 update 에만 나오고 다음 update 에는 나오지 않습니다(같은 dt 열이면 같은
//           나눔). 시각 0 의 사건은 play() 에서 나옵니다.
//   클립    앞으로 갈 때는 [시작, 끝), 거꾸로 갈 때는 (시작, 끝] 안에 있으면 안에 있음입니다. 들어가면 ENTER, 나오면 EXIT — 거꾸로는 끝
//           쪽에서 들어가 시작 쪽에서 나옵니다. 한 update 에 통째로 지나간 클립도 ENTER·EXIT 둘 다 냅니다. 하위 클립이 나오면 그 안의
//           열린 클립도 모두 EXIT 합니다.
//   같은 순간 순서: 나오는 클립의 하위 것 → EXIT → 사건 → ENTER → 들어가는 클립의 하위 것(앞뒤 같음). 같은 순간에 들어갔다
//           나오는 클립(0 길이 통과)은 ENTER → 하위 것 → EXIT.
//   반복    REPEAT 는 끝(L)과 처음(0)이 같은 순간이라 그 순간에 L 의 사건과 0 의 사건을 둘 다 냅니다. PINGPONG 은 양 끝을 한 번씩.
//           한 update 의 이동이 한 바퀴(PINGPONG 은 왕복)의 두 배를 넘으면 가운데 바퀴를 접고 그 수를 skippedLoops() 로 줍니다
//           (하위 타임라인도 같은 규칙으로 접되 수는 세지 않음).
//   seek    seek(t, true) 는 지금 자리에서 t 까지 곧장(바퀴를 돌지 않고) 지나며 사건·클립을 냅니다. seek(t, false) 는 소리 없이 옮깁니다.
//
// 컴포넌트(TimelineComponent, 윗단, TL2): 재생기(player)와 묶기 목록을 듭니다. Manager 가 주는 dt 로 재생한 뒤 묶은 트랙 값을 대상
// 컴포넌트 칸에 씁니다. 묶기 = bind<&T::칸>(slot, Manager<T>::Pointer) — 칸은 float 1~4 개 꼴(float·vec2·vec3·vec4 등)이고 트랙
// 성분 수와 같아야 합니다. 같은 칸에 여럿 묶으면 묶은 순서대로 덮어씁니다(엔진이 섞지 않음). 트랙의 인스턴스가 안에 있지 않으면(하위
// 클립 밖) 칸을 그대로 두고, 대상이 떨어졌으면 건너뜁니다. 대상보다 먼저 돌려면 Manager 우선순위를 대상보다 작게 두십시오.
// W(BT) 재생 잎·블랙보드 묶기는 yr_timeline_behavior.h(TL3), JSON 애셋은 yr_timeline_asset.h(TL4).
//
// 이름(TL4): id 는 아무 uint32 나 되지만, 이름을 쓰려면 timelineId("hit")(이름의 32 비트 FNV-1a) 로 — JSON 애셋도 같은 셈이라
// 코드 빌더·애셋·하위 타임라인 어디서나 같은 이름이면 같은 id 입니다. 트랙의 slot 은 Timeline::findSlot(id).

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include "../core/yr_array.h"
#include "../core/yr_unique_ptr.h"

namespace yr {

    class Entity;
    class Timeline;

    /// 반복 꼴.
    enum class TimelineLoop : uint8_t {
        ONCE,
        REPEAT,
        PINGPONG,
    };

    /// 키에서 다음 키까지의 보간.
    enum class TimelineInterp : uint8_t {
        STEP,
        LINEAR,
        HERMITE,
    };

    struct TimelineEvent {
        uint64_t timeNs = 0;
        uint32_t id = 0;
    };

    struct TimelineClip {
        uint64_t startNs = 0, endNs = 0;
        uint32_t id = 0;
        /// 하위 타임라인(없으면 nullptr).
        const Timeline* sub = nullptr;
        /// 하위가 있을 때: 이 타임라인의 인스턴스 번호에 더하면 하위의 인스턴스 번호(전위 번호), 이 타임라인의 slot 에 더하면 하위
        /// 트랙 0 번의 slot.
        uint32_t instanceOffset = 0, slotOffset = 0;
    };

    struct TimelineTrack {
        uint32_t id = 0;
        uint32_t components = 0;
        uint32_t firstKey = 0, keyCount = 0;
    };

    struct TimelineKey {
        uint64_t timeNs = 0;
        TimelineInterp interp = TimelineInterp::LINEAR;
        float value[4] = {};
        /// 에르미트 기울기(값/초). 들어오는 것은 앞 키가 에르미트일 때, 나가는 것은 이 키가 에르미트일 때 씀.
        float inTangent[4] = {};
        float outTangent[4] = {};
    };

    /// 이름의 id(32 비트 FNV-1a, 바이트 단위). JSON 애셋의 이름도 이 셈입니다.
    constexpr uint32_t timelineId(const char* name, size_t length) noexcept {
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < length; ++i) { h = (h ^ uint8_t(name[i])) * 16777619u; }
        return h;
    }
    /// 0 으로 끝나는 이름의 id.
    constexpr uint32_t timelineId(const char* name) noexcept {
        size_t n = 0;
        while (name[n]) { ++n; }
        return timelineId(name, n);
    }

    class Timeline {
    public:
        static constexpr uint32_t NONE = UINT32_MAX;
        /// 하위 타임라인 깊이 한도(맨 위 = 0).
        static constexpr uint32_t MAX_DEPTH = 16;

        Timeline() = default;
        Timeline(Timeline&&) noexcept = default;
        Timeline& operator=(Timeline&&) noexcept = default;
        Timeline(const Timeline&) = delete;
        Timeline& operator=(const Timeline&) = delete;

        uint64_t length() const noexcept { return lengthNs_; }
        TimelineLoop loop() const noexcept { return loop_; }
        /// 시각 순(같은 시각은 넣은 순서).
        const Array<TimelineEvent>& events() const noexcept { return events_; }
        /// 넣은 순서.
        const Array<TimelineClip>& clips() const noexcept { return clips_; }
        const Array<TimelineTrack>& tracks() const noexcept { return tracks_; }
        const Array<TimelineKey>& keys() const noexcept { return keys_; }
        /// 이 타임라인과 하위 전부의 인스턴스 수(자기 1 + 하위 클립마다 그 하위의 수).
        uint32_t instanceCount() const noexcept { return instanceCount_; }
        /// 이 타임라인과 하위 전부의 트랙 수(slot 은 자기 트랙 먼저, 그다음 하위 클립 순서로 펼침).
        uint32_t slotCount() const noexcept { return slotCount_; }
        /// 하위 깊이(하위 없으면 0).
        uint32_t depth() const noexcept { return depth_; }
        /// 인스턴스 번호의 타임라인. 범위 밖은 nullptr.
        const Timeline* instance(uint32_t index) const noexcept;
        /// slot 의 트랙(하위 것이면 그 하위 정의의 트랙). 범위 밖은 nullptr.
        const TimelineTrack* slotTrack(uint32_t slot) const noexcept;
        /// id 가 같은 첫 트랙의 slot(펼친 순서 — 자기 트랙 먼저, 그다음 하위 클립 순서). 없으면 NONE.
        uint32_t findSlot(uint32_t trackId) const noexcept;

    private:
        friend class TimelineBuilder;
        uint64_t lengthNs_ = 0;
        TimelineLoop loop_ = TimelineLoop::ONCE;
        uint32_t instanceCount_ = 0, slotCount_ = 0, depth_ = 0;
        Array<TimelineEvent> events_;
        Array<TimelineClip> clips_;
        Array<TimelineTrack> tracks_;
        Array<TimelineKey> keys_;
    };

    /// 정의를 쌓아 build 로 Timeline 을 만듭니다. 처음 난 잘못을 기억했다가 build 가 돌려줍니다(그 뒤 넣는 것은 무시).
    class TimelineBuilder {
    public:
        enum class Result : uint32_t {
            OK,
            /// 길이가 0.
            LENGTH,
            /// 사건·클립·키의 시각이 [0, L] 밖.
            TIME,
            /// 클립 시작 ≥ 끝.
            CLIP_RANGE,
            /// 하위가 비었거나(길이 0) 깊이가 MAX_DEPTH 를 넘음.
            SUB,
            /// 트랙 성분 수가 1~4 밖.
            COMPONENTS,
            /// 없는 트랙에 키.
            TRACK,
            /// 키 시각이 앞 키보다 크지 않음.
            KEY_ORDER,
            /// 키가 없는 트랙.
            NO_KEYS,
            /// 모르는 보간.
            INTERP,
            /// 모르는 반복 꼴.
            LOOP,
        };

        TimelineBuilder(uint64_t lengthNs, TimelineLoop loop);

        /// 사건(시각 순으로 끼움). 돌려주는 값은 없음 — 사건 번호는 build 뒤 events() 순서.
        void event(uint64_t timeNs, uint32_t id);
        /// 클립(sub 가 있으면 하위 타임라인). 클립 번호는 넣은 순서.
        void clip(uint64_t startNs, uint64_t endNs, uint32_t id, const Timeline* sub = nullptr);
        /// 트랙. 트랙 번호(넣은 순서)를 돌려줍니다.
        uint32_t track(uint32_t id, uint32_t components);
        /// 키. value 는 트랙 성분 수만큼, 기울기는 nullptr 이면 0.
        void key(uint32_t track, uint64_t timeNs, const float* value, TimelineInterp interp,
                 const float* inTangent = nullptr, const float* outTangent = nullptr);

        /// 만듭니다(한 번만 — 만든 뒤 빌더는 비어 있음). 실패하면 out 은 그대로.
        Result build(Timeline* out);

    private:
        Result error = Result::OK;
        Timeline t;
        Array<Array<TimelineKey>> trackKeys;
    };

    /// 한 번의 update·play·seek 에서 일어난 일 하나.
    struct TimelineHit {
        enum class Kind : uint8_t { EVENT, ENTER, EXIT };
        Kind kind = Kind::EVENT;
        /// 그 인스턴스의 시각이 움직인 방향(+1 앞, −1 거꾸로).
        int8_t direction = 1;
        /// 0 = 맨 위, 하위는 전위 번호(Timeline::instance 로 정의를 찾음).
        uint32_t instance = 0;
        /// 그 인스턴스 정의의 events()(EVENT) 또는 clips()(ENTER·EXIT) 번호.
        uint32_t index = 0;
        uint32_t id = 0;
    };

    namespace detail {
        /// TimelinePlayer 가 한 번의 update·play·seek 동안 모으는 hits 와 그 정렬 열쇠(같은 순간 순서 문맥 포함).
        class TimelineHitList {
        public:
            Array<TimelineHit> hits;
            /// 깊이 d 인스턴스의 호스트 클립이 이번에 들어간·나간 정렬 거리(없으면 ~0). 0 번은 쓰지 않음.
            uint64_t hostEnter[Timeline::MAX_DEPTH + 1] = {};
            uint64_t hostExit[Timeline::MAX_DEPTH + 1] = {};

            void clear() noexcept { hits.clear(); keys.clear(); }
            /// at = 이번 이동의 시작에서 잰 맨 위 거리(ns), own = 같은 순간 자기 순서(EXIT 1·EVENT 2·ENTER 3·0 길이 통과 EXIT 5).
            void emit(TimelineHit::Kind kind, int8_t direction, uint32_t instance, uint32_t index, uint32_t id,
                      uint64_t at, uint32_t depth, uint32_t own);
            /// (거리, 같은 순간 순서, 낸 순서)로 정렬합니다.
            void sort();

        private:
            struct Key { uint64_t at, rank; uint32_t hit; };
            Array<Key> keys, scratch;
            Array<TimelineHit> moved;
        };
    }

    /// 재생기(아래층). 이동만(복사 없음). tick 스레드 전용.
    class TimelinePlayer {
    public:
        static constexpr int32_t SPEED_ONE = 1 << 16;

        /// 타임라인을 바꿉니다(처음 자리, hits 비움, 아무것도 내지 않음). play 전에는 update·seek 가 아무것도 하지 않습니다.
        void setTimeline(const Timeline* timeline);
        const Timeline* timeline() const noexcept { return tl; }

        /// 처음부터 재생합니다: 속도가 0 이상이면 0, 음수면 L 에서. 이미 재생 중이었으면 안에 있던 클립을 먼저 EXIT 하고,
        /// 그 자리의 사건·클립 ENTER 를 냅니다.
        void play();
        /// 시각 t 로 옮깁니다(REPEAT 은 L 로 나눈 나머지, 그 밖은 L 로 자름). emit 이면 곧장 지나며 냅니다. PINGPONG 은 반 바퀴를 그대로 둠.
        void seek(uint64_t timeNs, bool emit);
        void pause() noexcept { paused = true; }
        void resume() noexcept { paused = false; }
        bool isPaused() const noexcept { return paused; }
        /// 16.16 고정소수(SPEED_ONE = 1 배, 음수 = 거꾸로). 부호가 바뀌면 나머지를 버림.
        void setSpeed(int32_t speed) noexcept;
        int32_t speed() const noexcept { return speed_; }

        /// dt(ns)만큼 진행합니다. hits·skippedLoops 는 매번 새로 씁니다.
        void update(uint64_t dtNs);

        // ---- 상태 질의 ----
        /// 맨 위 시각(REPEAT 은 [0, L)).
        uint64_t time() const noexcept;
        /// ONCE 가 움직이는 쪽 끝에 닿음.
        bool finished() const noexcept { return done; }
        const Array<TimelineHit>& hits() const noexcept { return list.hits; }
        uint32_t skippedLoops() const noexcept { return skipped; }
        /// 인스턴스의 지금 시각. 재생 전이거나 그 인스턴스(또는 조상)의 클립이 안에 있지 않으면 false.
        bool instanceTime(uint32_t instance, uint64_t* timeNs) const;
        /// 인스턴스의 클립이 안에 있음(조상까지).
        bool clipActive(uint32_t instance, uint32_t clip) const;
        /// slot 의 지금 값(성분 수만큼 out 에). 재생 전이거나 그 트랙의 인스턴스가 안에 있지 않으면 false(out 그대로).
        bool value(uint32_t slot, float* out) const;

    private:
        const Timeline* tl = nullptr;
        uint64_t t = 0;          // 맨 위 지역 시각 [0, L]
        uint8_t phase = 0;       // PINGPONG: 0 = 앞 반 바퀴, 1 = 뒤 반 바퀴
        int8_t lastDir = 1;      // 마지막으로 움직인 지역 방향
        int32_t speed_ = SPEED_ONE;
        uint32_t carry = 0;      // 속도를 곱한 dt 의 1 ns 아래 나머지(16 비트)
        bool started = false;
        bool paused = false;
        bool done = false;
        uint32_t skipped = 0;
        detail::TimelineHitList list;

        /// 인스턴스 하나를 rem(ns, 그 인스턴스의 펼친 시간)만큼 udir 쪽으로 움직입니다(하위 클립은 되부름).
        /// enter 면 그 자리에 막 들어온 것(그 자리의 사건·클립을 냄), exitAtEnd 면 끝에서 열린 클립을 모두 닫음. at 은 정렬 거리.
        void advance(const Timeline& def, uint32_t instance, uint32_t depth, uint64_t* time, uint8_t* ph, int8_t* dir,
                     uint64_t rem, int8_t udir, bool enter, bool exitAtEnd, uint64_t at);
    };

    namespace detail {
        /// 묶기 하나(대상 칸에 값 쓰기 — 묶기마다 가상 호출 1회).
        class TimelineBindingBase {
        public:
            uint32_t slot = 0;
            virtual ~TimelineBindingBase() = default;
            /// 대상 칸에 씁니다(대상이 떨어졌으면 아무것도).
            virtual void write(const float* value) = 0;
        };

        template<class M> struct TimelineField;
        template<class T, class F> struct TimelineField<F T::*> {
            using Owner = T;
            using Field = F;
        };

        template<auto Member, class Ptr>
        class TimelineBinding final : public TimelineBindingBase {
        public:
            using Field = typename TimelineField<decltype(Member)>::Field;
            explicit TimelineBinding(const Ptr& p) : target(p) {}
            void write(const float* value) override {
                auto* owner = target.operator->();
                if (!owner) { return; }
                float* f = reinterpret_cast<float*>(&(owner->*Member));
                for (size_t i = 0; i < sizeof(Field) / sizeof(float); ++i) { f[i] = value[i]; }
            }
        private:
            Ptr target;
        };
    }

    /// 재생기 + 묶기(윗단 컴포넌트). Manager<TimelineComponent, 0, 우선순위> 로 붙이면 update 가 dt(ns)를 줍니다. 엔티티 없이 쓰면
    /// 앱이 player 를 진행하고 apply 를 부릅니다.
    class TimelineComponent {
    public:
        TimelinePlayer player;

        /// slot 의 트랙을 대상 칸에 묶습니다. 타임라인이 없거나 slot 이 없거나 성분 수가 칸과 다르면 false. 타임라인을 바꾸면 다시 묶으십시오.
        template<auto Member, class Ptr>
        bool bind(uint32_t slot, const Ptr& target) {
            using Field = typename detail::TimelineField<decltype(Member)>::Field;
            static_assert(std::is_trivially_copyable_v<Field> && alignof(Field) >= alignof(float) && sizeof(Field) % sizeof(float) == 0
                          && sizeof(Field) >= sizeof(float) && sizeof(Field) <= 4 * sizeof(float), "칸은 float 1~4 개 꼴");
            const Timeline* t = player.timeline();
            const TimelineTrack* tr = t ? t->slotTrack(slot) : nullptr;
            if (!tr || tr->components != sizeof(Field) / sizeof(float)) { return false; }
            UniquePtr<detail::TimelineBindingBase> b(new detail::TimelineBinding<Member, Ptr>(target));
            b->slot = slot;
            bindings.pushBack(static_cast<UniquePtr<detail::TimelineBindingBase>&&>(b));
            return true;
        }
        void unbindAll() noexcept { bindings.clear(); }
        uint32_t bindingCount() const noexcept { return uint32_t(bindings.size()); }
        /// 묶은 순서대로 지금 값을 씁니다(play·seek 뒤 손으로 부를 때).
        void apply();
        /// player.update(dt) 뒤 apply.
        void update(size_t dtNs, const Entity&);

    private:
        Array<UniquePtr<detail::TimelineBindingBase>> bindings;
    };
}

#endif
