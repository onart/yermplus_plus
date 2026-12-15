#ifndef YR_SCRIPTING_API_H_
#define YR_SCRIPTING_API_H_

// yr_scripting --api(spec-51 JR4): 엔진 모듈 표(src/yr_modules.json)의 헤더를 모듈마다 스텁(clang)으로 읽어, 해석 단위가 부를 수 있는
// 엔진 API 의 구운 표(src/script/yr_script_api.h 의 ScriptApiModule — 타입·칸·함수와 연결 함수)를 C++ 로 씁니다. 산출은 저장소에 넣습니다
// (엔진 빌드는 clang·이 도구가 필요 없음). 헤더를 고치면 다시 돌리고, 어긋나면 시험(unit/scripting 의 drift 단계)이 잡습니다.
//
//   yr_scripting --api --clang <clang-cl> --src <엔진 src> --out <src/script/gen> [--work <임시 폴더>] [-D <정의>]...
//
// 산출: <out>/yr_script_api_<모듈>.cpp(모듈마다 const ScriptApiModule)·<out>/yr_script_api_modules.cpp(scriptApiModules).
// 표에 드는 것(그 밖은 해석 단위에서 안 보임 — 굽기는 그대로):
// - 타입: 완전히 정의된 record·enum, 대상이 아래 값 타입인 별칭(템플릿 빼고).
// - 값 타입: bool·int(int32_t)·unsigned int(uint32_t)·float·vec2·vec3·vec4·quat·String·StringView·Entity·표의 타입,
//   별칭은 C++ 정수·실수도(불투명 값).
// - 칸: 표의 record 의 공개 데이터 칸 중 타입이 값 타입이거나 표의 record 를 가리키는 포인터인 것(참조·배열·비트 칸 빼고 —
//   포인터 칸은 읽기만, null 이면 해석 단위가 NULL_ACCESS 로 멈춤).
// - 함수·메서드(static 포함): 반환·인자가 값 타입(+ const 참조·쓰기 참조, 반환은 void 도)인 것. 연산자·템플릿·포인터·&&·가변 인자 빼고.
// 이름 풀기: qualType 은 선언 자리 그대로라 함수의 namespace(메서드는 record 와 그 namespace)부터 바깥으로 찾습니다. 연결 함수는 그
// namespace 안에 써서 C++ 도 같은 이름을 보게 합니다.

#include "yr_script_stub.h"

namespace yrs {

    struct ApiArgs {
        String clang, src, out, work;
        Array<String> defines;
    };

    /// --api 한 번. 실패하면 stderr 에 알리고 false.
    bool makeApi(const ApiArgs& a);
}

#endif // YR_SCRIPTING_API_H_
