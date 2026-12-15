# 툴(우로보로스)에서 컴파일할 파일. 손으로 적습니다(헤더는 적지 않음). 게임 부품 등록(yr_tool_nogame.cpp 또는 게임의 것)은
# yr_add_ouroboros 가 목표마다 따로 붙입니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_camera.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_command.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_game.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_export.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_journal.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_gizmo.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_gizmo2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_gizmo2d_pick.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_idpass.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_inspector.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_log.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_mcp.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_overlay.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_pipe.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_project.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_request.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_selection.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_settings.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_stage.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_titlebar.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_view.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tool_watch.cpp
)
