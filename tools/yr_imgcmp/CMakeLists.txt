cmake_minimum_required(VERSION 3.21)

# 시험 틀 이미지 비교 도구(spec-04n G8c). 다른 도구(tools/yr_shaderc·yr_fontbake)처럼 엔진과 따로 호스트에서 구성합니다.
#   cmake -S tools/yr_imgcmp -B build/tools/yr_imgcmp
#   cmake --build build/tools/yr_imgcmp --config Release
# 산출물: build/tools/yr_imgcmp/bin/yr_imgcmp(.exe). scripts/gputest.bat·.sh 가 씁니다(없으면 먼저 빌드합니다).
#
# 외부 소스: stb/stb_image_write.h v1.02(glfw deps 와 같은 판) — 차 이미지 PNG 쓰기.
# 파일 형식 머리는 tests/gpu/yr_gputest_image.h 를 함께 씁니다(엔진 헤더는 src/core/yr_array.h·yr_string.h — yr_array.cpp·yr_log.cpp·yr_published.cpp·yr_string.cpp 를 함께 짓습니다).

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_imgcmp LANGUAGES CXX)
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
    add_compile_options(/utf-8)
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

get_filename_component(YRIC_EXT ${CMAKE_CURRENT_LIST_DIR}/../../externals ABSOLUTE)
get_filename_component(YRIC_FORMAT ${CMAKE_CURRENT_LIST_DIR}/../../tests/gpu ABSOLUTE)
get_filename_component(YRIC_ENGINE_CORE ${CMAKE_CURRENT_LIST_DIR}/../../src/core ABSOLUTE)

add_executable(yr_imgcmp yr_imgcmp.cpp ${YRIC_FORMAT}/yr_gputest_image.h
    ${YRIC_ENGINE_CORE}/yr_array.cpp ${YRIC_ENGINE_CORE}/yr_log.cpp ${YRIC_ENGINE_CORE}/yr_published.cpp ${YRIC_ENGINE_CORE}/yr_string.cpp)
target_include_directories(yr_imgcmp PRIVATE ${YRIC_FORMAT} ${YRIC_ENGINE_CORE})
target_include_directories(yr_imgcmp SYSTEM PRIVATE ${YRIC_EXT}/stb)
if(MSVC)
    target_compile_options(yr_imgcmp PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_imgcmp PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_imgcmp PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_imgcmp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
