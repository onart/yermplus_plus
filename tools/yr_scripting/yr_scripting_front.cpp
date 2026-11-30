#include "yr_scripting_front.h"

#include <cstdlib>
#include <cstring>

namespace yrs {

    namespace {

        /// 토큰.
        struct Token {
            enum class Kind : uint8_t { END, IDENT, NUMBER, STRING, PUNCT };
            Kind kind = Kind::END;
            /// IDENT·NUMBER: 글, STRING: 따옴표 안 원문, PUNCT: 한 글자(또는 "::").
            String text;
            Pos pos;
        };

        /// C++ 예약어와 겹치는 이름(멤버·타입 이름으로 쓰면 생성 C++ 가 깨짐). 스크립트 키워드도 함께.
        const char* const RESERVED[] = {
            "alignas", "alignof", "and", "asm", "auto", "bool", "break", "case", "catch", "char", "class", "const", "constexpr", "const_cast",
            "continue", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false",
            "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not", "nullptr",
            "operator", "or", "private", "protected", "public", "register", "reinterpret_cast", "return", "short", "signed", "sizeof", "static",
            "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid",
            "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "part", "use",
            // 생성 struct 가 쓰는 이름
            "YRS_LAYOUT_HASH",
        };

        /// 기본 꼴 이름 표가 있는 C++ 이름(굽기 때 yr::AssetRef<T> 는 애셋 칸).
        const char* const ASSET_REF = "yr::AssetRef";

        const char* const BUILTIN_NAMES[] = { "bool", "int32_t", "uint32_t", "float", "vec2", "vec3", "vec4", "quat", "String", "Entity" };
        const char* const INT_TYPE_NAMES[] = { "", "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t", "int64_t", "uint64_t" };

        bool isIdentStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
        bool isDigit(char c) { return c >= '0' && c <= '9'; }

        /// 글 하나를 토큰으로 자르고 문법대로 읽는 것. 실패하면 첫 오류 하나만 적습니다.
        class Parser {
        public:
            Parser(StringView text, uint32_t file, Array<Diag>* diags) : text_(text), file_(file), diags_(diags) {}

            bool run(SourceFile* src, Array<Decl>* decls) {
                if (!lex()) { return false; }
                // namespace(선택, 맨 앞)
                if (isIdent("namespace")) {
                    next();
                    String ns;
                    if (!expectIdent(&ns, "namespace 이름")) { return false; }
                    while (isPunct("::")) {
                        next();
                        String part;
                        if (!expectIdent(&part, "namespace 이름")) { return false; }
                        ns += "::";
                        ns += part.view();
                    }
                    if (!expectPunct(";")) { return false; }
                    src->ns = std::move(ns);
                }
                // use(엔진 모듈, 선언 앞)
                while (isIdent("use")) {
                    next();
                    const Pos pos = cur().pos;
                    String module;
                    if (!expectIdent(&module, "모듈 이름") || !expectPunct(";")) { return false; }
                    src->uses.pushBack(std::move(module));
                    src->usePos.pushBack(pos);
                }
                while (cur().kind != Token::Kind::END) {
                    if (isIdent("using")) {
                        Alias a;
                        if (!parseAlias(&a)) { return false; }
                        src->aliases.pushBack(std::move(a));
                    }
                    else if (isIdent("enum")) {
                        Decl d;
                        if (!parseEnum(&d)) { return false; }
                        decls->pushBack(std::move(d));
                    }
                    else if (isIdent("struct") || isIdent("part")) {
                        Decl d;
                        if (!parseRecord(&d)) { return false; }
                        decls->pushBack(std::move(d));
                    }
                    else if (isIdent("namespace")) { return fail(cur().pos, "namespace 는 파일 맨 앞에 한 번만 씁니다"); }
                    else if (isIdent("use")) { return fail(cur().pos, "use 는 namespace 다음, 선언 앞에 씁니다"); }
                    else { return fail(cur().pos, "using·enum·struct·part 선언이 와야 합니다"); }
                }
                return true;
            }

