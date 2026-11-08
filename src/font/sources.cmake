# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
# 헤더는 적지 않습니다 - 빌드에 영향이 없어 CMake가 자동으로 걷습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_font.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_glyph_run.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_string_table.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_text_layout.cpp
)
