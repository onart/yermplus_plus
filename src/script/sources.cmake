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
)
