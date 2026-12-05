#include "yr_scripting_lsp.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "yr_json.h"
#include "yr_scripting_front.h"
#include "yr_scripting_project.h"
#include "yr_scripting_stub.h"

#ifndef YRSC_ENGINE_SRC
#define YRSC_ENGINE_SRC ""
#endif

namespace yrs {

    namespace {

        namespace fs = std::filesystem;

        /// 의미 토큰 종류(legend 차례 — 확장 package.json 과 같은 이름).
        const char* const TOKEN_TYPES[] = { "namespace", "type", "class", "enum", "struct", "parameter", "variable", "property", "enumMember", "function", "method" };
        enum : uint32_t { TT_NAMESPACE, TT_TYPE, TT_CLASS, TT_ENUM, TT_STRUCT, TT_PARAMETER, TT_VARIABLE, TT_PROPERTY, TT_ENUM_MEMBER, TT_FUNCTION, TT_METHOD, TT_NONE };

        /// 키워드(색칠은 TextMate 몫 — 의미 토큰은 건너뛰고, 완성에는 냄).
        const char* const KEYWORDS[] = { "namespace", "use", "using", "enum", "struct", "part", "private", "public", "const", "auto", "if", "else",
                                         "while", "for", "return", "break", "continue", "true", "false", "void" };
        /// enum 밑 타입 이름(타입으로 칠하고 완성에 냄).
        const char* const INT_NAMES[] = { "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t", "int64_t", "uint64_t" };

        /// LSP CompletionItemKind.
        enum : int { CK_METHOD = 2, CK_FUNCTION = 3, CK_FIELD = 5, CK_VARIABLE = 6, CK_CLASS = 7, CK_MODULE = 9, CK_ENUM = 13, CK_KEYWORD = 14,
                     CK_ENUM_MEMBER = 20, CK_STRUCT = 22, CK_TYPE = 25 };

        /// 이름 사슬('.')을 따라갈 타입.
        struct TyRef {
            enum class Kind : uint8_t { NONE, BUILTIN, DECL, CPP, HANDLE_DECL, HANDLE_CPP };
            Kind kind = Kind::NONE;
            Builtin builtin = Builtin::BOOL;
            /// DECL·HANDLE_DECL: decls 번호.
            uint32_t decl = NONE;
            /// CPP·HANDLE_CPP: C++ 온 이름.
            String cpp;
            TyRef clone() const {
                TyRef t;
                t.kind = kind;
                t.builtin = builtin;
                t.decl = decl;
                t.cpp = cpp.clone();
                return t;
            }
        };

        /// 범위 안 이름 하나(완성·정의로 가기·색칠이 함께 씀).
        struct Sym {
            enum class Kind : uint8_t { LOCAL, PARAM, CAPTURE, FIELD, METHOD, FUNCTION, DECL, ALIAS, ENUM_VALUE, BUILTIN, STUB_TYPE, STUB_FUNCTION, KEYWORD, MODULE };
            Kind kind = Kind::LOCAL;
            String name;
            /// 값의 타입(METHOD·FUNCTION 은 반환 타입, ALIAS 는 가리키는 타입).
            TyRef type;
            /// DECL·ENUM_VALUE: decls 번호.
            uint32_t decl = NONE;
            /// 정의 자리(path 가 비면 없음, 1 부터 줄·칸).
            String path;
            uint32_t line = 0, column = 0;
            String detail;
        };

        /// '.' 사슬의 마디 하나(name, name(), name<T>()).
        struct Seg {
            String name;
            bool call = false;
            String typeArg;
        };

        /// 열린 글.
        struct Doc {
            String uri, key, text;
            Array<Token> tokens;
        };

        class LspServer {
        public:
            LspServer(String stubDir, String engineSrc) : stubDir_(std::move(stubDir)), engineSrc_(std::move(engineSrc)) {}

            int run() {
#ifdef _WIN32
                // Content-Length 는 바이트 수 — CRLF 를 바꾸지 않게(Windows 전용 호출, 다른 길이 없음)
                _setmode(_fileno(stdin), _O_BINARY);
                _setmode(_fileno(stdout), _O_BINARY);
#endif
                for (;;) {
                    String body;
                    if (!readMessage(&body)) { return shutdown_ ? 0 : 1; }
                    const yr::Json msg = yr::Json::parse(body.data(), body.size());
                    if (!msg.isObject() || !msg["method"].isString()) { continue; }
                    const StringView method = msg["method"].asString();
                    const yr::Json& params = msg["params"];
                    const bool request = msg.contains("id");
                    if (method == "exit") { return shutdown_ ? 0 : 1; }
                    if (method == "initialize") {
                        reply(msg["id"], capabilities());
                    }
                    else if (method == "shutdown") {
                        shutdown_ = true;
                        reply(msg["id"], yr::Json());
                    }
                    else if (method == "textDocument/didOpen") {
                        const yr::Json& td = params["textDocument"];
                        size_t n = 0;
                        const char* text = td["text"].isString() ? td["text"].asString(&n) : "";
                        openDoc(td["uri"].isString() ? StringView(td["uri"].asString()) : StringView(), StringView(text, n));
                        analyze();
                    }
                    else if (method == "textDocument/didChange") {
                        const yr::Json& changes = params["contentChanges"];
                        Doc* d = findDoc(params["textDocument"]["uri"].isString() ? StringView(params["textDocument"]["uri"].asString()) : StringView());
                        // 통째 동기(textDocumentSync 1) — 마지막 변경이 글 전체
                        if (d && changes.isArray() && changes.size() > 0 && changes.at(changes.size() - 1)["text"].isString()) {
                            size_t n = 0;
                            const char* text = changes.at(changes.size() - 1)["text"].asString(&n);
                            d->text = String(text, n);
                            retokenize(d);
                            analyze();
                        }
                    }
                    else if (method == "textDocument/didClose") {
                        const StringView uri = params["textDocument"]["uri"].isString() ? StringView(params["textDocument"]["uri"].asString()) : StringView();
                        for (size_t i = 0; i < docs_.size(); ++i) {
                            if (docs_[i].uri == uri) {
                                docs_.erase(docs_.begin() + i);
                                break;
                            }
                        }
                        analyze();
                    }
                    else if (method == "textDocument/didSave") {
                        analyze();   // 단위 헤더가 바뀌었으면 스텁을 다시 봄
                    }
                    else if (method == "textDocument/completion") {
                        reply(msg["id"], completion(params));
                    }
                    else if (method == "textDocument/definition") {
                        reply(msg["id"], definition(params));
                    }
                    else if (method == "textDocument/semanticTokens/full") {
                        reply(msg["id"], semanticTokens(params));
                    }
                    else if (request) {
                        yr::Json r = yr::Json::object();
                        r["jsonrpc"] = "2.0";
                        r["id"] = msg["id"];
                        yr::Json e = yr::Json::object();
                        e["code"] = -32601;
                        e["message"] = "모르는 요청";
                        r["error"] = std::move(e);
                        send(r);
                    }
                }
            }

        private:
            // ================================================================ 통신
            /// Content-Length 머리 + 몸 하나. 입력이 끝나면 false.
            bool readMessage(String* body) {
                size_t length = 0;
                bool any = false;
                for (;;) {
                    String line;
                    int c = 0;
                    while ((c = std::fgetc(stdin)) != EOF && c != '\n') {
                        if (c != '\r') { line += char(c); }
                    }
                    if (c == EOF) { return false; }
                    if (line.empty()) {
                        if (any) { break; }
                        continue;
                    }
                    any = true;
                    const StringView key = "Content-Length:";
                    if (line.view().startsWith(key)) { length = size_t(std::strtoull(line.cStr() + key.size(), nullptr, 10)); }
                }
                String text(length, '\0');
                return length == 0 || std::fread(text.data(), 1, length, stdin) == length ? (*body = std::move(text), true) : false;
            }

            void send(const yr::Json& msg) {
                const String text = msg.dump();
                std::fprintf(stdout, "Content-Length: %zu\r\n\r\n", text.size());
                std::fwrite(text.data(), 1, text.size(), stdout);
                std::fflush(stdout);
            }

            void reply(const yr::Json& id, yr::Json result) {
                yr::Json r = yr::Json::object();
                r["jsonrpc"] = "2.0";
                r["id"] = id;
                r["result"] = std::move(result);
                send(r);
            }

