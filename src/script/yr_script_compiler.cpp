#include "yr_script_compiler.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "yr_script_front.h"

namespace yr {

    namespace {

        using yrs::Builtin;
        using yrs::Decl;
        using yrs::Expr;
        using yrs::Function;
        using yrs::Lambda;
        using yrs::Member;
        using yrs::NONE;
        using yrs::Param;
        using yrs::Stmt;
        using yrs::Ty;
        using yrs::TypeRef;
        using yrs::Unit;
        using Op = ScriptOpcode;
        using B = ScriptModuleBuilder;

        uint32_t slotsOf(uint32_t bytes) { return (bytes + 7) / 8; }
        /// 기본값으로 n 개까지 늘림.
        template<class T> void grow(Array<T>* a, size_t n) {
            while (a->size() < n) { a->pushBack(T()); }
        }
        uint32_t alignUp(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

        bool isBuiltin(const Ty& t, Builtin b) { return t.kind == Ty::Kind::BUILTIN && t.builtin == uint8_t(b); }
        /// 정수 글자는 int32_t 로 봄.
        bool isInt32(const Ty& t) { return t.kind == Ty::Kind::INT_LITERAL || isBuiltin(t, Builtin::INT32); }
        bool isUint32(const Ty& t) { return isBuiltin(t, Builtin::UINT32); }
        bool isFloat(const Ty& t) { return isBuiltin(t, Builtin::FLOAT); }
        bool isString(const Ty& t) { return isBuiltin(t, Builtin::STRING); }
        /// vec2·vec3·vec4·quat 의 성분 수(아니면 0).
        uint32_t vecWidth(const Ty& t) {
            if (t.kind != Ty::Kind::BUILTIN) { return 0; }
            switch (Builtin(t.builtin)) {
                case Builtin::VEC2: return 2;
                case Builtin::VEC3: return 3;
                case Builtin::VEC4:
                case Builtin::QUAT: return 4;
                default: return 0;
            }
        }

        Ty builtinTy(Builtin b) {
            Ty t;
            t.kind = Ty::Kind::BUILTIN;
            t.builtin = uint8_t(b);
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
        /// 칸 타입 → 식 타입(CPP·ASSET 은 그대로 표시만 — 컴파일러가 거부).
        Ty memberTy(const TypeRef& r) {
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
                default: t.kind = Ty::Kind::UNKNOWN; break;
            }
            return t;
        }

        /// FNV-1a 64.
        void fnv(uint64_t* h, const void* p, size_t n) {
            const uint8_t* b = static_cast<const uint8_t*>(p);
            for (size_t i = 0; i < n; i++) {
                *h ^= b[i];
                *h *= 1099511628211ull;
            }
        }

        /// 글 글자 원문(이스케이프 그대로) → 값. 프런트엔드가 \" \\ \n \t 만 받음.
        String unescape(StringView raw) {
            String s;
            for (size_t i = 0; i < raw.size(); i++) {
                char c = raw[i];
                if (c == '\\' && i + 1 < raw.size()) {
                    const char n = raw[++i];
                    c = n == 'n' ? '\n' : n == 't' ? '\t' : n;
                }
                s += StringView(&c, 1);
            }
            return s;
        }

        uint32_t floatBits(float f) {
            uint32_t b;
            std::memcpy(&b, &f, 4);
            return b;
        }
        /// 10진 수 글(부호 포함 가능) → float(C++ 컴파일러와 같은 가장 가까운 값).
        float parseFloat(StringView text) {
            const String z(text);
            return std::strtof(z.cStr(), nullptr);
        }
        /// 10진 정수 글(부호 포함 가능) → 아래 64비트(C++ 처럼 대상 폭으로 잘라 씀).
        uint64_t parseInt(StringView text) {
            const String z(text);
            const char* p = z.cStr();
            const bool negative = *p == '-';
            if (*p == '-' || *p == '+') { p++; }
            const uint64_t v = std::strtoull(p, nullptr, 10);
            return negative ? uint64_t(0) - v : v;
        }

        /// 타입의 배치·VM 타입.
        struct TypeInfo {
            uint32_t size = 0;
            uint32_t align = 1;
            uint16_t vm = 0;
            bool costly = false;
            bool ok = false;
            /// 엔진 C++ 타입인데 기본 생성이 없음.
            bool noDefault = false;
        };

        /// 엔진 API 를 스텁으로 옮긴 표(spec-51 JR4): unit.stubs[i] ↔ 모듈 modules[i], 그 함수·칸 k ↔ 모듈 표 번호.
        struct NativeTables {
            const ScriptApi* api = nullptr;
            Array<const ScriptApiModule*> modules;
            Array<Array<uint32_t>> functions;
            Array<Array<uint32_t>> fields;
        };

        /// 권한이 연 모듈의 표를 스텁으로(검사가 이름·시그니처를 맞댐). core(Entity)는 스텁이 아님 — 컴파일러가 바로 찾음.
        void buildStubs(const ScriptApi& api, const ScriptPermissions& perm, Unit* u, NativeTables* n) {
            n->api = &api;
            for (uint32_t mi = 0; mi < api.moduleCount(); mi++) {
                const ScriptApiModule& m = api.module(mi);
                if (StringView(m.name) == "core" || !perm.moduleOpen(StringView(m.name))) { continue; }
                yrs::Stub st;
                st.name = String(m.name);
                Array<uint32_t> functions, fields;
                auto removedType = [&](StringView name) {
                    for (uint32_t k = 0; k < m.typeCount; k++) {
                        if (StringView(m.types[k].name) != name) { continue; }
                        return ((m.types[k].flags & ScriptApiType::OUTSIDE) != 0 && !perm.outside) || perm.symbolRemoved(name);
                    }
                    return false;
                };
                for (uint32_t k = 0; k < m.typeCount; k++) {
                    const ScriptApiType& t = m.types[k];
                    if (removedType(StringView(t.name))) { continue; }
                    yrs::StubType ty;
                    ty.name = String(t.name);
                    ty.kind = String(t.kind);
                    ty.complete = true;
                    ty.outside = (t.flags & ScriptApiType::OUTSIDE) != 0;
                    ty.target = String(t.target);
                    st.types.pushBack(static_cast<yrs::StubType&&>(ty));
                }
                for (uint32_t k = 0; k < m.functionCount; k++) {
                    const ScriptApiFunction& f = m.functions[k];
                    const StringView owner(f.owner);
                    // 연결 함수가 없는 줄(칸 꼴에 못 드는 반환·인자 — 템플릿이 nullptr 를 줌)은 없는 것과 같음
                    if (!f.thunk || ((f.flags & ScriptApiFunction::OUTSIDE) != 0 && !perm.outside)) { continue; }
                    if (owner.empty() ? perm.symbolRemoved(StringView(f.name)) : (removedType(owner) || perm.symbolRemoved((String(owner) + "::" + f.name).view()))) {
                        continue;
                    }
                    yrs::StubFunction sf;
                    sf.owner = String(owner);
                    sf.name = String(f.name);
                    sf.type = String(f.type);
                    sf.isStatic = (f.flags & ScriptApiFunction::STATIC) != 0;
                    sf.outside = (f.flags & ScriptApiFunction::OUTSIDE) != 0;
                    st.functions.pushBack(static_cast<yrs::StubFunction&&>(sf));
                    functions.pushBack(k);
                }
                for (uint32_t k = 0; k < m.fieldCount; k++) {
                    const ScriptApiField& f = m.fields[k];
                    if (removedType(StringView(f.owner)) || perm.symbolRemoved((String(f.owner) + "::" + f.name).view())) { continue; }
                    yrs::StubField sf;
                    sf.owner = String(f.owner);
                    sf.name = String(f.name);
                    sf.type = String(f.type);
                    st.fields.pushBack(static_cast<yrs::StubField&&>(sf));
                    fields.pushBack(k);
                }
                u->stubs.pushBack(static_cast<yrs::Stub&&>(st));
                n->modules.pushBack(&m);
                n->functions.pushBack(static_cast<Array<uint32_t>&&>(functions));
                n->fields.pushBack(static_cast<Array<uint32_t>&&>(fields));
            }
        }

        /// 자리: 프레임 칸(slot)의 값 또는 포인터 칸(slot)이 가리키는 값 — 둘 다 byte 오프셋을 더함.
        struct Place {
            bool frame = true;
            uint16_t slot = 0;
            uint32_t offset = 0;
            /// 프레임 변수(임시) 통째 — 칸을 MOV 로 다룰 수 있음. 멤버·성분(오프셋 0 이어도)은 아님: 같은 칸의 다른 바이트를 덮지 않게.
            bool whole = true;
        };

        /// 지역·인자·잡은 값.
        struct Var {
            String name;
            Ty type;
            Place place;
            /// 이 함수가 소유한 비싼 값(파괴할 것) — 아니면 0xFFFF.
            uint16_t owned = 0xFFFF;
            /// owned: 지금 열린 산 구간의 시작 pc.
            uint32_t liveStart = 0;
        };

        /// 한 식 안의 비싼 임시(문 끝에서 역순 파괴).
        struct Temp {
            uint16_t slot = 0;
            uint16_t type = 0;
            uint32_t liveStart = 0;
        };

        struct Loop {
            /// 반복에 들어갈 때 vars_ 수(break·continue 가 그 위를 파괴).
            uint32_t varMark = 0;
            Array<uint32_t> breaks;
            Array<uint32_t> continues;
        };

        class Gen {
        public:
            Gen(Unit* unit, Array<yrs::Diag>* diags, const NativeTables* natives, bool optimize)
                : u_(unit), diags_(diags), n_(natives), optimize_(optimize) {}

            bool run(ScriptModule* out, uint64_t hash) {
                b_.setSourceHash(hash);
                for (uint32_t i = 0; i < u_->files.size(); i++) { b_.file(u_->files[i].path.view()); }
                // 선언 배치(부품·struct) — 칸 타입이 해석에서 못 쓰는 것이면 오류
                grow(&declInfo_, u_->decls.size());
                grow(&offsets_, u_->decls.size());
                for (uint32_t d = 0; d < u_->decls.size(); d++) {
                    if (u_->decls[d].kind != Decl::Kind::ENUM) { declType(d); }
                }
                // 함수 머리(몸보다 먼저 — 서로 부름)
                grow(&funcIndex_, u_->functions.size());
                for (uint32_t f = 0; f < u_->functions.size(); f++) {
                    funcIndex_[f] = NONE;
                    const Function& fn = u_->functions[f];
                    // 수명 훅(Entity 인자)은 엔진 표가 있을 때만 "Part::update" 로 짓기만 함 — 엔진이 부르는 길은 JR5
                    if (fn.hook != Function::Hook::NONE && !n_) { continue; }
                    if (fn.hook == Function::Hook::ON_RELOAD && !YR_SCRIPT_RELOAD) { continue; }   // 리로드 없는 빌드는 짓지 않음(굽기처럼 버림)
                    if (fn.owner != NONE && !declInfo_[fn.owner].ok) { continue; }
                    String name = fn.owner == NONE ? fn.name.clone() : u_->decls[fn.owner].name + "::" + fn.name.view();
                    uint32_t params = fn.owner == NONE ? 0 : 1;
                    bool ok = true;
                    for (const Param& p : fn.params) { ok = paramSlots(p, &params, fn.file, p.line, p.column) && ok; }
                    uint16_t ret = B::VOID;
                    if (fn.returnType.kind != Ty::Kind::VOID) {
                        const TypeInfo ti = typeInfo(fn.returnType, fn.file, fn.line, fn.column);
                        ok = ok && ti.ok;
                        ret = ti.vm;
                    }
                    if (!ok) { continue; }
                    funcIndex_[f] = b_.function(name.view(), fn.file, uint16_t(params), 0, ret);
                }
                grow(&initIndex_, u_->decls.size());
                for (uint32_t d = 0; d < u_->decls.size(); d++) {
                    initIndex_[d] = NONE;
                    if (n_ && u_->decls[d].kind == Decl::Kind::PART && declInfo_[d].ok) {
                        initIndex_[d] = b_.function((u_->decls[d].name + "::$init").view(), u_->decls[d].pos.file, 1, 0, B::VOID);
                    }
                }
                grow(&lambdaIndex_, u_->lambdas.size());
                grow(&lambdaType_, u_->lambdas.size());
                grow(&lambdaOffsets_, u_->lambdas.size());
                for (uint32_t l = 0; l < u_->lambdas.size(); l++) {
                    lambdaIndex_[l] = NONE;
                    const Lambda& lm = u_->lambdas[l];
                    if (lm.returnType.kind == Ty::Kind::UNSET) { continue; }   // 검사가 안 닿은 람다(쓰이지 않는 함수 안)
                    if (!closureType(l)) { continue; }
                    uint32_t params = 1;
                    bool ok = true;
                    for (const Param& p : lm.params) { ok = paramSlots(p, &params, lm.file, p.line, p.column) && ok; }
                    uint16_t ret = B::VOID;
                    if (lm.returnType.kind != Ty::Kind::VOID) {
                        const TypeInfo ti = typeInfo(lm.returnType, lm.file, lm.line, lm.column);
                        ok = ok && ti.ok;
                        ret = ti.vm;
                    }
                    if (!ok) { continue; }
                    char name[32];
                    std::snprintf(name, sizeof(name), "lambda#%u", l);
                    lambdaIndex_[l] = b_.function(StringView(name), lm.file, uint16_t(params), 0, ret);
                }
                if (!ok_) { return false; }
                for (uint32_t f = 0; f < u_->functions.size(); f++) {
                    if (funcIndex_[f] != NONE) { compileFunction(f); }
                }
                for (uint32_t l = 0; l < u_->lambdas.size(); l++) {
                    if (lambdaIndex_[l] != NONE) { compileLambda(l); }
                }
                // 해석 부품 기술(spec-51 JR5): 장 칸·초깃값 함수·수명 훅 번호
                for (uint32_t d = 0; d < u_->decls.size(); d++) {
                    if (u_->decls[d].kind == Decl::Kind::PART && declInfo_[d].ok && initIndex_[d] != NONE) { partInfo(d); }
                }
                if (!ok_) { return false; }
                // 몸을 다 지은 뒤(부른 함수의 프레임 칸 수까지 정해짐) 함수마다 최적화(spec-57 JO2)
                if (optimize_) {
                    uint32_t count = 0;   // 빌더 함수 번호는 차례로 — 가장 큰 번호 + 1
                    for (uint32_t v : funcIndex_) { count = v != NONE && v + 1 > count ? v + 1 : count; }
                    for (uint32_t v : initIndex_) { count = v != NONE && v + 1 > count ? v + 1 : count; }
                    for (uint32_t v : lambdaIndex_) { count = v != NONE && v + 1 > count ? v + 1 : count; }
                    for (uint32_t f = 0; f < count; f++) { b_.optimize(f); }
                }
                String why;
                if (!b_.finish(out, &why)) {
                    // 컴파일러가 잘못 지은 것 — 원본 탓이 아님
                    error(0, 0, 0, String("내부 오류(바이트코드 검사): ") + why.view());
                    return false;
                }
                return true;
            }

        private:
            // ================================================================ 진단
            void error(uint32_t file, uint32_t line, uint32_t column, StringView message) {
                yrs::Diag d;
                d.pos.file = file;
                d.pos.line = line;
                d.pos.column = column;
                d.message = String(message);
                diags_->pushBack(static_cast<yrs::Diag&&>(d));
                ok_ = false;
            }
            void error(const Expr& e, StringView message) { error(e.file, e.line, e.column, message); }
            /// 해석 부분집합 밖.
            void notInterpreted(uint32_t file, uint32_t line, uint32_t column, StringView what) {
                error(file, line, column, String("해석 단위에서는 아직 ") + what + " 를 쓸 수 없습니다(엔진 C++ 연결은 spec-51 JR4)");
            }

            // ================================================================ 타입
            TypeInfo typeInfo(const Ty& t, uint32_t file, uint32_t line, uint32_t column) {
                TypeInfo ti;
                switch (t.kind) {
                    case Ty::Kind::INT_LITERAL:
                        ti = scalar(4, B::I32);
                        break;
                    case Ty::Kind::BUILTIN:
                        switch (Builtin(t.builtin)) {
                            case Builtin::BOOL: ti = scalar(1, B::BOOL); break;
                            case Builtin::INT32: ti = scalar(4, B::I32); break;
                            case Builtin::UINT32: ti = scalar(4, B::U32); break;
                            case Builtin::FLOAT: ti = scalar(4, B::F32); break;
                            case Builtin::VEC2: ti = vec(8, 4, B::VEC2); break;
                            case Builtin::VEC3: ti = vec(12, 4, B::VEC3); break;
                            case Builtin::VEC4: ti = vec(16, 16, B::VEC4); break;
                            case Builtin::QUAT: ti = vec(16, 16, B::QUAT); break;
                            case Builtin::STRING:
                                ti.size = uint32_t(sizeof(String));
                                ti.align = uint32_t(alignof(String));
                                ti.vm = B::STRING;
                                ti.costly = true;
                                ti.ok = true;
                                break;
                            case Builtin::ENTITY:
                                if (n_) { ti = nativeInfo(StringView("yr::Entity"), file, line, column); }
                                else { notInterpreted(file, line, column, "Entity"); }
                                break;
                        }
                        break;
                    case Ty::Kind::ENUM: ti = enumInfo(t.ref); break;
                    case Ty::Kind::STRUCT:
                    case Ty::Kind::PART:
                        declType(t.ref);
                        ti = declInfo_[t.ref];
                        if (!ti.ok) { error(file, line, column, String("'") + u_->decls[t.ref].name.view() + "' 는 해석 단위에서 못 쓰는 칸을 가집니다"); }
                        break;
                    case Ty::Kind::LAMBDA:
                        if (closureType(t.ref)) { ti = lambdaType_[t.ref]; }
                        break;
                    case Ty::Kind::CPP:
                        if (n_) { ti = nativeInfo(t.cpp.view(), file, line, column); }
                        else { notInterpreted(file, line, column, String("C++ 타입 '") + t.cpp.view() + "'"); }
                        break;
                    case Ty::Kind::ASSET: notInterpreted(file, line, column, "애셋 칸"); break;
                    case Ty::Kind::HANDLE:
                        // 부품 핸들 = (부품 종류(타입에 있음), Entity) — 값은 Entity. 빌트인·스크립트 부품 같음(JR5b-2)
                        if (n_) { ti = nativeInfo(StringView("yr::Entity"), file, line, column); }
                        else { notInterpreted(file, line, column, "부품 핸들"); }
                        break;
                    case Ty::Kind::UNKNOWN:
                        if (n_) { error(file, line, column, "타입을 모르는 C++ 값입니다(엔진 표에 없는 타입이거나 시그니처를 못 읽는 함수·칸) — 해석 단위에서 쓸 수 없습니다"); }
                        else { notInterpreted(file, line, column, "C++ 값"); }
                        break;
                    default: error(file, line, column, "값 타입이 아닙니다"); break;
                }
                return ti;
            }
            static TypeInfo scalar(uint32_t size, uint16_t vm) {
                TypeInfo ti;
                ti.size = size;
                ti.align = size;
                ti.vm = vm;
                ti.ok = true;
                return ti;
            }
            static TypeInfo vec(uint32_t size, uint32_t align, uint16_t vm) {
                TypeInfo ti;
                ti.size = size;
                ti.align = align;
                ti.vm = vm;
                ti.ok = true;
                return ti;
            }
            TypeInfo enumInfo(uint32_t decl) {
                switch (u_->decls[decl].underlying) {
                    case yrs::IntType::INT8: return scalar(1, B::I8);
                    case yrs::IntType::UINT8: return scalar(1, B::U8);
                    case yrs::IntType::INT16: return scalar(2, B::I16);
                    case yrs::IntType::UINT16: return scalar(2, B::U16);
                    case yrs::IntType::UINT32: return scalar(4, B::U32);
                    case yrs::IntType::INT64: return scalar(8, B::I64);
                    case yrs::IntType::UINT64: return scalar(8, B::U64);
                    default: return scalar(4, B::I32);
                }
            }
            /// enum 밑 타입이 64비트인지·부호 있는지.
            bool enumWide(uint32_t decl) const {
                const yrs::IntType t = u_->decls[decl].underlying;
                return t == yrs::IntType::INT64 || t == yrs::IntType::UINT64;
            }
            bool enumSigned(uint32_t decl) const {
                const yrs::IntType t = u_->decls[decl].underlying;
                return t == yrs::IntType::NONE || t == yrs::IntType::INT8 || t == yrs::IntType::INT16 || t == yrs::IntType::INT32 || t == yrs::IntType::INT64;
            }

            // ================================================================ 엔진(spec-51 JR4)
            /// 이름의 엔진 타입(연 모듈 → core). 없으면 nullptr.
            const ScriptApiType* apiTypeOf(StringView name, StringView* module) const {
                if (!n_) { return nullptr; }
                for (const ScriptApiModule* m : n_->modules) {
                    for (uint32_t k = 0; k < m->typeCount; k++) {
                        if (StringView(m->types[k].name) == name) {
                            *module = StringView(m->name);
                            return &m->types[k];
                        }
                    }
                }
                const ScriptApiType* t = n_->api->findType(StringView("core"), name);
                if (t) { *module = StringView("core"); }
                return t;
            }
            TypeInfo nativeInfo(StringView name, uint32_t file, uint32_t line, uint32_t column) {
                TypeInfo ti;
                StringView module;
                const ScriptApiType* t = apiTypeOf(name, &module);
                if (!t) {
                    error(file, line, column, String("엔진 표에 없는 C++ 타입 '") + name + "'");
                    return ti;
                }
                if ((t->flags & ScriptApiType::VALUE) == 0) {
                    error(file, line, column, String("C++ 타입 '") + name + "' 는 값으로 담을 수 없습니다(복사·대입·파괴가 안 됨) — 포인터 칸·부품으로만 닿습니다");
                    return ti;
                }
                ti.size = t->size;
                ti.align = t->align;
                ti.vm = b_.apiType(module, *t);
                ti.costly = t->ops != nullptr;
                ti.noDefault = (t->flags & ScriptApiType::DEFAULT) == 0;
                ti.ok = true;
                return ti;
            }
            /// 검사가 고른 엔진 함수·칸(stubs[s] 의 k 번째).
            const ScriptApiFunction& apiFunction(uint32_t s, uint32_t k) const { return n_->modules[s]->functions[n_->functions[s][k]]; }
            const ScriptApiField& apiField(uint32_t s, uint32_t k) const { return n_->modules[s]->fields[n_->fields[s][k]]; }
            /// core 모듈의 함수(Entity).
            const ScriptApiFunction* coreFunction(StringView owner, StringView name) const {
                const ScriptApiModule* m = n_ ? n_->api->findModule(StringView("core")) : nullptr;
                for (uint32_t k = 0; m && k < m->functionCount; k++) {
                    if (StringView(m->functions[k].owner) == owner && StringView(m->functions[k].name) == name) { return &m->functions[k]; }
                }
                return nullptr;
            }
            /// 핸들 타입 t 의 부품 표 번호(PGET·PHAS·PATTACH·PREMOVE). 스크립트 부품은 이름만(단위가 등록한 뒤 묶음 — ScriptRuntime),
            /// 빌트인은 등록표에서 찾고 없으면 알림.
            uint32_t partIndex(const Ty& t, const Expr& x) {
                if (t.ref != NONE) { return b_.part(StringView(), u_->decls[t.ref].name.view(), ScriptPartBind::unbound()); }
                return builtinPartIndex(t.cpp.view(), x);
            }
            uint32_t builtinPartIndex(StringView cpp, const Expr& x) {
                StringView module;
                const ScriptApiType* t = apiTypeOf(cpp, &module);
                ScriptPartBind bind;
                if (!t || !n_->api->findPart(*t, &bind)) {
                    error(x, String("부품 '") + cpp + "' 를 찾을 등록표가 없습니다(ScriptApi 의 registry 에 빌트인 부품을 등록하십시오)");
                    return 0;
                }
                return b_.part(module, cpp, bind);
            }
            /// getComponent·addComponent·removeComponent<T> 의 T 핸들 타입(removeComponent 는 식 타입이 void 라 T 에서 다시 찾음 — 검사가 이미 고름).
            Ty handleOfTypeArg(const Expr& x) const {
                Ty h;
                h.kind = Ty::Kind::HANDLE;
                for (uint32_t i = 0; i < u_->decls.size(); i++) {
                    if (u_->decls[i].kind == Decl::Kind::PART && u_->decls[i].name == x.typeArg.view()) {   // 해석 단위 원본은 한 단위(이름 겹침은 검사가 막음)
                        h.ref = i;
                        return h;
                    }
                }
                h.cpp = x.typeArg.clone();
                return h;
            }
            /// 핸들 식이 가리키는 부품 객체 포인터 칸(떨어졌으면 그 부름 중단).
            uint16_t handleObject(uint32_t e, uint32_t line) {
                const uint32_t part = partIndex(u_->exprs[e].type, u_->exprs[e]);
                const uint16_t entity = address(e);
                const uint16_t d = alloc(1);
                emit(Op::PGET, d, entity, part, line);
                return d;
            }
            /// 받는 식(메서드의 self·칸의 객체)의 포인터 칸.
            uint16_t objectPointer(uint32_t e, uint32_t line) {
                if (u_->exprs[e].type.kind == Ty::Kind::HANDLE) { return handleObject(e, line); }
                return pointerTo(isLvalue(e) ? place(e) : materialize(e), line);
            }
            /// 엔진 칸(MEMBER — 검사가 고름)의 자리. 포인터 칸은 따라감(null 이면 중단).
            Place nativeField(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const uint16_t obj = objectPointer(x.a, line);
                const uint32_t ref = b_.field(StringView(n_->modules[x.nativeStub]->name), apiField(x.nativeStub, x.nativeItem));
                const uint16_t d = alloc(1);
                emit(Op::NFIELD, d, obj, ref, line);
                Place p;
                p.frame = false;
                p.slot = d;
                if (x.fieldPointer) {
                    const uint16_t q = alloc(1);
                    emit(Op::LDB, q, d, uint32_t(sizeof(void*)), line);
                    emit(Op::PCHECK, q, 0, 0, line);
                    p.slot = q;
                }
                return p;
            }
            /// 받는 식이 부작용 없는 사슬(이름·칸)인지 — 인자 뒤에 풀어도 같음.
            bool pureChain(uint32_t e) const {
                const Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NAME) { return true; }
                if (x.kind == Expr::Kind::MEMBER) { return pureChain(x.a); }
                return false;
            }
            /// 식 안에 부르기가 있는지(쓰기 참조만 보면 refOnly).
            bool containsCall(uint32_t e, bool refOnly) const {
                if (e == NONE) { return false; }
                const Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::LAMBDA) { return false; }
                if (x.kind == Expr::Kind::CALL && (!refOnly || (x.nativeStub != NONE && x.nativeRetRef))) { return true; }
                if (containsCall(x.a, refOnly) || containsCall(x.b, refOnly) || containsCall(x.c, refOnly)) { return true; }
                for (uint32_t a : x.args) {
                    if (containsCall(a, refOnly)) { return true; }
                }
                return false;
            }
            /// 쓰기 참조(포인터 칸) 반환을 자리로 쓰는 부르기.
            bool refCall(uint32_t e) const {
                const Expr& x = u_->exprs[e];
                return x.kind == Expr::Kind::CALL && x.nativeStub != NONE && x.nativeRetRef;
            }
            /// 검사는 싸다고 보지만(복사) VM 에서는 비싼 값(Entity·빌트인 부품 핸들): 옮기지 않은 자리에서 읽으면 복사.
            static bool copiedCostly(const Ty& t) { return isBuiltin(t, Builtin::ENTITY) || t.kind == Ty::Kind::HANDLE; }

