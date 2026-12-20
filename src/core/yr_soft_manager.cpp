#include "yr_soft_manager.h"

#include <new>
#include "yr_log.h"

namespace yr {

    struct SoftManager::Tick final : Updatee {
        Tick(SoftManager* s, uint32_t periodMS, int priority) : Updatee(Duration::ms(periodMS), priority), store(s) {}
    private:
        void update(Duration dt) override { store->tickAll(dt); }
        SoftManager* store;
    };

    SoftManager::SoftManager(const Ops& ops, uint32_t periodMS, int priority, Reap reap) : ops_(ops), policy(reap), periodMS_(periodMS), priority_(priority) {
        // Manager 는 첫 add 때 생기므로 그 전에는 수거 목록에 없음 — 첫 add 에서 붙음
        leaveManagers();
        // 셀 풀은 모든 SoftManager 가 하나를 나눠 쓰므로 트림 등록도 한 번
        static const bool registered = (registerPoolTrim(+[] { Pool::instance().trim(); }), true);
        (void)registered;

        if (!ops.construct || !ops.moveConstruct || !ops.destroy || ops.align == 0 || (ops.align & (ops.align - 1)) != 0) {
            YR_DEBUG_ALERT("soft manager: ops without construct/moveConstruct/destroy or align not a power of two (align %zu)", ops.align);
            return;
        }
        if (reap != Reap::SwapPop && reap != Reap::MarkCompact && reap != Reap::MarkOnly && reap != Reap::Compact) {
            YR_DEBUG_ALERT("soft manager: unknown reap policy %d", int(reap));
            return;
        }
        stride = ops.size == 0 ? ops.align : (ops.size + ops.align - 1) & ~(ops.align - 1);
        // 조각 크기는 Manager 의 densePiece 와 같은 뜻(약 16KiB, 2의 거듭제곱, 최소 16)
        size_t n = 16384 / stride;
        pieceShift = 4;
        while ((size_t(1) << (pieceShift + 1)) <= n) { ++pieceShift; }
        pieceMask = (size_t(1) << pieceShift) - 1;
        ok = true;
    }

    SoftManager::~SoftManager() {
        // Manager 의 소멸과 같이 남은 칸을 무효로(Pointer 가 빈 것으로 답함), onDestroy 없이 값 소멸
        if (!finalized) {
            for (size_t i = 0, n = slots.size(); i < n; ++i) {
                Slot& s = slots[i];
                if (s.cell) { *s.cell = INVALID; }
                ops_.destroy(ops_.user, valueAt(i));
            }
            delete tick;
            tick = nullptr;
        }
        for (size_t k = 0, n = valuePieces.size(); k < n; ++k) {
            ::operator delete(valuePieces[k], std::align_val_t(ops_.align));
        }
    }

    // ---- 엔티티 쪽 ----------------------------------------------------------------

    SoftManager::Pointer SoftManager::add(const Entity& owner) {
        // 죽은 엔티티에 붙이면 수거 패스가 이미 지나갔을 수 있어 영영 안 떨어짐(Manager 와 같음)
        if (!ok || finalized || !owner.isAlive()) { return Pointer{}; }
        const void* key = detail::EntityInternal::key(owner);
        if (const Cell* c = owning.find(key)) { return Pointer(owner, *c, this); }
        // Manager::instance() 가 다시 만들어지는 자리: 스케줄러·수거 목록 끝에 오름(이미 있으면 그대로)
        joinManagers();
        if (!tick && periodMS_ != NEVER && (ops_.update || ops_.updateAll)) { tick = new Tick(this, periodMS_, priority_); }

        uint32_t pos;
        Slot* s;
        if (policy == Reap::MarkOnly && busy == 0 && !freeList.empty()) {
            pos = freeList.back();
            freeList.pop_back();
            s = &slots[pos];
            // 묘비의 값은 뗄 때 이미 다시 지어졌지만 새 주인에게 확실히 새 값을 주려고 한 번 더 짓습니다(Manager 와 같음)
            rebuild(pos);
            settle();
            s->e = owner;
            s->cell = Cell(pos);
            --tombs;
        }
        else {
            pos = static_cast<uint32_t>(slots.size());
            if ((size_t(pos) >> pieceShift) >= valuePieces.size()) {
                void* raw = ::operator new(stride << pieceShift, std::align_val_t(ops_.align));
                valuePieces.emplace_back(static_cast<unsigned char*>(raw));
            }
            ops_.construct(ops_.user, valueAt(pos));
            s = &slots.emplace_back(owner, pos);
        }

        owning.insert(key, s->cell);
        ++live;
        return Pointer(owner, s->cell, this);
    }

