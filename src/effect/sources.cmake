# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다. 최상위 옵션 YERM_EFFECT(spec-68 FX)를 끄면
# 애셋 파일만 짓습니다(이펙트 애셋을 NOT_BUILT 로 거절하는 길).
set(YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/yr_effect_asset.cpp)
if(YERM_EFFECT)
    list(APPEND YR_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/yr_afterimage2d.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_effect.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_effect_draw2d.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_effect_strip2d.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_stage_effect2d.cpp
    )
endif()