        private:
            // ---------------------------------------------------------------- 토큰
            bool lex() {
                uint32_t line = 1, column = 1;
                size_t i = 0;
                const size_t n = text_.size();
                auto advance = [&](size_t k) {
                    for (size_t j = 0; j < k && i < n; ++j, ++i) {
                        if (text_[i] == '\n') {
                            ++line;
                            column = 1;
                        }
                        else if ((uint8_t(text_[i]) & 0xC0) != 0x80) { ++column; }   // UTF-8 이어지는 바이트는 칸을 세지 않음
                    }
                };
                // UTF-8 BOM
                if (n >= 3 && uint8_t(text_[0]) == 0xEF && uint8_t(text_[1]) == 0xBB && uint8_t(text_[2]) == 0xBF) { i = 3; }
                while (i < n) {
                    const char c = text_[i];
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        advance(1);
                        continue;
                    }
                    if (c == '/' && i + 1 < n && text_[i + 1] == '/') {
                        while (i < n && text_[i] != '\n') { advance(1); }
                        continue;
                    }
                    if (c == '/' && i + 1 < n && text_[i + 1] == '*') {
                        const Pos at{ file_, line, column };
                        advance(2);
                        while (i < n && !(text_[i] == '*' && i + 1 < n && text_[i + 1] == '/')) { advance(1); }
                        if (i >= n) { return fail(at, "닫히지 않은 /* 주석"); }
                        advance(2);
                        continue;
                    }
                    Token t;
                    t.pos = Pos{ file_, line, column };
                    if (isIdentStart(c)) {
                        const size_t start = i;
                        while (i < n && (isIdentStart(text_[i]) || isDigit(text_[i]))) { advance(1); }
                        t.kind = Token::Kind::IDENT;
                        t.text = String(text_.data() + start, i - start);
                    }
                    else if (isDigit(c) || (c == '.' && i + 1 < n && isDigit(text_[i + 1]))) {
                        // 10진 수: 정수부·소수부·지수부(접미사 없음)
                        const size_t start = i;
                        while (i < n && isDigit(text_[i])) { advance(1); }
                        if (i < n && text_[i] == '.') {
                            advance(1);
                            while (i < n && isDigit(text_[i])) { advance(1); }
                        }
                        if (i < n && (text_[i] == 'e' || text_[i] == 'E')) {
                            advance(1);
                            if (i < n && (text_[i] == '+' || text_[i] == '-')) { advance(1); }
                            if (i >= n || !isDigit(text_[i])) { return fail(t.pos, "지수가 비었습니다"); }
                            while (i < n && isDigit(text_[i])) { advance(1); }
                        }
                        if (i < n && (isIdentStart(text_[i]) || text_[i] == '.')) { return fail(t.pos, "수 뒤에 글자가 붙었습니다(접미사는 쓰지 않습니다)"); }
                        t.kind = Token::Kind::NUMBER;
                        t.text = String(text_.data() + start, i - start);
                    }
                    else if (c == '"') {
                        advance(1);
                        const size_t start = i;
                        while (i < n && text_[i] != '"' && text_[i] != '\n') {
                            if (text_[i] == '\\') {
                                if (i + 1 >= n || std::strchr("\"\\nt", text_[i + 1]) == nullptr) { return fail(t.pos, "글 안의 이스케이프는 \\\" \\\\ \\n \\t 만 씁니다"); }
                                advance(2);
                            }
                            else { advance(1); }
                        }
                        if (i >= n || text_[i] != '"') { return fail(t.pos, "닫히지 않은 글"); }
                        t.kind = Token::Kind::STRING;
                        t.text = String(text_.data() + start, i - start);
                        advance(1);
                    }
                    else if (c == ':' && i + 1 < n && text_[i + 1] == ':') {
                        t.kind = Token::Kind::PUNCT;
                        t.text = "::";
                        advance(2);
                    }
                    else if (std::strchr("{}()<>[];,=:@-", c) != nullptr) {
                        t.kind = Token::Kind::PUNCT;
                        t.text = String(1, c);
                        advance(1);
                    }
                    else { return fail(t.pos, "모르는 글자"); }
                    tokens_.pushBack(std::move(t));
                }
                Token end;
                end.pos = Pos{ file_, line, column };
                tokens_.pushBack(std::move(end));
                return true;
            }

            const Token& cur() const { return tokens_[at_]; }
            void next() {
                if (at_ + 1 < tokens_.size()) { ++at_; }
            }
            bool isIdent(const char* word) const { return cur().kind == Token::Kind::IDENT && cur().text == StringView(word); }
            bool isPunct(const char* p) const { return cur().kind == Token::Kind::PUNCT && cur().text == StringView(p); }

            bool fail(const Pos& pos, StringView message) {
                Diag d;
                d.pos = pos;
                d.message = String(message);
                diags_->pushBack(std::move(d));
                return false;
            }
            bool expectPunct(const char* p) {
                if (!isPunct(p)) { return fail(cur().pos, String("'") + p + "' 가 와야 합니다"); }
                next();
                return true;
            }
            bool expectIdent(String* out, const char* what) {
                if (cur().kind != Token::Kind::IDENT) { return fail(cur().pos, String(what) + " 가 와야 합니다"); }
                *out = cur().text.clone();
                next();
                return true;
            }
            /// 이름 자리(선언·멤버·enum 값·using): 예약어는 오류.
            bool expectName(String* out, const char* what) {
                const Pos pos = cur().pos;
                if (!expectIdent(out, what)) { return false; }
                for (const char* r : RESERVED) {
                    if (*out == StringView(r)) { return fail(pos, String("'") + out->view() + "' 는 예약어라 이름으로 쓸 수 없습니다"); }
                }
                return true;
            }
            /// 부호가 붙을 수 있는 수 하나.
            bool expectNumber(String* out) {
                String s;
                if (isPunct("-")) {
                    s = "-";
                    next();
                }
                if (cur().kind != Token::Kind::NUMBER) { return fail(cur().pos, "수가 와야 합니다"); }
                s += cur().text.view();
                next();
                *out = std::move(s);
                return true;
            }

            // ---------------------------------------------------------------- 문법
            /// 이름 또는 C++ 온 이름(a::b::C).
            bool expectQualified(String* out, const char* what) {
                if (!expectIdent(out, what)) { return false; }
                while (isPunct("::")) {
                    next();
                    String part;
                    if (!expectIdent(&part, what)) { return false; }
                    *out += "::";
                    *out += part.view();
                }
                return true;
            }

