# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다. 최상위 옵션 YERM_HAIR(spec-33 PV)를 끄면
# 애셋 파일만 짓습니다(머리 스타일 애셋을 NOT_BUILT 로 거절하는 길).
set(YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/yr_hair_style_asset.cpp)
if(YERM_HAIR)
    list(APPEND YR_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/yr_hair_groom.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_hair_batch.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_hair_draw_sim.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_hair_lines.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_hair_material.cpp
    )
endif()
