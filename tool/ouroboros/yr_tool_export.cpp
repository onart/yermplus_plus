#include "yr_tool_export.h"
#include "../../src/core/yr_json.h"
#include "../../src/core/yr_map.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/script/yr_script_bundle.h"
#include "yr_tool_project.h"

#include <chrono>
#include <cstring>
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
#include <shellapi.h>
#if defined(_MSC_VER)
#   pragma comment(lib, "shell32.lib")
#endif

namespace yr::tool {

    namespace fs = std::filesystem;

    // ------------------------------------------------------------------ ExportChain

    ExportChain::~ExportChain() {
        cancel();
        if (thread_.joinable()) { thread_.join(); }
    }

    const char* ExportChain::stepName(Step s) {
        switch (s) {
            case Step::CONSOLIDATE: return "consolidate";
            case Step::PACK: return "pack";
            case Step::PACK_STEPS: return "packSteps";
            case Step::BUILD: return "build";
            case Step::ASSEMBLE: return "assemble";
            case Step::SWAP: return "swap";
            case Step::DONE: return "done";
        }
        return "?";
    }

    const char* ExportChain::resultName(Result r) {
        switch (r) {
            case Result::NONE: return "none";
            case Result::RUNNING: return "running";
            case Result::OK: return "ok";
            case Result::FAILED: return "failed";
            case Result::CANCELLED: return "cancelled";
        }
        return "?";
    }

    String ExportChain::exeName(const String& projectName) {
        String out;
        for (char c : projectName) {
            const unsigned char u = static_cast<unsigned char>(c);
            const bool bad = u < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*';
            out += bad ? '_' : c;
        }
        while (!out.empty() && (out.back() == '.' || out.back() == ' ')) { out.popBack(); }
        if (out.empty()) { out = "game"; }
        return out;
    }

    bool ExportChain::checkPack(const String& path, String* error) {
        std::ifstream in(fs::u8path(path.cStr()), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in.is_open()) {
            *error = "cannot read " + path;
            return false;
        }
        PackFileHeader h{};
        if (bytes.size() < sizeof(h)) {
            *error = "pack too small: " + path;
            return false;
        }
        std::memcpy(&h, bytes.data(), sizeof(h));
        if (h.magic != PACK_FILE_MAGIC || h.version != PACK_FILE_VERSION) {
            *error = "not a pack of this version: " + path;
            return false;
        }
        const uint64_t tables = sizeof(h) + uint64_t(h.bundleCount) * sizeof(PackBundle) + uint64_t(h.regionCount) * sizeof(PackRegion)
            + uint64_t(h.entryCount) * sizeof(PackEntry) + h.pathBytes;
        if (h.fileSize != bytes.size() || tables > bytes.size()) {
            *error = "pack size does not match its table: " + path;
            return false;
        }
        const char* regions = bytes.data() + sizeof(h) + size_t(h.bundleCount) * sizeof(PackBundle);
        for (uint32_t i = 0; i < h.regionCount; ++i) {
            PackRegion r{};
            std::memcpy(&r, regions + size_t(i) * sizeof(PackRegion), sizeof(r));
            if (r.bundle >= h.bundleCount || r.offset > bytes.size() || r.storedSize > bytes.size() - r.offset) {
                *error = "pack region " + String::number(i) + " outside the file: " + path;
                return false;
            }
        }
        const char* entries = regions + size_t(h.regionCount) * sizeof(PackRegion);
        for (uint32_t i = 0; i < h.entryCount; ++i) {
            PackEntry e{};
            std::memcpy(&e, entries + size_t(i) * sizeof(PackEntry), sizeof(e));
            if (e.region >= h.regionCount || uint64_t(e.pathOffset) + e.pathLength > h.pathBytes) {
                *error = "pack entry " + String::number(i) + " outside its table: " + path;
                return false;
            }
        }
        return true;
    }