            /// 엔진 함수 f(모듈 module)를 부름. selfExpr 은 메서드의 받는 식(NONE 이면 함수·static). 인자는 왼쪽부터 셈, 받는 쪽은 사슬이면
            /// 인자 뒤에 풂(엔진 포인터가 인자 셈 동안 낡지 않게). 결과 칸(void 면 0). retRef 면 그 칸이 포인터(null 이면 중단).
            uint16_t nativeInvoke(const Expr& x, StringView module, const ScriptApiFunction& f, uint32_t selfExpr, const Array<uint32_t>& args,
                                  const Array<uint8_t>& refs, const Ty& ret, bool retRef) {
                const uint32_t line = x.line;
                uint16_t selfPtr = 0xFFFF;
                if (selfExpr != NONE && !pureChain(selfExpr)) {
                    if (containsCall(selfExpr, true)) {
                        for (uint32_t a : args) {
                            if (containsCall(a, false)) {
                                error(x, "받는 쪽이 엔진의 쓰기 참조인 동안 인자에서 다시 부를 수 없습니다 — 받는 쪽이나 인자를 지역에 먼저 담으십시오");
                                return 0;
                            }
                        }
                    }
                    selfPtr = objectPointer(selfExpr, line);
                }
                // 칸 배치(yr_script_api.h scriptArgSlot)
                Array<uint32_t> offs;
                Array<TypeInfo> infos;
                uint32_t at = selfExpr != NONE ? 1 : 0;
                for (uint32_t i = 0; i < args.size(); i++) {
                    const bool r = i < refs.size() && refs[i] != 0;
                    TypeInfo ti;
                    if (r) {
                        ti.size = 8;
                        ti.align = 8;
                        ti.ok = true;
                    }
                    else { ti = typeInfo(u_->exprs[args[i]].type, x.file, line, x.column); }
                    if (!ti.ok) { return 0; }
                    at = scriptArgSlot(at, ti.align);
                    offs.pushBack(at);
                    at += r ? 1 : slotsOf(ti.size);
                    infos.pushBack(ti);
                }
                const uint32_t argSlots = at;
                TypeInfo ri;
                uint32_t retSlots = 0;
                if (ret.kind != Ty::Kind::VOID) {
                    if (retRef) { retSlots = 1; }
                    else {
                        ri = typeInfo(ret, x.file, line, x.column);
                        if (!ri.ok) { return 0; }
                        retSlots = slotsOf(ri.size);
                    }
                }
                if (top_ & 1) { alloc(1); }
                const uint16_t base = uint16_t(top_);
                const uint32_t span = argSlots > retSlots ? argSlots : retSlots;
                alloc(span == 0 ? 1 : span);
                const uint32_t tempMark = uint32_t(temps_.size());
                // 인자를 부를 자리에 바로 지음(비싼 값은 연결 함수가 파괴 — 그때까지 파괴 표로 지킴)
                Array<ScriptField> costly;
                Array<uint32_t> costlyStart;
                for (uint32_t i = 0; i < args.size(); i++) {
                    const uint32_t a = args[i];
                    const uint16_t slot = uint16_t(base + offs[i]);
                    if (i < refs.size() && refs[i] != 0) {
                        const uint16_t ptr = pointerTo(place(a), line);
                        emit(Op::MOV, slot, ptr, 0, line);
                        continue;
                    }
                    Place p;
                    p.slot = slot;
                    if (infos[i].costly) {
                        if (isLvalue(a) && !u_->exprs[a].move) {
                            // 산 값(지역·칸·인자)은 복사해 넘김(const T&·값 인자 — C++ 와 같음)
                            const uint16_t src = address(a);
                            const uint16_t dst = pointerTo(p, line);
                            emit(Op::VCOPY, dst, src, infos[i].vm, line);
                        }
                        else { constructAt(a, p, u_->exprs[a].type); }
                        ScriptField c;
                        c.offset = offs[i];
                        c.type = infos[i].vm;
                        costly.pushBack(c);
                        costlyStart.pushBack(here());
                    }
                    else { constructAt(a, p, u_->exprs[a].type); }
                }
                if (!ok_) { return 0; }
                if (selfExpr != NONE) {
                    if (selfPtr == 0xFFFF) { selfPtr = objectPointer(selfExpr, line); }
                    emit(Op::MOV, base, selfPtr, 0, line);
                }
                const uint16_t retVm = ret.kind == Ty::Kind::VOID || retRef ? B::VOID : ri.vm;
                const uint32_t native = b_.native(module, f, uint16_t(argSlots), retVm, retRef, costly.data(), uint32_t(costly.size()));
                const uint32_t pc = emit(Op::NCALL, base, native, 0, line);
                for (uint32_t i = 0; i < costly.size(); i++) { b_.live(func_, uint16_t(base + costly[i].offset), costly[i].type, costlyStart[i], pc + 1); }
                // 인자 셈이 위 칸에 임시를 남겼으면 그 칸은 문 끝까지 지킴
                if (temps_.size() == tempMark) { top_ = base + (retSlots == 0 ? 1 : retSlots); }
                if (ret.kind == Ty::Kind::VOID) { return 0; }
                if (retRef) { emit(Op::PCHECK, base, 0, 0, line); }
                else if (ri.costly) { ownTemp(base, ri.vm); }
                return base;
            }

