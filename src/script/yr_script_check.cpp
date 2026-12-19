// yr_scripting 몸체 검사(spec-37 JIc). resolve 가 선언을 다 푼 뒤 부릅니다.
//   식 타입: 기본·스크립트·스텁 C++·애셋·부품 핸들·람다·모르는 C++ 값(그대로 넘김). 좁아지는 암묵 변환 없음(정수 글자만 문맥 타입으로).
//   값 의미: 싼 타입(bool·정수·float·vec·quat·enum·Entity·그것만 든 struct·핸들)은 복사, 나머지는 지역에서 옮김(std::move) — 칸·인자·잡은 값에서는
//            clone(x) 가 있어야 하고, 옮긴 지역을 다시 읽으면 오류(같은 블록의 직선 흐름만 — if·while 안에서 옮긴 것은 밖에서 따지지 않음).
//   빌림: T x(읽기)·T& x(쓰기), const 메서드 안에서 칸 쓰기·const 아닌 메서드 부르기 금지, 람다가 잡은 값은 읽기 전용.
//   C++: 엔진 모듈 스텁의 함수·메서드는 시그니처를 읽을 수 있으면 인자 수·타입을 맞대고, 못 읽거나 단위 C++·데이터 멤버는 그대로 넘김.
//   수명 훅: update(float, Entity)·onReady(Entity)·onDestroy(Entity)·onReload(Entity — 해석 리로드 전용, 굽기는 버림), void.

#include "yr_script_front.h"

#include <cstring>
#include <utility>

namespace yrs {

    namespace {

        // 3D 다섯(JIc)과 2D 열(spec-53 J2D-3 — 모두 use scene)
        const char* const BUILTIN_PARTS[] = {
            "yr::StageTransform", "yr::StageRenderItem", "yr::StageLight", "yr::StageOccluder", "yr::StageCamera",
            "yr::StageTransform2D", "yr::StageSprite2D", "yr::StageSpriteAnim2D", "yr::StageNineSlice2D", "yr::StageShape2D",
            "yr::StagePolyline2D", "yr::StagePolygon2D", "yr::StageText2D", "yr::StageTileMap2D", "yr::StageCamera2D",
            "yr::StageMask2D", "yr::StageLight2D", "yr::StageLighting2D",
        };

        bool isBuiltin(const Ty& t, Builtin b) { return t.kind == Ty::Kind::BUILTIN && t.builtin == uint8_t(b); }
        bool isNumeric(const Ty& t) {
            return t.kind == Ty::Kind::INT_LITERAL || isBuiltin(t, Builtin::INT32) || isBuiltin(t, Builtin::UINT32) || isBuiltin(t, Builtin::FLOAT);
        }
        bool isIntegral(const Ty& t) { return t.kind == Ty::Kind::INT_LITERAL || isBuiltin(t, Builtin::INT32) || isBuiltin(t, Builtin::UINT32); }
        bool isVector(const Ty& t) {
            return isBuiltin(t, Builtin::VEC2) || isBuiltin(t, Builtin::VEC3) || isBuiltin(t, Builtin::VEC4) || isBuiltin(t, Builtin::QUAT);
        }
        Ty builtinTy(Builtin b) {
            Ty t;
            t.kind = Ty::Kind::BUILTIN;
            t.builtin = uint8_t(b);
            return t;
        }
        Ty kindTy(Ty::Kind k) {
            Ty t;
            t.kind = k;
            return t;
        }
        Ty copyTy(const Ty& o) {
            Ty t;
            t.kind = o.kind;
            t.builtin = o.builtin;
            t.ref = o.ref;
            t.cpp = o.cpp.clone();
            return t;
        }
        bool sameTy(const Ty& a, const Ty& b) {
            if (a.kind != b.kind) { return false; }
            if (a.kind == Ty::Kind::BUILTIN) { return a.builtin == b.builtin; }
            if (a.kind == Ty::Kind::ENUM || a.kind == Ty::Kind::STRUCT || a.kind == Ty::Kind::PART || a.kind == Ty::Kind::LAMBDA) { return a.ref == b.ref; }
            if (a.kind == Ty::Kind::CPP || a.kind == Ty::Kind::ASSET) { return a.cpp == b.cpp.view(); }
            if (a.kind == Ty::Kind::HANDLE) { return a.ref == b.ref && a.cpp == b.cpp.view(); }
            return true;
        }

        class Checker {
        public:
            Checker(Unit* unit, Array<Diag>* diags) : u_(unit), diags_(diags) {}

            bool run() {
                checkFunctionNames();
                for (uint32_t f = 0; f < u_->functions.size(); ++f) { checkFunction(f); }
                return ok_;
            }

        private:
            // ---------------------------------------------------------------- 둘레
            struct Local {
                String name;
                Ty type;
                bool readOnly = false;
                bool moved = false;
                /// 인자(쓰기 빌림 아님 — 옮길 수 없음)·잡은 값.
                bool borrowed = false;
                Expr::Ref ref = Expr::Ref::LOCAL;
            };

            void error(uint32_t file, uint32_t line, uint32_t column, StringView message) {
                Diag d;
                d.pos.file = file;
                d.pos.line = line;
                d.pos.column = column;
                d.message = String(message);
                diags_->pushBack(std::move(d));
                ok_ = false;
            }
            void error(const Expr& e, StringView message) { error(e.file, e.line, e.column, message); }

            String tyName(const Ty& t) const {
                switch (t.kind) {
                    case Ty::Kind::VOID: return String("void");
                    case Ty::Kind::INT_LITERAL: return String("정수 글자");
                    case Ty::Kind::BUILTIN: return String(builtinName(Builtin(t.builtin)));
                    case Ty::Kind::ENUM:
                    case Ty::Kind::STRUCT:
                    case Ty::Kind::PART: return u_->decls[t.ref].name.clone();
                    case Ty::Kind::CPP: return t.cpp.clone();
                    case Ty::Kind::ASSET: return String("yr::AssetRef<") + t.cpp.view() + ">";
                    case Ty::Kind::UNKNOWN: return String("모르는 C++ 값");
                    case Ty::Kind::HANDLE: return String("부품 핸들");
                    case Ty::Kind::LAMBDA: return String("람다");
                    case Ty::Kind::FUNCTION: return String("함수");
                    case Ty::Kind::UNSET: return String("?");
                }
                return String("?");
            }

            /// 복사가 싼 타입(대입 = 복사).
            bool cheap(const Ty& t) const {
                switch (t.kind) {
                    case Ty::Kind::INT_LITERAL:
                    case Ty::Kind::ENUM:
                    case Ty::Kind::HANDLE:
                    case Ty::Kind::VOID: return true;
                    case Ty::Kind::BUILTIN: return t.builtin != uint8_t(Builtin::STRING);
                    case Ty::Kind::STRUCT: {
                        for (const Member& m : u_->decls[t.ref].members) {
                            if (!cheap(memberTy(m.type))) { return false; }
                        }
                        return true;
                    }
                    default: return false;
                }
            }

            Ty memberTy(const TypeRef& r) const {
                Ty t;
                switch (r.kind) {
                    case TypeRef::Kind::BUILTIN:
                        t.kind = Ty::Kind::BUILTIN;
                        t.builtin = uint8_t(r.builtin);
                        break;
                    case TypeRef::Kind::ENUM:
                        t.kind = Ty::Kind::ENUM;
                        t.ref = r.decl;
                        break;
                    case TypeRef::Kind::STRUCT:
                        t.kind = Ty::Kind::STRUCT;
                        t.ref = r.decl;
                        break;
                    case TypeRef::Kind::CPP:
                        t.kind = Ty::Kind::CPP;
                        t.cpp = r.cpp.clone();
                        break;
                    case TypeRef::Kind::ASSET:
                        t.kind = Ty::Kind::ASSET;
                        t.cpp = r.cpp.clone();
                        break;
                    case TypeRef::Kind::UNRESOLVED: t.kind = Ty::Kind::UNKNOWN; break;
                }
                return t;
            }

            /// 적힌 타입 이름 → Ty(void 받기 여부). 부품은 값 타입이 아님(핸들로).
            bool typeOf(StringView name, uint32_t file, uint32_t line, uint32_t column, uint32_t scope, bool allowVoid, Ty* out) {
                if (name == "void") {
                    if (!allowVoid) {
                        error(file, line, column, "void 는 반환 타입에만 씁니다");
                        return false;
                    }
                    *out = kindTy(Ty::Kind::VOID);
                    return true;
                }
                TypeRef t;
                const size_t lt = name.find('<');
                if (lt != StringView::NPOS && name.back() == '>') {
                    t.name = String(name.substr(0, lt));
                    t.arg = String(name.substr(lt + 1, name.size() - lt - 2));
                }
                else { t.name = String(name); }
                t.pos.file = file;
                t.pos.line = line;
                t.pos.column = column;
                // 부품은 지역·인자 타입이 아님
                for (const Decl& d : u_->decls) {
                    if (d.kind == Decl::Kind::PART && d.name == t.name.view()) {
                        error(file, line, column, String("부품 '") + d.name.view() + "' 는 값 타입이 아닙니다(getComponent<" + d.name.view() + ">() 핸들을 auto 로)");
                        return false;
                    }
                }
                if (!resolveTypeName(u_, &t, scope, diags_)) {
                    ok_ = false;
                    return false;
                }
                *out = memberTy(t);
                return true;
            }

