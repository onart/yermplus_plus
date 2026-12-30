cmake_minimum_required(VERSION 3.21)

# 목소리 합성기(spec-67 VW)의 견본 도구. 다른 도구(tools/yr_vectrace 등)처럼 엔진과 따로 호스트에서 구성합니다.
#   cmake -S tools/yr_voicesample -B build/tools/yr_voicesample
#   cmake --build build/tools/yr_voicesample --config Release
# 산출물: build/tools/yr_voicesample/bin/yr_voicesample(.exe). WAV 저장은 이 도구에만 있습니다(엔진에는 없음).

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_voicesample LANGUAGES CXX)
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

get_filename_component(YRVS_SRC ${CMAKE_CURRENT_LIST_DIR}/../../src ABSOLUTE)

add_executable(yr_voicesample
    yr_voicesample.cpp
    ${YRVS_SRC}/voice/yr_phoneme.h ${YRVS_SRC}/voice/yr_phoneme.cpp
    ${YRVS_SRC}/voice/yr_speech_synth.h ${YRVS_SRC}/voice/yr_speech_synth.cpp
    ${YRVS_SRC}/math/yr_random.cpp
    ${YRVS_SRC}/core/yr_array.cpp ${YRVS_SRC}/core/yr_log.cpp ${YRVS_SRC}/core/yr_published.cpp ${YRVS_SRC}/core/yr_string.cpp)
target_include_directories(yr_voicesample PRIVATE ${YRVS_SRC})
if(MSVC)
    target_compile_options(yr_voicesample PRIVATE /W4 /EHs-c-)
    target_compile_definitions(yr_voicesample PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_voicesample PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_voicesample PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