    SoftManager::Pointer SoftManager::get(const Entity& owner) const {
        const Cell* c = owning.find(detail::EntityInternal::key(owner));
        return c ? Pointer(owner, *c, this) : Pointer{};
    }

    void SoftManager::remove(const Entity& owner) {
        const Cell* c = owning.find(detail::EntityInternal::key(owner));
        if (c) { removeAt(**c); }   // c 는 다음 insert 까지만 유효하므로 곧바로 값을 읽습니다
    }

    void SoftManager::each(void (*fn)(void* user, void* part, const Entity& e), void* user) {
        const bool marks = policy == Reap::MarkCompact || policy == Reap::MarkOnly;
        const size_t n = slots.size();
        ++busy;
        for (size_t i = 0; i < n; ++i) {
            if (marks && !slots[i].cell) { continue; }
            fn(user, valueAt(i), slots[i].e);
        }
        --busy;
        settle();
    }

    // ---- 제거(Manager 의 것과 같은 꼴, 정책이 런타임 값) -----------------------------

    void SoftManager::removeAt(uint32_t pos) {
        if (policy == Reap::MarkCompact || policy == Reap::MarkOnly) {
            detach(pos);
            if (policy == Reap::MarkOnly) { freeList.emplace_back(pos); }
            settle();   // onDestroy 안에서 일어난 제거의 미룬 소멸
        }
        else {
            if (busy) {
                // 원소는 그대로 두고 조회에서만 뺌. 같은 엔티티가 다시 붙이면 새 슬롯이 생김
                unmap(slots[pos]);
                pending.emplace_back(slots[pos].cell);
                return;
            }
            detach(pos);
            repair(pos);
            settle();
        }
    }

    void SoftManager::unmap(const Slot& s) {
        const void* key = detail::EntityInternal::key(s.e);
        const Cell* c = owning.find(key);
        if (c && *c == s.cell) { owning.erase(key); }
    }

    void SoftManager::detach(uint32_t pos) {
        unmap(slots[pos]);   // 먼저 빼야 onDestroy 안에서 자기 자신을 다시 지우지 않음
        if (ops_.onDestroy) {
            ++busy;          // onDestroy 도중 이 슬롯이 옮겨지면 part 가 댕글링
            ops_.onDestroy(ops_.user, valueAt(pos), slots[pos].e);
            --busy;
        }
        Slot& s = slots[pos];   // busy 덕에 pos 는 그대로
        *s.cell = INVALID;
        s.cell.reset();
        s.e.reset();
        ++tombs;
        --live;
        if (policy == Reap::MarkCompact || policy == Reap::MarkOnly) {
            if (busy) { rebuildList.emplace_back(pos); }
            else { rebuild(pos); }
        }
    }

    void SoftManager::rebuild(uint32_t pos) {
        // 소멸 뒤 기본 생성으로 다시 짓기. 그 동안 busy — 소멸이 이 저장소의 다른 컴포넌트를 떼면 rebuildList 로 미뤄짐
        ++busy;
        void* v = valueAt(pos);
        ops_.destroy(ops_.user, v);
        ops_.construct(ops_.user, v);
        --busy;
    }

    void SoftManager::repair(uint32_t pos) {
        if (policy == Reap::SwapPop) {
            const size_t last = slots.size() - 1;
            if (pos != last) {
                // Manager 의 이동 대입 꼴: 새 자리 소멸 → 옛 자리에서 옮겨 짓기. 옛 자리는 아래 pop 에서 소멸
                void* to = valueAt(pos);
                ops_.destroy(ops_.user, to);
                ops_.moveConstruct(ops_.user, to, valueAt(last));
                slots[pos] = static_cast<Slot&&>(slots[last]);
                *slots[pos].cell = pos;
            }
            ops_.destroy(ops_.user, valueAt(last));
            slots.pop_back();
            --tombs;
        }
        else if (policy == Reap::Compact) {
            compactFrom(pos);
        }
    }

