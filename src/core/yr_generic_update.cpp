#include "yr_generic_update.h"

#include <utility>
#include "yr_array.h"

namespace yr {

    namespace detail {

        // 이번 프레임에 죽은 엔티티. 강한 참조라 수거 패스가 소비할 때까지 블록이 삽니다.
        // destroy() 가 tick 스레드 전용이므로 잠그지 않습니다.
        static DeathList deaths;

        void pushDeath(const Entity& e) { deaths.emplace_back(e); }
    }

    Entity::Entity() : block(detail::ENTITY_ALIVE) {}

    void Entity::destroy() {
        if (!block) { return; }
        if ((*block & detail::ENTITY_ALIVE) == 0) { return; }   // 이미 죽음. 중복 등록 방지
        *block &= ~uint32_t(detail::ENTITY_ALIVE);
        detail::pushDeath(*this);
    }

    ScopedEntity::ScopedEntity() : Base(new Block{ {1u}, Entity() }) {}

    void ScopedEntity::disposeValue() {
        Block* b = Base::get();
        b->entity.destroy();
        delete b;
    }

    // =====================================================================
    // ManagedManager / ManagerManager
    // =====================================================================

    namespace {
        // 전부 함수 안 정적으로 둡니다. Manager 는 실행 중에만 생기지만, 전역 초기화 순서에
        // 기대는 자리를 만들지 않으려는 것입니다.

        /// 살아 있는 Manager 들의 머리·꼬리. 등록 순서대로 각 Manager 의 prevManaged·nextManaged 로 잇습니다.
        struct ManagerList {
            ManagedManager* head = nullptr;
            ManagedManager* tail = nullptr;
        };
        ManagerList& managers() {
            static ManagerList l;
            return l;
        }

        /// 타입별 셀 풀의 트림 함수. 타입 수가 고정이라 한 번 들어오면 빠지지 않습니다(동적 꼴은 내리는 모듈의 것을
        /// detail::forgetModuleCode 가 뺌 — 다시 올린 모듈이 자기 것을 다시 등록).
        Array<void (*)()>& poolTrims() {
            static Array<void (*)()> v;
            return v;
        }

        /// 수거 중인 묶음. 사망 목록과 바꿔 가며 쓰므로 처리 도중의 사망은 다음 묶음으로 갑니다.
        detail::DeathList& reapBatch() {
            static detail::DeathList b;
            return b;
        }
    }

    struct ManagerManager::ReapPass final : Updatee {
        ReapPass() : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_REAP) {}
    private:
        void update(std::chrono::nanoseconds) override { ManagerManager::reapAll(); }
    };

    struct ManagerManager::TrimPass final : Updatee {
        TrimPass() : Updatee(std::chrono::milliseconds(TRIM_PERIOD_MS), PRIORITY_TRIM) {}
    private:
        void update(std::chrono::nanoseconds) override { ManagerManager::trimAll(); }
    };

    ManagerManager::ReapPass* ManagerManager::reapPass = nullptr;
    ManagerManager::TrimPass* ManagerManager::trimPass = nullptr;

    ManagedManager::ManagedManager() {
        ManagerManager::ensurePasses();
        auto& l = managers();
        prevManaged = l.tail;
        if (l.tail) { l.tail->nextManaged = this; }
        else { l.head = this; }
        l.tail = this;
    }

    ManagedManager::~ManagedManager() {
        auto& l = managers();
        if (prevManaged) { prevManaged->nextManaged = nextManaged; }
        else { l.head = nextManaged; }
        if (nextManaged) { nextManaged->prevManaged = prevManaged; }
        else { l.tail = prevManaged; }
    }

    void ManagedManager::registerPoolTrim(void (*trim)()) {
        poolTrims().pushBack(trim);
    }

    void ManagerManager::ensurePasses() {
        if (!reapPass) { reapPass = new ReapPass; }
        if (!trimPass) { trimPass = new TrimPass; }
    }

    void ManagerManager::reapAll() {
        auto& l = managers();
        auto& batch = reapBatch();
        // 첫 바퀴는 사망이 없어도 돕니다 - 빈 Manager 가 사라지는 자리가 reap 의 끝입니다.
        // 이후는 onDestroy 가 새로 죽인 것이 있을 때만. 한 엔티티는 한 번만 죽으므로 끝납니다.
        bool first = true;
        while (first || !detail::deaths.empty()) {
            first = false;
            std::swap(batch, detail::deaths);   // 포인터만 바뀝니다. 할당 없음
            // 부르는 Manager 가 끝에서 스스로 사라질 수 있으므로 다음 것을 먼저 잡습니다.
            // 다른 Manager 는 사라지지 않습니다(자멸은 자기 tickAll / reap 끝에서만).
            // 도중에 새로 생긴 Manager 는 뒤에 붙고, 죽은 엔티티에는 붙지 않으므로 이 묶음과 무관합니다.
            for (ManagedManager* m = l.head; m;) {
                ManagedManager* next = m->nextManaged;
                m->reap(batch);
                m = next;
            }
            batch.clear();
        }
    }

    void ManagerManager::trimAll() {
        for (ManagedManager* m = managers().head; m; m = m->nextManaged) { m->trim(); }   // trim 은 사라지지 않습니다
        for (auto f : poolTrims()) { f(); }
        detail::EntityPool::instance().trim();
        detail::deaths.shrink();
        reapBatch().shrink();
    }

    void ManagerManager::finalize() {
        auto& l = managers();
        while (l.head) { l.head->finalize(); }   // 각자 목록에서 빠집니다
        detail::deaths.clear();
        detail::deaths.shrink();
        reapBatch().shrink();
        delete reapPass; reapPass = nullptr;
        delete trimPass; trimPass = nullptr;
    }

#if defined(YR_ENGINE_DLL)
    namespace detail {
        void forgetModuleCode(const void* begin, size_t bytes) {
            const uintptr_t lo = reinterpret_cast<uintptr_t>(begin), hi = lo + bytes;
            auto& v = poolTrims();
            for (size_t i = v.size(); i-- > 0;) {
                const uintptr_t f = reinterpret_cast<uintptr_t>(v[i]);
                if (f >= lo && f < hi) { v.erase(v.begin() + ptrdiff_t(i)); }
            }
        }
    }
#endif
}