            // ---------------------------------------------------------------- 이름 겹침(함수)
            void checkFunctionNames() {
                for (uint32_t i = 0; i < u_->functions.size(); ++i) {
                    const Function& f = u_->functions[i];
                    if (f.owner != NONE) {
                        const Decl& d = u_->decls[f.owner];
                        for (const Member& m : d.members) {
                            if (m.name == f.name.view()) { error(f.file, f.line, f.column, String("'") + d.name.view() + "' 안에서 이름 '" + f.name.view() + "' 가 칸과 겹칩니다"); }
                        }
                        for (uint32_t j : d.methods) {
                            if (j < i && u_->functions[j].name == f.name.view()) {
                                error(f.file, f.line, f.column, String("메서드 '") + f.name.view() + "' 가 겹칩니다(겹쳐 싣기는 없습니다)");
                            }
                        }
                        continue;
                    }
                    for (uint32_t j = 0; j < i; ++j) {
                        const Function& o = u_->functions[j];
                        if (o.owner == NONE && o.name == f.name.view()) {
                            error(f.file, f.line, f.column, String("함수 '") + f.name.view() + "' 가 겹칩니다(단위들 사이도, 겹쳐 싣기는 없습니다)");
                        }
                    }
                    for (const Decl& d : u_->decls) {
                        if (d.name == f.name.view()) { error(f.file, f.line, f.column, String("함수 이름 '") + f.name.view() + "' 가 선언과 겹칩니다"); }
                    }
                }
            }

            // ---------------------------------------------------------------- 함수
            void checkFunction(uint32_t index) {
                Function& f = u_->functions[index];
                const uint32_t scope = f.owner;
                Ty ret;
                if (!typeOf(f.returnName.view(), f.file, f.line, f.column, scope, true, &ret)) { return; }
                f.returnType = copyTy(ret);
                locals_.clear();
                for (Param& p : f.params) {
                    Ty t;
                    if (!typeOf(p.typeName.view(), f.file, p.line, p.column, scope, false, &t)) { return; }
                    p.type = copyTy(t);
                    Local l;
                    l.name = p.name.clone();
                    l.type = std::move(t);
                    l.readOnly = !p.mutableRef;
                    l.borrowed = true;
                    l.ref = Expr::Ref::PARAM;
                    locals_.pushBack(std::move(l));
                }
                // 수명 훅 꼴
                if (f.hook != Function::Hook::NONE) {
                    const bool update = f.hook == Function::Hook::UPDATE;
                    bool fits = ret.kind == Ty::Kind::VOID && f.params.size() == (update ? 2u : 1u) && !f.isConst;
                    if (fits && update) { fits = isBuiltin(f.params[0].type, Builtin::FLOAT) && !f.params[0].mutableRef; }
                    if (fits) {
                        const Param& e = f.params[update ? 1 : 0];
                        fits = isBuiltin(e.type, Builtin::ENTITY) && !e.mutableRef;
                    }
                    if (!fits) {
                        error(f.file, f.line, f.column, update ? StringView("수명 훅 꼴: void update(float dt, Entity self)")
                                                               : f.hook == Function::Hook::ON_READY ? StringView("수명 훅 꼴: void onReady(Entity self)")
                                                               : f.hook == Function::Hook::ON_RELOAD ? StringView("수명 훅 꼴: void onReload(Entity self)")
                                                                                                    : StringView("수명 훅 꼴: void onDestroy(Entity self)"));
                    }
                }
                function_ = &f;
                lambda_ = nullptr;
                ownerDecl_ = f.owner;
                constSelf_ = f.isConst;
                returnTy_ = copyTy(ret);
                checkStmt(f.body);
                function_ = nullptr;
            }

            // ---------------------------------------------------------------- 문
            void checkStmt(uint32_t index) {
                if (index == NONE) { return; }
                Stmt& s = u_->stmts[index];
                switch (s.kind) {
                    case Stmt::Kind::BLOCK: {
                        const size_t mark = locals_.size();
                        for (uint32_t c : s.list) { checkStmt(c); }
                        while (locals_.size() > mark) { locals_.popBack(); }
                        return;
                    }
                    case Stmt::Kind::LOCAL: {
                        for (size_t i = 0; i < locals_.size(); ++i) {
                            if (locals_[i].name == s.name.view()) {
                                error(s.file, s.line, s.column, String("이름 '") + s.name.view() + "' 가 바깥 지역·인자를 가립니다");
                                break;
                            }
                        }
                        Local l;
                        l.name = s.name.clone();
                        if (s.typeName == StringView("auto")) {
                            Ty t = valueOf(s.expr, nullptr);
                            if (t.kind == Ty::Kind::VOID || t.kind == Ty::Kind::FUNCTION) { error(u_->exprs[s.expr], "auto 에 담을 값이 아닙니다"); }
                            if (t.kind == Ty::Kind::INT_LITERAL) { t = builtinTy(Builtin::INT32); }
                            l.type = std::move(t);
                        }
                        else {
                            Ty t;
                            if (!typeOf(s.typeName.view(), s.file, s.line, s.column, ownerDecl_, false, &t)) { return; }
                            if (s.expr != NONE) {
                                const Ty v = valueOf(s.expr, &t);
                                if (!assignable(t, v)) { error(u_->exprs[s.expr], String("'") + tyName(v) + "' 를 '" + tyName(t) + "' 지역에 넣을 수 없습니다"); }
                                coerce(s.expr, t);
                            }
                            l.type = std::move(t);
                        }
                        s.type = copyTy(l.type);
                        locals_.pushBack(std::move(l));
                        return;
                    }
                    case Stmt::Kind::EXPR: check(s.expr, nullptr); return;
                    case Stmt::Kind::IF: {
                        condition(s.expr);
                        branch(s.body);
                        branch(s.elseBody);
                        return;
                    }
                    case Stmt::Kind::WHILE: {
                        condition(s.expr);
                        ++loops_;
                        branch(s.body);
                        --loops_;
                        return;
                    }
                    case Stmt::Kind::FOR: {
                        const size_t mark = locals_.size();
                        checkStmt(s.init);
                        if (s.expr != NONE) { condition(s.expr); }
                        ++loops_;
                        branch(s.body);
                        if (s.step != NONE) { check(s.step, nullptr); }
                        --loops_;
                        while (locals_.size() > mark) { locals_.popBack(); }
                        return;
                    }
                    case Stmt::Kind::RETURN: {
                        const Ty& want = lambda_ ? lambdaReturn_ : returnTy_;
                        if (s.expr == NONE) {
                            if (want.kind != Ty::Kind::VOID && !(lambda_ && inferReturn_)) { error(s.file, s.line, s.column, "값을 돌려줘야 합니다"); }
                            return;
                        }
                        if (lambda_ && inferReturn_) {
                            Ty v = valueOf(s.expr, nullptr);
                            if (v.kind == Ty::Kind::INT_LITERAL) { v = builtinTy(Builtin::INT32); }
                            if (lambdaReturn_.kind == Ty::Kind::UNSET) { lambdaReturn_ = std::move(v); }
                            else if (!sameTy(lambdaReturn_, v)) { error(u_->exprs[s.expr], "람다의 return 들이 서로 다른 타입입니다(-> T 로 적으십시오)"); }
                            return;
                        }
                        if (want.kind == Ty::Kind::VOID) {
                            error(u_->exprs[s.expr], "void 함수는 값을 돌려주지 않습니다");
                            return;
                        }
                        // 돌려주기는 옮김 자리(지역은 C++ 가 저절로 옮김 — 칸·인자는 clone)
                        const Ty v = valueOf(s.expr, &want, /*returning*/ true);
                        if (!assignable(want, v)) { error(u_->exprs[s.expr], String("'") + tyName(v) + "' 를 '" + tyName(want) + "' 로 돌려줄 수 없습니다"); }
                        coerce(s.expr, want);
                        return;
                    }
                    case Stmt::Kind::BREAK:
                    case Stmt::Kind::CONTINUE:
                        if (loops_ == 0) { error(s.file, s.line, s.column, "break·continue 는 반복 안에서만 씁니다"); }
                        return;
                }
            }

