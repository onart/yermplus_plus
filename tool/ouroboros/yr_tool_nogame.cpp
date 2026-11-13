// 게임이 없는 툴(ouroboros_*)의 부품 등록 함수: 빈 판. 빌트인 부품만 씁니다(spec-17 T2, P7).
// 게임마다 툴 exe 는 yr_add_ouroboros(<이름> SOURCES …) 가 이 파일 대신 게임의 등록 함수를 링크합니다.

#include "../../src/core/yr_stage.h"

namespace yr::game {
    void registerParts(StageRegistry&) {}
}
