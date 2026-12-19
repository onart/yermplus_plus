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

project(yr_scripting LANGUAGES C CXX)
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
# 프런트엔드(읽기·검사)는 엔진 런타임과 같은 코드(spec-51 JR3 — src/script)
get_filename_component(YRSC_ENGINE_SCRIPT ${YRSC_ENGINE_CORE}/../script ABSOLUTE)

add_executable(yr_scripting
    yr_scripting.cpp
    yr_scripting_api.cpp
    yr_scripting_api.h
    ${YRSC_ENGINE_SCRIPT}/yr_script_front.cpp
    ${YRSC_ENGINE_SCRIPT}/yr_script_front.h
    ${YRSC_ENGINE_SCRIPT}/yr_script_body.h
    ${YRSC_ENGINE_SCRIPT}/yr_script_check.cpp
    ${YRSC_ENGINE_SCRIPT}/yr_script_stub.h
    yr_scripting_emit.cpp
    yr_scripting_emit.h
    yr_scripting_lsp.cpp
    yr_scripting_lsp.h
    yr_scripting_project.cpp
    yr_scripting_project.h
    yr_scripting_stub.cpp
    yr_scripting_stub.h
    ${YRSC_ENGINE_CORE}/yr_array.cpp
    ${YRSC_ENGINE_CORE}/yr_json.cpp
    ${YRSC_ENGINE_CORE}/yr_log.cpp
    ${YRSC_ENGINE_CORE}/yr_map.cpp
    ${YRSC_ENGINE_CORE}/yr_published.cpp
    ${YRSC_ENGINE_CORE}/yr_string.cpp
    # --keygen(spec-51 JR5d): Ed25519 키 쌍
    ${YRSC_ENGINE_CORE}/../../externals/monocypher/monocypher.c
    ${YRSC_ENGINE_CORE}/../../externals/monocypher/monocypher-ed25519.c
)
set_source_files_properties(${YRSC_ENGINE_CORE}/../../externals/monocypher/monocypher.c ${YRSC_ENGINE_CORE}/../../externals/monocypher/monocypher-ed25519.c
                            PROPERTIES COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/W0,-w>")
target_include_directories(yr_scripting PRIVATE ${YRSC_ENGINE_SCRIPT} ${YRSC_ENGINE_CORE})
target_include_directories(yr_scripting SYSTEM PRIVATE ${YRSC_ENGINE_CORE}/../../externals)   # nlohmann_json/json.hpp(스텁의 SAX)
if(MSVC)
    target_compile_options(yr_scripting PRIVATE /W4 /EHs-c- /external:anglebrackets /external:W0)
    target_compile_definitions(yr_scripting PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(yr_scripting PRIVATE -Wall -Wextra -fno-exceptions)
endif()

# LSP 서버(spec-37 JId)가 스텁을 직접 만들 때 엔진 모듈 표·헤더 자리(--engine-src 로 덮음)
get_filename_component(YRSC_ENGINE_SRC ${YRSC_ENGINE_CORE}/.. ABSOLUTE)
target_compile_definitions(yr_scripting PRIVATE "YRSC_ENGINE_SRC=\"${YRSC_ENGINE_SRC}\"")

set_target_properties(yr_scripting PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin$<0:>")

# VS Code 확장(spec-37 JId): vscode/ 를 vsix(zip)로 묶습니다 — code --install-extension <빌드>/yrs-<판>.vsix
# server.json 에 이 빌드의 서버 자리를 적어(설정·위로 찾기가 다 비었을 때 씀) 함께 넣습니다.
set(YRS_VSCODE ${CMAKE_CURRENT_LIST_DIR}/vscode)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${YRS_VSCODE}/package.json)
file(READ ${YRS_VSCODE}/package.json _yrs_package)
string(JSON YRS_VSIX_VERSION GET "${_yrs_package}" version)
set(_yrs_stage ${CMAKE_BINARY_DIR}/vsix)
configure_file(${YRS_VSCODE}/vsix/extension.vsixmanifest.in ${_yrs_stage}/extension.vsixmanifest @ONLY)
configure_file(${YRS_VSCODE}/vsix/Content_Types.xml "${_yrs_stage}/[Content_Types].xml" COPYONLY)
file(GENERATE OUTPUT ${_yrs_stage}/extension/server.json CONTENT "{ \"serverPath\": \"$<TARGET_FILE:yr_scripting>\" }\n")
set(_yrs_files package.json extension.js language-configuration.json syntaxes/yrs.tmLanguage.json)
set(_yrs_copy "")
set(_yrs_depends "")
foreach(f ${_yrs_files})
    list(APPEND _yrs_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different ${YRS_VSCODE}/${f} ${_yrs_stage}/extension/${f})
    list(APPEND _yrs_depends ${YRS_VSCODE}/${f})
endforeach()
set(YRS_VSIX ${CMAKE_BINARY_DIR}/yrs-${YRS_VSIX_VERSION}.vsix)
add_custom_command(
    OUTPUT ${YRS_VSIX}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_yrs_stage}/extension/syntaxes
    ${_yrs_copy}
    COMMAND ${CMAKE_COMMAND} -E rm -f ${YRS_VSIX}
    COMMAND ${CMAKE_COMMAND} -E chdir ${_yrs_stage} ${CMAKE_COMMAND} -E tar cf ${YRS_VSIX} --format=zip "[Content_Types].xml" extension.vsixmanifest extension
    DEPENDS ${_yrs_depends} ${YRS_VSCODE}/vsix/extension.vsixmanifest.in ${YRS_VSCODE}/vsix/Content_Types.xml
    COMMENT "VS Code 확장 묶기 yrs-${YRS_VSIX_VERSION}.vsix"
    VERBATIM)
add_custom_target(yrs_vsix ALL DEPENDS ${YRS_VSIX})
