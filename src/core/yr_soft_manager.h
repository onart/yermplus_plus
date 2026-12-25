#ifndef YR_SOFT_MANAGER_H_
#define YR_SOFT_MANAGER_H_

// 타입 지운 부품 저장소(spec-51 JR1). 크기·정렬·ops 표만으로 도는 컴포넌트 저장소이고, 해석 부품(spec-51) 타입마다 하나입니다.
// Manager<T, …>(yr_generic_update.h)와 같은 수거 패스·스케줄러·셀 풀 길을 타고 동작도 같게 씁니다 — 다른 점만 적습니다.
//
//   SoftManager::Ops ops;                    // 해석 런타임이 타입 기술에서 채움
//   ops.size = 24; ops.align = 8; ops.user = typeDesc;
//   ops.construct = …; ops.moveConstruct = …; ops.destroy = …; ops.update = …;
//   SoftManager* store = new SoftManager(ops, 0, 0, Reap::MarkCompact);   // 만든 쪽이 소유
//   SoftManager::Pointer p = store->add(e);
//   void* part = p.get();
//
// - 타입이 템플릿 인자가 아니라 런타임 값입니다. 주기·priority·수거 정책도 생성 때 값으로 받습니다(프로젝트 부품 표).
// - 수명은 만든 쪽이 정합니다(비어도 사라지지 않음). StageRegistry::Part::context 가 이것을 가리키므로 등록표보다 오래 살아야 합니다.
//   대신 스케줄러·수거 목록에서는 Manager 의 자멸·다시 만들기를 그대로 따릅니다(spec-51 JR6a — 맞대기가 찾은 update·수거 차례 어긋남):
//   만들 때는 어디에도 없고, 첫 add 에서 스케줄러(주기 작업)·수거 목록 끝에 오르며, tickAll·수거 패스 끝에 비어 있으면 둘에서 내려오고
//   남은 조각·묘비를 놓습니다. 그래서 부품 종류 사이의 update·reap 차례가 같은 장의 굽기 부품과 같습니다.
//   지우면 남은 Pointer 는 모두 비고(onDestroy 없이 값 소멸), 스케줄러·수거 목록에서 빠집니다.
// - ManagerManager::finalize 는 onDestroy 없이 비우고 스케줄러·수거 목록에서 뺍니다. 객체는 남고 지우는 것은 여전히 만든 쪽입니다
//   (그 뒤에 붙이지 마십시오).
// - 핸들 칸은 모든 SoftManager 가 셀 풀 하나(CellPool<SoftManager, Atomic::No>)를 나눠 씁니다. Atomic::Yes 는 없습니다.
// - 값은 조각(성장해도 안 움직임)에 크기·정렬대로 놓입니다. 주소는 Manager 와 같이 "다음 dense 변경 전까지" 유효합니다.
// - 원소를 옮길 때(SwapPop·Compact·MarkCompact 압축)는 Manager 의 이동 대입 꼴로 destroy(새 자리) 뒤 moveConstruct(새 자리, 옛 자리)이고,
//   옛 자리는 옮겨진 채 살아 있다가 다시 덮이거나 꼬리에서 destroy 됩니다(자리마다 늘 살아 있는 값 하나).
//   Mark 계열의 묘비 다시 짓기는 destroy 뒤 construct 입니다.
//
// 스레드: 전부 tick 스레드 전용입니다.

#include "yr_generic_update.h"

#include <cstddef>
#include <cstdint>

namespace yr {

