cmake_minimum_required(VERSION 3.21)

# 벡터 트레이스 도구(spec-43 VT). 1단은 win CLI 로, 다른 도구(tools/yr_imgcmp·yr_fontbake)처럼 엔진과 따로 호스트에서 구성합니다.
#   cmake -S tools/yr_vectrace -B build/tools/yr_vectrace
#   cmake --build build/tools/yr_vectrace --config Release
# 산출물: build/tools/yr_vectrace/bin/yr_vectrace(.exe).
#
# 핵심(core/)은 플랫폼 독립 코드라 2단 android 앱이 이 폴더를 그대로 가져다 짓습니다. 엔진 헤더는 src/core 의
# yr_array.h·yr_string.h·yr_log.h·yr_time.h — yr_array.cpp·yr_log.cpp·yr_published.cpp·yr_string.cpp·yr_time.cpp 를 함께 짓습니다.
#
# 외부 소스(externals/):
#   stb/stb_image.h         v2.29 (nothings/stb 6e9f34d, 2024-07-15, yr_fontbake 의 stb 와 같은 커밋)   입력 비트맵 읽기(CLI 만)
#   stb/stb_image_write.h   v1.02 (yr_imgcmp 와 같은 판)                                               래스터 PNG 쓰기(CLI 만)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_vectrace LANGUAGES CXX)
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

get_filename_component(YRVT_EXT ${CMAKE_CURRENT_LIST_DIR}/../../externals ABSOLUTE)
get_filename_component(YRVT_ENGINE_CORE ${CMAKE_CURRENT_LIST_DIR}/../../src/core ABSOLUTE)
set(YRVT_CORE ${CMAKE_CURRENT_LIST_DIR}/core)

add_executable(yr_vectrace
    yr_vectrace_cli.cpp
    ${YRVT_CORE}/yr_vectrace.h ${YRVT_CORE}/yr_vectrace.cpp
    ${YRVT_ENGINE_CORE}/yr_array.cpp ${YRVT_ENGINE_CORE}/yr_log.cpp ${YRVT_ENGINE_CORE}/yr_published.cpp
    ${YRVT_ENGINE_CORE}/yr_string.cpp ${YRVT_ENGINE_CORE}/yr_time.cpp)
target_include_directories(yr_vectrace PRIVATE ${YRVT_CORE} ${YRVT_ENGINE_CORE})
target_include_directories(yr_vectrace SYSTEM PRIVATE ${YRVT_EXT}/stb)
if(MSVC)
    target_compile_options(yr_vectrace PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_vectrace PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_vectrace PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_vectrace PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
