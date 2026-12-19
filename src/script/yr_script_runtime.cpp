#include "yr_script_runtime.h"

#include "../core/yr_log.h"
#include "../core/yr_soft_manager.h"
#include "../core/yr_stage.h"
#include "yr_script_compiler.h"

#include <cstring>

namespace yr {

    /// 부품 하나의 저장소. SoftManager::Ops::user 와 StageRegistry::Part::context 가 이것을 가리킴(typeId 도 이 주소).
    struct ScriptUnit::Store {
        ScriptUnit* unit = nullptr;
        uint32_t index = 0;
        UniquePtr<SoftManager> store;
    };

    /// 이 파일의 저장소 ops 가 단위 안쪽에 닿는 길.
    struct ScriptRuntimeAccess {
        using Store = ScriptUnit::Store;
        static ScriptVm& vm(ScriptUnit& u) { return u.runtime_->vm_; }
        static ScriptBudget& budget(ScriptUnit& u) { return u.budget_; }
        static void settle(ScriptUnit& u, ScriptStatus s) { u.settle(s); }
    };

    namespace {
        using Store = ScriptRuntimeAccess::Store;

        void logUnit(LogLevel level, const ScriptUnit& u, const char* what, StringView detail) {
            String line = String("script unit '") + u.name() + "': " + what;
            if (!detail.empty()) { line += detail; }
            line += "\n";
            detail::logLine(line.cStr(), level);
        }

        bool stageType(const ScriptPartField& f, StageFieldDesc* d) {
            using B = ScriptModuleBuilder;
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
            const ScriptModule& m = u.module();
            const ScriptPartInfo& p = m.partInfo(s->index);
            std::memset(at, 0, p.size);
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
            const ScriptModule& m = s->unit->module();
            m.moveConstructValue(m.partInfo(s->index).type, at, from);
        }
        void opDestroy(void* user, void* at) {
            Store* s = static_cast<Store*>(user);
            const ScriptModule& m = s->unit->module();
            const uint16_t type = m.partInfo(s->index).type;
            ScriptRuntimeAccess::budget(*s->unit).used -= m.heapBytes(type, at);
            m.destroyValue(type, at);
        }
        /// 훅 하나 부르기: self·(dt)·Entity 포인터 칸.
        void callHook(Store* s, uint32_t func, void* part, const float* dt, const Entity& e) {
            ScriptUnit& u = *s->unit;
            if (func == ~0u || u.demoted()) { return; }
            uint64_t args[3] = {};
            uint32_t n = 0;
            args[n++] = uint64_t(reinterpret_cast<uintptr_t>(part));
            if (dt) { std::memcpy(&args[n++], dt, sizeof(float)); }
            args[n++] = uint64_t(reinterpret_cast<uintptr_t>(&e));
            const ScriptStatus st = ScriptRuntimeAccess::vm(u).call(u.module(), func, args, n * 8u, nullptr, u.permissions().limits,
                                                                    &ScriptRuntimeAccess::budget(u));
            ScriptRuntimeAccess::settle(u, st);
        }
        void opUpdate(void* user, void* part, size_t dt, const Entity& e) {
            Store* s = static_cast<Store*>(user);
            const float seconds = float(double(dt) * 1e-9);
            callHook(s, s->unit->module().partInfo(s->index).update, part, &seconds, e);
        }
        void opOnDestroy(void* user, void* part, const Entity& e) {
            Store* s = static_cast<Store*>(user);
            callHook(s, s->unit->module().partInfo(s->index).onDestroy, part, nullptr, e);
        }

        // ---- 등록표 Part(context = Store)

        void* partAdd(void* context, const Entity& e) { return static_cast<Store*>(context)->store->add(e).get(); }
        void* partGet(void* context, const Entity& e) { return static_cast<Store*>(context)->store->get(e).get(); }
        void partRemove(void* context, const Entity& e) { static_cast<Store*>(context)->store->remove(e); }
        void partEach(void* context, void (*fn)(void* user, void* part, const Entity& e), void* user) {
            static_cast<Store*>(context)->store->each(fn, user);
        }
        void partReady(void* context, void* part, const Entity& e) {
            Store* s = static_cast<Store*>(context);
            callHook(s, s->unit->module().partInfo(s->index).onReady, part, nullptr, e);
        }
    }

