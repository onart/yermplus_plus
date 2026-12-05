cmake_minimum_required(VERSION 3.21)

# 셰이더 굽는 도구. 웹·android 는 교차 빌드라 같은 구성 안에서 호스트 실행 파일을 만들 수 없어,
# 엔진과 따로 호스트에서 구성합니다(scripts/build.bat 이 엔진보다 먼저 빌드합니다).
#   cmake -S tools/yr_shaderc -B build/tools/yr_shaderc
#   cmake --build build/tools/yr_shaderc --config Release
# 산출물: build/tools/yr_shaderc/bin/yr_shaderc(.exe). 엔진 쪽은 YR_SHADER_TOOL 로 찾습니다(cmake/YrShaders.cmake).
#
# 외부 소스(externals/, 테스트·문서는 걷어냄):
#   glslang        vulkan-sdk-1.4.363.0   GLSL → SPIR-V
#   spirv-headers  vulkan-sdk-1.4.363.0
#   spirv-tools    vulkan-sdk-1.4.363.0   검증(spirv-val), Tint 의 SPIR-V 읽기
#   spirv-cross    vulkan-sdk-1.4.363.0   반영, GLSL·ESSL·HLSL 쓰기
#   tint           Dawn chromium/8110 (4a4e5d06e909)   SPIR-V → WGSL. abseil 대신 shim/absl 의 대체 헤더를 씁니다.
# D3D 는 Windows SDK 의 FXC(d3dcompiler_47)·DXC(dxcompiler + dxil 서명)를 씁니다. 빌드 때 두 dll 을 도구 옆에 복사합니다.

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

# 도구는 늘 Release 로 씁니다. 디버그 판이 필요하면 직접 -DCMAKE_BUILD_TYPE=Debug 로 구성하십시오.
# project() 가 MSVC 에서 빈 값을 Debug 로 채우므로 그 전에 정합니다(다중 구성 제너레이터는 무시).
if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "빌드 구성")
endif()

project(yr_shaderc LANGUAGES C CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/YrMsvcDeps.cmake)   # /showIncludes 접두어를 빌드(65001) 바이트로 — 백로그 ND

get_property(_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_multi)
    set(CMAKE_CONFIGURATION_TYPES "Release;Debug" CACHE STRING "" FORCE)
endif()

# Tint 가 C++20(std::span 등)을 요구합니다. 엔진(C++17)과는 별개 프로젝트입니다.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 도구 안의 CRT 를 하나로(정적). 엔진의 YERM_MSVC_STATIC_RUNTIME 과는 별개입니다.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    add_compile_options(/MP /utf-8)
endif()

set(YRSC_EXT ${CMAKE_CURRENT_LIST_DIR}/../../externals)
get_filename_component(YRSC_EXT ${YRSC_EXT} ABSOLUTE)
set(YRSC_ENGINE_SHADERS ${CMAKE_CURRENT_LIST_DIR}/../../src/shaders)
get_filename_component(YRSC_ENGINE_SHADERS ${YRSC_ENGINE_SHADERS} ABSOLUTE)
set(YRSC_ENGINE_CORE ${CMAKE_CURRENT_LIST_DIR}/../../src/core)
get_filename_component(YRSC_ENGINE_CORE ${YRSC_ENGINE_CORE} ABSOLUTE)

