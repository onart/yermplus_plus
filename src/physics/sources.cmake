# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다. 최상위 옵션 YERM_PHYSICS2D(spec-52 PH)·YERM_PHYSICS3D(spec-59 PJ) 중 하나라도
# 켜졌을 때만 읽고, 켜진 쪽 파일만 넣습니다.
set(YR_SOURCES "")
if(YERM_PHYSICS2D)
    list(APPEND YR_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/yr_physics_world2d.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_physics_parts2d.cpp
    )
endif()
if(YERM_PHYSICS3D)
    list(APPEND YR_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/yr_physics_world3d.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_physics_parts3d.cpp
    )
endif()
