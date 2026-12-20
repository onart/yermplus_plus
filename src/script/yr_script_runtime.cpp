#include "yr_script_runtime.h"

#include "../core/yr_log.h"
#include "../core/yr_soft_manager.h"
#include "../core/yr_stage.h"
#include "yr_script_bundle.h"
#include "yr_script_compiler.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace yr {

    /// 부품 하나의 저장소. SoftManager::Ops::user 와 StageRegistry::Part::context 가 이것을 가리킴(typeId 도 이 주소).
    /// store 가 비면 죽은 부품의 줄(리로드에서 빠진 부품 — add·get 이 빈 것)이고 module·index 는 쓰지 않음.
    struct ScriptUnit::Store {
        ScriptUnit* unit = nullptr;
        /// 이 저장소의 값을 지은 모듈(리로드 중에는 옛 저장소와 새 저장소가 서로 다른 모듈을 봄).
        const ScriptModule* module = nullptr;
        uint32_t index = 0;
        String name;
        UniquePtr<SoftManager> store;
    };

    struct ScriptUnit::Pending {
        Store* store = nullptr;
        void* part = nullptr;
        Entity e;
    };

    /// 이 파일의 저장소 ops 가 단위 안쪽에 닿는 길.
    struct ScriptRuntimeAccess {
        using Store = ScriptUnit::Store;
        using Pending = ScriptUnit::Pending;
        static ScriptVm& vm(ScriptUnit& u) { return u.runtime_->vm_; }
        static ScriptUnit*& running(ScriptUnit& u) { return u.runtime_->running_; }
        static Array<UniquePtr<Store>>& stores(ScriptUnit& u) { return u.stores_; }
        static Array<UniquePtr<Pending>>& pending(ScriptUnit& u) { return u.pending_; }
        static Store*& batch(ScriptUnit& u) { return u.batch_; }
        static Array<SoftManager*>& batchStores(ScriptUnit& u) { return u.batchStores_; }
        static ScriptBudget& budget(ScriptUnit& u) { return u.budget_; }
        static void settle(ScriptUnit& u, ScriptStatus s) { u.settle(s); }
    };

    namespace {
        using Store = ScriptRuntimeAccess::Store;
        using B = ScriptModuleBuilder;

        void logUnit(LogLevel level, const ScriptUnit& u, const char* what, StringView detail) {
            String line = String("script unit '") + u.name() + "': " + what;
            if (!detail.empty()) { line += detail; }
            line += "\n";
            detail::logLine(line.cStr(), level);
        }

        bool stageType(const ScriptPartField& f, StageFieldDesc* d) {
            switch (f.kind) {
                case ScriptPartField::Kind::ENTITY: d->type = StageFieldType::NODE_REF; return true;
                case ScriptPartField::Kind::ENUM:
                    d->type = StageFieldType::ENUM;
                    d->enumBytes = f.type == B::I8 || f.type == B::U8 ? 1 : f.type == B::I16 || f.type == B::U16 ? 2 : f.type == B::I32 || f.type == B::U32 ? 4 : 8;
                    d->enumSigned = f.type == B::I8 || f.type == B::I16 || f.type == B::I32 || f.type == B::I64;
                    for (uint32_t k = 0; k < f.enumNames.size(); k++) { d->enumNames.pushBack(StageEnumName{ f.enumNames[k].cStr(), f.enumValues[k] }); }
                    return true;
                case ScriptPartField::Kind::VALUE:
                    switch (f.type) {
                        case B::BOOL: d->type = StageFieldType::BOOL; return true;
                        case B::I32: d->type = StageFieldType::INT32; return true;
                        case B::U32: d->type = StageFieldType::UINT32; return true;
                        case B::F32: d->type = StageFieldType::FLOAT; return true;
                        case B::VEC2: d->type = StageFieldType::VEC2; return true;
                        case B::VEC3: d->type = StageFieldType::VEC3; return true;
                        case B::VEC4: d->type = StageFieldType::VEC4; return true;
                        case B::QUAT: d->type = StageFieldType::QUAT; return true;
                        case B::STRING: d->type = StageFieldType::STRING; return true;
                        default: return false;
                    }
            }
            return false;
        }

        // ---- 저장소 ops(user = Store)

        void opConstruct(void* user, void* at) {
            Store* s = static_cast<Store*>(user);
            ScriptUnit& u = *s->unit;
            const ScriptModule& m = *s->module;
            const ScriptPartInfo& p = m.partInfo(s->index);
            std::memset(at, 0, p.size);
            if (ScriptRuntimeAccess::vm(u).busy() && ScriptRuntimeAccess::running(u) == &u) {
                // 이 단위의 훅 안에서 붙임(addComponent) — 컴파일러가 붙인 바로 뒤에 초깃값 함수를 부름(셈은 그 부름이 함). 그 부름이
                // 상한으로 끊겨도 값이 온전하게 빈 값으로 지어 둠(초깃값 함수는 그 위에 다시 지음 — String·Entity 의 빈 값은 힙이 없음)
                m.constructValue(p.type, at);
                ScriptRuntimeAccess::budget(u).used += m.heapBytes(p.type, at);
                return;
            }
            uint64_t self = uint64_t(reinterpret_cast<uintptr_t>(at));
            // 초깃값 함수는 단계·부름이 없는 곧은 코드라 상한 없이(메모리는 지은 뒤 셈). VM 이 부름 중이면 BAD_CALL — 그때는 0·빈 값.
            const ScriptStatus st = ScriptRuntimeAccess::vm(u).call(m, p.init, &self, sizeof(self), nullptr, ScriptLimits{}, nullptr);
            if (st != ScriptStatus::OK) {
                m.constructValue(p.type, at);
                logUnit(LogLevel::WARNING, u, "part attached while the VM was busy, initializers skipped: ", p.name.view());
            }
            ScriptRuntimeAccess::budget(u).used += m.heapBytes(p.type, at);
        }
        void opMove(void* user, void* at, void* from) {
            const Store* s = static_cast<const Store*>(user);
            s->module->moveConstructValue(s->module->partInfo(s->index).type, at, from);
        }
        void opDestroy(void* user, void* at) {
            Store* s = static_cast<Store*>(user);
            const ScriptModule& m = *s->module;
            const uint16_t type = m.partInfo(s->index).type;
            ScriptRuntimeAccess::budget(*s->unit).used -= m.heapBytes(type, at);
            m.destroyValue(type, at);
        }
        void runHook(Store* s, uint32_t func, void* part, const float* dt, const Entity& e);

        /// 훅 하나 뒤(callHook·callEach 의 엔티티 사이): 훅 안에서 뗀 부품의 onDestroy — 값은 잡혀 있어 아직 그 자리, 그 훅이 또 떼면
        /// 뒤에 붙음. update 한 번 안(held)이면 미룬 일이 있는 저장소만 놓았다 다시 잡음 — 훅마다 잡고 놓던 때와 같은 자리에서 치워짐.
        void afterHook(ScriptUnit& u, bool held) {
            Array<UniquePtr<ScriptRuntimeAccess::Pending>>& pending = ScriptRuntimeAccess::pending(u);
            for (size_t k = 0; k < pending.size(); k++) {
                ScriptRuntimeAccess::Pending& p = *pending[k];
                const uint32_t f = p.store->module->partInfo(p.store->index).onDestroy;
                if (f != ~0u && !u.demoted()) { runHook(p.store, f, p.part, nullptr, p.e); }
            }
            pending.clear();
            if (!held) { return; }
            for (SoftManager* m : ScriptRuntimeAccess::batchStores(u)) {
                if (m->deferred()) {
                    m->release();
                    m->hold();
                }
            }
        }

        /// 훅 하나 부르기: self·(dt)·Entity 포인터 칸. VM 이 비어 있으면(바깥에서 들어옴) 단위의 저장소를 모두 잡고 부른 뒤, 그 사이 뗀
        /// 부품의 onDestroy 를 부르고 놓음. VM 이 부름 중이면 runHook 이 BAD_CALL 로 건너뜀(settle 이 알림).
        /// update 한 번 안(batch — tickBegin 이 이미 잡음)이면 잡기는 건너뛰고, 끝에 미룬 일이 있는 저장소만 놓았다 다시 잡음 — 훅마다
        /// 잡고 놓던 때와 같은 자리에서 미룬 소멸·셈이 치워짐(spec-57 JO1).
        void callHook(Store* s, uint32_t func, void* part, const float* dt, const Entity& e) {
            ScriptUnit& u = *s->unit;
            if (func == ~0u || u.demoted()) { return; }
            ScriptVm& vm = ScriptRuntimeAccess::vm(u);
            if (vm.busy()) {
                runHook(s, func, part, dt, e);
                return;
            }
            Array<UniquePtr<Store>>& stores = ScriptRuntimeAccess::stores(u);
            const bool held = ScriptRuntimeAccess::batch(u) != nullptr;
            if (!held) {
                for (const UniquePtr<Store>& t : stores) {
                    if (t->store) { t->store->hold(); }
                }
            }
            ScriptUnit*& running = ScriptRuntimeAccess::running(u);
            ScriptUnit* const outer = running;
            running = &u;
            runHook(s, func, part, dt, e);
            afterHook(u, held);
            running = outer;
            if (held) { return; }
            for (const UniquePtr<Store>& t : stores) {
                if (t->store) { t->store->release(); }   // 미룬 소멸(MarkCompact 다시 짓기·SwapPop 옮기기)
            }
        }
        /// update 한 번의 앞·뒤(SoftManager tickBegin·tickEnd): 단위의 저장소를 한 번 잡고 놓음. VM 이 부름 중이거나(훅 안에서 돈 update —
        /// 그럴 일은 없지만) 이미 묶였거나 내려진 단위면 묶지 않음(훅마다 잡기로 돎).
        void opTickBegin(void* user) {
            Store* s = static_cast<Store*>(user);
            ScriptUnit& u = *s->unit;
            if (ScriptRuntimeAccess::batch(u) || u.demoted() || ScriptRuntimeAccess::vm(u).busy()) { return; }
            Array<SoftManager*>& held = ScriptRuntimeAccess::batchStores(u);
            held.clear();
            for (const UniquePtr<Store>& t : ScriptRuntimeAccess::stores(u)) {
                if (!t->store) { continue; }
                t->store->hold();
                held.pushBack(t->store.get());
            }
            ScriptRuntimeAccess::batch(u) = s;
        }
        void opTickEnd(void* user) {
            Store* s = static_cast<Store*>(user);
            ScriptUnit& u = *s->unit;
            if (ScriptRuntimeAccess::batch(u) != s) { return; }
            ScriptRuntimeAccess::batch(u) = nullptr;
            for (SoftManager* m : ScriptRuntimeAccess::batchStores(u)) { m->release(); }
            ScriptRuntimeAccess::batchStores(u).clear();
        }
        void runHook(Store* s, uint32_t func, void* part, const float* dt, const Entity& e) {
            ScriptUnit& u = *s->unit;
            uint64_t args[3] = {};
            uint32_t n = 0;
            args[n++] = uint64_t(reinterpret_cast<uintptr_t>(part));
            if (dt) { std::memcpy(&args[n++], dt, sizeof(float)); }
            args[n++] = uint64_t(reinterpret_cast<uintptr_t>(&e));
            const ScriptStatus st = ScriptRuntimeAccess::vm(u).call(*s->module, func, args, n * 8u, nullptr, u.permissions().limits,
                                                                    &ScriptRuntimeAccess::budget(u));
            if (st != ScriptStatus::OK) { ScriptRuntimeAccess::settle(u, st); }
        }
        void opUpdate(void* user, void* part, size_t dt, const Entity& e) {
            Store* s = static_cast<Store*>(user);
            const float seconds = float(double(dt) * 1e-9);
            callHook(s, s->module->partInfo(s->index).update, part, &seconds, e);
        }
        /// update 한 번을 VM 한 번으로(spec-57 JO4b): callEach 의 next 가 앞 훅의 뒤처리(afterHook)를 하고 다음 엔티티를 줌.
        struct EachHook {
            Store* store = nullptr;
            SoftManager::Cursor* cursor = nullptr;
            float seconds = 0;
            uint32_t calls = 0;
            bool started = false;
        };
        bool nextHook(void* user, uint64_t* args, uint32_t* argBytes) {
            EachHook& h = *static_cast<EachHook*>(user);
            ScriptUnit& u = *h.store->unit;
            if (h.started) { afterHook(u, true); }
            if (u.demoted()) { return false; }
            void* part = nullptr;
            const Entity* e = nullptr;
            if (!h.cursor->next(&part, &e)) { return false; }
            h.started = true;
            h.calls++;
            args[0] = uint64_t(reinterpret_cast<uintptr_t>(part));
            args[1] = 0;
            std::memcpy(&args[1], &h.seconds, sizeof(float));
            args[2] = uint64_t(reinterpret_cast<uintptr_t>(e));
            *argBytes = 24;
            return true;
        }
        void opUpdateAll(void* user, SoftManager::Cursor& c, size_t dt) {
            Store* s = static_cast<Store*>(user);
            ScriptUnit& u = *s->unit;
            const uint32_t func = s->module->partInfo(s->index).update;
            const float seconds = float(double(dt) * 1e-9);
            ScriptVm& vm = ScriptRuntimeAccess::vm(u);
            void* part = nullptr;
            const Entity* e = nullptr;
            if (ScriptRuntimeAccess::batch(u) != s || vm.busy()) {
                // 묶이지 않음(tickBegin 이 안 잡음) — 엔티티마다 callHook
                while (c.next(&part, &e)) { callHook(s, func, part, &seconds, *e); }
                return;
            }
            ScriptUnit*& running = ScriptRuntimeAccess::running(u);
            ScriptUnit* const outer = running;
            running = &u;
            EachHook h;
            h.store = s;
            h.cursor = &c;
            h.seconds = seconds;
            for (;;) {
                const uint32_t before = h.calls;
                const ScriptStatus st = vm.callEach(*s->module, func, &nextHook, &h, u.permissions().limits, &ScriptRuntimeAccess::budget(u));
                if (st == ScriptStatus::OK) { break; }
                if (h.calls == before) {
                    // 부르기 전에 막힘(그럴 일은 없음) — 남은 것은 엔티티마다 callHook(같은 settle)
                    running = outer;
                    while (c.next(&part, &e)) { callHook(s, func, part, &seconds, *e); }
                    return;
                }
                ScriptRuntimeAccess::settle(u, st);   // 멈춘 훅 하나 — 다음 callEach 의 next 가 그 뒤처리부터 이어 감
            }
            running = outer;
        }
        void opOnDestroy(void* user, void* part, const Entity& e) {
            Store* s = static_cast<Store*>(user);
            ScriptUnit& u = *s->unit;
            if (ScriptRuntimeAccess::vm(u).busy() && ScriptRuntimeAccess::running(u) == &u) {
                // 이 단위의 훅 안에서 뗌(PREMOVE) — 저장소가 잡혀 있어 값은 훅 끝까지 그 자리, onDestroy 는 그때
                UniquePtr<ScriptRuntimeAccess::Pending> p = makeUnique<ScriptRuntimeAccess::Pending>();
                p->store = s;
                p->part = part;
                p->e = e;
                ScriptRuntimeAccess::pending(u).pushBack(static_cast<UniquePtr<ScriptRuntimeAccess::Pending>&&>(p));
                return;
            }
            callHook(s, s->module->partInfo(s->index).onDestroy, part, nullptr, e);
        }

        // ---- 등록표 Part(context = Store — 죽은 부품이면 store 가 비어 빈 것)

        void* partAdd(void* context, const Entity& e) {
            Store* s = static_cast<Store*>(context);
            return s->store ? s->store->add(e).get() : nullptr;
        }
        void* partGet(void* context, const Entity& e) {
            Store* s = static_cast<Store*>(context);
            return s->store ? s->store->get(e).get() : nullptr;
        }
        void partRemove(void* context, const Entity& e) {
            Store* s = static_cast<Store*>(context);
            if (s->store) { s->store->remove(e); }
        }
        void partEach(void* context, void (*fn)(void* user, void* part, const Entity& e), void* user) {
            Store* s = static_cast<Store*>(context);
            if (s->store) { s->store->each(fn, user); }
        }
        void partReady(void* context, void* part, const Entity& e) {
            Store* s = static_cast<Store*>(context);
            callHook(s, s->module->partInfo(s->index).onReady, part, nullptr, e);
        }

        /// 등록 줄 하나(store 가 비면 죽은 부품 — 칸 없음).
        StageRegistry::Part describe(Store* store, bool editing) {
            StageRegistry::Part d;
            d.name = store->name.clone();
            d.typeId = size_t(reinterpret_cast<uintptr_t>(store));
            d.context = store;
            d.add = &partAdd;
            d.get = &partGet;
            d.remove = &partRemove;
            d.each = &partEach;
            if (!store->store) { return d; }
            const ScriptPartInfo& p = store->module->partInfo(store->index);
            if (p.onReady != ~0u && !editing) { d.ready = &partReady; }
            for (uint32_t k = 0; k < p.fields.size(); k++) {
                const ScriptPartField& f = p.fields[k];
                StageFieldDesc fd;
                if (!stageType(f, &fd)) { continue; }
                fd.name = DeepCopyString(f.name.view());
                for (const String& o : f.oldNames) { fd.oldNames.pushBack(DeepCopyString(o.view())); }
                fd.byOffset = true;
                fd.offset = f.offset;
                d.fields.pushBack(static_cast<StageFieldDesc&&>(fd));
            }
            return d;
        }

#if YR_SCRIPT_RELOAD
        // ---- 리로드 칸 옮기기

        uint32_t builtinSize(uint16_t t) {
            switch (t) {
                case B::BOOL: case B::I8: case B::U8: return 1;
                case B::I16: case B::U16: return 2;
                case B::I32: case B::U32: case B::F32: return 4;
                case B::I64: case B::U64: case B::VEC2: return 8;
                case B::VEC3: return 12;
                case B::VEC4: case B::QUAT: return 16;
                default: return 0;
            }
        }
        bool numeric(uint16_t t) { return t == B::I32 || t == B::U32 || t == B::F32; }
        /// float → 정수: 0 쪽 자름 + 포화, NaN → 0(VM 의 F32_I32·F32_U32 와 같은 뜻).
        int32_t toI32(float v) {
            if (std::isnan(v)) { return 0; }
            if (v >= 2147483648.0f) { return INT32_MAX; }
            if (v <= -2147483648.0f) { return INT32_MIN; }
            return int32_t(v);
        }
        uint32_t toU32(float v) {
            if (std::isnan(v) || v <= 0.0f) { return 0; }
            if (v >= 4294967296.0f) { return UINT32_MAX; }
            return uint32_t(v);
        }
        int64_t readInt(const void* at, uint16_t t) {
            switch (t) {
                case B::I8: { int8_t v; std::memcpy(&v, at, 1); return v; }
                case B::U8: { uint8_t v; std::memcpy(&v, at, 1); return v; }
                case B::I16: { int16_t v; std::memcpy(&v, at, 2); return v; }
                case B::U16: { uint16_t v; std::memcpy(&v, at, 2); return v; }
                case B::I32: { int32_t v; std::memcpy(&v, at, 4); return v; }
                case B::U32: { uint32_t v; std::memcpy(&v, at, 4); return v; }
                default: { int64_t v; std::memcpy(&v, at, 8); return v; }
            }
        }
        void writeInt(void* at, uint16_t t, int64_t v) {
            const uint64_t u = uint64_t(v);
            std::memcpy(at, &u, builtinSize(t));   // 작은 끝
        }

        /// 새 칸 nf 에 옛 값(이름 또는 nf 의 @old 로 찾음)을 옮김. 못 옮기면 새 초깃값 그대로 두고 false(옛 칸이 없으면 true — 새 칸).
        bool carry(const ScriptPartInfo& oldInfo, const void* oldPart, const ScriptPartField& nf, void* newPart) {
            const ScriptPartField* of = nullptr;
            for (const ScriptPartField& f : oldInfo.fields) {
                if (f.name.view() == nf.name.view()) { of = &f; }
            }
            for (uint32_t k = 0; !of && k < nf.oldNames.size(); k++) {
                for (const ScriptPartField& f : oldInfo.fields) {
                    if (f.name.view() == nf.oldNames[k].view()) { of = &f; }
                }
            }
            if (!of) { return true; }
            const void* src = static_cast<const char*>(oldPart) + of->offset;
            void* dst = static_cast<char*>(newPart) + nf.offset;
            if (of->kind != nf.kind) { return false; }
            switch (nf.kind) {
                case ScriptPartField::Kind::ENTITY:
                    *static_cast<Entity*>(dst) = *static_cast<const Entity*>(src);
                    return true;
                case ScriptPartField::Kind::ENUM: {
                    // 이름으로(값·밑 타입이 바뀌어도)
                    const int64_t v = readInt(src, of->type);
                    for (uint32_t k = 0; k < of->enumNames.size(); k++) {
                        if (of->enumValues[k] != v) { continue; }
                        for (uint32_t j = 0; j < nf.enumNames.size(); j++) {
                            if (nf.enumNames[j].view() == of->enumNames[k].view()) {
                                writeInt(dst, nf.type, nf.enumValues[j]);
                                return true;
                            }
                        }
                    }
                    return false;
                }
                case ScriptPartField::Kind::VALUE:
                    if (of->type == nf.type) {
                        if (nf.type == B::STRING) { static_cast<String*>(dst)->assign(static_cast<const String*>(src)->view()); }
                        else { std::memcpy(dst, src, builtinSize(nf.type)); }
                        return true;
                    }
                    if (numeric(of->type) && numeric(nf.type)) {
                        if (of->type == B::F32) {
                            float v;
                            std::memcpy(&v, src, 4);
                            if (nf.type == B::I32) {
                                const int32_t x = toI32(v);
                                std::memcpy(dst, &x, 4);
                            }
                            else {
                                const uint32_t x = toU32(v);
                                std::memcpy(dst, &x, 4);
                            }
                        }
                        else {
                            const int64_t v = readInt(src, of->type);
                            if (nf.type == B::F32) {
                                const float x = float(v);
                                std::memcpy(dst, &x, 4);
                            }
                            else { writeInt(dst, nf.type, v); }   // i32 ↔ u32 는 감기(아래 32비트 그대로)
                        }
                        return true;
                    }
                    return false;
            }
            return false;
        }

        struct Moved {
            Store* store;
            Entity e;
        };
        struct CarryAll {
            ScriptUnit* unit;
            Store* from;
            Store* to;
            Array<Moved>* moved;
            uint32_t dropped;
        };
        void carryOne(void* user, void* oldPart, const Entity& e) {
            CarryAll& c = *static_cast<CarryAll*>(user);
            void* np = c.to->store->add(e).get();
            if (!np) { return; }
            const ScriptPartInfo& oi = c.from->module->partInfo(c.from->index);
            const ScriptPartInfo& ni = c.to->module->partInfo(c.to->index);
            const int64_t before = c.to->module->heapBytes(ni.type, np);
            for (const ScriptPartField& nf : ni.fields) {
                if (!carry(oi, oldPart, nf, np)) { ++c.dropped; }
            }
            ScriptRuntimeAccess::budget(*c.unit).used += c.to->module->heapBytes(ni.type, np) - before;
            c.moved->pushBack(Moved{ c.to, e });
        }
#endif
    }

    // ======================================================================== ScriptUnit

    ScriptUnit::ScriptUnit(ScriptRuntime* runtime, StringView name, const ScriptPermissions& permissions)
        : runtime_(runtime), name_(name), permissions_(permissions.clone()), module_(makeUnique<ScriptModule>()) {
        budget_.limit = permissions_.memory;
    }

    void ScriptUnit::addSource(StringView path, StringView text) {
        Source s;
        s.path = String(path);
        s.text = String(text);
        sources_.pushBack(static_cast<Source&&>(s));
    }

    namespace {
        /// 단위 캐시 머리: 'YRSK' · 형식 · 열쇠(u64) — 그 뒤가 ScriptModule::save 바이트.
        constexpr uint32_t UNIT_CACHE_MAGIC = 0x4B535259u;
        constexpr uint32_t UNIT_CACHE_FORMAT = 1;
        constexpr size_t UNIT_CACHE_HEAD = 16;

        uint64_t cacheKey(uint64_t sourceHash, const ScriptPermissions& p, const ScriptApi& api) {
            uint64_t h = 1469598103934665603ull;
            const auto bytes = [&](const void* d, size_t n) {
                const uint8_t* b = static_cast<const uint8_t*>(d);
                for (size_t i = 0; i < n; i++) { h = (h ^ b[i]) * 1099511628211ull; }
            };
            const auto text = [&](StringView s) {
                const uint32_t n = uint32_t(s.size());
                bytes(&n, sizeof(n));
                bytes(s.data(), s.size());
            };
            const uint64_t fp = api.fingerprint();
            const uint32_t head[4] = { UNIT_CACHE_FORMAT, uint32_t(p.allModules), uint32_t(p.outside), uint32_t(p.modules.size()) };
            bytes(&sourceHash, sizeof(sourceHash));
            bytes(&fp, sizeof(fp));
            bytes(head, sizeof(head));
            for (const String& m : p.modules) { text(m.view()); }
            const uint32_t removed = uint32_t(p.removed.size());
            bytes(&removed, sizeof(removed));
            for (const String& r : p.removed) { text(r.view()); }
            return h;
        }

        uint32_t readU32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
        uint64_t readU64(const uint8_t* p) { return uint64_t(readU32(p)) | uint64_t(readU32(p + 4)) << 32; }
    }

    bool ScriptUnit::addBundle(const void* data, size_t size) {
        ScriptBundle b;
        String why;
        if (!b.read(data, size, &why)) {
            diags_.pushBack(String(name_.view()) + ": error YRS: 원본 묶음을 읽을 수 없습니다(" + why.view() + ")");
            return false;
        }
        bool trusted = false;
        for (const ScriptKey& k : permissions_.signers) { trusted = trusted || b.verify(k); }
        if (!permissions_.signers.empty() && !trusted) {
            diags_.pushBack(String(name_.view()) + ": error YRS: 원본 묶음 서명이 맞지 않습니다" + (b.isSigned() ? "" : "(서명 없음)"));
            return false;
        }
        for (uint32_t i = 0; i < b.fileCount(); i++) {
            addSource(b.path(i), b.text(i));
            sources_.back().signedOk = trusted;
        }
        return true;
    }

    void ScriptUnit::setCache(const void* data, size_t size) {
        cache_.clear();
        const uint8_t* p = static_cast<const uint8_t*>(data);
        if (p) { cache_.reserve(size); for (size_t i = 0; i < size; i++) { cache_.pushBack(p[i]); } }
    }

    bool ScriptUnit::saveCache(Array<uint8_t>* out) const {
        out->clear();
        if (!loaded_) { return false; }
        Array<uint8_t> body;
        if (!module_->save(&body)) { return false; }
        out->reserve(UNIT_CACHE_HEAD + body.size());
        const uint32_t head[2] = { UNIT_CACHE_MAGIC, UNIT_CACHE_FORMAT };
        for (uint32_t v : head) { for (uint32_t i = 0; i < 4; i++) { out->pushBack(uint8_t(v >> (i * 8))); } }
        for (uint32_t i = 0; i < 8; i++) { out->pushBack(uint8_t(cacheKey_ >> (i * 8))); }
        for (uint8_t b : body) { out->pushBack(b); }
        return true;
    }

    void ScriptUnit::setSchedule(StringView part, uint32_t periodMS, int priority, Reap reap) {
        for (Schedule& s : schedules_) {
            if (s.part.view() == part) {
                s.periodMS = periodMS;
                s.priority = priority;
                s.reap = reap;
                return;
            }
        }
        Schedule s;
        s.part = String(part);
        s.periodMS = periodMS;
        s.priority = priority;
        s.reap = reap;
        schedules_.pushBack(static_cast<Schedule&&>(s));
    }

    void ScriptUnit::reinstate() {
        strikes_ = 0;
        demoted_ = false;
    }

    void ScriptUnit::settle(ScriptStatus status) {
        if (status == ScriptStatus::OK) { return; }
        if (status == ScriptStatus::BAD_CALL) {
            // VM 이 이미 부름 중(훅 안에서 엔진이 다른 훅을 부름) — 위반 아님, 이 훅만 건너뜀
            logUnit(LogLevel::WARNING, *this, "hook skipped (VM busy)", StringView());
            return;
        }
        ++strikes_;
        if (permissions_.strikes != 0 && strikes_ > permissions_.strikes && !demoted_) {
            demoted_ = true;
            logUnit(LogLevel::FAILURE, *this, "demoted after too many limit breaks — hooks are no longer called", StringView());
        }
    }

    // ======================================================================== ScriptRuntime

    ScriptRuntime::ScriptRuntime(StageRegistry& registry, const ScriptApiModule* const* modules, uint32_t count, uint32_t stackBytes)
        : registry_(&registry), api_(modules, count, &registry), vm_(stackBytes) {}

    ScriptRuntime::~ScriptRuntime() = default;

    ScriptUnit* ScriptRuntime::addUnit(StringView name, const ScriptPermissions& permissions) {
        units_.pushBack(UniquePtr<ScriptUnit>(new ScriptUnit(this, name, permissions)));
        return units_.back().get();
    }

    bool ScriptRuntime::load(ScriptUnit* unit) {
        if (!unit || unit->runtime_ != this || unit->loaded_) { return false; }
        return install(unit, false);
    }

