# 게임 DLL(동적 꼴, spec-17 T5). 엔진 빌드가 툴 exe 옆에 지은 yerm_engine.cmake 가 끝에서 include 합니다 — 게임 쪽 CMake(프로젝트 code/ 의
# CMakeLists.txt)에서 씁니다:
#
#   cmake_minimum_required(VERSION 3.25)
#   project(my_game CXX)
#   include("${YERM_ENGINE_DIR}/yerm_engine.cmake")     # 툴이 빌드 때 -DYERM_ENGINE_DIR=<툴 exe 폴더> 를 넘김
#   yr_add_game_dll(my_game SOURCES parts.cpp …)
#
#   yr_add_game_dll(<이름> SOURCES <게임 소스…> [HARD_SCRIPTS <원본.yrs…>] [HARD_SCRIPT_ROOT <폴더>] [PROJECT <파일>])
#       백엔드마다 <이름>_<백엔드>.dll(빌드 폴더 바로 아래). HARD_SCRIPTS 는 굽는 스크립트(spec-37 — cmake/YrScripting.cmake). 게임 소스는
#       yr::game::registerParts(StageRegistry&) 를 정의합니다(정적 꼴의 yr_add_ouroboros 와 같은 함수). 툴이 GetProcAddress 로 찾는
#       들머리 yrGameEntry(엔진 판 + 등록 함수)는 이 함수가 붙이는 tool/ouroboros/yr_game_entry.cpp 가 정의합니다.
#       엔진 헤더는 <엔진 리포>/src 기준으로 넣을 수 있습니다(#include "core/yr_stage.h").
#   YERM_BACKENDS   지을 백엔드(기본: 엔진이 지은 것 모두 — YERM_ENGINE_BACKENDS). 툴은 자기 백엔드 하나만 넘깁니다.
#
# 빌드 형태(Debug·Release)와 CRT(/MD)는 엔진과 같아야 합니다(툴은 자기 형태를 CMAKE_BUILD_TYPE 으로 넘김). 툴이 올릴 DLL 의 경로는
# 빌드 폴더의 yerm_game_<백엔드>.txt 에 적힙니다.

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    # 엔진처럼 예외 없이(cmake/YrPlatform.cmake — 옵션 /EHs-c- 와 정의는 가져온 목표가 줌)
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

if(NOT YERM_ENGINE_CONFIG STREQUAL "" AND NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE STREQUAL YERM_ENGINE_CONFIG)
    message(WARNING "[yerm] game dll: CMAKE_BUILD_TYPE '${CMAKE_BUILD_TYPE}' differs from the engine's '${YERM_ENGINE_CONFIG}'")
endif()

include(${CMAKE_CURRENT_LIST_DIR}/YrScripting.cmake)

function(yr_add_game_dll name)
    cmake_parse_arguments(ARG "" "HARD_SCRIPT_ROOT;PROJECT" "SOURCES;HARD_SCRIPTS" ${ARGN})
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "yr_add_game_dll(${name}): SOURCES 가 필요합니다.")
    endif()
    if(NOT ARG_PROJECT)
        set(ARG_PROJECT "${YERM_PROJECT_FILE}")
    endif()
    _yr_hard_scripts(${name} yrs_source yrs_include yrs_target ROOT "${ARG_HARD_SCRIPT_ROOT}" PROJECT "${ARG_PROJECT}" SCRIPTS ${ARG_HARD_SCRIPTS})
    if(YERM_BACKENDS)
        set(backends ${YERM_BACKENDS})
    else()
        set(backends ${YERM_ENGINE_BACKENDS})
    endif()
    foreach(b ${backends})
        if(NOT TARGET yerm::engine_${b})
            message(FATAL_ERROR "yr_add_game_dll(${name}): 엔진에 백엔드 ${b} 가 없습니다(${YERM_ENGINE_BACKENDS}).")
        endif()
        set(t ${name}_${b})
        add_library(${t} SHARED ${ARG_SOURCES} ${yrs_source} ${YERM_ROOT}/tool/ouroboros/yr_game_entry.cpp)
        target_link_libraries(${t} PRIVATE yerm::engine_${b})
        target_compile_features(${t} PRIVATE cxx_std_17)
        target_include_directories(${t} PRIVATE ${YERM_ROOT}/src ${yrs_include})
        if(yrs_target)
            add_dependencies(${t} ${yrs_target})
        endif()
        set_target_properties(${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
                                              ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
        file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/yerm_game_${b}.txt CONTENT "$<TARGET_FILE:${t}>\n")
    endforeach()
endfunction()
