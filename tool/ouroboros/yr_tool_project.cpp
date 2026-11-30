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
        if (exportFolder != "export" || !exportBackend.empty() || !defaultSteps) {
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
