# 저작도구 우로보로스(spec-17 T1·T2·T3). src/CMakeLists.txt 가 Windows 에서 include 합니다(엔진 소스의 소스 속성 — YR_INTERNAL·SIMD 플래그 —
# 은 디렉터리 범위라, 엔진 소스를 다시 컴파일하는 이 목표들은 그 디렉터리에서 만들어야 합니다).
#
#   ouroboros_vulkan · ouroboros_d3d11 · ouroboros_d3d12   엔진 소스 + 툴 소스 + 빈 게임 등록(yr_tool_nogame.cpp), YR_TOOL(진입 걸이)
#   yr_add_ouroboros(<이름> SOURCES <게임 소스…>)            게임마다 툴 exe(정적 꼴, 축 6-2): ouroboros_<이름>_<백엔드>. 게임 소스가
#                                                         yr::game::registerParts(StageRegistry&) 를 정의합니다(동적 꼴 T5 와 같은 함수).
#                                                         이 디렉터리 범위에서 불러야 합니다(위와 같은 까닭). 견본: tests/tool/sample_game.
#
# UI 애셋은 임베드 팩 ouroboros_ui(글꼴·테마별 스타일·마크업, 묶음 "tool")입니다. 글꼴은 빌드 때 시스템 글꼴을 굽습니다(캐시 변수 OUROBOROS_UI_FONT·OUROBOROS_UI_FONT_SLASH —
# 나중에 리포 안 글꼴로 바꾸려면 기본값만 바꿈). 툴 소스에는 YR_INTERNAL 을 붙이지 않습니다(응용단 코드).