            /// 핸들 식의 참·거짓(부품이 붙어 있는가) 또는 bool 값.
            uint16_t truth(uint32_t e) {
                const Expr& x = u_->exprs[e];
                if (x.type.kind == Ty::Kind::HANDLE && n_) {
                    const uint32_t part = partIndex(x.type, x);
                    const uint16_t entity = address(e);
                    const uint16_t d = alloc(1);
                    emit(Op::PHAS, d, entity, part, x.line);
                    return d;
                }
                return value(e);
            }

            /// 부품·struct 의 배치(C++ 와 같은 자연 정렬). 처음 부를 때 VM 타입을 만듦.
            void declType(uint32_t d) {
                if (declState_.size() < u_->decls.size()) {
                    grow(&declState_, u_->decls.size());
                    for (uint8_t& s : declState_) { s = 0; }
                }
                if (declState_[d] != 0) { return; }
                declState_[d] = 1;
                const Decl& decl = u_->decls[d];
                TypeInfo ti;
                bool ok = true;
                uint32_t size = 0, align = 1;
                Array<ScriptField> fields;
                Array<uint32_t>& offs = offsets_[d];
                offs.clear();
                for (const Member& m : decl.members) {
                    const Ty mt = memberTy(m.type);
                    const TypeInfo mi = typeInfo(mt, m.pos.file, m.pos.line, m.pos.column);
                    if (!mi.ok) {
                        ok = false;
                        offs.pushBack(0);
                        continue;
                    }
                    size = alignUp(size, mi.align);
                    offs.pushBack(size);
                    ScriptField f;
                    f.offset = size;
                    f.type = mi.vm;
                    fields.pushBack(f);
                    size += mi.size;
                    align = mi.align > align ? mi.align : align;
                    ti.costly = ti.costly || mi.costly;
                }
                if (ok) {
                    size = size == 0 ? 1 : alignUp(size, align);
                    ti.size = size;
                    ti.align = align;
                    ti.vm = b_.structType(decl.name.view(), size, align, fields.data(), uint32_t(fields.size()));
                    ti.ok = true;
                }
                declInfo_[d] = ti;
                declState_[d] = 2;
            }

            /// 람다 l 의 클로저 타입(잡은 값을 적힌 차례로 — C++ 클로저와 같은 꼴일 필요는 없음, 안에서만 씀).
            bool closureType(uint32_t l) {
                if (lambdaType_[l].ok) { return true; }
                const Lambda& lm = u_->lambdas[l];
                TypeInfo ti;
                uint32_t size = 0, align = 1;
                Array<ScriptField> fields;
                Array<uint32_t>& offs = lambdaOffsets_[l];
                offs.clear();
                for (const yrs::Capture& c : lm.captures) {
                    const TypeInfo ci = typeInfo(c.type, lm.file, c.line, c.column);
                    if (!ci.ok) { return false; }
                    size = alignUp(size, ci.align);
                    offs.pushBack(size);
                    ScriptField f;
                    f.offset = size;
                    f.type = ci.vm;
                    fields.pushBack(f);
                    size += ci.size;
                    align = ci.align > align ? ci.align : align;
                    ti.costly = ti.costly || ci.costly;
                }
                ti.size = size == 0 ? 1 : alignUp(size, align);
                ti.align = align;
                char name[32];
                std::snprintf(name, sizeof(name), "closure#%u", l);
                ti.vm = b_.structType(StringView(name), ti.size, align, fields.data(), uint32_t(fields.size()));
                ti.ok = true;
                lambdaType_[l] = ti;
                return true;
            }

            /// 인자 하나가 차지하는 칸: 비싼 타입·쓰기 빌림은 포인터 칸 하나, 싼 타입은 값.
            bool paramSlots(const Param& p, uint32_t* slots, uint32_t file, uint32_t line, uint32_t column) {
                const TypeInfo ti = typeInfo(p.type, file, line, column);
                if (!ti.ok) { return false; }
                *slots += p.mutableRef || ti.costly ? 1 : slotsOf(ti.size);
                return true;
            }

            // ================================================================ 함수
            void beginFunction(uint32_t vmFunc, uint32_t file) {
                func_ = vmFunc;
                file_ = file;
                vars_.clear();
                temps_.clear();
                loops_.clear();
                top_ = 0;
                maxTop_ = 0;
            }

            /// 인자들을 지역으로(hidden 은 self·클로저 포인터 칸 0 — 이미 vars_ 에 있음).
            void bindParams(const Array<Param>& params) {
                for (const Param& p : params) {
                    const TypeInfo ti = typeInfo(p.type, file_, p.line, p.column);
                    Var v;
                    v.name = p.name.clone();
                    v.type = copyTy(p.type);
                    if (p.mutableRef || ti.costly) {
                        v.place.frame = false;
                        v.place.slot = alloc(1);
                    }
                    else { v.place.slot = alloc(slotsOf(ti.size)); }
                    vars_.pushBack(static_cast<Var&&>(v));
                }
            }

            void compileFunction(uint32_t f) {
                const Function& fn = u_->functions[f];
                beginFunction(funcIndex_[f], fn.file);
                selfDecl_ = fn.owner;
                lambda_ = NONE;
                if (fn.owner != NONE) {
                    Var self;
                    self.name = String("\x01self");
                    self.place.frame = true;
                    self.place.slot = alloc(1);
                    vars_.pushBack(static_cast<Var&&>(self));
                }
                bindParams(fn.params);
                finishBody(fn.returnType, fn.body, fn.line);
            }

            /// 부품 d 의 기술 한 줄과 초깃값 함수 "Part::$init"(self 포인터 — 0 으로 채운 빈 자리에 칸 초깃값을 지음).
            void partInfo(uint32_t d) {
                const Decl& decl = u_->decls[d];
                ScriptPartInfo info;
                info.name = decl.name.clone();
                info.type = declInfo_[d].vm;
                info.size = declInfo_[d].size;
                info.align = declInfo_[d].align;
                Array<String> names;
                names.pushBack(String());
                partFields(d, 0, names, &info.fields);
                info.init = initIndex_[d];
                beginFunction(info.init, decl.pos.file);
                selfDecl_ = NONE;
                lambda_ = NONE;
                const uint16_t self = alloc(1);
                Place p;
                p.frame = false;
                p.slot = self;
                p.whole = false;
                Ty t;
                t.kind = Ty::Kind::PART;
                t.ref = d;
                defaultConstruct(p, t, decl.pos.line);
                b_.emit(func_, Op::RET, 0, 0, 0, decl.pos.line);
                b_.setFrameSlots(func_, uint16_t(maxTop_ == 0 ? 1 : maxTop_));
                for (uint32_t m : decl.methods) {
                    const Function& fn = u_->functions[m];
                    if (fn.hook == Function::Hook::NONE || funcIndex_[m] == NONE) { continue; }
                    if (fn.hook == Function::Hook::UPDATE) { info.update = funcIndex_[m]; }
                    else if (fn.hook == Function::Hook::ON_READY) { info.onReady = funcIndex_[m]; }
                    else if (fn.hook == Function::Hook::ON_RELOAD) { info.onReload = funcIndex_[m]; }
                    else { info.onDestroy = funcIndex_[m]; }
                }
                b_.partInfo(static_cast<ScriptPartInfo&&>(info));
            }
            /// 장 칸(굽기 등록 fieldLines 와 같은 이름 — 중첩 struct 는 "a.b", 옛 이름은 앞 × 지금·옛). 장에 못 적는 칸(C++ 값)은 뺌.
            void partFields(uint32_t d, uint32_t base, const Array<String>& names, Array<ScriptPartField>* out) {
                const Decl& decl = u_->decls[d];
                for (uint32_t i = 0; i < decl.members.size(); i++) {
                    const Member& m = decl.members[i];
                    if (m.transient) { continue; }
                    Array<String> here;
                    for (const String& p : names) {
                        here.pushBack(p + m.name.view());
                        for (const String& o : m.oldNames) { here.pushBack(p + o.view()); }
                    }
                    const uint32_t at = base + offsets_[d][i];
                    const Ty t = memberTy(m.type);
                    if (t.kind == Ty::Kind::STRUCT) {
                        Array<String> prefixes;
                        for (const String& h : here) { prefixes.pushBack(h + "."); }
                        partFields(t.ref, at, prefixes, out);
                        continue;
                    }
                    ScriptPartField f;
                    f.offset = at;
                    if (t.kind == Ty::Kind::ENUM) {
                        f.kind = ScriptPartField::Kind::ENUM;
                        f.type = enumInfo(t.ref).vm;
                        for (const yrs::EnumValue& v : u_->decls[t.ref].values) {
                            f.enumNames.pushBack(v.name.clone());
                            f.enumValues.pushBack(v.value);
                        }
                    }
                    else if (t.kind == Ty::Kind::BUILTIN && Builtin(t.builtin) == Builtin::ENTITY) {
                        if (!n_) { continue; }
                        f.kind = ScriptPartField::Kind::ENTITY;
                        f.type = nativeInfo(StringView("yr::Entity"), m.pos.file, m.pos.line, m.pos.column).vm;
                    }
                    else if (t.kind == Ty::Kind::BUILTIN) {
                        f.kind = ScriptPartField::Kind::VALUE;
                        f.type = typeInfo(t, m.pos.file, m.pos.line, m.pos.column).vm;
                    }
                    else { continue; }
                    f.name = static_cast<String&&>(here[0]);
                    for (size_t k = 1; k < here.size(); k++) { f.oldNames.pushBack(static_cast<String&&>(here[k])); }
                    out->pushBack(static_cast<ScriptPartField&&>(f));
                }
            }

