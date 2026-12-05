cmake_minimum_required(VERSION 3.21)

# 애셋 팩 굽는 도구. 셰이더·글꼴 도구와 같은 조건입니다: 웹·android 는 교차 빌드라 같은 구성 안에서
# 호스트 실행 파일을 만들 수 없어, 엔진과 따로 호스트에서 구성합니다(scripts/build.bat·build.sh 가 엔진보다 먼저 빌드합니다).
#   cmake -S tools/yr_pack -B build/tools/yr_pack
#   cmake --build build/tools/yr_pack --config Release
# 산출물: build/tools/yr_pack/bin/yr_pack(.exe). 엔진 쪽은 YR_PACK_TOOL 로 찾습니다(cmake/YrPacks.cmake).
#
# 외부 소스(externals/, 런타임과 같은 판):
#   zstd   v1.5.7    압축·풀기(대조) 모두. 런타임은 풀기만 빌드합니다.
#   lz4    v1.10.0   lz4.c + lz4hc.c(LZ4HC 로 압축, 블록 형식).

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_pack LANGUAGES C CXX)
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

set(YRPK_EXT ${CMAKE_CURRENT_LIST_DIR}/../../externals)
get_filename_component(YRPK_EXT ${YRPK_EXT} ABSOLUTE)
set(YRPK_ENGINE_CORE ${CMAKE_CURRENT_LIST_DIR}/../../src/core)
get_filename_component(YRPK_ENGINE_CORE ${YRPK_ENGINE_CORE} ABSOLUTE)

# ---------------------------------------------------------------- zstd(압축 + 풀기)
file(GLOB _zstd_sources
    ${YRPK_EXT}/zstd/common/*.c
    ${YRPK_EXT}/zstd/compress/*.c
    ${YRPK_EXT}/zstd/decompress/*.c)
add_library(yrpk_zstd STATIC ${_zstd_sources})
target_include_directories(yrpk_zstd SYSTEM PUBLIC ${YRPK_EXT})
target_compile_definitions(yrpk_zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0 ZSTD_MULTITHREAD_SUPPORT_DEFAULT=0)

# ---------------------------------------------------------------- lz4(+ HC)
add_library(yrpk_lz4 STATIC ${YRPK_EXT}/lz4/lz4.c ${YRPK_EXT}/lz4/lz4hc.c)
target_include_directories(yrpk_lz4 SYSTEM PUBLIC ${YRPK_EXT})

foreach(t yrpk_zstd yrpk_lz4)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W0)
    else()
        target_compile_options(${t} PRIVATE -w)
    endif()
endforeach()

# ---------------------------------------------------------------- 도구
add_executable(yr_pack
    yr_pack.cpp
    ${YRPK_ENGINE_CORE}/yr_pack_format.h
    ${YRPK_ENGINE_CORE}/yr_array.cpp
    ${YRPK_ENGINE_CORE}/yr_log.cpp ${YRPK_ENGINE_CORE}/yr_published.cpp
    ${YRPK_ENGINE_CORE}/yr_map.cpp
    ${YRPK_ENGINE_CORE}/yr_string.cpp
    # 나누기(--split, spec-26)의 셰이더 벗기기
    ${YRPK_ENGINE_CORE}/../shaders/yr_shader_blob.cpp
    ${YRPK_ENGINE_CORE}/../shaders/yr_shader_strip.cpp
)
target_include_directories(yr_pack PRIVATE ${YRPK_ENGINE_CORE} ${YRPK_ENGINE_CORE}/../shaders)
target_link_libraries(yr_pack PRIVATE yrpk_zstd yrpk_lz4)
if(MSVC)
    target_compile_options(yr_pack PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_pack PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_pack PRIVATE -Wall -Wextra -fno-exceptions)
endif()

set_target_properties(yr_pack PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
