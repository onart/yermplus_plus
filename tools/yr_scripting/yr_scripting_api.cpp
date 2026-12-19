#include "yr_scripting_api.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "yr_json.h"
#include "yr_scripting_project.h"
#include "yr_scripting_stub.h"

namespace yrs {

    namespace {

        namespace fs = std::filesystem;

        String trimmed(StringView s) {
            size_t b = 0, e = s.size();
            while (b < e && s[b] == ' ') { ++b; }
            while (e > b && s[e - 1] == ' ') { --e; }
            return String(s.substr(b, e - b));
        }

        /// 템플릿 인자(<…>) 밖의 마지막 "::" 자리(없으면 NPOS).
        size_t lastScopeSep(StringView s) {
            size_t found = StringView::NPOS;
            int depth = 0;
            for (size_t i = 0; i + 1 < s.size(); ++i) {
                if (s[i] == '<') { ++depth; }
                else if (s[i] == '>') { --depth; }
                else if (depth == 0 && s[i] == ':' && s[i + 1] == ':') {
                    found = i;
                    ++i;
                }
            }
            return found;
        }

        /// 마지막 "::" 앞(namespace·owner). 없으면 빈 글.
        String parentOf(StringView qualified) {
            const size_t sep = lastScopeSep(qualified);
            return sep == StringView::NPOS ? String() : String(qualified.substr(0, sep));
        }

        /// 이름 범위들: "yr::quat" → "yr::quat"·"yr"·"".
        Array<String> scopesOf(StringView qualified) {
            Array<String> out;
            String s(qualified);
            while (!s.empty()) {
                out.pushBack(s.clone());
                s = parentOf(s.view());
            }
            out.pushBack(String());
            return out;
        }

        bool oneOf(StringView s, const char* const* list, size_t n) {
            for (size_t i = 0; i < n; ++i) {
                if (s == StringView(list[i])) { return true; }
            }
            return false;
        }

        /// 스크립트 내장 타입과 같은 C++ 스칼라.
        const char* const SCALARS[] = { "bool", "int", "int32_t", "unsigned int", "uint32_t", "float" };
        /// 별칭 대상으로만 받는 C++ 산술(불투명 값).
        const char* const ARITHMETIC[] = { "int8_t", "uint8_t", "int16_t", "uint16_t", "int64_t", "uint64_t", "size_t", "double", "char", "signed char",
                                           "unsigned char", "short", "unsigned short", "long", "unsigned long", "long long", "unsigned long long" };
        /// 모듈 표에 없어도 아는 엔진 값 타입(스크립트 내장).
        const char* const EXTRA[] = { "yr::String", "yr::StringView", "yr::Entity" };

        struct TypeInfo {
            const StubType* t = nullptr;
            uint32_t module = 0;
            /// 0 모름, 1 보는 중, 2 받음, 3 안 받음.
            uint8_t state = 0;
        };

        /// 받은 인자·반환·칸 한 조각.
        struct Piece {
            bool isConst = false;
            bool ref = false;
            bool pointer = false;
            bool isVoid = false;
            /// C++ 로 다시 쓴 꼴(이름은 :: 부터 온 이름 — 생성 파일 어디서나 보임).
            String spelled;
        };

        /// 아직 없는 템플릿 인스턴스(다음 clang 차례에 넣음).
        struct Want {
            uint32_t module = 0;
            /// 표 이름("yr::Transform3D<>").
            String name;
        };

        class Generator {
        public:
            explicit Generator(const Array<Stub>& stubs) : stubs_(stubs) {
                for (uint32_t m = 0; m < stubs.size(); ++m) {
                    for (const StubType& t : stubs[m].types) {
                        if (findType(t.name.view()) >= 0) { continue; }
                        TypeInfo i;
                        i.t = &t;
                        i.module = m;
                        types_.pushBack(i);
                    }
                }
            }