            void notify(const char* method, yr::Json params) {
                yr::Json r = yr::Json::object();
                r["jsonrpc"] = "2.0";
                r["method"] = method;
                r["params"] = std::move(params);
                send(r);
            }

            /// window/logMessage(1 오류·2 경고·3 알림).
            void log(int type, const String& text) {
                yr::Json p = yr::Json::object();
                p["type"] = type;
                p["message"] = text.cStr();
                notify("window/logMessage", std::move(p));
            }

            yr::Json capabilities() {
                yr::Json caps = yr::Json::object();
                caps["textDocumentSync"] = 1;   // 통째
                yr::Json completion = yr::Json::object();
                completion["triggerCharacters"] = yr::Json::array({ ".", ":" });
                caps["completionProvider"] = std::move(completion);
                caps["definitionProvider"] = true;
                yr::Json legend = yr::Json::object();
                yr::Json types = yr::Json::array();
                for (const char* t : TOKEN_TYPES) { types.pushBack(yr::Json(t)); }
                legend["tokenTypes"] = std::move(types);
                legend["tokenModifiers"] = yr::Json::array();
                yr::Json semantic = yr::Json::object();
                semantic["legend"] = std::move(legend);
                semantic["full"] = true;
                caps["semanticTokensProvider"] = std::move(semantic);
                yr::Json result = yr::Json::object();
                result["capabilities"] = std::move(caps);
                yr::Json info = yr::Json::object();
                info["name"] = "yr_scripting";
                result["serverInfo"] = std::move(info);
                return result;
            }

            // ================================================================ 경로·글
            /// file:///c%3A/a/b.yrs → c:/a/b.yrs(퍼센트 풀기, 드라이브 앞 '/' 뺌).
            static String uriToPath(StringView uri) {
                if (uri.startsWith("file://")) { uri = uri.substr(7); }
                String out;
                for (size_t i = 0; i < uri.size(); ++i) {
                    if (uri[i] == '%' && i + 2 < uri.size()) {
                        out += char(std::strtol(String(uri.substr(i + 1, 2)).cStr(), nullptr, 16));
                        i += 2;
                    }
                    else { out += uri[i]; }
                }
                if (out.size() >= 3 && out[0] == '/' && out[2] == ':') { out.erase(0, 1); }
                return out;
            }

            /// c:/a/b.yrs → file:///c%3A/a/b.yrs(VS Code 꼴).
            static String pathToUri(StringView path) {
                String out = "file://";
                String p;
                for (char c : path) { p += c == '\\' ? '/' : c; }
                if (p.size() >= 2 && p[1] == ':') {
                    out += "/";
                    out += char(p[0] >= 'A' && p[0] <= 'Z' ? p[0] - 'A' + 'a' : p[0]);
                    out += "%3A";
                    p.erase(0, 2);
                }
                const char* const HEX = "0123456789ABCDEF";
                for (char c : p.view()) {
                    const uint8_t b = uint8_t(c);
                    if ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == '-' || b == '.' || b == '_' || b == '~' || b == '/') { out += c; }
                    else {
                        out += '%';
                        out += HEX[b >> 4];
                        out += HEX[b & 15];
                    }
                }
                return out;
            }

            /// 같은 파일인지 비교할 열쇠(정규화한 절대 경로, '/', ASCII 소문자).
            static String keyOf(StringView path) {
                std::error_code ec;
                const std::string abs = fs::absolute(fs::u8path(std::string(path.data(), path.size())), ec).lexically_normal().u8string();
                String out;
                for (char c : abs) {
                    const char d = c == '\\' ? '/' : c;
                    out += d >= 'A' && d <= 'Z' ? char(d - 'A' + 'a') : d;
                }
                return out;
            }

            Doc* findDoc(StringView uri) {
                for (Doc& d : docs_) {
                    if (d.uri == uri) { return &d; }
                }
                return nullptr;
            }

            void openDoc(StringView uri, StringView text) {
                Doc* d = findDoc(uri);
                if (!d) {
                    docs_.pushBack(Doc());
                    d = &docs_.back();
                    d->uri = String(uri);
                    d->key = keyOf(uriToPath(uri).view());
                }
                d->text = String(text);
                retokenize(d);
                // 프로젝트: 위로 올라가며 *.yrproject(project.yrproject 먼저)
                std::error_code ec;
                fs::path dir = fs::u8path(uriToPath(uri).cStr()).parent_path();
                for (;;) {
                    String found;
                    if (fs::exists(dir / "project.yrproject", ec)) { found = String((dir / "project.yrproject").u8string().c_str()); }
                    for (fs::directory_iterator it(dir, ec), end; found.empty() && !ec && it != end; it.increment(ec)) {
                        if (it->path().extension() == ".yrproject") { found = String(it->path().u8string().c_str()); }
                    }
                    if (!found.empty()) {
                        project_ = std::move(found);
                        return;
                    }
                    const fs::path up = dir.parent_path();
                    if (up == dir || up.empty()) { return; }
                    dir = up;
                }
            }

            void retokenize(Doc* d) {
                d->tokens.clear();
                Array<Diag> ignored;
                Lexer lexer(d->text.view(), 0, &ignored, true);
                lexer.run(&d->tokens);
            }

            /// (0 부터 줄, 0 부터 코드 포인트) → 바이트 자리.
            static size_t offsetOf(const String& text, uint32_t line, uint32_t character) {
                size_t i = 0;
                for (uint32_t l = 0; l < line && i < text.size(); ++i) {
                    if (text[i] == '\n') { ++l; }
                }
                for (uint32_t c = 0; i < text.size() && text[i] != '\n';) {
                    if (c == character) { break; }
                    ++i;
                    while (i < text.size() && (uint8_t(text[i]) & 0xC0) == 0x80) { ++i; }
                    ++c;
                }
                return i;
            }

            static bool identChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
            static bool posBefore(uint32_t l1, uint32_t c1, uint32_t l2, uint32_t c2) { return l1 < l2 || (l1 == l2 && c1 < c2); }

            // ================================================================ 분석
            /// 프로젝트 전체를 다시 읽고 검사한 뒤 진단을 냄.
            void analyze() {
                unit_ = Unit();
                diags_.clear();
                projectErrors_.clear();
                fileKeys_.clear();
                if (!project_.empty()) {
                    Array<ProjectFile::UnitDesc> descs;
                    String error;
                    if (!ProjectFile::readUnits(project_, &descs, &error)) { projectErrors_.pushBack(std::move(error)); }
                    const fs::path projectDir = fs::u8path(project_.cStr()).parent_path();
                    bool engine = false;
                    Array<String> folders;
                    for (uint32_t u = 0; u < descs.size(); ++u) {
                        BuildUnit b;
                        b.name = descs[u].name.clone();
                        for (const String& ref : descs[u].refs) {
                            if (ref == StringView("engine")) { b.engine = true; }
                            for (uint32_t o = 0; o < descs.size(); ++o) {
                                if (descs[o].name == ref.view()) { b.refs.pushBack(o); }
                            }
                        }
                        engine = engine || b.engine;
                        unit_.buildUnits.pushBack(std::move(b));
                        folders.pushBack(String((projectDir / fs::u8path(descs[u].folder.cStr())).lexically_normal().u8string().c_str()));
                    }
                    for (uint32_t u = 0; u < descs.size(); ++u) {
                        Array<String> rels;
                        if (!ProjectFile::scanScripts(folders[u], &rels, &error)) {
                            projectErrors_.pushBack(std::move(error));
                            continue;
                        }
                        for (const String& rel : rels) {
                            const String path((fs::u8path(folders[u].cStr()) / fs::u8path(rel.cStr())).lexically_normal().u8string().c_str());
                            const String key = keyOf(path.view());
                            String text;
                            bool open = false;
                            for (const Doc& d : docs_) {
                                if (d.key == key.view()) {
                                    text = d.text.clone();
                                    open = true;
                                }
                            }
                            if (!open && !ProjectFile::readFile(path, &text)) { continue; }
                            parseFile(text.view(), path.view(), rel.view().substr(0, rel.size() - 4), &unit_, &diags_, u, true);
                            fileKeys_.pushBack(key.clone());
                        }
                    }
                    loadStubs(descs, folders, engine, projectDir);
                }
                // 프로젝트 밖(또는 프로젝트 없음) 열린 글은 첫 단위로
                for (const Doc& d : docs_) {
                    bool known = false;
                    for (const String& k : fileKeys_) { known = known || k == d.key.view(); }
                    if (known) { continue; }
                    const String path = uriToPath(d.uri.view());
                    const fs::path stem = fs::u8path(path.cStr()).stem();
                    parseFile(d.text.view(), path.view(), StringView(stem.u8string().c_str()), &unit_, &diags_, 0, true);
                    fileKeys_.pushBack(d.key.clone());
                }
                if (resolve(&unit_, &diags_)) {
                    Array<uint32_t> order;
                    fileOrder(unit_, &order, &diags_);
                }
                publish();
            }

