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
    cmake_parse_arguments(ARG "" "" "SOURCES" ${ARGN})
    if(name STREQUAL "")
        set(prefix ouroboros)
    else()
        set(prefix ouroboros_${name})
    endif()
    foreach(b vulkan d3d11 d3d12)
        if(NOT TARGET yr_gfx_${b})
            continue()
        endif()
        set(app ${prefix}_${b})
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_ob_sources} ${_ob_headers} ${ARG_SOURCES})
        get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
        target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
        target_compile_definitions(${app} PRIVATE YR_TOOL)
        target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
        set_target_properties(${app} PROPERTIES FOLDER "tool")
        yr_target_shaders(${app} yr_test_shaders)
        yr_target_shaders(${app} yr_scene_shaders)
        yr_target_shaders(${app} yr_sprite_shaders)
        yr_target_shaders(${app} yr_ui_shaders)
        yr_target_shaders(${app} ouroboros_shaders)
        yr_target_pack(${app} ouroboros_ui)
        if(NOT YERM_USE_CONSOLE)
            set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE ON)
            if(MSVC)
                target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup)
            endif()
        endif()
    endforeach()
endfunction()

yr_add_ouroboros("" SOURCES ${_ob_dir}/yr_tool_nogame.cpp)
# 견본 게임(spec-17 T2 시험): 사용자 부품 셋(Spin·Follow·Bob)을 등록하는 툴 exe
yr_add_ouroboros(sample SOURCES ${_ob_dir}/../../tests/tool/sample_game/code/sample_parts.cpp)