            /// if·while·for 몸: 안에서 옮긴 것은 밖에서 따지지 않음(직선 흐름만).
            void branch(uint32_t body) {
                if (body == NONE) { return; }
                Array<uint8_t> moved;
                for (const Local& l : locals_) { moved.pushBack(l.moved ? 1 : 0); }
                const size_t mark = locals_.size();
                checkStmt(body);
                while (locals_.size() > mark) { locals_.popBack(); }
                for (size_t i = 0; i < mark; ++i) { locals_[i].moved = moved[i] != 0; }
            }

            void condition(uint32_t e) {
                const Ty t = check(e, nullptr);
                if (!isBuiltin(t, Builtin::BOOL) && t.kind != Ty::Kind::HANDLE && t.kind != Ty::Kind::UNKNOWN) {
                    error(u_->exprs[e], String("조건은 bool·부품 핸들이어야 합니다('") + tyName(t) + "')");
                }
            }

            // ---------------------------------------------------------------- 값 의미
            /// 값을 꺼내는 자리(지역 초기화·대입 오른쪽·돌려주기·잡기): 비싼 지역은 옮기고(move 표시), 칸·인자·잡은 값은 clone 을 요구.
            Ty valueOf(uint32_t e, const Ty* expected, bool returning = false) {
                Ty t = check(e, expected);
                Expr& x = u_->exprs[e];
                if (cheap(t) || t.kind == Ty::Kind::UNKNOWN || t.kind == Ty::Kind::FUNCTION) { return t; }
                const bool lvalueName = x.kind == Expr::Kind::NAME && (x.ref == Expr::Ref::LOCAL || x.ref == Expr::Ref::PARAM ||
                                                                         x.ref == Expr::Ref::FIELD || x.ref == Expr::Ref::CAPTURE);
                if (x.kind == Expr::Kind::NAME && x.ref == Expr::Ref::LOCAL) {
                    Local* l = findLocal(x.text.view());
                    if (l && !l->borrowed) {
                        l->moved = true;
                        x.move = !returning;
                    }
                    return t;
                }
                if (lvalueName || x.kind == Expr::Kind::MEMBER) {
                    error(x, String("'") + tyName(t) + "' 는 복사가 비싼 타입이라 칸·인자에서 옮겨 갈 수 없습니다 — clone(" + exprText(e) + ") 로 복사하십시오");
                }
                return t;
            }

            String exprText(uint32_t e) const {
                const Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NAME) { return x.text.clone(); }
                if (x.kind == Expr::Kind::MEMBER) { return exprText(x.a) + "." + x.text.view(); }
                return String("…");
            }

            Local* findLocal(StringView name) {
                for (size_t i = locals_.size(); i-- > 0;) {
                    if (locals_[i].name == name) { return &locals_[i]; }
                }
                return nullptr;
            }

            /// 넣을 수 있는지(정수 글자는 문맥 타입으로, 모르는 C++ 자리에는 무엇이든).
            bool assignable(const Ty& to, const Ty& from) const {
                if (to.kind == Ty::Kind::UNKNOWN) { return true; }
                if (from.kind == Ty::Kind::INT_LITERAL) { return isNumeric(to); }
                return sameTy(to, from);
            }

            /// 정수 글자를 float 자리에 넣으면 float 로 굽기.
            void coerce(uint32_t e, const Ty& to) {
                Expr& x = u_->exprs[e];
                if (x.type.kind != Ty::Kind::INT_LITERAL) { return; }
                if (isBuiltin(to, Builtin::FLOAT)) { markFloat(e); }
                if (isBuiltin(to, Builtin::UINT32) && x.kind == Expr::Kind::UNARY && x.text == StringView("-")) {
                    error(x, "uint32_t 에 음수를 넣을 수 없습니다");
                }
                x.type = copyTy(to);
            }
            void markFloat(uint32_t e) {
                Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NUMBER) { x.asFloat = true; }
                if (x.kind == Expr::Kind::UNARY || x.kind == Expr::Kind::BINARY || x.kind == Expr::Kind::TERNARY) {
                    if (x.a != NONE && u_->exprs[x.a].type.kind == Ty::Kind::INT_LITERAL) { markFloat(x.a); }
                    if (x.b != NONE && u_->exprs[x.b].type.kind == Ty::Kind::INT_LITERAL) { markFloat(x.b); }
                    if (x.c != NONE && u_->exprs[x.c].type.kind == Ty::Kind::INT_LITERAL) { markFloat(x.c); }
                }
                x.type = builtinTy(Builtin::FLOAT);
            }

