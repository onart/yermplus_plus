#include "yr_script_front.h"

#include <cstdlib>
#include <cstring>
#include <utility>

namespace yrs {

    namespace {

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
        /// recover(LSP)면 오류를 적고 건너뛰어 계속 읽습니다 — 문은 블록 안에서, 멤버는 선언 안에서, 선언은 맨 위에서 다음 자리까지.
        class Parser {
        public:
            Parser(StringView text, uint32_t file, Unit* unit, Array<Diag>* diags, bool recover) : text_(text), file_(file), unit_(unit), diags_(diags), recover_(recover) {}

            bool run(SourceFile* src, Array<Decl>* decls) {
                Lexer lexer(text_, file_, diags_, recover_);
                if (!lexer.run(&tokens_)) { return false; }
                if (!runHead(src)) {
                    if (!recover_) { return false; }
                    skipTopLevel();
                }
                while (cur().kind != Token::Kind::END) {
                    if (runDecl(src, decls)) { continue; }
                    if (!recover_) { return false; }
                    skipTopLevel();
                }
                return true;
            }

        private:
            /// namespace·use 머리.
            bool runHead(SourceFile* src) {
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
                return true;
            }

            /// 맨 위 선언 하나(using·enum·struct·part·자유 함수).
            bool runDecl(SourceFile* src, Array<Decl>* decls) {
                {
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
                    else if (cur().kind == Token::Kind::IDENT && !isIdent("use")) {
                        // 파일 맨 위 자유 함수: 반환 타입 이름 (인자) 몸
                        Function f;
                        TypeRef ret;
                        f.line = cur().pos.line;
                        f.column = cur().pos.column;
                        f.file = file_;
                        if (!parseType(&ret) || !expectName(&f.name, "함수 이름")) { return false; }
                        if (!isPunct("(")) { return fail(cur().pos, "파일 맨 위에는 using·enum·struct·part 선언이나 함수가 옵니다"); }
                        if (ret.hint != Hint::NONE) { return fail(ret.pos, "반환 타입에는 UI 힌트를 붙이지 않습니다"); }
                        f.returnName = typeText(ret);
                        if (!parseFunctionRest(&f)) { return false; }
                        unit_->functions.pushBack(std::move(f));
                    }
                    else if (isIdent("use")) { return fail(cur().pos, "use 는 namespace 다음, 선언 앞에 씁니다"); }
                    else { return fail(cur().pos, "using·enum·struct·part 선언이 와야 합니다"); }
                }
                return true;
            }

            // ---------------------------------------------------------------- 복구(recover)
            /// 문·멤버 자리에서 건너뜀: 괄호 깊이 0 의 ';' 를 먹고 서거나, 깊이 0 의 '}'(먹지 않음)·끝에서 섭니다.
            void skipStatement() {
                int depth = 0;
                while (cur().kind != Token::Kind::END) {
                    if (cur().kind == Token::Kind::PUNCT) {
                        const StringView t = cur().text.view();
                        if (t == "{" || t == "(" || t == "[") { ++depth; }
                        else if (t == "}") {
                            if (depth == 0) { return; }
                            --depth;
                            // 깊이 0 으로 닫힌 블록(함수 몸·람다)은 문 하나의 끝
                            if (depth == 0) {
                                next();
                                return;
                            }
                        }
                        else if (t == ")" || t == "]") {
                            if (depth > 0) { --depth; }
                        }
                        else if (t == ";" && depth == 0) {
                            next();
                            return;
                        }
                    }
                    next();
                }
            }
            /// 맨 위에서 건너뜀: 한 토큰 이상 넘기고, 괄호 깊이 0 에서 using·enum·struct·part 나 끝에서 섭니다.
            void skipTopLevel() {
                int depth = 0;
                bool moved = false;
                while (cur().kind != Token::Kind::END) {
                    if (moved && depth == 0 && (isIdent("using") || isIdent("enum") || isIdent("struct") || isIdent("part"))) { return; }
                    if (cur().kind == Token::Kind::PUNCT) {
                        const StringView t = cur().text.view();
                        if (t == "{" || t == "(" || t == "[") { ++depth; }
                        else if ((t == "}" || t == ")" || t == "]") && depth > 0) { --depth; }
                    }
                    next();
                    moved = true;
                }
            }

