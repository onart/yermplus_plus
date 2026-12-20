cmake_minimum_required(VERSION 3.21)

# glTF 가져오기 도구(spec-07b K6b). 다른 호스트 도구와 같은 조건입니다: 웹·android 는 교차 빌드라 엔진과 따로 호스트에서 구성합니다.
#   cmake -S tools/yr_gltf -B build/tools/yr_gltf
#   cmake --build build/tools/yr_gltf --config Release
# 산출물: build/tools/yr_gltf/bin/yr_gltf(.exe). 사용법은 yr_gltf.cpp 머리 주석.
#
# 변환은 엔진 모듈 src/scene/yr_gltf_import(spec-54 GL1)을 소스로 넣어 씁니다(런타임 가져오기와 같은 코드). 외부 소스(externals/):
#   cgltf          v1.15     glTF·glb 읽기(헤더 하나, 구현은 yr_gltf_import.cpp 에서).
#   meshoptimizer  v1.3      양자화·정점 다시 잇기(엔진 모듈) + 순서 최적화·단순화(이 도구의 메시 걸이)(src/*.cpp).
#   mikktspace     3e895b4   접선(엔진 모듈, 릴리스가 없어 master 최신 커밋).
# 텍스처는 KTX-Software 의 ktx(tools/ktx)를 부릅니다. 기본 경로는 저장소의 build/tools/ktx/bin 입니다(--ktx 로 바꿈).

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_gltf LANGUAGES C CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/YrMsvcDeps.cmake)   # /showIncludes 접두어를 빌드(65001) 바이트로 — 백로그 ND

get_property(_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_multi)
    set(CMAKE_CONFIGURATION_TYPES "Release;Debug" CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    add_compile_options(/MP /utf-8)
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

get_filename_component(YRGL_ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
set(YRGL_EXT ${YRGL_ROOT}/externals)

# ---------------------------------------------------------------- meshoptimizer·mikktspace
file(GLOB _meshopt_sources ${YRGL_EXT}/meshoptimizer/*.cpp)
add_library(yrgl_meshopt STATIC ${_meshopt_sources})
add_library(yrgl_mikk STATIC ${YRGL_EXT}/mikktspace/mikktspace.c)
foreach(t yrgl_meshopt yrgl_mikk)
    target_include_directories(${t} SYSTEM INTERFACE ${YRGL_EXT})
    if(MSVC)
        target_compile_options(${t} PRIVATE /W0)
    else()
        target_compile_options(${t} PRIVATE -w)
    endif()
endforeach()
if(MSVC)
    target_compile_options(yrgl_meshopt PRIVATE /EHs-c-)
    target_compile_definitions(yrgl_meshopt PRIVATE _HAS_EXCEPTIONS=0)
else()
    target_compile_options(yrgl_meshopt PRIVATE -fno-exceptions)
endif()

# ---------------------------------------------------------------- 도구
add_executable(yr_gltf
    yr_gltf.cpp
    ${YRGL_ROOT}/src/scene/yr_gltf_import.h ${YRGL_ROOT}/src/scene/yr_gltf_import.cpp
    ${YRGL_ROOT}/src/core/yr_mesh_format.h
    ${YRGL_ROOT}/src/core/yr_material_format.h
    ${YRGL_ROOT}/src/core/yr_model_format.h
    ${YRGL_ROOT}/src/core/yr_anim_format.h
    ${YRGL_ROOT}/src/core/yr_array.cpp
    ${YRGL_ROOT}/src/core/yr_log.cpp ${YRGL_ROOT}/src/core/yr_published.cpp
    ${YRGL_ROOT}/src/core/yr_map.cpp
    ${YRGL_ROOT}/src/core/yr_string.cpp
)
target_include_directories(yr_gltf PRIVATE ${YRGL_ROOT}/src/core)
target_include_directories(yr_gltf SYSTEM PRIVATE ${YRGL_EXT})
target_link_libraries(yr_gltf PRIVATE yrgl_meshopt yrgl_mikk)
if(CMAKE_HOST_WIN32)
    set(_ktx "${YRGL_ROOT}/build/tools/ktx/bin/ktx.exe")
else()
    set(_ktx "${YRGL_ROOT}/build/tools/ktx/bin/ktx")
endif()
target_compile_definitions(yr_gltf PRIVATE
    YRGL_DEFAULT_PIPELINE="${YRGL_ROOT}/src/scene/lit.yrpipe"
    YRGL_DEFAULT_KTX="${_ktx}")
if(MSVC)
    target_compile_options(yr_gltf PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_gltf PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_gltf PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_gltf PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