    class SoftManager final : ManagedManager {
    public:
        class Cursor;
        /// 타입 기술. user 를 모든 함수에 넘깁니다(해석 런타임의 타입 기술 등). size·align·construct·moveConstruct·destroy 는 있어야 하고,
        /// update·onDestroy 는 없으면 nullptr 입니다.
        struct Ops {
            size_t size = 0;
            /// 2의 거듭제곱.
            size_t align = 1;
            void* user = nullptr;
            /// at 에 기본 생성.
            void (*construct)(void* user, void* at) = nullptr;
            /// from 의 값을 at 으로 옮겨 짓습니다(at 은 빈 자리). from 은 옮겨진 채 살아 있는 값으로 남습니다(나중에 destroy 나 다시 덮기).
            void (*moveConstruct)(void* user, void* at, void* from) = nullptr;
            void (*destroy)(void* user, void* at) = nullptr;
            /// Manager 의 T::update(size_t dt, const Entity&) 와 같음 — dt 는 ns, 고정 스텝이면 늘 그 주기.
            void (*update)(void* user, void* part, size_t dt, const Entity& e) = nullptr;
            /// 컴포넌트가 떨어질 때 한 번(제거든 엔티티 사망이든). 값 소멸 앞입니다.
            void (*onDestroy)(void* user, void* part, const Entity& e) = nullptr;
            /// update 한 번(tickAll)의 엔티티 루프 앞·뒤에 한 번씩(없으면 nullptr). update 가 없으면 부르지 않습니다. 해석 런타임이 단위의
            /// 저장소 잡기를 update 한 번에 한 번으로 묶음(spec-57 JO1).
            void (*tickBegin)(void* user) = nullptr;
            void (*tickEnd)(void* user) = nullptr;
            /// 있으면 update 대신 update 한 번에 한 번 불림: c.next 로 update 와 같은 차례·같은 규칙(그 자리에서 묘비를 건너뜀)으로 엔티티를
            /// 받아 돕니다. tickBegin·tickEnd 는 그 앞·뒤. 해석 런타임이 VM 에 update 한 번에 한 번 들어감(spec-57 JO4b).
            void (*updateAll)(void* user, Cursor& c, size_t dt) = nullptr;
        };

    private:
        using Pool = CellPool<SoftManager, Atomic::No>;
        using Cell = uint_ptr<Atomic::No, Pool>;
        static constexpr uint32_t INVALID = ~0u;

        /// 값 말고 슬롯의 나머지. 묘비 = cell 이 비고 e 도 빈 슬롯.
        struct Slot {
            Entity e;
            Cell cell;
            Slot(const Entity& owner, uint32_t pos) : e(owner), cell(pos) {}
        };

    public:
        /// updateAll 에 넘기는 차례. tickAll 의 루프와 같음 — 루프 앞 원소 수까지(그 동안 붙은 것은 다음 update 부터), 뗀 자리(묘비)는
        /// 부를 때 건너뜀. updateAll 안에서만 씁니다.
        class Cursor {
        public:
            /// 다음 엔티티의 값 자리와 엔티티(슬롯의 것 — 핸들 복사 없이, update 의 const Entity& 와 같은 수명). 끝이면 false.
            bool next(void** part, const Entity** e) {
                while (i_ < n_) {
                    const size_t i = i_++;
                    if (marks_ && !m_->slots[i].cell) { continue; }
                    *part = m_->valueAt(i);
                    *e = &m_->slots[i].e;
                    return true;
                }
                return false;
            }

        private:
            friend class SoftManager;
            Cursor(SoftManager* m, size_t n, bool marks) : m_(m), n_(n), marks_(marks) {}
            SoftManager* m_;
            size_t i_ = 0;
            size_t n_;
            bool marks_;
        };

        /// 컴포넌트 참조. Manager::Pointer 와 같음 — 역참조는 tick 스레드에서만, 주소는 다음 dense 변경 전까지.
        /// 저장소가 지워졌으면 빈 것으로 답합니다(지울 때 칸을 모두 무효로 돌림).
        class Pointer {
            friend class SoftManager;
        public:
            Pointer() noexcept : e(nullptr), p(nullptr), m(nullptr) {}
            /// 떨어진 컴포넌트면 nullptr.
            void* get() const noexcept {
                if (!p) { return nullptr; }
                const uint32_t pos = *p;
                if (pos == INVALID) { return nullptr; }
                return m->valueAt(pos);
            }
            explicit operator bool() const noexcept { return get() != nullptr; }
            const Entity& getEntity() const noexcept { return e; }
        private:
            Pointer(const Entity& owner, const Cell& c, const SoftManager* s) : e(owner), p(c), m(s) {}
            Entity e;
            Cell p;
            const SoftManager* m;
        };

        /// 진단용 수치. Manager::Stats 와 같은 뜻(exists 는 늘 참이라 없음).
        struct Stats {
            size_t live;
            size_t slots;
            size_t tombs;
        };

