#include "yr_scripting_stub.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "nlohmann_json/json.hpp"
#include "yr_json.h"

namespace yrs {

    namespace {

        namespace fs = std::filesystem;

        /// 경로 견주기 꼴(소문자·'/'·lexically_normal) — clang 이 섞어 쓰는 '\\'·'/' 와 대소문자를 맞춤.
        String pathKey(StringView p) {
            const std::string norm = fs::u8path(std::string(p.data(), p.size())).lexically_normal().u8string();
            String s(norm.data(), norm.size());
            for (char& c : s) {
                if (c == '\\') { c = '/'; }
                else if (c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); }
            }
            return s;
        }

        /// clang -ast-dump=json 을 흘려 읽는 SAX. 객체마다 틀(frame)을 쌓고, 선언 틀이 닫힐 때 남길지 정합니다.
        /// clang 은 앞 자리와 파일·줄이 같으면 "file"·"line" 을 생략하므로, 문서 차례대로 마지막 파일·줄(includedFrom 은 빼고)을 따라갑니다.
        class AstReader final : public nlohmann::json_sax<nlohmann::json> {
        public:
            AstReader(const Array<String>& targets, const Array<String>& spellings, Stub* out) : targets_(targets), spellings_(spellings), out_(out) {}

            bool null() override { return true; }
            bool boolean(bool val) override {
                if (!frames_.empty() && frames_.back().key == StringView("isImplicit") && val) { frames_.back().implicit = true; }
                if (!frames_.empty() && frames_.back().key == StringView("completeDefinition") && val) { frames_.back().complete = true; }
                return true;
            }
            bool number_integer(number_integer_t val) override {
                lineValue(int64_t(val));
                return true;
            }
            bool number_unsigned(number_unsigned_t val) override {
                lineValue(int64_t(val));
                return true;
            }
            bool number_float(number_float_t, const string_t&) override { return true; }
            bool binary(binary_t&) override { return true; }
            bool string(string_t& val) override {
                if (frames_.empty()) { return true; }
                Frame& f = frames_.back();
                const StringView v(val.data(), val.size());
                if (f.key == StringView("file") && f.role != StringView("includedFrom")) { file_ = String(v); }
                else if (f.isDecl && f.key == StringView("kind")) { f.kind = String(v); }
                else if (f.isDecl && f.key == StringView("name")) { f.name = String(v); }
                else if (f.isDecl && f.key == StringView("access")) { f.access = String(v); }
                else if (f.isDecl && f.key == StringView("tagUsed")) { f.tag = String(v); }
                else if (f.key == StringView("qualType") && f.role == StringView("type") && frames_.size() >= 2) {
                    Frame& parent = frames_[frames_.size() - 2];
                    if (parent.isDecl && parent.qualType.empty()) { parent.qualType = String(v); }
                }
                return true;
            }
            bool start_object(std::size_t) override {
                Frame f;
                if (frames_.empty()) { f.role = "inner"; }
                else { f.role = frames_.back().isArray ? frames_.back().role.clone() : frames_.back().key.clone(); }
                f.isDecl = f.role == StringView("inner");
                frames_.pushBack(std::move(f));
                return true;
            }
            bool key(string_t& val) override {
                if (!frames_.empty()) { frames_.back().key = String(val.data(), val.size()); }
                return true;
            }
            bool end_object() override {
                Frame f = std::move(frames_.back());
                frames_.popBack();
                if (!f.isDecl && f.role == StringView("loc") && !frames_.empty() && frames_.back().isDecl) {
                    // 선언 자리: loc 안 마지막 파일(매크로면 expansionLoc 이 뒤)
                    frames_.back().file = file_.clone();
                    frames_.back().line = line_;
                    frames_.back().hasLoc = true;
                }
                if (f.isDecl) {
                    // 템플릿 정의: 안쪽 record 의 completeDefinition 을 바깥 ClassTemplateDecl 로(frames_ 끝은 "inner" 배열)
                    if (f.complete && frames_.size() >= 2 && frames_.back().isArray && frames_[frames_.size() - 2].kind == StringView("ClassTemplateDecl")) {
                        frames_[frames_.size() - 2].complete = true;
                    }
                    finish(f);
                }
                return true;
            }
            bool start_array(std::size_t) override {
                Frame f;
                f.isArray = true;
                if (!frames_.empty()) { f.role = frames_.back().key.clone(); }
                frames_.pushBack(std::move(f));
                return true;
            }
            bool end_array() override {
                frames_.popBack();
                return true;
            }
            bool parse_error(std::size_t position, const std::string&, const nlohmann::detail::exception& ex) override {
                std::fprintf(stderr, "yr_scripting --stub: clang 출력 JSON 오류(%zu): %s\n", position, ex.what());
                return false;
            }

