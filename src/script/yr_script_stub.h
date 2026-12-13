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
    };

    struct Stub {
        /// 단위·모듈 이름.
        String name;
        Array<StubType> types;
        Array<StubFunction> functions;
    };
}

#endif // YR_SCRIPT_STUB_H_
