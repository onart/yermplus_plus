#ifndef YR_SCRIPT_STUB_H_
#define YR_SCRIPT_STUB_H_

// 스크립트 스텁 표(spec-37 JIb 의 데이터 꼴 — spec-51 JR3 에서 엔진으로). 엔진 모듈·굽기 단위 C++ 의 이름·시그니처만 남긴 표로,
// 검사(yr_script_check.cpp)가 C++ 이름·시그니처를 맞대는 데 씁니다. 만들기·읽기(clang AST → .yrstub)는 도구 tools/yr_scripting/yr_scripting_stub.h.

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_string.h"

namespace yrs {

    using yr::Array;
    using yr::String;
    using yr::StringView;

    struct StubType {
        /// 온 이름("yr::MeshAsset").
        String name;
        /// class·struct·union·enum·alias.
        String kind;
        bool isTemplate = false;
        /// 정의가 보임(앞선 선언만이면 false — 크기를 모름).
        bool complete = false;
        /// 바깥(파일·네트워크·프로세스 등)에 닿음 — 선언 자리 YR_SCRIPT_OUTSIDE(spec-51 JR4). 「모드」 기본 표가 뺌.
        bool outside = false;
        /// 별칭(alias)의 대상 qualType(spec-51 JR4 — 해석 단위가 별칭을 풂).
        String target;
        /// 정의한 헤더를 넣는 꼴(--spell-root 아래면 그 기준 상대 경로, 아니면 '/' 로 쓴 절대 경로).
        String header;
        /// 선언 자리(정의가 있으면 정의 — LSP 정의로 가기, JId): '/' 로 쓴 clang 경로·1 부터 줄(모르면 빈 글·0).
        String file;
        uint32_t line = 0;
    };

    struct StubFunction {
        /// 메서드면 그 record 의 온 이름, 함수면 빈 글.
        String owner;
        /// 함수는 온 이름, 메서드는 이름만.
        String name;
        /// clang qualType("float () const").
        String type;
        /// 선언 자리(LSP 정의로 가기, JId).
        String file;
        uint32_t line = 0;
        /// 자유 함수를 선언한 헤더를 넣는 꼴(StubType::header 와 같은 꼴, 메서드는 빈 글 — owner 타입의 헤더). 굽기 몸이 넣음(spec-51 JR6a:
        /// 타입 없이 함수만 있는 모듈의 몸이 헤더를 못 넣던 것).
        String header;
        /// static 메서드(spec-51 JR4 — 굽기는 안 씀).
        bool isStatic = false;
        /// YR_SCRIPT_OUTSIDE(자신 또는 메서드면 그 record).
        bool outside = false;
        /// 템플릿 인자가 모두 기본값인 메서드 템플릿(name<> 로 부름 — spec-51 JR4).
        bool defaultedTemplate = false;
    };

    /// 공개 데이터 칸(spec-51 JR4 — 해석 단위가 C++ 값의 칸 타입을 알아야 함. 굽기는 안 씀). 비트 칸·static 은 남기지 않음.
    struct StubField {
        /// record 의 온 이름.
        String owner;
        String name;
        /// clang qualType("float").
        String type;
        String file;
        uint32_t line = 0;
    };

    struct Stub {
        /// 단위·모듈 이름.
        String name;
        Array<StubType> types;
        Array<StubFunction> functions;
        Array<StubField> fields;
    };
}

#endif // YR_SCRIPT_STUB_H_