#if YR_SCRIPT_RELOAD
    bool ScriptRuntime::reload(ScriptUnit* unit) {
        if (!unit || unit->runtime_ != this || !unit->loaded_) { return false; }
        return install(unit, true);
    }
#endif

    bool ScriptRuntime::install(ScriptUnit* unit, bool reloading) {
        unit->diags_.clear();
        if (!unit->permissions_.signers.empty()) {
            bool unsigned_ = false;
            for (const ScriptUnit::Source& s : unit->sources_) {
                if (!s.signedOk) {
                    unit->diags_.pushBack(String(unit->name_.view()) + ": error YRS: 서명 필수 단위의 원본 '" + s.path.view() + "' 이 서명된 묶음에서 오지 않았습니다");
                    unsigned_ = true;
                }
            }
            if (unsigned_) { return false; }
        }
        ScriptCompiler c;
        for (const ScriptUnit::Source& s : unit->sources_) { c.addSource(s.path.view(), s.text.view()); }
        c.setApi(&api_, unit->permissions_);
        UniquePtr<ScriptModule> m = makeUnique<ScriptModule>();
        const uint64_t key = cacheKey(c.sourceHash(), unit->permissions_, api_);
        // 기기 캐시(load 만): 머리·열쇠가 맞고 모듈 바이트가 실리면 컴파일하지 않음. 아니면 조용히 컴파일.
        bool cached = false;
        const Array<uint8_t>& cache = unit->cache_;
        if (!reloading && cache.size() > UNIT_CACHE_HEAD && readU32(cache.data()) == UNIT_CACHE_MAGIC && readU32(cache.data() + 4) == UNIT_CACHE_FORMAT &&
            readU64(cache.data() + 8) == key) {
            cached = m->load(cache.data() + UNIT_CACHE_HEAD, cache.size() - UNIT_CACHE_HEAD, &api_) && m->sourceHash() == c.sourceHash();
            if (!cached) { *m = ScriptModule(); }
        }
        if (!cached && !c.compile(m.get())) {
            unit->diags_ = c.diagnostics().clone();
            return false;
        }
        // 등록 전에 모두 검사(등록표에서 빼는 길이 없어 반쯤 바꾸지 않게)
        const auto owned = [&](StringView name) {
            for (const UniquePtr<Store>& s : unit->stores_) {
                if (s->name.view() == name) { return s.get(); }
            }
            return static_cast<Store*>(nullptr);
        };
        bool ok = true;
        const auto fail = [&](String why) {
            unit->diags_.pushBack(String(unit->name_.view()) + ": error YRS: " + why.view());
            ok = false;
        };
        for (uint32_t i = 0; i < m->partCount(); i++) {
            const ScriptPartInfo& p = m->partInfo(i);
            if (registry_->find(p.name.view()) && !owned(p.name.view())) { fail(String("부품 이름 '") + p.name.view() + "' 이 이미 등록되어 있습니다"); }
            for (uint32_t k = 0; k < p.fields.size(); k++) {
                const ScriptPartField& f = p.fields[k];
                if (f.name.view() == "type" || f.name.view() == "node") { fail(String("장 칸 이름 '") + f.name.view() + "' 은 쓸 수 없습니다(" + p.name.view() + ")"); }
            }
        }
        for (const ScriptUnit::Schedule& s : unit->schedules_) {
            bool found = false;
            for (uint32_t i = 0; i < m->partCount(); i++) { found = found || m->partInfo(i).name.view() == s.part.view(); }
            if (!found) { fail(String("부품 표의 '") + s.part.view() + "' 가 원본에 없습니다"); }
        }
        if (!ok) { return false; }

        Array<UniquePtr<Store>> old = static_cast<Array<UniquePtr<Store>>&&>(unit->stores_);
        unit->stores_ = Array<UniquePtr<Store>>();
        const bool editing = registry_->editing();
#if YR_SCRIPT_RELOAD
        Array<Moved> moved;
        uint32_t dropped = 0;
#endif
        for (uint32_t i = 0; i < m->partCount(); i++) {
            const ScriptPartInfo& p = m->partInfo(i);
            uint32_t periodMS = 0;
            int priority = 0;
            Reap reap = Reap::MarkCompact;
            for (const ScriptUnit::Schedule& s : unit->schedules_) {
                if (s.part.view() == p.name.view()) {
                    periodMS = s.periodMS;
                    priority = s.priority;
                    reap = s.reap;
                }
            }
            // update 훅이 없거나 편집 표식이면 돌지 않음(굽기 부품의 편집 표식과 같음 — 준비 훅도 안 부름)
            if (editing || p.update == ~0u) { periodMS = NEVER; }
            UniquePtr<Store> store = makeUnique<Store>();
            store->unit = unit;
            store->module = m.get();
            store->index = i;
            store->name = p.name.clone();
            SoftManager::Ops ops;
            ops.size = p.size;
            ops.align = p.align;
            ops.user = store.get();
            ops.construct = &opConstruct;
            ops.moveConstruct = &opMove;
            ops.destroy = &opDestroy;
            ops.update = p.update != ~0u ? &opUpdate : nullptr;
            ops.updateAll = p.update != ~0u ? &opUpdateAll : nullptr;
            ops.onDestroy = p.onDestroy != ~0u ? &opOnDestroy : nullptr;
            ops.tickBegin = &opTickBegin;
            ops.tickEnd = &opTickEnd;
            store->store = makeUnique<SoftManager>(ops, periodMS, priority, reap);

            Store* before = nullptr;
            for (const UniquePtr<Store>& s : old) {
                if (s && s->name.view() == p.name.view()) { before = s.get(); }
            }
#if YR_SCRIPT_RELOAD
            // 산 값 옮기기(새 저장소에 붙여 초깃값을 짓고 칸마다 옛 값)
            if (before && before->store) {
                CarryAll ca{ unit, before, store.get(), &moved, 0 };
                before->store->each(&carryOne, &ca);
                dropped += ca.dropped;
            }
#endif
            StageRegistry::Part d = describe(store.get(), editing);
            const bool placed = before ? registry_->replacePart(static_cast<StageRegistry::Part&&>(d))
                                       : registry_->registerPart(static_cast<StageRegistry::Part&&>(d));
            if (!placed) {
                // 앞 검사를 지난 뒤라 여기 오면 등록표 규칙(칸 이름 겹침 등)이 걸림 — 그 부품만 빠짐
                unit->diags_.pushBack(String(unit->name_.view()) + ": error YRS: 부품 '" + p.name.view() + "' 을 등록하지 못했습니다");
            }
            unit->stores_.pushBack(static_cast<UniquePtr<Store>&&>(store));
        }
        // 옛 줄: 새 판에 있으면(옮김) 버리고, 없으면 죽은 부품 — 값은 onDestroy 없이 부수고 줄은 남김
        for (UniquePtr<Store>& s : old) {
            bool kept = false;
            for (uint32_t i = 0; i < m->partCount(); i++) { kept = kept || m->partInfo(i).name.view() == s->name.view(); }
            if (kept) {
                s.reset();   // 저장소 소멸(옛 모듈로 값 소멸 — 셈도 뺌)
                continue;
            }
            s->store.reset();
            registry_->replacePart(describe(s.get(), editing));
            unit->stores_.pushBack(static_cast<UniquePtr<Store>&&>(s));
        }
        old.clear();
        // 같은 단위의 스크립트 부품 줄(PGET·PATTACH…)을 등록표 줄 칸 주소로 묶음 — 줄은 리로드에도 그 자리(죽은 줄이면 빈 핸들)
        for (uint32_t i = 0; i < m->partRefCount(); i++) {
            if (!m->partRefModule(i).empty()) { continue; }
            const StageRegistry::Part* d = registry_->find(m->partRefName(i));
            if (!d) { continue; }
            ScriptPartBind b;
            b.get = &d->get;
            b.add = &d->add;
            b.remove = &d->remove;
            b.context = &d->context;
            m->bindPart(i, b);
        }
        unit->module_ = static_cast<UniquePtr<ScriptModule>&&>(m);   // 옛 모듈은 옛 저장소가 다 부서진 뒤에 놓임
        unit->loaded_ = true;
        unit->fromCache_ = cached;
        unit->cacheKey_ = key;
#if YR_SCRIPT_RELOAD
        if (reloading) {
            unit->reinstate();
            if (dropped) {
                char num[16];
                std::snprintf(num, sizeof(num), "%u", dropped);
                logUnit(LogLevel::WARNING, *unit, "reload kept new initial values for fields whose type changed or enum name went away: ", StringView(num));
            }
            // 새 판의 onReload — 앞 부름이 같은 저장소에 붙여 dense 가 움직일 수 있어 부를 때마다 다시 찾음
            for (const Moved& mv : moved) {
                const ScriptPartInfo& p = mv.store->module->partInfo(mv.store->index);
                if (p.onReload == ~0u || !mv.store->store) { continue; }
                void* part = mv.store->store->get(mv.e).get();
                if (part) { callHook(mv.store, p.onReload, part, nullptr, mv.e); }
            }
        }
#else
        (void)reloading;
#endif
        return true;
    }
}
