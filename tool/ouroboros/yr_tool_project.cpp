#include "yr_tool_project.h"
#include "../../src/core/yr_json.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#if defined(_MSC_VER)
#   pragma comment(lib, "ole32.lib")
#   pragma comment(lib, "uuid.lib")
#endif

namespace yr::tool {

    namespace fs = std::filesystem;

    bool Project::pickFolder(const char* title, String* folder) {
        // COM 은 이 스레드에서 처음이면 STA 로 켜고 끝나면 끔. 이미 다른 꼴로 켜져 있으면(RPC_E_CHANGED_MODE) 그대로 씀.
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        bool picked = false;
        IFileOpenDialog* dialog = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
            DWORD options = 0;
            dialog->GetOptions(&options);
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            const std::wstring wtitle = fs::u8path(title ? title : "").wstring();
            dialog->SetTitle(wtitle.c_str());
            IShellItem* item = nullptr;
            PWSTR path = nullptr;
            if (SUCCEEDED(dialog->Show(nullptr)) && SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                *folder = String(fs::path(path).u8string().c_str());
                picked = true;
            }
            if (path) { CoTaskMemFree(path); }
            if (item) { item->Release(); }
            dialog->Release();
        }
        if (SUCCEEDED(init)) { CoUninitialize(); }
        return picked;
    }

    const char* Project::resultName(Result r) {
        if (r == Result::OK) { return "OK"; }
        if (r == Result::NOT_FOUND) { return "NOT_FOUND"; }
        if (r == Result::IO_ERROR) { return "IO_ERROR"; }
        if (r == Result::BAD_JSON) { return "BAD_JSON"; }
        if (r == Result::UNKNOWN_FIELD) { return "UNKNOWN_FIELD"; }
        if (r == Result::BAD_FIELD) { return "BAD_FIELD"; }
        if (r == Result::NEWER_VERSION) { return "NEWER_VERSION"; }
        return "?";
    }

    Project::Result Project::parse(StringView text, StringView folderName, Project* out, String* detail) {
        const Json j = Json::parse(text.data(), text.size());
        if (j.isDiscarded() || !j.isObject()) {
            *detail = "not a JSON object";
            return Result::BAD_JSON;
        }
        Project p;
        p.name = folderName;
        for (size_t i = 0; i < j.size(); ++i) {
            const StringView key = j.keyAt(i);
            const Json& v = j.at(i);
            if (key == "version") {
                if (!v.isInteger() || v.asInt64() < 1) {
                    *detail = "version";
                    return Result::BAD_FIELD;
                }
                if (v.asInt64() > VERSION) {
                    *detail = "version " + String::number(v.asInt64());
                    return Result::NEWER_VERSION;
                }
            }
            else if (key == "name" || key == "assets" || key == "source" || key == "code" || key == "gameExe" || key == "firstStage") {
                if (!v.isString() || v.asString()[0] == '\0') {
                    *detail = key;
                    return Result::BAD_FIELD;
                }
                const StringView s = v.asString();
                if (key == "name") { p.name = s; }
                else if (key == "assets") { p.assets = s; }
                else if (key == "source") { p.source = s; }
                else if (key == "gameExe") { p.gameExe = s; }
                else if (key == "firstStage") { p.firstStage = s; }
                else { p.code = s; }
            }
            else if (key == "export") {
                // folder·backend(빈 글 아닌 글)·packSteps(이름 배열 — 모르는 이름은 BAD_FIELD). 다른 칸은 UNKNOWN_FIELD
                if (!v.isObject()) {
                    *detail = "export";
                    return Result::BAD_FIELD;
                }
                for (size_t k = 0; k < v.size(); ++k) {
                    const StringView ek = v.keyAt(k);
                    const Json& ev = v.at(k);
                    if (ek == "folder" || ek == "backend") {
                        if (!ev.isString() || ev.asString()[0] == '\0') {
                            *detail = "export." + String(ek);
                            return Result::BAD_FIELD;
                        }
                        if (ek == "folder") { p.exportFolder = ev.asString(); }
                        else { p.exportBackend = ev.asString(); }
                    }
                    else if (ek == "packSteps") {
                        if (!ev.isArray()) {
                            *detail = "export.packSteps";
                            return Result::BAD_FIELD;
                        }
                        String steps;
                        for (size_t n = 0; n < ev.size(); ++n) {
                            const String name = ev.at(n).isString() ? String(ev.at(n).asString()) : String();
                            bool known = false;
                            for (const char* k2 : PACK_STEPS) { known = known || name == k2; }
                            if (!known) {
                                *detail = "export.packSteps " + name;
                                return Result::BAD_FIELD;
                            }
                            steps += (n ? "," : "") + name;
                        }
                        p.packSteps = std::move(steps);
                    }
                    else if (ek == "modules") {
                        if (!ev.isArray() || ev.size() == 0) {
                            *detail = "export.modules";
                            return Result::BAD_FIELD;
                        }
                        String modules;
                        for (size_t n = 0; n < ev.size(); ++n) {
                            const String name = ev.at(n).isString() ? String(ev.at(n).asString()) : String();
                            bool known = false;
                            for (const char* k2 : MODULES) { known = known || name == k2; }
                            if (!known) {
                                *detail = "export.modules " + name;
                                return Result::BAD_FIELD;
                            }
                            modules += (n ? "," : "") + name;
                        }
                        p.exportModules = std::move(modules);
                    }
                    else {
                        *detail = "export." + String(ek);
                        return Result::UNKNOWN_FIELD;
                    }
                }
            }
            else if (key == "parts") {
                // 부품 이름 → { period(0 이상 밀리초 정수 또는 "never")·priority(int32 정수)·reap(REAP_NAMES) }. 다른 칸은 UNKNOWN_FIELD
                if (!v.isObject()) {
                    *detail = "parts";
                    return Result::BAD_FIELD;
                }
                for (size_t k = 0; k < v.size(); ++k) {
                    const StringView partName = v.keyAt(k);
                    const Json& pv = v.at(k);
                    bool duplicate = false;
                    for (const PartMeta& m : p.parts) { duplicate = duplicate || m.name == partName; }
                    if (partName.empty() || duplicate || !pv.isObject()) {
                        *detail = "parts." + String(partName);
                        return Result::BAD_FIELD;
                    }
                    PartMeta meta;
                    meta.name = partName;
                    for (size_t n = 0; n < pv.size(); ++n) {
                        const StringView mk = pv.keyAt(n);
                        const Json& mv = pv.at(n);
                        if (mk == "period") {
                            if (mv.isString() && StringView(mv.asString()) == "never") { meta.periodMS = PERIOD_NEVER; }
                            else if (mv.isInteger() && mv.asInt64() >= 0 && mv.asInt64() < int64_t(PERIOD_NEVER)) { meta.periodMS = uint32_t(mv.asInt64()); }
                            else {
                                *detail = "parts." + String(partName) + ".period";
                                return Result::BAD_FIELD;
                            }
                        }
                        else if (mk == "priority") {
                            if (!mv.isInteger() || mv.asInt64() < INT32_MIN || mv.asInt64() > INT32_MAX) {
                                *detail = "parts." + String(partName) + ".priority";
                                return Result::BAD_FIELD;
                            }
                            meta.priority = int32_t(mv.asInt64());
                        }
                        else if (mk == "reap") {
                            const StringView r = mv.isString() ? StringView(mv.asString()) : StringView();
                            uint8_t found = 4;
                            for (uint8_t at = 0; at < 4; ++at) {
                                if (r == REAP_NAMES[at]) { found = at; }
                            }
                            if (found == 4) {
                                *detail = "parts." + String(partName) + ".reap";
                                return Result::BAD_FIELD;
                            }
                            meta.reap = found;
                        }
                        else {
                            *detail = "parts." + String(partName) + "." + String(mk);
                            return Result::UNKNOWN_FIELD;
                        }
                    }
                    p.parts.pushBack(std::move(meta));
                }
            }
            else if (key == "units") {
                // 단위 이름 → { folder(빈 글 아닌 글)·mode("hard"·"interpreted")·refs(이름 배열) }. 다른 칸은 UNKNOWN_FIELD, 참조 검사는 다 읽은 뒤
                if (!v.isObject()) {
                    *detail = "units";
                    return Result::BAD_FIELD;
                }
                for (size_t k = 0; k < v.size(); ++k) {
                    const StringView unitName = v.keyAt(k);
                    const Json& uv = v.at(k);
                    bool duplicate = false;
                    for (const Unit& u : p.units) { duplicate = duplicate || u.name == unitName; }
                    if (unitName.empty() || unitName == ENGINE_UNIT || duplicate || !uv.isObject()) {
                        *detail = "units." + String(unitName);
                        return Result::BAD_FIELD;
                    }
                    Unit unit;
                    unit.name = unitName;
                    for (size_t n = 0; n < uv.size(); ++n) {
                        const StringView uk = uv.keyAt(n);
                        const Json& field = uv.at(n);
                        if (uk == "folder") {
                            if (!field.isString() || field.asString()[0] == '\0') {
                                *detail = "units." + String(unitName) + ".folder";
                                return Result::BAD_FIELD;
                            }
                            unit.folder = field.asString();
                        }
                        else if (uk == "mode") {
                            // hard(굽기) · interpreted(해석 — spec-51 JR5c)
                            const StringView mode = field.isString() ? StringView(field.asString()) : StringView();
                            if (mode == "hard") { unit.interpreted = false; }
                            else if (mode == "interpreted") { unit.interpreted = true; }
                            else {
                                *detail = "units." + String(unitName) + ".mode";
                                return Result::BAD_FIELD;
                            }
                        }
                        else if (uk == "refs") {
                            if (!field.isArray()) {
                                *detail = "units." + String(unitName) + ".refs";
                                return Result::BAD_FIELD;
                            }
                            for (size_t at = 0; at < field.size(); ++at) {
                                if (!field.at(at).isString() || field.at(at).asString()[0] == '\0') {
                                    *detail = "units." + String(unitName) + ".refs";
                                    return Result::BAD_FIELD;
                                }
                                unit.refs.pushBack(String(field.at(at).asString()));
                            }
                        }
                        else if (uk == "permissions") {
                            // 해석 단위 권한 표(spec-51 「JR 남은 것」) — 칸 검사는 다 읽은 뒤 ScriptPolicy::parse 가
                            if (!field.isObject()) {
                                *detail = "units." + String(unitName) + ".permissions";
                                return Result::BAD_FIELD;
                            }
                            unit.permissions = field.dump();
                        }
                        else {
                            *detail = "units." + String(unitName) + "." + String(uk);
                            return Result::UNKNOWN_FIELD;
                        }
                    }
                    if (unit.folder.empty()) {
                        *detail = "units." + String(unitName) + ".folder";
                        return Result::BAD_FIELD;
                    }
                    if (!unit.permissions.empty() && !unit.interpreted) {
                        *detail = "units." + String(unitName) + ".permissions (interpreted units only)";
                        return Result::BAD_FIELD;
                    }
                    p.units.pushBack(std::move(unit));
                }
            }
            else if (key == "scriptSigners") {
                // 글 배열(hex 검사는 ScriptPolicy::parse 가)
                if (!v.isArray()) {
                    *detail = "scriptSigners";
                    return Result::BAD_FIELD;
                }
                for (size_t k = 0; k < v.size(); ++k) {
                    if (!v.at(k).isString()) {
                        *detail = "scriptSigners";
                        return Result::BAD_FIELD;
                    }
                    p.scriptSigners.pushBack(String(v.at(k).asString()));
                }
            }
            else if (key == "build") {
                const String s = v.isString() ? v.asString() : String();
                if (s == "static") { p.build = Build::STATIC; }
                else if (s == "dynamic") { p.build = Build::DYNAMIC; }
                else {
                    *detail = "build";
                    return Result::BAD_FIELD;
                }
            }
            else {
                *detail = key;
                return Result::UNKNOWN_FIELD;
            }
        }
        // 단위 참조: 있는 이름(또는 engine)·자기 아님·순환 없음. 순환은 참조를 단위 수만큼 따라가 자기로 돌아오는지로.
        // 해석 단위는 engine 만 참조하고, 해석 단위를 참조하는 단위는 없음(런타임이 단위 하나씩 컴파일 — spec-51 JR5c)
        for (const Unit& u : p.units) {
            for (const String& ref : u.refs) {
                bool known = ref == ENGINE_UNIT;
                for (const Unit& o : p.units) { known = known || (o.name == ref.view() && &o != &u && !o.interpreted && !u.interpreted); }
                if (!known) {
                    *detail = "units." + u.name + ".refs " + ref;
                    return Result::BAD_FIELD;
                }
            }
        }
        for (const Unit& start : p.units) {
            Array<const Unit*> frontier;
            frontier.pushBack(&start);
            for (size_t step = 0; step < p.units.size() && !frontier.empty(); ++step) {
                Array<const Unit*> next;
                for (const Unit* u : frontier) {
                    for (const String& ref : u->refs) {
                        for (const Unit& o : p.units) {
                            if (o.name != ref.view()) { continue; }
                            if (&o == &start) {
                                *detail = "units." + start.name + ".refs cycle";
                                return Result::BAD_FIELD;
                            }
                            next.pushBack(&o);
                        }
                    }
                }
                frontier = std::move(next);
            }
        }
#ifndef YR_EXPORT_GAME
        // 해석 단위 권한 정책(같은 글을 내보낸 게임은 exe 에 구운 판으로 읽음 — cmake/YrScripting.cmake)
        {
            String why;
            if (!ScriptPolicy::parse(text, &p.scriptPolicy, &why)) {
                *detail = std::move(why);
                return Result::BAD_FIELD;
            }
        }
#endif
        p.folder = out->folder.clone();
        *out = std::move(p);
        return Result::OK;
    }

    String Project::write() const {
        Json j = Json::object();
        j["version"] = VERSION;
        j["name"] = name.cStr();
        j["assets"] = assets.cStr();
        j["source"] = source.cStr();
        j["code"] = code.cStr();
        j["build"] = build == Build::DYNAMIC ? "dynamic" : "static";
        if (!gameExe.empty()) { j["gameExe"] = gameExe.cStr(); }
        if (!firstStage.empty()) { j["firstStage"] = firstStage.cStr(); }
        // 내보내기 칸은 기본과 다를 때만
        const bool defaultSteps = packSteps == "copy,stripShaders";
        if (exportFolder != "export" || !exportBackend.empty() || !defaultSteps || !exportModules.empty()) {
            Json e = Json::object();
            if (exportFolder != "export") { e["folder"] = exportFolder.cStr(); }
            if (!exportBackend.empty()) { e["backend"] = exportBackend.cStr(); }
            if (!defaultSteps) {
                Json steps = Json::array();
                for (size_t at = 0; at < packSteps.size();) {
                    size_t end = packSteps.find(',', at);
                    if (end == String::NPOS) { end = packSteps.size(); }
                    steps.pushBack(packSteps.substr(at, end - at).cStr());
                    at = end + 1;
                }
                e["packSteps"] = std::move(steps);
            }
            if (!exportModules.empty()) {
                Json modules = Json::array();
                for (size_t at = 0; at < exportModules.size();) {
                    size_t end = exportModules.find(',', at);
                    if (end == String::NPOS) { end = exportModules.size(); }
                    modules.pushBack(exportModules.substr(at, end - at).cStr());
                    at = end + 1;
                }
                e["modules"] = std::move(modules);
            }
            j["export"] = std::move(e);
        }
        // 부품 표는 있을 때만, 부품마다 기본과 다른 칸만
        if (!parts.empty()) {
            Json table = Json::object();
            for (const PartMeta& m : parts) {
                Json one = Json::object();
                if (m.periodMS == PERIOD_NEVER) { one["period"] = "never"; }
                else if (m.periodMS != 0) { one["period"] = int64_t(m.periodMS); }
                if (m.priority != 0) { one["priority"] = int64_t(m.priority); }
                if (m.reap != 1) { one["reap"] = REAP_NAMES[m.reap]; }
                table[m.name.cStr()] = std::move(one);
            }
            j["parts"] = std::move(table);
        }
        // 단위 표는 있을 때만(mode 는 늘 적음)
        if (!units.empty()) {
            Json table = Json::object();
            for (const Unit& u : units) {
                Json one = Json::object();
                one["folder"] = u.folder.cStr();
                one["mode"] = u.interpreted ? "interpreted" : "hard";
                Json refs = Json::array();
                for (const String& ref : u.refs) { refs.pushBack(ref.cStr()); }
                one["refs"] = std::move(refs);
                if (!u.permissions.empty()) { one["permissions"] = Json::parse(u.permissions.cStr(), u.permissions.size()); }
                table[u.name.cStr()] = std::move(one);
            }
            j["units"] = std::move(table);
        }
        if (!scriptSigners.empty()) {
            Json keys = Json::array();
            for (const String& k : scriptSigners) { keys.pushBack(k.cStr()); }
            j["scriptSigners"] = std::move(keys);
        }
        return j.dump(2) + "\n";
    }

    Project::Result Project::open(const String& path, Project* out, String* detail) {
        std::error_code ec;
        fs::path p = fs::u8path(path.cStr());
        if (fs::is_directory(p, ec)) { p /= FILE_NAME; }
        if (!fs::is_regular_file(p, ec)) {
            *detail = String(p.u8string().c_str());
            return Result::NOT_FOUND;
        }
        const fs::path folder = fs::absolute(p, ec).parent_path();
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            *detail = String(p.u8string().c_str());
            return Result::IO_ERROR;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Project loaded;
        loaded.folder = String(folder.u8string().c_str());
        const std::string folderName = folder.filename().u8string();
        const Result r = parse(StringView(text.data(), text.size()), StringView(folderName.data(), folderName.size()), &loaded, detail);
        if (r != Result::OK) { return r; }
        *out = std::move(loaded);
        return Result::OK;
    }

    Project::Result Project::create(const String& folder, Project* out, String* detail) {
        std::error_code ec;
        const fs::path dir = fs::absolute(fs::u8path(folder.cStr()), ec);
        if (ec || dir.empty()) {
            *detail = folder.clone();
            return Result::IO_ERROR;
        }
        fs::create_directories(dir, ec);
        if (!fs::is_directory(dir, ec)) {
            *detail = String(dir.u8string().c_str());
            return Result::IO_ERROR;
        }
        if (fs::exists(dir / FILE_NAME, ec)) { return open(String(dir.u8string().c_str()), out, detail); }
        Project p;
        p.folder = String(dir.u8string().c_str());
        p.name = String(dir.filename().u8string().c_str());
        if (p.name.empty()) { p.name = "project"; }
        for (const char* sub : { "assets", "source", "code" }) {
            fs::create_directories(dir / sub, ec);
            if (!fs::is_directory(dir / sub, ec)) {
                *detail = String((dir / sub).u8string().c_str());
                return Result::IO_ERROR;
            }
        }
        const Result r = p.save(detail);
        if (r != Result::OK) { return r; }
        *out = std::move(p);
        return Result::OK;
    }

    Project::Result Project::save(String* detail) const {
        const fs::path file = fs::u8path(folder.cStr()) / FILE_NAME;
        std::ofstream o(file, std::ios::binary | std::ios::trunc);
        const String text = write();
        if (!o || !o.write(text.data(), std::streamsize(text.size()))) {
            *detail = String(file.u8string().c_str());
            return Result::IO_ERROR;
        }
        o.close();
        if (!o) {
            *detail = String(file.u8string().c_str());
            return Result::IO_ERROR;
        }
        return Result::OK;
    }

    String Project::assetsPath() const { return String((fs::u8path(folder.cStr()) / fs::u8path(assets.cStr())).lexically_normal().u8string().c_str()); }
    String Project::sourcePath() const { return String((fs::u8path(folder.cStr()) / fs::u8path(source.cStr())).lexically_normal().u8string().c_str()); }
    String Project::gameExePath() const {
        return gameExe.empty() ? String() : String((fs::u8path(folder.cStr()) / fs::u8path(gameExe.cStr())).lexically_normal().u8string().c_str());
    }
    String Project::exportPath() const { return String((fs::u8path(folder.cStr()) / fs::u8path(exportFolder.cStr())).lexically_normal().u8string().c_str()); }
    String Project::codePath() const { return String((fs::u8path(folder.cStr()) / fs::u8path(code.cStr())).lexically_normal().u8string().c_str()); }
}