# ---------------------------------------------------------------- SPIRV-Headers / SPIRV-Tools
set(SPIRV_SKIP_TESTS ON CACHE BOOL "" FORCE)
set(SPIRV_SKIP_EXECUTABLES ON CACHE BOOL "" FORCE)
set(SPIRV_WERROR OFF CACHE BOOL "" FORCE)
set(SKIP_SPIRV_TOOLS_INSTALL ON CACHE BOOL "" FORCE)
set(SPIRV_HEADERS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
set(SPIRV_HEADERS_SKIP_EXAMPLES ON CACHE BOOL "" FORCE)
set(SPIRV_TOOLS_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV-Headers_SOURCE_DIR ${YRSC_EXT}/spirv-headers)
add_subdirectory(${YRSC_EXT}/spirv-headers ext/spirv-headers EXCLUDE_FROM_ALL)
add_subdirectory(${YRSC_EXT}/spirv-tools ext/spirv-tools EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- glslang
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
add_subdirectory(${YRSC_EXT}/glslang ext/glslang EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- SPIRV-Cross
set(SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_MSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_UTIL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_GLSL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory(${YRSC_EXT}/spirv-cross ext/spirv-cross EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- Tint (Dawn 의 빌드 없이 src/tint 만)
# Tint 의 CMakeLists.txt 가 Dawn 최상위에서 받던 것들을 여기서 채웁니다.
set(TINT_ROOT_SOURCE_DIR ${YRSC_EXT}/tint)
set(TINT_SPIRV_HEADERS_DIR ${YRSC_EXT}/spirv-headers)
set(TINT_SPIRV_TOOLS_DIR ${YRSC_EXT}/spirv-tools)
set(DAWN_BUILD_GEN_DIR ${CMAKE_BINARY_DIR}/tint_gen)
set(DAWN_THIRD_PARTY_DIR ${CMAKE_BINARY_DIR}/tint_none)
set(DAWN_INCLUDE_DIR ${YRSC_EXT}/tint/include)
set(DAWN_WERROR OFF)
set(DAWN_BUILD_PROTOBUF OFF)
set(TINT_BUILD_CMD_TOOLS OFF)
set(TINT_BUILD_TESTS OFF)
set(TINT_BUILD_BENCHMARKS OFF)
set(TINT_BUILD_FUZZERS OFF)
set(TINT_BUILD_SPV_READER ON)
set(TINT_BUILD_WGSL_READER ON)
set(TINT_BUILD_WGSL_WRITER ON)
set(TINT_BUILD_SPV_WRITER OFF)
set(TINT_BUILD_GLSL_WRITER OFF)
set(TINT_BUILD_GLSL_VALIDATOR OFF)
set(TINT_BUILD_HLSL_WRITER OFF)
set(TINT_BUILD_MSL_WRITER OFF)
set(TINT_BUILD_NULL_WRITER OFF)
set(TINT_BUILD_IR_BINARY OFF)
set(TINT_BUILD_MESA OFF)
set(TINT_ENABLE_INSTALL OFF)
if(MSVC)
    set(COMPILER_IS_MSVC TRUE)
endif()

# Dawn 의 DawnCompilerExtraFlags.cmake 가 주던 것 중 Tint 에 필요한 것만.
function(common_compile_options target)
    # Dawn 의 src/utils 는 NDEBUG 나 DAWN_ENABLE_ASSERTS 중 하나를 요구합니다(Release 는 NDEBUG 가 있음).
    target_compile_definitions(${target} PUBLIC DAWN_HAVE_UTILS_BUILD_CONFIG $<$<CONFIG:Debug>:DAWN_ENABLE_ASSERTS>)
    if(WIN32)
        target_compile_definitions(${target} PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(MSVC)
        target_compile_options(${target} PUBLIC /Zc:preprocessor /bigobj)
    else()
        target_compile_options(${target} PRIVATE -fno-exceptions -fno-rtti)
    endif()
endfunction()

# Tint 는 abseil 을 strconv 의 absl::from_chars 한 곳에서만 씁니다. std::from_chars 로 대신합니다.
add_library(yrsc_absl_shim INTERFACE)
target_include_directories(yrsc_absl_shim INTERFACE ${CMAKE_CURRENT_LIST_DIR}/shim)
add_library(absl::strings ALIAS yrsc_absl_shim)

# Dawn 의 src/utils 중 Tint 가 링크하는 것(dawn_shared_utils).
add_library(dawn_shared_utils STATIC ${YRSC_EXT}/tint/src/utils/assert.cc ${YRSC_EXT}/tint/src/utils/log.cc)
target_include_directories(dawn_shared_utils PUBLIC ${YRSC_EXT}/tint)
common_compile_options(dawn_shared_utils)

# Tint 의 CMakeLists 는 PROJECT_SOURCE_DIR 를 Dawn 루트로 봅니다.
set(_yrsc_project_source_dir ${PROJECT_SOURCE_DIR})
set(PROJECT_SOURCE_DIR ${YRSC_EXT}/tint)
add_subdirectory(${YRSC_EXT}/tint/src/tint ext/tint EXCLUDE_FROM_ALL)
set(PROJECT_SOURCE_DIR ${_yrsc_project_source_dir})

# ---------------------------------------------------------------- 도구
add_executable(yr_shaderc
    yr_shaderc.cpp
    yr_shaderc_compile.cpp
    yr_shaderc_compile.h
    yr_shaderc_layout.cpp
    yr_shaderc_layout.h
    yr_shaderc_targets.cpp
    yr_shaderc_targets.h
    yr_shaderc_container.cpp
    yr_shaderc_container.h
    ${YRSC_ENGINE_SHADERS}/yr_shader_format.h
    ${YRSC_ENGINE_SHADERS}/yr_shader_blob.cpp
    ${YRSC_ENGINE_SHADERS}/yr_shader_strip.cpp
    ${YRSC_ENGINE_CORE}/yr_array.cpp
    ${YRSC_ENGINE_CORE}/yr_log.cpp ${YRSC_ENGINE_CORE}/yr_published.cpp
    ${YRSC_ENGINE_CORE}/yr_string.cpp
)
target_include_directories(yr_shaderc PRIVATE ${YRSC_ENGINE_SHADERS} ${YRSC_ENGINE_CORE})
target_include_directories(yr_shaderc SYSTEM PRIVATE
    ${YRSC_EXT}/spirv-cross
    ${YRSC_EXT}/tint
    ${YRSC_EXT}/tint/include
)
target_link_libraries(yr_shaderc PRIVATE
    glslang glslang-default-resource-limits SPIRV-Tools-static
    spirv-cross-glsl spirv-cross-hlsl spirv-cross-util
    tint_api tint_lang_spirv_reader tint_lang_wgsl_reader tint_lang_wgsl_writer
)
common_compile_options(yr_shaderc)
# 외부 헤더의 경고는 끄고(/external:W0) 도구 코드만 /W4 로 봅니다.
if(MSVC)
    target_compile_options(yr_shaderc PRIVATE /W4 /external:anglebrackets /external:W0)
endif()

# 산출물은 구성 하위 폴더 없이 bin/ 에(제너레이터 식이 있으면 다중 구성 제너레이터가 하위 폴더를 붙이지 않음).
set_target_properties(yr_shaderc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")

# ---------------------------------------------------------------- D3D (Windows 만)
if(WIN32)
    # dxcapi.h 가 있는 Windows SDK 를 찾고, 같은 판의 bin 에서 dll 을 가져옵니다.
    find_path(YRSC_DXCAPI_DIR dxcapi.h PATHS "$ENV{WindowsSdkDir}Include/$ENV{WindowsSDKVersion}um")
    if(NOT YRSC_DXCAPI_DIR)
        message(FATAL_ERROR "Windows SDK 의 dxcapi.h 를 찾지 못했습니다(DXC). Windows SDK 10.0.22621 이상이 필요합니다.")
    endif()
    # <Kits>/Include/<판>/um → <Kits>/bin/<판>/x64
    get_filename_component(_sdk_ver_dir ${YRSC_DXCAPI_DIR} DIRECTORY)
    get_filename_component(_sdk_ver ${_sdk_ver_dir} NAME)
    get_filename_component(_sdk_inc ${_sdk_ver_dir} DIRECTORY)
    get_filename_component(_sdk_root ${_sdk_inc} DIRECTORY)
    set(_sdk_bin "${_sdk_root}/bin/${_sdk_ver}/x64")
    foreach(dll dxcompiler.dll dxil.dll d3dcompiler_47.dll)
        if(NOT EXISTS "${_sdk_bin}/${dll}")
            message(FATAL_ERROR "Windows SDK 에 ${dll} 이 없습니다: ${_sdk_bin}")
        endif()
        add_custom_command(TARGET yr_shaderc POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_sdk_bin}/${dll}" $<TARGET_FILE_DIR:yr_shaderc>
            VERBATIM)
    endforeach()
    message(STATUS "[yr_shaderc] Windows SDK ${_sdk_ver} 의 FXC·DXC 를 씁니다: ${_sdk_bin}")
    target_include_directories(yr_shaderc PRIVATE ${YRSC_DXCAPI_DIR})
    target_link_libraries(yr_shaderc PRIVATE d3dcompiler dxcompiler)
    target_compile_definitions(yr_shaderc PRIVATE YRSC_HAS_D3D=1)
endif()