    // ======================================================================== ScriptUnit

    ScriptUnit::ScriptUnit(ScriptRuntime* runtime, StringView name, const ScriptPermissions& permissions)
        : runtime_(runtime), name_(name), permissions_(permissions.clone()) {
        budget_.limit = permissions_.memory;
    }

    void ScriptUnit::addSource(StringView path, StringView text) {
        Source s;
        s.path = String(path);
        s.text = String(text);
        sources_.pushBack(static_cast<Source&&>(s));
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
        unit->diags_.clear();
        ScriptCompiler c;
        for (const ScriptUnit::Source& s : unit->sources_) { c.addSource(s.path.view(), s.text.view()); }
        c.setApi(&api_, unit->permissions_);
        ScriptModule m;
        if (!c.compile(&m)) {
            unit->diags_ = c.diagnostics().clone();
            return false;
        }
        // 등록 전에 모두 검사(등록표에서 빼는 길이 없어 반쯤 등록하지 않게)
        bool ok = true;
        const auto fail = [&](String why) {
            unit->diags_.pushBack(String(unit->name_.view()) + ": error YRS: " + why.view());
            ok = false;
        };
        for (uint32_t i = 0; i < m.partCount(); i++) {
            const ScriptPartInfo& p = m.partInfo(i);
            if (registry_->find(p.name.view())) { fail(String("부품 이름 '") + p.name.view() + "' 이 이미 등록되어 있습니다"); }
            for (uint32_t k = 0; k < p.fields.size(); k++) {
                const ScriptPartField& f = p.fields[k];
                if (f.name.view() == "type" || f.name.view() == "node") { fail(String("장 칸 이름 '") + f.name.view() + "' 은 쓸 수 없습니다(" + p.name.view() + ")"); }
            }
        }
        for (const ScriptUnit::Schedule& s : unit->schedules_) {
            bool found = false;
            for (uint32_t i = 0; i < m.partCount(); i++) { found = found || m.partInfo(i).name.view() == s.part.view(); }
            if (!found) { fail(String("부품 표의 '") + s.part.view() + "' 가 원본에 없습니다"); }
        }
        if (!ok) { return false; }
        unit->module_ = static_cast<ScriptModule&&>(m);
        const ScriptModule& mod = unit->module_;
        const bool editing = registry_->editing();
        for (uint32_t i = 0; i < mod.partCount(); i++) {
            const ScriptPartInfo& p = mod.partInfo(i);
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
            store->index = i;
            SoftManager::Ops ops;
            ops.size = p.size;
            ops.align = p.align;
            ops.user = store.get();
            ops.construct = &opConstruct;
            ops.moveConstruct = &opMove;
            ops.destroy = &opDestroy;
            ops.update = p.update != ~0u ? &opUpdate : nullptr;
            ops.onDestroy = p.onDestroy != ~0u ? &opOnDestroy : nullptr;
            store->store = makeUnique<SoftManager>(ops, periodMS, priority, reap);

            StageRegistry::Part d;
            d.name = p.name.clone();
            d.typeId = size_t(reinterpret_cast<uintptr_t>(store.get()));
            d.context = store.get();
            d.add = &partAdd;
            d.get = &partGet;
            d.remove = &partRemove;
            d.each = &partEach;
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
            if (!registry_->registerPart(static_cast<StageRegistry::Part&&>(d))) {
                // 앞 검사를 지난 뒤라 여기 오면 등록표 규칙(칸 이름 겹침 등)이 걸림 — 그 부품만 빠짐
                unit->diags_.pushBack(String(unit->name_.view()) + ": error YRS: 부품 '" + p.name.view() + "' 을 등록하지 못했습니다");
            }
            unit->stores_.pushBack(static_cast<UniquePtr<Store>&&>(store));
        }
        unit->loaded_ = true;
        return true;
    }
}
