#include "yr_scripting_project.h"

#include <climits>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "yr_json.h"

namespace yrs {

    namespace fs = std::filesystem;

    bool ProjectFile::readFile(const String& path, String* out) {
        std::ifstream in(fs::u8path(path.cStr()), std::ios::binary);
        if (!in) { return false; }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        *out = String(text.data(), text.size());
        return true;
    }

    bool ProjectFile::readMeta(const String& path, Array<PartMeta>* meta, String* error) {
        String text;
        if (!readFile(path, &text)) {
            *error = path + ": error YRS: 프로젝트 파일을 읽을 수 없습니다";
            return false;
        }
        const yr::Json j = yr::Json::parse(text.data(), text.size());
        if (j.isDiscarded() || !j.isObject()) {
            *error = path + ": error YRS: 프로젝트 파일이 JSON 객체가 아닙니다";
            return false;
        }
        const yr::Json& parts = j["parts"];
        if (parts.isNull()) { return true; }
        auto bad = [&](const String& what) {
            *error = path + ": error YRS: \"parts\" 의 " + what.view() + " 가 틀렸습니다";
            return false;
        };
        if (!parts.isObject()) { return bad(String("표")); }
        for (size_t k = 0; k < parts.size(); ++k) {
            const StringView name = parts.keyAt(k);
            const yr::Json& pv = parts.at(k);
            bool duplicate = false;
            for (const PartMeta& m : *meta) { duplicate = duplicate || m.name == name; }
            if (name.empty() || duplicate || !pv.isObject()) { return bad(String(name)); }
            PartMeta m;
            m.name = String(name);
            for (size_t n = 0; n < pv.size(); ++n) {
                const StringView key = pv.keyAt(n);
                const yr::Json& v = pv.at(n);
                if (key == "period") {
                    if (v.isString() && StringView(v.asString()) == "never") { m.periodMS = PERIOD_NEVER; }
                    else if (v.isInteger() && v.asInt64() >= 0 && v.asInt64() < int64_t(PERIOD_NEVER)) { m.periodMS = uint32_t(v.asInt64()); }
                    else { return bad(String(name) + ".period"); }
                }
                else if (key == "priority") {
                    if (!v.isInteger() || v.asInt64() < INT32_MIN || v.asInt64() > INT32_MAX) { return bad(String(name) + ".priority"); }
                    m.priority = int32_t(v.asInt64());
                }
                else if (key == "reap") {
                    const StringView r = v.isString() ? StringView(v.asString()) : StringView();
                    uint8_t found = 4;
                    for (uint8_t at = 0; at < 4; ++at) {
                        if (r == REAP_NAMES[at]) { found = at; }
                    }
                    if (found == 4) { return bad(String(name) + ".reap"); }
                    m.reap = found;
                }
                else { return bad(String(name) + "." + key); }
            }
            meta->pushBack(std::move(m));
        }
        return true;
    }

    bool ProjectFile::readUnits(const String& path, Array<UnitDesc>* units, String* error) {
        String text;
        if (!readFile(path, &text)) {
            *error = path + ": error YRS: 프로젝트 파일을 읽을 수 없습니다";
            return false;
        }
        const yr::Json j = yr::Json::parse(text.data(), text.size());
        const yr::Json& table = j.isObject() ? j["units"] : j;
        auto bad = [&](const String& what) {
            *error = path + ": error YRS: \"units\" 의 " + what.view() + " 가 틀렸습니다";
            return false;
        };
        if (!j.isObject()) { return bad(String("파일")); }
        if (table.isNull()) { return true; }
        if (!table.isObject()) { return bad(String("표")); }
        for (size_t k = 0; k < table.size(); ++k) {
            const StringView name = table.keyAt(k);
            const yr::Json& u = table.at(k);
            bool ident = !name.empty() && !(name[0] >= '0' && name[0] <= '9');
            for (char c : name) { ident = ident && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'); }
            bool duplicate = name == "engine";
            for (const UnitDesc& d : *units) { duplicate = duplicate || d.name == name; }
            if (!ident || duplicate || !u.isObject() || !u["folder"].isString() || u["folder"].asString()[0] == '\0') { return bad(String(name)); }
            UnitDesc d;
            d.name = String(name);
            d.folder = u["folder"].asString();
            // hard(굽기)·interpreted(해석 — 굽지 않으므로 생성기의 단위 목록에서 뺌, 참조 규칙은 아래·spec-51 JR5c)
            const StringView mode = u["mode"].isString() ? StringView(u["mode"].asString()) : StringView("hard");
            if (!u["mode"].isNull() && !u["mode"].isString()) { return bad(String(name) + ".mode"); }
            if (mode != "hard" && mode != "interpreted") { return bad(String(name) + ".mode"); }
            d.interpreted = mode == "interpreted";
            const yr::Json& refs = u["refs"];
            if (!refs.isNull()) {
                if (!refs.isArray()) { return bad(String(name) + ".refs"); }
                for (size_t r = 0; r < refs.size(); ++r) {
                    if (!refs.at(r).isString()) { return bad(String(name) + ".refs"); }
                    d.refs.pushBack(String(refs.at(r).asString()));
                }
            }
            units->pushBack(std::move(d));
        }
        for (const UnitDesc& d : *units) {
            for (const String& ref : d.refs) {
                bool known = ref == StringView("engine");
                for (const UnitDesc& o : *units) { known = known || (o.name == ref.view() && &o != &d && !o.interpreted && !d.interpreted); }
                if (!known) { return bad(d.name + ".refs " + ref); }
            }
        }
        return true;
    }

    bool ProjectFile::scanScripts(const String& folder, Array<String>* rels, String* error) {
        std::error_code ec;
        const fs::path root = fs::u8path(folder.cStr());
        if (!fs::is_directory(root, ec)) {
            *error = folder + ": error YRS: 굽기 단위 폴더가 없습니다";
            return false;
        }
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".yrs") { continue; }
            const std::string rel = it->path().lexically_relative(root).generic_u8string();
            String one(rel.data(), rel.size());
            // 끼워 넣기 정렬(원본은 적음 — <algorithm> 지양)
            size_t at = rels->size();
            while (at > 0 && (*rels)[at - 1].view().compare(one.view()) > 0) { --at; }
            rels->insert(rels->begin() + at, std::move(one));
        }
        if (ec) { *error = folder + ": error YRS: 굽기 단위 폴더를 훑지 못했습니다"; }
        return !ec;
    }
}