        private:
            /// "line"(includedFrom 밖) 을 문서 차례로 따라감.
            void lineValue(int64_t val) {
                if (!frames_.empty() && frames_.back().key == StringView("line") && frames_.back().role != StringView("includedFrom") && val > 0) { line_ = uint32_t(val); }
            }

            /// '..' 을 푼 '/' 경로(정의로 가기).
            static String slashed(const String& path) {
                if (path.empty()) { return String(); }
                const std::string norm = fs::u8path(path.cStr()).lexically_normal().u8string();
                String out;
                for (char c : norm) { out += c == '\\' ? '/' : c; }
                return out;
            }

            struct Frame {
                String role, key;
                bool isDecl = false, isArray = false, implicit = false, hasLoc = false, complete = false;
                uint32_t line = 0;
                String kind, name, access, tag, file, qualType;
                /// record 안에서 지금까지의 접근(AccessSpecDecl 가 바꿈 — 비면 tag 기본: class 는 private, 그 밖은 public).
                String current;
            };

            /// 대상 헤더 번호(아니면 -1).
            int32_t targetOf(const String& file) const {
                const String k = pathKey(file.view());
                for (size_t i = 0; i < targets_.size(); ++i) {
                    if (targets_[i] == k.view()) { return int32_t(i); }
                }
                return -1;
            }

            /// 닫힌 선언 f(그 위 틀들은 frames_ 에 그대로)를 남길지.
            void finish(const Frame& f) {
                const StringView kind = f.kind.view();
                if (kind == "AccessSpecDecl") {
                    // 바로 위 record 의 접근을 바꿈(멤버 노드에는 access 가 없음)
                    for (size_t i = frames_.size(); i-- > 0;) {
                        if (frames_[i].isDecl) {
                            frames_[i].current = f.access.clone();
                            break;
                        }
                    }
                    return;
                }
                const bool type = kind == "CXXRecordDecl" || kind == "ClassTemplateDecl" || kind == "EnumDecl" || kind == "TypeAliasDecl" ||
                                  kind == "TypedefDecl" || kind == "TypeAliasTemplateDecl";
                const bool function = kind == "FunctionDecl" || kind == "FunctionTemplateDecl";
                const bool method = kind == "CXXMethodDecl";
                if (!type && !function && !method) { return; }
                if (f.implicit || f.name.empty() || f.name[0] == '_' || !f.hasLoc) { return; }
                const int32_t target = targetOf(f.file);
                if (target < 0) { return; }
                // 위 선언들(바깥 → 안): namespace 만 허용, 메서드는 맨 안쪽 하나가 record
                String scope;
                const Frame* owner = nullptr;
                Array<const Frame*> decls;
                for (const Frame& a : frames_) {
                    if (a.isDecl && a.kind != StringView("TranslationUnitDecl") && a.kind != StringView("LinkageSpecDecl")) { decls.pushBack(&a); }
                }
                for (size_t i = 0; i < decls.size(); ++i) {
                    const Frame& a = *decls[i];
                    if (a.kind == StringView("NamespaceDecl")) {
                        if (a.name.empty() || a.name == StringView("detail") || a.name[0] == '_') { return; }
                        scope += a.name.view();
                        scope += "::";
                        continue;
                    }
                    if (method && i + 1 == decls.size() && a.kind == StringView("CXXRecordDecl")) {
                        owner = &a;
                        continue;
                    }
                    return;   // 함수 안·record 안(메서드 밖)·템플릿 안은 남기지 않음
                }
                if (method) {
                    if (!owner || owner->implicit || owner->name.empty()) { return; }
                    const StringView access = !f.access.empty() ? f.access.view()
                                            : !owner->current.empty() ? owner->current.view()
                                            : owner->tag == StringView("class") ? StringView("private") : StringView("public");
                    if (access != "public") { return; }
                    StubFunction fn;
                    fn.owner = scope + owner->name.view();
                    fn.name = f.name.clone();
                    fn.type = f.qualType.clone();
                    fn.file = slashed(f.file);
                    fn.line = f.line;
                    out_->functions.pushBack(std::move(fn));
                    return;
                }
                const String full = scope + f.name.view();
                if (function) {
                    StubFunction fn;
                    fn.name = full.clone();
                    fn.type = f.qualType.clone();
                    fn.file = slashed(f.file);
                    fn.line = f.line;
                    out_->functions.pushBack(std::move(fn));
                    return;
                }
                for (StubType& t : out_->types) {
                    if (t.name == full.view()) {
                        // 앞선 선언과 정의가 둘 다 나옴 — 자리는 정의 쪽
                        if (f.complete) {
                            t.file = slashed(f.file);
                            t.line = f.line;
                        }
                        return;
                    }
                }
                StubType t;
                t.name = full.clone();
                t.header = spellings_[size_t(target)].clone();
                t.file = slashed(f.file);
                t.line = f.line;
                t.isTemplate = kind == "ClassTemplateDecl" || kind == "TypeAliasTemplateDecl";
                if (kind == "EnumDecl") { t.kind = "enum"; }
                else if (kind == "TypeAliasDecl" || kind == "TypedefDecl" || kind == "TypeAliasTemplateDecl") { t.kind = "alias"; }
                else if (f.tag == StringView("union")) { t.kind = "union"; }
                else if (f.tag == StringView("struct")) { t.kind = "struct"; }
                else { t.kind = "class"; }
                out_->types.pushBack(std::move(t));
            }

