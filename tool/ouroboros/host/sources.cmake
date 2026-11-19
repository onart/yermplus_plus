# 게임 호스트 yerm_host_<백엔드>(spec-17 T5, 동적 꼴만)에서 컴파일할 파일. 손으로 적습니다(헤더는 적지 않음).
# 장 문서·장 보기·프로젝트·게임 DLL 올리기는 툴의 것을 그대로 씁니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_host.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_camera.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_command.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_game.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_journal.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_project.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_stage.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_tool_view.cpp
)
