#ifndef YR_SCRIPT_BODY_H_
#define YR_SCRIPT_BODY_H_

// yr_scripting 몸체(spec-37 JIc) — 함수·메서드·수명 훅·식·문·람다의 나무. 프런트엔드(yr_script_front.cpp)가 만들고,
// 검사(yr_script_check.cpp)가 타입·값 의미를 채우고, 내기(도구 yr_scripting_emit.cpp)가 <원본>.yrs.cpp 로 굽습니다.
// 마디는 Unit 의 배열(exprs·stmts·functions·lambdas)에 두고 번호로 가리킵니다(NONE = 없음).
//
//   float lerp(float a, float b, float t) { return a + (b - a) * t; }          파일 맨 위 자유 함수
//   part Spin {
//       float scaled(float k) const { return speed * k; }                      메서드(const: self 읽기 전용)
//       void bump(Pad& p) { p.a += 1; }                                        T x = 읽기 빌림, T& x = 쓰기 빌림
//       void update(float dt, Entity self) {                                   수명 훅(update·onReady·onDestroy — 꼴 고정)
//           auto t = self.getComponent<yr::StageTransform>();
//           if (t) { t.transform.setLocalRotation(yr::quat::rotation(axis, angle)); }   C++ 값 접근은 그대로 넘김(C++ 가 검사)
//           auto f = [k = speed](float x) -> float { return x * k; };          람다: 이름 잡기만(싼 타입 복사·비싼 타입 이동·clone)
//       }
//   }

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_string.h"

namespace yrs {

    using yr::Array;
    using yr::String;
    using yr::StringView;

    constexpr uint32_t NONE = ~0u;

    /// 식의 타입(검사가 채움).
    struct Ty {
        enum class Kind : uint8_t {
            /// 아직 모름(검사 전).
            UNSET,
            VOID,
            /// 정수 글자(int32_t·uint32_t(음수 아님)·float 로 바뀜).
            INT_LITERAL,
            BUILTIN,
            ENUM,
            STRUCT,
            PART,
            /// 스텁의 C++ 타입(불투명 — 이름).
            CPP,
            /// yr::AssetRef<cpp>.
            ASSET,
            /// 모르는 C++ 값(그대로 넘김): 멤버·호출·대입·C++ 인자·auto 만, 스크립트 타입으로는 T(x) 명시 변환.
            UNKNOWN,
            /// 부품 핸들(getComponent<T> — decl 이 스크립트 부품, 아니면 cpp 가 빌트인 부품 이름).
            HANDLE,
            /// 람다(lambda 번호).
            LAMBDA,
            /// 함수 이름(그 자리에서 부르기만).
            FUNCTION,
        };
        Kind kind = Kind::UNSET;
        /// BUILTIN: Builtin 값(yr_script_front.h — 순환을 피해 정수로).
        uint8_t builtin = 0;
        /// ENUM·STRUCT·PART·HANDLE(스크립트 부품): decls 번호. LAMBDA: lambdas 번호. FUNCTION: functions 번호.
        uint32_t ref = NONE;
        /// CPP·ASSET·HANDLE(빌트인): C++ 온 이름.
        String cpp;
    };

