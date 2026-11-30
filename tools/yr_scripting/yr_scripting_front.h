#ifndef YR_SCRIPTING_FRONT_H_
#define YR_SCRIPTING_FRONT_H_

// yr_scripting 프런트엔드(spec-37 JIa — 선언 부분). .yrs 글을 읽어 선언 표(Unit)를 만들고, 다 읽은 뒤 이름·타입을 풀어 검사합니다.
// JIc(몸체 → C++)·JId(언어 서버)가 같은 프런트엔드를 이어 씁니다.
//
//   namespace sample;                                  (선택, 파일 맨 앞 한 번) 생성 타입의 C++ namespace. 없으면 전역
//   using Speed = float<slider(0, 10, 0.1)>;           맨 위 using: 단위 안 스크립트끼리 씀(C++ 로 내보내지 않음)
//   enum BobShape : uint8_t { SINE, TRIANGLE = 4, SQUARE }
//   struct Range { float lo = 0; float hi = 1; }
//   part Bob {
//       using Height = float<slider(0, 2)>;            부품·struct 안 using: 생성 struct 안 using 으로 내보냄(Bob::Height)
//       Height height = 0.25;
//       vec4<color> tint = { 1, 1, 1, 1 };
//       BobShape shape = SINE;
//       Range range;                                   struct 칸은 끝 칸(range.lo·range.hi)으로 펼쳐 등록
//       @old("h") float speed = 1;                     옛 이름(장 파일의 h 도 읽음)
//       @transient private float time = 0;             칸 아님(저장·인스펙터 없음), private 은 C++ 접근 지정자
//   }
//
// 이름은 단위 안에서 겹치지 않아야 합니다(부품·struct·enum·맨 위 using 모두 — 단위 이름 접두 없음). 겹치면 오류.
// 칸 타입: bool·int32_t·uint32_t·float·vec2·vec3·vec4·quat·String·Entity·스크립트 enum·struct(부품은 칸 타입이 아님).
// UI 힌트(장 칸 꼬리표 여섯): slider(min, max[, step])(int32_t·uint32_t·float)·input(수·vec2~4)·check(bool)·dropdown(enum)·text(String)·
// color(vec4). 힌트는 타입이 담고 굽기 때 지워집니다(C++ 멤버는 그냥 float).

#include <cstdint>
#include "yr_array.h"
#include "yr_string.h"

namespace yrs {

    using yr::Array;
    using yr::String;
    using yr::StringView;

    /// 기본 타입(칸이 될 수 있는 것). 이름은 C++ 그대로입니다.
    enum class Builtin : uint8_t { BOOL, INT32, UINT32, FLOAT, VEC2, VEC3, VEC4, QUAT, STRING, ENTITY };
    /// enum 밑 타입. NONE 은 적지 않음(C++ enum class 기본 int).
    enum class IntType : uint8_t { NONE, INT8, UINT8, INT16, UINT16, INT32, UINT32, INT64, UINT64 };
    /// UI 힌트.
    enum class Hint : uint8_t { NONE, SLIDER, INPUT, CHECK, DROPDOWN, TEXT, COLOR };

    /// 글 자리(파일 번호·1 부터 줄·칸).
    struct Pos {
        uint32_t file = 0;
        uint32_t line = 0;
        uint32_t column = 0;
    };

    /// 타입 자리. resolve 뒤 kind 가 정해집니다.
    struct TypeRef {
        enum class Kind : uint8_t { UNRESOLVED, BUILTIN, ENUM, STRUCT };
        Kind kind = Kind::UNRESOLVED;
        Builtin builtin = Builtin::BOOL;
        /// ENUM·STRUCT: Unit::decls 번호.
        uint32_t decl = 0;
        /// 적힌 이름.
        String name;
        Hint hint = Hint::NONE;
        /// SLIDER 의 min·max·step(적힌 글 그대로 — 생성기가 float 글로 옮김).
        String sliderMin, sliderMax, sliderStep;
        Pos pos;
    };

    /// 초깃값.
    struct Init {
        enum class Kind : uint8_t { NONE, NUMBER, BOOL, STRING, IDENT, LIST };
        Kind kind = Kind::NONE;
        /// NUMBER: 수 글 하나(부호 포함), BOOL: "true"·"false", STRING: 따옴표 안 원문(이스케이프 그대로), IDENT: 이름, LIST: 수 글들.
        Array<String> items;
        Pos pos;
    };

    struct Member {
        String name;
        TypeRef type;
        Init init;
        bool isPrivate = false;
        /// @transient: 칸 아님.
        bool transient = false;
        /// @old(...): 옛 이름.
        Array<String> oldNames;
        Pos pos;
    };

    struct EnumValue {
        String name;
        /// 적힌 값(없으면 앞 값 + 1). resolve 가 value 를 채웁니다.
        String written;
        int64_t value = 0;
        Pos pos;
    };

    struct Alias {
        String name;
        TypeRef type;
        Pos pos;
    };

    struct Decl {
        enum class Kind : uint8_t { ENUM, STRUCT, PART };
        Kind kind = Kind::STRUCT;
        String name;
        Pos pos;
        /// ENUM.
        IntType underlying = IntType::NONE;
        Array<EnumValue> values;
        /// STRUCT·PART.
        Array<Member> members;
        /// 안쪽 using(STRUCT·PART).
        Array<Alias> aliases;
    };

    struct SourceFile {
        /// 진단에 쓰는 경로(받은 그대로).
        String path;
        /// 원본 기준 상대 경로('/' 로) — 출력 이름 <rel>.yrs.h.
        String rel;
        /// C++ namespace("a::b"). 비면 전역.
        String ns;
        /// 맨 위 using.
        Array<Alias> aliases;
    };

    /// 굽기 단위 하나(JIa 에서는 CMake 대상 하나의 HARD_SCRIPTS 전부).
    struct Unit {
        Array<SourceFile> files;
        /// 파일 순, 파일 안 적힌 순. 각 선언이 어느 파일인지는 pos.file.
        Array<Decl> decls;
    };

    /// 오류 하나.
    struct Diag {
        Pos pos;
        String message;
    };

    /// 글 하나를 읽어 unit 에 더합니다. 문법 오류는 diags 에 적고 false(그 파일의 선언은 더하지 않음).
    bool parseFile(StringView text, StringView path, StringView rel, Unit* unit, Array<Diag>* diags);
    /// 모든 파일을 읽은 뒤 이름을 풀고 검사합니다(이름 겹침·모르는 타입·값 순환·힌트 짝·초깃값·칸 이름). 하나라도 틀리면 false.
    bool resolve(Unit* unit, Array<Diag>* diags);
    /// "path(line,column): error YRS: message" — MSVC 꼴(VS 출력 창에서 눌러 감).
    String formatDiag(const Unit& unit, const Diag& d);

    /// 기본 타입의 C++ 이름.
    const char* builtinName(Builtin b);
    /// enum 밑 타입의 C++ 이름(NONE 이면 빈 글).
    const char* intTypeName(IntType t);
}

#endif // YR_SCRIPTING_FRONT_H_