            int32_t findType(StringView name) const {
                for (size_t i = 0; i < types_.size(); ++i) {
                    if (types_[i].t->name == name) { return int32_t(i); }
                }
                return -1;
            }

            /// 이름 token 을 범위들에서 풀어 온 이름(못 풀면 빈 글). 템플릿 id 는 이름 부분만 풀고 인자는 적힌 그대로 붙임.
            String resolve(StringView token, const Array<String>& scopes, bool* templateId) const {
                StringView t = token;
                if (t.startsWith("::")) { t = t.substr(2); }
                const size_t lt = t.find('<');
                *templateId = lt != StringView::NPOS;
                const String baseText = *templateId ? trimmed(t.substr(0, lt)) : String(t);
                const StringView args = *templateId ? t.substr(lt) : StringView();
                for (const String& s : scopes) {
                    const String cand = s.empty() ? baseText.clone() : s + "::" + baseText.view();
                    if (*templateId) {
                        const int32_t i = findType(cand.view());
                        if (i >= 0 && types_[size_t(i)].t->isTemplate) { return cand + args; }
                        continue;
                    }
                    if (findType(cand.view()) >= 0 || oneOf(cand.view(), EXTRA, sizeof(EXTRA) / sizeof(EXTRA[0]))) { return cand.clone(); }
                }
                return String();
            }

            /// 값 타입 token(const·&·* 벗긴 것)을 받는지. 받으면 spelled 에 C++ 꼴, record(값이 아닌 것도)면 *record 참.
            bool acceptValue(StringView token, const Array<String>& scopes, String* spelled, bool* record) {
                const String t = trimmed(token);
                *record = false;
                if (oneOf(t.view(), SCALARS, sizeof(SCALARS) / sizeof(SCALARS[0]))) {
                    *spelled = t.clone();
                    return true;
                }
                if (t.empty() || t.view().contains("*") || t.view().contains("&") || t.view().contains("(") || t.view().contains("[") ||
                    t.view().startsWith("const ") || t.view().contains("volatile") || t.view().contains("detail::")) {
                    return false;
                }
                bool templateId = false;
                const String full = resolve(t.view(), scopes, &templateId);
                if (full.empty()) { return false; }
                *spelled = String("::") + full.view();
                if (oneOf(full.view(), EXTRA, sizeof(EXTRA) / sizeof(EXTRA[0]))) { return true; }
                const int32_t i = findType(full.view());
                if (i < 0) {
                    // 템플릿 인스턴스: 다음 차례에 인스턴스화. 템플릿의 모듈이 스스로 쓰면 그 모듈(표 자리가 템플릿과 같음), 아니면 처음 쓰는
                    // 모듈(템플릿 인자의 타입이 그 모듈 헤더에 있음 — 템플릿의 모듈은 인자를 모를 수 있음: scene 의 AssetRef<Font>)
                    if (templateId) {
                        const String base(full.view().substr(0, full.view().find('<')));
                        want(using_, types_[size_t(findType(base.view()))].module, full.view());
                    }
                    return false;
                }
                const StubType& st = *types_[size_t(i)].t;
                *record = st.kind != "alias" && st.kind != "enum";
                return typeOk(uint32_t(i));
            }

            bool typeOk(uint32_t i) {
                TypeInfo& info = types_[i];
                if (info.state >= 2) { return info.state == 2; }
                if (info.state == 1) { return false; }   // 별칭 고리
                info.state = 1;
                const StubType& t = *info.t;
                bool ok = !t.isTemplate && t.complete;
                if (ok && t.kind == "alias") {
                    const String target = trimmed(t.target.view());
                    String spelled;
                    bool record = false;
                    ok = oneOf(target.view(), ARITHMETIC, sizeof(ARITHMETIC) / sizeof(ARITHMETIC[0])) ||
                         acceptValue(target.view(), scopesOf(parentOf(t.name.view()).view()), &spelled, &record);
                }
                types_[i].state = ok ? 2 : 3;
                return ok;
            }