            // ---------------------------------------------------------------- 토큰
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
                d->end = cur().pos;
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
                    if (cur().kind == Token::Kind::END) {
                        d->end = cur().pos;
                        fail(d->pos, "닫히지 않은 선언");
                        // 복구: 치는 중인 선언도 지금까지 읽은 멤버로 남김
                        return recover_;
                    }
                    if (parseMember(d)) { continue; }
                    if (!recover_) { return false; }
                    skipStatement();
                }
                d->end = cur().pos;
                next();
                return true;
            }

            /// 선언 안 멤버 하나(using·칸·메서드).
            bool parseMember(Decl* d) {
                {
                    if (isIdent("using")) {
                        Alias a;
                        if (!parseAlias(&a)) { return false; }
                        d->aliases.pushBack(std::move(a));
                        return true;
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
                    if (isPunct("(")) {
                        // 메서드·수명 훅(JIc)
                        if (m.transient || !m.oldNames.empty()) { return fail(m.pos, "꼬리표(@transient·@old)는 칸에만 붙습니다"); }
                        if (m.type.hint != Hint::NONE) { return fail(m.type.pos, "반환 타입에는 UI 힌트를 붙이지 않습니다"); }
                        Function f;
                        f.name = std::move(m.name);
                        f.returnName = typeText(m.type);
                        f.isPrivate = m.isPrivate;
                        f.line = m.pos.line;
                        f.column = m.pos.column;
                        f.file = file_;
                        if (!parseFunctionRest(&f)) { return false; }
                        d->methods.pushBack(uint32_t(unit_->functions.size()));
                        unit_->functions.pushBack(std::move(f));
                        return true;
                    }
                    if (isPunct("=")) {
                        next();
                        if (!parseInit(&m.init)) { return false; }
                    }
                    if (!expectPunct(";")) { return false; }
                    d->members.pushBack(std::move(m));
                }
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

            // ================================================================ 몸체(JIc)
            /// 타입 자리의 글(a::b::C 또는 a::b::C<d::E>).
            static String typeText(const TypeRef& t) { return t.arg.empty() ? t.name.clone() : t.name + "<" + t.arg.view() + ">"; }

            uint32_t newExpr(Expr::Kind kind, const Pos& pos) {
                Expr e;
                e.kind = kind;
                e.line = pos.line;
                e.column = pos.column;
                e.file = file_;
                unit_->exprs.pushBack(std::move(e));
                return uint32_t(unit_->exprs.size() - 1);
            }
            uint32_t newStmt(Stmt::Kind kind, const Pos& pos) {
                Stmt s;
                s.kind = kind;
                s.line = pos.line;
                s.column = pos.column;
                s.file = file_;
                unit_->stmts.pushBack(std::move(s));
                return uint32_t(unit_->stmts.size() - 1);
            }

            /// (인자) [const] { 몸 }
            bool parseFunctionRest(Function* f) {
                if (!parseParams(&f->params)) { return false; }
                if (isIdent("const")) {
                    f->isConst = true;
                    next();
                }
                return parseBlock(&f->body);
            }

            /// ( [T [&] 이름 (, …)] )
            bool parseParams(Array<Param>* params) {
                if (!expectPunct("(")) { return false; }
                while (!isPunct(")")) {
                    Param p;
                    p.line = cur().pos.line;
                    p.column = cur().pos.column;
                    TypeRef t;
                    if (!parseType(&t)) { return false; }
                    if (t.hint != Hint::NONE) { return fail(t.pos, "인자 타입에는 UI 힌트를 붙이지 않습니다"); }
                    p.typeName = typeText(t);
                    if (isPunct("&")) {
                        p.mutableRef = true;
                        next();
                    }
                    if (!expectName(&p.name, "인자 이름")) { return false; }
                    params->pushBack(std::move(p));
                    if (isPunct(",")) { next(); }
                    else if (!isPunct(")")) { return fail(cur().pos, "',' 나 ')' 가 와야 합니다"); }
                }
                next();
                return true;
            }

            bool parseBlock(uint32_t* out) {
                const Pos pos = cur().pos;
                if (!expectPunct("{")) { return false; }
                Array<uint32_t> list;
                bool closed = true;
                while (!isPunct("}")) {
                    if (cur().kind == Token::Kind::END) {
                        fail(pos, "닫히지 않은 몸 '{'");
                        if (!recover_) { return false; }
                        closed = false;
                        break;
                    }
                    uint32_t s = NONE;
                    if (parseStmt(&s)) {
                        list.pushBack(s);
                        continue;
                    }
                    if (!recover_) { return false; }
                    skipStatement();
                }
                const Pos end = cur().pos;
                if (closed) { next(); }
                *out = newStmt(Stmt::Kind::BLOCK, pos);
                unit_->stmts[*out].list = std::move(list);
                unit_->stmts[*out].endLine = end.line;
                unit_->stmts[*out].endColumn = end.column;
                return true;
            }

            /// 문 머리가 지역 선언인지: auto, 또는 (이름 (:: 이름)* [< 이름 (:: 이름)* >]) 뒤에 이름.
            bool isDeclStart() const {
                if (isIdent("auto")) { return true; }
                if (cur().kind != Token::Kind::IDENT) { return false; }
                static const char* const KEYWORDS[] = { "if", "else", "while", "for", "return", "break", "continue", "true", "false" };
                for (const char* k : KEYWORDS) {
                    if (cur().text == StringView(k)) { return false; }
                }
                size_t k = at_ + 1;
                auto is = [&](size_t i, const char* p) { return i < tokens_.size() && tokens_[i].kind == Token::Kind::PUNCT && tokens_[i].text == StringView(p); };
                auto ident = [&](size_t i) { return i < tokens_.size() && tokens_[i].kind == Token::Kind::IDENT; };
                while (is(k, "::") && ident(k + 1)) { k += 2; }
                if (is(k, "<")) {
                    ++k;
                    if (!ident(k)) { return false; }
                    ++k;
                    while (is(k, "::") && ident(k + 1)) { k += 2; }
                    if (!is(k, ">")) { return false; }
                    ++k;
                }
                return ident(k);
            }

            bool parseLocal(uint32_t* out) {
                const Pos pos = cur().pos;
                *out = newStmt(Stmt::Kind::LOCAL, pos);
                String typeName;
                if (isIdent("auto")) {
                    typeName = "auto";
                    next();
                }
                else {
                    TypeRef t;
                    if (!parseType(&t)) { return false; }
                    if (t.hint != Hint::NONE) { return fail(t.pos, "지역 변수에는 UI 힌트를 붙이지 않습니다"); }
                    typeName = typeText(t);
                }
                String name;
                if (!expectName(&name, "지역 변수 이름")) { return false; }
                uint32_t init = NONE;
                if (isPunct("=")) {
                    next();
                    if (!parseExpr(&init)) { return false; }
                }
                else if (typeName == StringView("auto")) { return fail(cur().pos, "auto 지역 변수에는 초깃값이 있어야 합니다"); }
                Stmt& s = unit_->stmts[*out];
                s.typeName = std::move(typeName);
                s.name = std::move(name);
                s.expr = init;
                return true;
            }

            bool parseStmt(uint32_t* out) {
                const Pos pos = cur().pos;
                if (isPunct("{")) { return parseBlock(out); }
                if (isIdent("if")) {
                    next();
                    uint32_t cond = NONE, body = NONE, other = NONE;
                    if (!expectPunct("(") || !parseExpr(&cond) || !expectPunct(")") || !parseStmt(&body)) { return false; }
                    if (isIdent("else")) {
                        next();
                        if (!parseStmt(&other)) { return false; }
                    }
                    *out = newStmt(Stmt::Kind::IF, pos);
                    unit_->stmts[*out].expr = cond;
                    unit_->stmts[*out].body = body;
                    unit_->stmts[*out].elseBody = other;
                    return true;
                }
                if (isIdent("while")) {
                    next();
                    uint32_t cond = NONE, body = NONE;
                    if (!expectPunct("(") || !parseExpr(&cond) || !expectPunct(")") || !parseStmt(&body)) { return false; }
                    *out = newStmt(Stmt::Kind::WHILE, pos);
                    unit_->stmts[*out].expr = cond;
                    unit_->stmts[*out].body = body;
                    return true;
                }
                if (isIdent("for")) {
                    next();
                    uint32_t init = NONE, cond = NONE, step = NONE, body = NONE;
                    if (!expectPunct("(")) { return false; }
                    if (!isPunct(";")) {
                        if (isDeclStart()) {
                            if (!parseLocal(&init)) { return false; }
                        }
                        else {
                            const Pos ip = cur().pos;
                            uint32_t e = NONE;
                            if (!parseExpr(&e)) { return false; }
                            init = newStmt(Stmt::Kind::EXPR, ip);
                            unit_->stmts[init].expr = e;
                        }
                    }
                    if (!expectPunct(";")) { return false; }
                    if (!isPunct(";") && !parseExpr(&cond)) { return false; }
                    if (!expectPunct(";")) { return false; }
                    if (!isPunct(")") && !parseExpr(&step)) { return false; }
                    if (!expectPunct(")") || !parseStmt(&body)) { return false; }
                    *out = newStmt(Stmt::Kind::FOR, pos);
                    Stmt& s = unit_->stmts[*out];
                    s.init = init;
                    s.expr = cond;
                    s.step = step;
                    s.body = body;
                    return true;
                }
                if (isIdent("return")) {
                    next();
                    uint32_t e = NONE;
                    if (!isPunct(";") && !parseExpr(&e)) { return false; }
                    if (!expectPunct(";")) { return false; }
                    *out = newStmt(Stmt::Kind::RETURN, pos);
                    unit_->stmts[*out].expr = e;
                    return true;
                }
                if (isIdent("break") || isIdent("continue")) {
                    const bool isBreak = isIdent("break");
                    next();
                    if (!expectPunct(";")) { return false; }
                    *out = newStmt(isBreak ? Stmt::Kind::BREAK : Stmt::Kind::CONTINUE, pos);
                    return true;
                }
                if (isIdent("switch")) { return fail(pos, "switch 는 아직 없습니다(if·else 를 쓰십시오)"); }
                if (isDeclStart()) {
                    if (!parseLocal(out)) { return false; }
                    return expectPunct(";");
                }
                uint32_t e = NONE;
                if (!parseExpr(&e) || !expectPunct(";")) { return false; }
                *out = newStmt(Stmt::Kind::EXPR, pos);
                unit_->stmts[*out].expr = e;
                return true;
            }

            // ---------------------------------------------------------------- 식(C 우선순위)
            bool parseExpr(uint32_t* out) { return parseAssign(out); }

            bool parseAssign(uint32_t* out) {
                if (!parseTernary(out)) { return false; }
                static const char* const OPS[] = { "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=" };
                for (const char* op : OPS) {
                    if (!isPunct(op)) { continue; }
                    const Pos pos = cur().pos;
                    next();
                    uint32_t rhs = NONE;
                    if (!parseAssign(&rhs)) { return false; }
                    const uint32_t e = newExpr(Expr::Kind::ASSIGN, pos);
                    unit_->exprs[e].text = op;
                    unit_->exprs[e].a = *out;
                    unit_->exprs[e].b = rhs;
                    *out = e;
                    return true;
                }
                return true;
            }

            bool parseTernary(uint32_t* out) {
                if (!parseBinary(1, out)) { return false; }
                if (!isPunct("?")) { return true; }
                const Pos pos = cur().pos;
                next();
                uint32_t yes = NONE, no = NONE;
                if (!parseAssign(&yes) || !expectPunct(":") || !parseTernary(&no)) { return false; }
                const uint32_t e = newExpr(Expr::Kind::TERNARY, pos);
                unit_->exprs[e].a = *out;
                unit_->exprs[e].b = yes;
                unit_->exprs[e].c = no;
                *out = e;
                return true;
            }

            /// 이항 연산자 우선순위(클수록 먼저). 0 이면 이항 연산자 아님.
            int precedence() const {
                if (cur().kind != Token::Kind::PUNCT) { return 0; }
                struct Op { const char* text; int level; };
                static const Op OPS[] = { { "||", 1 }, { "&&", 2 }, { "|", 3 }, { "^", 4 }, { "&", 5 }, { "==", 6 }, { "!=", 6 }, { "<", 7 }, { ">", 7 },
                                          { "<=", 7 }, { ">=", 7 }, { "<<", 8 }, { ">>", 8 }, { "+", 9 }, { "-", 9 }, { "*", 10 }, { "/", 10 }, { "%", 10 } };
                for (const Op& o : OPS) {
                    if (cur().text == StringView(o.text)) { return o.level; }
                }
                return 0;
            }

            bool parseBinary(int minLevel, uint32_t* out) {
                if (!parseUnary(out)) { return false; }
                for (;;) {
                    const int level = precedence();
                    if (level == 0 || level < minLevel) { return true; }
                    const Pos pos = cur().pos;
                    String op = cur().text.clone();
                    next();
                    uint32_t rhs = NONE;
                    if (!parseBinary(level + 1, &rhs)) { return false; }
                    const uint32_t e = newExpr(Expr::Kind::BINARY, pos);
                    unit_->exprs[e].text = std::move(op);
                    unit_->exprs[e].a = *out;
                    unit_->exprs[e].b = rhs;
                    *out = e;
                }
            }

            bool parseUnary(uint32_t* out) {
                static const char* const OPS[] = { "-", "!", "~", "++", "--" };
                for (const char* op : OPS) {
                    if (!isPunct(op)) { continue; }
                    const Pos pos = cur().pos;
                    next();
                    uint32_t operand = NONE;
                    if (!parseUnary(&operand)) { return false; }
                    const uint32_t e = newExpr(Expr::Kind::UNARY, pos);
                    unit_->exprs[e].text = op;
                    unit_->exprs[e].a = operand;
                    *out = e;
                    return true;
                }
                return parsePostfix(out);
            }

            bool parsePostfix(uint32_t* out) {
                if (!parsePrimary(out)) { return false; }
                for (;;) {
                    const Pos pos = cur().pos;
                    if (isPunct("(")) {
                        next();
                        Array<uint32_t> args;
                        while (!isPunct(")")) {
                            uint32_t arg = NONE;
                            if (!parseAssign(&arg)) { return false; }
                            args.pushBack(arg);
                            if (isPunct(",")) { next(); }
                            else if (!isPunct(")")) { return fail(cur().pos, "',' 나 ')' 가 와야 합니다"); }
                        }
                        next();
                        const uint32_t e = newExpr(Expr::Kind::CALL, pos);
                        unit_->exprs[e].a = *out;
                        unit_->exprs[e].args = std::move(args);
                        *out = e;
                        continue;
                    }
                    if (isPunct(".")) {
                        next();
                        String name;
                        if (!expectIdent(&name, "멤버 이름")) { return false; }
                        const uint32_t e = newExpr(Expr::Kind::MEMBER, pos);
                        unit_->exprs[e].a = *out;
                        // 부품 꺼내기 템플릿 인자: .getComponent<T>( · .addComponent<T>( · .removeComponent<T>(
                        const bool templ = name == StringView("getComponent") || name == StringView("addComponent") || name == StringView("removeComponent");
                        unit_->exprs[e].text = std::move(name);
                        *out = e;
                        if (templ && isPunct("<")) {
                            next();
                            String arg;
                            if (!expectQualified(&arg, "부품 타입 이름") || !expectPunct(">")) { return false; }
                            if (!isPunct("(")) { return fail(cur().pos, "'(' 가 와야 합니다"); }
                            next();
                            if (!expectPunct(")")) { return false; }
                            const uint32_t call = newExpr(Expr::Kind::CALL, pos);
                            unit_->exprs[call].a = *out;
                            unit_->exprs[call].typeArg = std::move(arg);
                            *out = call;
                        }
                        continue;
                    }
                    if (isPunct("++") || isPunct("--")) {
                        const uint32_t e = newExpr(Expr::Kind::POSTFIX, pos);
                        unit_->exprs[e].text = cur().text.clone();
                        unit_->exprs[e].a = *out;
                        next();
                        *out = e;
                        continue;
                    }
                    return true;
                }
            }

            bool parsePrimary(uint32_t* out) {
                const Pos pos = cur().pos;
                if (cur().kind == Token::Kind::NUMBER) {
                    *out = newExpr(Expr::Kind::NUMBER, pos);
                    unit_->exprs[*out].text = cur().text.clone();
                    next();
                    return true;
                }
                if (cur().kind == Token::Kind::STRING) {
                    *out = newExpr(Expr::Kind::STRING, pos);
                    unit_->exprs[*out].text = cur().text.clone();
                    next();
                    return true;
                }
                if (isIdent("true") || isIdent("false")) {
                    *out = newExpr(Expr::Kind::BOOL, pos);
                    unit_->exprs[*out].text = cur().text.clone();
                    next();
                    return true;
                }
                if (cur().kind == Token::Kind::IDENT) {
                    String name;
                    if (!expectQualified(&name, "이름")) { return false; }
                    *out = newExpr(Expr::Kind::NAME, pos);
                    unit_->exprs[*out].text = std::move(name);
                    return true;
                }
                if (isPunct("(")) {
                    next();
                    return parseExpr(out) && expectPunct(")");
                }
                if (isPunct("[")) { return parseLambda(out); }
                return fail(pos, "식이 와야 합니다");
            }

            /// [잡기] (인자) [-> T] { 몸 }
            bool parseLambda(uint32_t* out) {
                const Pos pos = cur().pos;
                next();
                Lambda l;
                l.line = pos.line;
                l.column = pos.column;
                l.file = file_;
                while (!isPunct("]")) {
                    if (isPunct("&") || isPunct("=")) { return fail(cur().pos, "참조 잡기·몽땅 잡기는 없습니다 — 잡을 이름을 하나씩 적으십시오([x, y = clone(z)])"); }
                    if (isIdent("this")) { return fail(cur().pos, "this 는 잡지 않습니다 — 칸은 값으로 꺼내 잡으십시오([s = speed])"); }
                    Capture c;
                    c.line = cur().pos.line;
                    c.column = cur().pos.column;
                    if (!expectName(&c.name, "잡을 이름")) { return false; }
                    if (isPunct("=")) {
                        next();
                        if (!parseAssign(&c.init)) { return false; }
                    }
                    l.captures.pushBack(std::move(c));
                    if (isPunct(",")) { next(); }
                    else if (!isPunct("]")) { return fail(cur().pos, "',' 나 ']' 가 와야 합니다"); }
                }
                next();
                if (!parseParams(&l.params)) { return false; }
                if (isPunct("->")) {
                    next();
                    TypeRef t;
                    if (!parseType(&t)) { return false; }
                    l.returnName = typeText(t);
                }
                if (!parseBlock(&l.body)) { return false; }
                *out = newExpr(Expr::Kind::LAMBDA, pos);
                unit_->exprs[*out].a = uint32_t(unit_->lambdas.size());
                unit_->lambdas.pushBack(std::move(l));
                return true;
            }

            StringView text_;
            uint32_t file_;
            Unit* unit_;
            Array<Diag>* diags_;
            bool recover_;
            Array<Token> tokens_;
            size_t at_ = 0;
        };

        /// 이름 풀기·검사. 오류는 모아 적고(처음 몇 개만 보는 것보다 한 번에 다 고치게) 끝에 결과를 돌려줍니다.
        class Resolver {
        public:
            Resolver(Unit* unit, Array<Diag>* diags) : unit_(unit), diags_(diags) {}

            /// 몸체 검사가 쓰는 이름 풀기(지역·인자·반환 타입 — 선언과 같은 규칙: 안쪽 using·맨 위 using·보이는 선언·기본·스텁 C++).
            bool resolveOne(TypeRef* t, uint32_t scopeDecl) {
                resolveType(t, scopeDecl == NONE ? nullptr : &unit_->decls[scopeDecl], 0);
                return ok_;
            }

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
                        // 타입이 안 풀리면 자리 메움 타입(bool)이라 힌트·초깃값 검사는 엉뚱한 오류만 더함 — 건너뜀
                        const size_t before = diags_->size();
                        resolveType(&m.type, &d, 0);
                        if (diags_->size() != before) { continue; }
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
                // use 하지 않은 엔진 모듈에 있는 C++ 타입이면 그 모듈을 짚음(언어 서버는 모든 모듈을 보여 주므로 빠진 use 가 흔함)
                for (const Stub& s : unit_->stubs) {
                    if (stubUnit(s) >= 0) { continue; }
                    for (const StubType& st : s.types) {
                        if (st.name != t->name.view()) { continue; }
                        error(t->pos, String("C++ 타입 '") + t->name.view() + "' 은 엔진 모듈 '" + s.name.view() + "' 에 있습니다 — 파일 위에 use " + s.name.view() + "; 를 붙이십시오");
                        t->kind = TypeRef::Kind::BUILTIN;
                        return;
                    }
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

    bool Lexer::fail(const Pos& pos, StringView message) {
        Diag d;
        d.pos = pos;
        d.message = String(message);
        diags_->pushBack(std::move(d));
        return false;
    }

    bool Lexer::run(Array<Token>* tokens) {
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
                if (i >= n) {
                    if (!recover_) { return fail(at, "닫히지 않은 /* 주석"); }
                    fail(at, "닫히지 않은 /* 주석");
                    break;
                }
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
                    if (i >= n || !isDigit(text_[i])) {
                        fail(t.pos, "지수가 비었습니다");
                        if (!recover_) { return false; }
                    }
                    while (i < n && isDigit(text_[i])) { advance(1); }
                }
                if (i < n && (isIdentStart(text_[i]) || text_[i] == '.')) {
                    fail(t.pos, "수 뒤에 글자가 붙었습니다(접미사는 쓰지 않습니다)");
                    if (!recover_) { return false; }
                    while (i < n && (isIdentStart(text_[i]) || isDigit(text_[i]) || text_[i] == '.')) { advance(1); }
                }
                t.kind = Token::Kind::NUMBER;
                t.text = String(text_.data() + start, i - start);
            }
            else if (c == '"') {
                advance(1);
                const size_t start = i;
                while (i < n && text_[i] != '"' && text_[i] != '\n') {
                    if (text_[i] == '\\') {
                        if (i + 1 >= n || std::strchr("\"\\nt", text_[i + 1]) == nullptr) {
                            fail(t.pos, "글 안의 이스케이프는 \\\" \\\\ \\n \\t 만 씁니다");
                            if (!recover_) { return false; }
                        }
                        advance(2);
                    }
                    else { advance(1); }
                }
                const bool closed = i < n && text_[i] == '"';
                if (!closed) {
                    fail(t.pos, "닫히지 않은 글");
                    if (!recover_) { return false; }
                }
                t.kind = Token::Kind::STRING;
                t.text = String(text_.data() + start, i - start);
                if (closed) { advance(1); }
            }
            else {
                // 연산자: 긴 것부터(몸체 JIc). 선언 문법이 쓰는 < > 는 한 글자 그대로
                static const char* const MULTI[] = { "<<=", ">>=", "::", "==", "!=", "<=", ">=", "&&", "||", "++", "--", "+=", "-=", "*=", "/=",
                                                     "%=", "&=", "|=", "^=", "<<", ">>", "->" };
                size_t len = 0;
                for (const char* m : MULTI) {
                    const size_t ml = std::strlen(m);
                    if (len == 0 && i + ml <= n && std::strncmp(text_.data() + i, m, ml) == 0) { len = ml; }
                }
                if (len == 0 && std::strchr("{}()<>[];,=:@-+*/%!~?.&|^", c) != nullptr) { len = 1; }
                if (len == 0) {
                    fail(t.pos, "모르는 글자");
                    if (!recover_) { return false; }
                    // UTF-8 한 글자를 통째로 넘김
                    advance(1);
                    while (i < n && (uint8_t(text_[i]) & 0xC0) == 0x80) { advance(1); }
                    continue;
                }
                t.kind = Token::Kind::PUNCT;
                t.text = String(text_.data() + i, len);
                advance(len);
            }
            tokens->pushBack(std::move(t));
        }
        Token end;
        end.pos = Pos{ file_, line, column };
        tokens->pushBack(std::move(end));
        return true;
    }