        /// ops 는 복사해 듭니다. periodMS 가 NEVER 면 update 를 부르지 않습니다(ops.update 가 있어도). ops 가 모자라면(필수 함수가 비거나
        /// align 이 2의 거듭제곱이 아님) 알리고 valid() 가 false 인 빈 저장소가 됩니다 — add 는 빈 Pointer.
        SoftManager(const Ops& ops, uint32_t periodMS_, int priority_, Reap reap);
        ~SoftManager();
        SoftManager(const SoftManager&) = delete;
        SoftManager& operator=(const SoftManager&) = delete;

        bool valid() const { return ok; }
        const Ops& ops() const { return ops_; }

        /// 있으면 기존 것을, 없으면 기본 생성해 붙인 것. 빈 핸들·죽은 엔티티·finalize 뒤에는 빈 Pointer.
        Pointer add(const Entity& owner);
        /// 없으면 빈 Pointer.
        Pointer get(const Entity& owner) const;
        void remove(const Entity& owner);
        /// 붙어 있는 컴포넌트마다 fn(user, part, 엔티티)를 dense 순으로 부릅니다. 도는 동안 원소를 옮기지 않습니다(tickAll 과 같은 규칙 —
        /// 그 동안의 제거는 끝에서, 추가는 다음 훑기부터 보임).
        void each(void (*fn)(void* user, void* part, const Entity& e), void* user);
        /// 잡기·놓기(짝으로, 겹쳐도 됨): 잡힌 동안은 tickAll·each 안과 같이 떼기가 조회에서만 빠지고(onDestroy 는 곧바로) 값 소멸·옮기기는
        /// 마지막 release 까지 미뤄집니다 — 그 동안 붙은 값의 주소가 그대로. 해석 런타임이 훅 하나 동안 단위의 저장소를 잡음(spec-51 JR5b-2).
        void hold() { ++busy; }
        void release() {
            --busy;
            settle();
        }
        /// 잡힌 동안 미룬 일(값 소멸·옮기기)이 있는지 — 있으면 마지막 release 가 치움.
        bool deferred() const { return !rebuildList.empty() || !pending.empty(); }
        Stats stats() const { return Stats{ live, slots.size(), tombs }; }

    private:
        struct Tick;
        friend struct Tick;

        void* valueAt(size_t pos) const {
            return valuePieces[pos >> pieceShift] + (pos & pieceMask) * stride;
        }

        void tickAll(Duration dt);
        void removeAt(uint32_t pos);
        void unmap(const Slot& s);
        void detach(uint32_t pos);
        void rebuild(uint32_t pos);
        void repair(uint32_t pos);
        void settle();
        void compactFrom(size_t from);
        /// 비었을 때 Manager::die 의 자리: 스케줄러·수거 목록에서 내려오고 묘비·조각을 놓음. busy 가 아닐 때만.
        void retire();

        void finalize() override;
        void reap(const detail::DeathList& deaths) override;
        void trim() override;

        Ops ops_;
        Reap policy;
        bool ok = false;
        bool finalized = false;
        Tick* tick = nullptr;               // periodMS != NEVER 이고 붙은 것이 있을 때만(Manager 의 Ticker 와 같은 수명)
        uint32_t periodMS = 0;
        int priority = 0;

        size_t stride = 0;                  // 값 하나의 자리(size 를 align 으로 올림, 0 이면 align)
        size_t pieceShift = 0;              // 조각 하나의 값 수 = 1 << pieceShift (약 16KiB)
        size_t pieceMask = 0;
        Piecewise<unsigned char*, 64> valuePieces;   // 조각 머리(align 경계). 자라기만 하고 trim 이 꼬리를 내림
        Piecewise<Slot, 256> slots;         // dense 의 값 말고 나머지(같은 자리)

        PtrMap<Cell> owning;
        Piecewise<Cell, 64> pending;
        Piecewise<uint32_t, 256> freeList;
        Piecewise<uint32_t, 64> rebuildList;
        size_t live = 0;
        size_t tombs = 0;
        uint32_t busy = 0;
    };
}

#endif // YR_SOFT_MANAGER_H_
