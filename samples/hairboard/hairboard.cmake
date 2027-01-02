# ------------------------------------------------------------------ 헤어 보드 (spec-33 H1, 장부 PV)
# 헤어(HairGroom·HairBatch)를 돌려 보며 뭉침·합침 매개를 바꿔 보는 손 앱 yerm_hairboard_<b>. 엔진 소스 + samples/hairboard.
# YR_HAIRBOARD 는 yr_app_main.cpp 의 진입 걸이만 켭니다. 조절 판이 Debug Parameter 라 YR_DEBUG_PARAM=1 로 짓습니다(YERM_DEBUG_PARAM=OFF 면 만들지 않음).
# 컴퓨트·저장 버퍼를 써서 gles·webgl 은 창만 뜨고 그림이 없습니다. PC·웹은 늘 만들고,
# android 는 gradle 속성 -Pyrhairboard 가 넘기는 YERM_HAIRBOARD_APP 일 때만. 동적 꼴(YERM_ENGINE_DLL)에서는 만들지 않습니다.
option(YERM_HAIRBOARD_APP "android: 헤어 보드 yerm_hairboard_<b> 를 만듭니다(gradle -Pyrhairboard)." OFF)
if(YR_ENGINE_DYNAMIC OR (YR_PLATFORM STREQUAL "android" AND NOT YERM_HAIRBOARD_APP))
    return()
endif()
if(YERM_DEBUG_PARAM STREQUAL "OFF")
    message(STATUS "hairboard: YERM_DEBUG_PARAM=OFF 라 만들지 않습니다(조절 판이 Debug Parameter).")
    return()
endif()

if(NOT YERM_HAIR)
    message(STATUS "hairboard: YERM_HAIR=OFF 라 만들지 않습니다(헤어 모듈의 견본).")
    return()
endif()
if(NOT YERM_GLTF_IMPORT)
    message(STATUS "hairboard: YERM_GLTF_IMPORT=OFF 라 만들지 않습니다(사람 모델을 엔진의 glTF 가져오기로 읽음).")
    return()
endif()

set(_hb_dir ${CMAKE_CURRENT_LIST_DIR})
yr_read_sources(_hb_sources ../samples/hairboard)
file(GLOB _hb_headers CONFIGURE_DEPENDS ${_hb_dir}/*.h)
source_group(TREE ${_hb_dir} PREFIX hairboard FILES ${_hb_sources} ${_hb_headers})
if(MSVC)
    set_property(SOURCE ${_hb_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()

# UI 글꼴: ASCII·한글 비트맵 14. 폰은 UI 배율 1.75 배(짧은 변 720 픽셀)에서 또렷하게 25 도.
set(HB_UI_FONT_SIZES "14")
if(YR_PLATFORM STREQUAL "android")
    set(HB_UI_FONT_SIZES "14 25")
endif()
set(HAIRBOARD_UI_FONT "C:/Windows/Fonts/malgun.ttf" CACHE FILEPATH "헤어 보드 UI 글꼴(TTF·OTF·TTC, ASCII·한글 굽기). 빌드 때 tools/yr_fontbake 로 굽습니다.")
set(_hb_font_cfg ${CMAKE_BINARY_DIR}/hairboard_fontcfg)
configure_file(${_hb_dir}/fonts/ui.fontbake.in ${_hb_font_cfg}/hb_ui.fontbake @ONLY)
yr_add_fonts(hairboard_fonts ROOT ${_hb_font_cfg} SOURCES hb_ui.fontbake)

# 사람 모델(hb_model.h)·2D 모자(hb_hat.h)·물들인 머리(hb_dye.h, 엔진의 헤어 틀을 include)의 셰이더.
yr_add_shaders(hairboard_shaders
    ROOT    ${_hb_dir}/shaders
    INCLUDE ${_hb_dir}/../../src/shaders/physvis ${_hb_dir}/../../src/shaders/include
    SOURCES hb_model.vert hb_model_skin.vert hb_model.frag hb_hat.vert hb_hat.frag hb_dye.frag hb_dye_side.frag hb_dye_clump.frag hb_dye_clump_side.frag hb_dye_band.frag
)

# 팩 하나(EMBED): 글꼴·UI 문서·UI 스타일·사람 모델.
yr_add_pack(hairboard OUTPUT hairboard.yrpack EMBED
    ROOT ${_hb_dir}
    DEPENDS hairboard_fonts
    ENTRIES
        "hb none FONT hb/font ${hairboard_fonts_INCLUDE_DIR}/hb_ui.yrfont"
        "hb none UI_DOCUMENT hb/ui/main ui/main.xml"
        "hb none UI_STYLE hb/style ui/style.xml"
        "hb none BLOB hb/model models/bald_base.glb"
)

foreach(b ${YR_BACKENDS})
    set(app yerm_hairboard_${b})
    if(YR_PLATFORM STREQUAL "android")
        add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_hb_sources} ${_hb_headers})
        # yr_add_backend 와 같은 까닭(GameActivity JNI 진입점을 끌어옴)
        target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
    else()
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_hb_sources} ${_hb_headers})
    endif()
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    if(_app_link_options)
        target_link_options(${app} PRIVATE ${_app_link_options})
    endif()
    target_compile_definitions(${app} PRIVATE YR_HAIRBOARD YR_DEBUG_PARAM=1
        "YR_APP_ID=\"yerm_hairboard\"")   # 백엔드가 달라도 같은 스타일 폴더
    target_include_directories(${app} PRIVATE ${_hb_dir}/../../externals/stb)
    set_target_properties(${app} PROPERTIES FOLDER "samples")
    # 엔진 소스 전체(YR_CORE_SOURCES)가 들어가므로 엔진 셰이더 묶음은 모두
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
    yr_target_shaders(${app} hairboard_shaders ${b})
    yr_target_pack(${app} hairboard)
    if(YR_PLATFORM STREQUAL "web")
        yr_web_app(${app})
    else()
        yr_target_assets(${app})
    endif()
endforeach()
