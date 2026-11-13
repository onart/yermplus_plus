# 저작도구 우로보로스(spec-17 T1). src/CMakeLists.txt 가 Windows 에서 include 합니다(엔진 소스의 소스 속성 — YR_INTERNAL·SIMD 플래그 —
# 은 디렉터리 범위라, 엔진 소스를 다시 컴파일하는 이 목표들은 그 디렉터리에서 만들어야 합니다).
#
#   ouroboros_vulkan · ouroboros_d3d11 · ouroboros_d3d12   엔진 소스 + 툴 소스, YR_TOOL(yr_app.cpp 의 진입 걸이)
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
)

foreach(b vulkan d3d11 d3d12)
    if(NOT TARGET yr_gfx_${b})
        continue()
    endif()
    set(app ouroboros_${b})
    add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_ob_sources} ${_ob_headers})
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    target_compile_definitions(${app} PRIVATE YR_TOOL)
    target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
    set_target_properties(${app} PROPERTIES FOLDER "tool")
    yr_target_shaders(${app} yr_test_shaders)
    yr_target_shaders(${app} yr_scene_shaders)
    yr_target_shaders(${app} yr_sprite_shaders)
    yr_target_shaders(${app} yr_ui_shaders)
    yr_target_pack(${app} ouroboros_ui)
    if(NOT YERM_USE_CONSOLE)
        set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE ON)
        if(MSVC)
            target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup)
        endif()
    endif()
endforeach()