            /// 타입: 이름 [< 힌트 >] | C++ 이름 [< C++ 이름 >](템플릿 인자 하나 — yr::AssetRef<yr::MeshAsset>)
            bool parseType(TypeRef* t) {
                t->pos = cur().pos;
                if (!expectQualified(&t->name, "타입 이름")) { return false; }
                if (!isPunct("<")) { return true; }
                next();
                if (t->name.view().contains("::")) {
                    if (!expectQualified(&t->arg, "템플릿 인자(C++ 타입 이름)")) { return false; }
                    if (isPunct(",")) { return fail(cur().pos, "템플릿 인자는 하나만 받습니다"); }
                    return expectPunct(">");
                }
                const Pos hintPos = cur().pos;
                String hint;
                if (!expectIdent(&hint, "UI 힌트(slider·input·check·dropdown·text·color)")) { return false; }
                if (hint == StringView("slider")) {
                    t->hint = Hint::SLIDER;
                    if (!expectPunct("(") || !expectNumber(&t->sliderMin) || !expectPunct(",") || !expectNumber(&t->sliderMax)) { return false; }
                    if (isPunct(",")) {
                        next();
                        if (!expectNumber(&t->sliderStep)) { return false; }
                    }
                    if (!expectPunct(")")) { return false; }
                }
                else if (hint == StringView("input")) { t->hint = Hint::INPUT; }
                else if (hint == StringView("check")) { t->hint = Hint::CHECK; }
                else if (hint == StringView("dropdown")) { t->hint = Hint::DROPDOWN; }
                else if (hint == StringView("text")) { t->hint = Hint::TEXT; }
                else if (hint == StringView("color")) { t->hint = Hint::COLOR; }
                else { return fail(hintPos, String("모르는 UI 힌트 '") + hint.view() + "'(slider·input·check·dropdown·text·color)"); }
                return expectPunct(">");
            }

            /// using 이름 = 타입 ;
            bool parseAlias(Alias* a) {
                a->pos = cur().pos;
                next();
                if (!expectName(&a->name, "using 이름") || !expectPunct("=") || !parseType(&a->type)) { return false; }
                return expectPunct(";");
            }

            /// enum 이름 [: 밑 타입] { 값 [= 수], ... }
            bool parseEnum(Decl* d) {
                d->kind = Decl::Kind::ENUM;
                d->pos = cur().pos;
                next();
                if (!expectName(&d->name, "enum 이름")) { return false; }
                if (isPunct(":")) {
                    next();
                    const Pos pos = cur().pos;
                    String under;
                    if (!expectIdent(&under, "enum 밑 타입")) { return false; }
                    for (uint8_t k = 1; k < 9; ++k) {
                        if (under == StringView(INT_TYPE_NAMES[k])) { d->underlying = IntType(k); }
                    }
                    if (d->underlying == IntType::NONE) { return fail(pos, "enum 밑 타입은 int8_t·uint8_t·int16_t·uint16_t·int32_t·uint32_t·int64_t·uint64_t 입니다"); }
                }
                if (!expectPunct("{")) { return false; }
                while (!isPunct("}")) {
                    EnumValue v;
                    v.pos = cur().pos;
                    if (!expectName(&v.name, "enum 값 이름")) { return false; }
                    if (isPunct("=")) {
                        next();
                        if (!expectNumber(&v.written)) { return false; }
                    }
                    d->values.pushBack(std::move(v));
                    if (isPunct(",")) { next(); }
                    else if (!isPunct("}")) { return fail(cur().pos, "',' 나 '}' 가 와야 합니다"); }
                }
                next();
                if (d->values.empty()) { return fail(d->pos, "enum 에 값이 없습니다"); }
                return true;
            }

            /// struct|part 이름 { (using | 멤버)* }
            bool parseRecord(Decl* d) {
                d->kind = isIdent("part") ? Decl::Kind::PART : Decl::Kind::STRUCT;
                d->pos = cur().pos;
                next();
                if (!expectName(&d->name, d->kind == Decl::Kind::PART ? "부품 이름" : "struct 이름")) { return false; }
                if (isPunct("[")) { return fail(cur().pos, "부품 속성(주기·priority·reap)은 프로젝트 파일의 \"parts\" 표에 적습니다"); }
                if (!expectPunct("{")) { return false; }
                while (!isPunct("}")) {
                    if (cur().kind == Token::Kind::END) { return fail(d->pos, "닫히지 않은 선언"); }
                    if (isIdent("using")) {
                        Alias a;
                        if (!parseAlias(&a)) { return false; }
                        d->aliases.pushBack(std::move(a));
                        continue;
                    }
                    Member m;
                    m.pos = cur().pos;
                    // 꼬리표
                    while (isPunct("@")) {
                        next();
                        const Pos pos = cur().pos;
                        String tag;
                        if (!expectIdent(&tag, "꼬리표 이름(transient·old)")) { return false; }
                        if (tag == StringView("transient")) {
                            if (m.transient) { return fail(pos, "@transient 가 두 번 붙었습니다"); }
                            m.transient = true;
                        }
                        else if (tag == StringView("old")) {
                            if (!expectPunct("(")) { return false; }
                            for (;;) {
                                if (cur().kind != Token::Kind::STRING || cur().text.empty()) { return fail(cur().pos, "@old 에는 빈 글이 아닌 옛 이름 글이 옵니다"); }
                                m.oldNames.pushBack(cur().text.clone());
                                next();
                                if (!isPunct(",")) { break; }
                                next();
                            }
                            if (!expectPunct(")")) { return false; }
                        }
                        else { return fail(pos, String("모르는 꼬리표 '@") + tag.view() + "'(@transient·@old)"); }
                    }
                    if (isIdent("private") || isIdent("public")) {
                        m.isPrivate = isIdent("private");
                        next();
                    }
                    if (!parseType(&m.type) || !expectName(&m.name, "멤버 이름")) { return false; }
                    if (isPunct("=")) {
                        next();
                        if (!parseInit(&m.init)) { return false; }
                    }
                    if (!expectPunct(";")) { return false; }
                    d->members.pushBack(std::move(m));
                }
                next();
                return true;
            }