            void compileLambda(uint32_t l) {
                const Lambda& lm = u_->lambdas[l];
                beginFunction(lambdaIndex_[l], lm.file);
                selfDecl_ = NONE;
                lambda_ = l;
                // 칸 0: 클로저 포인터. 잡은 값은 그 안의 칸
                const uint16_t closure = alloc(1);
                for (uint32_t i = 0; i < lm.captures.size(); i++) {
                    Var v;
                    v.name = lm.captures[i].name.clone();
                    v.type = copyTy(lm.captures[i].type);
                    v.place.frame = false;
                    v.place.slot = closure;
                    v.place.offset = lambdaOffsets_[l][i];
                    vars_.pushBack(static_cast<Var&&>(v));
                }
                bindParams(lm.params);
                finishBody(lm.returnType, lm.body, lm.line);
            }

            void finishBody(const Ty& ret, uint32_t body, uint32_t line) {
                returnTy_ = copyTy(ret);
                retSlots_ = 0;
                if (ret.kind != Ty::Kind::VOID) {
                    const TypeInfo ti = typeInfo(ret, file_, line, 0);
                    retSlots_ = slotsOf(ti.size);
                    retInfo_ = ti;
                }
                // 지역·임시는 반환 칸 위에서(RET 가 칸 0 으로 옮길 때 겹치지 않게)
                if (top_ < retSlots_) { top_ = retSlots_; }
                if (top_ > maxTop_) { maxTop_ = top_; }
                const uint32_t mark = uint32_t(vars_.size());
                lastLine_ = line;
                stmt(body);
                // 끝에 닿음: void 면 그냥 돌아가고, 값 함수면 기본값(Yrs 정의 — C++ 는 UB)
                const uint32_t endLine = lastLine_;
                if (ret.kind == Ty::Kind::VOID) {
                    closeScope(mark, endLine);
                    b_.emit(func_, Op::RET, 0, 0, 0, endLine);
                }
                else {
                    const uint16_t t = alloc(retSlots_);
                    Place p;
                    p.slot = t;
                    defaultConstruct(p, ret, endLine);
                    closeScope(mark, endLine);
                    b_.emit(func_, Op::RET, t, 0, 0, endLine);
                }
                if (maxTop_ > 0xFFFFu) {
                    error(file_, line, 0, "함수 프레임이 너무 큽니다(칸 65535 넘음)");
                    return;
                }
                b_.setFrameSlots(func_, uint16_t(maxTop_ == 0 ? 1 : maxTop_));
            }

            // ================================================================ 칸
            uint16_t alloc(uint32_t n) {
                const uint32_t at = top_;
                top_ += n;
                if (top_ > maxTop_) { maxTop_ = top_; }
                if (top_ > 0xFFFFu) {
                    if (ok_) { error(file_, lastLine_, 0, "함수 프레임이 너무 큽니다(칸 65535 넘음)"); }
                    top_ = 0;
                }
                return uint16_t(at);
            }
            /// 16 정렬 타입은 짝수 칸에서(스택 기저가 16 정렬).
            uint16_t allocFor(const TypeInfo& ti) {
                if (ti.align >= 16 && (top_ & 1)) { alloc(1); }
                return alloc(slotsOf(ti.size) == 0 ? 1 : slotsOf(ti.size));
            }

            uint32_t emit(Op op, uint32_t a, uint32_t b, uint32_t c, uint32_t line) {
                lastLine_ = line;
                return b_.emit(func_, op, uint16_t(a), uint16_t(b), uint16_t(c), line);
            }
            uint32_t emitImm(Op op, uint32_t a, uint32_t imm, uint32_t line) {
                lastLine_ = line;
                return b_.emitImm(func_, op, uint16_t(a), imm, line);
            }
            uint32_t here() const { return b_.here(func_); }
            void patch(uint32_t pc, uint32_t target) { b_.patchJump(func_, pc, target); }

            /// 자리를 가리키는 포인터 칸(정확한 주소 — 오프셋까지 더함).
            uint16_t pointerTo(const Place& p, uint32_t line) {
                if (p.frame) {
                    const uint16_t t = alloc(1);
                    emit(Op::ADDR, t, p.slot, 0, line);
                    if (p.offset != 0) { emit(Op::PADD, t, t, p.offset, line); }
                    return t;
                }
                if (p.offset == 0) { return p.slot; }
                const uint16_t t = alloc(1);
                emit(Op::PADD, t, p.slot, p.offset, line);
                return t;
            }

            /// 싼 값을 자리에서 칸으로.
            void load(const Place& p, const Ty& t, uint16_t dst, uint32_t line) {
                const TypeInfo ti = typeInfo(t, file_, line, 0);
                if (p.frame && p.whole) {
                    const uint32_t n = slotsOf(ti.size);
                    if (dst != p.slot) {
                        if (n == 1) { emit(Op::MOV, dst, p.slot, 0, line); }
                        else { emit(Op::MOVN, dst, p.slot, n, line); }
                    }
                    return;
                }
                Place q = p;
                uint16_t ptr = 0;
                uint32_t off = 0;
                if (q.frame) {
                    ptr = alloc(1);
                    emit(Op::ADDR, ptr, q.slot, 0, line);
                    off = q.offset;
                }
                else {
                    ptr = q.slot;
                    off = q.offset;
                }
                Op op = Op::NOP;
                switch (ti.vm) {
                    case B::BOOL:
                    case B::U8: op = Op::LD_U8; break;
                    case B::I8: op = Op::LD_I8; break;
                    case B::I16: op = Op::LD_I16; break;
                    case B::U16: op = Op::LD_U16; break;
                    case B::I32:
                    case B::U32:
                    case B::F32: op = Op::LD_32; break;
                    case B::I64:
                    case B::U64:
                    case B::VEC2: op = Op::LD_64; break;
                    default: break;
                }
                if (op != Op::NOP) {
                    emit(op, dst, ptr, off, line);
                    return;
                }
                if (off != 0) {
                    const uint16_t t2 = alloc(1);
                    emit(Op::PADD, t2, ptr, off, line);
                    ptr = t2;
                }
                emit(Op::LDB, dst, ptr, ti.size, line);
            }

            /// 싼 값을 칸에서 자리로.
            void store(const Place& p, const Ty& t, uint16_t src, uint32_t line) {
                const TypeInfo ti = typeInfo(t, file_, line, 0);
                if (p.frame && p.whole) {
                    const uint32_t n = slotsOf(ti.size);
                    if (src != p.slot) {
                        if (n == 1) { emit(Op::MOV, p.slot, src, 0, line); }
                        else { emit(Op::MOVN, p.slot, src, n, line); }
                    }
                    return;
                }
                uint16_t ptr = 0;
                uint32_t off = p.offset;
                if (p.frame) {
                    ptr = alloc(1);
                    emit(Op::ADDR, ptr, p.slot, 0, line);
                }
                else { ptr = p.slot; }
                Op op = Op::NOP;
                switch (ti.vm) {
                    case B::BOOL:
                    case B::U8:
                    case B::I8: op = Op::ST_8; break;
                    case B::I16:
                    case B::U16: op = Op::ST_16; break;
                    case B::I32:
                    case B::U32:
                    case B::F32: op = Op::ST_32; break;
                    case B::I64:
                    case B::U64:
                    case B::VEC2: op = Op::ST_64; break;
                    default: break;
                }
                if (op != Op::NOP) {
                    emit(op, ptr, src, off, line);
                    return;
                }
                if (off != 0) {
                    const uint16_t t2 = alloc(1);
                    emit(Op::PADD, t2, ptr, off, line);
                    ptr = t2;
                }
                emit(Op::STB, ptr, src, ti.size, line);
            }

            // ================================================================ 수명(파괴 표)
            /// 비싼 지역을 쥐기 시작(지은 명령 다음부터 삶).
            void own(Var* v, uint16_t vmType) {
                v->owned = vmType;
                v->liveStart = here();
            }
            /// 비싼 값 하나 파괴(산 구간을 닫음).
            void destroyAt(const Place& p, uint16_t vmType, uint32_t liveStart, uint32_t line) {
                const uint16_t ptr = pointerTo(p, line);
                const uint32_t pc = emit(Op::VDESTROY, ptr, 0, vmType, line);
                if (p.frame) { b_.live(func_, p.slot, vmType, liveStart, pc + 1); }
            }
            /// vars_[mark..] 를 역순으로 파괴하고 지움(블록 끝).
            void closeScope(uint32_t mark, uint32_t line) {
                const uint32_t saveTop = top_;
                for (uint32_t i = uint32_t(vars_.size()); i-- > mark;) {
                    if (vars_[i].owned != 0xFFFF) { destroyAt(vars_[i].place, vars_[i].owned, vars_[i].liveStart, line); }
                }
                top_ = saveTop;
                while (vars_.size() > mark) { vars_.popBack(); }
            }
            /// 조기 탈출(break·continue·return): vars_[mark..] 를 역순으로 파괴하되 지우지 않음 — 산 구간은 탈출 명령 뒤에서 다시 엶.
            /// exitPcs 에 파괴한 것의 번호를 남겨 resumeAfterExit 가 다시 엶.
            void destroyForExit(uint32_t mark, uint32_t line) {
                const uint32_t saveTop = top_;
                for (uint32_t i = uint32_t(vars_.size()); i-- > mark;) {
                    if (vars_[i].owned != 0xFFFF) { destroyAt(vars_[i].place, vars_[i].owned, vars_[i].liveStart, line); }
                }
                top_ = saveTop;
            }
            /// 탈출 명령(JMP·RET)을 낸 뒤: 파괴한 것들의 산 구간을 다음 명령부터 다시 엶.
            void resumeAfterExit(uint32_t mark) {
                const uint32_t pc = here();
                for (uint32_t i = mark; i < vars_.size(); i++) {
                    if (vars_[i].owned != 0xFFFF) { vars_[i].liveStart = pc; }
                }
            }

            /// 식 안의 비싼 임시를 지음(지은 명령 다음부터 삶).
            void ownTemp(uint16_t slot, uint16_t vmType) {
                Temp t;
                t.slot = slot;
                t.type = vmType;
                t.liveStart = here();
                temps_.pushBack(t);
            }
            /// 문 끝: 임시를 역순 파괴, 칸을 되돌림.
            void endFull(uint32_t tempMark, uint32_t topMark, uint32_t line) {
                for (uint32_t i = uint32_t(temps_.size()); i-- > tempMark;) {
                    Place p;
                    p.slot = temps_[i].slot;
                    destroyAt(p, temps_[i].type, temps_[i].liveStart, line);
                }
                while (temps_.size() > tempMark) { temps_.popBack(); }
                top_ = topMark;
            }

