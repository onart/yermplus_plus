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
//
// 굽기 단위(JIb): 단위마다 폴더, 단위 안은 저절로 공유, 단위 사이는 프로젝트 파일 refs 로만 보임(이어 보이지 않음 — 직접 참조만).
//   use time;                                          엔진 모듈(src/yr_modules.json, 단위가 "engine" 을 참조해야 함). namespace 다음, 선언 앞
//   @transient yr::Duration wait;                      C++ 타입(단위 C++ 헤더·참조 단위·use 한 모듈의 스텁)은 불투명 — 칸 아님(@transient)만
//   yr::AssetRef<yr::MeshAsset> mesh;                  애셋 칸(부품 바로 아래만, T 는 스텁의 class·struct)
// C++ 이름은 그대로 온 이름(yr::…)으로 적습니다. 스크립트 이름(부품·struct·enum·using)은 namespace 없이 단위들 사이에서 겹치지 않아야 합니다.

#include <cstdint>
#include "yr_array.h"
#include "yr_string.h"
#include "yr_scripting_body.h"
#include "yr_scripting_stub.h"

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
        /// CPP: 스텁의 C++ 타입(불투명), ASSET: yr::AssetRef<T>(cpp 가 T).
        enum class Kind : uint8_t { UNRESOLVED, BUILTIN, ENUM, STRUCT, CPP, ASSET };
        Kind kind = Kind::UNRESOLVED;
        Builtin builtin = Builtin::BOOL;
        /// ENUM·STRUCT: Unit::decls 번호.
        uint32_t decl = 0;
        /// 적힌 이름(C++ 이면 a::b::C).
        String name;
        /// 적힌 템플릿 인자(yr::AssetRef<yr::MeshAsset> 의 yr::MeshAsset — 하나만). 비면 없음.
        String arg;
        /// CPP·ASSET: C++ 온 이름(ASSET 은 T)과 그것을 정의한 헤더(넣는 꼴).
        String cpp, header;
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
        /// 메서드·수명 훅(Unit::functions 번호, JIc).
        Array<uint32_t> methods;
        /// 닫는 '}' 자리(닫히지 않았으면 글 끝 — LSP 범위 찾기, JId).
        Pos end;
    };

    struct SourceFile {
        /// 굽기 단위(Unit::buildUnits 번호). 단위가 없는 실행(JIa 꼴)은 0.
        uint32_t unit = 0;
        /// use 한 엔진 모듈.
        Array<String> uses;
        Array<Pos> usePos;
        /// 진단에 쓰는 경로(받은 그대로).
        String path;
        /// 원본 기준 상대 경로('/' 로) — 출력 이름 <rel>.yrs.h.
        String rel;
        /// C++ namespace("a::b"). 비면 전역.
        String ns;
        /// 맨 위 using.
        Array<Alias> aliases;
    };

    /// 굽기 단위 하나(프로젝트 파일 "units").
    struct BuildUnit {
        String name;
        /// 참조하는 단위(buildUnits 번호).
        Array<uint32_t> refs;
        /// "engine" 을 참조함(use 를 쓸 수 있음).
        bool engine = false;
    };

    /// 한 번 읽는 원본 묶음. 단위가 없으면(buildUnits 비어 있음) 모두 한 단위처럼 서로 보입니다.
    struct Unit {
        Array<BuildUnit> buildUnits;
        /// 스텁(단위 C++ — 이름이 단위 이름, 그 밖은 엔진 모듈).
        Array<Stub> stubs;
        Array<SourceFile> files;
        /// 파일 순, 파일 안 적힌 순. 각 선언이 어느 파일인지는 pos.file.
        Array<Decl> decls;
        /// 몸체 마디(JIc, yr_scripting_body.h). functions 는 메서드(owner = decls 번호)와 자유 함수(owner = NONE).
        Array<Function> functions;
        Array<Lambda> lambdas;
        Array<Stmt> stmts;
        Array<Expr> exprs;
    };

    /// 오류 하나.
    struct Diag {
        Pos pos;
        String message;
    };

    /// 토큰(Lexer 가 자름 — 파서와 LSP 의미 토큰이 씀).
    struct Token {
        enum class Kind : uint8_t { END, IDENT, NUMBER, STRING, PUNCT };
        Kind kind = Kind::END;
        /// IDENT·NUMBER: 글, STRING: 따옴표 안 원문, PUNCT: 연산자 글("::"·"<<=" 등).
        String text;
        Pos pos;
    };

    /// 글 → 토큰(끝에 END 하나). 오류는 diags 에 적고 false — recover(LSP)면 적고 건너뛰어 끝까지 자름.
    class Lexer {
    public:
        Lexer(StringView text, uint32_t file, Array<Diag>* diags, bool recover) : text_(text), file_(file), diags_(diags), recover_(recover) {}
        bool run(Array<Token>* tokens);

    private:
        bool fail(const Pos& pos, StringView message);

        StringView text_;
        uint32_t file_;
        Array<Diag>* diags_;
        bool recover_;
    };

    /// 글 하나를 읽어 unit 에 더합니다. 문법 오류는 diags 에 적고 false(그 파일의 선언은 더하지 않음).
    /// buildUnit 은 이 파일의 굽기 단위(Unit::buildUnits 번호, 단위가 없으면 0).
    /// recover(LSP)면 오류를 모두 적고 건너뛰며 계속 읽어, 읽어 낸 선언·몸체를 넣습니다(오류가 있으면 여전히 false).
    bool parseFile(StringView text, StringView path, StringView rel, Unit* unit, Array<Diag>* diags, uint32_t buildUnit = 0, bool recover = false);
    /// 모든 파일을 읽은 뒤 이름을 풀고 검사합니다(이름 겹침·모르는 타입·값 순환·힌트 짝·초깃값·칸 이름, 그 뒤 몸체 — checkBodies). 하나라도 틀리면 false.
    bool resolve(Unit* unit, Array<Diag>* diags);
    /// 몸체 검사(yr_scripting_check.cpp, JIc): 식 타입·값 의미(이동·clone·이동 뒤 읽기)·const·수명 훅 꼴·엔진 모듈 시그니처. resolve 가 부릅니다.
    bool checkBodies(Unit* unit, Array<Diag>* diags);
    /// 타입 이름 하나를 풉니다(t->name·arg·pos — scopeDecl 은 안쪽 using 을 찾을 선언, 없으면 NONE). 틀리면 diags 에 적고 false.
    bool resolveTypeName(Unit* unit, TypeRef* t, uint32_t scopeDecl, Array<Diag>* diags);
    /// "path(line,column): error YRS: message" — MSVC 꼴(VS 출력 창에서 눌러 감).
    String formatDiag(const Unit& unit, const Diag& d);

    /// 기본 타입의 C++ 이름.
    const char* builtinName(Builtin b);
    /// enum 밑 타입의 C++ 이름(NONE 이면 빈 글).
    const char* intTypeName(IntType t);
}

#endif // YR_SCRIPTING_FRONT_H_