            /// 초깃값: 수 | true | false | "글" | 이름 | { 수, ... }
            bool parseInit(Init* in) {
                in->pos = cur().pos;
                if (isPunct("{")) {
                    next();
                    in->kind = Init::Kind::LIST;
                    while (!isPunct("}")) {
                        String num;
                        if (!expectNumber(&num)) { return false; }
                        in->items.pushBack(std::move(num));
                        if (isPunct(",")) { next(); }
                        else if (!isPunct("}")) { return fail(cur().pos, "',' 나 '}' 가 와야 합니다"); }
                    }
                    next();
                    return true;
                }
                if (isPunct("-") || cur().kind == Token::Kind::NUMBER) {
                    in->kind = Init::Kind::NUMBER;
                    String num;
                    if (!expectNumber(&num)) { return false; }
                    in->items.pushBack(std::move(num));
                    return true;
                }
                if (cur().kind == Token::Kind::STRING) {
                    in->kind = Init::Kind::STRING;
                    in->items.pushBack(cur().text.clone());
                    next();
                    return true;
                }
                if (isIdent("true") || isIdent("false")) {
                    in->kind = Init::Kind::BOOL;
                    in->items.pushBack(cur().text.clone());
                    next();
                    return true;
                }
                if (cur().kind == Token::Kind::IDENT) {
                    in->kind = Init::Kind::IDENT;
                    in->items.pushBack(cur().text.clone());
                    next();
                    return true;
                }
                return fail(cur().pos, "초깃값(수·true·false·글·enum 값·{ 수, ... })이 와야 합니다");
            }

            StringView text_;
            uint32_t file_;
            Array<Diag>* diags_;
            Array<Token> tokens_;
            size_t at_ = 0;
        };

        /// 이름 풀기·검사. 오류는 모아 적고(처음 몇 개만 보는 것보다 한 번에 다 고치게) 끝에 결과를 돌려줍니다.
        class Resolver {
        public:
            Resolver(Unit* unit, Array<Diag>* diags) : unit_(unit), diags_(diags) {}

            bool run() {
                checkNames();
                checkUses();
                // 맨 위 using 을 먼저 풀고(서로를 가리킬 수 있음), 선언마다 안쪽 using·멤버
                for (SourceFile& f : unit_->files) {
                    for (Alias& a : f.aliases) { resolveAliasType(&a, nullptr, 0); }
                }
                for (uint32_t i = 0; i < unit_->decls.size(); ++i) {
                    Decl& d = unit_->decls[i];
                    if (d.kind == Decl::Kind::ENUM) {
                        resolveEnumValues(&d);
                        continue;
                    }
                    for (Alias& a : d.aliases) { resolveAliasType(&a, &d, 0); }
                    for (Member& m : d.members) {
                        resolveType(&m.type, &d, 0);
                        checkHint(m.type);
                        checkInit(m);
                        if (m.type.kind == TypeRef::Kind::CPP && !m.transient) {
                            error(m.pos, String("C++ 타입 '") + m.type.cpp.view() + "' 은 불투명이라 칸이 될 수 없습니다(@transient 를 붙이십시오)");
                        }
                        if (m.type.kind == TypeRef::Kind::ASSET && d.kind != Decl::Kind::PART) {
                            error(m.pos, "애셋 칸(yr::AssetRef)은 부품 바로 아래에만 둡니다");
                        }
                    }
                }
                checkCycles();
                if (ok_) {
                    for (const Decl& d : unit_->decls) {
                        if (d.kind == Decl::Kind::PART) { checkFieldNames(d); }
                    }
                }
                return ok_;
            }

        private:
            void error(const Pos& pos, StringView message) {
                Diag d;
                d.pos = pos;
                d.message = String(message);
                diags_->pushBack(std::move(d));
                ok_ = false;
            }

