# ------------------------------------------------------------------ 선 비틀기 앱 (SI-H4)
# 원본 A·B 를 열고 그 위에 짝 획을 그려, 사이 그림(t)을 LineFill(선 입력 조화 채우기) + LineWarpBlend(두 원본 비틀어 섞기)로 보는 손 앱
# yerm_linewarp_<b>. YR_LINEWARP 는 yr_app_main.cpp(·yr_entry_mobile.cpp)의 진입 걸이만 켭니다. PC·웹은 늘 만들고, android 는 gradle 속성
# -Pyrlinewarp 가 넘기는 YERM_LINEWARP_APP 일 때만(벡터 트레이스 앱과 같은 꼴).
# 동적 꼴(YERM_ENGINE_DLL)에서는 만들지 않습니다(엔진을 정적으로 품는 앱이라).
option(YERM_LINEWARP_APP "android: 선 비틀기 앱 yerm_linewarp_<b> 를 만듭니다(gradle -Pyrlinewarp)." OFF)
if(YR_ENGINE_DYNAMIC OR (YR_PLATFORM STREQUAL "android" AND NOT YERM_LINEWARP_APP))
    return()
endif()

set(_lw_dir ${CMAKE_CURRENT_LIST_DIR})
yr_read_sources(_lw_sources ../samples/linewarp)
file(GLOB _lw_headers CONFIGURE_DEPENDS ${_lw_dir}/*.h)
# 커널 편집의 VT 윤곽 고르기(spec-47a WK3): 따기 핵심(tools/yr_vectrace/core — 벡터 트레이스 앱과 같은 파일).
set(_lw_vt_core ${_lw_dir}/../../tools/yr_vectrace/core)
list(APPEND _lw_sources ${_lw_vt_core}/yr_vectrace.cpp)
list(APPEND _lw_headers ${_lw_vt_core}/yr_vectrace.h)
source_group(TREE ${_lw_dir} PREFIX linewarp FILES ${_lw_dir}/lw_app.cpp ${_lw_dir}/lw_app.h)
if(MSVC)
    set_property(SOURCE ${_lw_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()

# UI 글꼴: 벡터 트레이스 앱과 같은 Noto Sans KR(VECTRACE_UI_FONT_FILE)을 비트맵 꼴로(UI 가 쓰는 음절만 — fonts/ui.fontbake.in 의 chars 줄).
set(_lw_font_cfg ${CMAKE_BINARY_DIR}/linewarp_fontcfg)
set(LINEWARP_UI_FONT_FILE "${VECTRACE_UI_FONT_FILE}")
if(NOT LINEWARP_UI_FONT_FILE)
    set(LINEWARP_UI_FONT_FILE "${CMAKE_SOURCE_DIR}/externals/fonts/notosanskr/NotoSansKR-Regular.otf")
endif()
configure_file(${_lw_dir}/fonts/ui.fontbake.in ${_lw_font_cfg}/lw_ui.fontbake @ONLY)
yr_add_fonts(linewarp_fonts ROOT ${_lw_font_cfg} SOURCES lw_ui.fontbake)

# 팩 하나(EMBED): 글꼴·UI 문서·스타일.
yr_add_pack(linewarp OUTPUT linewarp.yrpack EMBED
    ROOT ${_lw_dir} DEPENDS linewarp_fonts
    ENTRIES
        "lw zstd FONT lw/font ${linewarp_fonts_INCLUDE_DIR}/lw_ui.yrfont"
        "lw none UI_DOCUMENT lw/ui/main ui/main.xml"
        "lw none UI_STYLE lw/style ui/style.xml"
)

foreach(b ${YR_BACKENDS})
    set(app yerm_linewarp_${b})
    if(YR_PLATFORM STREQUAL "android")
        add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_lw_sources} ${_lw_headers})
        # yr_add_backend 와 같은 까닭(GameActivity JNI 진입점을 끌어옴)
        target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
    else()
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_lw_sources} ${_lw_headers})
    endif()
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    if(_app_link_options)
        target_link_options(${app} PRIVATE ${_app_link_options})
    endif()
    target_compile_definitions(${app} PRIVATE YR_LINEWARP)
    target_include_directories(${app} PRIVATE ${_lw_dir}/../../externals/stb ${_lw_vt_core} ${_lw_dir}/../../src/core)
    set_target_properties(${app} PROPERTIES FOLDER "samples")
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
    yr_target_pack(${app} linewarp)
    if(YR_PLATFORM STREQUAL "web")
        yr_web_app(${app})
    elseif(NOT YR_PLATFORM STREQUAL "android")
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${YR_ASSET_DIR} $<TARGET_FILE_DIR:${app}>/assets
            VERBATIM)
    endif()
endforeach()
