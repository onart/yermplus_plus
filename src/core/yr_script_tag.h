#ifndef YR_SCRIPT_TAG_H_
#define YR_SCRIPT_TAG_H_

// 해석 단위 권한 꼬리표(spec-51 JR4 축 2). 엔진 공개 헤더의 선언 자리에 붙이는 표시가 정본입니다(정방향 — 새 API 가 늘어도 권한 표를
// 손보지 않음). 스텁·API 생성기(tools/yr_scripting, clang)가 읽고, 다른 컴파일러에서는 비어 결과물이 그대로입니다.
//
//   YR_SCRIPT_OUTSIDE   바깥(파일·네트워크·프로세스·시스템 설정 등 게임 밖)에 닿는 선언. 「모드」 기본 표(ScriptPermissions::modded)가
//                       저절로 뺍니다. 함수·메서드면 그 선언 앞에, 타입이면 class/struct 뒤에 붙입니다(타입에 붙이면 메서드 모두).
//
//       YR_SCRIPT_OUTSIDE bool loadPack(StringView path);
//       class YR_SCRIPT_OUTSIDE FileWriter { … };

#if defined(__clang__)
#   define YR_SCRIPT_OUTSIDE [[clang::annotate("yr_outside")]]
#else
#   define YR_SCRIPT_OUTSIDE
#endif

#endif // YR_SCRIPT_TAG_H_
