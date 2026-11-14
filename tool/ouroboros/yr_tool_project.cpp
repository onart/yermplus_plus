#include "yr_tool_project.h"
#include "../../externals/nlohmann_json/json.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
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

    bool Project::pickFolder(const char* title, std::string* folder) {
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
                *folder = fs::path(path).u8string();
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

    Project::Result Project::parse(const std::string& text, const std::string& folderName, Project* out, std::string* detail) {
        using Json = nlohmann::ordered_json;
        const Json j = Json::parse(text, nullptr, false);
        if (j.is_discarded() || !j.is_object()) {
            *detail = "not a JSON object";
            return Result::BAD_JSON;
        }
        Project p;
        p.name = folderName;
        for (auto it = j.begin(); it != j.end(); ++it) {
            const std::string& key = it.key();
            const Json& v = it.value();
            if (key == "version") {
                if (!v.is_number_integer() || v.get<int64_t>() < 1) {
                    *detail = "version";
                    return Result::BAD_FIELD;
                }
                if (v.get<int64_t>() > VERSION) {
                    *detail = "version " + std::to_string(v.get<int64_t>());
                    return Result::NEWER_VERSION;
                }
            }
            else if (key == "name" || key == "assets" || key == "source" || key == "code" || key == "gameExe") {
                if (!v.is_string() || v.get_ref<const std::string&>().empty()) {
                    *detail = key;
                    return Result::BAD_FIELD;
                }
                const std::string& s = v.get_ref<const std::string&>();
                if (key == "name") { p.name = s; }
                else if (key == "assets") { p.assets = s; }
                else if (key == "source") { p.source = s; }
                else if (key == "gameExe") { p.gameExe = s; }
                else { p.code = s; }
            }
            else if (key == "build") {
                const std::string s = v.is_string() ? v.get<std::string>() : std::string();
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
        p.folder = out->folder;
        *out = std::move(p);
        return Result::OK;
    }

    std::string Project::write() const {
        using Json = nlohmann::ordered_json;
        Json j = Json::object();
        j["version"] = VERSION;
        j["name"] = name;
        j["assets"] = assets;
        j["source"] = source;
        j["code"] = code;
        j["build"] = build == Build::DYNAMIC ? "dynamic" : "static";
        if (!gameExe.empty()) { j["gameExe"] = gameExe; }
        return j.dump(2) + "\n";
    }

    Project::Result Project::open(const std::string& path, Project* out, std::string* detail) {
        std::error_code ec;
        fs::path p = fs::u8path(path);
        if (fs::is_directory(p, ec)) { p /= FILE_NAME; }
        if (!fs::is_regular_file(p, ec)) {
            *detail = p.u8string();
            return Result::NOT_FOUND;
        }
        const fs::path folder = fs::absolute(p, ec).parent_path();
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            *detail = p.u8string();
            return Result::IO_ERROR;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Project loaded;
        loaded.folder = folder.u8string();
        const Result r = parse(text, folder.filename().u8string(), &loaded, detail);
        if (r != Result::OK) { return r; }
        *out = std::move(loaded);
        return Result::OK;
    }

    Project::Result Project::create(const std::string& folder, Project* out, std::string* detail) {
        std::error_code ec;
        const fs::path dir = fs::absolute(fs::u8path(folder), ec);
        if (ec || dir.empty()) {
            *detail = folder;
            return Result::IO_ERROR;
        }
        fs::create_directories(dir, ec);
        if (!fs::is_directory(dir, ec)) {
            *detail = dir.u8string();
            return Result::IO_ERROR;
        }
        if (fs::exists(dir / FILE_NAME, ec)) { return open(dir.u8string(), out, detail); }
        Project p;
        p.folder = dir.u8string();
        p.name = dir.filename().u8string();
        if (p.name.empty()) { p.name = "project"; }
        for (const char* sub : { "assets", "source", "code" }) {
            fs::create_directories(dir / sub, ec);
            if (!fs::is_directory(dir / sub, ec)) {
                *detail = (dir / sub).u8string();
                return Result::IO_ERROR;
            }
        }
        const Result r = p.save(detail);
        if (r != Result::OK) { return r; }
        *out = std::move(p);
        return Result::OK;
    }

    Project::Result Project::save(std::string* detail) const {
        const fs::path file = fs::u8path(folder) / FILE_NAME;
        std::ofstream o(file, std::ios::binary | std::ios::trunc);
        const std::string text = write();
        if (!o || !o.write(text.data(), std::streamsize(text.size()))) {
            *detail = file.u8string();
            return Result::IO_ERROR;
        }
        o.close();
        if (!o) {
            *detail = file.u8string();
            return Result::IO_ERROR;
        }
        return Result::OK;
    }

    std::string Project::assetsPath() const { return (fs::u8path(folder) / fs::u8path(assets)).lexically_normal().u8string(); }
    std::string Project::sourcePath() const { return (fs::u8path(folder) / fs::u8path(source)).lexically_normal().u8string(); }
    std::string Project::gameExePath() const {
        return gameExe.empty() ? std::string() : (fs::u8path(folder) / fs::u8path(gameExe)).lexically_normal().u8string();
    }
    std::string Project::codePath() const { return (fs::u8path(folder) / fs::u8path(code)).lexically_normal().u8string(); }
}
