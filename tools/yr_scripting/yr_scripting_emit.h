#ifndef YR_SCRIPTING_EMIT_H_
#define YR_SCRIPTING_EMIT_H_

// yr_scripting 의 C++ 내기(spec-37 JIa). resolve 를 마친 Unit 에서 셋을 만듭니다.
//   <원본>.yrs.h   파일마다: enum class·struct(같은 배치, YRS_LAYOUT_HASH, 등록 쪽 friend)·부품 안 using·Manager 고르기 특수화
//                  (프로젝트 파일 "parts" 의 주기·priority·reap 이 기본과 다르면 — C++ 는 e.getComponent<Bob>() 그대로)
//   game.yrs.h     단위 묶음 헤더(파일 헤더를 기대는 순서대로 모두 넣음)
//   game.yrs.cpp   yr::game::registerHardParts — 부품마다 registerPart(struct 칸은 끝 칸으로 펼침, 칸 아님은 뺌)

#include "yr_scripting_front.h"

namespace yrs {

    /// 부품 하나의 갱신 성질(프로젝트 파일 "parts" 의 한 줄). 기본값은 C++ registerPart 의 기본값과 같습니다.
    struct PartMeta {
        String name;
        /// 밀리초. PERIOD_NEVER 면 update 없음(엔진 NEVER).
        uint32_t periodMS = 0;
        int32_t priority = 0;
        /// REAP_NAMES 번호(엔진 Reap 차례). 기본 MarkCompact.
        uint8_t reap = 1;
        /// 단위의 부품과 짝지어졌는지(내기가 채움 — 짝 없는 줄은 알림).
        bool matched = false;
    };
    constexpr uint32_t PERIOD_NEVER = ~0u;
    extern const char* const REAP_NAMES[4];

    /// 파일 헤더를 넣을 차례(기대는 파일이 먼저). 파일끼리 서로 기대면(헤더 순환) diags 에 적고 false.
    bool fileOrder(const Unit& unit, Array<uint32_t>* order, Array<Diag>* diags);
    /// 선언(struct·부품)의 배치 해시: 칸 이름·타입·순서(struct 칸은 안쪽까지)의 FNV-1a 64. 힌트·초깃값·접근·꼬리표는 넣지 않습니다.
    uint64_t layoutHash(const Unit& unit, uint32_t decl);

    String emitFileHeader(const Unit& unit, uint32_t file, Array<PartMeta>* meta);
    String emitUnitHeader(const Unit& unit, const Array<uint32_t>& order);
    String emitRegistration(const Unit& unit, const Array<PartMeta>& meta);
}

#endif // YR_SCRIPTING_EMIT_H_