    bool parseFile(StringView text, StringView path, StringView rel, Unit* unit, Array<Diag>* diags, uint32_t buildUnit, bool recover) {
        SourceFile src;
        src.unit = buildUnit;
        src.path = String(path);
        src.rel = String(rel);
        const uint32_t file = uint32_t(unit->files.size());
        Array<Decl> decls;
        // 실패하면 이 파일이 만든 몸체 마디를 되돌림
        const size_t functions = unit->functions.size(), lambdas = unit->lambdas.size(), stmts = unit->stmts.size(), exprs = unit->exprs.size();
        const size_t diagsBefore = diags->size();
        Parser p(text, file, unit, diags, recover);
        const bool ok = p.run(&src, &decls) && diags->size() == diagsBefore;
        // 진단이 경로를 찾게 실패해도 파일은 넣음(선언은 넣지 않음 — recover 면 읽어 낸 만큼 넣음)
        unit->files.pushBack(std::move(src));
        if (!ok && !recover) {
            while (unit->functions.size() > functions) { unit->functions.popBack(); }
            while (unit->lambdas.size() > lambdas) { unit->lambdas.popBack(); }
            while (unit->stmts.size() > stmts) { unit->stmts.popBack(); }
            while (unit->exprs.size() > exprs) { unit->exprs.popBack(); }
            return false;
        }
        for (Decl& d : decls) {
            const uint32_t index = uint32_t(unit->decls.size());
            for (uint32_t f : d.methods) {
                Function& fn = unit->functions[f];
                fn.owner = index;
                // 부품의 수명 훅(꼴은 검사가 봄)
                if (d.kind == Decl::Kind::PART) {
                    if (fn.name == StringView("update")) { fn.hook = Function::Hook::UPDATE; }
                    else if (fn.name == StringView("onReady")) { fn.hook = Function::Hook::ON_READY; }
                    else if (fn.name == StringView("onDestroy")) { fn.hook = Function::Hook::ON_DESTROY; }
                    else if (fn.name == StringView("onReload")) { fn.hook = Function::Hook::ON_RELOAD; }
                }
            }
            unit->decls.pushBack(std::move(d));
        }
        return ok;
    }

    bool resolve(Unit* unit, Array<Diag>* diags) {
        Resolver r(unit, diags);
        return r.run() && checkBodies(unit, diags);
    }

    bool resolveTypeName(Unit* unit, TypeRef* t, uint32_t scopeDecl, Array<Diag>* diags) {
        Resolver r(unit, diags);
        return r.resolveOne(t, scopeDecl);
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