            /// 쓸 수 있는 자리인지(대입 왼쪽·++·쓰기 빌림 인자). 아니면 알리고 false.
            bool writable(uint32_t e) {
                Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NAME) {
                    if (x.ref == Expr::Ref::LOCAL || x.ref == Expr::Ref::PARAM || x.ref == Expr::Ref::CAPTURE) {
                        Local* l = findLocal(x.text.view());
                        if (l && l->readOnly) {
                            error(x, String("'") + x.text.view() + (x.ref == Expr::Ref::CAPTURE ? "' 는 잡은 값이라 읽기 전용입니다" : "' 는 읽기 빌림이라 바꿀 수 없습니다(T& 로 받으십시오)"));
                            return false;
                        }
                        if (l) { l->moved = false; }
                        return true;
                    }
                    if (x.ref == Expr::Ref::FIELD) {
                        if (constSelf_) {
                            error(x, String("const 메서드 안에서 칸 '") + x.text.view() + "' 를 바꿀 수 없습니다");
                            return false;
                        }
                        return true;
                    }
                    error(x, "대입할 수 있는 자리가 아닙니다");
                    return false;
                }
                if (x.kind == Expr::Kind::MEMBER) {
                    if (x.deref) { return true; }   // C++ 값·핸들 — C++ 가 봄
                    const Expr& base = u_->exprs[x.a];
                    if (base.type.kind == Ty::Kind::UNKNOWN || base.type.kind == Ty::Kind::CPP) { return true; }
                    return writable(x.a);
                }
                if (x.type.kind == Ty::Kind::UNKNOWN) { return true; }
                if (x.kind == Expr::Kind::CALL && x.nativeRetRef) { return true; }   // C++ 쓰기 참조 반환(T&)
                error(x, "대입할 수 있는 자리가 아닙니다");
                return false;
            }

            // ---------------------------------------------------------------- 식
            Ty check(uint32_t e, const Ty* expected) {
                Ty t = checkInner(e, expected);
                u_->exprs[e].type = copyTy(t);
                return t;
            }

            Ty checkInner(uint32_t e, const Ty* expected) {
                Expr& x = u_->exprs[e];
                switch (x.kind) {
                    case Expr::Kind::NUMBER: {
                        for (char c : x.text) {
                            if (c == '.' || c == 'e' || c == 'E') {
                                x.asFloat = true;
                                return builtinTy(Builtin::FLOAT);
                            }
                        }
                        return kindTy(Ty::Kind::INT_LITERAL);
                    }
                    case Expr::Kind::BOOL: return builtinTy(Builtin::BOOL);
                    case Expr::Kind::STRING: return builtinTy(Builtin::STRING);
                    case Expr::Kind::NAME: return checkName(e, expected);
                    case Expr::Kind::MEMBER: return checkMember(e);
                    case Expr::Kind::CALL: return checkCall(e);
                    case Expr::Kind::UNARY:
                    case Expr::Kind::POSTFIX: return checkUnary(e);
                    case Expr::Kind::BINARY: return checkBinary(e);
                    case Expr::Kind::ASSIGN: return checkAssign(e);
                    case Expr::Kind::TERNARY: {
                        condition(x.a);
                        Ty a = check(u_->exprs[e].b, expected);
                        Ty b = check(u_->exprs[e].c, expected);
                        if (a.kind == Ty::Kind::INT_LITERAL && b.kind != Ty::Kind::INT_LITERAL) {
                            coerce(u_->exprs[e].b, b);
                            a = copyTy(b);
                        }
                        if (b.kind == Ty::Kind::INT_LITERAL && a.kind != Ty::Kind::INT_LITERAL) {
                            coerce(u_->exprs[e].c, a);
                            b = copyTy(a);
                        }
                        if (!sameTy(a, b)) { error(u_->exprs[e], String("?: 의 두 갈래 타입이 다릅니다('") + tyName(a) + "'·'" + tyName(b) + "')"); }
                        return a;
                    }
                    case Expr::Kind::LAMBDA: return checkLambda(e);
                }
                return kindTy(Ty::Kind::UNKNOWN);
            }

            Ty checkName(uint32_t e, const Ty* expected) {
                Expr& x = u_->exprs[e];
                const StringView name = x.text.view();
                if (Local* l = findLocal(name)) {
                    x.ref = l->ref;
                    if (l->moved) { error(x, String("'") + name + "' 는 옮긴 뒤라 읽을 수 없습니다(다시 대입하거나 앞에서 clone 하십시오)"); }
                    return copyTy(l->type);
                }
                // 부품·struct 의 칸(메서드 안)
                if (ownerDecl_ != NONE) {
                    for (const Member& m : u_->decls[ownerDecl_].members) {
                        if (m.name == name) {
                            if (lambda_) {
                                error(x, String("람다 안에서는 칸 '") + name + "' 에 바로 닿지 않습니다 — 값으로 잡으십시오([" + name + " = " + name + "])");
                                return memberTy(m.type);
                            }
                            x.ref = Expr::Ref::FIELD;
                            return memberTy(m.type);
                        }
                    }
                    for (uint32_t f : u_->decls[ownerDecl_].methods) {
                        if (u_->functions[f].name == name) {
                            x.ref = Expr::Ref::METHOD;
                            Ty t = kindTy(Ty::Kind::FUNCTION);
                            t.ref = f;
                            return t;
                        }
                    }
                }
                // 맨 이름 enum 값(타입이 정해진 자리)
                if (expected && expected->kind == Ty::Kind::ENUM) {
                    for (const EnumValue& v : u_->decls[expected->ref].values) {
                        if (v.name == name) {
                            x.ref = Expr::Ref::ENUM_VALUE;
                            x.a = expected->ref;
                            x.text = u_->decls[expected->ref].name + "::" + name;
                            return copyTy(*expected);
                        }
                    }
                }
                // E::V
                const size_t sep = name.rfind(StringView("::"));
                if (sep != StringView::NPOS) {
                    const StringView head = name.substr(0, sep), tail = name.substr(sep + 2);
                    for (uint32_t i = 0; i < u_->decls.size(); ++i) {
                        const Decl& d = u_->decls[i];
                        if (d.kind != Decl::Kind::ENUM || d.name != head) { continue; }
                        for (const EnumValue& v : d.values) {
                            if (v.name == tail) {
                                x.ref = Expr::Ref::ENUM_VALUE;
                                x.a = i;
                                Ty t = kindTy(Ty::Kind::ENUM);
                                t.ref = i;
                                return t;
                            }
                        }
                        error(x, String("'") + head + "' 에 값 '" + tail + "' 가 없습니다");
                        return kindTy(Ty::Kind::UNKNOWN);
                    }
                }
                // 자유 함수
                for (uint32_t f = 0; f < u_->functions.size(); ++f) {
                    const Function& fn = u_->functions[f];
                    if (fn.owner == NONE && fn.name == name && visible(x.file, u_->files[fn.file].unit)) {
                        x.ref = Expr::Ref::FUNCTION;
                        Ty t = kindTy(Ty::Kind::FUNCTION);
                        t.ref = f;
                        return t;
                    }
                }
                // 기본 타입 이름(변환·만들기)·clone
                if (name == "clone") {
                    x.ref = Expr::Ref::CLONE;
                    return kindTy(Ty::Kind::FUNCTION);
                }
                for (uint8_t b = 0; b < 10; ++b) {
                    if (name == builtinName(Builtin(b))) {
                        x.ref = Expr::Ref::BUILTIN_TYPE;
                        Ty t = kindTy(Ty::Kind::FUNCTION);
                        t.builtin = b;
                        return t;
                    }
                }
                // C++ 함수(엔진 모듈·단위 C++ 스텁 — 부르기만)
                if (cppFunctionKnown(x.file, name)) {
                    x.ref = Expr::Ref::CPP_FUNCTION;
                    return kindTy(Ty::Kind::FUNCTION);
                }
                error(x, String("모르는 이름 '") + name + "'");
                return kindTy(Ty::Kind::UNKNOWN);
            }

            /// 파일 from 에서 단위 u 의 것이 보이는지.
            bool visible(uint32_t from, uint32_t u) const {
                if (u_->buildUnits.empty()) { return true; }
                const uint32_t mine = u_->files[from].unit;
                if (mine == u) { return true; }
                for (uint32_t r : u_->buildUnits[mine].refs) {
                    if (r == u) { return true; }
                }
                return false;
            }

            /// 스텁 s 가 이 파일에서 보이는지(단위 C++ 는 자기·참조 단위, 모듈은 use 한 파일). module 에 모듈인지 적음.
            bool stubVisible(uint32_t file, const Stub& s, bool* module) const {
                for (uint32_t b = 0; b < u_->buildUnits.size(); ++b) {
                    if (u_->buildUnits[b].name == s.name.view()) {
                        *module = false;
                        return visible(file, b);
                    }
                }
                *module = true;
                for (const String& m : u_->files[file].uses) {
                    if (m == s.name.view()) { return true; }
                }
                return false;
            }

            /// 이름이 보이는 스텁의 자유 함수·정적 메서드(a::b::f — owner a::b)인지.
            bool cppFunctionKnown(uint32_t file, StringView name) const {
                const size_t sep = name.rfind(StringView("::"));
                for (const Stub& s : u_->stubs) {
                    bool module = false;
                    if (!stubVisible(file, s, &module)) { continue; }
                    for (const StubFunction& f : s.functions) {
                        if (f.owner.empty() && f.name == name) { return true; }
                        if (sep != StringView::NPOS && f.owner == name.substr(0, sep) && f.name == name.substr(sep + 2)) { return true; }
                    }
                }
                return false;
            }

            Ty checkMember(uint32_t e) {
                const uint32_t baseIndex = u_->exprs[e].a;
                const Ty base = check(baseIndex, nullptr);
                Expr& x = u_->exprs[e];
                const StringView name = x.text.view();
                if (base.kind == Ty::Kind::STRUCT || base.kind == Ty::Kind::PART || (base.kind == Ty::Kind::HANDLE && base.ref != NONE)) {
                    const uint32_t declIndex = base.ref;
                    const Decl& d = u_->decls[declIndex];
                    x.deref = base.kind == Ty::Kind::HANDLE;
                    for (const Member& m : d.members) {
                        if (m.name != name) { continue; }
                        if (m.isPrivate && ownerDecl_ != declIndex) { error(x, String("'") + d.name.view() + "::" + name + "' 는 private 입니다"); }
                        return memberTy(m.type);
                    }
                    for (uint32_t f : d.methods) {
                        if (u_->functions[f].name != name) { continue; }
                        if (u_->functions[f].isPrivate && ownerDecl_ != declIndex) { error(x, String("'") + d.name.view() + "::" + name + "' 는 private 입니다"); }
                        Ty t = kindTy(Ty::Kind::FUNCTION);
                        t.ref = f;
                        return t;
                    }
                    error(x, String("'") + d.name.view() + "' 에 '" + name + "' 가 없습니다");
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                if (isVector(base)) {
                    const uint8_t b = base.builtin;
                    const bool z = b != uint8_t(Builtin::VEC2), w = b == uint8_t(Builtin::VEC4) || b == uint8_t(Builtin::QUAT);
                    if (name == "x" || name == "y" || (z && name == "z") || (w && name == "w")) { return builtinTy(Builtin::FLOAT); }
                    x.deref = true;   // 그 밖(length() 등)은 C++ 로 그대로
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                if (isBuiltin(base, Builtin::ENTITY)) {
                    // Entity 메서드는 부를 때 봄(getComponent<T> 등)
                    static const char* const METHODS[] = { "getComponent", "addComponent", "removeComponent", "isAlive", "destroy" };
                    for (const char* m : METHODS) {
                        if (name == m) { return kindTy(Ty::Kind::FUNCTION); }
                    }
                    error(x, String("Entity 에 '") + name + "' 가 없습니다(getComponent<T>·addComponent<T>·removeComponent<T>·isAlive·destroy)");
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                if (base.kind == Ty::Kind::LAMBDA || base.kind == Ty::Kind::FUNCTION || base.kind == Ty::Kind::VOID || base.kind == Ty::Kind::INT_LITERAL ||
                    base.kind == Ty::Kind::ENUM || (base.kind == Ty::Kind::BUILTIN && base.builtin != uint8_t(Builtin::STRING))) {
                    error(x, String("'") + tyName(base) + "' 에는 멤버가 없습니다");
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                // C++ 값·String·애셋·빌트인 부품 핸들·모르는 값: 그대로 넘김. 엔진 모듈 스텁의 공개 칸이면 그 타입(spec-51 JR4)
                x.deref = true;
                if (base.kind == Ty::Kind::CPP || (base.kind == Ty::Kind::HANDLE && base.ref == NONE)) {
                    for (uint32_t si = 0; si < u_->stubs.size(); ++si) {
                        const Stub& s = u_->stubs[si];
                        bool module = false;
                        if (!stubVisible(x.file, s, &module) || !module) { continue; }
                        for (uint32_t fi = 0; fi < s.fields.size(); ++fi) {
                            const StubField& f = s.fields[fi];
                            if (f.owner != base.cpp.view() || f.name != name) { continue; }
                            Ty t;
                            bool mref = false, pointer = false;
                            if (!parseCppType(f.type.view(), x.file, f.owner.view(), &t, &mref, &pointer) || t.kind == Ty::Kind::VOID) {
                                return kindTy(Ty::Kind::UNKNOWN);
                            }
                            x.nativeStub = si;
                            x.nativeItem = fi;
                            x.fieldPointer = pointer;
                            return t;
                        }
                    }
                }
                return kindTy(Ty::Kind::UNKNOWN);
            }

            Ty checkCall(uint32_t e) {
                const uint32_t calleeIndex = u_->exprs[e].a;
                // 부품 꺼내기 x.getComponent<T>()·메서드 부르기: 멤버를 한 번 검사하고 앞 식 타입으로 가름
                if (u_->exprs[calleeIndex].kind == Expr::Kind::MEMBER) {
                    const Ty m = check(calleeIndex, nullptr);
                    const uint32_t baseIndex = u_->exprs[calleeIndex].a;
                    const Ty base = copyTy(u_->exprs[baseIndex].type);
                    const String name = u_->exprs[calleeIndex].text.clone();
                    if (isBuiltin(base, Builtin::ENTITY)) { return entityCall(e, name.view()); }
                    if (m.kind == Ty::Kind::FUNCTION && m.ref != NONE) {
                        const Function& f = u_->functions[m.ref];
                        if (!f.isConst && base.kind != Ty::Kind::HANDLE && !writableQuiet(baseIndex)) {
                            error(u_->exprs[e], String("const 가 아닌 메서드 '") + f.name.view() + "' 는 읽기 전용 값에서 부를 수 없습니다");
                        }
                        return scriptCall(e, m.ref);
                    }
                    // C++ 값(빌트인 부품 핸들 포함)의 메서드: 엔진 모듈 스텁이면 시그니처를 맞대고, 아니면 그대로
                    const bool cppOwner = base.kind == Ty::Kind::CPP || (base.kind == Ty::Kind::HANDLE && base.ref == NONE);
                    // 빌트인 벡터·quat 의 메서드(length·dot·cross…)는 엔진 math 스텁의 yr::vecN·yr::quat 메서드로 맞댐
                    // (JR6a 맞대기가 찾음: 전엔 모르는 값이 되어 해석 단위가 못 썼음)
                    if (isVector(base)) {
                        const uint8_t b = base.builtin;
                        const StringView owner = b == uint8_t(Builtin::VEC2) ? StringView("yr::vec2") : b == uint8_t(Builtin::VEC3) ? StringView("yr::vec3")
                                               : b == uint8_t(Builtin::VEC4) ? StringView("yr::vec4") : StringView("yr::quat");
                        return cppCall(e, owner, name.view());
                    }
                    return cppCall(e, cppOwner ? base.cpp.view() : StringView(), name.view());
                }
                const Ty c = check(calleeIndex, nullptr);
                Expr& x = u_->exprs[e];
                const Expr& cx = u_->exprs[calleeIndex];
                if (c.kind == Ty::Kind::LAMBDA) {
                    const Lambda& l = u_->lambdas[c.ref];
                    if (!argsMatch(e, l.params, "람다")) { return kindTy(Ty::Kind::UNKNOWN); }
                    return copyTy(l.returnType);
                }
                if (cx.ref == Expr::Ref::METHOD) {
                    const Function& f = u_->functions[c.ref];
                    if (constSelf_ && !f.isConst) { error(x, String("const 메서드 안에서 const 가 아닌 메서드 '") + f.name.view() + "' 를 부를 수 없습니다"); }
                    if (lambda_) { error(x, "람다 안에서는 메서드를 바로 부르지 않습니다(this 를 잡지 않음)"); }
                    return scriptCall(e, c.ref);
                }
                if (cx.ref == Expr::Ref::FUNCTION) { return scriptCall(e, c.ref); }
                if (cx.ref == Expr::Ref::CLONE) {
                    if (x.args.size() != 1) {
                        error(x, "clone 은 인자 하나를 받습니다");
                        return kindTy(Ty::Kind::UNKNOWN);
                    }
                    Ty t = check(x.args[0], nullptr);
                    if (t.kind == Ty::Kind::LAMBDA || t.kind == Ty::Kind::FUNCTION || t.kind == Ty::Kind::VOID) { error(x, "clone 할 수 있는 값이 아닙니다"); }
                    if (t.kind == Ty::Kind::INT_LITERAL) { t = builtinTy(Builtin::INT32); }
                    return t;
                }
                if (cx.ref == Expr::Ref::BUILTIN_TYPE) { return construct(e, Builtin(c.builtin)); }
                if (cx.ref == Expr::Ref::CPP_FUNCTION) {
                    const StringView name = cx.text.view();
                    const size_t sep = name.rfind(StringView("::"));
                    return cppCall(e, sep == StringView::NPOS ? StringView() : name.substr(0, sep), sep == StringView::NPOS ? name : name.substr(sep + 2),
                                   /*free*/ true);
                }
                if (c.kind == Ty::Kind::UNKNOWN) {
                    for (uint32_t a : x.args) { check(a, nullptr); }
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                error(x, String("부를 수 없는 것입니다('") + tyName(c) + "')");
                return kindTy(Ty::Kind::UNKNOWN);
            }

            /// 경고 없이 쓸 수 있는지만(const 아닌 메서드 부르기 판단).
            bool writableQuiet(uint32_t e) {
                const Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NAME) {
                    if (x.ref == Expr::Ref::FIELD) { return !constSelf_; }
                    const Local* l = findLocal(x.text.view());
                    return !l || !l->readOnly;
                }
                if (x.kind == Expr::Kind::MEMBER) { return x.deref || writableQuiet(x.a); }
                return true;
            }

            bool argsMatch(uint32_t e, const Array<Param>& params, StringView what) {
                Expr& x = u_->exprs[e];
                if (x.args.size() != params.size()) {
                    error(x, String(what) + " 인자 수가 맞지 않습니다(" + String::number(uint32_t(params.size())) + " 개)");
                    for (uint32_t a : x.args) { check(a, nullptr); }
                    return false;
                }
                bool ok = true;
                for (size_t i = 0; i < params.size(); ++i) {
                    const uint32_t a = u_->exprs[e].args[i];
                    const Ty t = check(a, &params[i].type);
                    if (!assignable(params[i].type, t)) {
                        error(u_->exprs[a], String("인자 '") + params[i].name.view() + "' 에 '" + tyName(t) + "' 를 넘길 수 없습니다('" + tyName(params[i].type) + "')");
                        ok = false;
                    }
                    coerce(a, params[i].type);
                    if (params[i].mutableRef && !writable(a)) { ok = false; }
                }
                return ok;
            }

            Ty scriptCall(uint32_t e, uint32_t function) {
                const Function& f = u_->functions[function];
                if (f.returnType.kind == Ty::Kind::UNSET) {
                    // 아직 안 본 함수: 반환 타입만 먼저 풂
                    Ty ret;
                    if (!typeOf(f.returnName.view(), f.file, f.line, f.column, f.owner, true, &ret)) { return kindTy(Ty::Kind::UNKNOWN); }
                    u_->functions[function].returnType = copyTy(ret);
                    for (Param& p : u_->functions[function].params) {
                        Ty t;
                        if (typeOf(p.typeName.view(), f.file, p.line, p.column, f.owner, false, &t)) { p.type = std::move(t); }
                    }
                }
                const Function& g = u_->functions[function];
                if (g.hook != Function::Hook::NONE) { error(u_->exprs[e], "수명 훅은 엔진이 부릅니다"); }
                argsMatch(e, g.params, String("'") + g.name.view() + "'");
                return copyTy(g.returnType);
            }

            /// float(i)·int32_t(x)·uint32_t(x)·bool(x)·vec2~4(…)·quat(x, y, z, w)·String("…")·Entity 는 없음.
            Ty construct(uint32_t e, Builtin b) {
                Expr& x = u_->exprs[e];
                Array<Ty> args;
                for (uint32_t a : x.args) { args.pushBack(check(a, nullptr)); }
                auto convertible = [&](const Ty& t) { return isNumeric(t) || t.kind == Ty::Kind::UNKNOWN || t.kind == Ty::Kind::ENUM; };
                if (b == Builtin::INT32 || b == Builtin::UINT32 || b == Builtin::FLOAT) {
                    if (args.size() != 1 || !convertible(args[0])) { error(x, String(builtinName(b)) + "(x) 는 수·enum·모르는 C++ 값 하나를 받습니다"); }
                    return builtinTy(b);
                }
                if (b == Builtin::BOOL) {
                    if (args.size() != 1 || !(isBuiltin(args[0], Builtin::BOOL) || args[0].kind == Ty::Kind::UNKNOWN || args[0].kind == Ty::Kind::HANDLE)) {
                        error(x, "bool(x) 는 bool·핸들·모르는 C++ 값 하나를 받습니다");
                    }
                    return builtinTy(b);
                }
                if (b == Builtin::VEC2 || b == Builtin::VEC3 || b == Builtin::VEC4 || b == Builtin::QUAT) {
                    const size_t n = b == Builtin::VEC2 ? 2 : b == Builtin::VEC3 ? 3 : 4;
                    bool fits = args.size() == n || (args.size() == 1 && b != Builtin::QUAT);
                    for (size_t i = 0; i < args.size(); ++i) {
                        fits = fits && (isNumeric(args[i]) || args[i].kind == Ty::Kind::UNKNOWN);
                        if (u_->exprs[x.args[i]].type.kind == Ty::Kind::INT_LITERAL) { markFloat(x.args[i]); }
                        if (isIntegral(args[i]) && args[i].kind != Ty::Kind::INT_LITERAL) { fits = false; }
                    }
                    if (!fits) { error(x, String(builtinName(b)) + "(…) 는 float " + String::number(uint32_t(n)) + " 개를 받습니다"); }
                    return builtinTy(b);
                }
                if (b == Builtin::STRING) {
                    if (args.size() != 1 || !isBuiltin(args[0], Builtin::STRING)) { error(x, "String(…) 은 글 하나를 받습니다"); }
                    return builtinTy(b);
                }
                error(x, String(builtinName(b)) + " 는 만들어 쓰지 않습니다");
                return builtinTy(b);
            }

            Ty entityCall(uint32_t e, StringView name) {
                Expr& x = u_->exprs[e];
                const bool templ = name == "getComponent" || name == "addComponent" || name == "removeComponent";
                if (templ != !x.typeArg.empty()) {
                    error(x, templ ? StringView("부품 타입을 <T> 로 적으십시오") : StringView("템플릿 인자를 받지 않습니다"));
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                if (!x.args.empty()) { error(x, String("'") + name + "' 는 인자를 받지 않습니다"); }
                if (name == "isAlive") { return builtinTy(Builtin::BOOL); }
                if (name == "destroy") { return kindTy(Ty::Kind::VOID); }
                // T: 보이는 스크립트 부품 또는 빌트인 부품(use scene)
                Ty handle = kindTy(Ty::Kind::HANDLE);
                bool found = false;
                for (uint32_t i = 0; i < u_->decls.size() && !found; ++i) {
                    const Decl& d = u_->decls[i];
                    if (d.kind == Decl::Kind::PART && d.name == x.typeArg.view() && visible(x.file, u_->files[d.pos.file].unit)) {
                        handle.ref = i;
                        found = true;
                    }
                }
                if (!found) {
                    for (const char* b : BUILTIN_PARTS) {
                        if (x.typeArg != StringView(b)) { continue; }
                        for (const Stub& s : u_->stubs) {
                            bool module = false;
                            if (!stubVisible(x.file, s, &module) || !module) { continue; }
                            for (const StubType& t : s.types) { found = found || t.name == StringView(b); }
                        }
                        handle.cpp = String(b);
                    }
                }
                if (!found) {
                    error(x, String("'") + x.typeArg.view() + "' 는 보이는 스크립트 부품이나 빌트인 부품(use scene; yr::StageTransform 등)이 아닙니다");
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                if (name == "removeComponent") { return kindTy(Ty::Kind::VOID); }
                return handle;
            }

            // ---------------------------------------------------------------- C++ 호출(엔진 모듈 스텁 시그니처)
            /// 범위 구분자 "::" 의 마지막 자리(템플릿 인자 <…> 안은 건너뜀). 없으면 NPOS.
            static size_t lastScopeSep(StringView n) {
                int depth = 0;
                size_t at = StringView::NPOS;
                for (size_t i = 0; i + 1 < n.size(); ++i) {
                    if (n[i] == '<') { ++depth; }
                    else if (n[i] == '>') { --depth; }
                    else if (depth == 0 && n[i] == ':' && n[i + 1] == ':') {
                        at = i;
                        ++i;
                    }
                }
                return at;
            }

            /// 적힌 C++ 타입 이름(const·&·* 벗긴 것)을 범위 scope(record 온 이름이나 네임스페이스)에서 풂(spec-51 JR4).
            /// 안쪽 범위부터 바깥으로 보이는 스텁 타입을 찾고, 별칭은 대상까지 풂. 기본 타입이면 BUILTIN, 스텁 타입이면 CPP(온 이름).
            bool resolveCppName(StringView name, StringView scope, uint32_t file, Ty* out, uint32_t depth) const {
                if (depth > 8) { return false; }
                if (name.startsWith("::")) {
                    name = name.substr(2);
                    scope = StringView();
                }
                struct Map { const char* cpp; Builtin b; };
                static const Map MAP[] = { { "bool", Builtin::BOOL }, { "int", Builtin::INT32 }, { "int32_t", Builtin::INT32 }, { "unsigned int", Builtin::UINT32 },
                                           { "uint32_t", Builtin::UINT32 }, { "float", Builtin::FLOAT }, { "yr::vec2", Builtin::VEC2 }, { "vec2", Builtin::VEC2 },
                                           { "yr::vec3", Builtin::VEC3 }, { "vec3", Builtin::VEC3 }, { "yr::vec4", Builtin::VEC4 }, { "vec4", Builtin::VEC4 },
                                           { "yr::quat", Builtin::QUAT }, { "quat", Builtin::QUAT }, { "yr::String", Builtin::STRING }, { "String", Builtin::STRING },
                                           { "yr::Entity", Builtin::ENTITY }, { "Entity", Builtin::ENTITY },
                                           // StringView 인자·반환은 String 값으로 넘김(yr_script_api.h 의 칸 꼴 — C++ 는 String 에서 바로 바뀜)
                                           { "yr::StringView", Builtin::STRING }, { "StringView", Builtin::STRING } };
                for (const Map& m : MAP) {
                    if (name == StringView(m.cpp)) {
                        *out = builtinTy(m.b);
                        return true;
                    }
                }
                StringView at = scope;
                for (;;) {
                    const String cand = at.empty() ? String(name) : String(at) + "::" + name;
                    for (const Stub& st : u_->stubs) {
                        bool module = false;
                        if (!stubVisible(file, st, &module)) { continue; }
                        for (const StubType& ty : st.types) {
                            if (ty.name != cand.view() || ty.isTemplate) { continue; }
                            if (ty.kind == StringView("alias") && !ty.target.empty()) {
                                const size_t sep = lastScopeSep(cand.view());
                                return resolveCppName(ty.target.view(), sep == StringView::NPOS ? StringView() : cand.view().substr(0, sep), file, out, depth + 1);
                            }
                            Ty r = kindTy(Ty::Kind::CPP);
                            r.cpp = cand.clone();
                            *out = std::move(r);
                            return true;
                        }
                    }
                    if (at.empty()) { break; }
                    const size_t sep = lastScopeSep(at);
                    at = sep == StringView::NPOS ? StringView() : at.substr(0, sep);
                }
                // 기본 타입 이름이 범위 이름을 단 꼴("yr::Entity" 는 위 표, "yr::detail::X" 같은 건 못 풂)
                return false;
            }

            /// qualType 의 타입 한 조각 → Ty(못 읽으면 false). const·& 는 벗김(쓰기 빌림 여부는 mutableRef). 이름은 scope 에서 풂.
            /// pointer 가 있으면 끝의 " *" 하나를 받아 *pointer 에 적음(칸 — 메서드 인자·반환의 포인터는 표에 없음).
            bool parseCppType(StringView s, uint32_t file, StringView scope, Ty* out, bool* mutableRef, bool* pointer = nullptr) const {
                String t(s);
                // 앞뒤 공백
                while (!t.empty() && t[0] == ' ') { t = String(t.view().substr(1)); }
                while (!t.empty() && t.back() == ' ') { t.popBack(); }
                bool isConst = false;
                if (t.view().startsWith("const ")) {
                    isConst = true;
                    t = String(t.view().substr(6));
                }
                *mutableRef = false;
                if (pointer) {
                    *pointer = false;
                    if (t.view().endsWith(" *")) {
                        *pointer = true;
                        t = String(t.view().substr(0, t.size() - 2));
                        if (t.view().endsWith(" const")) { t = String(t.view().substr(0, t.size() - 6)); }
                    }
                }
                if (t.view().endsWith(" &&")) { return false; }
                if (t.view().endsWith(" &")) {
                    *mutableRef = !isConst;
                    t = String(t.view().substr(0, t.size() - 2));
                }
                if (t.view().contains("*") || t.view().contains("(")) { return false; }
                if (t == StringView("void")) {
                    if (pointer && *pointer) { return false; }
                    *out = kindTy(Ty::Kind::VOID);
                    return true;
                }
                return resolveCppName(t.view(), scope, file, out, 0);
            }

            /// "R (A, B) const" → 반환·인자(못 읽으면 false).
            bool parseSignature(StringView q, uint32_t file, StringView scope, Ty* ret, Array<Ty>* params, Array<uint8_t>* refs, bool* retRef = nullptr) const {
                const size_t open = q.find('(');
                if (open == StringView::NPOS) { return false; }
                size_t close = q.rfind(')');
                if (close == StringView::NPOS || close < open) { return false; }
                bool unused = false;
                if (!parseCppType(q.substr(0, open), file, scope, ret, retRef ? retRef : &unused)) { return false; }
                const StringView inner = q.substr(open + 1, close - open - 1);
                if (inner.contains("...")) { return false; }
                size_t at = 0;
                while (at < inner.size()) {
                    size_t comma = inner.find(',', at);
                    if (comma == StringView::NPOS) { comma = inner.size(); }
                    const StringView part = inner.substr(at, comma - at);
                    if (!(part == "void" && at == 0 && comma == inner.size())) {
                        Ty p;
                        bool mref = false;
                        if (!parseCppType(part, file, scope, &p, &mref)) { return false; }
                        params->pushBack(std::move(p));
                        refs->pushBack(mref ? 1 : 0);
                    }
                    at = comma + 1;
                }
                return true;
            }

            /// C++ 함수·메서드 부르기. 엔진 모듈 스텁의 것이면 이름이 같은 것 중 하나라도 맞아야 하고(못 읽는 것이 있으면 그대로),
            /// 단위 C++ 의 것·스텁에 없는 메서드(데이터 멤버·템플릿 인스턴스)는 그대로 넘김.
            Ty cppCall(uint32_t e, StringView owner, StringView name, bool free = false) {
                const uint32_t file = u_->exprs[e].file;
                Array<Ty> args;
                const size_t argCount = u_->exprs[e].args.size();
                for (size_t i = 0; i < argCount; ++i) {
                    Ty t = check(u_->exprs[e].args[i], nullptr);
                    if (t.kind == Ty::Kind::FUNCTION || t.kind == Ty::Kind::VOID) { error(u_->exprs[u_->exprs[e].args[i]], "C++ 로 넘길 값이 아닙니다"); }
                    args.pushBack(std::move(t));
                }
                if (owner.empty() && !free) { return kindTy(Ty::Kind::UNKNOWN); }   // 모르는 값의 메서드
                bool anyModule = false, unreadable = false;
                Ty result = kindTy(Ty::Kind::UNKNOWN);
                for (uint32_t si = 0; si < u_->stubs.size(); ++si) {
                    const Stub& s = u_->stubs[si];
                    bool module = false;
                    if (!stubVisible(file, s, &module)) { continue; }
                    for (uint32_t fi = 0; fi < s.functions.size(); ++fi) {
                        const StubFunction& f = s.functions[fi];
                        const bool same = free ? (owner.empty() ? (f.owner.empty() && f.name == name) : (f.owner == owner && f.name == name) ||
                                                                                                        (f.owner.empty() && f.name == (String(owner) + "::" + name).view()))
                                               : (f.owner == owner && f.name == name);
                        if (!same) { continue; }
                        if (!module) { return kindTy(Ty::Kind::UNKNOWN); }   // 단위 C++: 그대로
                        anyModule = true;
                        Ty ret;
                        Array<Ty> params;
                        Array<uint8_t> refs;
                        // 시그니처 안 이름은 선언 자리 범위에서 풂(메서드는 record, 함수는 네임스페이스)
                        const size_t nameSep = lastScopeSep(f.name.view());
                        const StringView scope = !f.owner.empty() ? f.owner.view() : nameSep == StringView::NPOS ? StringView() : f.name.view().substr(0, nameSep);
                        bool retRef = false;
                        if (!parseSignature(f.type.view(), file, scope, &ret, &params, &refs, &retRef)) {
                            unreadable = true;
                            continue;
                        }
                        if (params.size() != args.size()) { continue; }
                        bool fits = true;
                        for (size_t i = 0; i < params.size() && fits; ++i) {
                            fits = assignable(params[i], args[i]) || args[i].kind == Ty::Kind::UNKNOWN || args[i].kind == Ty::Kind::LAMBDA;
                        }
                        if (!fits) { continue; }
                        for (size_t i = 0; i < params.size(); ++i) {
                            coerce(u_->exprs[e].args[i], params[i]);
                            if (refs[i]) { writable(u_->exprs[e].args[i]); }
                        }
                        u_->exprs[e].nativeStub = si;
                        u_->exprs[e].nativeItem = fi;
                        u_->exprs[e].nativeRetRef = retRef;
                        u_->exprs[e].nativeRefs = static_cast<Array<uint8_t>&&>(refs);
                        return ret.kind == Ty::Kind::VOID ? std::move(ret) : (ret.kind == Ty::Kind::CPP || ret.kind == Ty::Kind::BUILTIN ? std::move(ret) : std::move(result));
                    }
                }
                if (anyModule && !unreadable) {
                    error(u_->exprs[e], String("엔진 C++ '") + (owner.empty() ? String(name) : String(owner) + "::" + name) + "' 의 시그니처에 맞는 인자가 아닙니다");
                }
                return result;
            }

            // ---------------------------------------------------------------- 연산자
            Ty checkUnary(uint32_t e) {
                const StringView op = u_->exprs[e].text.view();
                const uint32_t a = u_->exprs[e].a;
                Ty t = check(a, nullptr);
                Expr& x = u_->exprs[e];
                if (op == "!") {
                    if (!isBuiltin(t, Builtin::BOOL) && t.kind != Ty::Kind::HANDLE) { error(x, "! 는 bool·핸들에 씁니다"); }
                    return builtinTy(Builtin::BOOL);
                }
                if (op == "~") {
                    if (!isIntegral(t)) { error(x, "~ 는 정수에 씁니다"); }
                    return t;
                }
                if (op == "-") {
                    if (!isNumeric(t) && !isVector(t)) { error(x, "- 는 수·vec 에 씁니다"); }
                    if (isBuiltin(t, Builtin::UINT32)) { error(x, "uint32_t 에 - 를 붙일 수 없습니다"); }
                    return t;
                }
                // ++ --
                if (!isNumeric(t) || t.kind == Ty::Kind::INT_LITERAL) { error(x, String(op) + " 는 수 지역·칸에 씁니다"); }
                writable(a);
                return t;
            }

            Ty checkBinary(uint32_t e) {
                const String op = u_->exprs[e].text.clone();
                const uint32_t ai = u_->exprs[e].a, bi = u_->exprs[e].b;
                Ty a = check(ai, nullptr);
                Ty b = check(bi, &a);
                Expr& x = u_->exprs[e];
                const StringView o = op.view();
                if (o == "&&" || o == "||") {
                    auto truthy = [](const Ty& t) { return isBuiltin(t, Builtin::BOOL) || t.kind == Ty::Kind::HANDLE; };
                    if (!truthy(a) || !truthy(b)) { error(x, String(o) + " 는 bool·핸들에 씁니다"); }
                    return builtinTy(Builtin::BOOL);
                }
                if (a.kind == Ty::Kind::UNKNOWN || b.kind == Ty::Kind::UNKNOWN) {
                    error(x, String("모르는 C++ 값에는 스크립트 연산 '") + o + "' 를 쓰지 않습니다 — float(x) 처럼 타입을 밝히십시오");
                    return kindTy(Ty::Kind::UNKNOWN);
                }
                // 정수 글자는 다른 쪽 타입으로
                if (a.kind == Ty::Kind::INT_LITERAL && b.kind != Ty::Kind::INT_LITERAL && isNumeric(b)) {
                    coerce(ai, b);
                    a = copyTy(b);
                }
                if (b.kind == Ty::Kind::INT_LITERAL && a.kind != Ty::Kind::INT_LITERAL && isNumeric(a)) {
                    coerce(bi, a);
                    b = copyTy(a);
                }
                if (b.kind == Ty::Kind::INT_LITERAL && isVector(a)) {
                    markFloat(bi);
                    b = builtinTy(Builtin::FLOAT);
                }
                if (a.kind == Ty::Kind::INT_LITERAL && isVector(b)) {
                    markFloat(ai);
                    a = builtinTy(Builtin::FLOAT);
                }
                const bool cmp = o == "==" || o == "!=" || o == "<" || o == ">" || o == "<=" || o == ">=";
                if (cmp) {
                    const bool eq = o == "==" || o == "!=";
                    const bool fits = sameTy(a, b) && (isNumeric(a) || (eq && (isBuiltin(a, Builtin::BOOL) || a.kind == Ty::Kind::ENUM || isBuiltin(a, Builtin::ENTITY) ||
                                                                                isBuiltin(a, Builtin::STRING))));
                    if (!fits) { error(x, String("'") + tyName(a) + "' " + o + " '" + tyName(b) + "' 는 견줄 수 없습니다"); }
                    return builtinTy(Builtin::BOOL);
                }
                const bool bit = o == "&" || o == "|" || o == "^" || o == "<<" || o == ">>" || o == "%";
                if (bit) {
                    if (!isIntegral(a) || !sameTy(a, b)) { error(x, String(o) + " 는 같은 정수 타입끼리 씁니다"); }
                    return a;
                }
                // + - * /
                if (isNumeric(a) && sameTy(a, b)) { return a; }
                if (isVector(a) && sameTy(a, b) && (o == "+" || o == "-" || (o == "*" && !isBuiltin(a, Builtin::QUAT)))) { return a; }
                if (isBuiltin(a, Builtin::QUAT) && isBuiltin(b, Builtin::QUAT) && o == "*") { return a; }
                if (isBuiltin(a, Builtin::QUAT) && isBuiltin(b, Builtin::VEC3) && o == "*") { return b; }
                if (isVector(a) && !isBuiltin(a, Builtin::QUAT) && isBuiltin(b, Builtin::FLOAT) && (o == "*" || o == "/")) { return a; }
                if (isBuiltin(a, Builtin::FLOAT) && isVector(b) && !isBuiltin(b, Builtin::QUAT) && o == "*") { return b; }
                if (isBuiltin(a, Builtin::STRING) && isBuiltin(b, Builtin::STRING) && o == "+") { return a; }
                error(x, String("'") + tyName(a) + "' " + o + " '" + tyName(b) + "' 는 쓸 수 없습니다(좁아지는 암묵 변환 없음 — float(i) 처럼 밝히십시오)");
                return a;
            }

            Ty checkAssign(uint32_t e) {
                const String op = u_->exprs[e].text.clone();
                const uint32_t ai = u_->exprs[e].a, bi = u_->exprs[e].b;
                // 옮긴 지역에 다시 대입은 됨(왼쪽은 읽기가 아님)
                {
                    const Expr& lhs = u_->exprs[ai];
                    if (lhs.kind == Expr::Kind::NAME && op == StringView("=")) {
                        if (Local* l = findLocal(lhs.text.view())) { l->moved = false; }
                    }
                }
                Ty a = check(ai, nullptr);
                const bool can = writable(ai);
                if (a.kind == Ty::Kind::FUNCTION || a.kind == Ty::Kind::LAMBDA) { error(u_->exprs[e], "함수·람다에는 대입하지 않습니다"); }
                if (op == StringView("=")) {
                    const Ty b = valueOf(bi, &a);
                    if (!assignable(a, b)) { error(u_->exprs[e], String("'") + tyName(b) + "' 를 '" + tyName(a) + "' 에 넣을 수 없습니다"); }
                    coerce(bi, a);
                    (void)can;
                    return a;
                }
                // 복합 대입: 이항 연산 규칙
                const Ty b = check(bi, &a);
                if (a.kind == Ty::Kind::UNKNOWN) { return a; }
                if (b.kind == Ty::Kind::INT_LITERAL) { coerce(bi, isVector(a) ? builtinTy(Builtin::FLOAT) : copyTy(a)); }
                const Ty bb = u_->exprs[bi].type.kind == Ty::Kind::INT_LITERAL ? copyTy(a) : copyTy(u_->exprs[bi].type);
                const StringView o = op.view().substr(0, op.size() - 1);
                bool fits = false;
                if (o == "+" || o == "-") { fits = (isNumeric(a) || isVector(a) || (isBuiltin(a, Builtin::STRING) && o == "+")) && sameTy(a, bb); }
                else if (o == "*" || o == "/") {
                    fits = (isNumeric(a) && sameTy(a, bb)) || (isVector(a) && !isBuiltin(a, Builtin::QUAT) && isBuiltin(bb, Builtin::FLOAT)) ||
                           (isBuiltin(a, Builtin::QUAT) && isBuiltin(bb, Builtin::QUAT) && o == "*");
                }
                else { fits = isIntegral(a) && sameTy(a, bb); }
                if (!fits) { error(u_->exprs[e], String("'") + tyName(a) + "' " + op.view() + " '" + tyName(bb) + "' 는 쓸 수 없습니다"); }
                return a;
            }

            // ---------------------------------------------------------------- 람다
            Ty checkLambda(uint32_t e) {
                const uint32_t li = u_->exprs[e].a;
                // 잡기: 바깥 둘레에서 값으로(이름 잡기 = 대입 규칙 — 비싼 지역은 옮김)
                Array<Local> inner;
                for (Capture& c : u_->lambdas[li].captures) {
                    Ty t;
                    if (c.init != NONE) { t = valueOf(c.init, nullptr); }
                    else {
                        // [x] 는 [x = x] 와 같음 — 지역만(칸·인자는 [x = clone(x)] 또는 싼 타입)
                        const uint32_t probe = makeName(c.name, u_->lambdas[li].file, c.line, c.column);
                        t = valueOf(probe, nullptr);
                        c.move = u_->exprs[probe].move;
                        c.init = probe;
                    }
                    if (t.kind == Ty::Kind::INT_LITERAL) { t = builtinTy(Builtin::INT32); }
                    if (t.kind == Ty::Kind::FUNCTION || t.kind == Ty::Kind::VOID) { error(u_->lambdas[li].file, c.line, c.column, "잡을 수 있는 값이 아닙니다"); }
                    c.type = copyTy(t);
                    Local l;
                    l.name = c.name.clone();
                    l.type = std::move(t);
                    l.readOnly = true;
                    l.borrowed = true;
                    l.ref = Expr::Ref::CAPTURE;
                    inner.pushBack(std::move(l));
                }
                // 안: 잡은 값 + 인자만(바깥 지역·칸은 안 보임)
                Array<Local> saved = std::move(locals_);
                locals_ = std::move(inner);
                Lambda& l = u_->lambdas[li];
                for (Param& p : l.params) {
                    Ty t;
                    if (!typeOf(p.typeName.view(), l.file, p.line, p.column, ownerDecl_, false, &t)) { continue; }
                    p.type = copyTy(t);
                    Local local;
                    local.name = p.name.clone();
                    local.type = std::move(t);
                    local.readOnly = !p.mutableRef;
                    local.borrowed = true;
                    local.ref = Expr::Ref::PARAM;
                    locals_.pushBack(std::move(local));
                }
                const Lambda* outer = lambda_;
                Ty outerReturn = std::move(lambdaReturn_);
                const bool outerInfer = inferReturn_;
                const uint32_t outerLoops = loops_;
                lambda_ = &u_->lambdas[li];
                loops_ = 0;
                if (u_->lambdas[li].returnName.empty()) {
                    inferReturn_ = true;
                    lambdaReturn_ = kindTy(Ty::Kind::UNSET);
                }
                else {
                    inferReturn_ = false;
                    Ty r;
                    typeOf(u_->lambdas[li].returnName.view(), u_->lambdas[li].file, u_->lambdas[li].line, u_->lambdas[li].column, ownerDecl_, true, &r);
                    lambdaReturn_ = std::move(r);
                }
                checkStmt(u_->lambdas[li].body);
                u_->lambdas[li].returnType = lambdaReturn_.kind == Ty::Kind::UNSET ? kindTy(Ty::Kind::VOID) : std::move(lambdaReturn_);
                lambda_ = outer;
                lambdaReturn_ = std::move(outerReturn);
                inferReturn_ = outerInfer;
                loops_ = outerLoops;
                locals_ = std::move(saved);
                Ty t = kindTy(Ty::Kind::LAMBDA);
                t.ref = li;
                return t;
            }

            uint32_t makeName(const String& name, uint32_t file, uint32_t line, uint32_t column) {
                Expr x;
                x.kind = Expr::Kind::NAME;
                x.text = name.clone();
                x.file = file;
                x.line = line;
                x.column = column;
                u_->exprs.pushBack(std::move(x));
                return uint32_t(u_->exprs.size() - 1);
            }

            Unit* u_;
            Array<Diag>* diags_;
            bool ok_ = true;
            Array<Local> locals_;
            const Function* function_ = nullptr;
            const Lambda* lambda_ = nullptr;
            uint32_t ownerDecl_ = NONE;
            bool constSelf_ = false;
            Ty returnTy_;
            Ty lambdaReturn_;
            bool inferReturn_ = false;
            uint32_t loops_ = 0;
        };
    }

    bool checkBodies(Unit* unit, Array<Diag>* diags) {
        size_t extra = 0;
        for (const Lambda& l : unit->lambdas) {
            for (const Capture& c : l.captures) { extra += c.init == NONE ? 1 : 0; }
        }
        unit->exprs.reserve(unit->exprs.size() + extra);
        Checker c(unit, diags);
        return c.run();
    }
}