            /// 스텁: 단위 폴더에 .h 가 있는 단위·엔진을 참조하면 엔진 모듈마다. --stub-dir 것이 새것이면 그것, 아니면 <프로젝트>/.yrs/stubs 에 만듦.
            void loadStubs(const Array<ProjectFile::UnitDesc>& descs, const Array<String>& folders, bool engine, const fs::path& projectDir) {
                struct Need {
                    String name, spellRoot, extra;
                    Array<String> headers, includes;
                };
                Array<Need> needs;
                std::error_code ec;
                const String src = engineSrc_.clone();
                for (uint32_t u = 0; u < descs.size(); ++u) {
                    Need n;
                    n.name = descs[u].name.clone();
                    for (fs::recursive_directory_iterator it(fs::u8path(folders[u].cStr()), ec), end; !ec && it != end; it.increment(ec)) {
                        if (it->is_regular_file(ec) && it->path().extension() == ".h") { n.headers.pushBack(String(it->path().u8string().c_str())); }
                    }
                    if (n.headers.empty()) { continue; }
                    if (!src.empty()) {
                        n.includes.pushBack(src.clone());
                        n.includes.pushBack(src + "/core");
                    }
                    n.includes.pushBack(folders[u].clone());
                    needs.pushBack(std::move(n));
                }
                if (engine && !src.empty()) {
                    const String modulesPath = src + "/yr_modules.json";
                    String text;
                    if (ProjectFile::readFile(modulesPath, &text)) {
                        const yr::Json modules = yr::Json::parse(text.data(), text.size());
                        for (size_t k = 0; modules.isObject() && k < modules.size(); ++k) {
                            const StringView name = modules.keyAt(k);
                            const yr::Json& list = modules.at(k);
                            if (name.startsWith("//") || !list.isArray()) { continue; }
                            Need n;
                            n.name = String(name);
                            n.spellRoot = src.clone();
                            n.extra = modulesPath.clone();
                            n.includes.pushBack(src.clone());
                            n.includes.pushBack(src + "/core");
                            for (size_t h = 0; h < list.size(); ++h) {
                                if (list.at(h).isString()) { n.headers.pushBack(src + "/" + list.at(h).asString()); }
                            }
                            needs.pushBack(std::move(n));
                        }
                    }
                    else if (!warnedEngine_) {
                        warnedEngine_ = true;
                        log(2, "yrs: 엔진 모듈 표를 읽지 못했습니다: " + modulesPath);
                    }
                }
                else if (engine && !warnedEngine_) {
                    warnedEngine_ = true;
                    log(2, String("yrs: 엔진 src 를 모릅니다(--engine-src) — 엔진 모듈 이름은 검사·완성에 없습니다"));
                }
                const String cache((projectDir / ".yrs" / "stubs").u8string().c_str());
                for (const Need& n : needs) {
                    // 새것인지: 헤더·표보다 늦게 쓰였고, 읽히고, 자리(file·line)가 있음
                    Stub stub;
                    bool loaded = false;
                    for (int c = 0; c < 2 && !loaded; ++c) {
                        if (c == 0 && stubDir_.empty()) { continue; }
                        const String path = (c == 0 ? stubDir_ : cache) + "/" + n.name.view() + ".yrstub";
                        const fs::file_time_type at = fs::last_write_time(fs::u8path(path.cStr()), ec);
                        if (ec) { continue; }
                        bool fresh = true;
                        for (const String& h : n.headers) {
                            const fs::file_time_type ht = fs::last_write_time(fs::u8path(h.cStr()), ec);
                            fresh = fresh && !ec && ht <= at;
                        }
                        if (!n.extra.empty()) {
                            const fs::file_time_type et = fs::last_write_time(fs::u8path(n.extra.cStr()), ec);
                            fresh = fresh && !ec && et <= at;
                        }
                        Stub s;
                        String why;
                        if (!fresh || !readStub(path, &s, &why)) { continue; }
                        if ((!s.types.empty() && s.types[0].file.empty()) || (!s.functions.empty() && s.functions[0].file.empty())) { continue; }   // 자리 없는 옛 꼴
                        stub = std::move(s);
                        loaded = true;
                    }
                    if (!loaded) {
                        const String clang = findClang();
                        if (clang.empty()) { continue; }
                        StubArgs a;
                        a.clang = clang.clone();
                        a.name = n.name.clone();
                        a.out = cache + "/" + n.name.view() + ".yrstub";
                        a.spellRoot = n.spellRoot.clone();
                        for (const String& i : n.includes) { a.includes.pushBack(i.clone()); }
#ifdef _WIN32
                        a.defines.pushBack(String("YR_PLATFORM_WINDOWS"));   // CMake 와 같이 — 이름만 읽으므로 백엔드는 아무것이나 하나
                        a.defines.pushBack(String("YR_USE_VULKAN"));
#endif
                        for (const String& h : n.headers) { a.headers.pushBack(h.clone()); }
                        log(3, "yrs: 스텁 만드는 중 " + n.name);
                        String why;
                        if (!makeStub(a) || !readStub(a.out, &stub, &why)) {
                            log(1, "yrs: 스텁을 만들지 못했습니다: " + n.name);
                            continue;
                        }
                    }
                    unit_.stubs.pushBack(std::move(stub));
                }
            }

            /// clang-cl: YR_SCRIPTING_CLANG → vswhere(VS 의 LLVM 구성 요소). 못 찾으면 빈 글(한 번 알림).
            String findClang() {
                if (!clang_.empty() || clangTried_) { return clang_.clone(); }
                clangTried_ = true;
                if (const char* env = std::getenv("YR_SCRIPTING_CLANG")) {
                    if (env[0] != '\0') { clang_ = env; }
                }
                std::error_code ec;
                const char* pf = std::getenv("ProgramFiles(x86)");
                if (clang_.empty() && pf) {
                    const fs::path vswhere = fs::u8path(pf) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe";
                    const fs::path out = fs::temp_directory_path(ec) / "yrs_vswhere.txt";
                    const std::string cmd = "\"\"" + vswhere.u8string() + "\" -latest -products * -property installationPath > \"" + out.u8string() + "\"\"";
                    String text;
                    if (fs::exists(vswhere, ec) && std::system(cmd.c_str()) == 0 && ProjectFile::readFile(String(out.u8string().c_str()), &text)) {
                        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) { text.popBack(); }
                        const fs::path clang = fs::u8path(text.cStr()) / "VC" / "Tools" / "Llvm" / "x64" / "bin" / "clang-cl.exe";
                        if (fs::exists(clang, ec)) { clang_ = String(clang.u8string().c_str()); }
                    }
                    fs::remove(out, ec);
                }
                if (clang_.empty()) { log(1, String("yrs: clang-cl 을 찾지 못했습니다(YR_SCRIPTING_CLANG 또는 VS 의 \"C++ Clang tools for Windows\") — C++ 이름은 검사·완성에 없습니다")); }
                return clang_.clone();
            }