            // ================================================================ 문
            void stmt(uint32_t index) {
                if (index == NONE || !ok_) { return; }
                const Stmt& s = u_->stmts[index];
                const uint32_t line = s.line;
                switch (s.kind) {
                    case Stmt::Kind::BLOCK: {
                        const uint32_t mark = uint32_t(vars_.size());
                        const uint32_t topMark = top_;
                        for (uint32_t c : s.list) { stmt(c); }
                        closeScope(mark, s.endLine ? s.endLine : line);
                        top_ = topMark;
                        return;
                    }
                    case Stmt::Kind::LOCAL: {
                        const TypeInfo ti = typeInfo(s.type, s.file, s.line, s.column);
                        if (!ti.ok) { return; }
                        const uint16_t slot = allocFor(ti);
                        Var v;
                        v.name = s.name.clone();
                        v.type = copyTy(s.type);
                        v.place.slot = slot;
                        const uint32_t tm = uint32_t(temps_.size()), topMark = top_;
                        if (s.expr != NONE) { constructAt(s.expr, v.place, s.type); }
                        else { defaultConstruct(v.place, s.type, line); }
                        if (ti.costly) { own(&v, ti.vm); }
                        endFull(tm, topMark, line);
                        vars_.pushBack(static_cast<Var&&>(v));
                        return;
                    }
                    case Stmt::Kind::EXPR: {
                        const uint32_t tm = uint32_t(temps_.size()), topMark = top_;
                        effect(s.expr);
                        endFull(tm, topMark, line);
                        return;
                    }
                    case Stmt::Kind::IF: {
                        const uint16_t c = condition(s.expr);
                        const uint32_t jf = emitImm(Op::JF, c, 0, line);
                        branchBody(s.body);
                        if (s.elseBody != NONE) {
                            const uint32_t jend = emitImm(Op::JMP, 0, 0, lastLine_);
                            patch(jf, here());
                            branchBody(s.elseBody);
                            patch(jend, here());
                        }
                        else { patch(jf, here()); }
                        return;
                    }
                    case Stmt::Kind::WHILE: {
                        const uint32_t head = here();
                        const uint16_t c = condition(s.expr);
                        const uint32_t jf = emitImm(Op::JF, c, 0, line);
                        Loop lp;
                        lp.varMark = uint32_t(vars_.size());
                        loops_.pushBack(static_cast<Loop&&>(lp));
                        branchBody(s.body);
                        const uint32_t back = emitImm(Op::JMP, 0, 0, lastLine_);
                        patch(back, head);
                        const uint32_t exit = here();
                        patch(jf, exit);
                        for (uint32_t pc : loops_.back().breaks) { patch(pc, exit); }
                        for (uint32_t pc : loops_.back().continues) { patch(pc, head); }
                        loops_.popBack();
                        return;
                    }
                    case Stmt::Kind::FOR: {
                        const uint32_t mark = uint32_t(vars_.size());
                        const uint32_t topMark = top_;
                        stmt(s.init);
                        const uint32_t head = here();
                        uint32_t jf = NONE;
                        if (s.expr != NONE) {
                            const uint16_t c = condition(s.expr);
                            jf = emitImm(Op::JF, c, 0, line);
                        }
                        Loop lp;
                        lp.varMark = uint32_t(vars_.size());
                        loops_.pushBack(static_cast<Loop&&>(lp));
                        branchBody(s.body);
                        const uint32_t stepPc = here();
                        if (s.step != NONE) {
                            const uint32_t tm = uint32_t(temps_.size()), tt = top_;
                            effect(s.step);
                            endFull(tm, tt, line);
                        }
                        const uint32_t back = emitImm(Op::JMP, 0, 0, line);
                        patch(back, head);
                        const uint32_t exit = here();
                        if (jf != NONE) { patch(jf, exit); }
                        for (uint32_t pc : loops_.back().breaks) { patch(pc, exit); }
                        for (uint32_t pc : loops_.back().continues) { patch(pc, stepPc); }
                        loops_.popBack();
                        closeScope(mark, line);
                        top_ = topMark;
                        return;
                    }
                    case Stmt::Kind::RETURN: {
                        uint16_t t = 0;
                        const uint32_t topMark = top_;
                        if (s.expr != NONE) {
                            const uint32_t tm = uint32_t(temps_.size());
                            t = alloc(retSlots_);
                            Place p;
                            p.slot = t;
                            constructAt(s.expr, p, returnTy_);
                            // 반환값은 RET 가 옮기고 부숨 — 그 사이 중단되면 파괴 표가 부숨
                            uint32_t retStart = here();
                            const uint32_t tt = top_;
                            endFull(tm, tt, line);
                            if (retInfo_.costly) { retStart = here(); }
                            destroyForExit(0, line);
                            const uint32_t pc = emit(Op::RET, t, 0, 0, line);
                            if (retInfo_.costly) { b_.live(func_, t, retInfo_.vm, retStart, pc); }
                        }
                        else {
                            destroyForExit(0, line);
                            emit(Op::RET, 0, 0, 0, line);
                        }
                        resumeAfterExit(0);
                        top_ = topMark;
                        return;
                    }
                    case Stmt::Kind::BREAK:
                    case Stmt::Kind::CONTINUE: {
                        Loop& lp = loops_.back();
                        destroyForExit(lp.varMark, line);
                        const uint32_t j = emitImm(Op::JMP, 0, 0, line);
                        if (s.kind == Stmt::Kind::BREAK) { loops_.back().breaks.pushBack(j); }
                        else { loops_.back().continues.pushBack(j); }
                        resumeAfterExit(lp.varMark);
                        return;
                    }
                }
            }

            /// if·while·for 몸: 늘 제 블록(지역이 거기서 끝남).
            void branchBody(uint32_t body) {
                if (body == NONE) { return; }
                const uint32_t mark = uint32_t(vars_.size());
                const uint32_t topMark = top_;
                stmt(body);
                closeScope(mark, lastLine_);
                top_ = topMark;
            }

            /// 조건 식 → bool 칸. 조건 안 임시는 곧바로 부숨(분기 전).
            uint16_t condition(uint32_t e) {
                const uint32_t tm = uint32_t(temps_.size());
                const uint16_t c = alloc(1);
                const uint32_t topMark = top_;
                const uint16_t v = truth(e);
                if (v != c) { emit(Op::MOV, c, v, 0, u_->exprs[e].line); }
                endFull(tm, topMark, u_->exprs[e].line);
                return c;
            }

            // ================================================================ 기본값
            /// 빈 자리에 기본값(C++ T x{} 와 같음 — struct 는 칸 초깃값, quat 는 무회전).
            void defaultConstruct(const Place& p, const Ty& t, uint32_t line) {
                const TypeInfo ti = typeInfo(t, file_, line, 0);
                if (!ti.ok) { return; }
                if (t.kind == Ty::Kind::STRUCT || t.kind == Ty::Kind::PART) {
                    if (p.frame && p.whole) { zeroSlots(p.slot, slotsOf(ti.size), line); }
                    const Decl& d = u_->decls[t.ref];
                    for (uint32_t i = 0; i < d.members.size(); i++) {
                        Place mp = p;
                        mp.offset += offsets_[t.ref][i];
                        mp.whole = false;
                        memberInit(mp, d.members[i], line);
                    }
                    return;
                }
                if (ti.noDefault) {
                    error(file_, line, 0, String("C++ 타입 '") + t.cpp.view() + "' 는 기본값이 없습니다 — 값을 주십시오");
                    return;
                }
                if (ti.costly) {
                    const uint16_t ptr = pointerTo(p, line);
                    emit(Op::VCONSTRUCT, ptr, 0, ti.vm, line);
                    return;
                }
                const uint16_t v = alloc(slotsOf(ti.size));
                zeroSlots(v, slotsOf(ti.size), line);
                if (isBuiltin(t, Builtin::QUAT)) {
                    // (0, 0, 0, 1): w 는 둘째 칸 위 4 바이트
                    const uint16_t ptr = alloc(1), one = alloc(1);
                    emit(Op::ADDR, ptr, v, 0, line);
                    emitImm(Op::LOADI, one, floatBits(1.0f), line);
                    emit(Op::ST_32, ptr, one, 12, line);
                }
                store(p, t, v, line);
            }
            void zeroSlots(uint16_t at, uint32_t n, uint32_t line) {
                for (uint32_t i = 0; i < n; i++) { emitImm(Op::LOADI, at + i, 0, line); }
            }

            /// struct 칸 하나의 초깃값(= 값·{ 목록 } — 없으면 기본값).
            void memberInit(const Place& p, const Member& m, uint32_t line) {
                const Ty t = memberTy(m.type);
                const yrs::Init& in = m.init;
                switch (in.kind) {
                    case yrs::Init::Kind::NONE: defaultConstruct(p, t, line); return;
                    case yrs::Init::Kind::BOOL: {
                        const uint16_t v = alloc(1);
                        emitImm(Op::LOADI, v, in.items[0] == StringView("true") ? 1 : 0, line);
                        store(p, t, v, line);
                        return;
                    }
                    case yrs::Init::Kind::NUMBER: {
                        const uint16_t v = alloc(1);
                        if (isFloat(t)) { emitImm(Op::LOADI, v, floatBits(parseFloat(in.items[0].view())), line); }
                        else { emitImm(Op::LOADI, v, uint32_t(parseInt(in.items[0].view())), line); }
                        store(p, t, v, line);
                        return;
                    }
                    case yrs::Init::Kind::STRING: {
                        const uint16_t ptr = pointerTo(p, line);
                        emitImm(Op::STR_K, ptr, b_.string(unescape(in.items[0].view()).view()), line);
                        return;
                    }
                    case yrs::Init::Kind::IDENT: {
                        const uint16_t v = alloc(1);
                        loadEnum(v, m.type.decl, in.items[0].view(), line);
                        store(p, t, v, line);
                        return;
                    }
                    case yrs::Init::Kind::LIST: {
                        const TypeInfo ti = typeInfo(t, file_, line, 0);
                        const uint16_t v = alloc(slotsOf(ti.size));
                        zeroSlots(v, slotsOf(ti.size), line);
                        const uint16_t ptr = alloc(1), f = alloc(1);
                        emit(Op::ADDR, ptr, v, 0, line);
                        for (uint32_t k = 0; k < in.items.size() && k < 4; k++) {
                            emitImm(Op::LOADI, f, floatBits(parseFloat(in.items[k].view())), line);
                            emit(Op::ST_32, ptr, f, k * 4, line);
                        }
                        store(p, t, v, line);
                        return;
                    }
                }
            }

            /// enum 값(이름 — "E::V" 꼴이면 끝)을 칸에. 32비트 이하는 밑 타입 부호대로 늘린 32비트, 64비트는 상수.
            void loadEnum(uint16_t dst, uint32_t decl, StringView name, uint32_t line) {
                const size_t sep = name.rfind(StringView("::"));
                const StringView tail = sep == StringView::NPOS ? name : name.substr(sep + 2);
                int64_t value = 0;
                for (const yrs::EnumValue& v : u_->decls[decl].values) {
                    if (v.name == tail) { value = v.value; }
                }
                if (enumWide(decl)) { emitImm(Op::LOADK, dst, b_.constant(uint64_t(value)), line); }
                else { emitImm(Op::LOADI, dst, uint32_t(value), line); }
            }

            // ================================================================ 식 — 자리
            Var* findVar(StringView name) {
                for (uint32_t i = uint32_t(vars_.size()); i-- > 0;) {
                    if (vars_[i].name == name) { return &vars_[i]; }
                }
                return nullptr;
            }

            /// self 의 칸 i.
            Place fieldPlace(uint32_t memberIndex) {
                Place p;
                p.frame = false;
                p.slot = vars_[0].place.slot;   // 숨은 self 포인터(칸 0)
                p.offset = offsets_[selfDecl_][memberIndex];
                return p;
            }

            bool isLvalue(uint32_t e) const {
                const Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NAME) {
                    return x.ref == Expr::Ref::LOCAL || x.ref == Expr::Ref::PARAM || x.ref == Expr::Ref::CAPTURE || x.ref == Expr::Ref::FIELD;
                }
                if (x.kind == Expr::Kind::MEMBER) {
                    // 엔진 칸: 포인터를 따라간 값·부품 객체(빌트인·스크립트 핸들)의 칸은 늘 자리
                    if (x.nativeStub != NONE && x.fieldPointer) { return true; }
                    if (u_->exprs[x.a].type.kind == Ty::Kind::HANDLE) { return true; }
                    return isLvalue(x.a);
                }
                if (refCall(e)) { return true; }
                if (x.kind == Expr::Kind::ASSIGN) { return true; }
                if (x.kind == Expr::Kind::UNARY && (x.text == StringView("++") || x.text == StringView("--"))) { return true; }
                return false;
            }

            /// 자리 식(이름·멤버·대입·앞 ++)의 자리. 멤버의 앞이 값(부른 결과 등)이면 임시에 지어 그 자리.
            Place place(uint32_t e) {
                const Expr& x = u_->exprs[e];
                switch (x.kind) {
                    case Expr::Kind::NAME: {
                        if (x.ref == Expr::Ref::FIELD) {
                            const Decl& d = u_->decls[selfDecl_];
                            for (uint32_t i = 0; i < d.members.size(); i++) {
                                if (d.members[i].name == x.text.view()) { return fieldPlace(i); }
                            }
                        }
                        if (Var* v = findVar(x.text.view())) { return v->place; }
                        error(x, String("내부 오류: 이름 '") + x.text.view() + "' 의 자리를 모릅니다");
                        return Place();
                    }
                    case Expr::Kind::MEMBER: {
                        if (x.nativeStub != NONE && n_) { return nativeField(e); }
                        const Ty& bt = u_->exprs[x.a].type;
                        if (bt.kind == Ty::Kind::HANDLE && bt.ref != NONE) {
                            // 스크립트 부품 핸들의 칸: 쓸 때마다 찾은 객체(떨어졌으면 중단) + 칸 자리
                            declType(bt.ref);
                            const Decl& d = u_->decls[bt.ref];
                            for (uint32_t i = 0; i < d.members.size(); i++) {
                                if (d.members[i].name == x.text.view()) {
                                    Place p;
                                    p.frame = false;
                                    p.slot = handleObject(x.a, x.line);
                                    p.offset = offsets_[bt.ref][i];
                                    p.whole = false;
                                    return p;
                                }
                            }
                            error(x, "내부 오류: 부품 핸들 칸 자리");
                            return Place();
                        }
                        Place base = isLvalue(x.a) ? place(x.a) : materialize(x.a);
                        if (bt.kind == Ty::Kind::STRUCT || bt.kind == Ty::Kind::PART) {
                            const Decl& d = u_->decls[bt.ref];
                            for (uint32_t i = 0; i < d.members.size(); i++) {
                                if (d.members[i].name == x.text.view()) {
                                    base.offset += offsets_[bt.ref][i];
                                    base.whole = false;
                                    return base;
                                }
                            }
                        }
                        if (vecWidth(bt) > 0) {
                            const StringView n = x.text.view();
                            base.offset += n == "x" ? 0 : n == "y" ? 4 : n == "z" ? 8 : 12;
                            base.whole = false;
                            return base;
                        }
                        error(x, "내부 오류: 멤버 자리");
                        return Place();
                    }
                    case Expr::Kind::ASSIGN: return assign(e);
                    case Expr::Kind::UNARY: return incDec(e, true);
                    case Expr::Kind::CALL:
                        if (refCall(e)) {
                            // 쓰기 참조를 돌려주는 엔진 부르기: 결과 칸이 포인터(PCHECK 함)
                            Place p;
                            p.frame = false;
                            p.slot = call(e);
                            return p;
                        }
                        return materialize(e);
                    default: return materialize(e);
                }
            }

