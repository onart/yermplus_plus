# ------------------------------------------------------------------ 라이팅 실험장 (spec-27, 장부 LL)
# 손으로 돌아다니며 라이팅 길·정밀도 손잡이를 바꿔 보는 앱 yerm_lightlab_<b>. 엔진 소스 + samples/lightlab. YR_LIGHTLAB 은
# yr_app_main.cpp(·yr_entry_mobile.cpp)의 진입 걸이만 켭니다. 조절 UI 가 Debug Parameter 라 구성과 상관없이 YR_DEBUG_PARAM=1 로 짓습니다
# (YERM_DEBUG_PARAM=OFF 면 만들지 않음). PC·웹은 늘 만들고, android 는 gradle 속성 -Pyrlightlab 이 넘기는 YERM_LIGHTLAB_APP 일 때만.
# 동적 꼴(YERM_ENGINE_DLL)에서는 만들지 않습니다(엔진을 정적으로 품는 앱이라).
option(YERM_LIGHTLAB_APP "android: 라이팅 실험장 yerm_lightlab_<b> 를 만듭니다(gradle -Pyrlightlab)." OFF)
if(YR_ENGINE_DYNAMIC OR (YR_PLATFORM STREQUAL "android" AND NOT YERM_LIGHTLAB_APP))
    return()
endif()
if(YERM_DEBUG_PARAM STREQUAL "OFF")
    message(STATUS "lightlab: YERM_DEBUG_PARAM=OFF 라 만들지 않습니다(조절 UI 가 Debug Parameter).")
    return()
endif()

set(_lab_dir ${CMAKE_CURRENT_LIST_DIR})
yr_read_sources(_lab_sources ../samples/lightlab)
file(GLOB _lab_headers CONFIGURE_DEPENDS ${_lab_dir}/*.h)
source_group(TREE ${_lab_dir} PREFIX lightlab FILES ${_lab_sources} ${_lab_headers})
if(MSVC)
    set_property(SOURCE ${_lab_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()

# UI 글꼴: ASCII·한글 비트맵 14. 구운 .yrfont 는 플랫폼과 무관해 교차 빌드도 호스트에서 구운 같은 파일을 씁니다.
set(LIGHTLAB_UI_FONT "C:/Windows/Fonts/malgun.ttf" CACHE FILEPATH "실험장 UI 글꼴(TTF·OTF·TTC, ASCII·한글 굽기). 빌드 때 tools/yr_fontbake 로 굽습니다.")
set(_lab_font_cfg ${CMAKE_BINARY_DIR}/lightlab_fontcfg)
configure_file(${_lab_dir}/fonts/ui.fontbake.in ${_lab_font_cfg}/lab_ui.fontbake @ONLY)
yr_add_fonts(lightlab_fonts ROOT ${_lab_font_cfg} SOURCES lab_ui.fontbake)

# 시험 메시 모델(축 3 — glTF 표본 하나, tests/gpu/models). 머티리얼 칸은 .yrmat → 앱 로더가 엔진 Lit 변환기로 넘김.
yr_add_gltf(lightlab_model INPUT ${_lab_dir}/../../tests/gpu/models/mesh_sample.gltf PATH lab/model BUNDLE lab)

# 실험장 셰이더(spec-27 축 7 — 중간 버퍼 보기). 엔진 src/shaders 에 섞지 않고 여기서 굽습니다. 마스크 보기는 저장 버퍼라 그것이 없는 백엔드는 빠집니다.
yr_add_shaders(lightlab_shaders
    ROOT    ${_lab_dir}/shaders
    INCLUDE ${_lab_dir}/../../src/shaders/include ${_lab_dir}/../../src/shaders/scene ${_lab_dir}/shaders
    SOURCES lab_show.vert lab_show.frag lab_show_pyramid.frag lab_show_pyramid_atlas.frag lab_show_mask.frag
)

# 팩 하나(EMBED — android 는 파일 팩이 APK 에 없음): 장·머티리얼 글·모델·글꼴·UI 문서·스타일·Lit 기술.
yr_add_pack(lightlab OUTPUT lightlab.yrpack EMBED
    ROOT ${_lab_dir} DEPENDS lightlab_fonts lightlab_model
    ENTRIES
        "lab none STAGE lab/lab.yrstage stages/lab.yrstage"
        "lab none MATERIAL lab/mats/floor stages/mats/floor.txt"
        "lab none MATERIAL lab/mats/wall stages/mats/wall.txt"
        "lab none MATERIAL lab/mats/gold stages/mats/gold.txt"
        "lab none MATERIAL lab/mats/steel stages/mats/steel.txt"
        "lab none MATERIAL lab/mats/gloss stages/mats/gloss.txt"
        "lab none MATERIAL lab/mats/clay stages/mats/clay.txt"
        "lab none MATERIAL lab/mats/blue stages/mats/blue.txt"
        "lab none MATERIAL lab/mats/pebble stages/mats/pebble.txt"
        "lab none FONT lab/font ${lightlab_fonts_INCLUDE_DIR}/lab_ui.yrfont"
        "lab none UI_DOCUMENT lab/ui/main ui/main.xml"
        "lab none UI_STYLE lab/style ui/style.xml"
        "lab none PIPELINE_DESC lab/lit ${_lab_dir}/../../src/scene/lit.yrpipe"
        "include ${lightlab_model_LIST}"
)

foreach(b ${YR_BACKENDS})
    set(app yerm_lightlab_${b})
    if(YR_PLATFORM STREQUAL "android")
        add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_lab_sources} ${_lab_headers})
        # yr_add_backend 와 같은 까닭(GameActivity JNI 진입점을 끌어옴)
        target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
    else()
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_lab_sources} ${_lab_headers})
    endif()
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    if(_app_link_options)
        target_link_options(${app} PRIVATE ${_app_link_options})
    endif()
    target_compile_definitions(${app} PRIVATE YR_LIGHTLAB YR_DEBUG_PARAM=1)
    set_target_properties(${app} PROPERTIES FOLDER "samples")
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
    yr_target_shaders(${app} lightlab_shaders ${b})
    yr_target_pack(${app} lightlab)
    if(YR_PLATFORM STREQUAL "web")
        set_target_properties(${app} PROPERTIES SUFFIX ".html")
        file(GLOB_RECURSE _assets CONFIGURE_DEPENDS ${YR_ASSET_DIR}/*)
        set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${_assets})
    elseif(NOT YR_PLATFORM STREQUAL "android")
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${YR_ASSET_DIR} $<TARGET_FILE_DIR:${app}>/assets
            VERBATIM)
    endif()
endforeach()