            /// 진단: 단위의 모든 파일(없어진 것은 비워 냄)과 프로젝트 파일.
            void publish() {
                Array<String> uris;
                for (uint32_t f = 0; f < unit_.files.size(); ++f) {
                    String uri = pathToUri(unit_.files[f].path.view());
                    const Doc* doc = nullptr;
                    for (const Doc& d : docs_) {
                        if (d.key == fileKeys_[f].view()) {
                            uri = d.uri.clone();
                            doc = &d;
                        }
                    }
                    yr::Json list = yr::Json::array();
                    for (const Diag& d : diags_) {
                        if (d.pos.file != f) { continue; }
                        const uint32_t line = d.pos.line > 0 ? d.pos.line - 1 : 0;
                        const uint32_t column = d.pos.column > 0 ? d.pos.column - 1 : 0;
                        uint32_t length = 1;
                        for (size_t t = 0; doc && t < doc->tokens.size(); ++t) {
                            const Token& k = doc->tokens[t];
                            if (k.kind != Token::Kind::END && k.pos.line == d.pos.line && k.pos.column == d.pos.column) {
                                length = uint32_t(k.text.size()) + (k.kind == Token::Kind::STRING ? 2 : 0);
                            }
                        }
                        list.pushBack(diagJson(line, column, length, d.message.view()));
                    }
                    yr::Json p = yr::Json::object();
                    p["uri"] = uri.cStr();
                    p["diagnostics"] = std::move(list);
                    notify("textDocument/publishDiagnostics", std::move(p));
                    uris.pushBack(std::move(uri));
                }
                if (!project_.empty()) {
                    String uri = pathToUri(project_.view());
                    yr::Json list = yr::Json::array();
                    for (const String& e : projectErrors_) { list.pushBack(diagJson(0, 0, 1, e.view())); }
                    yr::Json p = yr::Json::object();
                    p["uri"] = uri.cStr();
                    p["diagnostics"] = std::move(list);
                    notify("textDocument/publishDiagnostics", std::move(p));
                    uris.pushBack(std::move(uri));
                }
                // 지난번에 냈는데 이번에 없는 파일은 비움
                for (const String& old : published_) {
                    bool still = false;
                    for (const String& u : uris) { still = still || u == old.view(); }
                    if (still) { continue; }
                    yr::Json p = yr::Json::object();
                    p["uri"] = old.cStr();
                    p["diagnostics"] = yr::Json::array();
                    notify("textDocument/publishDiagnostics", std::move(p));
                }
                published_ = std::move(uris);
            }

            static yr::Json diagJson(uint32_t line, uint32_t column, uint32_t length, StringView message) {
                yr::Json d = yr::Json::object();
                d["range"] = rangeJson(line, column, line, column + length);
                d["severity"] = 1;
                d["source"] = "yrs";
                d["message"] = yr::Json(message.data(), message.size());
                return d;
            }

            static yr::Json rangeJson(uint32_t l0, uint32_t c0, uint32_t l1, uint32_t c1) {
                yr::Json start = yr::Json::object();
                start["line"] = l0;
                start["character"] = c0;
                yr::Json end = yr::Json::object();
                end["line"] = l1;
                end["character"] = c1;
                yr::Json r = yr::Json::object();
                r["start"] = std::move(start);
                r["end"] = std::move(end);
                return r;
            }

            // ================================================================ 범위·타입
            /// 문서 열쇠의 unit 파일 번호(없으면 NONE).
            uint32_t fileOf(const String& key) const {
                for (uint32_t f = 0; f < fileKeys_.size(); ++f) {
                    if (fileKeys_[f] == key.view()) { return f; }
                }
                return NONE;
            }

            TyRef tyFromTy(const Ty& t) const {
                TyRef r;
                if (t.kind == Ty::Kind::BUILTIN) {
                    r.kind = TyRef::Kind::BUILTIN;
                    r.builtin = Builtin(t.builtin);
                }
                else if (t.kind == Ty::Kind::ENUM || t.kind == Ty::Kind::STRUCT || t.kind == Ty::Kind::PART) {
                    r.kind = TyRef::Kind::DECL;
                    r.decl = t.ref;
                }
                else if (t.kind == Ty::Kind::CPP) {
                    r.kind = TyRef::Kind::CPP;
                    r.cpp = t.cpp.clone();
                }
                else if (t.kind == Ty::Kind::HANDLE) {
                    r.kind = t.ref != NONE ? TyRef::Kind::HANDLE_DECL : TyRef::Kind::HANDLE_CPP;
                    r.decl = t.ref;
                    r.cpp = t.cpp.clone();
                }
                return r;
            }

            /// 적힌 타입 이름 → 타입(기본·안쪽 using·맨 위 using·선언·스텁 C++).
            TyRef tyFromName(StringView name, uint32_t file, uint32_t ownerDecl, int depth = 0) const {
                TyRef r;
                if (depth > 8) { return r; }
                for (uint8_t b = 0; b <= uint8_t(Builtin::ENTITY); ++b) {
                    if (name == builtinName(Builtin(b))) {
                        r.kind = TyRef::Kind::BUILTIN;
                        r.builtin = Builtin(b);
                        return r;
                    }
                }
                if (ownerDecl != NONE) {
                    for (const Alias& a : unit_.decls[ownerDecl].aliases) {
                        if (a.name == name) { return a.type.kind != TypeRef::Kind::UNRESOLVED ? tyFromTypeRef(a.type) : tyFromName(a.type.name.view(), file, NONE, depth + 1); }
                    }
                }
                if (file != NONE && file < unit_.files.size()) {
                    for (const Alias& a : unit_.files[file].aliases) {
                        if (a.name == name) { return a.type.kind != TypeRef::Kind::UNRESOLVED ? tyFromTypeRef(a.type) : tyFromName(a.type.name.view(), file, NONE, depth + 1); }
                    }
                }
                for (uint32_t d = 0; d < unit_.decls.size(); ++d) {
                    if (unit_.decls[d].name == name) {
                        r.kind = TyRef::Kind::DECL;
                        r.decl = d;
                        return r;
                    }
                }
                for (const Stub& s : unit_.stubs) {
                    for (const StubType& t : s.types) {
                        if (t.name == name) {
                            r.kind = TyRef::Kind::CPP;
                            r.cpp = String(name);
                            return r;
                        }
                    }
                }
                return r;
            }

            TyRef tyFromTypeRef(const TypeRef& t) const {
                TyRef r;
                if (t.kind == TypeRef::Kind::BUILTIN) {
                    r.kind = TyRef::Kind::BUILTIN;
                    r.builtin = t.builtin;
                }
                else if (t.kind == TypeRef::Kind::ENUM || t.kind == TypeRef::Kind::STRUCT) {
                    r.kind = TyRef::Kind::DECL;
                    r.decl = t.decl;
                }
                else if (t.kind == TypeRef::Kind::CPP) {
                    r.kind = TyRef::Kind::CPP;
                    r.cpp = t.cpp.clone();
                }
                return r;
            }

            /// 스텁 qualType("float () const")의 반환 타입.
            TyRef tyFromQual(StringView qual, StringView owner) const {
                size_t end = qual.find(" (");
                if (end == StringView::NPOS) { end = qual.find('('); }
                StringView ret = qual.substr(0, end == StringView::NPOS ? qual.size() : end);
                for (const char* pre : { "const ", "class ", "struct ", "enum " }) {
                    if (ret.startsWith(pre)) { ret.removePrefix(std::strlen(pre)); }
                }
                while (!ret.empty() && (ret.back() == '&' || ret.back() == '*' || ret.back() == ' ')) { ret.removeSuffix(1); }
                TyRef r;
                const char* const PLAIN[] = { "bool", "int", "unsigned int", "float" };
                const Builtin MAPS[] = { Builtin::BOOL, Builtin::INT32, Builtin::UINT32, Builtin::FLOAT };
                for (size_t k = 0; k < 4; ++k) {
                    if (ret == PLAIN[k]) {
                        r.kind = TyRef::Kind::BUILTIN;
                        r.builtin = MAPS[k];
                        return r;
                    }
                }
                // 온 이름 → owner 의 namespace 를 붙인 이름
                TyRef t = tyFromName(ret, NONE, NONE);
                if (t.kind != TyRef::Kind::NONE) { return t; }
                const size_t ns = owner.rfind("::");
                if (ns != StringView::NPOS) {
                    const String full = String(owner.substr(0, ns + 2)) + ret;
                    return tyFromName(full.view(), NONE, NONE);
                }
                return r;
            }

            /// 자리가 담긴 선언(없으면 NONE).
            uint32_t declAt(uint32_t file, uint32_t line, uint32_t column) const {
                for (uint32_t d = 0; d < unit_.decls.size(); ++d) {
                    const Decl& x = unit_.decls[d];
                    if (x.pos.file != file || x.end.line == 0) { continue; }
                    if (!posBefore(line, column, x.pos.line, x.pos.column) && !posBefore(x.end.line, x.end.column, line, column)) { return d; }
                }
                return NONE;
            }

