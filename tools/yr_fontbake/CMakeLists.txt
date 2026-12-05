cmake_minimum_required(VERSION 3.21)

# 글꼴 굽는 도구. 셰이더 도구(tools/yr_shaderc)와 같은 조건입니다: 웹·android 는 교차 빌드라 같은 구성 안에서
# 호스트 실행 파일을 만들 수 없어, 엔진과 따로 호스트에서 구성합니다(scripts/build.bat·build.sh 가 엔진보다 먼저 빌드합니다).
#   cmake -S tools/yr_fontbake -B build/tools/yr_fontbake
#   cmake --build build/tools/yr_fontbake --config Release
# 산출물: build/tools/yr_fontbake/bin/yr_fontbake(.exe). 엔진 쪽은 YR_FONT_TOOL 로 찾습니다(cmake/YrFonts.cmake).
#
# 외부 소스(externals/, 도구에만 들어가고 런타임에는 들어가지 않음):
#   stb/stb_truetype.h   v1.26 (nothings/stb 6e9f34d, 2024-07-15)   윤곽 읽기·래스터·SDF·커닝
#   stb/stb_rect_pack.h  v1.01 (같은 커밋)                           아틀라스 채우기
#   basisu/encoder       Basis Universal v2_50                       .basis 인코딩(변환기 transcoder/ 는 엔진과 같은 판)
#   basisu/zstd          zstd 1.5.7 의 헤더 둘만(인코더가 zstd 를 끈 빌드에서도 선언을 끌어옴). 소스는 들이지 않습니다.

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

# 도구는 늘 Release 로 씁니다(basisu 인코더가 Debug 에서 매우 느림). 디버그 판은 직접 -DCMAKE_BUILD_TYPE=Debug 로 구성하십시오.
if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_fontbake LANGUAGES C CXX)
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
    # 예외를 쓰지 않습니다(도구·basisu 모두). CMake 기본 /EHsc 를 빼고 타겟마다 /EHs-c- 를 줍니다.
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

set(YRFB_EXT ${CMAKE_CURRENT_LIST_DIR}/../../externals)
get_filename_component(YRFB_EXT ${YRFB_EXT} ABSOLUTE)
set(YRFB_ENGINE_FONT ${CMAKE_CURRENT_LIST_DIR}/../../src/font)
get_filename_component(YRFB_ENGINE_FONT ${YRFB_ENGINE_FONT} ABSOLUTE)
set(YRFB_ENGINE_CORE ${CMAKE_CURRENT_LIST_DIR}/../../src/core)
get_filename_component(YRFB_ENGINE_CORE ${YRFB_ENGINE_CORE} ABSOLUTE)

find_package(Threads REQUIRED)

# ---------------------------------------------------------------- basisu 인코더(+ 같은 판의 변환기)
# KTX2 는 켜 두되(인코더가 그 길을 함께 컴파일함) zstd 는 들이지 않습니다. 도구는 .basis 만 씁니다.
set(_bu ${YRFB_EXT}/basisu)
add_library(yrfb_basisu_encoder STATIC
    ${_bu}/encoder/basisu_backend.cpp
    ${_bu}/encoder/basisu_basis_file.cpp
    ${_bu}/encoder/basisu_comp.cpp
    ${_bu}/encoder/basisu_enc.cpp
    ${_bu}/encoder/basisu_etc.cpp
    ${_bu}/encoder/basisu_frontend.cpp
    ${_bu}/encoder/basisu_gpu_texture.cpp
    ${_bu}/encoder/basisu_pvrtc1_4.cpp
    ${_bu}/encoder/basisu_resampler.cpp
    ${_bu}/encoder/basisu_resample_filters.cpp
    ${_bu}/encoder/basisu_ssim.cpp
    ${_bu}/encoder/basisu_uastc_enc.cpp
    ${_bu}/encoder/basisu_bc7e_scalar.cpp
    ${_bu}/encoder/basisu_dds_export.cpp
    ${_bu}/encoder/basisu_bc7enc.cpp
    ${_bu}/encoder/jpgd.cpp
    ${_bu}/encoder/basisu_kernels_sse.cpp
    ${_bu}/encoder/basisu_bc15_spmd.cpp
    ${_bu}/encoder/basisu_bc15_spmd_sse.cpp
    ${_bu}/encoder/basisu_opencl.cpp
    ${_bu}/encoder/pvpngreader.cpp
    ${_bu}/encoder/basisu_uastc_hdr_4x4_enc.cpp
    ${_bu}/encoder/basisu_astc_hdr_6x6_enc.cpp
    ${_bu}/encoder/basisu_astc_hdr_common.cpp
    ${_bu}/encoder/basisu_astc_ldr_common.cpp
    ${_bu}/encoder/basisu_astc_ldr_encode.cpp
    ${_bu}/encoder/basisu_astc_ldr_fencode.cpp
    ${_bu}/encoder/basisu_xbc7_encode.cpp
    ${_bu}/encoder/basisu_tinyexr.cpp
    ${_bu}/encoder/3rdparty/android_astc_decomp.cpp
    ${_bu}/transcoder/basisu_transcoder.cpp
)
target_include_directories(yrfb_basisu_encoder SYSTEM PUBLIC ${_bu})
target_compile_definitions(yrfb_basisu_encoder PUBLIC
    BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=0 BASISU_SUPPORT_OPENCL=0)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64|x64")
    target_compile_definitions(yrfb_basisu_encoder PUBLIC BASISU_SUPPORT_SSE=1)
    if(NOT MSVC)
        target_compile_options(yrfb_basisu_encoder PRIVATE -msse4.1)
    endif()
else()
    target_compile_definitions(yrfb_basisu_encoder PUBLIC BASISU_SUPPORT_SSE=0)
endif()
if(MSVC)
    target_compile_options(yrfb_basisu_encoder PRIVATE /W0 /EHs-c- /bigobj)
    target_compile_definitions(yrfb_basisu_encoder PRIVATE _HAS_EXCEPTIONS=0)
else()
    target_compile_options(yrfb_basisu_encoder PRIVATE -w -fno-exceptions)
endif()
target_link_libraries(yrfb_basisu_encoder PUBLIC Threads::Threads)

# ---------------------------------------------------------------- 도구
add_executable(yr_fontbake
    yr_fontbake.cpp
    ${YRFB_ENGINE_FONT}/yr_font_format.h
    ${YRFB_ENGINE_CORE}/yr_array.cpp
    ${YRFB_ENGINE_CORE}/yr_log.cpp ${YRFB_ENGINE_CORE}/yr_published.cpp
    ${YRFB_ENGINE_CORE}/yr_map.cpp
    ${YRFB_ENGINE_CORE}/yr_string.cpp
    ${YRFB_ENGINE_CORE}/yr_time.cpp
)
target_include_directories(yr_fontbake PRIVATE ${YRFB_ENGINE_FONT} ${YRFB_ENGINE_CORE})
target_include_directories(yr_fontbake SYSTEM PRIVATE ${YRFB_EXT}/stb)
target_link_libraries(yr_fontbake PRIVATE yrfb_basisu_encoder Threads::Threads)
# 외부 헤더의 경고는 끄고(/external:W0) 도구 코드만 /W4 로 봅니다.
if(MSVC)
    target_compile_options(yr_fontbake PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_fontbake PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_fontbake PRIVATE -Wall -Wextra -fno-exceptions)
endif()

# 산출물은 구성 하위 폴더 없이 bin/ 에.
set_target_properties(yr_fontbake PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")
