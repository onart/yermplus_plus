# 굽는 스크립트(spec-37 JIa — .yrs 선언 → C++ 헤더·등록). 도구(tools/yr_scripting)는 호스트 실행 파일이라 이 구성 안에서 만들지 않고 찾기만 합니다.
# 엔진 구성(CMakeLists.txt)과 게임 DLL 쪽(cmake/YrGameDll.cmake)이 모두 include 합니다.
#
# 게임 쪽에서는 따로 부르지 않고 세 길의 인자로 씁니다(사용자 2026-11-30 — 해석 스크립트가 따로 생길 것이라 HARD_ 로 좁힘):
#   yr_add_game_dll(<이름> SOURCES … HARD_SCRIPTS parts/bob.yrs … [HARD_SCRIPT_ROOT <폴더>] [PROJECT <project.yrproject>])   동적 꼴·내보내기
#   yr_add_ouroboros(<이름> SOURCES … HARD_SCRIPTS … [HARD_SCRIPT_ROOT <폴더>] [PROJECT <파일>])                              정적 툴
#     HARD_SCRIPTS      원본 .yrs(HARD_SCRIPT_ROOT 기준 상대 경로 — 그 경로가 헤더 이름 #include "parts/bob.yrs.h")
#     HARD_SCRIPT_ROOT  기본: 부른 CMakeLists 의 폴더
#     PROJECT           "parts" 표(주기·priority·reap)를 읽을 프로젝트 파일. 기본: YERM_PROJECT_FILE(툴이 빌드 때 넘김), 그것도 없으면 표 없음(기본값)
# 산출은 <빌드>/yrs/<대상 이름>/ 아래(<원본>.yrs.h·game.yrs.h·game.yrs.cpp)이고 그 폴더가 대상의 include 경로가 됩니다. 스크립트가 없어도 빈
# yr::game::registerHardParts 를 넣습니다(들머리가 늘 부름).
#
# 다시 만드는 판단은 DEPFILE(원본·프로젝트 파일)과 도구 실행 파일의 시각만 봅니다. 산출은 내용이 바뀔 때만 다시 써서, 몸체만 바뀐 스크립트는
# 그것을 쓰는 C++ 를 다시 짓지 않습니다(OUTPUT 은 표지 파일, 산출은 BYPRODUCTS).

if(CMAKE_HOST_WIN32)
    set(_yr_scripting_tool_default "${CMAKE_CURRENT_LIST_DIR}/../build/tools/yr_scripting/bin/yr_scripting.exe")
else()
    set(_yr_scripting_tool_default "${CMAKE_CURRENT_LIST_DIR}/../build/tools/yr_scripting/bin/yr_scripting")
endif()
get_filename_component(_yr_scripting_tool_default "${_yr_scripting_tool_default}" ABSOLUTE)
set(YR_SCRIPTING_TOOL "${_yr_scripting_tool_default}" CACHE FILEPATH "호스트용 굽는 스크립트 생성기(tools/yr_scripting) 실행 파일")
set(YERM_PROJECT_FILE "" CACHE FILEPATH "굽는 스크립트의 \"parts\" 표를 읽을 프로젝트 파일(project.yrproject — 툴이 빌드 때 넘김)")

