# ------------------------------------------------------------------ 벡터 트레이스 앱 (spec-43 VT2)
# 비트맵을 열어 따 낸 윤곽을 미리 보고 매끄러움·세부 값을 바꿔 다시 따고 SVG·PNG 로 저장하는 앱 yerm_vectrace_<b>.
# 엔진 소스 + samples/vectrace + 따기 핵심(tools/yr_vectrace/core — CLI 와 같은 파일). YR_VECTRACE 는 yr_app_main.cpp(·yr_entry_mobile.cpp)의
# 진입 걸이만 켭니다. PC·웹은 늘 만들고, android 는 gradle 속성 -Pyrvectrace 가 넘기는 YERM_VECTRACE_APP 일 때만.
# 동적 꼴(YERM_ENGINE_DLL)에서는 만들지 않습니다(엔진을 정적으로 품는 앱이라).
option(YERM_VECTRACE_APP "android: 벡터 트레이스 앱 yerm_vectrace_<b> 를 만듭니다(gradle -Pyrvectrace)." OFF)
if(YR_ENGINE_DYNAMIC OR (YR_PLATFORM STREQUAL "android" AND NOT YERM_VECTRACE_APP))
    return()
endif()

set(_vt_dir ${CMAKE_CURRENT_LIST_DIR})
set(_vt_core ${_vt_dir}/../../tools/yr_vectrace/core)
yr_read_sources(_vt_sources ../samples/vectrace)
file(GLOB _vt_headers CONFIGURE_DEPENDS ${_vt_dir}/*.h)
list(APPEND _vt_sources ${_vt_core}/yr_vectrace.cpp)
list(APPEND _vt_headers ${_vt_core}/yr_vectrace.h)
source_group(TREE ${_vt_dir} PREFIX vectrace FILES ${_vt_dir}/vt_app.cpp ${_vt_dir}/vt_app.h)
if(MSVC)
    set_property(SOURCE ${_vt_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()

# UI 글꼴. 글꼴 파일은 저장소의 Noto Sans KR Regular(OFL — 앱에 실려 나가므로 재배포 가능한 글꼴만, 사용자 2026-12-06).
# 굽기 꼴은 여섯 — bitmap(UI 가 쓰는 글자만 비트맵 8 크기, 1.4 MB 안팎) / sdf16·sdf24·sdf32(한글 전체 SDF, R8) / sdf24-uastc·sdf32-uastc
# (같은 것을 UASTC 로 — 기기에서 BC4·ASTC·EAC). 앱 팩에는 VECTRACE_UI_FONT_BAKE 하나만 담고, 여섯을 나란히 견줄 때는
# vectrace_font_variants 타겟(ALL 아님)을 지음 → <빌드>/vectrace_font_variants/. 구운 .yrfont 는 플랫폼과 무관해 교차 빌드도 호스트에서 구운 같은 파일.
set(VECTRACE_UI_FONT_FILE "${YERM_ROOT}/externals/fonts/notosanskr/NotoSansKR-Regular.otf" CACHE FILEPATH "벡터 트레이스 앱 UI 글꼴(TTF·OTF·TTC). 빌드 때 tools/yr_fontbake 로 굽습니다.")
set(_vt_font_bakes bitmap sdf16 sdf24 sdf32 sdf24-uastc sdf32-uastc)
set(VECTRACE_UI_FONT_BAKE "bitmap" CACHE STRING "벡터 트레이스 앱 팩에 담는 UI 글꼴 굽기: bitmap | sdf16 | sdf24 | sdf32 | sdf24-uastc | sdf32-uastc")
set_property(CACHE VECTRACE_UI_FONT_BAKE PROPERTY STRINGS ${_vt_font_bakes})
if(NOT VECTRACE_UI_FONT_BAKE IN_LIST _vt_font_bakes)
    message(FATAL_ERROR "VECTRACE_UI_FONT_BAKE=${VECTRACE_UI_FONT_BAKE}: ${_vt_font_bakes} 중 하나여야 합니다.")
endif()
set(_vt_font_cfg ${CMAKE_BINARY_DIR}/vectrace_fontcfg)
set(_vt_font_cfgs "")
foreach(k ${_vt_font_bakes})
    string(MAKE_C_IDENTIFIER "vt_ui_${k}" _stem)
    if(k STREQUAL "bitmap")
        configure_file(${_vt_dir}/fonts/ui.fontbake.in ${_vt_font_cfg}/${_stem}.fontbake @ONLY)
    else()
        string(REGEX MATCH "[0-9]+" VT_SDF_SIZE "${k}")
        if(k MATCHES "uastc")
            set(VT_SDF_ENCODE uastc)
        else()
            set(VT_SDF_ENCODE raw)
        endif()
        configure_file(${_vt_dir}/fonts/ui_sdf.fontbake.in ${_vt_font_cfg}/${_stem}.fontbake @ONLY)
    endif()
    list(APPEND _vt_font_cfgs ${_stem}.fontbake)
endforeach()
string(MAKE_C_IDENTIFIER "vt_ui_${VECTRACE_UI_FONT_BAKE}" _vt_font_stem)
yr_add_fonts(vectrace_fonts ROOT ${_vt_font_cfg} SOURCES ${_vt_font_stem}.fontbake)
yr_add_fonts(vectrace_font_variants ROOT ${_vt_font_cfg} SOURCES ${_vt_font_cfgs})
# UI 문서의 font-mode 는 굽기 꼴을 따름.
if(VECTRACE_UI_FONT_BAKE STREQUAL "bitmap")
    set(VT_FONT_MODE bitmap)
else()
    set(VT_FONT_MODE sdf)
endif()
# 라이선스 고지(웹만 — 사용자 2026-12-06: 앱 버튼 → 새 탭에 글로). 웹 바이너리에 실제로 실리는 것만 모읍니다: 엔진·런타임에 연결되는
# externals(stb·miniaudio·basisu 트랜스코더·zstd 풀기·lz4)·UI 글꼴·emscripten 런타임(emscripten·libc++·libc++abi·compiler-rt·musl).
# 항목은 "제목|파일". 설정 때 이어 붙여 <빌드>/vectrace_fontcfg/vectrace_licenses.txt 로 쓰고(내용이 같으면 건드리지 않음),
# 팩의 vt/licenses(BLOB)로 담습니다. PC·android 는 버튼을 숨기고 팩에도 넣지 않습니다.
set(VT_LICENSES_VISIBLE false)
set(_vt_license_entry "")
if(YR_PLATFORM STREQUAL "web")
    set(VT_LICENSES_VISIBLE true)
    set(VECTRACE_LICENSE_FILES
        "yermplus_plus (Apache-2.0)|${YERM_ROOT}/LICENSE"
        "Noto Sans KR (SIL OFL 1.1)|${YERM_ROOT}/externals/fonts/notosanskr/LICENSE"
        "stb (MIT / Public Domain)|${YERM_ROOT}/externals/stb/LICENSE"
        "miniaudio (MIT-0 / Public Domain)|${YERM_ROOT}/externals/miniaudio/LICENSE"
        "Basis Universal transcoder (Apache-2.0) — NOTICE|${YERM_ROOT}/externals/basisu/NOTICE"
        "Basis Universal transcoder (Apache-2.0) — LICENSE|${YERM_ROOT}/externals/basisu/LICENSE"
        "Zstandard (BSD)|${YERM_ROOT}/externals/zstd/LICENSE"
        "LZ4 (BSD-2-Clause)|${YERM_ROOT}/externals/lz4/LICENSE"
        "Emscripten (MIT / UIUC)|${EMSCRIPTEN_ROOT_PATH}/LICENSE"
        "libc++ (Apache-2.0 WITH LLVM-exception)|${EMSCRIPTEN_ROOT_PATH}/system/lib/libcxx/LICENSE.TXT"
        "libc++abi (Apache-2.0 WITH LLVM-exception)|${EMSCRIPTEN_ROOT_PATH}/system/lib/libcxxabi/LICENSE.TXT"
        "compiler-rt (Apache-2.0 WITH LLVM-exception)|${EMSCRIPTEN_ROOT_PATH}/system/lib/compiler-rt/LICENSE.TXT"
        "musl libc (MIT)|${EMSCRIPTEN_ROOT_PATH}/system/lib/libc/musl/COPYRIGHT")
    if(NOT YERM_AUDIO)
        list(FILTER VECTRACE_LICENSE_FILES EXCLUDE REGEX "^miniaudio")
    endif()
    if(NOT YERM_TEXTURE_TRANSCODE)
        list(FILTER VECTRACE_LICENSE_FILES EXCLUDE REGEX "^Basis Universal")   # basisu 가 링크되지 않음(spec-61 Z)
    endif()
    set(_vt_licenses "벡터 트레이스 — 함께 실린 소프트웨어·글꼴의 라이선스 고지
")
    foreach(e ${VECTRACE_LICENSE_FILES})
        string(FIND "${e}" "|" _bar)
        string(SUBSTRING "${e}" 0 ${_bar} _title)
        math(EXPR _bar "${_bar} + 1")
        string(SUBSTRING "${e}" ${_bar} -1 _file)
        if(NOT EXISTS "${_file}")
            message(FATAL_ERROR "vectrace 라이선스 고지 파일이 없습니다: ${_file}")
        endif()
        file(READ "${_file}" _body)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_file}")
        string(APPEND _vt_licenses "
================================================================
${_title}
================================================================

${_body}
")
    endforeach()
    # 고지 글에 @이름@ 꼴이 있어도 바꾸지 않게 그대로 쓴 뒤 COPYONLY 로(같으면 시각을 건드리지 않음).
    file(WRITE ${_vt_font_cfg}/vectrace_licenses.txt.tmp "${_vt_licenses}")
    configure_file(${_vt_font_cfg}/vectrace_licenses.txt.tmp ${_vt_font_cfg}/vectrace_licenses.txt COPYONLY)
    set(_vt_license_entry "vt zstd BLOB vt/licenses ${_vt_font_cfg}/vectrace_licenses.txt")
endif()
configure_file(${_vt_dir}/ui/main.xml.in ${_vt_font_cfg}/main.xml @ONLY)

# 팩 하나(EMBED — android 는 파일 팩이 APK 에 없음): 글꼴·UI 문서·스타일.
yr_add_pack(vectrace OUTPUT vectrace.yrpack EMBED
    ROOT ${_vt_dir} DEPENDS vectrace_fonts
    ENTRIES
        "vt zstd FONT vt/font ${vectrace_fonts_INCLUDE_DIR}/${_vt_font_stem}.yrfont"
        "vt none UI_DOCUMENT vt/ui/main ${_vt_font_cfg}/main.xml"
        "vt none UI_STYLE vt/style ui/style.xml"
        ${_vt_license_entry}
)

foreach(b ${YR_BACKENDS})
    set(app yerm_vectrace_${b})
    if(YR_PLATFORM STREQUAL "android")
        add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_vt_sources} ${_vt_headers})
        # yr_add_backend 와 같은 까닭(GameActivity JNI 진입점을 끌어옴)
        target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
    else()
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_vt_sources} ${_vt_headers})
    endif()
    get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
    get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
    target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
    if(_app_link_options)
        target_link_options(${app} PRIVATE ${_app_link_options})
    endif()
    target_compile_definitions(${app} PRIVATE YR_VECTRACE)
    # 핵심 헤더는 엔진 core 헤더를 이름만으로 include(CLI 와 같은 꼴)하므로 src/core 도.
    target_include_directories(${app} PRIVATE ${_vt_core} ${_vt_dir}/../../src/core ${_vt_dir}/../../externals/stb)
    set_target_properties(${app} PROPERTIES FOLDER "samples")
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
    yr_target_pack(${app} vectrace)
    if(YR_PLATFORM STREQUAL "web")
        yr_web_app(${app})
    elseif(NOT YR_PLATFORM STREQUAL "android")
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${YR_ASSET_DIR} $<TARGET_FILE_DIR:${app}>/assets
            VERBATIM)
    endif()
endforeach()
