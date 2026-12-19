# 바깥 앱(spec-50 SM). 앱 리포가 엔진을 서브모듈로 물고 자기 최상위 CMakeLists 에서 씁니다:
#
#   cmake_minimum_required(VERSION 3.21)
#   project(my_apps C CXX)
#   add_subdirectory(engine)                     # 엔진(서브모듈) — 시험·샘플·툴 대상은 끔(YERM_ENGINE_TARGETS 기본 OFF)
#   add_subdirectory(apps/hello)                 # 그 안에서 yr_add_app(hello SOURCES hello.cpp …)
#
#   yr_add_app(<이름> SOURCES <앱 소스…> [ASSETS <폴더>] [SHADERS <묶음…>] [PACKS <팩…>] [BACKENDS <백엔드…>])
#       백엔드마다 앱 <이름>_<백엔드>(PC·웹은 실행 파일, android 는 공유 라이브러리). 엔진 소스를 앱 타깃마다 함께 컴파일하는 것은
#       엔진 안의 앱들(샘플·GPU 시험 앱)과 같은 꼴입니다. 앱 소스는 들머리 셋 yr::app::windowOptions·start·exitCode 를 정의합니다
#       (src/core/yr_app_entry.h — yr_app_main.cpp 가 YR_APP 일 때 부름). 엔진 헤더는 <엔진>/src 기준(#include "core/yr_app.h").
#       ASSETS: 앱 자기 런타임 파일 폴더. 엔진 assets/ 와 함께 앱의 assets/ 로 갑니다(PC 는 실행 파일 옆으로 복사 — 같은 이름이면
#       앱 것이 이김, 웹은 --preload-file 로 /assets 에 함께 실음).
#       SHADERS: 앱이 yr_add_shaders 로 구운 묶음 이름. 백엔드마다 yr_target_shaders(앱, 묶음, 백엔드)로 붙임(Release 류는 그 백엔드
#       블롭만 — YERM_SHADER_STRIP). 빌트인 묶음(yr_scene_shaders 등)은 늘 붙으므로 적지 않습니다.
#       PACKS: 앱이 yr_add_pack 으로 구운 팩 이름. 백엔드마다 yr_target_pack(앱, 팩) — EMBED 면 링크, 아니면 PC 복사·웹 preload.
#       셋 다 앱 폴더 기준 경로로 굽고(ROOT 를 부른 쪽 기준으로 받음) 산출은 앱 리포 빌드 폴더에 둡니다(spec-50 SM3).
#       BACKENDS: 지을 백엔드(기본: 이 플랫폼에서 구성된 것 모두 — YR_BACKENDS).
#   동적 꼴(YERM_ENGINE_DLL)은 받지 않습니다 — 그 꼴은 저작도구가 게임 DLL 을 올리는 길(yr_add_game_dll)입니다.

