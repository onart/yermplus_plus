#ifndef YR_SCRIPTING_STUB_H_
#define YR_SCRIPTING_STUB_H_

// yr_scripting 스텁(spec-37 JIb). 굽기 단위의 C++ 공개 헤더·엔진 모듈 헤더를 clang-cl(-ast-dump=json)로 읽어 이름·시그니처만 남긴 표(.yrstub, JSON).
// 역방향 리플렉션이 아니라 스크립트 컴파일러의 타입 검사·LSP 완성용입니다(굽기에서 스텁의 타입은 불투명).
//
//   yr_scripting --stub --clang <clang-cl> --name <단위·모듈> --out <x.yrstub> [--depfile <d>] [--spell-root <폴더>] [-I <폴더>]... [-D <정의>]...
//                --headers <헤더>...
//
// 남기는 것: 대상 헤더에 적힌 namespace 범위(익명·detail 빼고, 이름이 _ 로 시작하면 뺌)의 class·struct·union·enum·using·typedef(+템플릿 표시),
// 함수(+템플릿)와 그 범위 record 의 공개 메서드(이름·qualType). 헤더가 다시 넣는 다른 헤더의 선언은 남기지 않습니다(표에 없는 헤더는 안 보임).
// 해석 단위(spec-51 JR4)를 위해 공개 데이터 칸(비트 칸 빼고)·static 메서드 표시·별칭 대상·완전 정의 표시·바깥 꼬리표(YR_SCRIPT_OUTSIDE —
// 선언에 붙은 clang annotate)도 남깁니다(굽기 검사는 안 씀).
// clang 출력(수백 MB)은 파일로 받아 SAX 로 흘려 읽고 지웁니다. depfile 은 clang 이 쓴 의존(헤더가 바뀔 때만 다시).
//
//   {"yrstub":1,"name":"asset","types":[{"name":"yr::MeshAsset","kind":"class","template":false},…],
//    "functions":[{"owner":"","name":"yr::foo","type":"int (float)"},{"owner":"yr::vec3","name":"length","type":"float () const"},…],
//    "fields":[{"owner":"yr::Transform","name":"position","type":"vec3"},…]}   (표시는 참일 때만: "complete"·"outside"·"static"·"target")

#include "yr_script_stub.h"

namespace yrs {

    using yr::Array;
    using yr::String;
    using yr::StringView;

    struct StubArgs {
        String clang, name, out, depfile, spellRoot;
        Array<String> includes, defines, headers;
        /// 번역 단위 끝에 덧붙일 글(--api 의 인스턴스 별칭 "using YRS_I<k> = …;" — spec-51 JR4).
        String extraSource;
        /// YRS_I<k> 의 이름(k 번째). 그 특수화의 공개 메서드·칸·멤버 별칭을 이 이름의 타입으로 남깁니다(kind "class", target 은 풀린 C++ 이름).
        Array<String> instances;
    };

    /// --stub 한 번. 실패하면 stderr 에 알리고 false(산출 없음).
    bool makeStub(const StubArgs& a);
    /// .yrstub 읽기. 실패하면 error 에 이유를 적고 false.
    bool readStub(const String& path, Stub* out, String* error);
}

#endif // YR_SCRIPTING_STUB_H_
