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
                if (!frames_.empty() && frames_.back().key == StringView("isBitfield") && val) { frames_.back().bitfield = true; }
                if (!frames_.empty() && frames_.back().key == StringView("explicitlyDeleted") && val) { frames_.back().deleted = true; }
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
                else if (f.isDecl && f.key == StringView("storageClass")) { f.storage = String(v); }
                else if (f.isDecl && f.key == StringView("id")) { f.id = String(v); }
                else if (f.role == StringView("decl") && f.key == StringView("id")) { f.declId = String(v); }
                else if (f.role == StringView("decl") && f.key == StringView("kind")) { f.declKind = String(v); }
                else if (f.key == StringView("qualType") && f.role == StringView("type") && frames_.size() >= 2) {
                    Frame& parent = frames_[frames_.size() - 2];
                    if (parent.isDecl && parent.qualType.empty()) { parent.qualType = String(v); }
                }
                else if (f.key == StringView("desugaredQualType") && f.role == StringView("type") && frames_.size() >= 2) {
                    Frame& parent = frames_[frames_.size() - 2];
                    if (parent.isDecl && parent.desugared.empty()) { parent.desugared = String(v); }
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
                if (!frames_.empty() && frames_.back().isDecl && StringView(val.data(), val.size()) == StringView("defaultArg")) { frames_.back().hasDefault = true; }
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
                if (!f.isDecl && f.role == StringView("decl") && f.declKind == StringView("ClassTemplateSpecializationDecl")) {
                    // 인스턴스 별칭(YRS_I<k>)의 타입이 가리키는 특수화(그 안 멤버의 owner 를 나중에 이름으로 바꿈)
                    for (size_t i = frames_.size(); i-- > 0;) {
                        if (frames_[i].isDecl && frames_[i].kind == StringView("TypeAliasDecl")) {
                            if (frames_[i].name.view().startsWith("YRS_I") && frames_[i].specId.empty()) { frames_[i].specId = f.declId.clone(); }
                            break;
                        }
                    }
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
                /// FieldDecl 비트 칸 / YR_SCRIPT_OUTSIDE(안쪽 AnnotateAttr 가 닫힐 때 표시).
                bool bitfield = false, outside = false;
                /// = delete 한 함수(부를 수 없음 — 남기지 않음).
                bool deleted = false;
                /// 템플릿 인자 선언에 기본값이 있음 / 템플릿에 기본값 없는 인자가 있음.
                bool hasDefault = false, paramNoDefault = false;
                uint32_t line = 0;
                String kind, name, access, tag, file, qualType, storage;
                /// 선언 id·desugaredQualType(별칭)·"decl" 참조 객체의 id·kind·인스턴스 별칭이 가리키는 특수화 id.
                String id, desugared, declId, declKind, specId;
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
                if (kind == "TemplateTypeParmDecl" || kind == "NonTypeTemplateParmDecl" || kind == "TemplateTemplateParmDecl") {
                    // 기본값 없는 템플릿 인자: 바로 위 템플릿 선언에 표시(인자가 모두 기본값인 메서드 템플릿만 name<> 로 받음)
                    if (!f.hasDefault) {
                        for (size_t i = frames_.size(); i-- > 0;) {
                            if (frames_[i].isDecl) {
                                frames_[i].paramNoDefault = true;
                                break;
                            }
                        }
                    }
                    return;
                }
                if (kind == "AnnotateAttr") {
                    // YR_SCRIPT_OUTSIDE(엔진 꼬리표는 이것 하나라 글은 보지 않음): 바로 위 선언에
                    for (size_t i = frames_.size(); i-- > 0;) {
                        if (frames_[i].isDecl) {
                            frames_[i].outside = true;
                            break;
                        }
                    }
                    return;
                }
                if (kind == "TypeAliasDecl" && f.name.view().startsWith("YRS_I")) {
                    // 생성기가 덧붙인 인스턴스 별칭(번역 단위 안 — 대상 헤더 밖)
                    Instance in;
                    in.index = uint32_t(std::strtoul(f.name.cStr() + 5, nullptr, 10));
                    in.specId = f.specId.clone();
                    in.spelling = f.desugared.empty() ? f.qualType.clone() : f.desugared.clone();
                    instances_.pushBack(std::move(in));
                    return;
                }
                const bool type = kind == "CXXRecordDecl" || kind == "ClassTemplateDecl" || kind == "EnumDecl" || kind == "TypeAliasDecl" ||
                                  kind == "TypedefDecl" || kind == "TypeAliasTemplateDecl";
                const bool function = kind == "FunctionDecl" || kind == "FunctionTemplateDecl";
                const bool method = kind == "CXXMethodDecl";
                const bool field = kind == "FieldDecl";
                if (!type && !function && !method && !field) { return; }
                if (field && f.bitfield) { return; }
                if ((function || method) && f.deleted) { return; }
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
                // 인자가 모두 기본값인 메서드 템플릿(template<class Gate = void> void f(…)): 템플릿 선언을 건너 보통 메서드처럼(name<> 로 부름)
                bool defaulted = false;
                if (method && decls.size() >= 2 && decls[decls.size() - 1]->kind == StringView("FunctionTemplateDecl")) {
                    if (decls[decls.size() - 1]->paramNoDefault) { return; }
                    decls.popBack();
                    defaulted = true;
                }
                for (size_t i = 0; i < decls.size(); ++i) {
                    const Frame& a = *decls[i];
                    if (a.kind == StringView("NamespaceDecl")) {
                        if (a.name.empty() || a.name == StringView("detail") || a.name[0] == '_') { return; }
                        scope += a.name.view();
                        scope += "::";
                        continue;
                    }
                    const bool spec = a.kind == StringView("ClassTemplateSpecializationDecl");
                    if ((method || field || (spec && kind == "TypeAliasDecl")) && i + 1 == decls.size() && (a.kind == StringView("CXXRecordDecl") || spec)) {
                        owner = &a;
                        continue;
                    }
                    // 특수화(인스턴스)는 바깥 ClassTemplateDecl 안에 있음
                    if (a.kind == StringView("ClassTemplateDecl") && i + 2 == decls.size() && decls[i + 1]->kind == StringView("ClassTemplateSpecializationDecl")) {
                        continue;
                    }
                    return;   // 함수 안·record 안(메서드 밖)·템플릿 안은 남기지 않음
                }
                if (owner) {
                    if (owner->implicit || owner->name.empty()) { return; }
                    const StringView access = !f.access.empty() ? f.access.view()
                                            : !owner->current.empty() ? owner->current.view()
                                            : owner->tag == StringView("class") ? StringView("private") : StringView("public");
                    if (access != "public") { return; }
                    // 특수화 멤버의 owner 는 "#<id>" — makeStub 이 인스턴스 이름으로 바꾸거나 버림
                    const String ownerName = owner->kind == StringView("ClassTemplateSpecializationDecl") ? String("#") + owner->id.view() : scope + owner->name.view();
                    if (!method && !field) {
                        // 특수화 안 멤버 별칭(using Vec = …): 대상은 풀린 타입
                        StubType t;
                        t.name = ownerName + "::" + f.name.view();
                        t.kind = "alias";
                        t.complete = true;
                        t.target = f.desugared.empty() ? f.qualType.clone() : f.desugared.clone();
                        t.header = spellings_[size_t(target)].clone();
                        t.file = slashed(f.file);
                        t.line = f.line;
                        out_->types.pushBack(std::move(t));
                        return;
                    }
                    if (field) {
                        StubField fd;
                        fd.owner = ownerName.clone();
                        fd.name = f.name.clone();
                        fd.type = f.qualType.clone();
                        fd.file = slashed(f.file);
                        fd.line = f.line;
                        out_->fields.pushBack(std::move(fd));
                        return;
                    }
                    StubFunction fn;
                    fn.owner = ownerName.clone();
                    fn.name = f.name.clone();
                    fn.type = f.qualType.clone();
                    fn.file = slashed(f.file);
                    fn.line = f.line;
                    fn.isStatic = f.storage == StringView("static");
                    fn.outside = f.outside || owner->outside;
                    fn.defaultedTemplate = defaulted;
                    out_->functions.pushBack(std::move(fn));
                    return;
                }
                const String full = scope + f.name.view();
                if (function) {
                    StubFunction fn;
                    fn.name = full.clone();
                    fn.type = f.qualType.clone();
                    fn.header = spellings_[size_t(target)].clone();
                    fn.file = slashed(f.file);
                    fn.line = f.line;
                    fn.outside = f.outside;
                    out_->functions.pushBack(std::move(fn));
                    return;
                }
                for (StubType& t : out_->types) {
                    if (t.name == full.view()) {
                        // 앞선 선언과 정의가 둘 다 나옴 — 자리는 정의 쪽
                        if (f.complete) {
                            t.file = slashed(f.file);
                            t.line = f.line;
                            t.complete = true;
                        }
                        t.outside = t.outside || f.outside;
                        return;
                    }
                }
                StubType t;
                t.name = full.clone();
                t.header = spellings_[size_t(target)].clone();
                t.file = slashed(f.file);
                t.line = f.line;
                t.isTemplate = kind == "ClassTemplateDecl" || kind == "TypeAliasTemplateDecl";
                // enum·별칭은 늘 완전(별칭의 대상은 따로), record 는 정의가 보일 때
                t.complete = f.complete || kind == "EnumDecl" || kind == "TypeAliasDecl" || kind == "TypedefDecl";
                t.outside = f.outside;
                if (kind == "TypeAliasDecl" || kind == "TypedefDecl") { t.target = f.qualType.clone(); }
                if (kind == "EnumDecl") { t.kind = "enum"; }
                else if (kind == "TypeAliasDecl" || kind == "TypedefDecl" || kind == "TypeAliasTemplateDecl") { t.kind = "alias"; }
                else if (f.tag == StringView("union")) { t.kind = "union"; }
                else if (f.tag == StringView("struct")) { t.kind = "struct"; }
                else { t.kind = "class"; }
                out_->types.pushBack(std::move(t));
            }

        public:
            /// 인스턴스 별칭 YRS_I<index> 가 가리킨 특수화.
            struct Instance {
                uint32_t index = 0;
                String specId;
                /// 풀린 C++ 이름("yr::Transform<3, yr::Affine::AFFINE>").
                String spelling;
            };
            const Array<Instance>& instances() const { return instances_; }

        private:
            const Array<String>& targets_;
            const Array<String>& spellings_;
            Stub* out_;
            Array<Instance> instances_;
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
            text += a.extraSource.view();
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
        Array<AstReader::Instance> instances;
        {
            std::ifstream in(fs::u8path(ast.cStr()), std::ios::binary);
            AstReader reader(targets, spellings, &stub);
            parsed = in && nlohmann::json::sax_parse(in, &reader);
            for (const AstReader::Instance& i : reader.instances()) {
                AstReader::Instance c;
                c.index = i.index;
                c.specId = i.specId.clone();
                c.spelling = i.spelling.clone();
                instances.pushBack(std::move(c));
            }
        }
        // 특수화 멤버("#<id>…")를 인스턴스 이름(a.instances[k])으로, 짝이 없는 특수화(헤더가 스스로 쓴 것)는 버림
        {
            auto rename = [&](String* name) -> bool {
                if (name->empty() || (*name)[0] != '#') { return true; }
                const size_t sep = name->view().find(StringView("::"));
                const StringView id = name->view().substr(1, (sep == StringView::NPOS ? name->size() : sep) - 1);
                for (const AstReader::Instance& i : instances) {
                    if (i.specId == id && i.index < a.instances.size()) {
                        *name = a.instances[i.index] + (sep == StringView::NPOS ? StringView() : name->view().substr(sep));
                        return true;
                    }
                }
                return false;
            };
            Array<StubType> types;
            for (StubType& t : stub.types) {
                if (rename(&t.name)) { types.pushBack(std::move(t)); }
            }
            for (const AstReader::Instance& i : instances) {
                if (i.index >= a.instances.size() || i.specId.empty()) { continue; }
                StubType t;
                t.name = a.instances[i.index].clone();
                t.kind = "class";
                t.complete = true;
                t.target = i.spelling.clone();   // 인스턴스: 풀린 C++ 이름(생성기는 이름 그대로 씀 — 적어 둠)
                types.pushBack(std::move(t));
            }
            stub.types = std::move(types);
            Array<StubFunction> functions;
            for (StubFunction& f : stub.functions) {
                if (rename(&f.owner)) { functions.pushBack(std::move(f)); }
            }
            stub.functions = std::move(functions);
            Array<StubField> fields;
            for (StubField& f : stub.fields) {
                if (rename(&f.owner)) { fields.pushBack(std::move(f)); }
            }
            stub.fields = std::move(fields);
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
            if (t.complete) { o["complete"] = true; }
            if (t.outside) { o["outside"] = true; }
            if (!t.target.empty()) { o["target"] = t.target.cStr(); }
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
            if (!f.header.empty()) { o["header"] = f.header.cStr(); }
            if (f.isStatic) { o["static"] = true; }
            if (f.defaultedTemplate) { o["defaulted"] = true; }
            if (f.outside) { o["outside"] = true; }
            functions.pushBack(std::move(o));
        }
        j["functions"] = std::move(functions);
        yr::Json fields = yr::Json::array();
        for (const StubField& f : stub.fields) {
            yr::Json o = yr::Json::object();
            o["owner"] = f.owner.cStr();
            o["name"] = f.name.cStr();
            o["type"] = f.type.cStr();
            o["file"] = f.file.cStr();
            o["line"] = int64_t(f.line);
            fields.pushBack(std::move(o));
        }
        j["fields"] = std::move(fields);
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
            t.complete = o["complete"].isBool() && o["complete"].asBool();
            t.outside = o["outside"].isBool() && o["outside"].asBool();
            t.target = o["target"].isString() ? String(o["target"].asString()) : String();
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
            f.header = o["header"].isString() ? String(o["header"].asString()) : String();
            f.line = o["line"].isInteger() ? uint32_t(o["line"].asInt64()) : 0;
            f.isStatic = o["static"].isBool() && o["static"].asBool();
            f.defaultedTemplate = o["defaulted"].isBool() && o["defaulted"].asBool();
            f.outside = o["outside"].isBool() && o["outside"].asBool();
            out->functions.pushBack(std::move(f));
        }
        const yr::Json& fields = j["fields"];
        for (size_t i = 0; fields.isArray() && i < fields.size(); ++i) {
            const yr::Json& o = fields.at(i);
            StubField f;
            f.owner = o["owner"].isString() ? String(o["owner"].asString()) : String();
            f.name = o["name"].isString() ? String(o["name"].asString()) : String();
            f.type = o["type"].isString() ? String(o["type"].asString()) : String();
            f.file = o["file"].isString() ? String(o["file"].asString()) : String();
            f.line = o["line"].isInteger() ? uint32_t(o["line"].asInt64()) : 0;
            out->fields.pushBack(std::move(f));
        }
        return true;
    }
}