            /// 인자·반환·칸 한 조각. pointer 는 칸만(record 를 가리키는 포인터 하나).
            bool piece(StringView text, const Array<String>& scopes, bool ret, bool allowPointer, Piece* out) {
                String t = trimmed(text);
                *out = Piece();
                if (t.view().startsWith("const ")) {
                    out->isConst = true;
                    t = trimmed(t.view().substr(6));
                }
                if (t.view().endsWith("&&")) { return false; }
                if (t.view().endsWith("&")) {
                    out->ref = true;
                    t = trimmed(t.view().substr(0, t.size() - 1));
                }
                else if (allowPointer && t.view().endsWith("*")) {
                    out->pointer = true;
                    t = trimmed(t.view().substr(0, t.size() - 1));
                }
                if (ret && t == StringView("void") && !out->ref && !out->isConst) {
                    out->isVoid = true;
                    out->spelled = "void";
                    return true;
                }
                bool record = false;
                String spelled;
                if (!acceptValue(t.view(), scopes, &spelled, &record)) { return false; }
                if (out->pointer && !record) { return false; }
                out->spelled = String(out->isConst ? "const " : "") + spelled.view() + (out->ref ? " &" : out->pointer ? " *" : "");
                return true;
            }

            /// "R (A, B) const" 를 C++ 꼴로 다시 씀(retText·paramsText). quals 는 ')' 뒤(noexcept 뺌). 못 받으면 false.
            bool signature(StringView q, const Array<String>& scopes, String* retText, String* paramsText, bool* isConst) {
                const size_t open = q.find('(');
                const size_t close = q.rfind(')');
                if (open == StringView::NPOS || close == StringView::NPOS || close < open) { return false; }
                const StringView retPart = q.substr(0, open);
                const StringView inner = q.substr(open + 1, close - open - 1);
                String quals = trimmed(q.substr(close + 1));
                if (quals.view().endsWith("noexcept")) { quals = trimmed(quals.view().substr(0, quals.size() - 8)); }
                if (quals == StringView("const")) { *isConst = true; }
                else if (!quals.empty()) { return false; }   // & && volatile noexcept(…)
                else { *isConst = false; }
                if (inner.contains("...") || inner.contains("(")) { return false; }
                Piece p;
                if (!piece(retPart, scopes, true, false, &p)) { return false; }
                *retText = p.spelled.clone();
                String params;
                size_t at = 0;
                bool ok = true;
                // 인자 쪼개기: 템플릿 인자 안 ',' 는 건너뜀
                while (at < inner.size()) {
                    size_t comma = at;
                    int depth = 0;
                    while (comma < inner.size() && !(depth == 0 && inner[comma] == ',')) {
                        if (inner[comma] == '<') { ++depth; }
                        else if (inner[comma] == '>') { --depth; }
                        ++comma;
                    }
                    const StringView part = inner.substr(at, comma - at);
                    if (!(trimmed(part) == StringView("void") && at == 0 && comma == inner.size())) {
                        // 다 봄(인스턴스 찾기) — 하나라도 못 받으면 false
                        if (piece(part, scopes, false, false, &p)) {
                            if (!params.empty()) { params += ", "; }
                            params += p.spelled.view();
                        }
                        else { ok = false; }
                    }
                    at = comma + 1;
                }
                *paramsText = std::move(params);
                return ok;
            }

            /// 모든 칸·시그니처를 훑어 아직 없는 템플릿 인스턴스를 모읍니다.
            void discover() {
                for (uint32_t m = 0; m < stubs_.size(); ++m) {
                    using_ = m;
                    for (const StubField& f : stubs_[m].fields) {
                        Piece p;
                        piece(f.type.view(), scopesOf(f.owner.view()), false, true, &p);
                    }
                    for (const StubFunction& f : stubs_[m].functions) {
                        String r, ps;
                        bool c = false;
                        signature(f.type.view(), scopesOf(f.owner.empty() ? parentOf(f.name.view()).view() : f.owner.view()), &r, &ps, &c);
                    }
                }
            }
            const Array<Want>& wants() const { return wants_; }

