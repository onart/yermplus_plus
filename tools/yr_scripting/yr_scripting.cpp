// yr_scripting: 굽는 스크립트(.yrs, spec-37 JIa — 선언만)를 C++ 헤더·등록 소스로 만듭니다.
//
//   yr_scripting --root <원본 폴더> --out <출력 폴더> --stamp <표지 파일> [--depfile <d>] [--project <project.yrproject>] <원본 상대 경로>...
//
// 산출(출력 폴더 아래): <원본>.yrs.h(파일마다)·game.yrs.h(단위 묶음)·game.yrs.cpp(yr::game::registerHardParts).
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

namespace {

    namespace fs = std::filesystem;
    using yr::Array;
    using yr::String;
    using yr::StringView;

    struct Args {
        String root, out, stamp, depfile, project;
        Array<String> inputs;
    };

    int usage() {
        std::fprintf(stderr, "yr_scripting --root <원본 폴더> --out <출력 폴더> --stamp <표지> [--depfile <d>] [--project <project.yrproject>] <원본>...\n");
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

    bool parseArgs(int argc, char** argv, Args* a) {
        for (int i = 1; i < argc; ++i) {
            const StringView s = argv[i];
            String* slot = nullptr;
            if (s == "--root") { slot = &a->root; }
            else if (s == "--out") { slot = &a->out; }
            else if (s == "--stamp") { slot = &a->stamp; }
            else if (s == "--depfile") { slot = &a->depfile; }
            else if (s == "--project") { slot = &a->project; }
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
        return !a->root.empty() && !a->out.empty() && !a->stamp.empty();
    }
}

int main(int argc, char** argv) {
    Args a;
    if (!parseArgs(argc, argv, &a)) { return usage(); }

    yrs::Unit unit;
    Array<yrs::Diag> diags;
    bool ok = true;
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
        paths.pushBack(a.out + "/" + unit.files[f].rel.view() + ".yrs.h");
        texts.pushBack(yrs::emitFileHeader(unit, f, &meta));
    }
    paths.pushBack(a.out + "/game.yrs.h");
    texts.pushBack(yrs::emitUnitHeader(unit, order));
    paths.pushBack(a.out + "/game.yrs.cpp");
    texts.pushBack(yrs::emitRegistration(unit, meta));
    for (const yrs::PartMeta& m : meta) {
        if (!m.matched) { std::fprintf(stderr, "%s: warning YRS: \"parts\" 의 '%s' 는 이 단위의 스크립트 부품이 아닙니다\n", a.project.cStr(), m.name.cStr()); }
    }
    for (size_t k = 0; k < paths.size(); ++k) {
        if (!writeIfChanged(paths[k], texts[k])) { return 1; }
    }
    if (!a.depfile.empty()) {
        String dep = depPath(a.stamp) + ":";
        for (const yrs::SourceFile& f : unit.files) { dep += " " + depPath(f.path); }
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
