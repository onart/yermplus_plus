#ifndef YR_GENERIC_UPDATE_H_
#define YR_GENERIC_UPDATE_H_

#include "yr_engine_dll.h"
#include "yr_mutex.h"
#if defined(YR_ENGINE_DLL)
#include <typeinfo>
#endif
#include "yr_piecewise.h"
#include "yr_ptrmap.h"
#include "yr_shared.h"
#include "yr_tmp.h"
#include "yr_type_id.h"
#include "yr_update.h"
#include "yr_update_priority.h"
#include "yr_update_profile.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace yr {

    /// 참조 계수를 원자로 할지 고르는 정책. 기본은 단일 스레드용입니다.
    enum class Atomic { No, Yes };

    /// uint_ptr 가 가리키는 칸의 풀.
    ///
    /// Tag 마다 별개의 정적 인스턴스가 생깁니다. Manager 가 자기 자신을 Tag 로 넘기면
    /// **타입별 풀**이 되고, 한 타입의 칸이 한 덩어리에 모여 역참조 지역성이 좋아집니다.
    /// 풀은 Manager 인스턴스보다 오래 삽니다 - 컴포넌트가 사라져도 칸은 보유자가 있는 한
    /// 살아 있어야 하므로, 인스턴스와 수명을 묶으면 댕글링입니다.
    ///
    /// 블록은 blockBytes 경계에 정렬해 잡습니다. 그래서 셀 포인터를 마스킹하면 바로
    /// 자기 블록 머리가 나오고, 해제가 O(1) 이면서 **셀에 부가 정보가 붙지 않습니다.**
    /// 빈 칸의 연결 리스트도 칸 안의 value 를 재사용하므로 추가 메모리가 0 입니다.
    ///
    /// Atomic::Yes 면 풀 자체도 잠급니다. 마지막 참조를 놓는 스레드가 곧 반납하는
    /// 스레드라서, free list 가 tick 스레드 전용이라고 가정할 수 없습니다.
    /// Atomic::No 면 잠금 타입이 빈 구조체라 코드가 남지 않습니다.
    template<class Tag, Atomic atomic, size_t blockBytes = 4096>
    class CellPool {
        static_assert(blockBytes >= 64 && (blockBytes & (blockBytes - 1)) == 0,
                      "blockBytes 는 2의 거듭제곱이어야 합니다(포인터 마스킹으로 블록을 찾습니다)");
    public:
        static constexpr Atomic ATOMIC = atomic;

        using RefCount = std::conditional_t<atomic == Atomic::Yes, std::atomic<uint32_t>, uint32_t>;

        /// 비어 있을 때 value 는 같은 블록 안의 다음 빈 칸 번호입니다.
        struct Cell {
            RefCount refCount;
            uint32_t value;
        };

    private:
        static constexpr uint32_t NONE = ~uint32_t(0);

        struct Header {
            uint32_t freeHead;    // 블록 안 칸 번호. NONE 이면 빈 칸 없음
            uint32_t freeCount;
            uint32_t index;       // 블록 표에서의 위치
            uint32_t reserved;
        };

    public:
        /// 블록 하나에 들어가는 칸 수.
        static constexpr size_t CELLS = (blockBytes - sizeof(Header)) / sizeof(Cell);
        static_assert(CELLS >= 2, "blockBytes 가 너무 작습니다");

        static CellPool& instance() {
#if defined(YR_ENGINE_DLL)
            // 동적 꼴(spec-17 T5): 모듈마다 갈라지지 않게 엔진의 이름 표 칸에 한 벌(모듈마다 첫 호출 한 번 찾음)
            static CellPool* const p = [] {
                void** slot = detail::sharedSlot(typeid(CellPool).name());
                if (!*slot) { *slot = new CellPool; }
                return static_cast<CellPool*>(*slot);
            }();
            return *p;
#else
            static CellPool p;
            return p;
#endif
        }

        Cell* alloc(uint32_t value) {
            LockGuard<Mutex> _(mtx);
            const size_t n = blocks.size();
            while (lowHint < n && headerAt(lowHint)->freeCount == 0) { ++lowHint; }
            if (lowHint >= n) { addBlock(); lowHint = blocks.size() - 1; }

            Header* h = headerAt(lowHint);
            Cell* base = cellsOf(h);
            const uint32_t i = h->freeHead;
            Cell* c = base + i;
            h->freeHead = c->value;
            --h->freeCount;

            setRef(*c, 1);
            c->value = value;

            if (++live > peak) { peak = live; }
            return c;
        }

        void free(Cell* c) {
            LockGuard<Mutex> _(mtx);
            Header* h = headerOf(c);
            const uint32_t i = static_cast<uint32_t>(c - cellsOf(h));
            c->value = h->freeHead;
            h->freeHead = i;
            ++h->freeCount;
            if (h->index < lowHint) { lowHint = h->index; }
            --live;
        }

        /// 창 안의 최대 사용량을 고수위로 보고, 현재 용량과의 차이(잉여)의 절반을
        /// 반납합니다. 반납은 **완전히 빈 블록**만, 그것도 뒤에서부터입니다.
        /// 낮은 블록부터 할당하므로 빈 블록은 자연히 뒤로 몰립니다.
        /// 창은 호출자가 끊습니다 - 10초 주기 Updatee 가 부르는 것을 전제로 합니다.
        ///
        /// 절반은 **블록 단위로 올림**합니다. 내림이면 잉여가 블록 하나일 때 0 이 되어 마지막
        /// 블록이 영영 남습니다. 올림이면 쓰지 않는 풀은 창마다 반씩 줄어 결국 전부 내려갑니다.
        void trim() {
            LockGuard<Mutex> _(mtx);
            const size_t cap = blocks.size() * CELLS;
            if (cap > peak) {
                size_t give = ((cap - peak) / CELLS + 1) / 2;
                while (give && !blocks.empty() && headerAt(blocks.size() - 1)->freeCount == CELLS) {
                    dropLastBlock();
                    --give;
                }
                blocks.shrink();   // 블록 표도. 비었으면 전부 내려갑니다
            }
            peak = live;   // 다음 창 시작
        }

        // 진단용. 잠그지 않으므로 Atomic::Yes 에서는 근사치입니다.
        size_t liveCells() const { return live; }
        size_t capacityCells() const { return blocks.size() * CELLS; }
        size_t blockCount() const { return blocks.size(); }
        size_t peakCells() const { return peak; }

        static void setRef(Cell& c, uint32_t v) {
            if constexpr (atomic == Atomic::Yes) { c.refCount.store(v, std::memory_order_relaxed); }
            else { c.refCount = v; }
        }

        CellPool(const CellPool&) = delete;
        CellPool& operator=(const CellPool&) = delete;

    private:
        struct NullMutex { void lock() noexcept {} void unlock() noexcept {} };
        using Mutex = std::conditional_t<atomic == Atomic::Yes, yr::Mutex, NullMutex>;

        CellPool() = default;

        /// 살아 있는 칸이 남아 있으면 해제하지 않습니다. 종료 순서에 따라 보유자가
        /// 풀보다 늦게 죽을 수 있는데, 그때 해제된 블록을 만지느니 새는 편이 낫습니다.
        ~CellPool() {
            if (live != 0) { return; }
            while (!blocks.empty()) { dropLastBlock(); }
        }

        static Cell* cellsOf(Header* h) {
            return reinterpret_cast<Cell*>(reinterpret_cast<char*>(h) + sizeof(Header));
        }
        static Header* headerOf(Cell* c) {
            return reinterpret_cast<Header*>(reinterpret_cast<uintptr_t>(c) & ~static_cast<uintptr_t>(blockBytes - 1));
        }
        Header* headerAt(size_t b) { return static_cast<Header*>(blocks[b]); }

        void addBlock() {
            void* raw = ::operator new(blockBytes, std::align_val_t{ blockBytes });
            Header* h = static_cast<Header*>(raw);
            h->freeHead = 0;
            h->freeCount = static_cast<uint32_t>(CELLS);
            h->index = static_cast<uint32_t>(blocks.size());
            h->reserved = 0;

            Cell* base = cellsOf(h);
            for (size_t i = 0; i < CELLS; ++i) {
                ::new (static_cast<void*>(base + i)) Cell{ {}, static_cast<uint32_t>(i + 1) };
            }
            base[CELLS - 1].value = NONE;

            blocks.emplace_back(raw);
        }

        void dropLastBlock() {
            void* raw = blocks.back();
            blocks.pop_back();
            ::operator delete(raw, std::align_val_t{ blockBytes });
            if (lowHint > blocks.size()) { lowHint = blocks.size(); }
        }

        // 블록 표. 늘어나도 블록 자체는 움직이지 않습니다.
        Mutex mtx;
        Piecewise<void*, 64> blocks;
        size_t lowHint = 0;   // 빈 칸이 있는 최저 블록 후보
        size_t live = 0;
        size_t peak = 0;      // 이번 창의 최대 사용량
    };

    /// 특정 Manager 에 묶이지 않은 uint_ptr 가 쓰는 기본 풀의 Tag.
    struct DefaultCellPoolTag {};

    /// 공유되는 uint32_t 칸 하나.
    ///
    /// 존재 이유는 컴포넌트 배열이 재배열될 때 **그 원소를 가리키는 모든 보유자가
    /// 같은 칸을 보게** 하는 것입니다. 재배열하는 쪽이 칸에 새 인덱스를 써 넣으면
    /// 보유자들이 별도 조회 없이 따라옵니다.
    ///
    /// 복사·이동·해제는 Shared 가 맡고, 카운터는 칸 안에 있습니다(풀이 alloc 때 1 로 맞춤).
    /// Atomic::Yes 면 **보유·복사·소멸을 어느 스레드에서든** 할 수 있습니다.
    /// 값(`*p`)의 읽기/쓰기는 그래도 소유 스레드 전용입니다 - 칸의 value 는 평범한
    /// uint32_t 이고 재배열하는 쪽이 거기에 씁니다.
    ///
    /// 라이브러리 내부 전용입니다. 응용단에 노출되지 않습니다.
    template<Atomic atomic = Atomic::No, class Pool = CellPool<DefaultCellPoolTag, atomic>>
    class uint_ptr : public Shared<uint_ptr<atomic, Pool>, typename Pool::Cell*> {
        static_assert(Pool::ATOMIC == atomic, "풀과 uint_ptr 의 Atomic 정책이 다릅니다");
        using Cell = typename Pool::Cell;
        using Base = Shared<uint_ptr, Cell*>;
        friend Base;

    public:
        static constexpr Atomic ATOMIC = atomic;
        static constexpr Cell* NONE = nullptr;
        using pool_type = Pool;

        /// 새 칸을 만듭니다. 암묵 변환이 열려 있으므로, uint_ptr 를 받는 자리에 정수를
        /// 넘기면 **공유되지 않는 새 칸**이 조용히 생깁니다. 내부 전용이라 그대로 둡니다.
        uint_ptr(uint32_t value) : Base(Pool::instance().alloc(value)) {}
        /// 빈 핸들. 칸을 만들지 않습니다.
        uint_ptr(std::nullptr_t) noexcept {}

        /// 칸이 없으면(reset 이나 이동 후) 정의되지 않습니다. 핫 경로라 검사하지 않습니다.
        uint32_t& operator*() noexcept { return this->get()->value; }
        const uint32_t& operator*() const noexcept { return this->get()->value; }

        /// 같은 칸을 가리키는가.
        bool operator==(const uint_ptr& o) const noexcept { return this->get() == o.get(); }
        bool operator!=(const uint_ptr& o) const noexcept { return this->get() != o.get(); }

    private:
        // 증가는 relaxed, 감소는 acq_rel. 마지막 하나를 본 스레드만 반납합니다(Shared 가 disposeValue 를 부름).
        uint32_t retainOwner() {
            if constexpr (atomic == Atomic::Yes) { return this->get()->refCount.fetch_add(1, std::memory_order_relaxed) + 1; }
            else { return ++this->get()->refCount; }
        }
        uint32_t dropOwner() {
            if constexpr (atomic == Atomic::Yes) { return this->get()->refCount.fetch_sub(1, std::memory_order_acq_rel) - 1; }
            else { return --this->get()->refCount; }
        }
        /// 진단용(useCount). Atomic::Yes 에서는 읽는 순간의 값일 뿐입니다.
        uint32_t countOwners() const {
            if constexpr (atomic == Atomic::Yes) { return this->get()->refCount.load(std::memory_order_relaxed); }
            else { return this->get()->refCount; }
        }
        void disposeValue() { Pool::instance().free(this->get()); }
    };

    // =====================================================================
    // Entity / ScopedEntity
    // =====================================================================

    class Entity;

    /// 컴포넌트 제거 후 dense 배열을 어떻게 메울지.
    ///
    /// |               | 제거 비용 | 순서 | 인덱스 안정성       | 순회 분기 |
    /// |---------------|-----------|------|---------------------|-----------|
    /// | SwapPop       | O(1)      | 파괴 | 제거마다 1개 변경   | 없음      |
    /// | MarkCompact   | 상각 O(1) | 보존 | 압축 시 변경        | 있음      |
    /// | MarkOnly      | O(1)      | 보존 | **영구 불변**       | 있음      |
    /// | Compact       | O(N)      | 보존 | 제거마다 변경       | 없음      |
    enum class Reap { SwapPop, MarkCompact, MarkOnly, Compact };

    /// Manager 의 periodMS 매직값. Updatee 를 등록하지 않습니다(T::update 가 불리지 않음).
    constexpr uint32_t NEVER = ~0u;

    template<class T, uint32_t periodMS = 0, int priority = 0,
             Reap reap = Reap::MarkCompact, Atomic atomic = Atomic::No>
    class Manager;


    namespace detail {
        /// addComponent<X>() 의 X 가 Manager 특수화면 그대로, 아니면 컴포넌트 타입으로 보고
        /// Manager 를 만듭니다. `e.addComponent<Particles>()` 처럼 별칭을 넘길 수 있게 합니다.
        template<class T, uint32_t periodMS, int priority, Reap reap, Atomic atomic>
        struct ManagerFor { using type = Manager<T, periodMS, priority, reap, atomic>; };

        template<class T, uint32_t P0, int Pr0, Reap R0, Atomic A0,
                 uint32_t periodMS, int priority, Reap reap, Atomic atomic>
        struct ManagerFor<Manager<T, P0, Pr0, R0, A0>, periodMS, priority, reap, atomic> {
            static_assert(periodMS == 0 && priority == 0 && reap == Reap::MarkCompact && atomic == Atomic::No,
                          "Manager 를 직접 넘길 때는 나머지 템플릿 인자를 주지 마십시오");
            using type = Manager<T, P0, Pr0, R0, A0>;
        };

        template<class T, uint32_t periodMS, int priority, Reap reap, Atomic atomic>
        using PointerFor = typename ManagerFor<T, periodMS, priority, reap, atomic>::type::Pointer;
    }

    namespace detail {
        struct EntityPoolTag {};
        /// 엔티티 블록도 {refCount, uint32_t} 라 셀 풀과 uint_ptr 를 그대로 씁니다. 칸 값은 flags.
        /// Entity 의 참조 계수는 정책과 무관하게 **항상 원자**입니다.
        using EntityPool = CellPool<EntityPoolTag, Atomic::Yes>;

        enum EntityFlags : uint32_t { ENTITY_ALIVE = 1u << 0 };

        /// 라이브러리 내부가 Entity 의 블록에 닿는 통로. Manager 가 조회 키로 씁니다.
        struct EntityInternal;

        /// 죽은 엔티티 목록. 강한 참조로 들고 있어 수거 패스가 소비할 때까지 블록이 살아 있습니다.
        using DeathList = Piecewise<Entity, 256>;
        void pushDeath(const Entity& e);
    }

    /// 엔티티 핸들.
    ///
    /// **블록을 살려 두지만 엔티티를 소유하지는 않는 강한 참조**입니다. 복사할 수 있고,
    /// 핸들을 가진 누구나 destroy() 로 죽일 수 있습니다. 소유가 필요하면 ScopedEntity.
    /// 그래서 블록 칸(uint_ptr)을 멤버로 들 뿐 Shared 가 아닙니다 - 마지막 핸들이 놓여도
    /// 블록만 풀에 돌아가고 엔티티가 죽지는 않습니다.
    ///
    /// 스레드: 핸들의 **보유·복사·소멸은 어느 스레드에서든** 됩니다(참조 계수가 원자).
    /// 다만 **destroy() 는 tick 스레드 전용**입니다 - 세계를 바꾸는 연산이고 사망 목록에
    /// 씁니다. ScopedEntity 의 마지막 해제도 같은 이유로 tick 스레드에서 일어나야 합니다.
    /// flags(isAlive) 는 원자 없이 읽고 씁니다. 다른 스레드의 isAlive 는 tick 스레드의
    /// destroy 와 경합할 수 있으니 참고값으로만 쓸 것.
    class Entity final {
        friend class ScopedEntity;
        friend struct detail::EntityInternal;
    public:
        /// 새 엔티티를 만듭니다.
        Entity();
        /// 빈 핸들. 엔티티를 만들지 않습니다.
        Entity(std::nullptr_t) noexcept : block(nullptr) {}
        // 복사·이동·대입·소멸은 block(uint_ptr) 의 것을 씁니다. 이동 대입은 자기 블록을 먼저 놓습니다.

        /// 엔티티를 죽입니다. 핸들 자체는 그대로 남고 isAlive() 가 false 가 됩니다.
        /// 실제 컴포넌트 수거는 다음 수거 패스에서 일어납니다.
        void destroy();

        /// 핸들이 있고 그 엔티티가 살아 있는가. 빈 핸들과 죽은 엔티티를 구분하지 않습니다 -
        /// 응용단의 질문은 "이거 써도 되나" 하나뿐입니다.
        bool isAlive() const noexcept {
            return block && (*block & detail::ENTITY_ALIVE) != 0;
        }
        operator bool() const noexcept { return isAlive(); }

        /// 핸들만 놓습니다. 엔티티는 죽이지 않습니다.
        void reset() noexcept { block.reset(); }

        /// 호출부에 std::move 를 강제하는 형태입니다.
        void swap(Entity&& e) noexcept { std::swap(block, e.block); }

        /// 같은 엔티티를 가리키는가.
        bool operator==(const Entity& e) const noexcept { return block == e.block; }
        bool operator!=(const Entity& e) const noexcept { return block != e.block; }

        // ---- 컴포넌트 ----------------------------------------------------------
        // const 인 것은 T::update(size_t, const Entity&) 로 들어오기 때문입니다.
        // 핸들이 const 지 엔티티가 const 가 아닙니다. 전부 **tick 스레드 전용**입니다.
        //
        //     e.addComponent<Transform>();
        //     e.addComponent<Particle, NEVER, 0, Reap::MarkOnly>();
        //     using Particles = Manager<Particle, NEVER, 0, Reap::MarkOnly>;
        //     e.addComponent<Particles>();                       // 위와 같은 저장소

        /// 있으면 기존 것을, 없으면 기본 생성해 붙인 것을 돌려줍니다.
        /// 빈 핸들이나 죽은 엔티티에는 붙이지 않고 빈 Pointer 를 돌려줍니다.
        template<class T, uint32_t periodMS = 0, int priority = 0,
                 Reap reap = Reap::MarkCompact, Atomic atomic = Atomic::No>
        detail::PointerFor<T, periodMS, priority, reap, atomic> addComponent() const;

        /// 없으면 빈 Pointer. Manager 가 없을 때 새로 만들지 않습니다.
        template<class T, uint32_t periodMS = 0, int priority = 0,
                 Reap reap = Reap::MarkCompact, Atomic atomic = Atomic::No>
        detail::PointerFor<T, periodMS, priority, reap, atomic> getComponent() const;

        template<class T, uint32_t periodMS = 0, int priority = 0,
                 Reap reap = Reap::MarkCompact, Atomic atomic = Atomic::No>
        void removeComponent() const;

    private:
        uint_ptr<Atomic::Yes, detail::EntityPool> block;
    };

    namespace detail {
        struct EntityInternal {
            /// Manager 의 역방향 조회 키.
            static const void* key(const Entity& e) noexcept { return e.block.get(); }
            /// 핸들이 비었는가(죽은 엔티티와 구분되는 쪽). 내부 전용 질문입니다.
            static bool isEmpty(const Entity& e) noexcept { return !e.block; }
        };
    }

    namespace detail {
        /// ScopedEntity 가 나눠 갖는 블록. 기반 클래스 인자로 써야 해서 클래스 밖에 둡니다.
        struct ScopedEntityBlock {
            std::atomic<uint32_t> refCount;
            Entity entity;
        };
    }

    /// 엔티티의 소유권.
    ///
    /// **핸들 집합의 수명에 엔티티가 묶입니다.** 마지막 ScopedEntity 가 사라지면 엔티티가
    /// 죽습니다. 명시적 destroy() 없이 컨테이너 등에 넣기 위한 타입이라 복사할 수 있고,
    /// 그래서 "scoped" 는 어휘 스코프가 아니라 **공유 소유의 범위**를 뜻합니다.
    /// 마지막 소유자가 놓을 때 해제(엔티티 죽이기)가 일어나므로 Shared 입니다. 복사·이동·대입·
    /// reset·useCount·explicit operator bool(비어 있지 않음)은 Shared 의 것을 씁니다.
    ///
    /// get() 이 Entity* 를 돌려주는 것은 **인터페이스 빌리기**입니다. 양쪽 final 이라
    /// 상속이 선택지가 아니고, 위임 래퍼를 일일이 다는 것보다 중복이 적습니다.
    /// 반환 포인터는 이 ScopedEntity 가 사는 동안 유효합니다. (Shared 의 get() 은 이것에 가려집니다.)
    class ScopedEntity final : public Shared<ScopedEntity, detail::ScopedEntityBlock*> {
        using Block = detail::ScopedEntityBlock;
        using Base = Shared<ScopedEntity, Block*>;
        friend Base;
    public:
        static constexpr Block* NONE = nullptr;

        /// 새 엔티티를 만들고 소유합니다.
        ScopedEntity();
        /// 빈 소유자.
        ScopedEntity(std::nullptr_t) noexcept {}

        /// 비었으면 nullptr.
        Entity* get() noexcept { return *this ? &Base::get()->entity : nullptr; }
        const Entity* get() const noexcept { return *this ? &Base::get()->entity : nullptr; }

        void swap(ScopedEntity&& s) noexcept {
            ScopedEntity t(std::move(s));
            s = std::move(*this);
            *this = std::move(t);
        }

        bool operator==(const ScopedEntity& s) const noexcept { return Base::get() == s.Base::get(); }
        bool operator!=(const ScopedEntity& s) const noexcept { return Base::get() != s.Base::get(); }

    private:
        uint32_t retainOwner() { return Base::get()->refCount.fetch_add(1, std::memory_order_relaxed) + 1; }
        uint32_t dropOwner() { return Base::get()->refCount.fetch_sub(1, std::memory_order_acq_rel) - 1; }
        uint32_t countOwners() const { return Base::get()->refCount.load(std::memory_order_relaxed); }
        /// 소유가 끝났으므로 엔티티를 죽이고 블록을 놓습니다.
        void disposeValue();
    };

    inline void swap(Entity& x, Entity& y) noexcept { x.swap(std::move(y)); }

    // =====================================================================
    // Manager / Pointer
    // =====================================================================

    namespace tmp {
        YR_DECLARE_MEM_SIG_CHECKER(update);
        YR_DECLARE_MEM_SIG_CHECKER(onDestroy);
    }

    namespace detail {
        /// periodMS != NEVER 인 Manager 가 상속합니다. 스케줄러가 부르는 update 를 tickAll 로 넘깁니다.
        template<class Derived, uint32_t periodMS, int priority>
        struct Ticker : Updatee {
            Ticker() : Updatee(Duration::ms(periodMS), priority) {}
        private:
            void update(Duration dt) override {
#if YR_UPDATE_PROFILE
                // update 프로파일(spec-45 V, yr_update_profile.h): tick 안의 합과 횟수를 타입 기록에 쌓음
                if (updateProfileOn) {
                    UpdateProfileRecord* const r = Derived::profileRecord();
                    const TimePoint t0 = TimePoint::now();
                    static_cast<Derived*>(this)->tickAll(dt);   // 비면 this 가 사라짐 — 뒤로는 r 만
                    r->acc += (TimePoint::now() - t0).nanoseconds();
                    ++r->runs;
                    return;
                }
#endif
                static_cast<Derived*>(this)->tickAll(dt);
            }
        };
        /// 빈 기반 클래스라 크기가 붙지 않습니다(멤버였다면 C++17 에서 1바이트).
        struct NoTicker {};
    }

    /// Manager 들의 공통 기반. 수거·트림·종료를 가상 함수로 받습니다.
    ///
    /// Updatee 를 상속하지 않습니다. 주기 갱신이 없는(NEVER) Manager 도 수거는 받아야 하므로
    /// 스케줄러 등록(Ticker)과 목록 등록(이것)을 분리합니다.
    class ManagedManager {
        friend class ManagerManager;
    protected:
        /// 목록에 자기를 등록합니다. 처음이면 수거·트림 패스도 만듭니다.
        ManagedManager();
        /// 목록에서 빠집니다.
        ~ManagedManager();
        ManagedManager(const ManagedManager&) = delete;
        ManagedManager& operator=(const ManagedManager&) = delete;

        /// 타입별 셀 풀의 트림 함수를 등록합니다. **타입당 한 번만** 부를 것.
        /// 풀은 Manager 보다 오래 살아서, Manager 가 없을 때도 트림 패스가 돌봐야 합니다.
        static void registerPoolTrim(void (*trim)());

        /// 목록에서 지금 빠집니다(소멸 때는 다시 빼지 않음). 스스로 사라지지 않는 저장소(SoftManager, spec-51)가 씁니다 — finalize 와,
        /// Manager 가 비어 사라지는 자리(tickAll·reap 끝)에서.
        void leaveManagers();
        /// 빠졌으면 목록 끝에 다시 붙습니다(Manager 가 다시 만들어지는 것과 같은 자리 — SoftManager 의 첫 add, spec-51 JR6a).
        void joinManagers();

    private:
        /// 종료. onDestroy 없이 비우고 **스스로 사라집니다**(SoftManager 는 비우고 leaveManagers 로 목록에서만 빠짐).
        /// ManagerManager::finalize 는 목록이 빌 때까지 머리의 것을 부르므로 끝에서 반드시 목록에서 빠져야 합니다.
        virtual void finalize() = 0;
        /// 사망자의 컴포넌트를 뗍니다. 비었으면 **끝에서 스스로 사라집니다.**
        virtual void reap(const detail::DeathList& deaths) = 0;
        /// 남는 메모리를 내립니다. 사라지지 않습니다.
        virtual void trim() = 0;

        /// 살아 있는 Manager 목록(등록 순서, 머리·꼬리는 cpp)의 앞·뒤 이웃.
        ManagedManager* prevManaged = nullptr;
        ManagedManager* nextManaged = nullptr;
        /// 목록에 들어 있는가(leaveManagers 뒤 false).
        bool managedLinked = true;
    };

    /// 수거·트림·종료를 Manager 들에 전파합니다.
    ///
    /// 스케줄러에 등록되는 것은 둘입니다(첫 Manager 가 생길 때 만들어짐).
    /// - 수거 패스: 주기 0, 우선순위 PRIORITY_REAP. **사망이 없어도 매 프레임** 모든 Manager 의
    ///   reap 을 부릅니다 - removeComponent 로 빈 NEVER Manager 가 사라지는 경로가 여기뿐입니다.
    ///   onDestroy 가 엔티티를 더 죽이면 새 사망이 없을 때까지 반복하므로, 연쇄 사망도 **같은
    ///   프레임에 모든 Manager** 가 봅니다.
    /// - 트림 패스: TRIM_PERIOD_MS 주기, 우선순위 PRIORITY_TRIM. Manager, 타입별 셀 풀,
    ///   엔티티 풀, 사망 목록.
    class ManagerManager final {
        friend class ManagedManager;
    public:
        static constexpr uint32_t TRIM_PERIOD_MS = 10'000;

        /// 종료 시 한 번. 모든 Manager 를 onDestroy 없이 비우고 두 패스를 내립니다.
        /// 응용단의 종료 콜백 뒤, **Updator::finalize() 앞**에 부를 것.
        static void finalize();

        ManagerManager() = delete;

    private:
        struct ReapPass;
        struct TrimPass;
        static ReapPass* reapPass;
        static TrimPass* trimPass;
        static void ensurePasses();
        static void reapAll();
        static void trimAll();
    };

    /// 컴포넌트 타입 T 의 저장소. **템플릿 인자가 다르면 다른 저장소**입니다.
    ///
    /// - periodMS : 0 이면 프레임당 1회(실측 dt), >0 이면 고정 스텝, NEVER 면 update 를 부르지 않음
    /// - priority : 같은 논리 시각 안에서의 순서. 작을수록 먼저
    /// - policy   : 제거 후 dense 를 메우는 정책. Reap 참고
    /// - atomic   : Pointer 의 보유·복사·소멸을 다른 스레드에서도 하려면 Yes
    ///
    /// T 에 다음이 있으면 부릅니다(lvalue 기준, 반환 타입 무시).
    /// - `update(size_t dt, const Entity&)` - dt 단위는 ns. 고정 스텝이면 항상 그 주기
    /// - `onDestroy(const Entity&)`         - 컴포넌트가 떨어질 때 1회. 제거든 엔티티 사망이든
    ///
    /// **비면 스스로 사라지고 필요할 때 다시 만들어집니다.** 사라지는 시점은 tickAll / 수거 패스의
    /// 끝뿐입니다. Pointer 가 쥔 칸은 타입별 정적 풀에 있어 Manager 보다 오래 삽니다.
    ///
    /// **뗄 때 소멸.** 컴포넌트를 떼면(제거든 엔티티 사망이든) onDestroy 다음에 값이 소멸합니다. Mark 계열은 묘비 칸에
    /// 기본 생성한 T 를 다시 지어 두므로 "칸에는 늘 살아 있는 T 가 있다"가 유지됩니다(그래서 T 의 소멸자가 정리를 맡을 수 있음).
    ///
    /// **구조 변경 규칙.** 자기 순회(tickAll) 중이거나 onDestroy 를 부르는 중에는 원소를 옮기지
    /// 않습니다. 그 동안의 제거는
    /// - Mark 계열: 즉시 묘비만 세우고(옮김 없음), 값의 소멸(다시 짓기)은 **그 구간이 끝날 때** 합니다
    ///   — 실행 중인 update 의 this 가 사라지면 안 되므로
    /// - SwapPop / Compact: 지연 목록에 넣고 **그 구간이 끝날 때** onDestroy + 제거합니다.
    ///   그때까지 원소는 살아 있고 순회도 됩니다. getComponent 로는 이미 안 보입니다.
    /// 순회 중 추가는 즉시 되며 **다음 순회부터** 돕니다. MarkOnly 의 구멍 재사용도 그 동안은 쉽니다.
    ///
    /// 엔티티가 죽어도 컴포넌트는 **다음 수거 패스까지** 남습니다(Pointer 역참조도 됨).
    /// 그 사이의 순회에서는 정책과 무관하게 **update 가 불립니다.** 수거 패스는 같은 프레임의 끝에
    /// 돌므로 길어야 그 프레임 한 번이고, 필요하면 T::update 가 인자로 받은 엔티티를 보면 됩니다.
    template<class T, uint32_t periodMS, int priority, Reap policy, Atomic atomic>
    class Manager final
        : ManagedManager
        , std::conditional_t<periodMS == NEVER, detail::NoTicker,
                             detail::Ticker<Manager<T, periodMS, priority, policy, atomic>, periodMS, priority>>
    {
        static_assert(std::is_default_constructible_v<T>, "컴포넌트는 기본 생성 가능해야 합니다");
        static_assert(policy == Reap::MarkOnly || (std::is_move_constructible_v<T> && std::is_move_assignable_v<T>),
                      "MarkOnly 외의 정책은 원소를 옮기므로 이동 가능해야 합니다");

        friend class Entity;
        friend struct detail::Ticker<Manager, periodMS, priority>;

        static constexpr bool HAS_UPDATE     = tmp::has_update_v<T, void(size_t, const Entity&)>;
        static constexpr bool HAS_ON_DESTROY = tmp::has_onDestroy_v<T, void(const Entity&)>;
        /// 순회가 묘비를 건너뛰어야 하는 정책.
        static constexpr bool MARKS = policy == Reap::MarkCompact || policy == Reap::MarkOnly;
        /// 칸 값이 이것이면 떨어진 컴포넌트입니다. 이 값이 아니면 **Manager 가 살아 있고
        /// 그 인덱스의 슬롯이 이 칸의 주인**이라는 불변식을 지킵니다.
        static constexpr uint32_t INVALID = ~0u;

        using Pool = CellPool<Manager, atomic>;
        using Cell = uint_ptr<atomic, Pool>;

        /// 슬롯이 자기 칸을 인라인으로 듭니다. 재배열 시 `*cell = newPos` 로 끝나 해시 조회가 없습니다.
        /// 묘비 = cell 이 비고 e 도 빈 슬롯.
        struct Slot {
            T value;
            Entity e;
            Cell cell;
            Slot(const Entity& owner, uint32_t pos) : value(), e(owner), cell(pos) {}
            Slot(Slot&&) = default;
            Slot& operator=(Slot&&) = default;
        };

        /// dense 조각 크기. 순회 대상이라 크게(약 16KiB), 2의 거듭제곱으로 내림.
        static constexpr size_t densePiece() {
            size_t n = 16384 / sizeof(Slot);
            size_t p = 16;
            while (p * 2 <= n) { p *= 2; }
            return p;
        }
        using Dense = Piecewise<Slot, densePiece()>;

    public:
        /// 컴포넌트 참조. 역참조가 O(1) 입니다(칸 -> 인덱스 -> dense).
        ///
        /// **보유·복사·소멸은 어느 스레드에서든(Atomic::Yes 일 때). 역참조는 tick 스레드에서만.**
        /// operator-> 가 dense 안쪽 날포인터를 주므로 그 유효 구간이 "다음 dense 변경 전까지"이고,
        /// 그 시점을 아는 건 tick 스레드뿐입니다.
        class Pointer {
            friend class Manager;
        public:
            Pointer() noexcept : e(nullptr), p(nullptr) {}

            /// 떨어진 컴포넌트면 nullptr.
            T* operator->() const noexcept {
                if (!p) { return nullptr; }
                const uint32_t pos = *p;
                if (pos == INVALID) { return nullptr; }
                return &inst->dense[pos].value;
            }
            /// 떨어진 컴포넌트면 정의되지 않습니다.
            T& operator*() const noexcept { return *operator->(); }
            explicit operator bool() const noexcept { return operator->() != nullptr; }

            const Entity& getEntity() const noexcept { return e; }

        private:
            Pointer(const Entity& owner, const Cell& c) : e(owner), p(c) {}
            Entity e;
            Cell p;
        };

        /// 진단용 수치. tick 스레드에서만.
        struct Stats {
            bool   exists;   // 저장소가 지금 있는가(비면 자멸하므로 false 일 수 있음)
            size_t live;     // 붙어 있는 컴포넌트 수
            size_t slots;    // dense 길이(묘비 포함)
            size_t tombs;    // 묘비 수
        };
        static Stats stats() noexcept {
            if (!inst) { return Stats{ false, 0, 0, 0 }; }
            return Stats{ true, inst->live, inst->dense.size(), inst->tombs };
        }

        /// 붙어 있는 컴포넌트마다 fn(user, &값, 엔티티)를 dense 순으로 부릅니다(저장소가 없으면 아무것도 안 함). 도는 동안 원소를 옮기지 않습니다 —
        /// tickAll 과 같은 규칙(그 동안의 제거는 끝에서, 추가는 다음 훑기부터 보임). 해석 런타임이 Part 기술로 훑는 길(spec-51 JR1). tick 스레드에서만.
        static void each(void (*fn)(void* user, void* part, const Entity& e), void* user) {
            if (!inst) { return; }
            Manager& m = *inst;
            const size_t n = m.dense.size();
            ++m.busy;
            for (size_t i = 0; i < n; ++i) {
                Slot& s = m.dense[i];
                if constexpr (MARKS) { if (!s.cell) { continue; } }
                fn(user, &s.value, s.e);
            }
            --m.busy;
            m.settle();
        }

    private:
        // ---- 수명 ----------------------------------------------------------------

#if defined(YR_ENGINE_DLL)
        // 동적 꼴(spec-17 T5): 모듈마다 갈라지지 않게 엔진의 이름 표 칸(모듈의 정적 초기화 때 한 번 찾음 — 뒤로는 칸을 읽음).
        // 이름은 Manager* 의 것(클래스 정의 안이라 Manager 자체는 아직 불완전 형식)
        static inline Manager*& inst = *reinterpret_cast<Manager**>(detail::sharedSlot(typeid(Manager*).name()));
#else
        static inline Manager* inst = nullptr;
#endif

        static Manager& instance() {
            if (!inst) { inst = new Manager; }
            return *inst;
        }

        Manager() {
            // 풀은 Manager 보다 오래 살므로 트림 등록은 타입당 한 번, 수명과 무관하게.
            static const bool registered = (registerPoolTrim(+[] { Pool::instance().trim(); }), true);
            (void)registered;
#if YR_UPDATE_PROFILE
            (void)profileRecord();   // update 가 없는(NEVER) Manager 도 수는 보이게
#endif
        }

#if YR_UPDATE_PROFILE
        /// 이 Manager 타입의 프로파일 기록(엔진이 듦 — 타입마다 한 번 찾음, Manager 가 사라져도 남음).
        static detail::UpdateProfileRecord* profileRecord() {
            static detail::UpdateProfileRecord* const r = detail::registerUpdateProfile(
                detail::typeNameSig<Manager>(), detail::typeNameSig<T>(), typeId<T>(), periodMS, priority,
                +[](size_t* out) { const Stats s = stats(); out[0] = s.live; out[1] = s.slots; out[2] = s.tombs; });
            return r;
        }
#endif

        /// 남은 칸을 전부 무효로 돌립니다. onDestroy 는 부르지 않습니다.
        ~Manager() {
            for (size_t i = 0, n = dense.size(); i < n; ++i) {
                Slot& s = dense[i];
                if (s.cell) { *s.cell = INVALID; }
            }
        }

        /// **반드시 마지막 문장**으로 부를 것. 이후 멤버를 건드리면 안 됩니다.
        void die() {
            Manager* m = inst;
            inst = nullptr;
            delete m;
        }

        // ---- 엔티티 쪽 진입점 ------------------------------------------------------

        static Pointer add(const Entity& owner) {
            // 죽은 엔티티에 붙이면 수거 패스가 이미 지나갔을 수 있어 영영 안 떨어집니다.
            if (!owner.isAlive()) { return Pointer{}; }
            return instance().addOrGet(owner);
        }

        static Pointer get(const Entity& owner) {
            if (!inst) { return Pointer{}; }
            const Cell* c = inst->owning.find(detail::EntityInternal::key(owner));
            return c ? Pointer(owner, *c) : Pointer{};
        }

        static void remove(const Entity& owner) {
            if (!inst) { return; }
            const Cell* c = inst->owning.find(detail::EntityInternal::key(owner));
            if (c) { inst->removeAt(**c); }   // c 는 다음 insert 까지만 유효하므로 곧바로 값을 읽습니다
        }

        Pointer addOrGet(const Entity& owner) {
            const void* key = detail::EntityInternal::key(owner);
            if (const Cell* c = owning.find(key)) { return Pointer(owner, *c); }

            uint32_t pos;
            Slot* s;
            if constexpr (policy == Reap::MarkOnly) {
                if (busy == 0 && !freeList.empty()) {
                    pos = freeList.back();
                    freeList.pop_back();
                    s = &dense[pos];
                    // 묘비의 값은 뗄 때 이미 기본값으로 다시 지어졌지만(rebuild), 새 주인에게 확실히 새 값을 주려고 한 번 더 짓습니다.
                    rebuild(pos);
                    settle();
                    s->e = owner;
                    s->cell = Cell(pos);
                    --tombs;
                }
                else { s = appendSlot(owner, &pos); }
            }
            else { s = appendSlot(owner, &pos); }

            owning.insert(key, s->cell);
            ++live;
            return Pointer(owner, s->cell);
        }

        Slot* appendSlot(const Entity& owner, uint32_t* pos) {
            *pos = static_cast<uint32_t>(dense.size());
            return &dense.emplace_back(owner, *pos);
        }

        // ---- 제거 ----------------------------------------------------------------

        /// 컴포넌트 하나를 뗍니다. pos 는 붙어 있는 슬롯이어야 합니다.
        void removeAt(uint32_t pos) {
            if constexpr (MARKS) {
                detach(pos);
                if constexpr (policy == Reap::MarkOnly) { freeList.emplace_back(pos); }
                settle();   // onDestroy 안에서 일어난 제거의 미룬 소멸
            }
            else {
                if (busy) {
                    // 원소는 그대로 두고 조회에서만 뺍니다. 같은 엔티티가 다시 붙이면 새 슬롯이 생깁니다.
                    unmap(dense[pos]);
                    pending.emplace_back(dense[pos].cell);
                    return;
                }
                detach(pos);
                repair(pos);
                settle();
            }
        }

        /// 조회에서 뺍니다. 같은 키에 **다른 칸**이 들어 있으면(지연 제거 후 재부착) 건드리지 않습니다.
        void unmap(const Slot& s) {
            const void* key = detail::EntityInternal::key(s.e);
            const Cell* c = owning.find(key);
            if (c && *c == s.cell) { owning.erase(key); }
        }

        /// onDestroy 를 부르고 묘비로 만듭니다. 원소는 옮기지 않습니다.
        /// Mark 계열은 값을 소멸시켜 기본값으로 다시 짓습니다(busy 면 rebuildList 에 미룸).
        void detach(uint32_t pos) {
            unmap(dense[pos]);   // 먼저 빼야 onDestroy 안에서 자기 자신을 다시 지우지 않습니다
            if constexpr (HAS_ON_DESTROY) {
                ++busy;          // onDestroy 도중 이 슬롯이 옮겨지면 this 가 댕글링입니다
                Slot& s = dense[pos];
                s.value.onDestroy(s.e);
                --busy;
            }
            Slot& s = dense[pos];   // busy 덕에 pos 는 그대로입니다
            *s.cell = INVALID;
            s.cell.reset();
            s.e.reset();
            ++tombs;
            --live;
            if constexpr (MARKS) {
                if (busy) { rebuildList.emplace_back(pos); }
                else { rebuild(pos); }
            }
        }

        /// 값을 소멸시키고 기본 생성으로 다시 짓습니다. 이동 요구를 피하려고 대입이 아니라 다시 짓기입니다.
        /// 그 동안은 busy 입니다 — T 의 소멸자가 이 저장소의 다른 컴포넌트를 떼면 그 소멸은 rebuildList 로 미뤄지고,
        /// 구멍 재사용도 쉬어 지금 짓고 있는 칸을 다시 내주지 않습니다. 부른 쪽이 끝에 settle 합니다.
        void rebuild(uint32_t pos) {
            ++busy;
            T& v = dense[pos].value;
            v.~T();
            ::new (static_cast<void*>(&v)) T();
            --busy;
        }

        /// SwapPop / Compact 의 즉시 메우기. busy == 0 에서만.
        void repair(uint32_t pos) {
            if constexpr (policy == Reap::SwapPop) {
                const size_t last = dense.size() - 1;
                if (pos != last) {
                    dense[pos] = std::move(dense[last]);
                    *dense[pos].cell = pos;
                }
                dense.pop_back();
                --tombs;
            }
            else if constexpr (policy == Reap::Compact) {
                compactFrom(pos);
            }
        }

        /// 지연된 제거(SwapPop / Compact)·미룬 소멸(Mark 계열)을 적용합니다. busy 가 풀린 직후마다 부릅니다.
        /// onDestroy·소멸자가 새로 미룰 수 있으므로 크기를 매번 다시 봅니다.
        void settle() {
            if constexpr (MARKS) {
                if (busy || rebuildList.empty()) { return; }
                for (size_t k = 0; k < rebuildList.size(); ++k) { rebuild(rebuildList[k]); }
                rebuildList.clear();
            }
            else {
                if (busy || pending.empty()) { return; }
                for (size_t k = 0; k < pending.size(); ++k) {
                    const uint32_t pos = *pending[k];
                    if (pos == INVALID) { continue; }
                    detach(pos);
                    repair(pos);
                }
                pending.clear();
            }
        }

        /// 묘비를 걷어 내는 안정 압축. from 앞에는 묘비가 없어야 합니다. busy == 0 에서만.
        void compactFrom(size_t from) {
            const size_t n = dense.size();
            size_t w = from;
            for (size_t r = from; r < n; ++r) {
                if (!dense[r].cell) { continue; }
                if (w != r) {
                    dense[w] = std::move(dense[r]);
                    *dense[w].cell = static_cast<uint32_t>(w);
                }
                ++w;
            }
            while (dense.size() > w) { dense.pop_back(); }
            tombs = 0;
        }

        // ---- 스케줄러 쪽 진입점 ----------------------------------------------------

        /// 전 원소의 T::update. 이번 순회 도중 붙은 것은 다음 순회부터 돕니다.
        void tickAll(Duration dt) {
            if constexpr (HAS_UPDATE) {
                const size_t step = static_cast<size_t>(dt.nanoseconds());
                const size_t n = dense.size();
                ++busy;
                for (size_t i = 0; i < n;) {
                    size_t run = Dense::runAt(i);
                    if (run > n - i) { run = n - i; }
                    Slot* p = &dense[i];   // 조각은 성장해도 안 움직이고, busy 동안 원소도 안 움직입니다
                    for (size_t k = 0; k < run; ++k) {
                        // 묘비 판정은 슬롯 안의 칸으로. e.isAlive() 는 엔티티 블록을 원소마다 한 번 더 읽습니다.
                        if constexpr (MARKS) { if (!p[k].cell) { continue; } }
                        p[k].value.update(step, p[k].e);
                    }
                    i += run;
                }
                --busy;
                settle();
            }
            if (live == 0) { die(); }
        }

        /// 사망자의 컴포넌트를 뗍니다. 순회 인덱스와 무관하게 수거 패스에서만 불립니다.
        /// onDestroy 가 엔티티를 더 죽이면 그건 다음 묶음으로 가고, 수거 패스가 다시 부릅니다.
        void reap(const detail::DeathList& deaths) override {
            for (size_t k = 0; k < deaths.size(); ++k) {
                const Cell* c = owning.find(detail::EntityInternal::key(deaths[k]));
                if (c) { removeAt(**c); }
            }
            if constexpr (policy == Reap::MarkCompact) {
                // 묘비가 25% 를 넘으면 압축. 순회 낭비는 최대 1/3 입니다.
                if (tombs * 4 > dense.size()) { compactFrom(0); }
            }
            if (live == 0) { die(); }
        }

        /// 남는 메모리를 내립니다. 셀 풀은 트림 패스가 따로 돌봅니다(Manager 보다 오래 살아서).
        void trim() override {
            if constexpr (policy == Reap::MarkOnly) {
                // 꼬리의 묘비만 걷습니다. 살아 있는 원소는 옮기지 않습니다.
                while (!dense.empty() && !dense.back().cell) { dense.pop_back(); --tombs; }
                size_t w = 0;
                for (size_t r = 0, n = freeList.size(); r < n; ++r) {
                    if (freeList[r] < dense.size()) { freeList[w++] = freeList[r]; }
                }
                while (freeList.size() > w) { freeList.pop_back(); }
                freeList.shrink();
            }
            dense.shrink();
            pending.shrink();
            rebuildList.shrink();
        }

        /// 프로그램 종료. onDestroy 없이 비우고 사라집니다.
        void finalize() override { die(); }

        Dense dense;
        PtrMap<Cell> owning;              // 엔티티 블록 -> 칸
        Piecewise<Cell, 64> pending;      // SwapPop / Compact 의 지연 제거
        Piecewise<uint32_t, 256> freeList;// MarkOnly 의 구멍
        Piecewise<uint32_t, 64> rebuildList; // Mark 계열에서 busy 중이라 소멸을 미룬 칸
        size_t live = 0;                  // 붙어 있는 슬롯 수
        size_t tombs = 0;                 // 묘비 수
        uint32_t busy = 0;                // 원소를 옮기면 안 되는 구간의 깊이
    };

    template<class T, uint32_t periodMS = 0, int priority = 0,
             Reap reap = Reap::MarkCompact, Atomic atomic = Atomic::No>
    using Pointer = detail::PointerFor<T, periodMS, priority, reap, atomic>;

    template<class T, uint32_t periodMS, int priority, Reap reap, Atomic atomic>
    detail::PointerFor<T, periodMS, priority, reap, atomic> Entity::addComponent() const {
        return detail::ManagerFor<T, periodMS, priority, reap, atomic>::type::add(*this);
    }

    template<class T, uint32_t periodMS, int priority, Reap reap, Atomic atomic>
    detail::PointerFor<T, periodMS, priority, reap, atomic> Entity::getComponent() const {
        return detail::ManagerFor<T, periodMS, priority, reap, atomic>::type::get(*this);
    }

    template<class T, uint32_t periodMS, int priority, Reap reap, Atomic atomic>
    void Entity::removeComponent() const {
        detail::ManagerFor<T, periodMS, priority, reap, atomic>::type::remove(*this);
    }
}

#endif // YR_GENERIC_UPDATE_H_