            /// 단위 안 이름 겹침: 선언·맨 위 using·기본 타입 이름, 선언 안 멤버·using.
            void checkNames() {
                Array<const String*> names;
                Array<Pos> positions;
                auto add = [&](const String& name, const Pos& pos) {
                    for (const char* b : BUILTIN_NAMES) {
                        if (name == StringView(b)) {
                            error(pos, String("'") + name.view() + "' 는 기본 타입 이름입니다");
                            return;
                        }
                    }
                    for (size_t k = 0; k < names.size(); ++k) {
                        if (*names[k] == name.view()) {
                            error(pos, String("이름 '") + name.view() + "' 가 겹칩니다(단위들 사이도 — 먼저 나온 곳 " + posText(positions[k]) + ")");
                            return;
                        }
                    }
                    names.pushBack(&name);
                    positions.pushBack(pos);
                };
                for (const SourceFile& f : unit_->files) {
                    for (const Alias& a : f.aliases) { add(a.name, a.pos); }
                }
                for (const Decl& d : unit_->decls) { add(d.name, d.pos); }
                for (const Decl& d : unit_->decls) {
                    Array<const String*> inner;
                    auto addInner = [&](const String& name, const Pos& pos) {
                        for (const String* s : inner) {
                            if (*s == name.view()) {
                                error(pos, String("'") + d.name.view() + "' 안에서 이름 '" + name.view() + "' 가 겹칩니다");
                                return;
                            }
                        }
                        inner.pushBack(&name);
                    };
                    for (const Alias& a : d.aliases) { addInner(a.name, a.pos); }
                    for (const Member& m : d.members) { addInner(m.name, m.pos); }
                    for (const EnumValue& v : d.values) { addInner(v.name, v.pos); }
                }
            }

            /// 파일 from 에서 단위 u 의 것이 보이는지(자기 단위 또는 직접 참조, 단위가 없으면 늘).
            bool visible(uint32_t from, uint32_t u) const {
                if (unit_->buildUnits.empty()) { return true; }
                const uint32_t mine = unit_->files[from].unit;
                if (mine == u) { return true; }
                for (uint32_t ref : unit_->buildUnits[mine].refs) {
                    if (ref == u) { return true; }
                }
                return false;
            }

            /// 스텁 s 가 단위 스텁이면 그 단위 번호, 모듈이면 -1.
            int32_t stubUnit(const Stub& s) const {
                for (uint32_t u = 0; u < unit_->buildUnits.size(); ++u) {
                    if (unit_->buildUnits[u].name == s.name.view()) { return int32_t(u); }
                }
                return -1;
            }

            /// 파일 from 에서 C++ 온 이름 name 의 스텁 타입(보이는 것만). 없으면 nullptr.
            const StubType* findCpp(uint32_t from, const String& name) const {
                for (const Stub& s : unit_->stubs) {
                    const int32_t u = stubUnit(s);
                    if (u >= 0 && !visible(from, uint32_t(u))) { continue; }
                    if (u < 0) {
                        bool used = false;
                        for (const String& m : unit_->files[from].uses) { used = used || m == s.name.view(); }
                        if (!used) { continue; }
                    }
                    for (const StubType& t : s.types) {
                        if (t.name == name.view()) { return &t; }
                    }
                }
                return nullptr;
            }

            /// use: 있는 모듈, 단위가 engine 을 참조.
            void checkUses() {
                for (uint32_t f = 0; f < unit_->files.size(); ++f) {
                    const SourceFile& src = unit_->files[f];
                    for (size_t k = 0; k < src.uses.size(); ++k) {
                        bool known = false;
                        for (const Stub& s : unit_->stubs) { known = known || (stubUnit(s) < 0 && s.name == src.uses[k].view()); }
                        if (!known) {
                            error(src.usePos[k], String("모르는 엔진 모듈 '") + src.uses[k].view() + "'(src/yr_modules.json)");
                        }
                        else if (!unit_->buildUnits.empty() && !unit_->buildUnits[src.unit].engine) {
                            error(src.usePos[k], String("단위 '") + unit_->buildUnits[src.unit].name.view() + "' 가 \"engine\" 을 참조하지 않아 use 를 쓸 수 없습니다");
                        }
                    }
                }
            }

            String posText(const Pos& pos) const {
                return unit_->files[pos.file].path + "(" + String::number(pos.line) + "," + String::number(pos.column) + ")";
            }

