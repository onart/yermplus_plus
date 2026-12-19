#include "yr_scripting_emit.h"

#include <cstdio>
#include <cstdlib>

namespace yrs {

    const char* const REAP_NAMES[4] = { "SwapPop", "MarkCompact", "MarkOnly", "Compact" };

    namespace {

        const char* const HEAD = "// 생성 파일(tools/yr_scripting, spec-37 JIa~JIc) - 손으로 고치지 마십시오.\n";

        /// 선언의 C++ 온 이름(::ns::Name).
        String qualified(const Unit& unit, const Decl& d) {
            const String& ns = unit.files[d.pos.file].ns;
            return ns.empty() ? String("::") + d.name.view() : String("::") + ns.view() + "::" + d.name.view();
        }

        /// 타입의 C++ 이름(힌트는 지움).
        String cppType(const Unit& unit, const TypeRef& t) {
            if (t.kind == TypeRef::Kind::ENUM || t.kind == TypeRef::Kind::STRUCT) { return qualified(unit, unit.decls[t.decl]); }
            if (t.kind == TypeRef::Kind::CPP) { return String("::") + t.cpp.view(); }
            if (t.kind == TypeRef::Kind::ASSET) { return String("::yr::AssetRef<::") + t.cpp.view() + ">"; }
            if (t.builtin == Builtin::BOOL || t.builtin == Builtin::INT32 || t.builtin == Builtin::UINT32 || t.builtin == Builtin::FLOAT) {
                return String(builtinName(t.builtin));
            }
            return String("::yr::") + builtinName(t.builtin);
        }

        /// 수 글 → float 글(1 → 1.0f, 0.5 → 0.5f, 1e3 → 1e3f).
        String floatText(const String& s) {
            bool dot = false;
            for (size_t k = 0; k < s.size(); ++k) { dot = dot || s[k] == '.' || s[k] == 'e' || s[k] == 'E'; }
            return dot ? s + "f" : s + ".0f";
        }

        /// enum 값 글(int32 밖이면 LL).
        String enumValueText(int64_t v) {
            String s = String::number(static_cast<long long>(v));
            if (v < INT32_MIN || v > INT32_MAX) { s += "LL"; }
            return s;
        }

        /// 멤버 초깃값(= ... 또는 { ... }).
        String initText(const Unit& unit, const Member& m) {
            const Init& in = m.init;
            const TypeRef& t = m.type;
            if (in.kind == Init::Kind::NONE) {
                if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) { return String("{}"); }
                if (t.kind == TypeRef::Kind::BUILTIN && t.builtin == Builtin::ENTITY) { return String("{ nullptr }"); }
                return String("{}");
            }
            if (in.kind == Init::Kind::IDENT) { return String("= ") + qualified(unit, unit.decls[t.decl]) + "::" + in.items[0].view(); }
            if (in.kind == Init::Kind::BOOL) { return String("= ") + in.items[0].view(); }
            if (in.kind == Init::Kind::STRING) { return String("= \"") + in.items[0].view() + "\""; }
            if (in.kind == Init::Kind::NUMBER) {
                if (t.builtin == Builtin::FLOAT) { return String("= ") + floatText(in.items[0]); }
                if (t.builtin == Builtin::UINT32) { return String("= ") + in.items[0].view() + "u"; }
                return String("= ") + in.items[0].view();
            }
            if (in.kind == Init::Kind::LIST) {
                String s = "{ ";
                for (size_t k = 0; k < in.items.size(); ++k) {
                    if (k) { s += ", "; }
                    s += floatText(in.items[k]).view();
                }
                return s + " }";
            }
            return String("{}");
        }

        /// 칸 기술의 힌트 값(UiSlider{ … } 꼴).
        String hintValue(const TypeRef& t) {
            if (t.hint == Hint::SLIDER) {
                return String("UiSlider{ ") + floatText(t.sliderMin).view() + ", " + floatText(t.sliderMax).view() + ", " +
                       floatText(t.sliderStep.empty() ? String("0") : t.sliderStep.clone()).view() + " }";
            }
            if (t.hint == Hint::INPUT) { return String("UiInput{}"); }
            if (t.hint == Hint::CHECK) { return String("UiCheck{}"); }
            if (t.hint == Hint::DROPDOWN) { return String("UiDropdown{}"); }
            if (t.hint == Hint::TEXT) { return String("UiText{}"); }
            if (t.hint == Hint::COLOR) { return String("UiColor{}"); }
            return String();
        }