            /// 값 식을 임시 자리에 지음(비싼 것은 문 끝 파괴).
            Place materialize(uint32_t e) {
                const Ty& t = u_->exprs[e].type;
                const TypeInfo ti = typeInfo(t, file_, u_->exprs[e].line, u_->exprs[e].column);
                Place p;
                if (!ti.ok) { return p; }
                p.slot = allocFor(ti);
                constructAt(e, p, t);
                if (ti.costly) { ownTemp(p.slot, ti.vm); }
                return p;
            }

            /// 식 값을 가리키는 포인터 칸(자리 식은 그 자리, 값 식은 임시).
            uint16_t address(uint32_t e) {
                const Place p = isLvalue(e) ? place(e) : materialize(e);
                return pointerTo(p, u_->exprs[e].line);
            }

            // ================================================================ 식 — 값
            /// 싼 값 → 칸(지역이면 그 칸 그대로일 수 있음 — 읽기만). 비싼 값은 임시를 지어 그 칸.
            uint16_t value(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const Ty& t = x.type;
                const TypeInfo ti = typeInfo(t, x.file, x.line, x.column);
                if (!ti.ok) { return 0; }
                if (ti.costly) { return materialize(e).slot; }
                if (isLvalue(e) && x.kind != Expr::Kind::ASSIGN && x.kind != Expr::Kind::UNARY) {
                    const Place p = place(e);
                    if (p.frame && p.whole) { return p.slot; }
                    const uint16_t d = allocFor(ti);
                    load(p, t, d, x.line);
                    return d;
                }
                const uint16_t d = allocFor(ti);
                Place p;
                p.slot = d;
                constructAt(e, p, t);
                return d;
            }

            /// 값만 버리는 자리(식 문·for 의 걸음).
            void effect(uint32_t e) {
                const Expr& x = u_->exprs[e];
                switch (x.kind) {
                    case Expr::Kind::ASSIGN: assign(e); return;
                    case Expr::Kind::UNARY:
                        if (x.text == StringView("++") || x.text == StringView("--")) {
                            incDec(e, true);
                            return;
                        }
                        break;
                    case Expr::Kind::POSTFIX: incDec(e, false); return;
                    case Expr::Kind::CALL:
                        call(e);
                        return;
                    default: break;
                }
                if (x.type.kind == Ty::Kind::VOID) { return; }
                value(e);
            }