# 세 길이 쓰는 안쪽 함수. <name> 은 부른 쪽의 대상 이름(게임 DLL 이름 등 — 같은 폴더의 다른 부름과 산출 자리를 나눔).
# <out_source> 에 등록 소스(game.yrs.cpp), <out_include> 에 include 폴더, <out_target> 에 생성 대상(없으면 빈 글)을 돌려줍니다.
#   _yr_hard_scripts(<name> <out_source> <out_include> <out_target> ROOT <폴더> PROJECT <파일> SCRIPTS <원본>...)
function(_yr_hard_scripts name out_source out_include out_target)
    cmake_parse_arguments(A "" "ROOT;PROJECT" "SCRIPTS" ${ARGN})
    set(out "${CMAKE_CURRENT_BINARY_DIR}/yrs/${name}")
    set(${out_include} "${out}" PARENT_SCOPE)
    set(${out_source} "${out}/game.yrs.cpp" PARENT_SCOPE)
    if(NOT A_SCRIPTS)
        # 스크립트 없음: 빈 등록(내용이 같으면 다시 쓰지 않음)
        file(CONFIGURE OUTPUT "${out}/game.yrs.cpp" CONTENT
"// 생성 파일(cmake/YrScripting.cmake, spec-37 JIa) - 굽는 스크립트가 없는 대상의 빈 등록.
#include \"core/yr_stage.h\"

namespace yr::game {
    void registerHardParts(StageRegistry&) {}
}
")
        file(CONFIGURE OUTPUT "${out}/game.yrs.h" CONTENT
"// 생성 파일(cmake/YrScripting.cmake, spec-37 JIa) - 굽는 스크립트가 없습니다.
#ifndef YRS_GAME_H_
#define YRS_GAME_H_
#endif // YRS_GAME_H_
")
        set(${out_target} "" PARENT_SCOPE)
        return()
    endif()
    if(NOT EXISTS "${YR_SCRIPTING_TOOL}")
        message(FATAL_ERROR
            "굽는 스크립트 생성기가 없습니다: ${YR_SCRIPTING_TOOL}\n"
            "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build.sh 는 알아서 합니다):\n"
            "  cmake -S tools/yr_scripting -B build/tools/yr_scripting\n"
            "  cmake --build build/tools/yr_scripting --config Release\n"
            "다른 곳에 있으면 -DYR_SCRIPTING_TOOL=<경로> 로 알려 주십시오.")
    endif()
    if(A_ROOT)
        get_filename_component(root "${A_ROOT}" ABSOLUTE)
    else()
        set(root "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    set(sources "")
    set(byproducts "${out}/game.yrs.h" "${out}/game.yrs.cpp")
    foreach(rel ${A_SCRIPTS})
        if(IS_ABSOLUTE "${rel}" OR rel MATCHES "\\.\\.")
            message(FATAL_ERROR "HARD_SCRIPTS 는 HARD_SCRIPT_ROOT(${root}) 기준 상대 경로입니다: ${rel}")
        endif()
        if(NOT EXISTS "${root}/${rel}")
            message(FATAL_ERROR "HARD_SCRIPTS 원본이 없습니다: ${root}/${rel}")
        endif()
        list(APPEND sources "${root}/${rel}")
        string(REGEX REPLACE "\\.yrs$" "" stem "${rel}")
        list(APPEND byproducts "${out}/${stem}.yrs.h")
    endforeach()
    set(project_args "")
    if(A_PROJECT)
        get_filename_component(project "${A_PROJECT}" ABSOLUTE)
        set(project_args --project "${project}")
    endif()
    set(stamp "${out}/yrs.stamp")
    add_custom_command(
        OUTPUT "${stamp}"
        BYPRODUCTS ${byproducts}
        COMMAND "${YR_SCRIPTING_TOOL}" --root "${root}" --out "${out}" --stamp "${stamp}" --depfile "${out}/yrs.d" ${project_args} ${A_SCRIPTS}
        DEPENDS ${sources} "${YR_SCRIPTING_TOOL}"
        DEPFILE "${out}/yrs.d"
        COMMENT "굽는 스크립트 ${A_SCRIPTS}"
        VERBATIM)
    # 생성 대상 하나(한 부름의 백엔드별 대상들이 같은 산출을 나눠 씀)
    set(target "${name}_hard_scripts")
    add_custom_target(${target} DEPENDS "${stamp}" SOURCES ${sources})
    set_target_properties(${target} PROPERTIES FOLDER "scripts")
    set_source_files_properties("${out}/game.yrs.cpp" PROPERTIES GENERATED TRUE)
    set(${out_target} ${target} PARENT_SCOPE)
endfunction()