            /// 블록 안 지역(자리 앞에 선언된 것, 자리를 담은 블록 안으로).
            void collectLocals(uint32_t stmt, uint32_t file, uint32_t line, uint32_t column, uint32_t ownerDecl, Array<Sym>* out) const {
                if (stmt == NONE) { return; }
                const Stmt& s = unit_.stmts[stmt];
                if (posBefore(line, column, s.line, s.column)) { return; }
                if (s.kind == Stmt::Kind::LOCAL) {
                    Sym y;
                    y.kind = Sym::Kind::LOCAL;
                    y.name = s.name.clone();
                    y.type = s.type.kind != Ty::Kind::UNSET ? tyFromTy(s.type) : tyFromName(s.typeName.view(), file, ownerDecl);
                    y.path = unit_.files[s.file].path.clone();
                    y.line = s.line;
                    y.column = s.column;
                    y.detail = s.typeName.clone();
                    out->pushBack(std::move(y));
                }
                else if (s.kind == Stmt::Kind::BLOCK) {
                    if (posBefore(s.endLine, s.endColumn, line, column)) { return; }
                    for (uint32_t c : s.list) { collectLocals(c, file, line, column, ownerDecl, out); }
                }
                else if (s.kind == Stmt::Kind::IF) {
                    collectLocals(s.body, file, line, column, ownerDecl, out);
                    collectLocals(s.elseBody, file, line, column, ownerDecl, out);
                }
                else if (s.kind == Stmt::Kind::WHILE) { collectLocals(s.body, file, line, column, ownerDecl, out); }
                else if (s.kind == Stmt::Kind::FOR) {
                    // for 의 init 지역은 몸(블록) 안에서만
                    if (s.body != NONE && unit_.stmts[s.body].kind == Stmt::Kind::BLOCK) {
                        const Stmt& b = unit_.stmts[s.body];
                        if (posBefore(b.endLine, b.endColumn, line, column)) { return; }
                        collectLocals(s.init, file, line, column, ownerDecl, out);
                        collectLocals(s.body, file, line, column, ownerDecl, out);
                    }
                }
            }

            void addParam(const Param& p, uint32_t file, uint32_t ownerDecl, Array<Sym>* out) const {
                Sym y;
                y.kind = Sym::Kind::PARAM;
                y.name = p.name.clone();
                y.type = p.type.kind != Ty::Kind::UNSET ? tyFromTy(p.type) : tyFromName(p.typeName.view(), file, ownerDecl);
                y.path = unit_.files[file].path.clone();
                y.line = p.line;
                y.column = p.column;
                y.detail = p.typeName.clone();
                out->pushBack(std::move(y));
            }

            /// 선언 하나의 멤버(칸·메서드, enum 이면 값).
            void declMembers(uint32_t d, Array<Sym>* out) const {
                const Decl& x = unit_.decls[d];
                const String& path = unit_.files[x.pos.file].path;
                for (const Member& m : x.members) {
                    Sym y;
                    y.kind = Sym::Kind::FIELD;
                    y.name = m.name.clone();
                    y.type = m.type.kind != TypeRef::Kind::UNRESOLVED ? tyFromTypeRef(m.type) : tyFromName(m.type.name.view(), x.pos.file, d);
                    y.path = path.clone();
                    y.line = m.pos.line;
                    y.column = m.pos.column;
                    y.detail = m.type.name.clone();
                    out->pushBack(std::move(y));
                }
                for (uint32_t f : x.methods) {
                    const Function& fn = unit_.functions[f];
                    Sym y;
                    y.kind = Sym::Kind::METHOD;
                    y.name = fn.name.clone();
                    y.type = fn.returnType.kind != Ty::Kind::UNSET ? tyFromTy(fn.returnType) : tyFromName(fn.returnName.view(), x.pos.file, d);
                    y.path = path.clone();
                    y.line = fn.line;
                    y.column = fn.column;
                    y.detail = fn.returnName + " " + fn.name.view() + "(…)";
                    out->pushBack(std::move(y));
                }
                for (uint32_t v = 0; x.kind == Decl::Kind::ENUM && v < x.values.size(); ++v) {
                    Sym y;
                    y.kind = Sym::Kind::ENUM_VALUE;
                    y.name = x.values[v].name.clone();
                    y.decl = d;
                    y.path = path.clone();
                    y.line = x.values[v].pos.line;
                    y.column = x.values[v].pos.column;
                    y.detail = x.name.clone();
                    out->pushBack(std::move(y));
                }
            }

            /// 타입의 '.' 멤버.
            void membersOf(const TyRef& t, Array<Sym>* out) const {
                if ((t.kind == TyRef::Kind::DECL || t.kind == TyRef::Kind::HANDLE_DECL) && t.decl < unit_.decls.size()) {
                    const Decl& x = unit_.decls[t.decl];
                    if (x.kind != Decl::Kind::ENUM) { declMembers(t.decl, out); }
                    return;
                }
                if (t.kind == TyRef::Kind::BUILTIN) {
                    if (t.builtin == Builtin::ENTITY) {
                        const char* const METHODS[] = { "getComponent", "addComponent", "removeComponent", "isAlive", "destroy" };
                        const char* const DETAILS[] = { "auto getComponent<T>()", "auto addComponent<T>()", "void removeComponent<T>()", "bool isAlive()", "void destroy()" };
                        for (size_t k = 0; k < 5; ++k) {
                            Sym y;
                            y.kind = Sym::Kind::METHOD;
                            y.name = METHODS[k];
                            y.detail = DETAILS[k];
                            if (k == 3) {
                                y.type.kind = TyRef::Kind::BUILTIN;
                                y.type.builtin = Builtin::BOOL;
                            }
                            out->pushBack(std::move(y));
                        }
                    }
                    const uint32_t count = t.builtin == Builtin::VEC2 ? 2 : t.builtin == Builtin::VEC3 ? 3 : (t.builtin == Builtin::VEC4 || t.builtin == Builtin::QUAT) ? 4 : 0;
                    const char* const AXES[] = { "x", "y", "z", "w" };
                    for (uint32_t k = 0; k < count; ++k) {
                        Sym y;
                        y.kind = Sym::Kind::FIELD;
                        y.name = AXES[k];
                        y.type.kind = TyRef::Kind::BUILTIN;
                        y.type.builtin = Builtin::FLOAT;
                        y.detail = "float";
                        out->pushBack(std::move(y));
                    }
                    return;
                }
                if (t.kind == TyRef::Kind::CPP || t.kind == TyRef::Kind::HANDLE_CPP) {
                    for (const Stub& s : unit_.stubs) {
                        for (const StubFunction& f : s.functions) {
                            if (f.owner != t.cpp.view() || f.name.view().startsWith("operator")) { continue; }   // 연산자는 이름으로 부르지 않음
                            Sym y;
                            y.kind = Sym::Kind::METHOD;
                            y.name = f.name.clone();
                            y.type = tyFromQual(f.type.view(), f.owner.view());
                            y.path = f.file.clone();
                            y.line = f.line;
                            y.column = 1;
                            y.detail = f.type.clone();
                            out->pushBack(std::move(y));
                        }
                    }
                }
            }

            /// 자리에 따른 이름(선언 안 멤버·함수 인자·지역·람다 잡기). 뒤에 둔 것이 안쪽.
            void positional(uint32_t file, uint32_t line, uint32_t column, Array<Sym>* out) const {
                if (file == NONE) { return; }
                const uint32_t owner = declAt(file, line, column);
                if (owner != NONE) {
                    const Decl& x = unit_.decls[owner];
                    for (const Alias& a : x.aliases) {
                        Sym y;
                        y.kind = Sym::Kind::ALIAS;
                        y.name = a.name.clone();
                        y.type = a.type.kind != TypeRef::Kind::UNRESOLVED ? tyFromTypeRef(a.type) : tyFromName(a.type.name.view(), file, NONE);
                        y.path = unit_.files[file].path.clone();
                        y.line = a.pos.line;
                        y.column = a.pos.column;
                        y.detail = a.type.name.clone();
                        out->pushBack(std::move(y));
                    }
                    declMembers(owner, out);
                }
                for (const Function& fn : unit_.functions) {
                    if (fn.file != file || fn.body == NONE) { continue; }
                    const Stmt& b = unit_.stmts[fn.body];
                    if (posBefore(line, column, fn.line, fn.column) || posBefore(b.endLine, b.endColumn, line, column)) { continue; }
                    for (const Param& p : fn.params) { addParam(p, file, fn.owner, out); }
                    collectLocals(fn.body, file, line, column, fn.owner, out);
                }
                for (const Lambda& l : unit_.lambdas) {
                    if (l.file != file || l.body == NONE) { continue; }
                    const Stmt& b = unit_.stmts[l.body];
                    if (posBefore(line, column, l.line, l.column) || posBefore(b.endLine, b.endColumn, line, column)) { continue; }
                    for (const Capture& c : l.captures) {
                        Sym y;
                        y.kind = Sym::Kind::CAPTURE;
                        y.name = c.name.clone();
                        y.type = tyFromTy(c.type);
                        y.path = unit_.files[file].path.clone();
                        y.line = c.line;
                        y.column = c.column;
                        out->pushBack(std::move(y));
                    }
                    for (const Param& p : l.params) { addParam(p, file, owner, out); }
                    collectLocals(l.body, file, line, column, owner, out);
                }
            }

