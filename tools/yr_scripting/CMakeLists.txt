cmake_minimum_required(VERSION 3.21)

# 굽는 스크립트 생성기(spec-37 JIa). .yrs 선언 → C++ 헤더·등록 소스. 셰이더·팩 도구와 같은 호스트 도구입니다: 웹·android 는 교차 빌드라
# 같은 구성 안에서 호스트 실행 파일을 만들 수 없어 엔진과 따로 호스트에서 구성합니다(scripts/build.bat·build.sh 가 엔진보다 먼저 빌드).
#   cmake -S tools/yr_scripting -B build/tools/yr_scripting
#   cmake --build build/tools/yr_scripting --config Release
# 산출물: build/tools/yr_scripting/bin/yr_scripting(.exe). 엔진·게임 쪽은 YR_SCRIPTING_TOOL 로 찾습니다(cmake/YrScripting.cmake).
# 외부 소스: nlohmann_json(엔진 yr_json 이 감쌈 — 프로젝트 파일의 "parts" 표를 읽음, 스텁은 clang AST 를 SAX 로 직접).

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_scripting LANGUAGES CXX)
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

set(YRSC_ENGINE_CORE ${CMAKE_CURRENT_LIST_DIR}/../../src/core)
get_filename_component(YRSC_ENGINE_CORE ${YRSC_ENGINE_CORE} ABSOLUTE)

add_executable(yr_scripting
    yr_scripting.cpp
    yr_scripting_front.cpp
    yr_scripting_front.h
    yr_scripting_body.h
    yr_scripting_check.cpp
    yr_scripting_emit.cpp
    yr_scripting_emit.h
    yr_scripting_stub.cpp
    yr_scripting_stub.h
    ${YRSC_ENGINE_CORE}/yr_array.cpp
    ${YRSC_ENGINE_CORE}/yr_json.cpp
    ${YRSC_ENGINE_CORE}/yr_log.cpp
    ${YRSC_ENGINE_CORE}/yr_map.cpp
    ${YRSC_ENGINE_CORE}/yr_string.cpp
)
target_include_directories(yr_scripting PRIVATE ${YRSC_ENGINE_CORE})
target_include_directories(yr_scripting SYSTEM PRIVATE ${YRSC_ENGINE_CORE}/../../externals)   # nlohmann_json/json.hpp(스텁의 SAX)
if(MSVC)
    target_compile_options(yr_scripting PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_scripting PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_scripting PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_scripting PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
