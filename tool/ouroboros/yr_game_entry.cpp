// 게임 DLL 의 들머리 디딤(동적 꼴, spec-17 T5 P2). yr_add_game_dll(cmake/YrGameDll.cmake)이 게임 DLL 마다 붙입니다 — 게임 코드가 아닙니다.
// 툴·호스트가 GetProcAddress("yrGameEntry") 로 찾아 엔진 판(YR_ENGINE_ABI)을 견주고, 같으면 등록 함수를 부릅니다(yr_tool_game.h).

#include "../../src/core/yr_engine_dll.h"

namespace yr::game {
    void registerParts(StageRegistry& registry);
}

extern "C" __declspec(dllexport) const yr::GameEntry* yrGameEntry() {
    static const yr::GameEntry entry{ YR_ENGINE_ABI, &yr::game::registerParts };
    return &entry;
}