            /// 모듈 m 의 생성 파일. dropped 의 함수(열쇠 "owner|name|type")는 뺌. lineKeys() 가 줄마다 그 줄 연결 함수의 열쇠(아니면 빈 글).
            String moduleFile(uint32_t m, const Array<String>& headers, const Array<String>& dropped) {
                lineKeys_.clear();
                Array<String> thunkKeys;
                const Stub& stub = stubs_[m];
                String head = "// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).\n";
                head += String("// 엔진 모듈 ") + stub.name.view() + ": 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.\n";
                head += "#include \"../yr_script_api.h\"\n#include \"../../core/yr_type_id.h\"\n";
                for (const String& h : headers) { head += String("#include \"../../") + h.view() + "\"\n"; }
                head += "\n";
                String thunks, types, fields, functions;
                uint32_t typeCount = 0, fieldCount = 0, functionCount = 0;
                // 타입
                for (uint32_t i = 0; i < types_.size(); ++i) {
                    if (types_[i].module != m || !typeOk(i)) { continue; }
                    const StubType& t = *types_[i].t;
                    const String cpp = String("::") + t.name.view();
                    const bool instance = t.kind == "class" && t.name.view().contains("<");
                    types += String("        { \"") + t.name.view() + "\", \"" + t.kind.view() + "\", \"" + escaped(instance ? StringView() : t.target.view()) +
                             "\", sizeof(" + cpp.view() + "), alignof(" + cpp.view() + "), ::yr::scriptapi::TypeOf<" + cpp.view() + ">::ops(), &::yr::typeId<" +
                             cpp.view() + ">, ::yr::scriptapi::TypeOf<" + cpp.view() + ">::flags(" + (t.outside ? "true" : "false") + ") },\n";
                    ++typeCount;
                }
                // 칸
                for (const StubField& f : stub.fields) {
                    const int32_t owner = findType(f.owner.view());
                    if (owner < 0 || !typeOk(uint32_t(owner)) || types_[size_t(owner)].t->kind == "alias" || types_[size_t(owner)].t->kind == "enum") { continue; }
                    Piece p;
                    if (!piece(f.type.view(), scopesOf(f.owner.view()), false, true, &p) || p.ref) { continue; }
                    fields += String("        { \"") + f.owner.view() + "\", \"" + f.name.view() + "\", \"" + escaped(f.type.view()) +
                              "\", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::" + f.owner.view() + "*>(o)->" +
                              f.name.view() + ")); } },\n";
                    ++fieldCount;
                }
                // 함수·메서드(같은 것 두 번 — 선언·정의 — 은 한 번)
                Array<String> seen;
                String block;   // 지금 열린 namespace
                for (const StubFunction& f : stub.functions) {
                    const size_t sep = lastScopeSep(f.name.view());
                    const StringView last = sep == StringView::NPOS ? f.name.view() : f.name.view().substr(sep + 2);
                    if (last.startsWith("operator") || last.contains("<") || last.startsWith("~")) { continue; }
                    if (!f.owner.empty()) {
                        const int32_t owner = findType(f.owner.view());
                        if (owner < 0 || !typeOk(uint32_t(owner))) { continue; }
                    }
                    const String key = f.owner + "|" + f.name.view() + "|" + f.type.view();
                    bool dup = false;
                    for (const String& s : seen) { dup = dup || s == key.view(); }
                    if (dup) { continue; }
                    seen.pushBack(key.clone());
                    bool drop = false;
                    for (const String& d : dropped) { drop = drop || d == key.view(); }
                    if (drop) { continue; }
                    const String scope = f.owner.empty() ? parentOf(f.name.view()) : f.owner.clone();
                    String retText, paramsText;
                    bool isConst = false;
                    if (!signature(f.type.view(), scopesOf(scope.view()), &retText, &paramsText, &isConst)) { continue; }
                    const bool member = !f.owner.empty() && !f.isStatic;
                    if (!member && isConst) { continue; }
                    // 연결 함수는 선언의 namespace 안에(인스턴스 이름의 템플릿 인자가 선언 자리처럼 보이게)
                    String ns = f.owner.empty() ? parentOf(f.name.view()) : parentOf(f.owner.view());
                    while (findType(ns.view()) >= 0) { ns = parentOf(ns.view()); }   // record 안 record 면 바깥 namespace
                    if (ns != block.view()) {
                        if (!block.empty()) {
                            thunks += "}\n";
                            thunkKeys.pushBack(String());
                        }
                        if (!ns.empty()) {
                            thunks += String("namespace ") + ns.view() + " {\n";
                            thunkKeys.pushBack(String());
                        }
                        block = ns.clone();
                    }
                    const String id = String("YRSA_") + String::number(functionCount);
                    const String target = (f.owner.empty() ? String("::") + f.name.view() : String("::") + f.owner.view() + "::" + f.name.view()) +
                                          (f.defaultedTemplate ? "<>" : "");
                    const String cast = member ? retText + " (::" + f.owner.view() + "::*)(" + paramsText.view() + ")" + (isConst ? " const" : "")
                                               : retText + " (*)(" + paramsText.view() + ")";
                    thunks += String("    constexpr ::yr::ScriptThunk ") + id.view() + " = ::yr::scriptapi::Thunk<static_cast<" + cast.view() + ">(&" + target.view() +
                              ")>::get();\n";
                    thunkKeys.pushBack(key.clone());
                    const String flags = String(f.isStatic ? "::yr::ScriptApiFunction::STATIC" : "0") + " | " + (f.outside ? "::yr::ScriptApiFunction::OUTSIDE" : "0");
                    functions += String("        { \"") + f.owner.view() + "\", \"" + f.name.view() + "\", \"" + escaped(f.type.view()) + "\", " +
                                 (ns.empty() ? String("::") : String("::") + ns.view() + "::") + id.view() + ", uint8_t(" + flags.view() + ") },\n";
                    ++functionCount;
                }
                if (!block.empty()) { thunks += "}\n"; }
                // 표는 namespace yr 안(인스턴스 이름의 인자가 엔진 이름을 보게)
                // 줄 → 연결 함수 열쇠(시험 컴파일의 오류 줄을 되짚음)
                for (char c : head) {
                    if (c == '\n') { lineKeys_.pushBack(String()); }
                }
                for (const String& k : thunkKeys) { lineKeys_.pushBack(k.clone()); }
                String out = head + thunks + "\nnamespace yr {\n    namespace {\n";
                if (typeCount) { out += String("    const ::yr::ScriptApiType TYPES[] = {\n") + types.view() + "    };\n"; }
                if (fieldCount) { out += String("    const ::yr::ScriptApiField FIELDS[] = {\n") + fields.view() + "    };\n"; }
                if (functionCount) { out += String("    const ::yr::ScriptApiFunction FUNCTIONS[] = {\n") + functions.view() + "    };\n"; }
                out += "    }\n\n";
                out += String("    extern const ScriptApiModule YRS_API_") + stub.name.view() + ";\n";
                out += String("    const ScriptApiModule YRS_API_") + stub.name.view() + " = { \"" + stub.name.view() + "\", " +
                       (typeCount ? String("TYPES, ") + String::number(typeCount) : String("nullptr, 0")) + ", " +
                       (fieldCount ? String("FIELDS, ") + String::number(fieldCount) : String("nullptr, 0")) + ", " +
                       (functionCount ? String("FUNCTIONS, ") + String::number(functionCount) : String("nullptr, 0")) + " };\n}\n";
                counts_.pushBack(String(stub.name.view()) + ": 타입 " + String::number(typeCount) + "·칸 " + String::number(fieldCount) + "·함수 " +
                                 String::number(functionCount) + " / 스텁 함수 " + String::number(uint32_t(stub.functions.size())));
                return out;
            }

