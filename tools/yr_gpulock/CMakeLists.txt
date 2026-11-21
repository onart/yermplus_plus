cmake_minimum_required(VERSION 3.21)

# GPU 시험 잠금을 잡은 채 명령을 돌리는 호스트 도구(spec-04p G8f). 다른 도구처럼 엔진과 따로 호스트에서 구성합니다.
#   cmake -S tools/yr_gpulock -B build/tools/yr_gpulock
#   cmake --build build/tools/yr_gpulock --config Release
# 산출물: build/tools/yr_gpulock/bin/yr_gpulock(.exe). scripts/gputest_android·gputest_web 이 씁니다(없으면 먼저 빌드합니다).
#
# 잠금 코드는 시험 앱과 같은 tests/gpu/yr_gputest_lock.cpp 를 함께 씁니다(엔진 헤더는 넣지 않음).

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_gpulock LANGUAGES CXX)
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

get_filename_component(YRGL_LOCK ${CMAKE_CURRENT_LIST_DIR}/../../tests/gpu ABSOLUTE)

add_executable(yr_gpulock yr_gpulock.cpp ${YRGL_LOCK}/yr_gputest_lock.cpp ${YRGL_LOCK}/yr_gputest_lock.h)
target_include_directories(yr_gpulock PRIVATE ${YRGL_LOCK})
if(MSVC)
    target_compile_options(yr_gpulock PRIVATE /W4 /EHs-c-)
    target_compile_definitions(yr_gpulock PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_gpulock PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_gpulock PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
