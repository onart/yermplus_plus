// yr_scripting: 굽는 스크립트(.yrs, spec-37 JIa·JIb — 선언만)를 C++ 헤더·등록 소스로 만듭니다.
//
//   yr_scripting --project <project.yrproject> --unit <단위> --out <출력 폴더> --stamp <표지> [--depfile <d>] [--stub <x.yrstub>]...
//       굽기 단위 꼴(JIb): 프로젝트 파일 "units" 의 모든 단위 폴더의 .yrs 를 읽고(보이는 것은 자기·참조 단위만, 이름 겹침은 모든 단위 사이),
//       그 단위 것만 냅니다 — <원본>.yrs.h(단위 폴더 기준 경로)·<단위>.yrs.h·<단위>.yrs.reg.cpp(yr::game::registerHardParts_<단위>)·<원본>.yrs.cpp(몸체).
//       --stub 은 단위 C++ 스텁(이름 = 단위)·엔진 모듈 스텁(그 밖 — use 로 씀).
//   yr_scripting --root <원본 폴더> --out <출력 폴더> --stamp <표지 파일> [--depfile <d>] [--project <project.yrproject>] [--stub <x>]... <원본 상대 경로>...
//       단위 없는 꼴(JIa): 받은 원본 전부가 한 단위 — game.yrs.h·game.yrs.reg.cpp(yr::game::registerHardParts)
//   yr_scripting --stub --clang <clang-cl> --name <단위·모듈> --out <x.yrstub> [--depfile <d>] [-I <폴더>]... [-D <정의>]... --headers <헤더>...
//       스텁(spec-37 JIb, yr_scripting_stub.h)
//
// 산출은 내용이 바뀔 때만 다시 씁니다(쓰는 C++ 를 쓸데없이 다시 짓지 않게). 표지 파일은 늘 새로 써서 빌드 시스템이 이 단계를 끝난 것으로
// 봅니다(CMake: OUTPUT 표지, BYPRODUCTS 산출). --project 를 주면 그 "parts" 표(부품 이름 → period·priority·reap)를 읽고 depfile 에 넣습니다.
// 오류는 "path(line,col): error YRS: …" 로 stderr 에 내고 1 로 끝나며, 산출은 건드리지 않습니다.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "yr_json.h"
#include "yr_scripting_emit.h"
#include "yr_scripting_front.h"
#include "yr_scripting_stub.h"

namespace {

    namespace fs = std::filesystem;
    using yr::Array;
    using yr::String;
    using yr::StringView;

    struct Args {
        String root, out, stamp, depfile, project, unit;
        Array<String> inputs, stubs;
    };

    int usage() {
        std::fprintf(stderr,
                     "yr_scripting --project <project.yrproject> --unit <단위> --out <출력 폴더> --stamp <표지> [--depfile <d>] [--stub <x.yrstub>]...\n"
                     "yr_scripting --root <원본 폴더> --out <출력 폴더> --stamp <표지> [--depfile <d>] [--project <p>] [--stub <x>]... <원본>...\n"
                     "yr_scripting --stub --clang <clang-cl> --name <단위·모듈> --out <x.yrstub> [--depfile <d>] [--spell-root <폴더>] [-I <폴더>]... [-D <정의>]... --headers <헤더>...\n");
        return 2;
    }

    bool readFile(const String& path, String* out) {
        std::ifstream in(fs::u8path(path.cStr()), std::ios::binary);
        if (!in) { return false; }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        *out = String(text.data(), text.size());
        return true;
    }

    /// 내용이 같으면 그대로 두고, 다르면(없으면) 씁니다.
    bool writeIfChanged(const String& path, const String& text) {
        String old;
        if (readFile(path, &old) && old == text.view()) { return true; }
        std::error_code ec;
        fs::create_directories(fs::u8path(path.cStr()).parent_path(), ec);
        std::ofstream o(fs::u8path(path.cStr()), std::ios::binary | std::ios::trunc);
        if (!o) {
            std::fprintf(stderr, "yr_scripting: 쓸 수 없습니다: %s\n", path.cStr());
            return false;
        }
        o.write(text.data(), std::streamsize(text.size()));
        return bool(o);
    }

    /// depfile 의 경로 글(공백·# 은 \ 로).
    String depPath(const String& p) {
        String s;
        for (size_t k = 0; k < p.size(); ++k) {
            const char c = p[k] == '\\' ? '/' : p[k];
            if (c == ' ' || c == '#') { s += '\\'; }
            s += c;
        }
        return s;
    }

