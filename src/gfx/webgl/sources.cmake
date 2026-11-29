# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
# 헤더는 적지 않습니다 - 빌드에 영향이 없어 CMake가 자동으로 걷습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_gfx_webgl.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../gles_common/yr_gfx_gles_common.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_gfx_compute_none.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_gfx_accel_none.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../yr_gfx_table_none.cpp
)