            /// 식 e 의 값을 빈 자리 dst(타입 want — 정수 글자 맞춤은 검사가 이미 함)에 지음.
            void constructAt(uint32_t e, const Place& dst, const Ty& want) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Ty& t = x.type;
                const TypeInfo ti = typeInfo(want.kind == Ty::Kind::UNSET ? t : want, x.file, line, x.column);
                if (!ti.ok) { return; }
                if (ti.costly) {
                    constructCostly(e, dst);
                    return;
                }
                // 싼 값: 계산해 칸에 두고 자리에 씀
                const uint16_t v = scalarValue(e);
                if (!ok_) { return; }
                store(dst, want.kind == Ty::Kind::UNSET ? t : want, v, line);
            }

            /// 비싼 값(String·String 든 struct·클로저)을 빈 자리에.
            void constructCostly(uint32_t e, const Place& dst) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const TypeInfo ti = typeInfo(x.type, x.file, line, x.column);
                switch (x.kind) {
                    case Expr::Kind::STRING: {
                        const uint16_t ptr = pointerTo(dst, line);
                        emitImm(Op::STR_K, ptr, b_.string(unescape(x.text.view()).view()), line);
                        return;
                    }
                    case Expr::Kind::NAME:
                    case Expr::Kind::MEMBER: {
                        if (!x.move && copiedCostly(x.type)) {
                            // Entity·핸들은 검사에서 싼 값(복사) — 참조 셈 복사
                            const uint16_t src = address(e);
                            const uint16_t ptr = pointerTo(dst, line);
                            emit(Op::VCOPY, ptr, src, ti.vm, line);
                            return;
                        }
                        if (!x.move && x.ref != Expr::Ref::LOCAL) {
                            error(x, "비싼 값은 clone(x) 로 복사하십시오");
                            return;
                        }
                        // 지역에서 옮김(검사가 move 를 붙임 — 돌려주기는 move 없이 지역)
                        const uint16_t src = address(e);
                        const uint16_t ptr = pointerTo(dst, line);
                        emit(Op::VMOVE, ptr, src, ti.vm, line);
                        return;
                    }
                    case Expr::Kind::BINARY: {
                        if (x.text == StringView("+") && isString(x.type)) {
                            const uint16_t a = address(x.a);
                            const uint16_t b = address(x.b);
                            const uint16_t ptr = pointerTo(dst, line);
                            emit(Op::STR_CAT, ptr, a, b, line);
                            return;
                        }
                        break;
                    }
                    case Expr::Kind::CALL: {
                        const Expr& callee = u_->exprs[x.a];
                        if (callee.kind == Expr::Kind::NAME && callee.ref == Expr::Ref::CLONE) {
                            const uint16_t src = address(x.args[0]);
                            const uint16_t ptr = pointerTo(dst, line);
                            emit(Op::VCOPY, ptr, src, ti.vm, line);
                            return;
                        }
                        if (callee.kind == Expr::Kind::NAME && callee.ref == Expr::Ref::BUILTIN_TYPE) {
                            // String(x): 글자·임시만(굽기 쪽 String 은 복사 생성이 없음)
                            const uint32_t a = x.args[0];
                            if (isLvalue(a) && !u_->exprs[a].move) {
                                error(x, "String(x) 는 글자·임시 값만 받습니다(산 값은 clone(x))");
                                return;
                            }
                            constructCostly(a, dst);
                            return;
                        }
                        if (refCall(e)) {
                            // 엔진이 돌려준 쓰기 참조: 그 값을 복사
                            const uint16_t r = call(e);
                            const uint16_t ptr = pointerTo(dst, line);
                            emit(Op::VCOPY, ptr, r, ti.vm, line);
                            return;
                        }
                        // 함수: 결과 칸(부른 자리)에서 옮김
                        const uint16_t r = call(e);
                        const uint16_t src = alloc(1), ptr = pointerTo(dst, line);
                        emit(Op::ADDR, src, r, 0, line);
                        emit(Op::VMOVE, ptr, src, ti.vm, line);
                        return;
                    }
                    case Expr::Kind::TERNARY: {
                        const uint16_t c = condValue(x.a);
                        const uint32_t jf = emitImm(Op::JF, c, 0, line);
                        branchConstruct(x.b, dst);
                        const uint32_t jend = emitImm(Op::JMP, 0, 0, line);
                        patch(jf, here());
                        branchConstruct(x.c, dst);
                        patch(jend, here());
                        return;
                    }
                    case Expr::Kind::LAMBDA: {
                        makeClosure(x.a, dst, line);
                        return;
                    }
                    default: break;
                }
                // 그 밖(대입 결과 등): 임시에 지어 옮김
                error(x, "이 꼴의 비싼 값은 해석 단위에서 아직 만들 수 없습니다");
            }

            /// ?: 갈래 하나를 dst 에 — 갈래 안 임시는 갈래 끝에서 부숨(C++ 는 온 식 끝).
            void branchConstruct(uint32_t e, const Place& dst) {
                const uint32_t tm = uint32_t(temps_.size()), topMark = top_;
                constructAt(e, dst, u_->exprs[e].type);
                endFull(tm, topMark, u_->exprs[e].line);
            }
            uint16_t condValue(uint32_t e) {
                const uint16_t c = alloc(1);
                const uint32_t tm = uint32_t(temps_.size()), topMark = top_;
                const uint16_t v = truth(e);
                if (v != c) { emit(Op::MOV, c, v, 0, u_->exprs[e].line); }
                endFull(tm, topMark, u_->exprs[e].line);
                return c;
            }

            /// 클로저: 잡은 값을 적힌 차례로 지음.
            void makeClosure(uint32_t l, const Place& dst, uint32_t line) {
                if (!closureType(l)) { return; }
                const Lambda& lm = u_->lambdas[l];
                if (dst.frame && dst.whole) { zeroSlots(dst.slot, slotsOf(lambdaType_[l].size), line); }
                for (uint32_t i = 0; i < lm.captures.size(); i++) {
                    Place p = dst;
                    p.offset += lambdaOffsets_[l][i];
                    p.whole = false;
                    constructAt(lm.captures[i].init, p, lm.captures[i].type);
                }
            }

            /// 싼 값 식 → 칸(새 칸 또는 지역 칸).
            uint16_t scalarValue(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Ty& t = x.type;
                switch (x.kind) {
                    case Expr::Kind::NUMBER: {
                        const uint16_t d = alloc(1);
                        if (x.asFloat || isFloat(t)) { emitImm(Op::LOADI, d, floatBits(parseFloat(x.text.view())), line); }
                        else { emitImm(Op::LOADI, d, uint32_t(parseInt(x.text.view())), line); }
                        return d;
                    }
                    case Expr::Kind::BOOL: {
                        const uint16_t d = alloc(1);
                        emitImm(Op::LOADI, d, x.text == StringView("true") ? 1 : 0, line);
                        return d;
                    }
                    case Expr::Kind::NAME: {
                        if (x.ref == Expr::Ref::ENUM_VALUE) {
                            const uint16_t d = alloc(1);
                            loadEnum(d, x.a, x.text.view(), line);
                            return d;
                        }
                        if (x.ref == Expr::Ref::CPP_FUNCTION) {
                            notInterpreted(x.file, x.line, x.column, String("엔진 함수 '") + x.text.view() + "'");
                            return 0;
                        }
                        if (isLvalue(e)) { return value(e); }
                        error(x, String("값으로 쓸 수 없는 이름 '") + x.text.view() + "'");
                        return 0;
                    }
                    case Expr::Kind::MEMBER:
                        // 스크립트 부품 핸들의 칸(앞이 HANDLE, 엔진 스텁 아님)은 자리로 읽음 — C++ 멤버가 아님(JR6a 맞대기가 찾음)
                        if (x.deref && !(x.nativeStub == NONE && u_->exprs[x.a].type.kind == Ty::Kind::HANDLE) && (x.nativeStub == NONE || !n_)) {
                            notInterpreted(x.file, x.line, x.column, String("C++ 멤버 '") + x.text.view() + "'");
                            return 0;
                        }
                        if (isLvalue(e)) { return value(e); }
                        {
                            // 값(부른 결과 등)의 멤버: 앞을 임시에 지어 그 칸에서 읽음
                            const Place p = place(e);
                            const uint16_t d = allocFor(typeInfo(t, x.file, line, x.column));
                            load(p, t, d, line);
                            return d;
                        }
                    case Expr::Kind::CALL:
                        if (refCall(e)) {
                            const Place p = place(e);
                            const uint16_t d = allocFor(typeInfo(t, x.file, line, x.column));
                            load(p, t, d, line);
                            return d;
                        }
                        return call(e);
                    case Expr::Kind::UNARY: return unary(e);
                    case Expr::Kind::POSTFIX: return incDecValue(e);
                    case Expr::Kind::BINARY: return binary(e);
                    case Expr::Kind::ASSIGN: {
                        const Place p = assign(e);
                        const uint16_t d = allocFor(typeInfo(t, x.file, line, x.column));
                        load(p, t, d, line);
                        return d;
                    }
                    case Expr::Kind::TERNARY: {
                        const TypeInfo ti = typeInfo(t, x.file, line, x.column);
                        const uint16_t d = allocFor(ti);
                        Place p;
                        p.slot = d;
                        const uint16_t c = condValue(x.a);
                        const uint32_t jf = emitImm(Op::JF, c, 0, line);
                        branchConstruct(x.b, p);
                        const uint32_t jend = emitImm(Op::JMP, 0, 0, line);
                        patch(jf, here());
                        branchConstruct(x.c, p);
                        patch(jend, here());
                        return d;
                    }
                    case Expr::Kind::LAMBDA: {
                        const uint16_t d = allocFor(typeInfo(t, x.file, line, x.column));
                        Place p;
                        p.slot = d;
                        makeClosure(x.a, p, line);
                        return d;
                    }
                    case Expr::Kind::STRING: break;
                }
                error(x, "내부 오류: 싼 값이 아닌 식");
                return 0;
            }

            // ---------------------------------------------------------------- 연산자
            uint16_t unary(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const StringView op = x.text.view();
                if (op == "++" || op == "--") {
                    const Place p = incDec(e, true);
                    const uint16_t d = allocFor(typeInfo(x.type, x.file, line, x.column));
                    load(p, x.type, d, line);
                    return d;
                }
                const Ty& at = u_->exprs[x.a].type;
                const uint16_t a = op == "!" ? truth(x.a) : value(x.a);
                const TypeInfo ti = typeInfo(x.type, x.file, line, x.column);
                const uint16_t d = allocFor(ti);
                if (op == "!") { emit(Op::NOT_B, d, a, 0, line); }
                else if (op == "~") { emit(Op::NOT_I32, d, a, 0, line); }
                else if (op == "-") {
                    const uint32_t w = vecWidth(at);
                    if (w == 2) { emit(Op::NEG_V2, d, a, 0, line); }
                    else if (w == 3) { emit(Op::NEG_V3, d, a, 0, line); }
                    else if (w == 4) { emit(Op::NEG_V4, d, a, 0, line); }
                    else if (isFloat(at) || x.asFloat) { emit(Op::NEG_F32, d, a, 0, line); }
                    else { emit(Op::NEG_I32, d, a, 0, line); }
                }
                return d;
            }

            /// ++ -- : 앞(prefix)이면 자리를 돌려줌.
            Place incDec(uint32_t e, bool prefix) {
                const Expr& x = u_->exprs[e];
                (void)prefix;
                const uint32_t line = x.line;
                const Ty& t = u_->exprs[x.a].type;
                const Place p = place(x.a);
                const uint16_t v = alloc(1), one = alloc(1);
                load(p, t, v, line);
                const bool up = x.text == StringView("++");
                if (isFloat(t)) {
                    emitImm(Op::LOADI, one, floatBits(1.0f), line);
                    emit(up ? Op::ADD_F32 : Op::SUB_F32, v, v, one, line);
                }
                else {
                    emitImm(Op::LOADI, one, 1, line);
                    emit(up ? Op::ADD_I32 : Op::SUB_I32, v, v, one, line);
                }
                store(p, t, v, line);
                return p;
            }
            /// 뒤 ++ -- 의 값(바꾸기 전).
            uint16_t incDecValue(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Ty& t = u_->exprs[x.a].type;
                const Place p = place(x.a);
                const uint16_t old = alloc(1), v = alloc(1), one = alloc(1);
                load(p, t, old, line);
                const bool up = x.text == StringView("++");
                if (isFloat(t)) {
                    emitImm(Op::LOADI, one, floatBits(1.0f), line);
                    emit(up ? Op::ADD_F32 : Op::SUB_F32, v, old, one, line);
                }
                else {
                    emitImm(Op::LOADI, one, 1, line);
                    emit(up ? Op::ADD_I32 : Op::SUB_I32, v, old, one, line);
                }
                store(p, t, v, line);
                return old;
            }

            uint16_t binary(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const StringView op = x.text.view();
                if (op == "&&" || op == "||") {
                    const uint16_t d = alloc(1);
                    const uint16_t a = condValue(x.a);
                    emit(Op::MOV, d, a, 0, line);
                    const uint32_t j = emitImm(op == "&&" ? Op::JF : Op::JT, d, 0, line);
                    const uint16_t b = condValue(x.b);
                    emit(Op::MOV, d, b, 0, line);
                    patch(j, here());
                    return d;
                }
                const Ty& at = u_->exprs[x.a].type;
                const Ty& bt = u_->exprs[x.b].type;
                if (isBuiltin(at, Builtin::ENTITY) && isBuiltin(bt, Builtin::ENTITY) && (op == "==" || op == "!=") && n_) {
                    const ScriptApiFunction* f = coreFunction(StringView(), StringView("yr::entitySame"));
                    if (!f) {
                        error(x, "엔진 표에 yr::entitySame 이 없습니다");
                        return 0;
                    }
                    Array<uint32_t> args;
                    args.pushBack(x.a);
                    args.pushBack(x.b);
                    const uint16_t r = nativeInvoke(x, StringView("core"), *f, NONE, args, Array<uint8_t>(), builtinTy(Builtin::BOOL), false);
                    if (op == "!=") { emit(Op::NOT_B, r, r, 0, line); }
                    return r;
                }
                if (at.kind == Ty::Kind::HANDLE || bt.kind == Ty::Kind::HANDLE || isBuiltin(at, Builtin::ENTITY)) {
                    notInterpreted(x.file, line, x.column, "핸들 비교·Entity 의 이 연산");
                    return 0;
                }
                const bool cmp = op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=";
                if (cmp && isString(at)) {
                    const uint16_t a = address(x.a), b = address(x.b);
                    const uint16_t d = alloc(1);
                    emit(Op::STR_EQ, d, a, b, line);
                    if (op == "!=") { emit(Op::NOT_B, d, d, 0, line); }
                    return d;
                }
                const uint16_t a = value(x.a);
                const uint16_t b = value(x.b);
                if (!ok_) { return 0; }
                const TypeInfo ti = typeInfo(x.type, x.file, line, x.column);
                const uint16_t d = allocFor(ti);
                if (cmp) {
                    // > 와 >= 는 피연산자를 바꿔 < <=
                    const bool swap = op == ">" || op == ">=";
                    const uint16_t l = swap ? b : a, r = swap ? a : b;
                    Op o = Op::NOP;
                    const bool eq = op == "==" || op == "!=";
                    if (isFloat(at) || u_->exprs[x.a].asFloat) { o = eq ? Op::EQ_F32 : (op == "<" || op == ">") ? Op::LT_F32 : Op::LE_F32; }
                    else if (at.kind == Ty::Kind::ENUM && enumWide(at.ref)) { o = Op::EQ_I64; }
                    else if (eq) { o = Op::EQ_I32; }
                    else if (isUint32(at)) { o = (op == "<" || op == ">") ? Op::LT_U32 : Op::LE_U32; }
                    else { o = (op == "<" || op == ">") ? Op::LT_I32 : Op::LE_I32; }
                    if (op == "!=") {
                        o = o == Op::EQ_F32 ? Op::NE_F32 : o == Op::EQ_I64 ? Op::NE_I64 : Op::NE_I32;
                    }
                    emit(o, d, l, r, line);
                    return d;
                }
                const uint32_t wa = vecWidth(at), wb = vecWidth(bt);
                const bool qa = isBuiltin(at, Builtin::QUAT);
                if (wa > 0 || wb > 0) {
                    if (op == "*" && qa && isBuiltin(bt, Builtin::QUAT)) {
                        emit(Op::QMUL, d, a, b, line);
                        return d;
                    }
                    if (op == "*" && qa && wb == 3) {
                        emit(Op::QROT, d, a, b, line);
                        return d;
                    }
                    const uint32_t w = wa > 0 ? wa : wb;
                    const Op add[3] = { Op::ADD_V2, Op::ADD_V3, Op::ADD_V4 }, sub[3] = { Op::SUB_V2, Op::SUB_V3, Op::SUB_V4 },
                             mul[3] = { Op::MUL_V2, Op::MUL_V3, Op::MUL_V4 }, div[3] = { Op::DIV_V2, Op::DIV_V3, Op::DIV_V4 },
                             scale[3] = { Op::SCALE_V2, Op::SCALE_V3, Op::SCALE_V4 }, divs[3] = { Op::DIVS_V2, Op::DIVS_V3, Op::DIVS_V4 };
                    const uint32_t k = w - 2;
                    if (wa > 0 && wb > 0) {
                        if (op == "+") { emit(add[k], d, a, b, line); }
                        else if (op == "-") { emit(sub[k], d, a, b, line); }
                        else if (op == "*") { emit(mul[k], d, a, b, line); }
                        else { emit(div[k], d, a, b, line); }
                    }
                    else if (wa > 0) { emit(op == "*" ? scale[k] : divs[k], d, a, b, line); }
                    else { emit(scale[k], d, b, a, line); }   // float * vec
                    return d;
                }
                if (isFloat(at) || u_->exprs[x.a].asFloat) {
                    const Op o = op == "+" ? Op::ADD_F32 : op == "-" ? Op::SUB_F32 : op == "*" ? Op::MUL_F32 : Op::DIV_F32;
                    emit(o, d, a, b, line);
                    return d;
                }
                const bool u = isUint32(at);
                Op o = Op::NOP;
                if (op == "+") { o = Op::ADD_I32; }
                else if (op == "-") { o = Op::SUB_I32; }
                else if (op == "*") { o = Op::MUL_I32; }
                else if (op == "/") { o = u ? Op::DIV_U32 : Op::DIV_I32; }
                else if (op == "%") { o = u ? Op::MOD_U32 : Op::MOD_I32; }
                else if (op == "&") { o = Op::AND_I32; }
                else if (op == "|") { o = Op::OR_I32; }
                else if (op == "^") { o = Op::XOR_I32; }
                else if (op == "<<") { o = Op::SHL_I32; }
                else if (op == ">>") { o = u ? Op::SHR_U32 : Op::SHR_I32; }
                emit(o, d, a, b, line);
                return d;
            }

            /// 대입(= 과 복합). 오른쪽을 먼저 셈(C++17 과 같음). 왼쪽 자리를 돌려줌.
            Place assign(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Ty& t = u_->exprs[x.a].type;
                const TypeInfo ti = typeInfo(t, x.file, line, x.column);
                if (!ti.ok) { return Place(); }
                const StringView op = x.text.view();
                if (u_->exprs[x.a].kind == Expr::Kind::MEMBER && u_->exprs[x.a].fieldPointer) {
                    error(x, "엔진의 포인터 칸에는 대입할 수 없습니다(해석 단위는 포인터를 따라간 값만 봄)");
                    return Place();
                }
                if (op == "=") {
                    if (ti.costly) {
                        // 오른쪽을 임시에 지어(지역이면 그 자리) 옮겨 대입
                        const Expr& r = u_->exprs[x.b];
                        uint16_t src = 0;
                        if (copiedCostly(t) && !r.move && isLvalue(x.b)) {
                            // Entity·핸들: 복사 대입
                            src = address(x.b);
                            const Place p = place(x.a);
                            const uint16_t dst = pointerTo(p, line);
                            emit(Op::VCOPY_ASSIGN, dst, src, ti.vm, line);
                            return p;
                        }
                        if ((r.kind == Expr::Kind::NAME || r.kind == Expr::Kind::MEMBER) && isLvalue(x.b)) {
                            if (!r.move && r.ref != Expr::Ref::LOCAL) {
                                error(r, "비싼 값은 clone(x) 로 복사하십시오");
                                return Place();
                            }
                            src = address(x.b);
                        }
                        else { src = pointerTo(materialize(x.b), line); }
                        const Place p = place(x.a);
                        const uint16_t dst = pointerTo(p, line);
                        emit(Op::VMOVE_ASSIGN, dst, src, ti.vm, line);
                        return p;
                    }
                    const uint16_t v = value(x.b);
                    // 오른쪽이 지역 칸 그대로면 왼쪽 자리 셈이 그 칸을 바꿀 수 없음(자리 셈은 값을 쓰지 않음)
                    const Place p = place(x.a);
                    store(p, t, v, line);
                    return p;
                }
                // 복합: a op= b
                const StringView bop = op.substr(0, op.size() - 1);
                if (isString(t)) {
                    // a += b: 임시 a + b 를 지어 옮겨 대입
                    const uint16_t b = address(x.b);
                    const Place p = place(x.a);
                    const uint16_t pa = pointerTo(p, line);
                    const uint16_t tmp = allocFor(ti);
                    const uint16_t pt = alloc(1);
                    emit(Op::ADDR, pt, tmp, 0, line);
                    emit(Op::STR_CAT, pt, pa, b, line);
                    ownTemp(tmp, ti.vm);
                    emit(Op::VMOVE_ASSIGN, pa, pt, ti.vm, line);
                    return p;
                }
                const uint16_t b = value(x.b);
                const Place p = place(x.a);
                const uint16_t a = allocFor(ti);
                load(p, t, a, line);
                const Ty& bt = u_->exprs[x.b].type;
                const uint32_t w = vecWidth(t);
                if (w > 0) {
                    const uint32_t k = w - 2;
                    const Op add[3] = { Op::ADD_V2, Op::ADD_V3, Op::ADD_V4 }, sub[3] = { Op::SUB_V2, Op::SUB_V3, Op::SUB_V4 },
                             mul[3] = { Op::MUL_V2, Op::MUL_V3, Op::MUL_V4 }, div[3] = { Op::DIV_V2, Op::DIV_V3, Op::DIV_V4 },
                             scale[3] = { Op::SCALE_V2, Op::SCALE_V3, Op::SCALE_V4 }, divs[3] = { Op::DIVS_V2, Op::DIVS_V3, Op::DIVS_V4 };
                    const bool byFloat = isFloat(bt) || u_->exprs[x.b].asFloat;
                    if (bop == "*" && isBuiltin(t, Builtin::QUAT)) { emit(Op::QMUL, a, a, b, line); }
                    else if (bop == "+") { emit(add[k], a, a, b, line); }
                    else if (bop == "-") { emit(sub[k], a, a, b, line); }
                    else if (bop == "*") { emit(byFloat ? scale[k] : mul[k], a, a, b, line); }
                    else { emit(byFloat ? divs[k] : div[k], a, a, b, line); }
                }
                else if (isFloat(t)) {
                    const Op o = bop == "+" ? Op::ADD_F32 : bop == "-" ? Op::SUB_F32 : bop == "*" ? Op::MUL_F32 : Op::DIV_F32;
                    emit(o, a, a, b, line);
                }
                else {
                    const bool u = isUint32(t);
                    Op o = Op::NOP;
                    if (bop == "+") { o = Op::ADD_I32; }
                    else if (bop == "-") { o = Op::SUB_I32; }
                    else if (bop == "*") { o = Op::MUL_I32; }
                    else if (bop == "/") { o = u ? Op::DIV_U32 : Op::DIV_I32; }
                    else if (bop == "%") { o = u ? Op::MOD_U32 : Op::MOD_I32; }
                    else if (bop == "&") { o = Op::AND_I32; }
                    else if (bop == "|") { o = Op::OR_I32; }
                    else if (bop == "^") { o = Op::XOR_I32; }
                    else if (bop == "<<") { o = Op::SHL_I32; }
                    else if (bop == ">>") { o = u ? Op::SHR_U32 : Op::SHR_I32; }
                    emit(o, a, a, b, line);
                }
                store(p, t, a, line);
                return p;
            }

            // ---------------------------------------------------------------- 부르기
            /// 함수·메서드·람다 부르기·기본 타입 만들기·clone. 결과 칸(부른 자리 — 비싼 것은 임시로 소유)을 돌려줌. void 면 0.
            uint16_t call(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Expr& callee = u_->exprs[x.a];
                const bool onEntity = callee.kind == Expr::Kind::MEMBER && isBuiltin(u_->exprs[callee.a].type, Builtin::ENTITY);
                if (!x.typeArg.empty()) {
                    const bool getOrAdd = callee.text == StringView("getComponent") || callee.text == StringView("addComponent");
                    if (n_ && onEntity && callee.text == StringView("removeComponent")) {
                        const uint32_t part = partIndex(handleOfTypeArg(x), x);
                        const uint16_t src = address(callee.a);
                        emit(Op::PREMOVE, src, 0, part, line);
                        return 0;
                    }
                    if (n_ && onEntity && getOrAdd && x.type.kind == Ty::Kind::HANDLE) {
                        // 핸들 = (부품 종류, Entity 복사) — 찾기는 쓸 때마다(PGET·PHAS). addComponent 는 먼저 붙임(PATTACH)
                        const uint32_t part = partIndex(x.type, x);
                        const TypeInfo ti = typeInfo(x.type, x.file, line, x.column);
                        if (!ti.ok) { return 0; }
                        const uint16_t src = address(callee.a);
                        if (callee.text == StringView("addComponent")) {
                            const bool init = x.type.ref != NONE && initIndex_[x.type.ref] != NONE;
                            // 훅 안에서 새로 붙은 스크립트 부품: 저장소는 0 으로만 채움(VM 이 부름 중) — 초깃값 함수를 여기서 부름.
                            // 이미 있었거나(그대로) 못 붙였으면(빈 엔티티·죽은 부품) 건너뜀
                            const uint16_t had = init ? alloc(1) : 0;
                            if (init) { emit(Op::PHAS, had, src, part, line); }
                            emit(Op::PATTACH, src, 0, part, line);
                            if (init) {
                                const uint16_t now = alloc(1);
                                emit(Op::PHAS, now, src, part, line);
                                const uint32_t j1 = emitImm(Op::JT, had, 0, line);
                                const uint32_t j2 = emitImm(Op::JF, now, 0, line);
                                if (top_ & 1) { alloc(1); }
                                const uint16_t base = uint16_t(top_);
                                alloc(1);
                                emit(Op::PGET, base, src, part, line);
                                emit(Op::CALL, base, initIndex_[x.type.ref], 0, line);
                                patch(j1, here());
                                patch(j2, here());
                            }
                        }
                        const uint16_t d = allocFor(ti);
                        Place p;
                        p.slot = d;
                        const uint16_t ptr = pointerTo(p, line);
                        emit(Op::VCOPY, ptr, src, ti.vm, line);
                        ownTemp(d, ti.vm);
                        return d;
                    }
                    notInterpreted(x.file, line, x.column, String("'") + callee.text.view() + "<" + x.typeArg.view() + ">'");
                    return 0;
                }
                if (n_ && onEntity) {
                    const ScriptApiFunction* f = coreFunction(StringView("yr::Entity"), callee.text.view());
                    if (!f) {
                        error(x, String("엔진 표에 Entity::") + callee.text.view() + " 가 없습니다");
                        return 0;
                    }
                    return nativeInvoke(x, StringView("core"), *f, callee.a, x.args, Array<uint8_t>(), x.type, false);
                }
                if (n_ && x.nativeStub != NONE) {
                    const ScriptApiFunction& f = apiFunction(x.nativeStub, x.nativeItem);
                    const bool method = callee.kind == Expr::Kind::MEMBER && (f.flags & ScriptApiFunction::STATIC) == 0;
                    return nativeInvoke(x, StringView(n_->modules[x.nativeStub]->name), f, method ? callee.a : NONE, x.args, x.nativeRefs, x.type, x.nativeRetRef);
                }
                if (callee.kind == Expr::Kind::NAME) {
                    switch (callee.ref) {
                        case Expr::Ref::BUILTIN_TYPE: return construct(e);
                        case Expr::Ref::CLONE: {
                            // 비싼 값은 VCOPY 로 임시에(constructCostly), 싼 값은 값 그대로
                            if (typeInfo(x.type, x.file, line, x.column).costly) { return materialize(e).slot; }
                            return value(x.args[0]);
                        }
                        case Expr::Ref::CPP_FUNCTION:
                            notInterpreted(x.file, line, x.column, String("엔진 함수 '") + callee.text.view() + "'");
                            return 0;
                        case Expr::Ref::FUNCTION: return invoke(e, callee.type.ref, NONE, 0xFFFF);
                        case Expr::Ref::METHOD: {
                            const uint16_t self = alloc(1);
                            emit(Op::MOV, self, vars_[0].place.slot, 0, line);
                            return invoke(e, callee.type.ref, NONE, self);
                        }
                        default: break;
                    }
                }
                if (callee.type.kind == Ty::Kind::LAMBDA) {
                    const uint16_t closure = address(x.a);
                    return invoke(e, NONE, callee.type.ref, closure);
                }
                if (callee.kind == Expr::Kind::MEMBER && callee.type.kind == Ty::Kind::FUNCTION && callee.type.ref != NONE) {
                    const Ty& bt = u_->exprs[callee.a].type;
                    if (bt.kind == Ty::Kind::STRUCT || bt.kind == Ty::Kind::PART) {
                        const uint16_t self = address(callee.a);
                        return invoke(e, callee.type.ref, NONE, self);
                    }
                    if (bt.kind == Ty::Kind::HANDLE && bt.ref != NONE) {
                        // 스크립트 부품 핸들의 메서드: self = 찾은 객체(떨어졌으면 중단)
                        const uint16_t self = handleObject(callee.a, line);
                        return invoke(e, callee.type.ref, NONE, self);
                    }
                }
                notInterpreted(x.file, line, x.column, "C++ 부르기");
                return 0;
            }

            /// 스크립트 함수 f(또는 람다 l) 부르기. self 는 숨은 첫 인자 칸(없으면 0xFFFF). 인자는 왼쪽부터 셈.
            uint16_t invoke(uint32_t e, uint32_t f, uint32_t l, uint16_t self) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Array<Param>& params = f != NONE ? u_->functions[f].params : u_->lambdas[l].params;
                const Ty& ret = f != NONE ? u_->functions[f].returnType : u_->lambdas[l].returnType;
                const uint32_t vmFunc = f != NONE ? funcIndex_[f] : lambdaIndex_[l];
                if (vmFunc == NONE) {
                    error(x, "해석 단위에서 지을 수 없는 함수를 부릅니다");
                    return 0;
                }
                // 1) 인자를 왼쪽부터 셈(값은 칸, 빌림은 포인터 칸)
                Array<uint16_t> slots;
                Array<uint32_t> widths;
                if (self != 0xFFFF) {
                    slots.pushBack(self);
                    widths.pushBack(1);
                }
                for (uint32_t i = 0; i < params.size() && i < x.args.size(); i++) {
                    const Param& p = params[i];
                    const uint32_t a = x.args[i];
                    const TypeInfo ti = typeInfo(p.type, x.file, line, x.column);
                    if (!ti.ok) { return 0; }
                    if (p.mutableRef) {
                        slots.pushBack(pointerTo(place(a), line));
                        widths.pushBack(1);
                    }
                    else if (ti.costly) {
                        slots.pushBack(address(a));
                        widths.pushBack(1);
                    }
                    else {
                        // 정수 글자 등은 인자 타입으로
                        const uint16_t d = allocFor(ti);
                        Place pl;
                        pl.slot = d;
                        constructAt(a, pl, p.type);
                        slots.pushBack(d);
                        widths.pushBack(slotsOf(ti.size));
                    }
                }
                if (!ok_) { return 0; }
                // 2) 부를 자리(짝수 칸 — 프레임 기저 16 정렬)에 늘어놓고 부름
                if (top_ & 1) { alloc(1); }
                const uint16_t base = uint16_t(top_);
                uint32_t at = base;
                for (uint32_t i = 0; i < slots.size(); i++) {
                    if (widths[i] == 1) { emit(Op::MOV, at, slots[i], 0, line); }
                    else { emit(Op::MOVN, at, slots[i], widths[i], line); }
                    at += widths[i];
                }
                uint32_t retSlots = 0;
                TypeInfo ri;
                if (ret.kind != Ty::Kind::VOID) {
                    ri = typeInfo(ret, x.file, line, x.column);
                    retSlots = slotsOf(ri.size);
                }
                const uint32_t span = at - base > retSlots ? at - base : retSlots;
                alloc(span == 0 ? 1 : span);
                emit(Op::CALL, base, vmFunc, 0, line);
                // 결과는 base 에 남음(비싼 것은 임시로 소유). 그 위 칸은 다시 씀
                top_ = base + (retSlots == 0 ? 1 : retSlots);
                if (ri.costly) { ownTemp(base, ri.vm); }
                return base;
            }

            /// float(x)·int32_t(x)·uint32_t(x)·bool(x)·vec2~4(…)·quat(…)·String(…).
            uint16_t construct(uint32_t e) {
                const Expr& x = u_->exprs[e];
                const uint32_t line = x.line;
                const Builtin b = Builtin(u_->exprs[x.a].type.builtin);
                if (b == Builtin::STRING) { return materialize(e).slot; }
                if (b == Builtin::VEC2 || b == Builtin::VEC3 || b == Builtin::VEC4 || b == Builtin::QUAT) {
                    const uint32_t n = b == Builtin::VEC2 ? 1 : 2;
                    const uint32_t lanes = b == Builtin::VEC2 ? 2 : b == Builtin::VEC3 ? 3 : 4;
                    Array<uint16_t> vals;
                    for (uint32_t a : x.args) { vals.pushBack(floatValue(a)); }
                    if (!ok_) { return 0; }
                    if (top_ & 1) { alloc(1); }
                    const uint16_t d = alloc(n);
                    zeroSlots(d, n, line);
                    const uint16_t ptr = alloc(1);
                    emit(Op::ADDR, ptr, d, 0, line);
                    for (uint32_t k = 0; k < lanes; k++) { emit(Op::ST_32, ptr, vals.size() == 1 ? vals[0] : vals[k], k * 4, line); }
                    return d;
                }
                const uint32_t a = x.args[0];
                const Ty& from = u_->exprs[a].type;
                const uint16_t v = b == Builtin::BOOL ? truth(a) : value(a);
                const uint16_t d = alloc(1);
                if (b == Builtin::BOOL) {
                    emit(Op::MOV, d, v, 0, line);
                    return d;
                }
                // from: int32(정수 글자)·uint32·float·enum
                bool fromFloat = isFloat(from) || u_->exprs[a].asFloat, fromSigned = !isUint32(from), wide = false;
                if (from.kind == Ty::Kind::ENUM) {
                    fromSigned = enumSigned(from.ref);
                    wide = enumWide(from.ref);
                }
                if (b == Builtin::FLOAT) {
                    if (fromFloat) { emit(Op::MOV, d, v, 0, line); }
                    else if (wide) { emit(fromSigned ? Op::I64_F32 : Op::U64_F32, d, v, 0, line); }
                    else { emit(fromSigned ? Op::I32_F32 : Op::U32_F32, d, v, 0, line); }
                    return d;
                }
                // int32·uint32
                if (fromFloat) { emit(b == Builtin::INT32 ? Op::F32_I32 : Op::F32_U32, d, v, 0, line); }
                else if (wide) { emit(Op::I64_I32, d, v, 0, line); }
                else { emit(Op::MOV, d, v, 0, line); }
                return d;
            }

            /// float 자리의 인자(정수 글자는 검사가 float 로 표시함).
            uint16_t floatValue(uint32_t e) {
                const Expr& x = u_->exprs[e];
                if (x.kind == Expr::Kind::NUMBER) {
                    const uint16_t d = alloc(1);
                    emitImm(Op::LOADI, d, floatBits(parseFloat(x.text.view())), x.line);
                    return d;
                }
                return value(e);
            }

            Unit* u_;
            Array<yrs::Diag>* diags_;
            const NativeTables* n_ = nullptr;
            bool optimize_ = true;
            bool ok_ = true;
            ScriptModuleBuilder b_;
            Array<TypeInfo> declInfo_;
            Array<uint8_t> declState_;
            Array<Array<uint32_t>> offsets_;
            Array<uint32_t> funcIndex_;
            /// 부품의 초깃값 함수 "Part::$init"(머리를 먼저 — 몸이 addComponent 에서 부름, JR5b-2). 없으면 NONE.
            Array<uint32_t> initIndex_;
            Array<uint32_t> lambdaIndex_;
            Array<TypeInfo> lambdaType_;
            Array<Array<uint32_t>> lambdaOffsets_;
            // 함수 하나를 짓는 동안
            uint32_t func_ = 0;
            uint32_t file_ = 0;
            uint32_t selfDecl_ = NONE;
            uint32_t lambda_ = NONE;
            Array<Var> vars_;
            Array<Temp> temps_;
            Array<Loop> loops_;
            uint32_t top_ = 0;
            uint32_t maxTop_ = 0;
            uint32_t lastLine_ = 0;
            Ty returnTy_;
            uint32_t retSlots_ = 0;
            TypeInfo retInfo_;
        };
    }

    void ScriptCompiler::setApi(const ScriptApi* api, const ScriptPermissions& permissions) {
        api_ = api;
        permissions_ = permissions.clone();
    }

    void ScriptCompiler::addSource(StringView path, StringView text) {
        Source s;
        s.path = String(path);
        s.text = String(text);
        sources_.pushBack(static_cast<Source&&>(s));
    }

    uint64_t ScriptCompiler::sourceHash() const {
        uint64_t h = 1469598103934665603ull;
        for (const Source& s : sources_) {
            const uint32_t n[2] = { uint32_t(s.path.size()), uint32_t(s.text.size()) };
            fnv(&h, n, sizeof(n));
            fnv(&h, s.path.data(), s.path.size());
            fnv(&h, s.text.data(), s.text.size());
        }
        return h;
    }

    bool ScriptCompiler::compile(ScriptModule* out) {
        *out = ScriptModule();
        diags_.clear();
        Unit unit;
        Array<yrs::Diag> diags;
        NativeTables natives;
        if (api_) { buildStubs(*api_, permissions_, &unit, &natives); }
        bool ok = true;
        for (const Source& s : sources_) { ok = yrs::parseFile(s.text.view(), s.path.view(), s.path.view(), &unit, &diags) && ok; }
        if (ok) { ok = yrs::resolve(&unit, &diags); }
        if (ok) {
            Gen g(&unit, &diags, api_ ? &natives : nullptr, optimize_);
            ok = g.run(out, sourceHash());
        }
        for (const yrs::Diag& d : diags) { diags_.pushBack(yrs::formatDiag(unit, d)); }
        if (!ok) { *out = ScriptModule(); }
        return ok;
    }
}