    void SoftManager::settle() {
        if (policy == Reap::MarkCompact || policy == Reap::MarkOnly) {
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

    void SoftManager::compactFrom(size_t from) {
        const size_t n = slots.size();
        size_t w = from;
        for (size_t r = from; r < n; ++r) {
            if (!slots[r].cell) { continue; }
            if (w != r) {
                void* to = valueAt(w);
                ops_.destroy(ops_.user, to);
                ops_.moveConstruct(ops_.user, to, valueAt(r));
                slots[w] = static_cast<Slot&&>(slots[r]);
                *slots[w].cell = static_cast<uint32_t>(w);
            }
            ++w;
        }
        while (slots.size() > w) {
            ops_.destroy(ops_.user, valueAt(slots.size() - 1));
            slots.pop_back();
        }
        tombs = 0;
    }

    // ---- 스케줄러·수거 쪽 -------------------------------------------------------------

    void SoftManager::tickAll(Duration dt) {
        const size_t step = static_cast<size_t>(dt.nanoseconds());
        const bool marks = policy == Reap::MarkCompact || policy == Reap::MarkOnly;
        const size_t n = slots.size();
        ++busy;
        if (ops_.tickBegin) { ops_.tickBegin(ops_.user); }
        if (ops_.updateAll) {
            Cursor c(this, n, marks);
            ops_.updateAll(ops_.user, c, step);
        }
        else {
            for (size_t i = 0; i < n; ++i) {
                if (marks && !slots[i].cell) { continue; }
                ops_.update(ops_.user, valueAt(i), step, slots[i].e);
            }
        }
        if (ops_.tickEnd) { ops_.tickEnd(ops_.user); }
        --busy;
        settle();
        if (live == 0) { retire(); }   // Manager 의 tickAll 끝 자멸 — 부른 Tick 이 지워지므로 뒤로는 멤버만
    }

    void SoftManager::retire() {
        if (busy) { return; }
        for (size_t i = 0, n = slots.size(); i < n; ++i) { ops_.destroy(ops_.user, valueAt(i)); }   // 묘비의 다시 지은 값
        for (size_t k = 0, n = valuePieces.size(); k < n; ++k) { ::operator delete(valuePieces[k], std::align_val_t(ops_.align)); }
        valuePieces.clear();
        slots.clear();
        owning.clear();
        pending.clear();
        freeList.clear();
        rebuildList.clear();
        tombs = 0;
        delete tick;
        tick = nullptr;
        leaveManagers();
    }

    void SoftManager::reap(const detail::DeathList& deaths) {
        for (size_t k = 0; k < deaths.size(); ++k) {
            const Cell* c = owning.find(detail::EntityInternal::key(deaths[k]));
            if (c) { removeAt(**c); }
        }
        if (policy == Reap::MarkCompact) {
            // 묘비가 25% 를 넘으면 압축(Manager 와 같음)
            if (tombs * 4 > slots.size()) { compactFrom(0); }
        }
        if (live == 0) { retire(); }   // Manager 의 reap 끝 자멸
    }

    void SoftManager::trim() {
        if (policy == Reap::MarkOnly) {
            // 꼬리의 묘비만 걷음. 살아 있는 원소는 옮기지 않음
            while (!slots.empty() && !slots.back().cell) {
                ops_.destroy(ops_.user, valueAt(slots.size() - 1));
                slots.pop_back();
                --tombs;
            }
            size_t w = 0;
            for (size_t r = 0, n = freeList.size(); r < n; ++r) {
                if (freeList[r] < slots.size()) { freeList[w++] = freeList[r]; }
            }
            while (freeList.size() > w) { freeList.pop_back(); }
            freeList.shrink();
        }
        // 쓰지 않는 꼬리 조각
        const size_t need = (slots.size() + pieceMask) >> pieceShift;
        while (valuePieces.size() > need) {
            ::operator delete(valuePieces.back(), std::align_val_t(ops_.align));
            valuePieces.pop_back();
        }
        valuePieces.shrink();
        slots.shrink();
        pending.shrink();
        rebuildList.shrink();
    }

    void SoftManager::finalize() {
        // 프로그램 종료: onDestroy 없이 비우고 스케줄러·수거 목록에서 빠짐. 객체는 만든 쪽이 지움
        for (size_t i = 0, n = slots.size(); i < n; ++i) {
            Slot& s = slots[i];
            if (s.cell) { *s.cell = INVALID; }
            ops_.destroy(ops_.user, valueAt(i));
        }
        slots.clear();
        owning.clear();
        pending.clear();
        freeList.clear();
        rebuildList.clear();
        live = 0;
        tombs = 0;
        delete tick;
        tick = nullptr;
        finalized = true;
        leaveManagers();
    }
}
