#ifndef YR_SCRIPTING_STUB_H_
#define YR_SCRIPTING_STUB_H_

// yr_scripting 스텁(spec-37 JIb). 굽기 단위의 C++ 공개 헤더·엔진 모듈 헤더를 clang-cl(-ast-dump=json)로 읽어 이름·시그니처만 남긴 표(.yrstub, JSON).
// 역방향 리플렉션이 아니라 스크립트 컴파일러의 타입 검사·LSP 완성용입니다(스텁의 타입은 스크립트에서 불투명 — 칸 목록 없음).
//
//   yr_scripting --stub --clang <clang-cl> --name <단위·모듈> --out <x.yrstub> [--depfile <d>] [--spell-root <폴더>] [-I <폴더>]... [-D <정의>]...
//                --headers <헤더>...
//
// 남기는 것: 대상 헤더에 적힌 namespace 범위(익명·detail 빼고, 이름이 _ 로 시작하면 뺌)의 class·struct·union·enum·using·typedef(+템플릿 표시),
// 함수(+템플릿)와 그 범위 record 의 공개 메서드(이름·qualType). 헤더가 다시 넣는 다른 헤더의 선언은 남기지 않습니다(표에 없는 헤더는 안 보임).
// clang 출력(수백 MB)은 파일로 받아 SAX 로 흘려 읽고 지웁니다. depfile 은 clang 이 쓴 의존(헤더가 바뀔 때만 다시).
//
//   {"yrstub":1,"name":"asset","types":[{"name":"yr::MeshAsset","kind":"class","template":false},…],
//    "functions":[{"owner":"","name":"yr::foo","type":"int (float)"},{"owner":"yr::vec3","name":"length","type":"float () const"},…]}

#include <cstdint>
#include "yr_array.h"
#include "yr_string.h"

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

    struct StubArgs {
        String clang, name, out, depfile, spellRoot;
        Array<String> includes, defines, headers;
    };

    /// --stub 한 번. 실패하면 stderr 에 알리고 false(산출 없음).
    bool makeStub(const StubArgs& a);
    /// .yrstub 읽기. 실패하면 error 에 이유를 적고 false.
    bool readStub(const String& path, Stub* out, String* error);
}

#endif // YR_SCRIPTING_STUB_H_