    void ExportChain::staleCheck(const String& assets, const String& source, Array<String>* warnings) {
        std::error_code ec;
        const fs::path aroot = fs::u8path(assets.cStr()), sroot = fs::u8path(source.cStr());
        // ① 원본: 확장자 뺀 상대 경로 → (가장 새 시각, 그 파일)
        struct Newest {
            fs::file_time_type time;
            String file;
        };
        Map<String, Newest> sources;
        if (fs::is_directory(sroot, ec)) {
            for (fs::recursive_directory_iterator it(sroot, ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_regular_file(ec)) { continue; }
                fs::path rel = it->path().lexically_relative(sroot);
                const String file(rel.generic_u8string().c_str());
                rel.replace_extension();
                const String stem(rel.generic_u8string().c_str());
                const fs::file_time_type t = fs::last_write_time(it->path(), ec);
                Newest* n = sources.find(stem);
                if (!n) { sources.tryEmplace(stem.clone(), Newest{ t, file.clone() }); }
                else if (t > n->time) {
                    n->time = t;
                    n->file = file.clone();
                }
            }
        }
        if (!fs::is_directory(aroot, ec)) { return; }
        ec.clear();
        for (fs::recursive_directory_iterator it(aroot, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) { continue; }
            const fs::path& p = it->path();
            const std::string ext = p.extension().u8string();
            if (ext == ".journal" || ext == ".d") { continue; }
            const fs::file_time_type baked = fs::last_write_time(p, ec);
            fs::path rel = p.lexically_relative(aroot);
            const String bakedName(rel.generic_u8string().c_str());
            rel.replace_extension();
            const Newest* n = sources.find(String(rel.generic_u8string().c_str()));
            if (n && n->time > baked) { warnings->pushBack("stale baked asset: " + bakedName + " older than " + n->file); }
            // ② 팩의 depfile(yr_pack --depfile): "<목표>: <입력> <입력> \ ..." — '\ ' 는 공백, 줄 끝 '\' 는 이어짐
            if (ext != ".yrpack") { continue; }
            std::ifstream d(fs::path(p).concat(".d"), std::ios::binary);
            if (!d) { continue; }
            const std::string text((std::istreambuf_iterator<char>(d)), std::istreambuf_iterator<char>());
            const size_t colon = text.find(": ");
            if (colon == std::string::npos) { continue; }
            std::string word;
            for (size_t i = colon + 2; i <= text.size(); ++i) {
                const char c = i < text.size() ? text[i] : ' ';
                if (c == '\\' && i + 1 < text.size() && text[i + 1] == ' ') {
                    word += ' ';
                    ++i;
                    continue;
                }
                if (c == '\\' && i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\r')) { continue; }
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                    if (!word.empty()) {
                        const fs::path in = fs::u8path(word);
                        const fs::file_time_type t = fs::last_write_time(in, ec);
                        if (!ec && t > baked) { warnings->pushBack("stale baked asset: " + bakedName + " older than " + String(in.u8string().c_str())); }
                        ec.clear();
                        word.clear();
                    }
                    continue;
                }
                word += c;
            }
        }
    }