            /// 자리와 무관한 이름(선언·자유 함수·맨 위 using·기본 타입·스텁). keywords 면 키워드·모듈도.
            void global(uint32_t file, bool keywords, Array<Sym>* out) const {
                for (uint32_t d = 0; d < unit_.decls.size(); ++d) {
                    const Decl& x = unit_.decls[d];
                    Sym y;
                    y.kind = Sym::Kind::DECL;
                    y.name = x.name.clone();
                    y.decl = d;
                    y.type.kind = TyRef::Kind::DECL;
                    y.type.decl = d;
                    y.path = unit_.files[x.pos.file].path.clone();
                    y.line = x.pos.line;
                    y.column = x.pos.column;
                    y.detail = x.kind == Decl::Kind::PART ? "part" : x.kind == Decl::Kind::STRUCT ? "struct" : "enum";
                    out->pushBack(std::move(y));
                }
                if (file != NONE) {
                    for (const Alias& a : unit_.files[file].aliases) {
                        Sym y;
                        y.kind = Sym::Kind::ALIAS;
                        y.name = a.name.clone();
                        y.type = a.type.kind != TypeRef::Kind::UNRESOLVED ? tyFromTypeRef(a.type) : tyFromName(a.type.name.view(), file, NONE);
                        y.path = unit_.files[file].path.clone();
                        y.line = a.pos.line;
                        y.column = a.pos.column;
                        y.detail = a.type.name.clone();
                        out->pushBack(std::move(y));
                    }
                }
                for (const Function& fn : unit_.functions) {
                    if (fn.owner != NONE) { continue; }
                    Sym y;
                    y.kind = Sym::Kind::FUNCTION;
                    y.name = fn.name.clone();
                    y.type = fn.returnType.kind != Ty::Kind::UNSET ? tyFromTy(fn.returnType) : tyFromName(fn.returnName.view(), fn.file, NONE);
                    y.path = unit_.files[fn.file].path.clone();
                    y.line = fn.line;
                    y.column = fn.column;
                    y.detail = fn.returnName + " " + fn.name.view() + "(…)";
                    out->pushBack(std::move(y));
                }
                for (uint8_t b = 0; b <= uint8_t(Builtin::ENTITY); ++b) {
                    Sym y;
                    y.kind = Sym::Kind::BUILTIN;
                    y.name = builtinName(Builtin(b));
                    y.type.kind = TyRef::Kind::BUILTIN;
                    y.type.builtin = Builtin(b);
                    out->pushBack(std::move(y));
                }
                for (const char* n : INT_NAMES) {
                    Sym y;
                    y.kind = Sym::Kind::BUILTIN;
                    y.name = n;
                    out->pushBack(std::move(y));
                }
                for (const Stub& s : unit_.stubs) {
                    for (const StubType& t : s.types) {
                        Sym y;
                        y.kind = Sym::Kind::STUB_TYPE;
                        y.name = t.name.clone();
                        y.type.kind = TyRef::Kind::CPP;
                        y.type.cpp = t.name.clone();
                        y.path = t.file.clone();
                        y.line = t.line;
                        y.column = 1;
                        y.detail = t.kind + " (" + s.name.view() + ")";
                        out->pushBack(std::move(y));
                    }
                    for (const StubFunction& f : s.functions) {
                        if (!f.owner.empty() || f.name.view().contains("operator")) { continue; }
                        Sym y;
                        y.kind = Sym::Kind::STUB_FUNCTION;
                        y.name = f.name.clone();
                        y.type = tyFromQual(f.type.view(), f.name.view());
                        y.path = f.file.clone();
                        y.line = f.line;
                        y.column = 1;
                        y.detail = f.type.clone();
                        out->pushBack(std::move(y));
                    }
                }
                if (keywords) {
                    for (const char* k : KEYWORDS) {
                        Sym y;
                        y.kind = Sym::Kind::KEYWORD;
                        y.name = k;
                        out->pushBack(std::move(y));
                    }
                    Sym clone;
                    clone.kind = Sym::Kind::FUNCTION;
                    clone.name = "clone";
                    clone.detail = "T clone(T x) — 비싼 값의 복사";
                    out->pushBack(std::move(clone));
                }
            }

            /// 이름 하나 찾기(자리 이름은 안쪽부터, 그다음 전역).
            bool lookup(StringView name, const Array<Sym>& local, const Array<Sym>& globals, const Sym** out) const {
                for (size_t i = local.size(); i-- > 0;) {
                    if (local[i].name == name) {
                        *out = &local[i];
                        return true;
                    }
                }
                for (const Sym& s : globals) {
                    if (s.name == name) {
                        *out = &s;
                        return true;
                    }
                }
                return false;
            }

            /// '.' 바로 앞(dot 은 그 '.' 의 바이트 자리)의 이름 사슬을 거꾸로 읽음. 못 읽으면 false.
            static bool readChain(const String& text, size_t dot, Array<Seg>* segs) {
                size_t i = dot;
                for (;;) {
                    size_t k = i;
                    while (k > 0 && (text[k - 1] == ' ' || text[k - 1] == '\t')) { --k; }
                    Seg s;
                    if (k > 0 && text[k - 1] == ')') {
                        // 짝 '(' 까지
                        size_t m = k - 1;
                        int depth = 0;
                        for (;;) {
                            if (text[m] == ')') { ++depth; }
                            else if (text[m] == '(' && --depth == 0) { break; }
                            if (m == 0) { return false; }
                            --m;
                        }
                        s.call = true;
                        k = m;
                        while (k > 0 && (text[k - 1] == ' ' || text[k - 1] == '\t')) { --k; }
                        if (k > 0 && text[k - 1] == '>') {
                            size_t m2 = k - 1;
                            while (m2 > 0 && text[m2 - 1] != '<') { --m2; }
                            if (m2 == 0) { return false; }
                            String arg;
                            for (size_t c = m2; c < k - 1; ++c) {
                                if (text[c] != ' ') { arg += text[c]; }
                            }
                            s.typeArg = std::move(arg);
                            k = m2 - 1;
                        }
                    }
                    const size_t e = k;
                    while (k > 0 && identChar(text[k - 1])) { --k; }
                    if (k == e) { return false; }
                    s.name = String(text.data() + k, e - k);
                    segs->pushBack(std::move(s));
                    while (k > 0 && (text[k - 1] == ' ' || text[k - 1] == '\t')) { --k; }
                    if (k > 0 && text[k - 1] == '.') {
                        i = k - 1;
                        continue;
                    }
                    return true;
                }
            }

            /// 사슬(거꾸로 읽은 segs)을 따라 맨 끝 값의 타입.
            bool chainType(const Array<Seg>& segs, const Array<Sym>& local, const Array<Sym>& globals, TyRef* out) const {
                if (segs.empty()) { return false; }
                const Sym* head = nullptr;
                if (!lookup(segs.back().name.view(), local, globals, &head)) { return false; }
                TyRef t = head->type.clone();
                for (size_t i = segs.size() - 1; i-- > 0;) {
                    const Seg& s = segs[i];
                    if (!s.typeArg.empty() && (s.name == StringView("getComponent") || s.name == StringView("addComponent"))) {
                        TyRef h = tyFromName(s.typeArg.view(), NONE, NONE);
                        t = TyRef();
                        if (h.kind == TyRef::Kind::DECL) {
                            t.kind = TyRef::Kind::HANDLE_DECL;
                            t.decl = h.decl;
                        }
                        else {
                            t.kind = TyRef::Kind::HANDLE_CPP;
                            t.cpp = s.typeArg.clone();
                        }
                        continue;
                    }
                    Array<Sym> members;
                    membersOf(t, &members);
                    bool found = false;
                    for (const Sym& m : members) {
                        if (m.name == s.name.view()) {
                            t = m.type.clone();
                            found = true;
                            break;
                        }
                    }
                    if (!found) { return false; }
                }
                *out = std::move(t);
                return true;
            }