            /// 이름 → 타입. scope 는 안쪽 using 을 찾을 선언(없으면 nullptr). 별칭은 따라가 힌트를 합칩니다(둘 다 있으면 오류).
            void resolveType(TypeRef* t, const Decl* scope, uint32_t depth) {
                if (t->kind != TypeRef::Kind::UNRESOLVED) { return; }
                if (depth > 32) {
                    error(t->pos, "using 이 서로를 가리킵니다");
                    t->kind = TypeRef::Kind::BUILTIN;
                    return;
                }
                const Alias* alias = nullptr;
                if (scope) {
                    for (const Alias& a : scope->aliases) {
                        if (a.name == t->name.view()) { alias = &a; }
                    }
                }
                if (!alias) {
                    for (const SourceFile& f : unit_->files) {
                        if (!visible(t->pos.file, f.unit)) { continue; }
                        for (const Alias& a : f.aliases) {
                            if (a.name == t->name.view()) { alias = &a; }
                        }
                    }
                }
                if (alias) {
                    // 별칭이 이미 풀렸으면 그 결과를, 아니면(맨 위 using 끼리) 여기서 풉니다
                    TypeRef target;
                    target.kind = alias->type.kind;
                    target.builtin = alias->type.builtin;
                    target.decl = alias->type.decl;
                    target.name = alias->type.name.clone();
                    target.arg = alias->type.arg.clone();
                    target.cpp = alias->type.cpp.clone();
                    target.header = alias->type.header.clone();
                    target.pos = alias->type.pos;
                    target.hint = alias->type.hint;
                    target.sliderMin = alias->type.sliderMin.clone();
                    target.sliderMax = alias->type.sliderMax.clone();
                    target.sliderStep = alias->type.sliderStep.clone();
                    // 별칭이 가리키는 이름은 별칭이 적힌 자리(안쪽이면 그 선언, 맨 위면 맨 위)에서 풉니다
                    const bool inner = scope && alias >= scope->aliases.begin() && alias < scope->aliases.end();
                    resolveType(&target, inner ? scope : nullptr, depth + 1);
                    if (t->hint != Hint::NONE && target.hint != Hint::NONE) {
                        error(t->pos, String("'") + t->name.view() + "' 는 이미 UI 힌트를 담은 using 입니다(힌트는 하나만)");
                    }
                    t->kind = target.kind;
                    t->builtin = target.builtin;
                    t->decl = target.decl;
                    t->cpp = std::move(target.cpp);
                    t->header = std::move(target.header);
                    if (t->hint == Hint::NONE) {
                        t->hint = target.hint;
                        t->sliderMin = std::move(target.sliderMin);
                        t->sliderMax = std::move(target.sliderMax);
                        t->sliderStep = std::move(target.sliderStep);
                    }
                    return;
                }
                for (uint32_t i = 0; i < unit_->decls.size(); ++i) {
                    const Decl& d = unit_->decls[i];
                    if (d.name != t->name.view()) { continue; }
                    const uint32_t declUnit = unit_->files[d.pos.file].unit;
                    if (!visible(t->pos.file, declUnit)) {
                        error(t->pos, String("'") + t->name.view() + "' 는 단위 '" + unit_->buildUnits[declUnit].name.view() +
                                      "' 의 것인데 이 단위가 참조하지 않아 보이지 않습니다(프로젝트 파일 refs)");
                        t->kind = TypeRef::Kind::BUILTIN;
                        return;
                    }
                    if (d.kind == Decl::Kind::PART) {
                        error(t->pos, String("부품 '") + d.name.view() + "' 는 칸 타입이 될 수 없습니다(노드를 가리키려면 Entity)");
                        t->kind = TypeRef::Kind::BUILTIN;
                        return;
                    }
                    t->kind = d.kind == Decl::Kind::ENUM ? TypeRef::Kind::ENUM : TypeRef::Kind::STRUCT;
                    t->decl = i;
                    return;
                }
                for (uint8_t b = 0; b < 10; ++b) {
                    if (t->name == StringView(BUILTIN_NAMES[b])) {
                        t->kind = TypeRef::Kind::BUILTIN;
                        t->builtin = Builtin(b);
                        return;
                    }
                }
                // C++ 타입(스텁 — 보이는 단위 C++·use 한 모듈)
                if (const StubType* c = findCpp(t->pos.file, t->name)) {
                    if (c->isTemplate) {
                        if (t->name != StringView(ASSET_REF) || t->arg.empty()) {
                            error(t->pos, String("C++ 템플릿은 yr::AssetRef<T> 만 씁니다('") + t->name.view() + "')");
                            t->kind = TypeRef::Kind::BUILTIN;
                            return;
                        }
                        const StubType* a = findCpp(t->pos.file, t->arg);
                        if (!a || a->isTemplate || (a->kind != StringView("class") && a->kind != StringView("struct"))) {
                            error(t->pos, String("yr::AssetRef 의 인자 '") + t->arg.view() + "' 가 보이는 C++ class·struct 가 아닙니다(use asset; 또는 단위 C++)");
                            t->kind = TypeRef::Kind::BUILTIN;
                            return;
                        }
                        t->kind = TypeRef::Kind::ASSET;
                        t->cpp = a->name.clone();
                        t->header = a->header.clone();
                        return;
                    }
                    if (!t->arg.empty()) {
                        error(t->pos, String("'") + t->name.view() + "' 는 템플릿이 아닙니다");
                        t->kind = TypeRef::Kind::BUILTIN;
                        return;
                    }
                    t->kind = TypeRef::Kind::CPP;
                    t->cpp = c->name.clone();
                    t->header = c->header.clone();
                    return;
                }
                error(t->pos, String("모르는 타입 '") + t->name.view() + "'(칸 타입: bool·int32_t·uint32_t·float·vec2·vec3·vec4·quat·String·Entity·스크립트 enum·struct)");
                t->kind = TypeRef::Kind::BUILTIN;
            }

            void resolveAliasType(Alias* a, const Decl* scope, uint32_t depth) {
                resolveType(&a->type, scope, depth);
                checkHint(a->type);
            }