    /// 프로젝트 파일의 "parts" 표(툴의 Project::parse 와 같은 규칙 — tool/ouroboros/yr_tool_project.cpp).
    bool readMeta(const String& path, Array<yrs::PartMeta>* meta) {
        String text;
        if (!readFile(path, &text)) {
            std::fprintf(stderr, "%s: error YRS: 프로젝트 파일을 읽을 수 없습니다\n", path.cStr());
            return false;
        }
        const yr::Json j = yr::Json::parse(text.data(), text.size());
        if (j.isDiscarded() || !j.isObject()) {
            std::fprintf(stderr, "%s: error YRS: 프로젝트 파일이 JSON 객체가 아닙니다\n", path.cStr());
            return false;
        }
        const yr::Json& parts = j["parts"];
        if (parts.isNull()) { return true; }
        auto bad = [&](const String& what) {
            std::fprintf(stderr, "%s: error YRS: \"parts\" 의 %s 가 틀렸습니다\n", path.cStr(), what.cStr());
            return false;
        };
        if (!parts.isObject()) { return bad(String("표")); }
        for (size_t k = 0; k < parts.size(); ++k) {
            const StringView name = parts.keyAt(k);
            const yr::Json& pv = parts.at(k);
            bool duplicate = false;
            for (const yrs::PartMeta& m : *meta) { duplicate = duplicate || m.name == name; }
            if (name.empty() || duplicate || !pv.isObject()) { return bad(String(name)); }
            yrs::PartMeta m;
            m.name = String(name);
            for (size_t n = 0; n < pv.size(); ++n) {
                const StringView key = pv.keyAt(n);
                const yr::Json& v = pv.at(n);
                if (key == "period") {
                    if (v.isString() && StringView(v.asString()) == "never") { m.periodMS = yrs::PERIOD_NEVER; }
                    else if (v.isInteger() && v.asInt64() >= 0 && v.asInt64() < int64_t(yrs::PERIOD_NEVER)) { m.periodMS = uint32_t(v.asInt64()); }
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
                        if (r == yrs::REAP_NAMES[at]) { found = at; }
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

    /// 프로젝트 파일의 "units"(툴의 Project::parse 와 같은 규칙에 더해 이름은 C++ 식별자 — 등록 함수 이름에 붙음).
    struct UnitDesc {
        String name, folder;
        Array<String> refs;
    };
    bool readUnits(const String& path, Array<UnitDesc>* units) {
        String text;
        if (!readFile(path, &text)) {
            std::fprintf(stderr, "%s: error YRS: 프로젝트 파일을 읽을 수 없습니다\n", path.cStr());
            return false;
        }
        const yr::Json j = yr::Json::parse(text.data(), text.size());
        const yr::Json& table = j.isObject() ? j["units"] : j;
        auto bad = [&](const String& what) {
            std::fprintf(stderr, "%s: error YRS: \"units\" 의 %s 가 틀렸습니다\n", path.cStr(), what.cStr());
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
            if (u["mode"].isString() && StringView(u["mode"].asString()) != "hard") { return bad(String(name) + ".mode"); }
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
                for (const UnitDesc& o : *units) { known = known || (o.name == ref.view() && &o != &d); }
                if (!known) { return bad(d.name + ".refs " + ref); }
            }
        }
        return true;
    }

    /// 폴더 아래 .yrs(하위 폴더까지, 폴더 기준 '/' 상대 경로 — 글자 차례로 늘어놓음).
    bool scanScripts(const String& folder, Array<String>* rels) {
        std::error_code ec;
        const fs::path root = fs::u8path(folder.cStr());
        if (!fs::is_directory(root, ec)) {
            std::fprintf(stderr, "%s: error YRS: 굽기 단위 폴더가 없습니다\n", folder.cStr());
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
        return !ec;
    }

    bool parseArgs(int argc, char** argv, Args* a) {
        for (int i = 1; i < argc; ++i) {
            const StringView s = argv[i];
            String* slot = nullptr;
            if (s == "--root") { slot = &a->root; }
            else if (s == "--out") { slot = &a->out; }
            else if (s == "--stamp") { slot = &a->stamp; }
            else if (s == "--depfile") { slot = &a->depfile; }
            else if (s == "--project") { slot = &a->project; }
            else if (s == "--unit") { slot = &a->unit; }
            else if (s == "--stub") {
                if (i + 1 >= argc) {
                    std::fprintf(stderr, "yr_scripting: --stub 뒤에 값이 없습니다\n");
                    return false;
                }
                a->stubs.pushBack(String(argv[++i]));
                continue;
            }
            else if (!s.empty() && s[0] == '-') {
                std::fprintf(stderr, "yr_scripting: 모르는 옵션 %s\n", argv[i]);
                return false;
            }
            else {
                a->inputs.pushBack(String(s));
                continue;
            }
            if (i + 1 >= argc) {
                std::fprintf(stderr, "yr_scripting: %s 뒤에 값이 없습니다\n", argv[i]);
                return false;
            }
            *slot = argv[++i];
        }
        // 단위 꼴은 --project·--unit(원본 인자 없음), 단위 없는 꼴은 --root
        const bool units = !a->unit.empty();
        if (units && (a->project.empty() || !a->root.empty() || !a->inputs.empty())) { return false; }
        if (!units && a->root.empty()) { return false; }
        return !a->out.empty() && !a->stamp.empty();
    }

    /// --stub 인자. --headers 뒤는 끝까지 헤더.
    bool parseStubArgs(int argc, char** argv, yrs::StubArgs* a) {
        for (int i = 2; i < argc; ++i) {
            const StringView s = argv[i];
            if (s == "--headers") {
                for (++i; i < argc; ++i) { a->headers.pushBack(String(argv[i])); }
                break;
            }
            if (i + 1 >= argc) {
                std::fprintf(stderr, "yr_scripting --stub: %s 뒤에 값이 없습니다\n", argv[i]);
                return false;
            }
            const char* v = argv[++i];
            if (s == "--clang") { a->clang = v; }
            else if (s == "--name") { a->name = v; }
            else if (s == "--out") { a->out = v; }
            else if (s == "--depfile") { a->depfile = v; }
            else if (s == "--spell-root") { a->spellRoot = v; }
            else if (s == "-I") { a->includes.pushBack(String(v)); }
            else if (s == "-D") { a->defines.pushBack(String(v)); }
            else {
                std::fprintf(stderr, "yr_scripting --stub: 모르는 옵션 %s\n", argv[i - 1]);
                return false;
            }
        }
        return !a->clang.empty() && !a->name.empty() && !a->out.empty() && !a->headers.empty();
    }
}

int main(int argc, char** argv) {
    if (argc >= 2 && StringView(argv[1]) == "--stub") {
        yrs::StubArgs s;
        if (!parseStubArgs(argc, argv, &s)) { return usage(); }
        return yrs::makeStub(s) ? 0 : 1;
    }
    Args a;
    if (!parseArgs(argc, argv, &a)) { return usage(); }

    yrs::Unit unit;
    Array<yrs::Diag> diags;
    bool ok = true;
    const bool unitMode = !a.unit.empty();
    uint32_t target = yrs::ALL_UNITS;
    String unitName = "game";
    Array<String> depends;   // depfile 에 적을 원본(스크립트·프로젝트·스텁)
    if (unitMode) {
        Array<UnitDesc> descs;
        if (!readUnits(a.project, &descs)) { return 1; }
        for (uint32_t u = 0; u < descs.size(); ++u) {
            yrs::BuildUnit b;
            b.name = descs[u].name.clone();
            unit.buildUnits.pushBack(std::move(b));
            if (descs[u].name == a.unit.view()) { target = u; }
        }
        if (target == yrs::ALL_UNITS) {
            std::fprintf(stderr, "%s: error YRS: 굽기 단위 '%s' 가 \"units\" 에 없습니다\n", a.project.cStr(), a.unit.cStr());
            return 1;
        }
        unitName = a.unit.clone();
        const fs::path projectDir = fs::absolute(fs::u8path(a.project.cStr())).parent_path();
        for (uint32_t u = 0; u < descs.size(); ++u) {
            for (const String& ref : descs[u].refs) {
                if (ref == StringView("engine")) {
                    unit.buildUnits[u].engine = true;
                    continue;
                }
                for (uint32_t o = 0; o < descs.size(); ++o) {
                    if (descs[o].name == ref.view()) { unit.buildUnits[u].refs.pushBack(o); }
                }
            }
            const String folder((projectDir / fs::u8path(descs[u].folder.cStr())).lexically_normal().u8string().c_str());
            Array<String> rels;
            if (!scanScripts(folder, &rels)) { return 1; }
            for (const String& rel : rels) {
                const String path((fs::u8path(folder.cStr()) / fs::u8path(rel.cStr())).lexically_normal().u8string().c_str());
                String text;
                if (!readFile(path, &text)) {
                    std::fprintf(stderr, "%s: error YRS: 읽을 수 없습니다\n", path.cStr());
                    ok = false;
                    continue;
                }
                // 단위 사이 같은 원본 경로는 헤더 이름이 겹침
                for (const yrs::SourceFile& f : unit.files) {
                    if (f.rel == rel.view().substr(0, rel.size() - 4)) {
                        std::fprintf(stderr, "%s: error YRS: 다른 굽기 단위에 같은 경로의 원본이 있습니다(%s.yrs — 생성 헤더 이름이 겹침)\n", path.cStr(), f.rel.cStr());
                        ok = false;
                    }
                }
                ok = yrs::parseFile(text.view(), path.view(), rel.view().substr(0, rel.size() - 4), &unit, &diags, u) && ok;
                depends.pushBack(path.clone());
            }
        }
    }
    for (const String& stubPath : a.stubs) {
        yrs::Stub stub;
        String why;
        if (!yrs::readStub(stubPath, &stub, &why)) {
            std::fprintf(stderr, "%s: error YRS: 스텁 — %s\n", stubPath.cStr(), why.cStr());
            return 1;
        }
        unit.stubs.pushBack(std::move(stub));
        depends.pushBack(stubPath.clone());
    }
    for (const String& rel : a.inputs) {
        String relSlash;
        for (size_t k = 0; k < rel.size(); ++k) { relSlash += rel[k] == '\\' ? '/' : rel[k]; }
        if (!relSlash.endsWith(".yrs")) {
            std::fprintf(stderr, "%s: error YRS: 확장자가 .yrs 가 아닙니다\n", rel.cStr());
            ok = false;
            continue;
        }
        const String path = String((fs::u8path(a.root.cStr()) / fs::u8path(relSlash.cStr())).lexically_normal().u8string().c_str());
        String text;
        if (!readFile(path, &text)) {
            std::fprintf(stderr, "%s: error YRS: 읽을 수 없습니다\n", path.cStr());
            ok = false;
            continue;
        }
        ok = yrs::parseFile(text.view(), path.view(), relSlash.view().substr(0, relSlash.size() - 4), &unit, &diags) && ok;
        depends.pushBack(path.clone());
    }
    ok = ok && yrs::resolve(&unit, &diags);
    Array<uint32_t> order;
    ok = ok && yrs::fileOrder(unit, &order, &diags);
    for (const yrs::Diag& d : diags) { std::fprintf(stderr, "%s\n", yrs::formatDiag(unit, d).cStr()); }
    Array<yrs::PartMeta> meta;
    if (ok && !a.project.empty()) { ok = readMeta(a.project, &meta); }
    if (!ok) { return 1; }

    // 내기 — 모두 만든 뒤에 씀(중간 실패로 반쯤 바뀐 산출이 남지 않게)
    Array<String> paths;
    Array<String> texts;
    for (uint32_t f = 0; f < unit.files.size(); ++f) {
        if (target != yrs::ALL_UNITS && unit.files[f].unit != target) { continue; }
        paths.pushBack(a.out + "/" + unit.files[f].rel.view() + ".yrs.h");
        texts.pushBack(yrs::emitFileHeader(unit, f, &meta));
        // 몸(JIc): 함수가 없어도 늘 냄(빌드 시스템이 구성 때 산출을 알게)
        paths.pushBack(a.out + "/" + unit.files[f].rel.view() + ".yrs.cpp");
        texts.pushBack(yrs::emitBody(unit, f));
    }
    paths.pushBack(a.out + "/" + unitName.view() + ".yrs.h");
    texts.pushBack(yrs::emitUnitHeader(unit, order, unitName.view(), target));
    paths.pushBack(a.out + "/" + unitName.view() + ".yrs.reg.cpp");
    texts.pushBack(yrs::emitRegistration(unit, meta, unitName.view(), unitMode ? (String("registerHardParts_") + unitName.view()).view() : StringView("registerHardParts"), target));
    // 표의 부품 이름이 어느 단위의 부품도 아니면 알림(다른 단위의 부품은 그 단위 실행이 씀)
    for (const yrs::PartMeta& m : meta) {
        bool any = false;
        for (const yrs::Decl& d : unit.decls) { any = any || (d.kind == yrs::Decl::Kind::PART && d.name == m.name.view()); }
        if (!any) { std::fprintf(stderr, "%s: warning YRS: \"parts\" 의 '%s' 는 스크립트 부품이 아닙니다\n", a.project.cStr(), m.name.cStr()); }
    }
    for (size_t k = 0; k < paths.size(); ++k) {
        if (!writeIfChanged(paths[k], texts[k])) { return 1; }
    }
    if (!a.depfile.empty()) {
        String dep = depPath(a.stamp) + ":";
        for (const String& f : depends) { dep += " " + depPath(f); }
        if (!a.project.empty()) { dep += " " + depPath(a.project); }
        dep += "\n";
        if (!writeIfChanged(a.depfile, dep)) { return 1; }
    }
    // 표지는 늘 새로(빌드 시스템이 이 단계를 끝난 것으로 보게)
    std::error_code ec;
    fs::create_directories(fs::u8path(a.stamp.cStr()).parent_path(), ec);
    std::ofstream stamp(fs::u8path(a.stamp.cStr()), std::ios::binary | std::ios::trunc);
    stamp << "yr_scripting\n";
    return stamp ? 0 : 1;
}