    bool ExportChain::writeScriptPack(const String& project, const String& assets, const String& scriptKey, Array<String>* log, String* error,
                                      Array<String>* units) {
        Project p;
        String detail;
        if (project.empty()) { return true; }
        if (Project::open(project, &p, &detail) != Project::Result::OK) {
            *error = "cannot open project for interpreted units: " + project + " (" + detail + ")";
            return false;
        }
        bool hasInterpreted = false;
        for (const Project::Unit& u : p.units) { hasInterpreted = hasInterpreted || u.interpreted; }
        if (!hasInterpreted) { return true; }
        // 서명 씨앗(있을 때만 — 날 바이트 32)
        uint8_t seed[ScriptBundle::SEED_SIZE] = {};
        const bool signing = !scriptKey.empty();
        if (signing) {
            std::ifstream in(fs::u8path(scriptKey.cStr()), std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!in.is_open() || bytes.size() != sizeof(seed)) {
                *error = "script signing key must be a " + String::number(uint64_t(sizeof(seed))) + "-byte seed file (yr_scripting --keygen): " + scriptKey;
                return false;
            }
            std::memcpy(seed, bytes.data(), sizeof(seed));
        }
        // 서명 필수 단위(permissions.signed — spec-51 「JR 남은 것」): 씨앗이 있고 그 공개 키가 scriptSigners 에 있어야 함(아니면 내보낸
        // 게임이 그 단위를 싣지 못함 — 키 어긋남을 여기서 잡음)
        for (const Project::Unit& u : p.units) {
            if (!u.interpreted || p.scriptPolicy.permissionsFor(u.name.view()).signers.empty()) { continue; }
            if (!signing) {
                *error = "interpreted unit '" + u.name + "' needs signed bundles but the tool setting scriptKey is empty";
                return false;
            }
            const ScriptKey mine = ScriptBundle::publicKey(seed);
            bool listed = false;
            for (const ScriptKey& k : p.scriptPolicy.signers()) { listed = listed || k == mine; }
            if (!listed) {
                *error = "the public key of scriptKey is not in the project's scriptSigners (unit '" + u.name + "' needs signed bundles)";
                return false;
            }
        }
        const fs::path root = fs::u8path(project.cStr()).parent_path();
        std::error_code ec;
        // 바이트 사전순(짧은 쪽이 앞) — 팩 항목 차례와 원본 차례
        const auto less = [](const String& a, const String& b) {
            const size_t n = a.size() < b.size() ? a.size() : b.size();
            const int c = n ? std::memcmp(a.data(), b.data(), n) : 0;
            return c < 0 || (c == 0 && a.size() < b.size());
        };
        const auto sortStrings = [&](Array<String>* v) {
            for (size_t i = 1; i < v->size(); i++) {
                for (size_t j = i; j > 0 && less((*v)[j], (*v)[j - 1]); j--) { String t = std::move((*v)[j]); (*v)[j] = std::move((*v)[j - 1]); (*v)[j - 1] = std::move(t); }
            }
        };
        struct Item {
            String path;
            Array<uint8_t> bytes;
        };
        Array<Item> items;
        for (const Project::Unit& u : p.units) {
            if (!u.interpreted) { continue; }
            const fs::path folder = root / fs::u8path(u.folder.cStr());
            if (!fs::is_directory(folder, ec)) {
                *error = "interpreted unit folder not found: " + String(folder.u8string().c_str());
                return false;
            }
            Array<String> rels;
            for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_regular_file(ec) || it->path().extension() != ".yrs") { continue; }
                rels.pushBack(String(it->path().lexically_relative(folder).generic_u8string().c_str()));
            }
            if (ec) {
                *error = "cannot list " + String(folder.u8string().c_str());
                return false;
            }
            sortStrings(&rels);
            ScriptBundle bundle;
            for (const String& rel : rels) {
                std::ifstream in(folder / fs::u8path(rel.cStr()), std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (!in.good() && !in.eof()) {
                    *error = "cannot read " + rel;
                    return false;
                }
                bundle.add(rel.view(), StringView(text.data(), text.size()));
            }
            Item item;
            item.path = "scripts/";
            for (char c : u.name) { item.path.pushBack(c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c); }
            item.path += ".yrscript";
            for (const Item& o : items) {
                if (o.path == item.path) {
                    *error = "interpreted unit names fold to the same pack path: " + item.path;
                    return false;
                }
            }
            if (signing) { bundle.sign(seed); }
            bundle.write(&item.bytes);
            if (log) { log->pushBack("[export] interpreted unit " + u.name + " (" + String::number(uint64_t(rels.size())) + " source(s)" + (signing ? ", signed" : "") + ") -> " + item.path); }
            items.pushBack(std::move(item));
            if (units) { units->pushBack(u.name.clone()); }
        }
        if (items.empty()) { return true; }
        const fs::path out = fs::u8path(assets.cStr()) / SCRIPT_PACK;
        if (fs::exists(out, ec)) {
            *error = String("assets already has ") + SCRIPT_PACK + " (the interpreted units' pack)";
            return false;
        }
        // 팩 하나: 묶음 하나·영역 하나(압축 없음), 항목은 경로 차례
        for (size_t i = 1; i < items.size(); i++) {
            for (size_t j = i; j > 0 && less(items[j].path, items[j - 1].path); j--) { Item t = std::move(items[j]); items[j] = std::move(items[j - 1]); items[j - 1] = std::move(t); }
        }
        const char bundleName[] = "scripts";
        Array<uint8_t> paths;
        for (size_t i = 0; i < sizeof(bundleName); i++) { paths.pushBack(uint8_t(bundleName[i])); }
        Array<PackEntry> entries;
        Array<uint8_t> region;
        for (const Item& it : items) {
            PackEntry e{};
            e.type = AssetType::SCRIPT;
            e.pathOffset = uint32_t(paths.size());
            e.pathLength = uint32_t(it.path.size());
            e.region = 0;
            while (region.size() % 8) { region.pushBack(0); }
            e.offset = region.size();
            e.size = it.bytes.size();
            uint64_t h = 1469598103934665603ull;
            for (uint8_t b : it.bytes) { h = (h ^ b) * 1099511628211ull; }
            e.contentHash = h;
            for (char c : it.path) { paths.pushBack(uint8_t(c)); }
            paths.pushBack(0);
            for (uint8_t b : it.bytes) { region.pushBack(b); }
            entries.pushBack(e);
        }
        PackFileHeader h{};
        h.magic = PACK_FILE_MAGIC;
        h.version = PACK_FILE_VERSION;
        h.bundleCount = 1;
        h.regionCount = 1;
        h.entryCount = uint32_t(entries.size());
        h.pathBytes = uint32_t(paths.size());
        const size_t tableEnd = sizeof(h) + sizeof(PackBundle) + sizeof(PackRegion) + entries.size() * sizeof(PackEntry) + paths.size();
        const size_t regionOffset = (tableEnd + 7) & ~size_t(7);
        h.fileSize = regionOffset + region.size();
        PackBundle b{ 0, uint32_t(sizeof(bundleName) - 1), 0, 1 };
        PackRegion g{};
        g.codec = PackCodec::NONE;
        g.bundle = 0;
        g.offset = regionOffset;
        g.storedSize = region.size();
        g.rawSize = region.size();
        Array<uint8_t> bytes;
        bytes.assign(size_t(h.fileSize), 0);
        uint8_t* w = bytes.data();
        std::memcpy(w, &h, sizeof(h)); w += sizeof(h);
        std::memcpy(w, &b, sizeof(b)); w += sizeof(b);
        std::memcpy(w, &g, sizeof(g)); w += sizeof(g);
        std::memcpy(w, entries.data(), entries.size() * sizeof(PackEntry)); w += entries.size() * sizeof(PackEntry);
        std::memcpy(w, paths.data(), paths.size());
        if (!region.empty()) { std::memcpy(bytes.data() + regionOffset, region.data(), region.size()); }
        fs::create_directories(out.parent_path(), ec);
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        if (!o || !o.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size())) || (o.close(), o.fail())) {
            *error = "cannot write " + String(out.u8string().c_str());
            return false;
        }
        return checkPack(String(out.u8string().c_str()), error);
    }

    bool ExportChain::runPackSteps(const String& steps, const String& from, const String& to, const String& backend, const String& packTool,
                                   Array<String>* log, String* error) {
        bool copied = false;
        for (size_t at = 0; at <= steps.size();) {
            size_t end = steps.find(',', at);
            if (end == String::NPOS) { end = steps.size(); }
            const String name = steps.substr(at, end - at);
            at = end + 1;
            if (name.empty()) {
                if (end >= steps.size()) { break; }
                continue;
            }
            if (name == "stripShaders") {
                // 백엔드 블롭만 남기기(spec-26 축 6): 옮긴 팩마다 yr_pack --split — 공용 팩(제자리) + 곁 팩 <팩>.shaders.<b>.yrpack.
                // 셰이더 없는 팩은 yr_pack 이 그대로 둠. copy 가 앞에 있어야 옮긴 팩이 있음.
                if (!copied) {
                    *error = "stripShaders needs copy before it in export.packSteps";
                    return false;
                }
                std::error_code ec;
                if (!fs::is_regular_file(fs::u8path(packTool.cStr()), ec)) {
                    *error = "pack tool not found (build tools/yr_pack): " + packTool;
                    return false;
                }
                Array<String> packs;
                const fs::path dst = fs::u8path(to.cStr());
                for (fs::recursive_directory_iterator it(dst, ec), e; !ec && it != e; it.increment(ec)) {
                    const fs::path& p = it->path();
                    if (!it->is_regular_file(ec) || p.extension() != ".yrpack" || p.stem().extension() == ".shaders"
                        || p.stem().stem().extension() == ".shaders") { continue; }
                    packs.pushBack(String(p.u8string().c_str()));
                }
                for (const String& p : packs) {
                    const String q = "\"";
                    const String line = q + packTool + q + " --split " + q + p + q + " --backends " + backend + " -o " + q + p + q;
                    ChildProcess child;
                    String why;
                    if (!child.start(line, to, &why)) {
                        *error = "cannot run the pack tool: " + why;
                        return false;
                    }
                    Array<String> got;
                    int code = 1;
                    while (!child.finished(&code)) {
                        child.drain(&got);
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    child.drain(&got);
                    if (code != 0) { *error = "stripShaders failed for " + p + (got.empty() ? String() : ": " + got.back()); }
                    if (log) { for (const String& g : got) { log->pushBack("[export] " + g); } }
                    if (code != 0) { return false; }
                }
                continue;
            }
            if (name != "copy") {
                *error = "Pack step not implemented yet: " + name;
                return false;
            }
            // 옮김(P3 ②): 같은 상대 경로로, 저널·팩 depfile 은 뺌, 팩은 표 확인
            std::error_code ec;
            const fs::path root = fs::u8path(from.cStr()), dst = fs::u8path(to.cStr());
            fs::create_directories(dst, ec);
            if (fs::is_directory(root, ec)) {
                for (fs::recursive_directory_iterator it(root, ec), e; !ec && it != e; it.increment(ec)) {
                    if (!it->is_regular_file(ec)) { continue; }
                    const fs::path& p = it->path();
                    const std::string ext = p.extension().u8string();
                    if (ext == ".journal" || (ext == ".d" && p.stem().extension() == ".yrpack")) { continue; }
                    const String file(p.u8string().c_str());
                    if (ext == ".yrpack" && !checkPack(file, error)) { return false; }
                    const fs::path out = dst / p.lexically_relative(root);
                    fs::create_directories(out.parent_path(), ec);
                    if (!fs::copy_file(p, out, fs::copy_options::overwrite_existing, ec)) {
                        *error = "cannot copy " + file;
                        return false;
                    }
                }
                if (ec) {
                    *error = "cannot list " + from;
                    return false;
                }
            }
            copied = true;
        }
        if (!copied) {
            *error = "no copy step in export.packSteps: assets would be empty";
            return false;
        }
        return true;
    }

    bool ExportChain::start(const Plan& plan) {
        if (result_ == Result::RUNNING) { return false; }
        if (thread_.joinable()) { thread_.join(); }
        cancel_ = false;
        {
            Array<String> droppedLines;   // 앞 사슬이 남긴 것(작업 스레드는 위에서 거둠)
            Array<Event> droppedEvents;
            lines_.drain(&droppedLines);
            events_.drain(&droppedEvents);
        }
        step_ = Step::PACK;
        result_ = Result::RUNNING;
        thread_ = std::thread([this, plan] { run(plan); });
        return true;
    }

    ExportChain::Result ExportChain::poll(Array<String>* lines, Array<Event>* events) {
        const Result r = result_;   // 먼저 읽음 — 끝났으면 그 앞에 넣은 것이 아래에서 다 나옴
        lines_.drain(lines);
        events_.drain(events);
        if (r != Result::RUNNING && thread_.joinable()) { thread_.join(); }
        return r;
    }

    void ExportChain::cancel() {
        if (result_ != Result::RUNNING) { return; }
        cancel_ = true;
        build_.stop();
    }

    void ExportChain::run(Plan plan) {
        auto say = [this](String line) { lines_.push(std::move(line)); };
        auto event = [this](Step s, Result r, String detail) { events_.push(Event{ s, r, std::move(detail) }); };
        std::error_code ec;
        const fs::path exportDir = fs::u8path(plan.exportDir.cStr());
        const String target = "windows-" + plan.backend;
        const fs::path outDir = exportDir / target.cStr(), symDir = exportDir / "symbols" / target.cStr();
        const fs::path temp = exportDir / (".tmp-" + target + "-" + String::number(uint64_t(GetCurrentProcessId()))).cStr();
        // 끝: 임시 자리를 지우고 단계 결과·마지막 줄(DONE)
        auto finish = [&](Step s, Result r, String detail) {
            fs::remove_all(temp, ec);
            say(String("[export] ") + stepName(s) + " " + resultName(r) + (detail.empty() ? "" : ": " + detail));
            event(s, r, detail.clone());
            event(Step::DONE, r, std::move(detail));
            result_ = r;
        };
        auto cancelled = [&](Step s) {
            if (!cancel_) { return false; }
            finish(s, Result::CANCELLED, "cancelled");
            return true;
        };
        // 표지 없이 비지 않은 폴더는 건드리지 않음(P3)
        auto foreign = [&](const fs::path& dir) {
            std::error_code e2;
            if (!fs::exists(dir, e2)) { return false; }
            if (!fs::is_directory(dir, e2)) { return true; }
            if (fs::exists(dir / MARKER, e2)) { return false; }
            return !fs::is_empty(dir, e2);
        };
        const String marker = Json{ { "export", 1 }, { "target", target.cStr() }, { "name", plan.name.cStr() } }.dump() + "\n";
        auto writeText = [](const fs::path& file, const String& text) {
            std::ofstream o(file, std::ios::binary | std::ios::trunc);
            return o && o.write(text.data(), std::streamsize(text.size())) && (o.close(), !o.fail());
        };

        // ---- 팩 꾸리기: 산출 자리 확인·임시 자리·오래된 구운 것 ----
        step_ = Step::PACK;
        say("[export] pack " + plan.assets);
        for (const fs::path& d : { outDir, symDir }) {
            if (foreign(d)) {
                finish(Step::PACK, Result::FAILED, "not made by the tool (no " + String(MARKER) + "), left as it is: " + String(d.u8string().c_str()));
                return;
            }
        }
        fs::remove_all(temp, ec);
        fs::create_directories(temp / "out", ec);
        fs::create_directories(temp / "symbols", ec);
        if (!fs::is_directory(temp / "out", ec)) {
            finish(Step::PACK, Result::FAILED, "cannot make " + String(temp.u8string().c_str()));
            return;
        }
        {
            Array<String> warnings;
            staleCheck(plan.assets, plan.source, &warnings);
            for (String& w : warnings) { say("[export] " + w); }
            event(Step::PACK, Result::OK, warnings.empty() ? String() : String::number(uint64_t(warnings.size())) + " stale baked asset(s)");
        }
        if (cancelled(Step::PACK_STEPS)) { return; }

        // ---- 팩 단계(P4) ----
        Array<String> scriptUnits;   // 해석 단위 팩에 쓴 단위(game.json "scripts")
        step_ = Step::PACK_STEPS;
        {
            String error;
            Array<String> log;
            String packTool = String((fs::u8path(plan.engineSource.cStr()) / "build" / "tools" / "yr_pack" / "bin" / "yr_pack.exe").u8string().c_str());
#ifdef YR_PACK_TOOL_PATH
            // <엔진>/build/tools 에 없으면 툴을 지은 구성이 찾은 팩 도구(전역 폴더의 맞는 판일 수 있음 — 앱 요청 E22)
            if (!fs::is_regular_file(fs::u8path(packTool.cStr()), ec) && YR_PACK_TOOL_PATH[0]) { packTool = YR_PACK_TOOL_PATH; }
#endif
            const String outAssets((temp / "out" / "assets").u8string().c_str());
            bool ok = runPackSteps(plan.packSteps, plan.assets, outAssets, plan.backend, packTool, &log, &error);
            ok = ok && writeScriptPack(plan.project, outAssets, plan.scriptKey, &log, &error, &scriptUnits);
            for (String& l : log) { say(std::move(l)); }
            if (!ok) {
                finish(Step::PACK_STEPS, Result::FAILED, std::move(error));
                return;
            }
            event(Step::PACK_STEPS, Result::OK, plan.packSteps.clone());
        }
        if (cancelled(Step::BUILD)) { return; }

        // ---- 정적 Release 빌드(P2) ----
        step_ = Step::BUILD;
        {
            GameBuild::Plan b;
            b.code = plan.engineSource.clone();
            b.build = plan.build.clone();
            b.backend = plan.backend.clone();
            b.config = "Release";
            b.visualStudio = plan.visualStudio.clone();
            b.exportCode = plan.code.clone();
            b.exportName = plan.exeName.clone();
            b.exportModules = plan.modules.clone();
            b.project = plan.project.clone();
            if (plan.engineSource.empty() || !fs::is_regular_file(fs::u8path(plan.engineSource.cStr()) / "CMakeLists.txt", ec)) {
                finish(Step::BUILD, Result::FAILED, "engine source not found: " + plan.engineSource);
                return;
            }
            say("[export] build " + plan.code + " -> " + plan.build + (plan.modules.empty() ? String() : " modules " + plan.modules));
            build_.start(b);
            Array<String> got;
            GameBuild::Result r = GameBuild::Result::RUNNING;
            while (r == GameBuild::Result::RUNNING) {
                if (cancel_) { build_.stop(); }
                got.clear();
                r = build_.poll(&got);
                for (String& l : got) { say(std::move(l)); }
                if (r == GameBuild::Result::RUNNING) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
            }
            if (cancelled(Step::BUILD)) { return; }
            if (r != GameBuild::Result::OK) {
                const char* why = r == GameBuild::Result::NO_VS ? "Visual Studio not found" : r == GameBuild::Result::VS_VERSION ? "MSVC version differs from the tool" : "build failed";
                finish(Step::BUILD, Result::FAILED, String(why) + " (" + build_.detail() + ")");
                return;
            }
            // ---- 모으기(P3): exe·game.json·표지, PDB 는 symbols ----
            event(Step::BUILD, Result::OK, build_.detail().clone());
            step_ = Step::ASSEMBLE;
            const fs::path out = temp / "out";
            if (!fs::copy_file(fs::u8path(build_.detail().cStr()), out / fs::u8path((plan.exeName + ".exe").cStr()), fs::copy_options::overwrite_existing, ec)) {
                finish(Step::ASSEMBLE, Result::FAILED, "cannot copy " + build_.detail());
                return;
            }
            Json gameJson{ { "name", plan.name.cStr() }, { "stage", plan.stage.cStr() }, { "backend", plan.backend.cStr() } };
            if (!scriptUnits.empty()) {
                Json names = Json::array();
                for (const String& n : scriptUnits) { names.pushBack(Json(n.cStr())); }
                gameJson["scripts"] = std::move(names);
            }
            const String game = gameJson.dump(2) + "\n";
            if (!writeText(out / "game.json", game) || !writeText(out / MARKER, marker) || !writeText(temp / "symbols" / MARKER, marker)) {
                finish(Step::ASSEMBLE, Result::FAILED, "cannot write game.json or " + String(MARKER));
                return;
            }
            if (!build_.symbols().empty()) {
                const fs::path pdb = fs::u8path(build_.symbols().cStr());
                if (!fs::copy_file(pdb, temp / "symbols" / pdb.filename(), fs::copy_options::overwrite_existing, ec)) {
                    finish(Step::ASSEMBLE, Result::FAILED, "cannot copy " + build_.symbols());
                    return;
                }
            }
            else { say("[export] no PDB from the build"); }
            event(Step::ASSEMBLE, Result::OK, String(out.u8string().c_str()));
        }
        if (cancelled(Step::SWAP)) { return; }

        // ---- 바꿔 넣기: 옛 폴더(표지 있음)를 지우고 임시 것을 옮김 ----
        step_ = Step::SWAP;
        for (int i = 0; i < 2; ++i) {
            const fs::path& dst = i == 0 ? outDir : symDir;
            const fs::path src = temp / (i == 0 ? "out" : "symbols");
            if (foreign(dst)) {
                finish(Step::SWAP, Result::FAILED, "not made by the tool (no " + String(MARKER) + "), left as it is: " + String(dst.u8string().c_str()));
                return;
            }
            fs::remove_all(dst, ec);
            fs::create_directories(dst.parent_path(), ec);
            fs::rename(src, dst, ec);
            if (ec) {
                finish(Step::SWAP, Result::FAILED, "cannot move into " + String(dst.u8string().c_str()) + " (" + String(ec.message().c_str()) + ")");
                return;
            }
        }
        fs::remove_all(temp, ec);
        const String where(outDir.u8string().c_str());
        say("[export] done " + where);
        event(Step::SWAP, Result::OK, where.clone());
        event(Step::DONE, Result::OK, where.clone());
        result_ = Result::OK;
    }

    // ------------------------------------------------------------------ ExportTargets

    ExportTargets::Probe ExportTargets::Probe::environment() {
        auto get = [](const wchar_t* name) {
            const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
            if (n == 0) { return String(); }
            std::wstring v(n, L'\0');
            const DWORD got = GetEnvironmentVariableW(name, v.data(), n);
            v.resize(got);
            return String(fs::path(v).u8string().c_str());
        };
        Probe p;
        p.androidHome = get(L"ANDROID_HOME");
        p.androidSdkRoot = get(L"ANDROID_SDK_ROOT");
        p.localAppData = get(L"LOCALAPPDATA");
        p.programFiles = get(L"ProgramFiles");
        p.emsdk = get(L"EMSDK");
        p.path = get(L"PATH");
        return p;
    }

    ExportTargets::Found ExportTargets::android(const Probe& p) {
        std::error_code ec;
        Found f;
        String sdk;
        const String candidates[3] = { p.androidHome.clone(), p.androidSdkRoot.clone(),
                                       p.localAppData.empty() ? String() : String((fs::u8path(p.localAppData.cStr()) / "Android" / "Sdk").u8string().c_str()) };
        for (const String& c : candidates) {
            if (!c.empty() && fs::is_directory(fs::u8path(c.cStr()), ec)) {
                sdk = c.clone();
                break;
            }
        }
        String ndk;
        if (!sdk.empty()) {
            const fs::path root = fs::u8path(sdk.cStr());
            if (fs::is_directory(root / "ndk", ec)) {
                for (fs::directory_iterator it(root / "ndk", ec), end; !ec && it != end; it.increment(ec)) {
                    if (it->is_directory(ec)) {
                        ndk = String(it->path().u8string().c_str());
                        break;
                    }
                }
            }
            if (ndk.empty() && fs::is_directory(root / "ndk-bundle", ec)) { ndk = String((root / "ndk-bundle").u8string().c_str()); }
        }
        String studio;
        if (!p.programFiles.empty()) {
            const fs::path s = fs::u8path(p.programFiles.cStr()) / "Android" / "Android Studio";
            if (fs::is_directory(s, ec)) { studio = String(s.u8string().c_str()); }
        }
        f.found = !sdk.empty() && !ndk.empty();
        f.detail = "SDK " + (sdk.empty() ? String("not found") : sdk.clone()) + ", NDK " + (ndk.empty() ? String("not found") : ndk.clone())
            + ", Android Studio " + (studio.empty() ? String("not found") : studio.clone());
        return f;
    }

    ExportTargets::Found ExportTargets::web(const Probe& p) {
        std::error_code ec;
        Found f;
        String emsdk;
        if (!p.emsdk.empty() && fs::is_regular_file(fs::u8path(p.emsdk.cStr()) / "emsdk.bat", ec)) { emsdk = p.emsdk.clone(); }
        String emcc;
        for (size_t at = 0; at <= p.path.size() && emcc.empty();) {
            size_t end = p.path.find(';', at);
            if (end == String::NPOS) { end = p.path.size(); }
            const String dir = p.path.substr(at, end - at);
            at = end + 1;
            if (dir.empty()) { continue; }
            for (const char* name : { "emcc.bat", "emcc" }) {
                const fs::path c = fs::u8path(dir.cStr()) / name;
                if (emcc.empty() && fs::is_regular_file(c, ec)) { emcc = String(c.u8string().c_str()); }
            }
        }
        f.found = !emsdk.empty() || !emcc.empty();
        f.detail = "emsdk " + (emsdk.empty() ? String("not found") : emsdk.clone()) + ", emcc " + (emcc.empty() ? String("not found") : emcc.clone());
        return f;
    }

    bool ExportTargets::openPage(const char* url) {
        const std::wstring w = fs::u8path(url).wstring();
        return reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }
}