set(_ob_dir ${CMAKE_CURRENT_LIST_DIR})
yr_read_sources(_ob_sources ../tool/ouroboros)
file(GLOB _ob_headers CONFIGURE_DEPENDS ${_ob_dir}/*.h)
source_group(TREE ${_ob_dir} PREFIX ouroboros FILES ${_ob_sources} ${_ob_headers})
if(MSVC)
    set_property(SOURCE ${_ob_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()

# ------------------------------------------------------------------ 게임 내보내기(spec-17 T8 P2)
# 툴의 내보내기가 이 리포를 <프로젝트>/build/export-<b> 에 정적·Release·백엔드 하나로 구성하며 YERM_EXPORT_CODE(프로젝트 code/)를 넘깁니다.
# 그때는 툴 대상을 만들지 않고 yr_add_game_exe 로 게임 exe 하나(yerm_export_game — 엔진 + 호스트(내보낸 꼴, YR_EXPORT_GAME) + 게임 부품)만
# 만듭니다. 게임 code/CMakeLists.txt 는 동적 꼴(T5)과 같은 것을 그대로 씁니다 — 이 모드의 yerm_engine.cmake 에서 yr_add_game_dll 은 소스만 적음.
set(YERM_EXPORT_CODE "" CACHE PATH "게임 내보내기(spec-17 T8): 프로젝트 code/ 폴더. 설정하면 게임 exe yerm_export_game 만 만듭니다(툴 대상 없음).")
set(YERM_EXPORT_NAME "game" CACHE STRING "게임 내보내기(spec-17 T8): 게임 exe 이름(확장자 없음).")
set(YERM_EXPORT_BACKEND "vulkan" CACHE STRING "게임 내보내기(spec-17 T8): 게임 exe 의 백엔드 하나(vulkan·d3d12·d3d11·gl3).")

# 게임 exe 하나: 엔진 소스 + 호스트 소스 + sources. 결과 파일 <빌드>/yerm_export_game.txt(첫 줄 exe, 둘째 줄 PDB — 툴의 GameBuild 가 읽음).
# 이 디렉터리 범위(src/)에서 불러야 합니다(엔진 소스의 소스 속성). 백엔드는 YERM_EXPORT_BACKEND 하나(구성된 백엔드 중).
function(yr_add_game_exe name)
    cmake_parse_arguments(ARG "" "PROJECT" "SOURCES" ${ARGN})
    _yr_hard_scripts(yerm_export_game yrs_sources yrs_includes yrs_target PROJECT "${ARG_PROJECT}")
    set(b ${YERM_EXPORT_BACKEND})
    if(NOT b IN_LIST YR_BACKENDS)
        message(FATAL_ERROR "yr_add_game_exe: YERM_EXPORT_BACKEND '${b}' is not a configured backend (${YR_BACKENDS})")
    endif()
    yr_read_sources(_host_sources ../tool/ouroboros/host)
    file(GLOB _host_headers CONFIGURE_DEPENDS ${_ob_dir}/host/*.h)
    if(MSVC)
        set_property(SOURCE ${_host_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    endif()
    # tool/lit 기술(장의 LitMaterial)만 든 작은 임베드 팩(툴의 ouroboros_ui 는 글꼴을 굽느라 무거움)
    yr_add_pack(yerm_export_lit OUTPUT yerm_export_lit.yrpack EMBED
        ROOT ${_ob_dir}/ui
        ENTRIES "tool none PIPELINE_DESC tool/lit ${_ob_dir}/../../src/scene/lit.yrpipe")
    set(app yerm_export_game)
    add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_host_sources} ${_host_headers} ${ARG_SOURCES} ${yrs_sources})
    if(yrs_target)
        add_dependencies(${app} ${yrs_target})
    endif()
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    target_compile_definitions(${app} PRIVATE YR_HOST YR_EXPORT_GAME)
    target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
    # 게임 소스는 엔진 헤더를 src 기준으로 넣음(yr_add_ouroboros·yr_add_game_dll 과 같은 길)
    target_include_directories(${app} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${yrs_includes})
    # 창 앱(콘솔 창 없음 — 로그는 stdout 그대로라 파이프로 받는 툴·시험은 읽음). PDB 는 Release 에도(/Z7 + /DEBUG, 링커가 하나로 모음)
    set_target_properties(${app} PROPERTIES OUTPUT_NAME ${name} WIN32_EXECUTABLE ON FOLDER "export")
    if(MSVC)
        target_compile_options(${app} PRIVATE /Z7)
        target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup /DEBUG /OPT:REF /OPT:ICF)
    endif()
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
    yr_target_pack(${app} yerm_export_lit)
    file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/yerm_export_game.txt CONTENT "$<TARGET_FILE:${app}>\n$<TARGET_PDB_FILE:${app}>\n")
endfunction()

if(YERM_EXPORT_CODE)
    if(YR_ENGINE_DYNAMIC)
        message(FATAL_ERROR "YERM_EXPORT_CODE needs the static form (YERM_ENGINE_DLL OFF)")
    endif()
    set(_ex_engine ${CMAKE_BINARY_DIR}/export_engine)
    file(WRITE ${_ex_engine}/yerm_engine.cmake [=[
# 게임 내보내기(spec-17 T8)의 yerm_engine.cmake. 엔진 빌드(tool/ouroboros/ouroboros.cmake)가 쓴 파일입니다 - 손으로 고치지 마십시오.
# yr_add_game_dll 은 소스(절대 경로)만 적고, 게임 exe 는 엔진 빌드가 src/ 범위에서 yr_add_game_exe 로 짓습니다.
function(yr_add_game_dll name)
    cmake_parse_arguments(ARG "" "PROJECT" "SOURCES" ${ARGN})
    foreach(s ${ARG_SOURCES})
        get_filename_component(a "${s}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        set_property(GLOBAL APPEND PROPERTY YR_EXPORT_GAME_SOURCES "${a}")
    endforeach()
    # 굽는 스크립트(spec-37): 프로젝트 파일만 넘기고, 단위 읽기·생성은 yr_add_game_exe 가 src/ 범위에서
    if(ARG_PROJECT)
        get_filename_component(p "${ARG_PROJECT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        set_property(GLOBAL PROPERTY YR_EXPORT_PROJECT "${p}")
    endif()
endfunction()
]=])
    set(YERM_ENGINE_DIR ${_ex_engine})
    if(EXISTS "${YERM_EXPORT_CODE}/CMakeLists.txt")
        add_subdirectory(${YERM_EXPORT_CODE} ${CMAKE_BINARY_DIR}/export_code)
    endif()
    get_property(_ex_sources GLOBAL PROPERTY YR_EXPORT_GAME_SOURCES)
    if(NOT _ex_sources)
        # 코드 없는 프로젝트(앱 요청 E21): code/ 가 없거나 yr_add_game_dll 이 없으면 엔진 기본 부품만 — 빈 등록 하나로 짓습니다
        message(STATUS "YERM_EXPORT_CODE: no yr_add_game_dll in ${YERM_EXPORT_CODE} - building with no game parts")
        set(_ex_empty "${CMAKE_BINARY_DIR}/export_empty/yr_no_game_parts.cpp")
        file(CONFIGURE OUTPUT "${_ex_empty}" CONTENT [=[
// 게임 부품 없음(앱 요청 E21): 프로젝트에 code/ 의 yr_add_game_dll 이 없어 엔진 기본 부품만 씁니다. 엔진 빌드가 쓴 파일입니다.
#include "core/yr_stage.h"

namespace yr::game {
    void registerParts(StageRegistry&) {}
}
]=])
        set(_ex_sources "${_ex_empty}")
    endif()
    get_property(_ex_project GLOBAL PROPERTY YR_EXPORT_PROJECT)
    if(NOT _ex_project)
        set(_ex_project "${YERM_PROJECT_FILE}")
    endif()
    yr_add_game_exe(${YERM_EXPORT_NAME} SOURCES ${_ex_sources} PROJECT "${_ex_project}")
    return()
endif()

# 툴 콘솔(T1 손 확인 후속, 2026-11-14). OFF(기본)면 툴 exe 를 창 앱(WIN32 서브시스템)으로 짓지만 YR_NO_CONSOLE 은 붙이지 않아
# 로그는 stdout 그대로입니다(capture·--batch·--mcp 처럼 리다이렉트·파이프된 출력은 끊기지 않음). 엔진 전체의 YERM_USE_CONSOLE 과 따로입니다.
option(YERM_TOOL_CONSOLE "툴 exe 에 콘솔 창을 띄웁니다" OFF)

set(OUROBOROS_UI_FONT "C:/Windows/Fonts/malgunbd.ttf" CACHE FILEPATH "툴 UI 글꼴(TTF·OTF·TTC, 라틴·한글). 빌드 때 tools/yr_fontbake 로 굽습니다.")
set(OUROBOROS_UI_FONT_SLASH "C:/Windows/Fonts/segoeuib.ttf" CACHE FILEPATH "툴 UI 글꼴의 백슬래시 한 글자(대체 — 한국어 글꼴은 그 자리에 원 기호를 그림).")
set(_ob_font_cfg ${CMAKE_BINARY_DIR}/ouroboros_fontcfg)
configure_file(${_ob_dir}/fonts/ui.fontbake.in ${_ob_font_cfg}/ouroboros_ui.fontbake @ONLY)
configure_file(${_ob_dir}/fonts/ui_slash.fontbake.in ${_ob_font_cfg}/ouroboros_ui_slash.fontbake @ONLY)
yr_add_fonts(ouroboros_fonts ROOT ${_ob_font_cfg} SOURCES ouroboros_ui.fontbake ouroboros_ui_slash.fontbake)
# 마크업 하나를 테마마다 style 자리만 바꿔 문서 둘로(빌드 폴더)
foreach(_theme light dark)
    set(OUROBOROS_STYLE tool/style_${_theme})
    configure_file(${_ob_dir}/ui/main.xml.in ${_ob_font_cfg}/main_${_theme}.xml @ONLY)
endforeach()
yr_add_pack(ouroboros_ui OUTPUT ouroboros_ui.yrpack EMBED
    ROOT ${_ob_dir}/ui DEPENDS ouroboros_fonts
    ENTRIES
        "tool none FONT tool/font ${ouroboros_fonts_INCLUDE_DIR}/ouroboros_ui.yrfont"
        "tool none FONT tool/font_slash ${ouroboros_fonts_INCLUDE_DIR}/ouroboros_ui_slash.yrfont"
        "tool none UI_DOCUMENT tool/main_light ${_ob_font_cfg}/main_light.xml"
        "tool none UI_DOCUMENT tool/main_dark ${_ob_font_cfg}/main_dark.xml"
        "tool none UI_STYLE tool/style_light style_light.xml"
        "tool none UI_STYLE tool/style_dark style_dark.xml"
        "tool none PIPELINE_DESC tool/lit ${CMAKE_CURRENT_LIST_DIR}/../../src/scene/lit.yrpipe"
)

# 툴 셰이더(spec-17 T3 — 뷰포트의 ID·선·격자·윤곽). 엔진 src/shaders 에 섞지 않고 여기서 굽습니다. 툴은 Windows 만이라 ESSL 은 굽지 않음.
yr_add_shaders(ouroboros_shaders NO_ESSL
    ROOT    ${_ob_dir}/shaders
    INCLUDE ${_ob_dir}/../../src/shaders/include
    SOURCES tool_id.vert tool_id.frag tool_mask.frag tool_line.vert tool_line.frag tool_grid.vert tool_grid.frag tool_outline.vert tool_outline.frag
)

# 이름이 빈 글자면 게임 없는 툴(ouroboros_<백엔드>).
function(yr_add_ouroboros name)
    cmake_parse_arguments(ARG "" "PROJECT" "SOURCES" ${ARGN})
    # 굽는 스크립트(spec-37, cmake/YrScripting.cmake) — 프로젝트 파일 "units" 가 없으면 빈 registerHardParts
    if(NOT ARG_PROJECT)
        set(ARG_PROJECT "${YERM_PROJECT_FILE}")
    endif()
    if(name STREQUAL "")
        set(prefix ouroboros)
    else()
        set(prefix ouroboros_${name})
    endif()
    _yr_hard_scripts(${prefix} yrs_sources yrs_includes yrs_target PROJECT "${ARG_PROJECT}")
    foreach(b vulkan d3d11 d3d12)
        if(NOT TARGET yr_gfx_${b})
            continue()
        endif()
        set(app ${prefix}_${b})
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_ob_sources} ${_ob_headers} ${ARG_SOURCES} ${yrs_sources})
        if(yrs_target)
            add_dependencies(${app} ${yrs_target})
        endif()
        get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
        target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
        # 엔진 리포 자리(내보내기 판이 구성하는 곳 — T8 P2)와 이 구성이 찾은 팩 도구(내보내기 팩 단계 — <엔진>/build/tools 에 없을 때, 앱 요청 E22).
        # 해석 단위 핫 리로드는 툴이면 Release 도(spec-51 「JR 남은 것」 2 — 편집기가 .yrs 바뀜을 다시 실음)
        target_compile_definitions(${app} PRIVATE YR_TOOL "YR_ENGINE_SOURCE_ROOT=\"${YERM_ROOT}\"" "YR_PACK_TOOL_PATH=\"${YR_PACK_TOOL}\"" YR_SCRIPT_RELOAD=1)
        target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
        # 게임 소스는 엔진 헤더를 src 기준으로 넣음(#include "core/yr_stage.h" — 동적 꼴의 yr_add_game_dll 과 같은 길)
        target_include_directories(${app} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${yrs_includes})
        set_target_properties(${app} PROPERTIES FOLDER "tool")
        yr_target_shaders(${app} yr_test_shaders ${b})
        yr_target_shaders(${app} yr_scene_shaders ${b})
        yr_target_shaders(${app} yr_sprite_shaders ${b})
        yr_target_shaders(${app} yr_ui_shaders ${b})
        yr_target_shaders(${app} ouroboros_shaders ${b})
        yr_target_pack(${app} ouroboros_ui)
        if(NOT YERM_TOOL_CONSOLE)
            set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE ON)
            if(MSVC)
                target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup)
            endif()
        endif()
    endforeach()
endfunction()

if(YR_ENGINE_DYNAMIC)
    # 동적 꼴(spec-17 T5): 게임 없는 툴 exe 하나(백엔드마다)가 게임 DLL 을 올리고, 호스트 exe 가 게임을 띄웁니다. 둘 다 엔진 DLL 을 씁니다.
    # 앱 들머리(yr_app_main.cpp)와 main(yr_entry_pc.cpp)은 exe 마다 들어갑니다(엔진 DLL 에서 뺀 둘).
    set(_ob_main ${YR_ENTRY_SOURCES})
    list(FILTER _ob_main INCLUDE REGEX "/yr_entry_pc\\.cpp$")
    list(APPEND _ob_main ${CMAKE_CURRENT_SOURCE_DIR}/core/yr_app_main.cpp)
    yr_read_sources(_host_sources ../tool/ouroboros/host)
    file(GLOB _host_headers CONFIGURE_DEPENDS ${_ob_dir}/host/*.h)
    source_group(TREE ${_ob_dir} PREFIX ouroboros FILES ${_host_sources} ${_host_headers} ${_ob_dir}/yr_tool_game.cpp)
    if(MSVC)
        set_property(SOURCE ${_host_sources} ${_ob_dir}/yr_tool_game.cpp APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    endif()
    foreach(b vulkan d3d11 d3d12)
        if(NOT TARGET yr_gfx_${b})
            continue()
        endif()
        set(app ouroboros_${b})
        add_executable(${app} ${_ob_main} ${_ob_sources} ${_ob_headers})
        target_link_libraries(${app} PRIVATE yerm_engine_${b})
        # 해석 단위 핫 리로드는 툴이면 Release 도(spec-51 「JR 남은 것」 2) — 짓는 쪽(엔진 DLL)과 부르는 쪽(툴) 모두
        target_compile_definitions(${app} PRIVATE YR_TOOL "YR_ENGINE_SOURCE_ROOT=\"${YERM_ROOT}\"" "YR_PACK_TOOL_PATH=\"${YR_PACK_TOOL}\"" YR_SCRIPT_RELOAD=1)
        target_compile_definitions(yerm_engine_${b} PRIVATE YR_SCRIPT_RELOAD=1)
        target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
        set_target_properties(${app} PROPERTIES FOLDER "tool")
        yr_target_shaders(${app} yr_scene_shaders ${b})
        yr_target_shaders(${app} ouroboros_shaders ${b})
        yr_target_pack(${app} ouroboros_ui)
        set(host yerm_host_${b})
        add_executable(${host} ${_ob_main} ${_host_sources} ${_host_headers})
        target_link_libraries(${host} PRIVATE yerm_engine_${b})
        target_compile_definitions(${host} PRIVATE YR_HOST)
        set_target_properties(${host} PROPERTIES FOLDER "tool")
        yr_target_pack(${host} ouroboros_ui)   # tool/lit 기술(장의 LitMaterial)
        target_include_directories(${host} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)   # --capture 의 PNG(T8)
        if(NOT YERM_TOOL_CONSOLE)
            set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE ON)
            if(MSVC)
                target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup)
            endif()
        endif()
        if(NOT YERM_USE_CONSOLE)
            set_target_properties(${host} PROPERTIES WIN32_EXECUTABLE ON)
            if(MSVC)
                target_link_options(${host} PRIVATE /ENTRY:mainCRTStartup)
            endif()
        endif()
    endforeach()
    # 게임 쪽 CMake(프로젝트 code/ 의 CMakeLists.txt)가 include 하는 파일. 엔진 DLL 의 가져오기 라이브러리·정의·헤더 경로를 담아 툴 exe
    # 옆에 둡니다(툴이 빌드 때 -DYERM_ENGINE_DIR=<자기 폴더> 를 넘김 — spec-17 T5 P5). yr_add_game_dll 은 cmake/YrGameDll.cmake.
    set(_ge_targets "")
    foreach(b ${YR_BACKENDS})
        string(APPEND _ge_targets
            "if(NOT TARGET yerm::engine_${b})\n"
            "    add_library(yerm::engine_${b} SHARED IMPORTED)\n"
            "    set_target_properties(yerm::engine_${b} PROPERTIES\n"
            "        IMPORTED_LOCATION \"$<TARGET_FILE:yerm_engine_${b}>\"\n"
            "        IMPORTED_IMPLIB \"$<TARGET_LINKER_FILE:yerm_engine_${b}>\"\n"
            "        INTERFACE_COMPILE_DEFINITIONS \"$<TARGET_PROPERTY:yerm_engine_${b},INTERFACE_COMPILE_DEFINITIONS>\"\n"
            "        INTERFACE_COMPILE_OPTIONS \"$<TARGET_PROPERTY:yerm_engine_${b},INTERFACE_COMPILE_OPTIONS>\"\n"
            "        INTERFACE_INCLUDE_DIRECTORIES \"$<TARGET_PROPERTY:yerm_engine_${b},INTERFACE_INCLUDE_DIRECTORIES>\")\n"
            "endif()\n")
    endforeach()
    file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/bin/$<CONFIG>/yerm_engine.cmake CONTENT
"# 엔진 DLL(동적 꼴, spec-17 T5)을 쓰는 게임 쪽 CMake 가 include 합니다. 엔진 빌드가 지은 파일입니다 - 손으로 고치지 마십시오.
#   include(\"\${YERM_ENGINE_DIR}/yerm_engine.cmake\")
#   yr_add_game_dll(<이름> SOURCES <게임 소스...>)   -> <이름>_<백엔드>.dll (백엔드마다, YERM_BACKENDS 로 줄일 수 있음)
set(YERM_ROOT \"${YERM_ROOT}\")
set(YERM_ENGINE_CONFIG \"$<CONFIG>\")
set(YERM_ENGINE_BACKENDS \"${YR_BACKENDS}\")
# 굽는 스크립트 생성기(spec-37): 엔진 구성이 YrTools 로 찾은 판을 그대로(게임 DLL 구성은 YrTools 를 거치지 않음 — 서브모듈 앱도 같은 판).
# 엔진 헤더와 맞는 판이어야 하므로 덮어씀(FORCE).
set(YR_SCRIPTING_TOOL \"${YR_SCRIPTING_TOOL}\" CACHE FILEPATH \"굽는 스크립트 생성기(엔진 빌드가 정함)\" FORCE)
${_ge_targets}include(\"${YERM_ROOT}/cmake/YrGameDll.cmake\")
")
else()
    yr_add_ouroboros("" SOURCES ${_ob_dir}/yr_tool_nogame.cpp)
    # 견본 게임(spec-17 T2 시험): 사용자 부품 셋(Spin·Follow·Bob)을 등록하는 툴 exe
    yr_add_ouroboros(sample SOURCES ${_ob_dir}/../../tests/tool/sample_game/code/sample_parts.cpp
        PROJECT ${_ob_dir}/../../tests/tool/sample_game/project.yrproject)   # 굽는 스크립트는 그 "units"
endif()
