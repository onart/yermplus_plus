#include "yr_generic_update.h"

#include <cstring>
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
        ReapPass() : Updatee(Duration::zero(), PRIORITY_REAP) {}
    private:
        void update(Duration) override { ManagerManager::reapAll(); }
    };

    struct ManagerManager::TrimPass final : Updatee {
        TrimPass() : Updatee(Duration::ms(TRIM_PERIOD_MS), PRIORITY_TRIM) {}
    private:
        void update(Duration) override { ManagerManager::trimAll(); }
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
        if (!managedLinked) { return; }   // leaveManagers 로 이미 빠짐
        auto& l = managers();
        if (prevManaged) { prevManaged->nextManaged = nextManaged; }
        else { l.head = nextManaged; }
        if (nextManaged) { nextManaged->prevManaged = prevManaged; }
        else { l.tail = prevManaged; }
    }

    void ManagedManager::leaveManagers() {
        if (!managedLinked) { return; }
        auto& l = managers();
        if (prevManaged) { prevManaged->nextManaged = nextManaged; }
        else { l.head = nextManaged; }
        if (nextManaged) { nextManaged->prevManaged = prevManaged; }
        else { l.tail = prevManaged; }
        prevManaged = nullptr;
        nextManaged = nullptr;
        managedLinked = false;
    }

    void ManagedManager::joinManagers() {
        if (managedLinked) { return; }
        ManagerManager::ensurePasses();
        auto& l = managers();
        prevManaged = l.tail;
        nextManaged = nullptr;
        if (l.tail) { l.tail->nextManaged = this; }
        else { l.head = this; }
        l.tail = this;
        managedLinked = true;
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
#if YR_UPDATE_PROFILE
        detail::finalizeUpdateProfile();
#endif
        detail::deaths.clear();
        detail::deaths.shrink();
        reapBatch().shrink();
        delete reapPass; reapPass = nullptr;
        delete trimPass; trimPass = nullptr;
    }

    // =====================================================================
    // update 프로파일(spec-45 V, yr_update_profile.h)
    // =====================================================================

    namespace detail {
        // 빌드에서 빠져도 칸은 남깁니다(내보내는 데이터 표식이 빌드마다 달라지지 않게). 재는 코드는 헤더 쪽에서 빠집니다.
        bool updateProfileOn = true;
    }