            const Array<String>& targets_;
            const Array<String>& spellings_;
            Stub* out_;
            Array<Frame> frames_;
            String file_;
            uint32_t line_ = 0;
        };

        /// cmd.exe 로 넘길 따옴표 글.
        String quoted(StringView s) { return String("\"") + s + "\""; }
    }

    bool makeStub(const StubArgs& a) {
        std::error_code ec;
        const fs::path out = fs::u8path(a.out.cStr());
        fs::create_directories(out.parent_path(), ec);
        // 번역 단위: 대상 헤더를 차례대로 넣음(자리는 산출 옆 — depfile 에 남아도 늘 있음)
        const fs::path tu = fs::u8path((a.out + ".tu.cpp").cStr());
        Array<String> targets, spellings;
        const String rootKey = a.spellRoot.empty() ? String() : pathKey(a.spellRoot.view()) + "/";
        {
            String text;
            for (const String& h : a.headers) {
                const std::string abs = fs::absolute(fs::u8path(h.cStr()), ec).lexically_normal().u8string();
                String slashed;
                for (char c : abs) { slashed += c == '\\' ? '/' : c; }
                text += "#include \"";
                text += slashed.view();
                text += "\"\n";
                const String key = pathKey(StringView(abs.data(), abs.size()));
                // 넣는 꼴: --spell-root 아래면 그 기준 상대 경로(대소문자는 원래 글 그대로), 아니면 '/' 절대 경로
                if (!rootKey.empty() && key.view().startsWith(rootKey.view())) { spellings.pushBack(String(slashed.view().substr(rootKey.size()))); }
                else { spellings.pushBack(std::move(slashed)); }
                targets.pushBack(key.clone());
            }
            std::ofstream f(tu, std::ios::binary | std::ios::trunc);
            f.write(text.data(), std::streamsize(text.size()));
            if (!f) {
                std::fprintf(stderr, "yr_scripting --stub: 쓸 수 없습니다: %s\n", tu.u8string().c_str());
                return false;
            }
        }
        const String ast = a.out + ".ast.json";
        String cmd = quoted(a.clang.view()) + " /nologo /std:c++17 /TP /EHs-c- /D_HAS_EXCEPTIONS=0 -fsyntax-only -Wno-everything -Xclang -ast-dump=json";
        for (const String& i : a.includes) { cmd += (" /I" + quoted(i.view())).view(); }
        for (const String& d : a.defines) { cmd += (" /D" + quoted(d.view())).view(); }
        if (!a.depfile.empty()) {
            cmd += (" /clang:-MD " + quoted((String("/clang:-MF") + a.depfile.view()).view()) + " " + quoted((String("/clang:-MT") + a.out.view()).view())).view();
        }
        cmd += (" " + quoted(StringView(tu.u8string().c_str())) + " > " + quoted(ast.view())).view();
        std::fflush(stdout);
        const int code = std::system(("\"" + cmd + "\"").cStr());   // cmd.exe 는 바깥 따옴표 한 겹을 벗김
        if (code != 0) {
            std::fprintf(stderr, "yr_scripting --stub: clang 실패(%d): %s\n", code, a.name.cStr());
            fs::remove(fs::u8path(ast.cStr()), ec);
            return false;
        }
        Stub stub;
        stub.name = a.name.clone();
        bool parsed = false;
        {
            std::ifstream in(fs::u8path(ast.cStr()), std::ios::binary);
            AstReader reader(targets, spellings, &stub);
            parsed = in && nlohmann::json::sax_parse(in, &reader);
        }
        fs::remove(fs::u8path(ast.cStr()), ec);
        if (!parsed) {
            std::fprintf(stderr, "yr_scripting --stub: clang 출력을 읽지 못했습니다: %s\n", a.name.cStr());
            return false;
        }
        yr::Json j = yr::Json::object();
        j["yrstub"] = 1;
        j["name"] = stub.name.cStr();
        yr::Json types = yr::Json::array();
        for (const StubType& t : stub.types) {
            yr::Json o = yr::Json::object();
            o["name"] = t.name.cStr();
            o["kind"] = t.kind.cStr();
            o["template"] = t.isTemplate;
            o["header"] = t.header.cStr();
            o["file"] = t.file.cStr();
            o["line"] = int64_t(t.line);
            types.pushBack(std::move(o));
        }
        j["types"] = std::move(types);
        yr::Json functions = yr::Json::array();
        for (const StubFunction& f : stub.functions) {
            yr::Json o = yr::Json::object();
            o["owner"] = f.owner.cStr();
            o["name"] = f.name.cStr();
            o["type"] = f.type.cStr();
            o["file"] = f.file.cStr();
            o["line"] = int64_t(f.line);
            functions.pushBack(std::move(o));
        }
        j["functions"] = std::move(functions);
        const String text = j.dump(1) + "\n";
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        o.write(text.data(), std::streamsize(text.size()));
        if (!o) {
            std::fprintf(stderr, "yr_scripting --stub: 쓸 수 없습니다: %s\n", a.out.cStr());
            return false;
        }
        return true;
    }

    bool readStub(const String& path, Stub* out, String* error) {
        std::ifstream in(fs::u8path(path.cStr()), std::ios::binary);
        if (!in) {
            *error = "읽을 수 없습니다";
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const yr::Json j = yr::Json::parse(text.data(), text.size());
        if (j.isDiscarded() || !j.isObject() || !j["yrstub"].isInteger() || j["yrstub"].asInt64() != 1 || !j["name"].isString() ||
            !j["types"].isArray() || !j["functions"].isArray()) {
            *error = "스텁 꼴이 아닙니다";
            return false;
        }
        out->name = j["name"].asString();
        const yr::Json& types = j["types"];
        for (size_t i = 0; i < types.size(); ++i) {
            const yr::Json& o = types.at(i);
            if (!o["name"].isString() || !o["kind"].isString()) {
                *error = "스텁 타입 꼴이 아닙니다";
                return false;
            }
            StubType t;
            t.name = o["name"].asString();
            t.kind = o["kind"].asString();
            t.isTemplate = o["template"].isBool() && o["template"].asBool();
            t.header = o["header"].isString() ? String(o["header"].asString()) : String();
            t.file = o["file"].isString() ? String(o["file"].asString()) : String();
            t.line = o["line"].isInteger() ? uint32_t(o["line"].asInt64()) : 0;
            out->types.pushBack(std::move(t));
        }
        const yr::Json& functions = j["functions"];
        for (size_t i = 0; i < functions.size(); ++i) {
            const yr::Json& o = functions.at(i);
            StubFunction f;
            f.owner = o["owner"].isString() ? String(o["owner"].asString()) : String();
            f.name = o["name"].isString() ? String(o["name"].asString()) : String();
            f.type = o["type"].isString() ? String(o["type"].asString()) : String();
            f.file = o["file"].isString() ? String(o["file"].asString()) : String();
            f.line = o["line"].isInteger() ? uint32_t(o["line"].asInt64()) : 0;
            out->functions.pushBack(std::move(f));
        }
        return true;
    }
}
