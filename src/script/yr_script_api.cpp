#include "yr_script_api.h"

#include "../core/yr_stage.h"

#include <cstring>

namespace yr {

    ScriptApi::ScriptApi(const ScriptApiModule* const* modules, uint32_t count, const StageRegistry* registry)
        : modules_(modules), count_(modules ? count : 0), registry_(registry) {}

    uint64_t ScriptApi::fingerprint() const {
        uint64_t h = 1469598103934665603ull;
        const auto bytes = [&](const void* p, size_t n) {
            const uint8_t* b = static_cast<const uint8_t*>(p);
            for (size_t i = 0; i < n; i++) { h = (h ^ b[i]) * 1099511628211ull; }
        };
        const auto text = [&](const char* s) {
            const size_t n = s ? std::strlen(s) : 0;
            bytes(s, n);
            bytes("", 1);
        };
        const auto num = [&](uint32_t v) { bytes(&v, sizeof(v)); };
        num(count_);
        for (uint32_t i = 0; i < count_; i++) {
            const ScriptApiModule& m = *modules_[i];
            text(m.name);
            num(m.typeCount);
            for (uint32_t k = 0; k < m.typeCount; k++) {
                const ScriptApiType& t = m.types[k];
                text(t.name);
                text(t.kind);
                text(t.target);
                num(t.size);
                num(t.align);
                num(t.flags);
            }
            num(m.fieldCount);
            for (uint32_t k = 0; k < m.fieldCount; k++) {
                text(m.fields[k].owner);
                text(m.fields[k].name);
                text(m.fields[k].type);
            }
            num(m.functionCount);
            for (uint32_t k = 0; k < m.functionCount; k++) {
                text(m.functions[k].owner);
                text(m.functions[k].name);
                text(m.functions[k].type);
                num(m.functions[k].flags);
            }
        }
        return h;
    }

    const ScriptApiModule* ScriptApi::findModule(StringView name) const {
        for (uint32_t i = 0; i < count_; i++) {
            if (StringView(modules_[i]->name) == name) { return modules_[i]; }
        }
        return nullptr;
    }

    const ScriptApiFunction* ScriptApi::findFunction(StringView module, StringView owner, StringView name, StringView type) const {
        const ScriptApiModule* m = findModule(module);
        if (!m) { return nullptr; }
        for (uint32_t i = 0; i < m->functionCount; i++) {
            const ScriptApiFunction& f = m->functions[i];
            if (StringView(f.name) == name && StringView(f.owner) == owner && StringView(f.type) == type) { return &f; }
        }
        return nullptr;
    }

    const ScriptApiField* ScriptApi::findField(StringView module, StringView owner, StringView name) const {
        const ScriptApiModule* m = findModule(module);
        if (!m) { return nullptr; }
        for (uint32_t i = 0; i < m->fieldCount; i++) {
            const ScriptApiField& f = m->fields[i];
            if (StringView(f.name) == name && StringView(f.owner) == owner) { return &f; }
        }
        return nullptr;
    }

    const ScriptApiType* ScriptApi::findType(StringView module, StringView name) const {
        const ScriptApiModule* m = findModule(module);
        if (!m) { return nullptr; }
        for (uint32_t i = 0; i < m->typeCount; i++) {
            if (StringView(m->types[i].name) == name) { return &m->types[i]; }
        }
        return nullptr;
    }

    static ScriptPartBind bindOf(const StageRegistry::Part& p) {
        ScriptPartBind b;
        b.get = &p.get;
        b.add = &p.add;
        b.remove = &p.remove;
        b.context = &p.context;
        return b;
    }

    bool ScriptApi::findPart(const ScriptApiType& t, ScriptPartBind* out) const {
        if (!registry_ || !t.typeId) { return false; }
        // 싣기·컴파일 때만 — 등록 순으로 훑음(findType 은 등록표 안쪽)
        const size_t id = t.typeId();
        for (size_t i = 0; i < registry_->partCount(); i++) {
            const StageRegistry::Part* p = registry_->partAt(i);
            if (p->typeId != id) { continue; }
            if (!p->get || !p->add) { return false; }
            *out = bindOf(*p);
            return true;
        }
        return false;
    }

    ScriptPermissions ScriptPermissions::delivered() {
        ScriptPermissions p;
        p.allModules = true;
        p.outside = true;
        return p;
    }

    ScriptPermissions ScriptPermissions::modded() {
        ScriptPermissions p;
        p.allModules = true;
        p.outside = false;
        p.limits.steps = 10000000;
        p.limits.depth = 128;
        p.memory = int64_t(64) << 20;
        p.strikes = 3;
        return p;
    }

    ScriptPermissions ScriptPermissions::clone() const {
        ScriptPermissions p;
        p.allModules = allModules;
        for (const String& m : modules) { p.modules.pushBack(m.clone()); }
        for (const String& r : removed) { p.removed.pushBack(r.clone()); }
        p.outside = outside;
        p.limits = limits;
        p.memory = memory;
        p.strikes = strikes;
        for (const ScriptKey& k : signers) { p.signers.pushBack(k); }
        return p;
    }

    bool ScriptPermissions::moduleOpen(StringView module) const {
        if (allModules) { return true; }
        for (const String& m : modules) {
            if (m.view() == module) { return true; }
        }
        return false;
    }

    bool ScriptPermissions::symbolRemoved(StringView symbol) const {
        for (const String& r : removed) {
            if (r.view() == symbol) { return true; }
        }
        return false;
    }

}