#if YR_UPDATE_PROFILE
    namespace {
        struct ProfileState {
            Array<detail::UpdateProfileRecord*> records;   // 등록 순. 종료까지 놓지 않음(Manager 보다 오래 삶)
            Array<size_t> nameIds;                          // 등록 이름의 typeId — names 와 같은 자리
            Array<String> names;
            double alpha = 2.0 / 61.0;                      // N = 60
            bool bucketSeeded = false;
            Duration bucketStart{};
        };
        ProfileState& profile() {
            static ProfileState p;
            return p;
        }
    }

    namespace detail {
        UpdateProfileRecord* registerUpdateProfile(const char* key, const char* sig, size_t typeId, uint32_t periodMS, int priority,
                                                   void (*stats)(size_t* out)) {
            auto& p = profile();
            for (UpdateProfileRecord* r : p.records) {
                if (std::strcmp(r->key.cStr(), key) == 0) { r->stats = stats; r->typeId = typeId; return r; }   // 다시 올린 모듈
            }
            UpdateProfileRecord* r = new UpdateProfileRecord;
            r->key = String(key);
            // 서명에서 T 이름만: MSVC "… typeNameSig<struct Spin>(void)", clang·gcc "… [T = Spin]"·"… [with T = Spin]".
            const char* b = sig;
            const char* e = sig + std::strlen(sig);
            if (const char* t = std::strstr(sig, "typeNameSig<")) {
                const char* close = std::strstr(t, ">(void)");
                if (close) { b = t + std::strlen("typeNameSig<"); e = close; }
            }
            else if (const char* u = std::strstr(sig, "T = ")) {
                b = u + std::strlen("T = ");
                const char* close = std::strrchr(b, ']');
                const char* semi = std::strchr(b, ';');
                if (semi && (!close || semi < close)) { close = semi; }
                if (close) { e = close; }
            }
            const char* const tags[] = { "struct ", "class ", "enum ", "union " };
            for (const char* tag : tags) {
                const size_t n = std::strlen(tag);
                if (size_t(e - b) > n && std::strncmp(b, tag, n) == 0) { b += n; break; }
            }
            r->typeName = String(b, size_t(e - b));
            r->typeId = typeId;
            r->periodMS = periodMS;
            r->priority = priority;
            r->stats = stats;
            p.records.pushBack(r);
            return r;
        }

        void nameUpdateProfile(size_t typeId, const char* name) {
            auto& p = profile();
            for (size_t i = 0; i < p.nameIds.size(); ++i) {
                if (p.nameIds[i] == typeId) {
                    if (std::strcmp(p.names[i].cStr(), name) != 0) { p.names[i] = String(name); }
                    return;
                }
            }
            p.nameIds.pushBack(typeId);
            p.names.pushBack(String(name));
        }

        const char* updateProfileName(size_t typeId) {
            auto& p = profile();
            for (size_t i = 0; i < p.nameIds.size(); ++i) {
                if (p.nameIds[i] == typeId) { return p.names[i].cStr(); }
            }
            return nullptr;
        }

        const Array<UpdateProfileRecord*>& updateProfileRecords() { return profile().records; }

        void foldUpdateProfile(Duration now) {
            auto& p = profile();
            // 튀는 값의 1 초 칸: 1 초가 지나면 지금 칸이 지난 칸이 되고, 2 초 넘게 비었으면 지난 칸도 0.
            bool roll = false, stale = false;
            if (!p.bucketSeeded) { p.bucketSeeded = true; p.bucketStart = now; }
            else if (now - p.bucketStart >= Duration::s(1)) {
                roll = true;
                stale = now - p.bucketStart >= Duration::s(2);
                p.bucketStart = now;
            }
            const double a = p.alpha;
            for (UpdateProfileRecord* r : p.records) {
                const double v = double(r->acc);
                const double runs = double(r->runs);
                if (!r->seeded) { r->seeded = true; r->time = v; r->runsPerTick = runs; }
                else { r->time += a * (v - r->time); r->runsPerTick += a * (runs - r->runsPerTick); }
                if (r->runs) {
                    if (!r->runSeeded) { r->runSeeded = true; r->runTime = v; }
                    else { r->runTime += a * (v - r->runTime); }
                }
                if (roll) { r->peakPrev = stale ? 0 : r->peakCur; r->peakCur = 0; }
                if (r->acc > r->peakCur) { r->peakCur = r->acc; }
                r->acc = 0;
                r->runs = 0;
            }
        }

        void resetUpdateProfile() {
            auto& p = profile();
            p.bucketSeeded = false;
            for (UpdateProfileRecord* r : p.records) {
                r->acc = 0; r->runs = 0;
                r->seeded = r->runSeeded = false;
                r->time = r->runTime = r->runsPerTick = 0;
                r->peakCur = r->peakPrev = 0;
            }
        }

        void setUpdateProfileSpan(uint32_t ticks) {
            profile().alpha = 2.0 / (double(ticks ? ticks : 1) + 1.0);
        }

        void finalizeUpdateProfile() {
            auto& p = profile();
            for (UpdateProfileRecord* r : p.records) { delete r; }
            p.records.clear();
            p.nameIds.clear();
            p.names.clear();
            p.bucketSeeded = false;
            // Manager 마다 든 기록 주소(profileRecord 의 정적)는 이제 놓인 것 — 끄면 Ticker 가 더 쌓지 않고 질의는 DISABLED
            updateProfileOn = false;
        }
    }
#endif

#if defined(YR_ENGINE_DLL)
    namespace detail {
        void forgetModuleCode(const void* begin, size_t bytes) {
            const uintptr_t lo = reinterpret_cast<uintptr_t>(begin), hi = lo + bytes;
            auto& v = poolTrims();
            for (size_t i = v.size(); i-- > 0;) {
                const uintptr_t f = reinterpret_cast<uintptr_t>(v[i]);
                if (f >= lo && f < hi) { v.erase(v.begin() + ptrdiff_t(i)); }
            }
#if YR_UPDATE_PROFILE
            // 프로파일 기록의 수 세기 함수(기록·이름은 엔진이 복사해 들어 남음 — 다시 올리면 registerUpdateProfile 이 다시 겁니다)
            for (UpdateProfileRecord* r : profile().records) {
                const uintptr_t f = reinterpret_cast<uintptr_t>(r->stats);
                if (f >= lo && f < hi) { r->stats = nullptr; }
            }
#endif
        }
    }
#endif
}
