# ------------------------------------------------------------------ 플랫포머 견본 (spec-52 PH5)
# 타일맵 레벨 위를 달리고 뛰는 견본 yerm_platformer_<b>: 2D 물리(타일 충돌·한 방향 발판·내려가기·컨베이어·키네마틱 발판·상자)를 타일 그림과
# 디버그 그리기로 보여 줍니다(samples/platformer/pf_app.h). 녹화·재생(--record·--replay)으로 같은 입력이면 자세가 같은지 맞댑니다.
# YR_PLATFORMER 는 yr_app_main.cpp(·yr_entry_mobile.cpp)의 진입 걸이만 켭니다. 2D 물리(YERM_PHYSICS2D)가 켜졌을 때만 만들고, PC·웹은 늘,
# android 는 gradle 속성 -Pyrplatformer 가 넘기는 YERM_PLATFORMER_APP 일 때만. 동적 꼴(YERM_ENGINE_DLL)에서는 만들지 않습니다.
# 팩(platformer)은 platformer_pack.cmake 가 먼저 만듭니다.
option(YERM_PLATFORMER_APP "android: 플랫포머 견본 yerm_platformer_<b> 를 만듭니다(gradle -Pyrplatformer)." OFF)
if(NOT YERM_PHYSICS2D OR YR_ENGINE_DYNAMIC OR (YR_PLATFORM STREQUAL "android" AND NOT YERM_PLATFORMER_APP) OR NOT TARGET platformer)
    return()
endif()

set(_pf_dir ${CMAKE_CURRENT_LIST_DIR})
yr_read_sources(_pf_sources ../samples/platformer)
file(GLOB _pf_headers CONFIGURE_DEPENDS ${_pf_dir}/*.h)
source_group(TREE ${_pf_dir} PREFIX platformer FILES ${_pf_sources} ${_pf_headers})
if(MSVC)
    set_property(SOURCE ${_pf_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()

foreach(b ${YR_BACKENDS})
    set(app yerm_platformer_${b})
    if(YR_PLATFORM STREQUAL "android")
        add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_pf_sources} ${_pf_headers})
        # yr_add_backend 와 같은 까닭(GameActivity JNI 진입점을 끌어옴)
        target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
    else()
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_pf_sources} ${_pf_headers})
    endif()
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    if(_app_link_options)
        target_link_options(${app} PRIVATE ${_app_link_options})
    endif()
    target_compile_definitions(${app} PRIVATE YR_PLATFORMER)
    set_target_properties(${app} PROPERTIES FOLDER "samples")
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
    yr_target_pack(${app} platformer)
    if(YR_PLATFORM STREQUAL "web")
        yr_web_app(${app})
    elseif(NOT YR_PLATFORM STREQUAL "android")
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${YR_ASSET_DIR} $<TARGET_FILE_DIR:${app}>/assets
            VERBATIM)
    endif()
endforeach()
