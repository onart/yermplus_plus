// 게임의 해석 단위 권한 정책(spec-51 「JR 남은 것」). 설명은 yr_script_policy.h.
#include "yr_script_policy.h"

#include "../core/yr_json.h"

#include <cstdint>

namespace yr {

    bool ScriptPolicy::parse(StringView text, ScriptPolicy* out, String* error) {
        auto fail = [error](StringView what) {
            if (error) { *error = String("script policy: ") + what; }
            return false;
        };
        const Json j = Json::parse(text.data(), text.size());
        if (!j.isObject()) { return fail("not a JSON object"); }
        ScriptPolicy p;
        // 공개 키(hex 64자, 대소문자 모두)
        const Json& keys = j["scriptSigners"];
        if (!keys.isNull()) {
            if (!keys.isArray()) { return fail("scriptSigners is not an array"); }
            for (size_t k = 0; k < keys.size(); k++) {
                size_t length = 0;
                const char* s = keys.at(k).isString() ? keys.at(k).asString(&length) : nullptr;
                ScriptKey key;
                bool ok = s && length == sizeof(key.bytes) * 2;
                for (size_t c = 0; ok && c < length; c++) {
                    const char h = s[c];
                    const int v = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    ok = v >= 0;
                    if (ok) { key.bytes[c / 2] = uint8_t(key.bytes[c / 2] | (c % 2 ? v : v << 4)); }
                }
                if (!ok) { return fail("scriptSigners: a key is not 64 hex digits"); }
                p.signers_.pushBack(key);
            }
        }
        const Json& units = j["units"];
        if (!units.isNull() && !units.isObject()) { return fail("units is not an object"); }
        for (size_t u = 0; units.isObject() && u < units.size(); u++) {
            const StringView name = units.keyAt(u);
            if (!units.at(u).isObject()) { continue; }
            const Json& perm = units.at(u)["permissions"];
            if (perm.isNull()) { continue; }
            const String where = String("units.") + name + ".permissions";
            if (!perm.isObject()) { return fail((where + " is not an object").view()); }
            // base 먼저(차례와 상관없이 덮어쓰기가 그 위에)
            ScriptPermissions t = ScriptPermissions::modded();
            const Json& base = perm["base"];
            if (!base.isNull()) {
                const StringView b = base.isString() ? StringView(base.asString()) : StringView();
                if (b == "delivered") { t = ScriptPermissions::delivered(); }
                else if (b != "modded") { return fail((where + ".base is not delivered or modded").view()); }
            }
            bool isSigned = false;
            for (size_t f = 0; f < perm.size(); f++) {
                const StringView key = perm.keyAt(f);
                const Json& v = perm.at(f);
                const String at = where + "." + key;
                // 정수 칸: 0 이상, 칸 폭 안
                const bool count = v.isInteger() && (v.isUnsigned() || v.asInt64() >= 0);
                const uint64_t n = count ? v.asUint64() : 0;
                if (key == "base") { continue; }
                else if (key == "modules" || key == "removed") {
                    if (!v.isArray()) { return fail((at + " is not an array of names").view()); }
                    Array<String>& list = key == "modules" ? t.modules : t.removed;
                    list.clear();
                    for (size_t k = 0; k < v.size(); k++) {
                        if (!v.at(k).isString() || v.at(k).asString()[0] == '\0') { return fail((at + " is not an array of names").view()); }
                        list.pushBack(String(v.at(k).asString()));
                    }
                    if (key == "modules") { t.allModules = false; }
                }
                else if (key == "outside" || key == "signed") {
                    if (!v.isBool()) { return fail((at + " is not true or false").view()); }
                    if (key == "outside") { t.outside = v.asBool(); }
                    else { isSigned = v.asBool(); }
                }
                else if (key == "steps") {
                    if (!count) { return fail((at + " is not a count").view()); }
                    t.limits.steps = n;
                }
                else if (key == "depth" || key == "strikes") {
                    if (!count || n > UINT32_MAX) { return fail((at + " is not a 32-bit count").view()); }
                    if (key == "depth") { t.limits.depth = uint32_t(n); }
                    else { t.strikes = uint32_t(n); }
                }
                else if (key == "timeMs") {
                    if (!count || n > uint64_t(INT64_MAX / 1000000)) { return fail((at + " is not a count of milliseconds").view()); }
                    t.limits.timeNs = int64_t(n) * 1000000;
                }
                else if (key == "memory") {
                    if (!count || n > uint64_t(INT64_MAX)) { return fail((at + " is not a count of bytes").view()); }
                    t.memory = int64_t(n);
                }
                else { return fail((at + " is not a known field").view()); }
            }
            if (isSigned) {
                if (p.signers_.empty()) { return fail((where + ".signed needs scriptSigners").view()); }
                for (const ScriptKey& k : p.signers_) { t.signers.pushBack(k); }
            }
            Entry e;
            e.unit = String(name);
            e.permissions = static_cast<ScriptPermissions&&>(t);
            p.units_.pushBack(static_cast<Entry&&>(e));
        }
        *out = static_cast<ScriptPolicy&&>(p);
        return true;
    }

    ScriptPermissions ScriptPolicy::permissionsFor(StringView unit) const {
        for (const Entry& e : units_) {
            if (e.unit.view() == unit) { return e.permissions.clone(); }
        }
        return ScriptPermissions::modded();
    }
}
