# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_compiler.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_front.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_vm.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_vm_run.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_api.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_api_core.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_runtime.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_bundle.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_pack_units.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_policy.cpp
    # 구운 엔진 API 표(tools/yr_scripting --api 가 씀, spec-51 JR4)
    ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_log.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_math.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_modules.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_scene.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_time.cpp
    # 옵션으로 꺼진 모듈의 빈 표(아래 생성 표를 짓지 않을 때)
    ${CMAKE_CURRENT_LIST_DIR}/yr_script_api_absent.cpp
)
if(YERM_GLTF_IMPORT)
    list(APPEND YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_gltf.cpp)
endif()
if(YERM_PHYSICS2D)
    list(APPEND YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_physics2d.cpp)
endif()
if(YERM_PHYSICS3D)
    list(APPEND YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/gen/yr_script_api_physics3d.cpp)
endif()