            /// 힌트 짝(yr_ui_hint.h 의 UiHintFits 와 같은 규칙 — 생성 C++ 에서도 static_assert 로 한 번 더 걸림).
            void checkHint(const TypeRef& t) {
                if (t.hint == Hint::NONE) { return; }
                const bool num = t.kind == TypeRef::Kind::BUILTIN &&
                                 (t.builtin == Builtin::INT32 || t.builtin == Builtin::UINT32 || t.builtin == Builtin::FLOAT);
                const bool vec = t.kind == TypeRef::Kind::BUILTIN &&
                                 (t.builtin == Builtin::VEC2 || t.builtin == Builtin::VEC3 || t.builtin == Builtin::VEC4);
                bool fits = false;
                if (t.hint == Hint::SLIDER) { fits = num; }
                else if (t.hint == Hint::INPUT) { fits = num || vec; }
                else if (t.hint == Hint::CHECK) { fits = t.kind == TypeRef::Kind::BUILTIN && t.builtin == Builtin::BOOL; }
                else if (t.hint == Hint::DROPDOWN) { fits = t.kind == TypeRef::Kind::ENUM; }
                else if (t.hint == Hint::TEXT) { fits = t.kind == TypeRef::Kind::BUILTIN && t.builtin == Builtin::STRING; }
                else if (t.hint == Hint::COLOR) { fits = t.kind == TypeRef::Kind::BUILTIN && t.builtin == Builtin::VEC4; }
                if (!fits) {
                    error(t.pos, "UI 힌트가 타입에 맞지 않습니다(slider: int32_t·uint32_t·float, input: 수·vec2~4, check: bool, dropdown: enum, "
                                 "text: String, color: vec4)");
                }
            }

            /// 초깃값이 타입에 맞는지.
            void checkInit(const Member& m) {
                const Init& in = m.init;
                if (in.kind == Init::Kind::NONE) { return; }
                const TypeRef& t = m.type;
                auto isInteger = [](const String& s) {
                    for (size_t k = 0; k < s.size(); ++k) {
                        if (s[k] == '.' || s[k] == 'e' || s[k] == 'E') { return false; }
                    }
                    return true;
                };
                if (t.kind == TypeRef::Kind::STRUCT) {
                    error(in.pos, "struct 칸에는 초깃값을 적지 않습니다(struct 의 멤버 초깃값을 씁니다)");
                    return;
                }
                if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) {
                    error(in.pos, "C++ 타입·애셋 칸에는 초깃값을 적지 않습니다(기본 생성)");
                    return;
                }
                if (t.kind == TypeRef::Kind::ENUM) {
                    const Decl& e = unit_->decls[t.decl];
                    bool found = false;
                    if (in.kind == Init::Kind::IDENT) {
                        for (const EnumValue& v : e.values) { found = found || v.name == in.items[0].view(); }
                    }
                    if (!found) { error(in.pos, String("'") + e.name.view() + "' 의 값 이름이 와야 합니다"); }
                    return;
                }
                if (t.kind != TypeRef::Kind::BUILTIN) { return; }
                bool fits = false;
                if (t.builtin == Builtin::BOOL) { fits = in.kind == Init::Kind::BOOL; }
                else if (t.builtin == Builtin::INT32) { fits = in.kind == Init::Kind::NUMBER && isInteger(in.items[0]); }
                else if (t.builtin == Builtin::UINT32) { fits = in.kind == Init::Kind::NUMBER && isInteger(in.items[0]) && in.items[0][0] != '-'; }
                else if (t.builtin == Builtin::FLOAT) { fits = in.kind == Init::Kind::NUMBER; }
                else if (t.builtin == Builtin::VEC2) { fits = in.kind == Init::Kind::LIST && in.items.size() == 2; }
                else if (t.builtin == Builtin::VEC3) { fits = in.kind == Init::Kind::LIST && in.items.size() == 3; }
                else if (t.builtin == Builtin::VEC4 || t.builtin == Builtin::QUAT) { fits = in.kind == Init::Kind::LIST && in.items.size() == 4; }
                else if (t.builtin == Builtin::STRING) { fits = in.kind == Init::Kind::STRING; }
                else if (t.builtin == Builtin::ENTITY) {
                    error(in.pos, "Entity 칸에는 초깃값을 적지 않습니다(빈 핸들로 시작, 장 파일이 노드를 가리킴)");
                    return;
                }
                if (!fits) { error(in.pos, String("초깃값이 '") + builtinName(t.builtin) + "' 에 맞지 않습니다"); }
            }

            /// enum 값: 적힌 값은 정수(밑 타입 범위 안), 없으면 앞 값 + 1(첫 값은 0).
            void resolveEnumValues(Decl* d) {
                int64_t nextValue = 0;
                for (EnumValue& v : d->values) {
                    if (!v.written.empty()) {
                        for (size_t k = 0; k < v.written.size(); ++k) {
                            if (v.written[k] == '.' || v.written[k] == 'e' || v.written[k] == 'E') {
                                error(v.pos, "enum 값은 정수입니다");
                                break;
                            }
                        }
                        v.value = std::strtoll(v.written.cStr(), nullptr, 10);
                    }
                    else { v.value = nextValue; }
                    nextValue = v.value + 1;
                    int64_t lo = INT32_MIN, hi = INT32_MAX;   // NONE = int
                    if (d->underlying == IntType::INT8) { lo = -128; hi = 127; }
                    else if (d->underlying == IntType::UINT8) { lo = 0; hi = 255; }
                    else if (d->underlying == IntType::INT16) { lo = -32768; hi = 32767; }
                    else if (d->underlying == IntType::UINT16) { lo = 0; hi = 65535; }
                    else if (d->underlying == IntType::UINT32) { lo = 0; hi = int64_t(UINT32_MAX); }
                    else if (d->underlying == IntType::INT64) { lo = INT64_MIN; hi = INT64_MAX; }
                    else if (d->underlying == IntType::UINT64) { lo = 0; hi = INT64_MAX; }   // 장 칸 값은 int64_t 로 오감
                    if (v.value < lo || v.value > hi) { error(v.pos, "enum 값이 밑 타입 범위를 벗어납니다"); }
                }
            }