        /// 배치 글(해시 재료). struct 칸은 안쪽까지 펼침.
        void layoutText(const Unit& unit, const Decl& d, String* out) {
            for (const Member& m : d.members) {
                const TypeRef& t = m.type;
                if (t.kind == TypeRef::Kind::STRUCT) {
                    const Decl& s = unit.decls[t.decl];
                    *out += "struct ";
                    *out += s.name.view();
                    *out += "{";
                    layoutText(unit, s, out);
                    *out += "}";
                }
                else if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) {
                    *out += t.kind == TypeRef::Kind::CPP ? "cpp " : "asset ";
                    *out += t.cpp.view();
                }
                else if (t.kind == TypeRef::Kind::ENUM) {
                    const Decl& e = unit.decls[t.decl];
                    *out += "enum ";
                    *out += e.name.view();
                    *out += ":";
                    *out += intTypeName(e.underlying);
                }
                else { *out += builtinName(t.builtin); }
                *out += " ";
                *out += m.name.view();
                *out += ";";
            }
        }

        /// 파일 f 가 기대는 다른 파일들(멤버·using 의 타입이 다른 파일의 선언).
        void fileDeps(const Unit& unit, uint32_t f, Array<uint32_t>* deps) {
            auto add = [&](const TypeRef& t) {
                if (t.kind != TypeRef::Kind::ENUM && t.kind != TypeRef::Kind::STRUCT) { return; }
                const uint32_t g = unit.decls[t.decl].pos.file;
                if (g == f) { return; }
                for (uint32_t x : *deps) {
                    if (x == g) { return; }
                }
                deps->pushBack(g);
            };
            for (const Decl& d : unit.decls) {
                if (d.pos.file != f) { continue; }
                for (const Member& m : d.members) { add(m.type); }
                for (const Alias& a : d.aliases) { add(a.type); }
            }
        }

        /// 파일 안 선언 차례: enum 먼저(적힌 순), 그다음 struct·부품을 값으로 기대는 것이 먼저 오게.
        void declOrder(const Unit& unit, uint32_t f, Array<uint32_t>* order) {
            for (uint32_t i = 0; i < unit.decls.size(); ++i) {
                if (unit.decls[i].pos.file == f && unit.decls[i].kind == Decl::Kind::ENUM) { order->pushBack(i); }
            }
            Array<uint8_t> done;
            done.resize(unit.decls.size(), uint8_t(0));
            struct Visit {
                const Unit& unit;
                uint32_t f;
                Array<uint8_t>& done;
                Array<uint32_t>* order;
                void operator()(uint32_t i) {
                    if (done[i]) { return; }
                    done[i] = 1;
                    for (const Member& m : unit.decls[i].members) {
                        if (m.type.kind == TypeRef::Kind::STRUCT && unit.decls[m.type.decl].pos.file == f) { (*this)(m.type.decl); }
                    }
                    for (const Alias& a : unit.decls[i].aliases) {
                        if (a.type.kind == TypeRef::Kind::STRUCT && unit.decls[a.type.decl].pos.file == f) { (*this)(a.type.decl); }
                    }
                    order->pushBack(i);
                }
            };
            Visit visit{ unit, f, done, order };
            for (uint32_t i = 0; i < unit.decls.size(); ++i) {
                if (unit.decls[i].pos.file == f && unit.decls[i].kind != Decl::Kind::ENUM) { visit(i); }
            }
        }

        /// 칸 기술 줄을 모읍니다. chain 은 멤버 포인터 사슬, names 는 [지금 이름 앞, 옛 이름 앞들…](끝에 '.' 포함, 0 번이 지금).
        void fieldLines(const Unit& unit, const Decl& d, const String& owner, const Array<String>& chain, const Array<String>& names,
                        String* out) {
            for (const Member& m : d.members) {
                if (m.transient) { continue; }
                Array<String> link = chain.clone();
                link.pushBack(String("&") + owner.view() + "::" + m.name.view());
                // 이 멤버까지의 이름들: 앞 × (지금·옛) — 0 번은 지금·지금
                Array<String> here;
                for (const String& p : names) {
                    here.pushBack(p + m.name.view());
                    for (const String& o : m.oldNames) { here.pushBack(p + o.view()); }
                }
                const TypeRef& t = m.type;
                if (t.kind == TypeRef::Kind::STRUCT) {
                    Array<String> prefixes;
                    for (const String& h : here) { prefixes.pushBack(h + "."); }
                    const Decl& s = unit.decls[t.decl];
                    fieldLines(unit, s, qualified(unit, s), link, prefixes, out);
                    continue;
                }
                const bool nested = link.size() > 1;
                const bool isEnum = t.kind == TypeRef::Kind::ENUM;
                String call = "            StageRegistry::";
                call += nested ? (isEnum ? "nestedEnumField<" : "nestedField<") : (isEnum ? "enumField<" : "field<");
                for (size_t k = 0; k < link.size(); ++k) {
                    if (k) { call += ", "; }
                    call += link[k].view();
                }
                // 꼬리표 타입은 field·enumField 만 템플릿 인자로(중첩은 값으로 추론)
                if (!nested && t.hint != Hint::NONE) {
                    const String hv = hintValue(t);
                    call += ", ";
                    call += hv.view().substr(0, hv.view().find('{'));
                }
                call += ">(\"";
                call += here[0].view();
                call += "\"";
                if (isEnum) {
                    call += ", { ";
                    const Decl& e = unit.decls[t.decl];
                    for (size_t k = 0; k < e.values.size(); ++k) {
                        if (k) { call += ", "; }
                        call += "{ \"";
                        call += e.values[k].name.view();
                        call += "\", ";
                        call += enumValueText(e.values[k].value).view();
                        call += " }";
                    }
                    call += " }";
                }
                if (t.hint != Hint::NONE) {
                    call += ", ";
                    call += hintValue(t).view();
                }
                if (here.size() > 1) {
                    call += ", { ";
                    for (size_t k = 1; k < here.size(); ++k) {
                        if (k > 1) { call += ", "; }
                        call += "\"";
                        call += here[k].view();
                        call += "\"";
                    }
                    call += " }";
                }
                call += "),\n";
                *out += call.view();
            }
        }

        const PartMeta* findMeta(const Array<PartMeta>& meta, const String& name) {
            for (const PartMeta& m : meta) {
                if (m.name == name.view()) { return &m; }
            }
            return nullptr;
        }

        bool tyCheap(const Unit& unit, const Ty& t);
        /// struct 인데 비싼 칸이 있어 생성 clone() 이 필요한지(부품은 값으로 복사하지 않음).
        bool structNeedsClone(const Unit& unit, uint32_t decl) {
            if (unit.decls[decl].kind != Decl::Kind::STRUCT) { return false; }
            Ty t;
            t.kind = Ty::Kind::STRUCT;
            t.ref = decl;
            return !tyCheap(unit, t);
        }

        String periodText(uint32_t ms) { return ms == PERIOD_NEVER ? String("::yr::NEVER") : String::number(ms) + "u"; }

        // ================================================================ 몸체(JIc)
        bool tyCheap(const Unit& unit, const Ty& t) {
            switch (t.kind) {
                case Ty::Kind::INT_LITERAL:
                case Ty::Kind::ENUM:
                case Ty::Kind::HANDLE:
                case Ty::Kind::VOID: return true;
                case Ty::Kind::BUILTIN: return t.builtin != uint8_t(Builtin::STRING);
                case Ty::Kind::STRUCT: {
                    for (const Member& m : unit.decls[t.ref].members) {
                        if (m.type.kind == TypeRef::Kind::BUILTIN && m.type.builtin == Builtin::STRING) { return false; }
                        if (m.type.kind == TypeRef::Kind::CPP || m.type.kind == TypeRef::Kind::ASSET) { return false; }
                        if (m.type.kind == TypeRef::Kind::STRUCT) {
                            Ty inner;
                            inner.kind = Ty::Kind::STRUCT;
                            inner.ref = m.type.decl;
                            if (!tyCheap(unit, inner)) { return false; }
                        }
                    }
                    return true;
                }
                default: return false;
            }
        }

        String tyCpp(const Unit& unit, const Ty& t) {
            switch (t.kind) {
                case Ty::Kind::VOID: return String("void");
                case Ty::Kind::INT_LITERAL: return String("int32_t");
                case Ty::Kind::BUILTIN: {
                    const Builtin b = Builtin(t.builtin);
                    if (b == Builtin::BOOL || b == Builtin::INT32 || b == Builtin::UINT32 || b == Builtin::FLOAT) { return String(builtinName(b)); }
                    return String("::yr::") + builtinName(b);
                }
                case Ty::Kind::ENUM:
                case Ty::Kind::STRUCT:
                case Ty::Kind::PART: return qualified(unit, unit.decls[t.ref]);
                case Ty::Kind::CPP: return String("::") + t.cpp.view();
                case Ty::Kind::ASSET: return String("::yr::AssetRef<::") + t.cpp.view() + ">";
                default: return String("auto");
            }
        }

        /// 인자: 싼 타입은 값, 읽기 빌림은 const T&, 쓰기 빌림은 T&.
        String paramCpp(const Unit& unit, const Param& p) {
            const String type = tyCpp(unit, p.type);
            if (p.mutableRef) { return type + "& " + p.name.view(); }
            if (tyCheap(unit, p.type)) { return type + " " + p.name.view(); }
            return String("const ") + type.view() + "& " + p.name.view();
        }

        /// 함수 머리(선언은 이름만, 정의는 Owner::이름). 수명 훅은 엔진 꼴(update 는 size_t 나노초 — 몸 앞에서 float 초로).
        String signature(const Unit& unit, const Function& f, bool definition) {
            String s;
            const String owner = f.owner != NONE && definition ? qualified(unit, unit.decls[f.owner]) + "::" : String();
            if (f.hook != Function::Hook::NONE) {
                s = "void ";
                s += owner.view();
                s += f.name.view();
                s += "(";
                if (f.hook == Function::Hook::UPDATE) { s += "size_t yrs_dt, "; }
                s += "const ::yr::Entity& ";
                s += f.params[f.hook == Function::Hook::UPDATE ? 1 : 0].name.view();
                s += ")";
                return s;
            }
            // 정의는 뒤 반환 꼴: "int32_t ::n::f" 는 C++ 가 int32_t::n::f 로 읽음(반환 타입이 키워드 아닌 이름이면 — vec3·String·별칭 정수)
            s = definition ? String("auto ") : tyCpp(unit, f.returnType) + " ";
            s += owner.view();
            if (f.owner == NONE && definition) {
                const String& ns = unit.files[f.file].ns;
                s += ns.empty() ? String("::") : String("::") + ns.view() + "::";
            }
            s += f.name.view();
            s += "(";
            for (size_t k = 0; k < f.params.size(); ++k) {
                if (k) { s += ", "; }
                s += paramCpp(unit, f.params[k]).view();
            }
            s += ")";
            if (f.isConst) { s += " const"; }
            if (definition) { s += String(" -> ") + tyCpp(unit, f.returnType).view(); }
            return s;
        }

        /// 스텁의 C++ 타입을 정의한 헤더(넣는 꼴, 없으면 빈 글).
        String stubHeader(const Unit& unit, StringView cpp) {
            for (const Stub& st : unit.stubs) {
                for (const StubType& t : st.types) {
                    if (t.name == cpp) { return t.header.clone(); }
                }
            }
            return String();
        }

        /// <원본>.yrs.cpp 몸 굽기.
        class BodyEmitter {
        public:
            BodyEmitter(const Unit& unit, uint32_t file) : u_(unit), file_(file) {
                for (char c : unit.files[file].path) {
                    if (c == '\\') { path_ += '/'; }
                    else if (c == '"') { path_ += "\\\""; }
                    else { path_ += c; }
                }
            }

            void function(const Function& f, String* out) {
                lineOf(f.line, out);
                *out += signature(u_, f, true).view();
                *out += " {\n";
                if (f.hook == Function::Hook::UPDATE) {
                    *out += "    const float ";
                    *out += f.params[0].name.view();
                    *out += " = float(double(yrs_dt) * 1e-9);\n";
                }
                const Stmt& body = u_.stmts[f.body];
                for (uint32_t c : body.list) { stmt(c, 1, out); }
                *out += "}\n\n";
            }

        private:
            void lineOf(uint32_t line, String* out) {
                *out += "#line ";
                *out += String::number(line).view();
                *out += " \"";
                *out += path_.view();
                *out += "\"\n";
            }
            static void indent(int depth, String* out) {
                for (int k = 0; k < depth; ++k) { *out += "    "; }
            }

            /// 문 하나(#line 을 앞에).
            void stmt(uint32_t index, int depth, String* out) {
                const Stmt& s = u_.stmts[index];
                if (s.kind != Stmt::Kind::BLOCK) { lineOf(s.line, out); }
                indent(depth, out);
                switch (s.kind) {
                    case Stmt::Kind::BLOCK:
                        *out += "{\n";
                        for (uint32_t c : s.list) { stmt(c, depth + 1, out); }
                        indent(depth, out);
                        *out += "}\n";
                        return;
                    case Stmt::Kind::LOCAL:
                        *out += local(s).view();
                        *out += ";\n";
                        return;
                    case Stmt::Kind::EXPR:
                        *out += expr(s.expr).view();
                        *out += ";\n";
                        return;
                    case Stmt::Kind::IF:
                        *out += "if (";
                        *out += expr(s.expr).view();
                        *out += ") ";
                        body(s.body, depth, out);
                        if (s.elseBody != NONE) {
                            indent(depth, out);
                            *out += "else ";
                            body(s.elseBody, depth, out);
                        }
                        return;
                    case Stmt::Kind::WHILE:
                        *out += "while (";
                        *out += expr(s.expr).view();
                        *out += ") ";
                        body(s.body, depth, out);
                        return;
                    case Stmt::Kind::FOR:
                        *out += "for (";
                        if (s.init != NONE) {
                            const Stmt& init = u_.stmts[s.init];
                            *out += init.kind == Stmt::Kind::LOCAL ? local(init).view() : expr(init.expr).view();
                        }
                        *out += "; ";
                        if (s.expr != NONE) { *out += expr(s.expr).view(); }
                        *out += "; ";
                        if (s.step != NONE) { *out += expr(s.step).view(); }
                        *out += ") ";
                        body(s.body, depth, out);
                        return;
                    case Stmt::Kind::RETURN:
                        *out += "return";
                        if (s.expr != NONE) {
                            *out += " ";
                            *out += expr(s.expr).view();
                        }
                        *out += ";\n";
                        return;
                    case Stmt::Kind::BREAK: *out += "break;\n"; return;
                    case Stmt::Kind::CONTINUE: *out += "continue;\n"; return;
                }
            }

            /// if·while·for 몸: 늘 중괄호로.
            void body(uint32_t index, int depth, String* out) {
                const Stmt& s = u_.stmts[index];
                *out += "{\n";
                if (s.kind == Stmt::Kind::BLOCK) {
                    for (uint32_t c : s.list) { stmt(c, depth + 1, out); }
                }
                else { stmt(index, depth + 1, out); }
                indent(depth, out);
                *out += "}\n";
            }

            String local(const Stmt& s) {
                String o = s.typeName == StringView("auto") ? String("auto") : tyCpp(u_, s.type);
                o += " ";
                o += s.name.view();
                if (s.expr != NONE) {
                    o += " = ";
                    o += expr(s.expr).view();
                }
                else if (s.type.kind == Ty::Kind::BUILTIN && s.type.builtin == uint8_t(Builtin::ENTITY)) { o += "{ nullptr }"; }
                else { o += "{}"; }
                return o;
            }

            String expr(uint32_t index) {
                const Expr& x = u_.exprs[index];
                switch (x.kind) {
                    case Expr::Kind::NUMBER: {
                        if (x.asFloat) { return floatText(x.text); }
                        if (x.type.kind == Ty::Kind::BUILTIN && x.type.builtin == uint8_t(Builtin::UINT32)) { return x.text + "u"; }
                        return x.text.clone();
                    }
                    case Expr::Kind::BOOL: return x.text.clone();
                    case Expr::Kind::STRING: return String("\"") + x.text.view() + "\"";
                    case Expr::Kind::NAME: return name(x);
                    case Expr::Kind::MEMBER:
                        if (x.deref) { return String("::yr::scripting::deref(") + expr(x.a).view() + ")." + x.text.view(); }
                        return expr(x.a) + "." + x.text.view();
                    case Expr::Kind::CALL: return call(x);
                    case Expr::Kind::UNARY: {
                        // 언어 정의 의미(spec-51): int32_t 의 - ++ -- 는 감기
                        const char* h = intKind(u_.exprs[x.a].type) != 1 ? nullptr : x.text == StringView("-") ? "neg" : x.text == StringView("++") ? "inc"
                                                                                       : x.text == StringView("--") ? "dec" : nullptr;
                        if (h) { return String("::yr::scripting::") + h + "(" + expr(x.a).view() + ")"; }
                        return String("(") + x.text.view() + expr(x.a).view() + ")";
                    }
                    case Expr::Kind::POSTFIX:
                        if (intKind(u_.exprs[x.a].type) == 1) {
                            return String("::yr::scripting::") + (x.text == StringView("++") ? "postInc(" : "postDec(") + expr(x.a).view() + ")";
                        }
                        return String("(") + expr(x.a).view() + x.text.view() + ")";
                    case Expr::Kind::BINARY: {
                        if (const char* h = intHelper(u_.exprs[x.a].type, x.text.view())) {
                            return String("::yr::scripting::") + h + "(" + expr(x.a).view() + ", " + expr(x.b).view() + ")";
                        }
                        // quat * vec3 = 회전(yr::quat 에는 그 연산자가 없고 rotate 가 있음 — 해석 VM 의 QROT 와 같은 코드)
                        const Ty& lt = u_.exprs[x.a].type;
                        const Ty& rt = u_.exprs[x.b].type;
                        if (x.text == StringView("*") && lt.kind == Ty::Kind::BUILTIN && lt.builtin == uint8_t(Builtin::QUAT) && rt.kind == Ty::Kind::BUILTIN &&
                            rt.builtin == uint8_t(Builtin::VEC3)) {
                            return String("(") + expr(x.a).view() + ").rotate(" + expr(x.b).view() + ")";
                        }
                        return String("(") + expr(x.a).view() + " " + x.text.view() + " " + expr(x.b).view() + ")";
                    }
                    case Expr::Kind::ASSIGN: {
                        if (x.text.size() >= 2 && x.text != StringView("==")) {
                            if (const char* h = intHelper(u_.exprs[x.a].type, x.text.view().substr(0, x.text.size() - 1))) {
                                return String("::yr::scripting::") + h + "To(" + expr(x.a).view() + ", " + expr(x.b).view() + ")";
                            }
                        }
                        return expr(x.a) + " " + x.text.view() + " " + expr(x.b).view();
                    }
                    case Expr::Kind::TERNARY: return String("(") + expr(x.a).view() + " ? " + expr(x.b).view() + " : " + expr(x.c).view() + ")";
                    case Expr::Kind::LAMBDA: return lambda(u_.lambdas[x.a]);
                }
                return String();
            }

            /// 정수 연산 꼴: 1 = int32_t(정수 글자도), 2 = uint32_t, 0 = 그 밖.
            static int intKind(const Ty& t) {
                if (t.kind == Ty::Kind::INT_LITERAL) { return 1; }
                if (t.kind != Ty::Kind::BUILTIN) { return 0; }
                return t.builtin == uint8_t(Builtin::INT32) ? 1 : t.builtin == uint8_t(Builtin::UINT32) ? 2 : 0;
            }
            /// 의미가 C++ 와 다를 수 있는 정수 이항 연산의 도움 함수 이름(yr_scripting.h), 아니면 nullptr — 왼쪽 피연산자 타입으로 고름.
            /// int32_t: + - * / % << >>(넘침·0 나눗셈·MIN/-1·시프트 수·음수 시프트), uint32_t: / % << >>(0 나눗셈·시프트 수).
            static const char* intHelper(const Ty& left, StringView op) {
                const int k = intKind(left);
                if (k == 0) { return nullptr; }
                if (op == StringView("/")) { return "div"; }
                if (op == StringView("%")) { return "mod"; }
                if (op == StringView("<<")) { return "shl"; }
                if (op == StringView(">>")) { return "shr"; }
                if (k == 2) { return nullptr; }
                if (op == StringView("+")) { return "add"; }
                if (op == StringView("-")) { return "sub"; }
                if (op == StringView("*")) { return "mul"; }
                return nullptr;
            }

            String name(const Expr& x) {
                switch (x.ref) {
                    case Expr::Ref::LOCAL:
                    case Expr::Ref::PARAM:
                    case Expr::Ref::CAPTURE:
                    case Expr::Ref::FIELD:
                        return x.move ? String("std::move(") + x.text.view() + ")" : x.text.clone();
                    case Expr::Ref::ENUM_VALUE: {
                        const StringView t = x.text.view();
                        const size_t sep = t.rfind(StringView("::"));
                        return qualified(u_, u_.decls[x.a]) + "::" + (sep == StringView::NPOS ? t : t.substr(sep + 2));
                    }
                    case Expr::Ref::FUNCTION: {
                        // 자유 함수: 그 파일의 namespace
                        for (const Function& f : u_.functions) {
                            if (f.owner == NONE && f.name == x.text.view()) {
                                const String& ns = u_.files[f.file].ns;
                                return ns.empty() ? String("::") + x.text.view() : String("::") + ns.view() + "::" + x.text.view();
                            }
                        }
                        return x.text.clone();
                    }
                    case Expr::Ref::CPP_FUNCTION: return String("::") + x.text.view();
                    default: return x.text.clone();
                }
            }

            String call(const Expr& x) {
                const Expr& callee = u_.exprs[x.a];
                String args;
                for (size_t k = 0; k < x.args.size(); ++k) {
                    if (k) { args += ", "; }
                    args += expr(x.args[k]).view();
                }
                if (callee.kind == Expr::Kind::NAME && callee.ref == Expr::Ref::BUILTIN_TYPE) {
                    const Builtin b = Builtin(callee.type.builtin);
                    // float → 정수는 자름 + 포화·NaN → 0(spec-51 언어 정의 의미)
                    if ((b == Builtin::INT32 || b == Builtin::UINT32) && x.args.size() == 1) {
                        const Ty& from = u_.exprs[x.args[0]].type;
                        if (from.kind == Ty::Kind::BUILTIN && from.builtin == uint8_t(Builtin::FLOAT)) {
                            return String(b == Builtin::INT32 ? "::yr::scripting::toInt32(" : "::yr::scripting::toUint32(") + args.view() + ")";
                        }
                    }
                    if (b == Builtin::BOOL || b == Builtin::INT32 || b == Builtin::UINT32 || b == Builtin::FLOAT) {
                        return String("static_cast<") + builtinName(b) + ">(" + args.view() + ")";
                    }
                    return String("::yr::") + builtinName(b) + "(" + args.view() + ")";
                }
                if (callee.kind == Expr::Kind::NAME && callee.ref == Expr::Ref::CLONE) { return String("::yr::detail::cloneOf(") + args.view() + ")"; }
                if (!x.typeArg.empty()) {
                    // e.getComponent<T>(): 스크립트 부품은 생성 struct, 빌트인은 C++ 이름
                    String part;
                    if (x.type.kind == Ty::Kind::HANDLE && x.type.ref != NONE) { part = qualified(u_, u_.decls[x.type.ref]); }
                    else {
                        part = String("::") + x.typeArg.view();
                        for (uint32_t i = 0; i < u_.decls.size(); ++i) {
                            if (u_.decls[i].kind == Decl::Kind::PART && u_.decls[i].name == x.typeArg.view()) { part = qualified(u_, u_.decls[i]); }
                        }
                    }
                    return expr(callee.a) + "." + callee.text.view() + "<" + part.view() + ">()";
                }
                return expr(x.a) + "(" + args.view() + ")";
            }

            String lambda(const Lambda& l) {
                String s = "[";
                for (size_t k = 0; k < l.captures.size(); ++k) {
                    const Capture& c = l.captures[k];
                    if (k) { s += ", "; }
                    s += c.name.view();
                    s += " = ";
                    s += expr(c.init).view();
                }
                s += "](";
                for (size_t k = 0; k < l.params.size(); ++k) {
                    if (k) { s += ", "; }
                    s += paramCpp(u_, l.params[k]).view();
                }
                s += ") -> ";
                s += tyCpp(u_, l.returnType).view();
                s += " {\n";
                const Stmt& body = u_.stmts[l.body];
                for (uint32_t c : body.list) { stmt(c, 2, &s); }
                s += "    }";
                return s;
            }

            const Unit& u_;
            uint32_t file_;
            String path_;
        };
    }

    bool fileOrder(const Unit& unit, Array<uint32_t>* order, Array<Diag>* diags) {
        const uint32_t n = uint32_t(unit.files.size());
        Array<uint8_t> state;   // 0 안 봄, 1 보는 중, 2 끝
        state.resize(n, uint8_t(0));
        bool ok = true;
        struct Visit {
            const Unit& unit;
            Array<uint8_t>& state;
            Array<uint32_t>* order;
            Array<Diag>* diags;
            bool& ok;
            void operator()(uint32_t f) {
                if (state[f] == 2) { return; }
                if (state[f] == 1) {
                    Diag d;
                    d.pos.file = f;
                    d.pos.line = 1;
                    d.pos.column = 1;
                    d.message = "파일끼리 서로의 타입을 기댑니다(헤더 순환 - 서로 쓰는 타입을 한 파일로 모으십시오)";
                    diags->pushBack(std::move(d));
                    ok = false;
                    return;
                }
                state[f] = 1;
                Array<uint32_t> deps;
                fileDeps(unit, f, &deps);
                for (uint32_t g : deps) { (*this)(g); }
                state[f] = 2;
                order->pushBack(f);
            }
        };
        Visit visit{ unit, state, order, diags, ok };
        for (uint32_t f = 0; f < n; ++f) { visit(f); }
        return ok;
    }

    uint64_t layoutHash(const Unit& unit, uint32_t decl) {
        String text;
        layoutText(unit, unit.decls[decl], &text);
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t k = 0; k < text.size(); ++k) {
            h ^= uint8_t(text[k]);
            h *= 0x100000001b3ull;
        }
        return h;
    }

    String emitFileHeader(const Unit& unit, uint32_t file, Array<PartMeta>* meta) {
        const SourceFile& src = unit.files[file];
        // 머리 지킴 이름: YRS_<원본 경로 대문자, 글자·숫자 밖은 _>_H_
        String guard = "YRS_";
        for (size_t k = 0; k < src.rel.size(); ++k) {
            const char c = src.rel[k];
            if (c >= 'a' && c <= 'z') { guard += char(c - 'a' + 'A'); }
            else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) { guard += c; }
            else { guard += '_'; }
        }
        guard += "_H_";

        // 넣을 헤더: 쓰는 엔진 타입·Manager 특수화에 따라
        bool usesMath = false, usesString = false, usesEntity = false, hasSpecial = false, usesAsset = false, usesHook = false, usesClone = false;
        Array<String> cppHeaders;   // C++ 타입을 정의한 헤더(스텁이 알려 준 넣는 꼴)
        // 다른 굽기 단위의 struct 를 값으로 씀 → 그 배치 해시를 이 헤더를 만들 때 본 값과 맞대어 봄(낡은 헤더면 컴파일 오류 — JIb 경계 검사)
        Array<uint32_t> foreign;
        for (const Decl& d : unit.decls) {
            if (d.pos.file != file) { continue; }
            auto look = [&](const TypeRef& t) {
                if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) {
                    usesAsset = usesAsset || t.kind == TypeRef::Kind::ASSET;
                    bool seen = false;
                    for (const String& h : cppHeaders) { seen = seen || h == t.header.view(); }
                    if (!seen && !t.header.empty()) { cppHeaders.pushBack(t.header.clone()); }
                    return;
                }
                if (t.kind == TypeRef::Kind::STRUCT && unit.files[unit.decls[t.decl].pos.file].unit != unit.files[file].unit) {
                    bool seen = false;
                    for (uint32_t x : foreign) { seen = seen || x == t.decl; }
                    if (!seen) { foreign.pushBack(t.decl); }
                }
                if (t.kind != TypeRef::Kind::BUILTIN) { return; }
                usesMath = usesMath || t.builtin == Builtin::VEC2 || t.builtin == Builtin::VEC3 || t.builtin == Builtin::VEC4 || t.builtin == Builtin::QUAT;
                usesString = usesString || t.builtin == Builtin::STRING;
                usesEntity = usesEntity || t.builtin == Builtin::ENTITY;
            };
            for (const Member& m : d.members) { look(m.type); }
            for (const Alias& a : d.aliases) { look(a.type); }
            usesClone = usesClone || structNeedsClone(unit, uint32_t(&d - unit.decls.data()));
            for (uint32_t f : d.methods) { usesHook = usesHook || unit.functions[f].hook != Function::Hook::NONE; }
            if (d.kind == Decl::Kind::PART) {
                const PartMeta* pm = findMeta(*meta, d.name);
                if (pm && (pm->periodMS != 0 || pm->priority != 0 || pm->reap != 1)) { hasSpecial = true; }
            }
        }

        // 함수 머리(인자·반환)가 쓰는 타입의 헤더(JIc)
        for (const Function& f : unit.functions) {
            if (f.file != file) { continue; }
            auto lookTy = [&](const Ty& t) {
                if (t.kind == Ty::Kind::CPP || t.kind == Ty::Kind::ASSET) {
                    usesAsset = usesAsset || t.kind == Ty::Kind::ASSET;
                    const String h = stubHeader(unit, t.cpp.view());
                    bool seen = false;
                    for (const String& x : cppHeaders) { seen = seen || x == h.view(); }
                    if (!seen && !h.empty()) { cppHeaders.pushBack(h.clone()); }
                }
                if (t.kind != Ty::Kind::BUILTIN) { return; }
                const Builtin b = Builtin(t.builtin);
                usesMath = usesMath || b == Builtin::VEC2 || b == Builtin::VEC3 || b == Builtin::VEC4 || b == Builtin::QUAT;
                usesString = usesString || b == Builtin::STRING;
                usesEntity = usesEntity || b == Builtin::ENTITY;
            };
            lookTy(f.returnType);
            for (const Param& p : f.params) { lookTy(p.type); }
        }

        String s = HEAD;
        s += "// 원본: ";
        s += src.rel.view();
        s += ".yrs\n#ifndef ";
        s += guard.view();
        s += "\n#define ";
        s += guard.view();
        s += "\n\n#include <cstdint>\n";
        if (usesHook) { s += "#include <cstddef>\n"; }
        if (usesEntity || hasSpecial) { s += "#include \"core/yr_generic_update.h\"\n"; }
        if (usesString) { s += "#include \"core/yr_string.h\"\n"; }
        if (usesClone) { s += "#include \"core/yr_tmp.h\"\n"; }
        if (usesMath) { s += "#include \"math/yr_math.h\"\n"; }
        if (usesAsset) { s += "#include \"core/yr_asset_manager.h\"\n"; }
        for (const String& h : cppHeaders) {
            s += "#include \"";
            s += h.view();
            s += "\"\n";
        }
        Array<uint32_t> deps;
        fileDeps(unit, file, &deps);
        for (uint32_t g : deps) {
            s += "#include \"";
            s += unit.files[g].rel.view();
            s += ".yrs.h\"\n";
        }
        // 등록 쪽 접근: 단위마다 HardPartsAccess<꼬리표> 특수화가 등록함(다른 단위의 struct 를 펼쳐도 private 칸에 닿게 — 꼬리표 템플릿 전체가 friend)
        s += "\nnamespace yr::game {\n    template<class UnitTag> struct HardPartsAccess;\n}\n\n";
        for (uint32_t i : foreign) {
            char hash[32];
            std::snprintf(hash, sizeof(hash), "0x%016llxull", static_cast<unsigned long long>(layoutHash(unit, i)));
            s += "static_assert(";
            s += qualified(unit, unit.decls[i]).view();
            s += "::YRS_LAYOUT_HASH == ";
            s += hash;
            s += ", \"굽기 단위 '";
            s += unit.buildUnits.empty() ? "" : unit.buildUnits[unit.files[unit.decls[i].pos.file].unit].name.view();
            s += "' 의 ";
            s += unit.decls[i].name.view();
            s += " 배치가 이 헤더를 만든 뒤 바뀌었습니다 - 이 단위를 다시 생성하십시오\");\n";
        }
        if (!foreign.empty()) { s += "\n"; }

        const bool hasNs = !src.ns.empty();
        const char* in = hasNs ? "    " : "";
        if (hasNs) {
            s += "namespace ";
            s += src.ns.view();
            s += " {\n\n";
        }
        Array<uint32_t> order;
        declOrder(unit, file, &order);
        for (uint32_t i : order) {
            const Decl& d = unit.decls[i];
            if (d.kind == Decl::Kind::ENUM) {
                s += in;
                s += "enum class ";
                s += d.name.view();
                if (d.underlying != IntType::NONE) {
                    s += " : ";
                    s += intTypeName(d.underlying);
                }
                s += " {";
                for (size_t k = 0; k < d.values.size(); ++k) {
                    s += k ? ", " : " ";
                    s += d.values[k].name.view();
                    s += " = ";
                    s += enumValueText(d.values[k].value).view();
                }
                s += " };\n\n";
                continue;
            }
            s += in;
            s += "struct ";
            s += d.name.view();
            s += d.kind == Decl::Kind::PART ? " {   // 부품\n" : " {\n";
            for (const Alias& a : d.aliases) {
                s += in;
                s += "    using ";
                s += a.name.view();
                s += " = ";
                s += cppType(unit, a.type).view();
                s += ";\n";
            }
            bool isPrivate = false;
            for (const Member& m : d.members) {
                if (m.isPrivate != isPrivate) {
                    s += in;
                    s += m.isPrivate ? "private:\n" : "public:\n";
                    isPrivate = m.isPrivate;
                }
                s += in;
                s += "    ";
                s += cppType(unit, m.type).view();
                s += " ";
                s += m.name.view();
                const String init = initText(unit, m);
                s += init[0] == '=' ? " " : "";
                s += init.view();
                s += ";\n";
            }
            // 메서드·수명 훅 선언(몸은 <원본>.yrs.cpp — 몸만 바뀌면 이 헤더는 그대로)
            for (uint32_t f : d.methods) {
                const Function& fn = unit.functions[f];
                if (fn.hook == Function::Hook::ON_RELOAD) { continue; }   // 해석 리로드 전용(spec-51 JR5b) — 굽기는 버림
                if (fn.isPrivate != isPrivate) {
                    s += in;
                    s += fn.isPrivate ? "private:\n" : "public:\n";
                    isPrivate = fn.isPrivate;
                }
                s += in;
                s += "    ";
                s += signature(unit, fn, false).view();
                s += ";\n";
            }
            if (isPrivate) {
                s += in;
                s += "public:\n";
            }
            // 비싼 칸(String 등)이 든 struct: 복사가 없으니 clone(x) 이 부를 깊은 복사(칸마다 cloneOf)
            if (structNeedsClone(unit, i)) {
                s += in;
                s += "    ";
                s += d.name.view();
                s += " clone() const {\n";
                s += in;
                s += "        ";
                s += d.name.view();
                s += " r;\n";
                for (const Member& m : d.members) {
                    s += in;
                    s += "        r.";
                    s += m.name.view();
                    s += " = ::yr::detail::cloneOf(";
                    s += m.name.view();
                    s += ");\n";
                }
                s += in;
                s += "        return r;\n";
                s += in;
                s += "    }\n";
            }
            char hash[32];
            std::snprintf(hash, sizeof(hash), "0x%016llxull", static_cast<unsigned long long>(layoutHash(unit, i)));
            s += in;
            s += "    static constexpr uint64_t YRS_LAYOUT_HASH = ";
            s += hash;
            s += ";\n";
            s += in;
            s += "    template<class UnitTag> friend struct ::yr::game::HardPartsAccess;\n";
            s += in;
            s += "};\n\n";
        }
        // 파일 맨 위 자유 함수 선언
        for (const Function& fn : unit.functions) {
            if (fn.file != file || fn.owner != NONE) { continue; }
            s += in;
            s += signature(unit, fn, false).view();
            s += ";\n";
        }
        if (hasNs) { s += "}\n\n"; }

        // Manager 고르기 특수화: e.getComponent<Bob>() 가 등록과 같은 저장소(주기·priority·reap)로 가게
        for (uint32_t i : order) {
            const Decl& d = unit.decls[i];
            if (d.kind != Decl::Kind::PART) { continue; }
            PartMeta* pm = nullptr;
            for (PartMeta& m : *meta) {
                if (m.name == d.name.view()) { pm = &m; }
            }
            if (!pm) { continue; }
            pm->matched = true;
            if (pm->periodMS == 0 && pm->priority == 0 && pm->reap == 1) { continue; }
            const String q = qualified(unit, d);
            s += "namespace yr::detail {\n    template<> struct ManagerFor<";
            s += q.view();
            s += ", 0, 0, ::yr::Reap::MarkCompact, ::yr::Atomic::No> {\n        using type = ::yr::Manager<";
            s += q.view();
            s += ", ";
            s += periodText(pm->periodMS).view();
            s += ", ";
            s += String::number(pm->priority).view();
            s += ", ::yr::Reap::";
            s += REAP_NAMES[pm->reap];
            s += ", ::yr::Atomic::No>;\n    };\n}\n\n";
        }
        s += "#endif // ";
        s += guard.view();
        s += "\n";
        return s;
    }

    bool hasBody(const Unit& unit, uint32_t file) {
        for (const Function& f : unit.functions) {
            if (f.file == file) { return true; }
        }
        return false;
    }

    String emitBody(const Unit& unit, uint32_t file) {
        const SourceFile& src = unit.files[file];
        String s = HEAD;
        s += "// 몸: ";
        s += src.rel.view();
        s += ".yrs(#line 으로 스크립트 줄 — VS 중단점·단계 실행)\n#include \"";
        s += src.rel.view();
        s += ".yrs.h\"\n#include \"core/yr_scripting.h\"\n#include \"core/yr_tmp.h\"\n";
        // 몸은 보이는 모든 원본(자기 단위·참조 단위)의 타입·함수를 쓸 수 있음 — 그 헤더를 다 넣음
        for (uint32_t g = 0; g < unit.files.size(); ++g) {
            if (g == file) { continue; }
            bool visible = unit.buildUnits.empty() || unit.files[g].unit == src.unit;
            if (!unit.buildUnits.empty()) {
                for (uint32_t r : unit.buildUnits[src.unit].refs) { visible = visible || r == unit.files[g].unit; }
            }
            if (!visible) { continue; }
            s += "#include \"";
            s += unit.files[g].rel.view();
            s += ".yrs.h\"\n";
        }
        // 이 파일이 보는 스텁의 헤더(엔진 모듈은 use 한 것, 단위 C++ 는 자기·참조 단위 — 함수·메서드를 부를 수 있게)
        Array<String> headers;
        for (const Stub& st : unit.stubs) {
            bool visible = false, isUnit = false;
            for (uint32_t b = 0; b < unit.buildUnits.size(); ++b) {
                if (unit.buildUnits[b].name != st.name.view()) { continue; }
                isUnit = true;
                visible = b == src.unit;
                for (uint32_t r : unit.buildUnits[src.unit].refs) { visible = visible || r == b; }
            }
            if (!isUnit) {
                for (const String& m : src.uses) { visible = visible || m == st.name.view(); }
            }
            if (!visible) { continue; }
            for (const StubType& t : st.types) {
                bool seen = t.header.empty();
                for (const String& h : headers) { seen = seen || h == t.header.view(); }
                if (!seen) { headers.pushBack(t.header.clone()); }
            }
            // 자유 함수만 든 헤더(타입이 없는 모듈도 부를 수 있게)
            for (const StubFunction& fn : st.functions) {
                bool seen = fn.header.empty();
                for (const String& h : headers) { seen = seen || h == fn.header.view(); }
                if (!seen) { headers.pushBack(fn.header.clone()); }
            }
        }
        for (const String& h : headers) {
            s += "#include \"";
            s += h.view();
            s += "\"\n";
        }
        s += "\n#include <utility>\n\n";
        BodyEmitter body(unit, file);
        for (const Function& f : unit.functions) {
            if (f.file == file && f.hook != Function::Hook::ON_RELOAD) { body.function(f, &s); }
        }
        return s;
    }

    String emitUnitHeader(const Unit& unit, const Array<uint32_t>& order, StringView unitName, uint32_t buildUnit) {
        String guard = "YRS_UNIT_";
        for (char c : unitName) { guard += c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c; }
        guard += "_H_";
        String s = HEAD;
        s += "// 굽기 단위 ";
        s += unitName;
        s += " 의 스크립트 타입·부품 전부(파일 헤더를 기대는 순서대로).\n#ifndef ";
        s += guard.view();
        s += "\n#define ";
        s += guard.view();
        s += "\n\n";
        for (uint32_t f : order) {
            if (buildUnit != ALL_UNITS && unit.files[f].unit != buildUnit) { continue; }
            s += "#include \"";
            s += unit.files[f].rel.view();
            s += ".yrs.h\"\n";
        }
        s += "\n#endif // ";
        s += guard.view();
        s += "\n";
        return s;
    }

    String emitRegistration(const Unit& unit, const Array<PartMeta>& meta, StringView unitName, StringView function, uint32_t buildUnit) {
        auto mine = [&](const Decl& d) { return buildUnit == ALL_UNITS || unit.files[d.pos.file].unit == buildUnit; };
        String s = HEAD;
        s += "// 굽는 스크립트 부품 등록(굽기 단위 ";
        s += unitName;
        s += ").\n#include \"core/yr_stage.h\"\n#include \"";
        s += unitName;
        s += ".yrs.h\"\n\nnamespace yr::game {\n";
        bool any = false;
        for (const Decl& d : unit.decls) { any = any || (d.kind == Decl::Kind::PART && mine(d)); }
        if (!any) {
            s += "    void ";
            s += function;
            s += "(StageRegistry&) {}\n}\n";
            return s;
        }
        const String tag = String("HardPartsUnit_") + unitName;
        s += "    struct ";
        s += tag.view();
        s += ";\n    template<> struct HardPartsAccess<";
        s += tag.view();
        s += "> {\n    static void run(StageRegistry& registry) {\n";
        for (const Decl& d : unit.decls) {
            if (d.kind != Decl::Kind::PART || !mine(d)) { continue; }
            const PartMeta* pm = findMeta(meta, d.name);
            const String q = qualified(unit, d);
            s += "        registry.registerPart<";
            s += q.view();
            s += ", ";
            s += periodText(pm ? pm->periodMS : 0).view();
            s += ", ";
            s += String::number(pm ? pm->priority : 0).view();
            s += ", Reap::";
            s += REAP_NAMES[pm ? pm->reap : 1];
            s += ">(\"";
            s += d.name.view();
            s += "\", {\n";
            Array<String> chain;
            Array<String> names;
            names.pushBack(String());
            fieldLines(unit, d, q, chain, names, &s);
            s += "        }, ";
            s += q.view();
            s += "::YRS_LAYOUT_HASH);\n";
        }
        s += "    }\n    };\n\n    void ";
        s += function;
        s += "(StageRegistry& registry) { HardPartsAccess<";
        s += tag.view();
        s += ">::run(registry); }\n}\n";
        return s;
    }
}