            /// 완성·정의가 쓰는 글자리 문맥.
            struct Context {
                const Doc* doc = nullptr;
                uint32_t file = NONE;
                /// 1 부터(Lexer·마디 자리와 같은 꼴).
                uint32_t line = 0, column = 0;
                /// 커서 앞 이름 조각의 시작·끝 바이트.
                size_t start = 0, end = 0;
            };

            bool context(const yr::Json& params, Context* c) const {
                const yr::Json& td = params["textDocument"];
                if (!td["uri"].isString()) { return false; }
                const StringView uri = td["uri"].asString();
                for (const Doc& d : docs_) {
                    if (d.uri == uri) { c->doc = &d; }
                }
                if (!c->doc) { return false; }
                const yr::Json& pos = params["position"];
                const uint32_t line = uint32_t(pos.value("line", int64_t(0)));
                const uint32_t character = uint32_t(pos.value("character", int64_t(0)));
                c->file = fileOf(c->doc->key);
                c->line = line + 1;
                c->column = character + 1;
                c->end = offsetOf(c->doc->text, line, character);
                c->start = c->end;
                while (c->start > 0 && identChar(c->doc->text[c->start - 1])) { --c->start; }
                return true;
            }

            // ================================================================ 완성
            yr::Json completion(const yr::Json& params) const {
                yr::Json items = yr::Json::array();
                Context c;
                if (!context(params, &c)) { return items; }
                const String& text = c.doc->text;
                Array<Sym> local, globals;
                positional(c.file, c.line, c.column, &local);
                global(c.file, true, &globals);
                Array<Sym> offer;
                if (c.start > 0 && text[c.start - 1] == '.') {
                    Array<Seg> segs;
                    TyRef t;
                    if (readChain(text, c.start - 1, &segs) && chainType(segs, local, globals, &t)) { membersOf(t, &offer); }
                }
                else if (c.start > 1 && text[c.start - 1] == ':' && text[c.start - 2] == ':') {
                    // 한정 이름: enum 값, 또는 스텁 이름의 다음 마디
                    size_t q = c.start - 2;
                    while (q > 0 && (identChar(text[q - 1]) || text[q - 1] == ':')) { --q; }
                    const String qual(text.data() + q, c.start - 2 - q);
                    bool isEnum = false;
                    for (uint32_t d = 0; d < unit_.decls.size(); ++d) {
                        if (unit_.decls[d].kind == Decl::Kind::ENUM && unit_.decls[d].name == qual.view()) {
                            declMembers(d, &offer);
                            isEnum = true;
                        }
                    }
                    if (!isEnum) {
                        // C++ 타입이면 그 메서드(정적 부르기 — yr::quat::rotation)
                        TyRef owner;
                        owner.kind = TyRef::Kind::CPP;
                        owner.cpp = qual.clone();
                        membersOf(owner, &offer);
                        const String prefix = qual + "::";
                        Array<String> seen;
                        for (const Sym& s : globals) {
                            if ((s.kind != Sym::Kind::STUB_TYPE && s.kind != Sym::Kind::STUB_FUNCTION) || !s.name.view().startsWith(prefix.view())) { continue; }
                            const StringView rest = s.name.view().substr(prefix.size());
                            const size_t more = rest.find("::");
                            const StringView head = rest.substr(0, more);
                            bool dup = false;
                            for (const String& x : seen) { dup = dup || x == head; }
                            if (dup) { continue; }
                            seen.pushBack(String(head));
                            Sym y;
                            y.kind = more == StringView::NPOS ? s.kind : Sym::Kind::MODULE;
                            y.name = String(head);
                            y.detail = more == StringView::NPOS ? s.detail.clone() : String("namespace");
                            offer.pushBack(std::move(y));
                        }
                    }
                }
                else {
                    // use 뒤는 엔진 모듈 이름
                    size_t ls = c.start;
                    while (ls > 0 && text[ls - 1] != '\n') { --ls; }
                    StringView before(text.data() + ls, c.start - ls);
                    while (!before.empty() && (before[0] == ' ' || before[0] == '\t')) { before.removePrefix(1); }
                    if (before == "use " || before == "use\t") {
                        String modules;
                        if (!engineSrc_.empty() && ProjectFile::readFile(engineSrc_ + "/yr_modules.json", &modules)) {
                            const yr::Json j = yr::Json::parse(modules.data(), modules.size());
                            for (size_t k = 0; j.isObject() && k < j.size(); ++k) {
                                if (StringView(j.keyAt(k)).startsWith("//")) { continue; }
                                Sym y;
                                y.kind = Sym::Kind::MODULE;
                                y.name = j.keyAt(k);
                                offer.pushBack(std::move(y));
                            }
                        }
                    }
                    else {
                        // 자리 이름(안쪽이 이김 — 같은 이름은 한 번)
                        for (size_t i = local.size(); i-- > 0;) {
                            bool dup = false;
                            for (const Sym& o : offer) { dup = dup || o.name == local[i].name.view(); }
                            if (!dup) { offer.pushBack(std::move(local[i])); }
                        }
                        for (Sym& s : globals) { offer.pushBack(std::move(s)); }
                    }
                }
                Array<String> labels;
                for (const Sym& s : offer) {
                    bool dup = false;
                    for (const String& l : labels) { dup = dup || l == s.name.view(); }
                    if (dup) { continue; }
                    labels.pushBack(s.name.clone());
                    yr::Json it = yr::Json::object();
                    it["label"] = s.name.cStr();
                    int kind = CK_VARIABLE;
                    if (s.kind == Sym::Kind::FIELD) { kind = CK_FIELD; }
                    else if (s.kind == Sym::Kind::METHOD) { kind = CK_METHOD; }
                    else if (s.kind == Sym::Kind::FUNCTION || s.kind == Sym::Kind::STUB_FUNCTION) { kind = CK_FUNCTION; }
                    else if (s.kind == Sym::Kind::DECL) {
                        const Decl::Kind k = unit_.decls[s.decl].kind;
                        kind = k == Decl::Kind::PART ? CK_CLASS : k == Decl::Kind::STRUCT ? CK_STRUCT : CK_ENUM;
                    }
                    else if (s.kind == Sym::Kind::ENUM_VALUE) { kind = CK_ENUM_MEMBER; }
                    else if (s.kind == Sym::Kind::BUILTIN || s.kind == Sym::Kind::STUB_TYPE || s.kind == Sym::Kind::ALIAS) { kind = CK_TYPE; }
                    else if (s.kind == Sym::Kind::KEYWORD) { kind = CK_KEYWORD; }
                    else if (s.kind == Sym::Kind::MODULE) { kind = CK_MODULE; }
                    it["kind"] = kind;
                    if (!s.detail.empty()) { it["detail"] = s.detail.cStr(); }
                    items.pushBack(std::move(it));
                }
                return items;
            }