            /// struct 끼리 값으로 서로를 품는 순환(C++ 에서도 불가).
            void checkCycles() {
                // 0 = 안 봄, 1 = 보는 중, 2 = 끝
                Array<uint8_t> state;
                state.resize(unit_->decls.size(), uint8_t(0));
                for (uint32_t i = 0; i < unit_->decls.size(); ++i) { visit(i, &state); }
            }
            bool visit(uint32_t i, Array<uint8_t>* state) {
                if ((*state)[i] == 2) { return true; }
                if ((*state)[i] == 1) { return false; }
                (*state)[i] = 1;
                const Decl& d = unit_->decls[i];
                for (const Member& m : d.members) {
                    if (m.type.kind != TypeRef::Kind::STRUCT) { continue; }
                    if (!visit(m.type.decl, state)) {
                        if ((*state)[i] == 1) {
                            error(m.pos, String("'") + d.name.view() + "' 가 값으로 자기 자신을 품습니다(struct 순환 — 노드를 가리키려면 Entity)");
                        }
                        (*state)[i] = 2;
                        return true;   // 같은 순환을 한 번만 알림
                    }
                }
                (*state)[i] = 2;
                return true;
            }

            /// 부품의 펼친 칸 이름(옛 이름 포함)이 겹치지 않는지, "type"·"node" 가 아닌지(등록표 규칙을 빌드 때).
            void checkFieldNames(const Decl& part) {
                Array<String> names;
                Array<Pos> positions;
                collectNames(part, String(), &names, &positions);
                for (size_t a = 0; a < names.size(); ++a) {
                    if (names[a] == StringView("type") || names[a] == StringView("node")) {
                        error(positions[a], String("칸 이름 '") + names[a].view() + "' 는 장 파일이 쓰는 이름입니다");
                    }
                    for (size_t b = a + 1; b < names.size(); ++b) {
                        if (names[a] == names[b].view()) { error(positions[b], String("칸 이름 '") + names[b].view() + "' 가 겹칩니다(옛 이름 포함)"); }
                    }
                }
            }
            /// prefix 아래 칸들의 지금 이름과 옛 이름. 옛 이름은 바깥 옛·지금 이름 × 안쪽 옛·지금 이름의 짝(지금·지금 뺌).
            void collectNames(const Decl& d, const String& prefix, Array<String>* names, Array<Pos>* positions) {
                for (const Member& m : d.members) {
                    if (m.transient) { continue; }
                    if (m.type.kind == TypeRef::Kind::STRUCT) {
                        Array<String> inner;
                        Array<Pos> innerPos;
                        collectNames(unit_->decls[m.type.decl], String(), &inner, &innerPos);
                        for (size_t k = 0; k < inner.size(); ++k) {
                            names->pushBack(prefix + m.name.view() + "." + inner[k].view());
                            positions->pushBack(m.pos);
                            for (const String& o : m.oldNames) {
                                names->pushBack(prefix + o.view() + "." + inner[k].view());
                                positions->pushBack(m.pos);
                            }
                        }
                        continue;
                    }
                    names->pushBack(prefix + m.name.view());
                    positions->pushBack(m.pos);
                    for (const String& o : m.oldNames) {
                        names->pushBack(prefix + o.view());
                        positions->pushBack(m.pos);
                    }
                }
            }

            Unit* unit_;
            Array<Diag>* diags_;
            bool ok_ = true;
        };
    }

    bool parseFile(StringView text, StringView path, StringView rel, Unit* unit, Array<Diag>* diags, uint32_t buildUnit) {
        SourceFile src;
        src.unit = buildUnit;
        src.path = String(path);
        src.rel = String(rel);
        const uint32_t file = uint32_t(unit->files.size());
        Array<Decl> decls;
        Parser p(text, file, diags);
        const bool ok = p.run(&src, &decls);
        // 진단이 경로를 찾게 실패해도 파일은 넣음(선언은 넣지 않음)
        unit->files.pushBack(std::move(src));
        if (!ok) { return false; }
        for (Decl& d : decls) { unit->decls.pushBack(std::move(d)); }
        return true;
    }

    bool resolve(Unit* unit, Array<Diag>* diags) {
        Resolver r(unit, diags);
        return r.run();
    }

    String formatDiag(const Unit& unit, const Diag& d) {
        const StringView path = d.pos.file < unit.files.size() ? unit.files[d.pos.file].path.view() : StringView();
        return path + "(" + String::number(d.pos.line) + "," + String::number(d.pos.column) + "): error YRS: " + d.message.view();
    }

    const char* builtinName(Builtin b) {
        const uint8_t i = uint8_t(b);
        if (i < 10) { return BUILTIN_NAMES[i]; }
        return "?";
    }

    const char* intTypeName(IntType t) {
        const uint8_t i = uint8_t(t);
        if (i < 9) { return INT_TYPE_NAMES[i]; }
        return "";
    }
}