function(yr_add_app name)
    cmake_parse_arguments(A "" "ASSETS" "SOURCES;SHADERS;PACKS;BACKENDS" ${ARGN})
    if(NOT A_SOURCES)
        message(FATAL_ERROR "yr_add_app(${name}): SOURCES 가 필요합니다.")
    endif()
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "yr_add_app(${name}): 알 수 없는 인자 ${A_UNPARSED_ARGUMENTS}")
    endif()
    if(YR_ENGINE_DYNAMIC)
        message(FATAL_ERROR "yr_add_app(${name}): 동적 꼴(YERM_ENGINE_DLL)은 받지 않습니다 — 정적 꼴로 구성하십시오.")
    endif()
    if(A_BACKENDS)
        set(backends ${A_BACKENDS})
    else()
        set(backends ${YR_BACKENDS})
    endif()
    foreach(b ${backends})
        if(NOT b IN_LIST YR_BACKENDS)
            message(FATAL_ERROR "yr_add_app(${name}): 백엔드 ${b} 가 이 구성에 없습니다(${YR_BACKENDS}).")
        endif()
    endforeach()
    foreach(t ${A_SHADERS} ${A_PACKS})
        if(NOT TARGET ${t})
            message(FATAL_ERROR "yr_add_app(${name}): SHADERS·PACKS 의 ${t} 가 없습니다 — yr_add_shaders·yr_add_pack 을 먼저 부르십시오.")
        endif()
    endforeach()
    if(A_ASSETS)
        get_filename_component(assets "${A_ASSETS}" ABSOLUTE)
        if(NOT IS_DIRECTORY "${assets}")
            message(FATAL_ERROR "yr_add_app(${name}): ASSETS 폴더가 없습니다: ${assets}")
        endif()
    endif()
    set(engine_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
    get_filename_component(engine_root "${engine_root}" ABSOLUTE)
    get_property(engine_sources GLOBAL PROPERTY YR_APP_SOURCES)
    get_property(engine_source_dir GLOBAL PROPERTY YR_APP_SOURCE_DIR)

    # 엔진 소스 속성(YR_INTERNAL 표식·SIMD 단계 플래그·다른 플랫폼 파일의 HEADER_FILE_ONLY)은 디렉터리 범위라, 이 앱 디렉터리에도
    # 같은 값을 붙입니다(src/CMakeLists.txt 가 붙인 것을 그대로 옮김 — 디렉터리마다 한 번).
    get_property(copied DIRECTORY PROPERTY YR_APP_SOURCE_PROPERTIES_COPIED)
    if(NOT copied AND NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL engine_source_dir)
        foreach(f ${engine_sources})
            foreach(p COMPILE_DEFINITIONS COMPILE_OPTIONS HEADER_FILE_ONLY)
                get_source_file_property(v "${f}" DIRECTORY "${engine_source_dir}" ${p})
                if(NOT v STREQUAL "NOTFOUND")
                    set_source_files_properties("${f}" DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTIES ${p} "${v}")
                endif()
            endforeach()
        endforeach()
        set_property(DIRECTORY PROPERTY YR_APP_SOURCE_PROPERTIES_COPIED ON)
    endif()
    source_group(TREE "${engine_root}/src" PREFIX engine FILES ${engine_sources})

    foreach(b ${backends})
        set(app ${name}_${b})
        if(YR_PLATFORM STREQUAL "android")
            add_library(${app} SHARED ${engine_sources} ${A_SOURCES})
        else()
            add_executable(${app} ${engine_sources} ${A_SOURCES})
        endif()
        get_property(app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
        get_property(app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
        target_link_libraries(${app} PRIVATE yr_gfx_${b} yr_app_platform ${app_link})
        if(app_link_options)
            target_link_options(${app} PRIVATE ${app_link_options})
        endif()
        target_compile_definitions(${app} PRIVATE YR_APP "YR_APP_ID=\"${name}\"")   # 앱 쓰기 폴더 이름(platform/yr_storage.h, spec-55 ST)
        target_include_directories(${app} PRIVATE "${engine_root}/src")
        set_target_properties(${app} PROPERTIES FOLDER "apps")
        yr_target_shaders(${app} yr_test_shaders ${b})
        yr_target_shaders(${app} yr_scene_shaders ${b})
        yr_target_shaders(${app} yr_sprite_shaders ${b})
        yr_target_shaders(${app} yr_ui_shaders ${b})
        foreach(s ${A_SHADERS})
            yr_target_shaders(${app} ${s} ${b})
        endforeach()
        foreach(p ${A_PACKS})
            yr_target_pack(${app} ${p})
        endforeach()

        # Windows 비콘솔 빌드: 서브시스템을 GUI 로 바꾸되 진입점은 main() 그대로(yr_add_backend 의 기본 앱과 같음)
        if(YR_PLATFORM STREQUAL "windows" AND NOT YERM_USE_CONSOLE)
            set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE ON)
            if(MSVC)
                target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup)
            endif()
        endif()

        if(YR_PLATFORM STREQUAL "web")
            yr_web_app(${app})
            if(A_ASSETS)
                file(GLOB_RECURSE app_assets CONFIGURE_DEPENDS "${assets}/*")
                set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${app_assets})
                target_link_options(${app} PRIVATE "SHELL:--preload-file ${assets}@/assets")
            endif()
        elseif(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
            add_custom_command(TARGET ${app} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory "${engine_root}/assets" $<TARGET_FILE_DIR:${app}>/assets
                VERBATIM)
            if(A_ASSETS)
                add_custom_command(TARGET ${app} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}" $<TARGET_FILE_DIR:${app}>/assets
                    VERBATIM)
            endif()
        elseif(YR_PLATFORM STREQUAL "android")
            # GameActivity 의 JNI 진입점을 끌어옴(yr_add_backend 의 기본 앱과 같은 까닭)
            target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
        endif()

        # Visual Studio: 처음 만든 앱을 최상위(앱 리포)의 시작 프로젝트로
        if(MSVC)
            get_property(startup DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT)
            if(NOT startup)
                set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ${app})
            endif()
        endif()
    endforeach()
endfunction()