            const Array<String>& counts() const { return counts_; }
            /// 마지막 moduleFile 의 줄(1 부터 — [줄 - 1])마다 연결 함수 열쇠.
            const Array<String>& lineKeys() const { return lineKeys_; }
            void clearCounts() { counts_.clear(); }

        private:
            static String escaped(StringView s) {
                String out;
                for (char c : s) {
                    if (c == '"' || c == '\\') { out += '\\'; }
                    out += c;
                }
                return out;
            }

            void want(uint32_t module, uint32_t home, StringView name) {
                for (Want& w : wants_) {
                    if (w.name == name) {
                        if (module == home) { w.module = home; }
                        return;
                    }
                }
                Want w;
                w.module = module;
                w.name = String(name);
                wants_.pushBack(std::move(w));
            }

            const Array<Stub>& stubs_;
            /// discover 가 보는 모듈(인스턴스를 그 모듈에 둠).
            uint32_t using_ = 0;
            Array<TypeInfo> types_;
            Array<Want> wants_;
            Array<String> counts_;
            Array<String> lineKeys_;
        };

        /// 생성 파일 text 를 clang 으로 시험 컴파일해 몸이 막는 연결 함수(static_assert 로 막힌 기본값 템플릿 메서드 등)를 dropped 에 더함.
        /// 새로 뺀 것이 있으면 *more 참. 연결 함수 줄 밖의 오류면 알리고 false.
        bool checkCompile(const ApiArgs& a, const String& work, StringView module, const String& text, const Array<String>& lineKeys, Array<String>* dropped,
                          bool* more) {
            *more = false;
            const String file = work + "/check_" + module + ".cpp";
            const String log = work + "/check_" + module + ".txt";
            {
                std::ofstream o(fs::u8path(file.cStr()), std::ios::binary | std::ios::trunc);
                o.write(text.data(), std::streamsize(text.size()));
            }
            String cmd = String("\"") + a.clang.view() + "\" /nologo /std:c++17 /TP /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG -fsyntax-only -Wno-everything /clang:-ferror-limit=0";
            cmd += (String(" \"/I") + a.src.view() + "\" \"/I" + a.src.view() + "/core\" \"/I" + a.src.view() + "/script/gen\" \"/I" + a.src.view() + "/../externals\"").view();
            if (a.defines.empty()) { cmd += " /DYR_PLATFORM_WINDOWS /DYR_USE_VULKAN"; }
            for (const String& d : a.defines) { cmd += (String(" \"/D") + d.view() + "\"").view(); }
            cmd += (String(" \"") + file.view() + "\" > \"" + log.view() + "\" 2>&1").view();
            std::fflush(stdout);
            const int code = std::system((String("\"") + cmd.view() + "\"").cStr());
            std::ifstream in(fs::u8path(log.cStr()), std::ios::binary);
            const std::string out((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (code == 0) { return true; }
            // "check_<m>.cpp(줄,칸): …" 를 모두 봄(오류 자리·instantiation 노트)
            const String needle = String("check_") + module + ".cpp(";
            size_t at = 0;
            while ((at = out.find(needle.cStr(), at)) != std::string::npos) {
                at += needle.size();
                const uint32_t line = uint32_t(std::strtoul(out.c_str() + at, nullptr, 10));
                if (line >= 1 && line <= lineKeys.size() && !lineKeys[line - 1].empty()) {
                    bool have = false;
                    for (const String& d : *dropped) { have = have || d == lineKeys[line - 1].view(); }
                    if (!have) {
                        dropped->pushBack(lineKeys[line - 1].clone());
                        *more = true;
                    }
                }
            }
            if (!*more) {
                // 연결 함수 줄로 되짚을 수 없는 오류(헤더 자체·타입 표·칸 표)
                std::fprintf(stderr, "yr_scripting --api: 생성 파일 check_%s.cpp 가 컴파일되지 않습니다 — clang 출력 %s\n", String(module).cStr(), log.cStr());
                return false;
            }
            return true;
        }

        /// 내용이 다를 때만 씀.
        bool writeIfChanged(const fs::path& path, const String& text) {
            {
                std::ifstream in(path, std::ios::binary);
                if (in) {
                    const std::string old((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    if (old.size() == text.size() && old.compare(0, old.size(), text.data(), text.size()) == 0) { return true; }
                }
            }
            std::ofstream o(path, std::ios::binary | std::ios::trunc);
            o.write(text.data(), std::streamsize(text.size()));
            if (!o) {
                std::fprintf(stderr, "yr_scripting --api: 쓸 수 없습니다: %s\n", path.u8string().c_str());
                return false;
            }
            return true;
        }

        /// 모듈 하나의 스텁(인스턴스 이름들 instances 를 덧붙여 인스턴스화).
        bool moduleStub(const ApiArgs& a, const String& work, StringView name, const Array<String>& headers, const Array<String>& instances, Stub* out) {
            StubArgs s;
            s.clang = a.clang.clone();
            s.name = String(name);
            s.out = work + "/" + name + ".yrstub";
            s.spellRoot = a.src.clone();
            s.includes.pushBack(a.src.clone());
            s.includes.pushBack(a.src + "/core");
            if (a.defines.empty()) {
                s.defines.pushBack(String("YR_PLATFORM_WINDOWS"));
                s.defines.pushBack(String("YR_USE_VULKAN"));
            }
            for (const String& d : a.defines) { s.defines.pushBack(d.clone()); }
            for (const String& h : headers) { s.headers.pushBack(a.src + "/" + h.view()); }
            for (uint32_t k = 0; k < instances.size(); ++k) {
                // 템플릿 인자는 그 템플릿의 namespace 에서 풂
                const String base(instances[k].view().substr(0, instances[k].view().find('<')));
                const String ns = parentOf(base.view());
                const String index = String::number(k);
                s.extraSource += String("namespace ") + (ns.empty() ? StringView("yrs_inst") : ns.view()) + (ns.empty() ? " {" : " { namespace yrs_inst {") +
                                 " using YRS_I" + index.view() + " = ::" + instances[k].view() + "; constexpr unsigned long long YRS_S" + index.view() +
                                 " = sizeof(YRS_I" + index.view() + "); }" + (ns.empty() ? "\n" : " }\n");
                s.instances.pushBack(instances[k].clone());
            }
            if (!makeStub(s)) { return false; }
            String error;
            if (!readStub(s.out, out, &error)) {
                std::fprintf(stderr, "yr_scripting --api: 스텁을 읽지 못했습니다(%s): %s\n", error.cStr(), s.out.cStr());
                return false;
            }
            return true;
        }
    }

    bool makeApi(const ApiArgs& a) {
        std::error_code ec;
        const String modulesPath = a.src + "/yr_modules.json";
        String text;
        if (!ProjectFile::readFile(modulesPath, &text)) {
            std::fprintf(stderr, "yr_scripting --api: 엔진 모듈 표를 읽지 못했습니다: %s\n", modulesPath.cStr());
            return false;
        }
        const yr::Json modules = yr::Json::parse(text.data(), text.size());
        if (!modules.isObject()) {
            std::fprintf(stderr, "yr_scripting --api: 엔진 모듈 표 꼴이 아닙니다: %s\n", modulesPath.cStr());
            return false;
        }
        const String work = a.work.empty() ? a.out + "/.work" : a.work.clone();
        fs::create_directories(fs::u8path(work.cStr()), ec);
        fs::create_directories(fs::u8path(a.out.cStr()), ec);
        Array<String> names;
        Array<Array<String>> headers;
        Array<Array<String>> instances;
        Array<Stub> stubs;
        for (size_t k = 0; k < modules.size(); ++k) {
            const StringView name = modules.keyAt(k);
            const yr::Json& list = modules.at(k);
            if (name.startsWith("//") || !list.isArray()) { continue; }
            Array<String> hs;
            for (size_t h = 0; h < list.size(); ++h) {
                if (list.at(h).isString()) { hs.pushBack(String(list.at(h).asString())); }
            }
            Stub stub;
            if (!moduleStub(a, work, name, hs, Array<String>(), &stub)) { return false; }
            names.pushBack(String(name));
            headers.pushBack(std::move(hs));
            instances.pushBack(Array<String>());
            stubs.pushBack(std::move(stub));
        }
        // 칸·시그니처가 쓰는 템플릿 인스턴스를 인스턴스화해 다시 읽음(인스턴스 멤버가 또 쓰는 것까지 몇 차례)
        for (int round = 0; round < 4; ++round) {
            Generator g(stubs);
            g.discover();
            if (g.wants().empty()) { break; }
            Array<uint8_t> dirty;
            dirty.resize(stubs.size());
            for (const Want& w : g.wants()) {
                instances[w.module].pushBack(w.name.clone());
                dirty[w.module] = 1;
            }
            for (uint32_t m = 0; m < stubs.size(); ++m) {
                if (!dirty[m]) { continue; }
                Stub stub;
                if (!moduleStub(a, work, names[m].view(), headers[m], instances[m], &stub)) { return false; }
                stubs[m] = std::move(stub);
            }
        }
        Generator g(stubs);
        // 시험 컴파일로 몸이 막는 연결 함수를 뺌(모듈마다 몇 차례)
        Array<Array<String>> dropped;
        dropped.resize(stubs.size());
        for (uint32_t m = 0; m < stubs.size(); ++m) {
            for (int round = 0; round < 8; ++round) {
                const String file = g.moduleFile(m, headers[m], dropped[m]);
                bool more = false;
                if (!checkCompile(a, work, names[m].view(), file, g.lineKeys(), &dropped[m], &more)) { return false; }
                if (!more) { break; }
            }
        }
        g.clearCounts();
        String list = "// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오.\n#include \"../yr_script_api.h\"\n\nnamespace yr {\n";
        // core 는 손으로 쓴 모듈(src/script/yr_script_api_core.cpp — Entity 처럼 모듈 헤더 밖 엔진 바탕)
        list += "    extern const ScriptApiModule YRS_API_core;\n";
        for (const String& n : names) { list += String("    extern const ScriptApiModule YRS_API_") + n.view() + ";\n"; }
        list += "\n    const ScriptApiModule* const* scriptApiModules(uint32_t* count) {\n        static const ScriptApiModule* const LIST[] = { &YRS_API_core";
        for (size_t m = 0; m < names.size(); ++m) { list += String(", &YRS_API_") + names[m].view(); }
        list += String(" };\n        *count = ") + String::number(uint32_t(names.size() + 1)) + ";\n        return LIST;\n    }\n}\n";
        for (uint32_t m = 0; m < stubs.size(); ++m) {
            const String file = g.moduleFile(m, headers[m], dropped[m]);
            if (!writeIfChanged(fs::u8path((a.out + "/yr_script_api_" + names[m].view() + ".cpp").cStr()), file)) { return false; }
        }
        if (!writeIfChanged(fs::u8path((a.out + "/yr_script_api_modules.cpp").cStr()), list)) { return false; }
        if (a.work.empty()) { fs::remove_all(fs::u8path(work.cStr()), ec); }
        for (const String& c : g.counts()) { std::printf("yr_scripting --api: %s\n", c.cStr()); }
        for (uint32_t m = 0; m < stubs.size(); ++m) {
            for (const String& i : instances[m]) { std::printf("yr_scripting --api: 인스턴스 %s(%s)\n", i.cStr(), names[m].cStr()); }
            for (const String& d : dropped[m]) { std::printf("yr_scripting --api: 몸이 막아 뺌 %s(%s)\n", d.cStr(), names[m].cStr()); }
        }
        return true;
    }
}
