# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
# 헤더는 적지 않습니다 - 빌드에 영향이 없어 CMake가 자동으로 걷습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_atlas.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_binding.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_components.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_debug_param.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_document.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_draw_list.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_drive.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_drive_record.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_element.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_input.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_registry.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_renderer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_root.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_style.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_syntax.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_text_area.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_text_field.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_tool_components.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_values.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ui_xml.cpp
)