            // ================================================================ 정의로 가기
            yr::Json definition(const yr::Json& params) const {
                Context c;
                if (!context(params, &c)) { return yr::Json(); }
                const String& text = c.doc->text;
                size_t end = c.end;
                while (end < text.size() && identChar(text[end])) { ++end; }
                if (end == c.start) { return yr::Json(); }
                const String name(text.data() + c.start, end - c.start);
                Array<Sym> local, globals;
                positional(c.file, c.line, c.column, &local);
                global(c.file, false, &globals);
                Array<Sym> members;
                const Sym* hit = nullptr;
                if (c.start > 0 && text[c.start - 1] == '.') {
                    Array<Seg> segs;
                    TyRef t;
                    if (readChain(text, c.start - 1, &segs) && chainType(segs, local, globals, &t)) { membersOf(t, &members); }
                    for (const Sym& m : members) {
                        if (m.name == name.view()) { hit = &m; }
                    }
                }
                else if (c.start > 1 && text[c.start - 1] == ':' && text[c.start - 2] == ':') {
                    size_t q = c.start - 2;
                    while (q > 0 && (identChar(text[q - 1]) || text[q - 1] == ':')) { --q; }
                    const String qual(text.data() + q, c.start - 2 - q);
                    for (uint32_t d = 0; d < unit_.decls.size(); ++d) {
                        if (unit_.decls[d].kind == Decl::Kind::ENUM && unit_.decls[d].name == qual.view()) { declMembers(d, &members); }
                    }
                    for (const Sym& m : members) {
                        if (m.name == name.view()) { hit = &m; }
                    }
                    if (!hit) { lookup((qual + "::" + name.view()).view(), local, globals, &hit); }
                    if (!hit) {
                        TyRef owner;
                        owner.kind = TyRef::Kind::CPP;
                        owner.cpp = qual.clone();
                        membersOf(owner, &members);
                        for (const Sym& m : members) {
                            if (m.name == name.view()) { hit = &m; }
                        }
                    }
                }
                else {
                    // 맨 앞 마디는 그 이름만(yr::quat 의 yr 처럼 이름공간이면 갈 자리 없음, MyEnum::A 의 MyEnum 은 그 선언)
                    lookup(name.view(), local, globals, &hit);
                }
                if (!hit || hit->path.empty() || hit->line == 0) { return yr::Json(); }
                yr::Json loc = yr::Json::object();
                loc["uri"] = pathToUri(hit->path.view()).cStr();
                loc["range"] = rangeJson(hit->line - 1, hit->column > 0 ? hit->column - 1 : 0, hit->line - 1, hit->column > 0 ? hit->column - 1 : 0);
                return loc;
            }

            // ================================================================ 의미 토큰
            yr::Json semanticTokens(const yr::Json& params) const {
                yr::Json data = yr::Json::array();
                yr::Json result = yr::Json::object();
                const Doc* doc = nullptr;
                const yr::Json& td = params["textDocument"];
                for (const Doc& d : docs_) {
                    if (td["uri"].isString() && d.uri == StringView(td["uri"].asString())) { doc = &d; }
                }
                if (!doc) {
                    result["data"] = std::move(data);
                    return result;
                }
                const uint32_t file = fileOf(doc->key);
                Array<Sym> globals;
                global(file, false, &globals);
                const Array<Token>& toks = doc->tokens;
                auto punct = [&](size_t i, const char* p) { return i < toks.size() && toks[i].kind == Token::Kind::PUNCT && toks[i].text == StringView(p); };
                uint32_t prevLine = 0, prevStart = 0;
                for (size_t i = 0; i < toks.size(); ++i) {
                    const Token& t = toks[i];
                    if (t.kind != Token::Kind::IDENT) { continue; }
                    bool keyword = false;
                    for (const char* k : KEYWORDS) { keyword = keyword || t.text == StringView(k); }
                    if (keyword) { continue; }
                    uint32_t type = TT_NONE;
                    if (i > 0 && punct(i - 1, ".")) { type = punct(i + 1, "(") || punct(i + 1, "<") ? TT_METHOD : TT_PROPERTY; }
                    else if (i > 0 && punct(i - 1, "::")) {
                        // 앞 마디들을 이은 한정 이름
                        size_t q = i - 1;
                        String qual;
                        while (q > 0 && toks[q - 1].kind == Token::Kind::IDENT) {
                            qual = toks[q - 1].text + (qual.empty() ? String() : "::" + qual);
                            if (q < 2 || !punct(q - 2, "::")) { break; }
                            q -= 2;
                        }
                        bool isEnum = false;
                        for (const Decl& d : unit_.decls) { isEnum = isEnum || (d.kind == Decl::Kind::ENUM && d.name == qual.view()); }
                        const Sym* hit = nullptr;
                        Array<Sym> none;
                        if (isEnum) { type = TT_ENUM_MEMBER; }
                        else if (lookup((qual + "::" + t.text.view()).view(), none, globals, &hit)) { type = hit->kind == Sym::Kind::STUB_FUNCTION ? TT_FUNCTION : TT_TYPE; }
                        else if (punct(i + 1, "::")) { type = TT_NAMESPACE; }
                        else {
                            // C++ 타입의 정적 메서드(yr::quat::rotation)
                            TyRef owner;
                            owner.kind = TyRef::Kind::CPP;
                            owner.cpp = std::move(qual);
                            Array<Sym> members;
                            membersOf(owner, &members);
                            for (const Sym& m : members) {
                                if (m.name == t.text.view()) { type = TT_METHOD; }
                            }
                        }
                    }
                    else if (punct(i + 1, "::")) {
                        bool isEnum = false;
                        for (const Decl& d : unit_.decls) { isEnum = isEnum || (d.kind == Decl::Kind::ENUM && d.name == t.text.view()); }
                        const Sym* hit = nullptr;
                        Array<Sym> none;
                        type = isEnum ? TT_ENUM : lookup(t.text.view(), none, globals, &hit) && hit->kind == Sym::Kind::STUB_TYPE ? TT_TYPE : TT_NAMESPACE;
                    }
                    else {
                        Array<Sym> local;
                        positional(file, t.pos.line, t.pos.column, &local);
                        const Sym* hit = nullptr;
                        if (lookup(t.text.view(), local, globals, &hit)) {
                            switch (hit->kind) {
                            case Sym::Kind::LOCAL: type = TT_VARIABLE; break;
                            case Sym::Kind::PARAM: type = TT_PARAMETER; break;
                            case Sym::Kind::CAPTURE: type = TT_VARIABLE; break;
                            case Sym::Kind::FIELD: type = TT_PROPERTY; break;
                            case Sym::Kind::METHOD: type = TT_METHOD; break;
                            case Sym::Kind::FUNCTION: type = TT_FUNCTION; break;
                            case Sym::Kind::DECL: {
                                const Decl::Kind k = unit_.decls[hit->decl].kind;
                                type = k == Decl::Kind::PART ? TT_CLASS : k == Decl::Kind::STRUCT ? TT_STRUCT : TT_ENUM;
                                break;
                            }
                            case Sym::Kind::ALIAS: type = TT_TYPE; break;
                            case Sym::Kind::ENUM_VALUE: type = TT_ENUM_MEMBER; break;
                            case Sym::Kind::BUILTIN: type = TT_TYPE; break;
                            case Sym::Kind::STUB_TYPE: type = TT_TYPE; break;
                            case Sym::Kind::STUB_FUNCTION: type = TT_FUNCTION; break;
                            case Sym::Kind::KEYWORD: type = TT_NONE; break;
                            case Sym::Kind::MODULE: type = TT_NAMESPACE; break;
                            }
                        }
                        else if (t.text == StringView("clone")) { type = TT_FUNCTION; }
                    }
                    if (type == TT_NONE) { continue; }
                    const uint32_t line = t.pos.line - 1, start = t.pos.column - 1;
                    data.pushBack(yr::Json(line - prevLine));
                    data.pushBack(yr::Json(line == prevLine ? start - prevStart : start));
                    data.pushBack(yr::Json(uint32_t(t.text.size())));
                    data.pushBack(yr::Json(type));
                    data.pushBack(yr::Json(0));
                    prevLine = line;
                    prevStart = start;
                }
                result["data"] = std::move(data);
                return result;
            }

            String stubDir_, engineSrc_;
            String project_;
            Array<Doc> docs_;
            Unit unit_;
            Array<Diag> diags_;
            Array<String> projectErrors_;
            /// unit_.files 번호마다 열쇠.
            Array<String> fileKeys_;
            Array<String> published_;
            String clang_;
            bool clangTried_ = false, warnedEngine_ = false, shutdown_ = false;
        };
    }

    int runLsp(int argc, char** argv) {
        String stubDir, engineSrc = YRSC_ENGINE_SRC;
        for (int i = 2; i < argc; ++i) {
            const StringView s = argv[i];
            if (i + 1 >= argc) {
                std::fprintf(stderr, "yr_scripting --lsp: %s 뒤에 값이 없습니다\n", argv[i]);
                return 2;
            }
            if (s == "--stub-dir") { stubDir = argv[++i]; }
            else if (s == "--engine-src") { engineSrc = argv[++i]; }
            else {
                std::fprintf(stderr, "yr_scripting --lsp: 모르는 옵션 %s\n", argv[i]);
                return 2;
            }
        }
        LspServer server(std::move(stubDir), std::move(engineSrc));
        return server.run();
    }
}