    struct Expr {
        enum class Kind : uint8_t {
            NUMBER,     // text = 글(부호 없음)
            BOOL,       // text = "true"·"false"
            STRING,     // text = 따옴표 안 원문
            NAME,       // text = 이름(a::b::C 꼴 포함)
            MEMBER,     // a = 앞 식, text = 멤버 이름
            CALL,       // a = 불리는 식, args, typeArg(getComponent<T> 의 T — 비면 없음)
            UNARY,      // text = - ! ~ ++ --(앞), a
            POSTFIX,    // text = ++ --, a
            BINARY,     // text = 연산자, a·b
            ASSIGN,     // text = = += -= *= /= %= &= |= ^= <<= >>=, a·b
            TERNARY,    // a ? b : c
            LAMBDA,     // a = lambdas 번호
        };
        Kind kind = Kind::NUMBER;
        String text;
        uint32_t a = NONE, b = NONE, c = NONE;
        Array<uint32_t> args;
        /// CALL 의 템플릿 인자(적힌 이름).
        String typeArg;
        uint32_t line = 0, column = 0, file = 0;
        // ---- 검사가 채움
        Ty type;
        /// NAME: 무엇을 가리키는지.
        enum class Ref : uint8_t { NONE, LOCAL, PARAM, FIELD, ENUM_VALUE, FUNCTION, METHOD, CPP_FUNCTION, BUILTIN_TYPE, CLONE, CAPTURE };
        Ref ref = Ref::NONE;
        /// 대입·초기화의 값 자리에서 지역 변수를 옮김(std::move 로 굽기).
        bool move = false;
        /// MEMBER: 앞 식이 C++ 값·핸들이라 yr::scripting::deref 로 굽기.
        bool deref = false;
        /// NUMBER: float 로 굽기.
        bool asFloat = false;
        /// CALL: 고른 엔진 함수(stubs[nativeStub].functions[nativeItem]) — MEMBER: 고른 칸(…fields[nativeItem]). 모르면 NONE(spec-51 JR4).
        uint32_t nativeStub = NONE, nativeItem = NONE;
        /// MEMBER: 칸이 포인터(T *) — 따라가 그 값(null 이면 해석 단위는 중단).
        bool fieldPointer = false;
        /// CALL(고른 엔진 함수): 인자마다 쓰기 참조(T&)인지·반환이 쓰기 참조인지.
        bool nativeRetRef = false;
        Array<uint8_t> nativeRefs;
    };

    struct Stmt {
        enum class Kind : uint8_t { BLOCK, LOCAL, EXPR, IF, WHILE, FOR, RETURN, BREAK, CONTINUE };
        Kind kind = Kind::BLOCK;
        /// LOCAL: 적힌 타입(auto 면 typeName 이 "auto").
        String typeName;
        /// LOCAL: 타입 자리의 템플릿 인자·힌트는 받지 않음(지역은 힌트가 없음).
        String name;
        /// LOCAL·EXPR·RETURN: 식. IF·WHILE·FOR: 조건(FOR 는 비어도 됨).
        uint32_t expr = NONE;
        /// IF: 참·거짓 몸, WHILE·FOR: 몸, FOR: init(문)·step(식).
        uint32_t body = NONE, elseBody = NONE, init = NONE, step = NONE;
        /// BLOCK: 문들.
        Array<uint32_t> list;
        uint32_t line = 0, column = 0, file = 0;
        /// BLOCK: 닫는 '}' 자리(닫히지 않았으면 글 끝 — LSP 범위 찾기, JId).
        uint32_t endLine = 0, endColumn = 0;
        // ---- 검사가 채움
        Ty type;
    };

    struct Param {
        String typeName;
        /// T& x(쓰기 빌림).
        bool mutableRef = false;
        String name;
        uint32_t line = 0, column = 0;
        Ty type;
    };

    struct Capture {
        String name;
        /// [n = 식] 의 식(없으면 같은 이름 지역을 잡음).
        uint32_t init = NONE;
        uint32_t line = 0, column = 0;
        Ty type;
        /// 비싼 타입을 이름으로 잡아 옮김(std::move).
        bool move = false;
    };

    struct Lambda {
        Array<Capture> captures;
        Array<Param> params;
        /// -> T(비면 void 또는 return 하나의 식 타입).
        String returnName;
        uint32_t body = NONE;
        uint32_t line = 0, column = 0, file = 0;
        Ty returnType;
    };

    struct Function {
        String name;
        /// 반환 타입 이름("void" 포함).
        String returnName;
        Array<Param> params;
        bool isConst = false;
        /// 몸(BLOCK).
        uint32_t body = NONE;
        /// 메서드면 decls 번호, 자유 함수면 NONE.
        uint32_t owner = NONE;
        /// 부품의 수명 훅(update·onReady·onDestroy, 해석 리로드 전용 onReload — spec-51 JR5b).
        enum class Hook : uint8_t { NONE, UPDATE, ON_READY, ON_DESTROY, ON_RELOAD };
        Hook hook = Hook::NONE;
        bool isPrivate = false;
        uint32_t line = 0, column = 0, file = 0;
        Ty returnType;
    };
}

#endif // YR_SCRIPT_BODY_H_
