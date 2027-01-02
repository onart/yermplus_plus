# 백엔드마다 다시 컴파일되는 공통 소스. YR_USE_*에 분기하는 코드가 여기 들어가므로
# 백엔드별 정적 라이브러리로 묶지 않고 실행 파일에 직접 넣습니다.
# 컴파일할 파일은 core/sources.cmake 에 적습니다. 헤더는 자동으로 걷습니다.
yr_read_sources(_core_sources core)
yr_glob_headers(_core_headers core)

# 플랫폼 구현. 진입점과 GUI 루프가 함께 들어 있고, 어느 .cpp 를 컴파일할지는
# platform/sources.cmake 가 고릅니다. 헤더(yr_gui.h)는 하나입니다.
yr_read_sources(_plat_sources platform)
yr_glob_headers(_plat_headers platform)

# 오디오(YERM_AUDIO). 전 플랫폼 공통 구현 하나(miniaudio 가 플랫폼을 가림)입니다.
set(_audio_sources "")
set(_audio_headers "")
if(YERM_AUDIO)
    yr_read_sources(_audio_sources audio)
    yr_glob_headers(_audio_headers audio)
endif()

# 수학. SIMD 단계별 소스(<모듈>_<단계>.cpp)가 들어 있어 아래 yr_apply_simd_flags 를 받습니다.
yr_read_sources(_math_sources math)
yr_glob_headers(_math_headers math)

# 셰이더. 구운 컨테이너를 읽는 코드와 형식 헤더(도구와 함께 씀). 원본 굽기는 맨 아래 yr_add_shaders 입니다.
yr_read_sources(_shader_sources shaders)
yr_glob_headers(_shader_headers shaders)

# glTF 런타임 가져오기(spec-54 GL2, YERM_GLTF_IMPORT)의 기본 기술: src/scene/lit.yrpipe 를 구성 때 바이트 배열 소스로 심습니다
# (아래 source_group 뒤에 YR_CORE_SOURCES 로 넣음). 원본이 바뀌면 다시 구성하고, 내용이 같으면 파일을 다시 쓰지 않습니다(file CONFIGURE).
if(YERM_GLTF_IMPORT)
    set(_lit_pipe ${CMAKE_CURRENT_LIST_DIR}/scene/lit.yrpipe)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_lit_pipe})
    file(READ ${_lit_pipe} _lit_pipe_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _lit_pipe_hex "${_lit_pipe_hex}")
    set(YR_GLTF_LIT_YRPIPE_SOURCE ${CMAKE_CURRENT_BINARY_DIR}/gen/yr_gltf_lit_yrpipe.cpp)
    file(CONFIGURE OUTPUT ${YR_GLTF_LIT_YRPIPE_SOURCE} CONTENT
"// 빌드가 만든 파일(src/CMakeLists.txt): src/scene/lit.yrpipe 의 바이트 + 끝의 0. 고치지 마십시오.
#include <cstddef>
namespace yr { namespace detail {
    extern const unsigned char GLTF_LIT_YRPIPE[];
    extern const size_t GLTF_LIT_YRPIPE_SIZE;
    const unsigned char GLTF_LIT_YRPIPE[] = { @_lit_pipe_hex@ 0 };
    const size_t GLTF_LIT_YRPIPE_SIZE = sizeof(GLTF_LIT_YRPIPE) - 1;
} }
" @ONLY)
endif()

# 렌더 씬. 백엔드와 무관한 공통 구현입니다.
yr_read_sources(_scene_sources scene)
yr_glob_headers(_scene_headers scene)

# 글꼴. 구운 글꼴(.yrfont)을 읽고 basisu 로 아틀라스 페이지를 변환합니다. 형식 헤더는 굽는 도구와 함께 씁니다.
yr_read_sources(_font_sources font)
yr_glob_headers(_font_headers font)

# UI(spec-08a). 마크업·스타일·아틀라스 구획(XML 부분집합 텍스트)과 성분 트리·배치.
yr_read_sources(_ui_sources ui)
yr_glob_headers(_ui_headers ui)

# 목소리 합성(spec-67 VW, YERM_VOICE). 외부 라이브러리도 셰이더도 없습니다.
set(_voice_sources "")
set(_voice_headers "")
if(YERM_VOICE)
    yr_read_sources(_voice_sources voice)
    yr_glob_headers(_voice_headers voice)
endif()

# Physical Visuals(spec-33) — 헤어(YERM_HAIR). 셰이더는 아래 yr_scene_shaders 에 같이 넣습니다.
# 끈 판에서 무엇이 남는지는 physvis/sources.cmake 가 정합니다.
yr_read_sources(_physvis_sources physvis)
yr_glob_headers(_physvis_headers physvis)
set(_hair_shaders "")
if(YERM_HAIR)
    set(_hair_shaders physvis/hair_sim.comp physvis/hair_band.vert physvis/hair_band.frag physvis/hair_center.comp physvis/hair_strand.comp
        physvis/hair_clump.comp physvis/hair_strand.vert physvis/hair_strand.frag physvis/hair_head.vert physvis/hair_head.frag
        physvis/hair_scalp.frag physvis/hair_sim_hat.comp physvis/hair_sim_limit.comp physvis/hair_sim_push.comp physvis/hair_strand_limit.comp
        physvis/hair_strand_cover.comp physvis/hair_strand_side.frag physvis/hair_strand_toon.frag physvis/hair_strand_toon_side.frag
        physvis/hair_strand_debug.frag physvis/hair_strand_debug_side.frag physvis/hair_head_toon.frag physvis/hair_scalp_toon.frag
        physvis/hair_band_toon.frag physvis/hair_strand_shell.vert physvis/hair_strand_id.vert physvis/hair_band_shell.vert
        physvis/hair_band_id.vert physvis/hair_shell.frag physvis/hair_shell_side.frag physvis/hair_id.frag physvis/hair_lines.vert
        physvis/hair_lines.frag physvis/hair_limit.vert physvis/hair_limit.frag physvis/hair_draw.vert physvis/hair_draw_sim.frag
        physvis/hair_draw_tie.frag physvis/hair_draw_tail.frag physvis/hair_draw_build.vert physvis/hair_draw_split.frag
        physvis/hair_draw_center.frag physvis/hair_draw_strand.frag physvis/hair_draw_clump.frag physvis/hair_strand_tex.vert
        physvis/hair_strand_shell_tex.vert physvis/hair_strand_id_tex.vert physvis/hair_band_tex.vert physvis/hair_band_shell_tex.vert
        physvis/hair_band_id_tex.vert physvis/hair_head_tex.vert physvis/hair_draw_sim_hat.frag physvis/hair_draw_sim_limit.frag
        physvis/hair_draw_sim_judge.frag physvis/hair_draw_tail_hat.frag physvis/hair_draw_tail_limit.frag
        physvis/hair_draw_strand_limit.frag physvis/hair_draw_strand_cover.frag
        physvis/hair_draw_rest.frag physvis/hair_draw_rest_hat.frag physvis/hair_draw_rest_limit.frag
        physvis/hair_draw_strip.vert physvis/hair_draw_copy.frag
        physvis/hair_clump.vert physvis/hair_clump_tex.vert
        physvis/hair_clump_shell.vert physvis/hair_clump_shell_tex.vert physvis/hair_clump_id.vert physvis/hair_clump_id_tex.vert
        physvis/hair_strand_clump.frag physvis/hair_strand_clump_side.frag
        physvis/hair_strand_lock_toon.frag physvis/hair_strand_lock_toon_side.frag
        physvis/hair_strand_lock_paint.frag physvis/hair_strand_lock_paint_side.frag
        physvis/hair_strand_lock_paint_dry.frag physvis/hair_strand_lock_paint_dry_side.frag)
endif()

# 스크립트 해석 실행(spec-51). Yrs 프런트엔드(굽기 도구 tools/yr_scripting 와 같은 코드)·바이트코드 컴파일러·VM.
# YERM_SCRIPT_RUNTIME(spec-61 Z)이 꺼지면 짓지 않습니다. 굽는 스크립트의 런타임 도움(core/yr_scripting.h)은 core 라 남습니다.
set(_script_sources "")
set(_script_headers "")
if(YERM_SCRIPT_RUNTIME)
    yr_read_sources(_script_sources script)
    yr_glob_headers(_script_headers script)
endif()

# 물리: 2D(spec-52 PH, YERM_PHYSICS2D)·3D(spec-59 PJ, YERM_PHYSICS3D). Box2D·Jolt 헤더는 떼어 둔 헤더(yr_physics_world2d_box2d.h·
# yr_physics_world3d_jolt.h)를 넣는 소스에만 보입니다. 어느 파일을 짓는지는 physics/sources.cmake 가 두 옵션으로 고릅니다.
set(_physics_sources "")
set(_physics_headers "")
if(YERM_PHYSICS2D OR YERM_PHYSICS3D)
    yr_read_sources(_physics_sources physics)
    yr_glob_headers(_physics_headers physics)
endif()

# 이펙트(spec-68 FX, YERM_EFFECT). 셰이더는 아래 yr_sprite_shaders 에 같이 넣습니다.
# 끈 판에서 무엇이 남는지는 effect/sources.cmake 가 정합니다.
yr_read_sources(_effect_sources effect)
yr_glob_headers(_effect_headers effect)
set(_effect_shaders "")
if(YERM_EFFECT)
    set(_effect_shaders effect/effect2d.vert effect/effect2d_strip.vert effect/effect2d.frag effect/effect2d_flipbook.frag effect/effect2d_flow.frag
        effect/effect2d_dissolve.frag effect/effect2d_flipbook_dissolve.frag effect/effect2d_flow_dissolve.frag effect/effect2d_scroll.frag
        effect/effect2d_scroll_dissolve.frag)
endif()

set(YR_CORE_SOURCES ${_core_sources} ${_core_headers} ${_plat_headers} ${_audio_sources} ${_audio_headers}
    ${_math_sources} ${_math_headers} ${_shader_sources} ${_shader_headers} ${_scene_sources} ${_scene_headers}
    ${_font_sources} ${_font_headers} ${_ui_sources} ${_ui_headers} ${_script_sources} ${_script_headers}
    ${_physics_sources} ${_physics_headers} ${_effect_sources} ${_effect_headers} ${_physvis_sources} ${_physvis_headers}
    ${_voice_sources} ${_voice_headers})
set(YR_ENTRY_SOURCES ${_plat_sources})

# 엔진 소스 표식. 내부 헤더(yr_*_internal.h)는 이게 없으면 #error 로 멈춥니다.
# core·platform 은 실행 파일 타겟에 직접 들어가고 응용단 소스도 거기 섞일 수 있으므로,
# 타겟이 아니라 **소스 파일 단위**로 붙입니다. 목록이 각 sources.cmake 의 손 목록이라
# 응용단 소스가 이 표식을 받을 경로가 없습니다. gfx 는 yr_add_backend 가 PRIVATE 로 붙입니다.
# 소스 속성은 디렉터리 범위라 실행 파일을 만드는 이 디렉터리에서 붙여야 합니다.
set_property(SOURCE ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS YR_INTERNAL)
# SIMD 단계별 소스(<모듈>_<단계>.cpp)에 그 단계 플래그. 같은 까닭으로 이 디렉터리에서 붙입니다.
yr_apply_simd_flags(${YR_CORE_SOURCES})
# 스크립트 해석 쪽(VM·엔진 API 표)은 구운 몸체와 같게 a*b+c 를 합치지 않음(cmake/YrScripting.cmake, spec-51 JR6e).
if(YERM_SCRIPT_RUNTIME)
    yr_script_fp_strict(${_script_sources})
endif()
# glTF 런타임 굽기도 도구(tools/yr_gltf)와 같은 바이트를 내야 하므로 a*b+c 를 합치지 않음(gpu/gltfimport — meshoptimizer·mikktspace 는 cmake/YrExternals.cmake).
if(YERM_GLTF_IMPORT)
    yr_script_fp_strict(${CMAKE_CURRENT_SOURCE_DIR}/scene/yr_gltf_import.cpp)
endif()
# 3D 물리 층(Jolt 를 부르는 쪽)도 합치지 않음: Jolt 는 결정성 판(CROSS_PLATFORM_DETERMINISTIC, 원본이 -ffp-contract=off)이라
# 우리 쪽 자세·스케일 셈(직교화·상대 변환)이 플랫폼마다 1 ulp 갈리면 결정성이 깨짐(spec-59 축 10).
if(YERM_PHYSICS3D)
    yr_script_fp_strict(${CMAKE_CURRENT_SOURCE_DIR}/physics/yr_physics_world3d.cpp ${CMAKE_CURRENT_SOURCE_DIR}/physics/yr_physics_parts3d.cpp)
endif()

# ------------------------------------------------------------------ 플랫폼별 링크
if(YR_PLATFORM STREQUAL "web")
    set(YR_PLATFORM_LINK "")
elseif(YR_PLATFORM STREQUAL "android")
    find_package(game-activity REQUIRED CONFIG)
    find_library(YR_ANDROID_LOG log)
    set(YR_PLATFORM_LINK android ${YR_ANDROID_LOG} game-activity::game-activity_static)
else()
    set(YR_PLATFORM_LINK glfw)
    if(YR_PLATFORM STREQUAL "windows")
        # 손조합 창의 IME 문맥 떼기(ImmAssociateContextEx), 파일 고르기 대화상자(GetOpenFileNameW) — platform/yr_gui_pc.cpp
        # 앱 쓰기 폴더(SHGetKnownFolderPath·CoTaskMemFree) — platform/yr_storage.cpp(spec-55 ST)
        list(APPEND YR_PLATFORM_LINK imm32 comdlg32 shell32 ole32)
    endif()
endif()
# 애셋 팩 영역 풀기(platform/yr_file.cpp)도 전 플랫폼 공통입니다.
list(APPEND YR_PLATFORM_LINK yr::zstd yr::lz4)
# 아래 모듈이 켜졌는지 알리는 정의(YR_AUDIO·YR_TEXTURE_TRANSCODE·YR_LIGHT2D·YR_LIGHT3D_ADVANCED·YR_SCRIPT_RUNTIME·YR_GLTF_IMPORT·YR_PHYSICS2D·YR_PHYSICS3D·YR_EFFECT·YR_VOICE·YR_HAIR)는 yr_common 에 답니다. 디렉터리 범위(add_compile_definitions)로
# 달면 엔진 소스를 자기 디렉터리에서 짓는 앱 리포의 앱(yr_add_app)에 닿지 않아 꺼진 모듈의 빈 표와 생성 표가 겹칩니다(앱 요청 E27).
# 오디오(spec-61 Z, YERM_AUDIO)의 miniaudio. 부르는 엔진 코드는 core/yr_app.cpp.
if(YERM_AUDIO)
    list(APPEND YR_PLATFORM_LINK yr::miniaudio)
    target_compile_definitions(yr_common INTERFACE YR_AUDIO)
elseif(YR_PLATFORM STREQUAL "linux")
    # 스레드·dl·m 은 miniaudio 가 끌고 오던 것(엔진 작업 풀 등도 씀)
    find_package(Threads REQUIRED)
    list(APPEND YR_PLATFORM_LINK Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
# 텍스처 압축 변환(spec-61 Z, YERM_TEXTURE_TRANSCODE)의 basisu. 쓰는 소스는 core/yr_ktx2.cpp·font/yr_font.cpp.
if(YERM_TEXTURE_TRANSCODE)
    list(APPEND YR_PLATFORM_LINK yr::basisu)
    target_compile_definitions(yr_common INTERFACE YR_TEXTURE_TRANSCODE)
endif()
# 2D 라이트(spec-61 Z, YERM_LIGHT2D). 조명 패스 scene/yr_light2d.cpp 와 2D 빌트인의 LIT 셰이더 판.
if(YERM_LIGHT2D)
    target_compile_definitions(yr_common INTERFACE YR_LIGHT2D)
endif()
# 고급 3D 조명(spec-61 Z, YERM_LIGHT3D_ADVANCED). 노드 소스는 scene/sources.cmake 가 고르고, Lit 셰이더의 고급 판은 scene/yr_lit.cpp 가 뺌.
if(YERM_LIGHT3D_ADVANCED)
    target_compile_definitions(yr_common INTERFACE YR_LIGHT3D_ADVANCED)
endif()
# 스크립트 해석 실행(spec-61 Z, YERM_SCRIPT_RUNTIME)의 monocypher(원본 묶음 서명 — script/yr_script_bundle.cpp).
if(YERM_SCRIPT_RUNTIME)
    list(APPEND YR_PLATFORM_LINK yr::monocypher)
    target_compile_definitions(yr_common INTERFACE YR_SCRIPT_RUNTIME)
endif()
# glTF 가져오기(spec-54 GL, YERM_GLTF_IMPORT)의 meshoptimizer·mikktspace.
if(YERM_GLTF_IMPORT)
    list(APPEND YR_PLATFORM_LINK yr::meshopt yr::mikk)
    # 켜졌는지 코드가 알게(gpu 시험 블록 gltfimport 등)
    target_compile_definitions(yr_common INTERFACE YR_GLTF_IMPORT)
endif()
# 2D 물리(spec-52 PH, YERM_PHYSICS2D)의 Box2D.
if(YERM_PHYSICS2D)
    list(APPEND YR_PLATFORM_LINK yr::box2d)
    target_compile_definitions(yr_common INTERFACE YR_PHYSICS2D)
endif()
# 3D 물리(spec-59 PJ, YERM_PHYSICS3D)의 Jolt.
if(YERM_PHYSICS3D)
    list(APPEND YR_PLATFORM_LINK yr::jolt)
    target_compile_definitions(yr_common INTERFACE YR_PHYSICS3D)
endif()
# 이펙트(spec-68 FX, YERM_EFFECT).
if(YERM_EFFECT)
    target_compile_definitions(yr_common INTERFACE YR_EFFECT)
endif()
# 목소리 합성(spec-67 VW, YERM_VOICE).
if(YERM_VOICE)
    target_compile_definitions(yr_common INTERFACE YR_VOICE)
endif()
# 헤어(spec-33 PV, YERM_HAIR).
if(YERM_HAIR)
    target_compile_definitions(yr_common INTERFACE YR_HAIR)
endif()

source_group(TREE ${CMAKE_CURRENT_LIST_DIR} FILES ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES})
# 구성 때 만든 소스(빌드 폴더 — 위 TREE 밖)
if(YERM_GLTF_IMPORT)
    list(APPEND YR_CORE_SOURCES ${YR_GLTF_LIT_YRPIPE_SOURCE})
    source_group("gen" FILES ${YR_GLTF_LIT_YRPIPE_SOURCE})
endif()

# ------------------------------------------------------------------ 백엔드
if(YR_PLATFORM STREQUAL "windows")
    yr_add_backend(vulkan API VULKAN DIR gfx/vulkan LINK yr::vulkan)
    yr_add_backend(d3d11  API D3D11  DIR gfx/d3d11  LINK d3d11 dxgi d3dcompiler)
    yr_add_backend(d3d12  API D3D12  DIR gfx/d3d12  LINK yr::d3d12ma d3d12 dxgi d3dcompiler)
    yr_add_backend(gl3    API GL3    DIR gfx/gl     LINK yr::glad opengl32)

elseif(YR_PLATFORM STREQUAL "linux")
    find_package(OpenGL REQUIRED)
    find_package(Threads REQUIRED)
    yr_add_backend(vulkan API VULKAN DIR gfx/vulkan LINK yr::vulkan)
    yr_add_backend(gl3    API GL3    DIR gfx/gl     LINK yr::glad OpenGL::GL)
    if(YERM_ENGINE_TARGETS)
        foreach(b vulkan gl3)
            target_link_libraries(yerm_${b} PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
        endforeach()
    endif()

elseif(YR_PLATFORM STREQUAL "android")
    # 어느 백엔드를 만들지는 gradle product flavor가 넘겨줍니다.
    set(YERM_ANDROID_BACKEND "vulkan" CACHE STRING "안드로이드 그래픽스 백엔드 (vulkan | gles3)")
    if(YERM_ANDROID_BACKEND STREQUAL "vulkan")
        yr_add_backend(vulkan API VULKAN DIR gfx/vulkan LINK yr::vulkan)
    elseif(YERM_ANDROID_BACKEND STREQUAL "gles3")
        yr_add_backend(gles3 API GLES3 DIR gfx/gles LINK GLESv3 EGL)
    else()
        message(FATAL_ERROR "YERM_ANDROID_BACKEND는 vulkan 또는 gles3이어야 합니다: ${YERM_ANDROID_BACKEND}")
    endif()

elseif(YR_PLATFORM STREQUAL "web")
    set(YR_WEB_COMMON_LINK_OPTIONS
        "SHELL:-s WASM=1"
        "SHELL:-s ENVIRONMENT=web"
        "SHELL:-s ALLOW_MEMORY_GROWTH=1"
        # 저장소 assets/ 를 가상 파일 시스템 /assets 에 싣습니다(yr_file.h). .data 파일이 따로 생깁니다.
        "SHELL:--preload-file ${YR_ASSET_DIR}@/assets"
    )
    yr_add_backend(webgl
        API     WEBGL
        DIR gfx/webgl
        APP_LINK_OPTIONS
            ${YR_WEB_COMMON_LINK_OPTIONS}
            "SHELL:-s MIN_WEBGL_VERSION=2"
            "SHELL:-s MAX_WEBGL_VERSION=2"
            "SHELL:-s USE_GLFW=3"
    )
    yr_add_backend(webgpu
        API     WEBGPU
        DIR gfx/webgpu
        LINK    yr::emdawnwebgpu
        APP_LINK_OPTIONS ${YR_WEB_COMMON_LINK_OPTIONS}
    )
endif()

# ------------------------------------------------------------------ 앱 재료 (spec-50 SM — cmake/YrApp.cmake 의 yr_add_app)
# 앱 리포(엔진 밖 디렉터리)가 yr_add_app 으로 앱을 만들 때 쓰는 것. 변수는 이 디렉터리 범위라 전역 속성으로 둡니다.
#   YR_APP_SOURCES     엔진 소스(앱 타깃마다 함께 컴파일 — 이 디렉터리의 앱들과 같은 꼴)
#   YR_APP_SOURCE_DIR  그 소스 속성(YR_INTERNAL·SIMD 플래그·HEADER_FILE_ONLY)이 붙은 디렉터리 — 소스 속성은 디렉터리 범위라
#                      yr_add_app 이 앱 디렉터리로 옮겨 붙임
#   yr_app_platform    플랫폼 링크(YR_PLATFORM_LINK). game-activity·Threads 처럼 이 디렉터리에서 찾은 가져온 대상은 바깥 디렉터리에서
#                      이름으로 안 보이므로 여기서 묶어 둠(링크 이름은 묶은 디렉터리에서 풀림)
set_property(GLOBAL PROPERTY YR_APP_SOURCES ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES})
set_property(GLOBAL PROPERTY YR_APP_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
add_library(yr_app_platform INTERFACE)
target_link_libraries(yr_app_platform INTERFACE ${YR_PLATFORM_LINK})
if(YR_PLATFORM STREQUAL "linux")
    target_link_libraries(yr_app_platform INTERFACE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

# ------------------------------------------------------------------ 셰이더 굽기
# 테스트 셰이더. 엔진 런타임은 아직 쓰지 않고, 교차 빌드(웹·android)까지 굽기·임베드 경로를 실제로 타는지 봅니다
# (shaders/test/yr_shader_embed_check.cpp 가 헤더를 넣어 컴파일 때 머리를 검사).
yr_add_shaders(yr_test_shaders
    ROOT    ${CMAKE_CURRENT_LIST_DIR}/shaders
    INCLUDE ${CMAKE_CURRENT_LIST_DIR}/shaders/include
    SOURCES test/basic.vert test/basic.frag test/texture_array.frag test/storage.comp test/storage_image.comp
)
# 씬 빌트인 셰이더(scene/yr_unlit.cpp·yr_lit.cpp·yr_debug_draw3d.cpp 가 임베드 헤더를 넣음).
yr_add_shaders(yr_scene_shaders
    ROOT    ${CMAKE_CURRENT_LIST_DIR}/shaders
    INCLUDE ${CMAKE_CURRENT_LIST_DIR}/shaders/include
    SOURCES scene/unlit.vert scene/unlit.frag scene/debug_draw3d.vert scene/debug_draw3d_line.vert scene/debug_draw3d.frag
            scene/lit.vert scene/lit.frag scene/lit_tonemap.frag scene/lit_tonemap_srgb.frag
            scene/lit_cluster.vert scene/lit_cluster.frag scene/lit_cluster_tonemap.frag scene/lit_cluster_tonemap_srgb.frag
            scene/lit_gbuffer.frag scene/lit_gbuffer_tonemap.frag
            scene/lit_rayquery.vert scene/lit_rayquery.frag scene/lit_raymask.vert scene/lit_raymask.frag scene/ray_shadow_mask.comp
            scene/lit_raymask_cluster.vert scene/lit_raymask_cluster.frag scene/ray_shadow_mask_cluster.comp scene/ray_shadow_mask_count.comp scene/ray_shadow_mask_cluster_count.comp scene/lit_probe_raymask.vert scene/lit_probe_raymask.frag
            scene/deferred_lighting_raymask.frag scene/deferred_lighting_raymask_cluster.frag
            scene/lit_probe.vert scene/lit_probe.frag scene/lit_depth_normal.frag scene/lit_motion.vert scene/lit_skin.vert scene/lit_skin_motion.vert scene/lit_skin_cluster.vert scene/lit_depth_surface.frag scene/lit_depth_motion.frag scene/lit_depth_surface_motion.frag scene/lit_gbuffer_motion.frag scene/probe_border.comp scene/deferred_probe.frag
            scene/lit_screen.vert scene/lit_screen.frag scene/lit_probe_screen.vert scene/lit_probe_screen.frag scene/deferred_screen.frag scene/deferred_screen_probe.frag
            scene/lit_screen_ssr.vert scene/lit_screen_ssr.frag scene/lit_screen_ao_ssr.vert scene/lit_screen_ao_ssr.frag
            scene/lit_probe_screen_ssr.vert scene/lit_probe_screen_ssr.frag scene/lit_probe_screen_ao_ssr.vert scene/lit_probe_screen_ao_ssr.frag
            scene/deferred_screen_ssr.frag scene/deferred_screen_ao_ssr.frag scene/deferred_screen_probe_ssr.frag scene/deferred_screen_probe_ao_ssr.frag
            scene/probe_place.comp scene/probe_select.comp scene/probe_trace.comp scene/probe_shade.comp
            scene/probe_volume_select.comp scene/probe_volume_shade.comp
            scene/deferred_lighting.vert scene/deferred_lighting.frag scene/deferred_lighting_tonemap.frag scene/deferred_lighting_tonemap_srgb.frag
            scene/deferred_lighting_cluster.frag scene/deferred_lighting_cluster_tonemap.frag scene/deferred_lighting_cluster_tonemap_srgb.frag
            scene/tonemap.vert scene/tonemap.frag scene/tonemap_srgb.frag scene/tonemap_input.frag scene/tonemap_input_srgb.frag scene/tonemap_input_ms.frag scene/tonemap_input_srgb_ms.frag scene/taa.frag
            scene/depth_pyramid_copy.comp scene/depth_pyramid_reduce.comp scene/depth_pyramid_reduce.frag scene/depth_pyramid_reduce_nearest.comp scene/depth_pyramid_reduce_nearest.frag scene/depth_pyramid_atlas.frag
            scene/skin.comp
            ${_hair_shaders}
            scene/seed_fill_init.comp scene/seed_fill_init_mask.comp scene/seed_fill_jfa.comp scene/seed_fill_gather.comp scene/seed_fill_resolve.comp
            scene/seed_fill_conv_init.comp scene/seed_fill_conv_init_mask.comp scene/seed_fill_conv_values.comp scene/seed_fill_pull.comp scene/seed_fill_push.comp scene/seed_fill_gauss_h.comp scene/seed_fill_gauss_v.comp scene/seed_fill_conv_out.comp
            scene/line_fill_clear.comp scene/line_fill_cut.comp scene/line_fill_assemble.comp scene/line_fill_smooth.comp scene/line_fill_restrict.comp scene/line_fill_prolong.comp scene/line_fill_coarse.comp scene/line_fill_copy.comp scene/line_fill_weights.comp scene/line_fill_galerkin.comp scene/line_fill_small.comp scene/line_warp_blend.vert scene/line_warp_blend.frag scene/line_warp_cover_clear.comp scene/line_warp_cover_cross.comp scene/line_warp_cover_scan.comp scene/line_warp_cover_jacobian.comp scene/line_warp_cover_blur.comp
            scene/ao_gtao.frag scene/ao_blur.frag scene/ao_temporal.frag scene/ao_upsample.frag
            scene/ssr_trace.frag scene/ssr_trace_atlas.frag scene/ssr_temporal.frag scene/ssr_resolve.frag
            scene/contact_shadow.frag scene/pixel_art.vert scene/pixel_art.frag scene/pixel_art_draw.vert scene/pixel_art_draw.frag scene/deferred_lighting_contact.frag
            scene/lit_screen_contact.vert scene/lit_screen_contact.frag scene/lit_screen_ao_contact.vert scene/lit_screen_ao_contact.frag
            scene/lit_screen_ssr_contact.vert scene/lit_screen_ssr_contact.frag scene/lit_screen_ao_ssr_contact.vert scene/lit_screen_ao_ssr_contact.frag
            scene/lit_probe_screen_contact.vert scene/lit_probe_screen_contact.frag scene/lit_probe_screen_ao_contact.vert scene/lit_probe_screen_ao_contact.frag
            scene/lit_probe_screen_ssr_contact.vert scene/lit_probe_screen_ssr_contact.frag scene/lit_probe_screen_ao_ssr_contact.vert scene/lit_probe_screen_ao_ssr_contact.frag
)
# 2D 빌트인 셰이더(scene/yr_sprite.cpp 가 임베드 헤더를 넣음, font/yr_glyph_run.cpp 의 글자 머티리얼·scene/yr_shape2d.cpp 의 도형·폴리라인·다각형·scene/yr_nine_slice.cpp 의 9-slice·scene/yr_tile_map.cpp 의 타일맵 머티리얼도 이것을 씀).
yr_add_shaders(yr_sprite_shaders
    ROOT    ${CMAKE_CURRENT_LIST_DIR}/shaders
    INCLUDE ${CMAKE_CURRENT_LIST_DIR}/shaders/include
    SOURCES sprite/sprite.vert sprite/sprite.frag
            sprite/glyph.vert sprite/glyph_snap.vert sprite/glyph_bitmap.frag sprite/glyph_sdf.frag
            sprite/sdf_shape.vert sprite/sdf_shape.frag sprite/polyline.vert sprite/polyline.frag sprite/polygon.vert sprite/polygon.frag
            sprite/nine_slice.vert sprite/tile.vert sprite/tile.frag
            sprite/sdf_shape_gradient.vert sprite/sdf_shape_gradient.frag sprite/polyline_gradient.vert sprite/polyline_gradient.frag
            sprite/polygon_gradient.vert sprite/polygon_gradient.frag
            sprite/sdf_shape_mask.vert sprite/sdf_shape_mask.frag sprite/sdf_shape_gradient_mask.vert sprite/sdf_shape_gradient_mask.frag sprite/polyline_mask.vert sprite/polyline_mask.frag sprite/polyline_gradient_mask.vert sprite/polyline_gradient_mask.frag sprite/polygon_mask.vert sprite/polygon_mask.frag sprite/polygon_gradient_mask.vert sprite/polygon_gradient_mask.frag sprite/sprite_mask.vert sprite/sprite_mask.frag sprite/nine_slice_mask.vert sprite/tile_mask.vert sprite/tile_mask.frag sprite/glyph_mask.vert sprite/glyph_snap_mask.vert sprite/glyph_bitmap_mask.frag sprite/glyph_sdf_mask.frag
            sprite/sprite_pma.frag sprite/sprite_pma_mask.frag sprite/tile_pma.frag sprite/tile_pma_mask.frag
            sprite/sprite_lit.vert sprite/sprite_lit.frag sprite/nine_slice_lit.vert sprite/tile_lit.vert sprite/tile_lit.frag
            sprite/sdf_shape_lit.frag sprite/polyline_lit.frag sprite/polygon_lit.frag sprite/lighting2d.frag sprite/lighting2d_tiles.frag
            sprite/lighting2d_reference.frag sprite/lighting2d_tiles_reference.frag
            sprite/lighting2d_tiles_horizon.frag sprite/shadow2d_scan.comp
            sprite/lighting2d_horizon.frag sprite/lighting2d_tiles_horizon_texture.frag sprite/shadow2d_seed.frag sprite/shadow2d_step.frag
            ${_effect_shaders}
)
# UI 빌트인 셰이더(ui/yr_ui_renderer.cpp 가 임베드 헤더를 넣음, spec-08a P3).
yr_add_shaders(yr_ui_shaders
    ROOT    ${CMAKE_CURRENT_LIST_DIR}/shaders
    INCLUDE ${CMAKE_CURRENT_LIST_DIR}/shaders/include
    SOURCES ui/ui.vert ui/ui.frag
)
# gfx 백엔드 빌트인 셰이더(셰이더 resolve, spec-04q G9b · 밉 생성 그리기 길, spec-38 GB② · D3D11 스텐실 사본, spec-38 GB④). 다중 표본 텍스처를 읽어 ESSL 3.0 판은 없습니다(GLES·WebGL 은 blit).
yr_add_shaders(yr_gfx_shaders NO_ESSL
    ROOT    ${CMAKE_CURRENT_LIST_DIR}/shaders
    INCLUDE ${CMAKE_CURRENT_LIST_DIR}/shaders/gfx
    SOURCES gfx/msaa_resolve.vert gfx/msaa_resolve_color.frag
            gfx/msaa_resolve_depth_nearest.frag gfx/msaa_resolve_depth_farthest.frag gfx/msaa_resolve_depth_sample0.frag
            gfx/mipgen.frag gfx/stencil_copy.frag
)
foreach(b ${YR_BACKENDS})
    if(YR_ENGINE_DYNAMIC)
        set(app yerm_engine_${b})   # 동적 꼴(spec-17 T5): 엔진 DLL
    else()
        set(app yerm_${b})
    endif()
    yr_target_shaders(yr_gfx_${b} yr_gfx_shaders ${b})
    if(NOT TARGET ${app})
        continue()   # 서브모듈 꼴(YERM_ENGINE_TARGETS OFF)은 기본 앱 yerm_<b> 이 없음
    endif()
    yr_target_shaders(${app} yr_test_shaders ${b})
    yr_target_shaders(${app} yr_scene_shaders ${b})
    yr_target_shaders(${app} yr_sprite_shaders ${b})
    yr_target_shaders(${app} yr_ui_shaders ${b})
endforeach()

# 플랫포머 견본 팩(spec-52 PH5): 견본 앱과 GPU 시험 블록 physics2dreplay 가 같이 써서 시험 앱보다 먼저 만듭니다.
if(YERM_PHYSICS2D AND YERM_ENGINE_TARGETS AND NOT YR_ENGINE_DYNAMIC)
    include(${CMAKE_CURRENT_LIST_DIR}/../samples/platformer/platformer_pack.cmake)
endif()
# 3D 방 견본 팩(spec-59 PJ5): 견본 앱과 GPU 시험 블록 physics3dreplay 가 같이 씀(같은 까닭으로 먼저).
if(YERM_PHYSICS3D AND YERM_ENGINE_TARGETS AND NOT YR_ENGINE_DYNAMIC)
    include(${CMAKE_CURRENT_LIST_DIR}/../samples/room3d/room3d_pack.cmake)
endif()

# 이펙트 견본 팩(spec-68 FX1): 견본 앱과 GPU 시험 블록 effect2d 가 같이 씀(같은 까닭으로 먼저).
if(YERM_EFFECT AND YERM_ENGINE_TARGETS AND NOT YR_ENGINE_DYNAMIC)
    include(${CMAKE_CURRENT_LIST_DIR}/../samples/effects/effects_pack.cmake)
endif()

# ------------------------------------------------------------------ GPU 시험 틀 (spec-04n G8c·G8d)
# 백엔드마다 시험 앱 yerm_gputest_<b>: 엔진 소스 + tests/gpu(틀·블록). YR_GPU_TEST 는 yr_app.cpp·yr_entry_mobile.cpp 의 진입 걸이만 켭니다.
# 엔진 소스를 다시 컴파일하므로(진입 걸이만 다름) scripts/build.bat 의 yerm_<b> 빌드에는 들어가지 않습니다.
# PC·웹은 늘 만들고, android 는 gradle 속성 -Pyrgputest 가 넘기는 YERM_GPU_TEST_APP 일 때만 만듭니다(gradle 은 모든 타깃을 빌드하므로).
# 동적 꼴(YERM_ENGINE_DLL, spec-17 T5)에서는 만들지 않습니다(엔진을 정적으로 품는 앱이라).
option(YERM_GPU_TEST_APP "android: GPU 시험 앱 yerm_gputest_<b> 를 만듭니다(gradle -Pyrgputest)." OFF)
if((NOT YR_PLATFORM STREQUAL "android" OR YERM_GPU_TEST_APP) AND NOT YR_ENGINE_DYNAMIC AND YERM_ENGINE_TARGETS)
    yr_read_sources(_gputest_sources ../tests/gpu)
    yr_glob_headers(_gputest_headers ../tests/gpu)
    get_filename_component(_gputest_dir ${CMAKE_CURRENT_SOURCE_DIR}/../tests/gpu ABSOLUTE)
    source_group(TREE ${_gputest_dir} PREFIX gputest FILES ${_gputest_sources} ${_gputest_headers})
    if(YERM_PHYSICS2D)
        # physics2dreplay 블록(spec-52 PH5)이 플랫포머 견본의 게임 몸통·팩을 씀
        set(_gputest_pf ${CMAKE_CURRENT_SOURCE_DIR}/../samples/platformer/pf_game.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../samples/platformer/pf_game.h)
        source_group(platformer FILES ${_gputest_pf})
        list(APPEND _gputest_sources ${_gputest_pf})
    endif()
    if(YERM_PHYSICS3D)
        # physics3dreplay 블록(spec-59 PJ5)이 3D 방 견본의 게임 몸통·팩을 씀
        set(_gputest_r3 ${CMAKE_CURRENT_SOURCE_DIR}/../samples/room3d/r3_game.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../samples/room3d/r3_game.h)
        source_group(room3d FILES ${_gputest_r3})
        list(APPEND _gputest_sources ${_gputest_r3})
    endif()
    if(MSVC)
        set_property(SOURCE ${_gputest_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    endif()
    yr_add_shaders(yr_gputest_shaders
        ROOT    ${_gputest_dir}/shaders
        INCLUDE ${CMAKE_CURRENT_LIST_DIR}/shaders/include ${CMAKE_CURRENT_LIST_DIR}/shaders/scene
        SOURCES pattern.vert pattern.frag subpass_full.vert subpass_hdr.frag subpass_tone.frag subpass_tone_tex.frag subpass_blit.frag
                ktx2.vert ktx2_2d.frag ktx2_array.frag ktx2_cube.frag
                viewray_raster.vert viewray_raster.frag viewray_sweep.frag proxybox_color.frag proxybox_sphere.frag
                rq_object.vert rq_object.frag msaa.vert msaa.frag probesynth_mixed.frag probesynth_fill.comp probesynth_probes.comp probesynth_blit.frag storagearray_fill.comp storagearray_seed.comp storagearray_reduce.comp storagearray_show.frag storagecopy_fill3d.comp setdisturb_a.comp setdisturb_b.comp setdisturb_a.frag setdisturb_b.frag intformat_write.frag intformat_fetch.frag intformat_float.frag intformat_wide.frag intformat_store.comp intformat_rw.comp
                probeconv_trace.comp probeconv_dump.comp probeconv_blit.frag rtmaskpath_blit.frag
                depthpyramid_fill.frag depthpyramid_show.frag depthpyramid_show_atlas.frag
                ssao_show.frag ssaolit_blit.frag ssr_fill.frag
                drawindirect_null.vert drawindirect_mesh.vert drawindirect_inst.vert drawindirect.frag
                dispatchindirect_args.comp dispatchindirect_mark.comp dispatchindirect_show.frag dispatchindirect_bar.vert
                skin_dump.frag skin_mesh.vert skin_mesh.frag skin_rt.frag
                indirectcull.comp indirectcull.vert
                texturetable.vert texturetable.frag texturetable_fetch.comp texturetable_strip.vert tableset.vert tableset.frag
                indirectperf_inst.vert indirectperf_tex.vert
                texturetarget_fill.frag texturetarget_depth.frag texturetarget_show.frag mipgen_show.frag
                texupdate_copy.frag texupdate_show.frag stencilread_fill.frag stencilread_show.frag devicekeep.frag
                readbackorder_stamp.comp capturedata.frag
                devicerevive_sum.comp devicerevive_trace.comp devicerevive_show.frag devicerevive_stencil.frag
    )
    # ktx2 블록(spec-07a K5): 원본 그림 → KTX2(yr_add_textures) → 팩(EMBED, 모든 플랫폼에서 같은 길)
    yr_add_textures(yr_gputest_textures
        ROOT    ${_gputest_dir}/textures
        SOURCES k_uastc.texbake k_etc1s.texbake k_raw.texbake k_srgb.texbake k_array.texbake k_cube.texbake ui_atlas.texbake
                spriteanim_a.texbake spriteanim_b.texbake tilemap_atlas.texbake
                j2d_white16.texbake j2d_sprite8.texbake j2d_nineslice24.texbake
                j2d_lit_albedo.texbake j2d_lit_tilt.texbake j2d_lit_ramp.texbake j2d_lit_atlas.texbake
                j2d_mask32.texbake
    )
    yr_add_pack(yr_gputest_ktx2 OUTPUT gputest_ktx2.yrpack EMBED
        ROOT ${yr_gputest_textures_OUTPUT_DIR} DEPENDS yr_gputest_textures
        ENTRIES
            "k none TEXTURE k/uastc k_uastc.ktx2"
            "k none TEXTURE k/etc1s k_etc1s.ktx2"
            "k none TEXTURE k/raw k_raw.ktx2"
            "k zstd TEXTURE k/srgb k_srgb.ktx2"
            "k none TEXTURE k/array k_array.ktx2"
            "k lz4 TEXTURE k/cube k_cube.ktx2"
    )
    # ui 블록(spec-08a P3): 아틀라스 텍스처. 문서·스타일·아틀라스 글은 블록이 메모리 팩으로 붙입니다.
    yr_add_pack(yr_gputest_ui OUTPUT gputest_ui.yrpack EMBED
        ROOT ${yr_gputest_textures_OUTPUT_DIR} DEPENDS yr_gputest_textures
        ENTRIES
            "u none TEXTURE u/atlas.tex ui_atlas.ktx2"
    )
    # textarea·textareainput 블록(spec-48 ME3): 고정폭 Noto Sans Mono + 한글 대신 Noto Sans KR(쓰는 음절만), 비트맵 16 RAW. 문서는 블록이 메모리 팩으로.
    yr_add_fonts(yr_gputest_fonts ROOT ${_gputest_dir}/fonts SOURCES ta_mono.fontbake ta_kr.fontbake)
    yr_add_pack(yr_gputest_textarea OUTPUT gputest_textarea.yrpack EMBED
        ROOT ${yr_gputest_fonts_INCLUDE_DIR} DEPENDS yr_gputest_fonts
        ENTRIES
            "ta none FONT ta/mono ta_mono.yrfont"
            "ta none FONT ta/kr ta_kr.yrfont"
    )
    # spriteanim 블록(spec-31 OS1c): 시트 텍스처 둘 + 시트·컷 애니메이션 JSON(굽지 않고 그대로 — 새 종류 SPRITE_SHEET·SPRITE_ANIM).
    yr_add_pack(yr_gputest_spriteanim OUTPUT gputest_spriteanim.yrpack EMBED
        ROOT ${yr_gputest_textures_OUTPUT_DIR} DEPENDS yr_gputest_textures
        ENTRIES
            "s none TEXTURE s/a.tex spriteanim_a.ktx2"
            "s none TEXTURE s/b.tex spriteanim_b.ktx2"
            "s none SPRITE_SHEET s/a.sheet ${_gputest_dir}/sprites/a.sheet.json"
            "s none SPRITE_SHEET s/b.sheet ${_gputest_dir}/sprites/b.sheet.json"
            "s none SPRITE_ANIM s/hero.anim ${_gputest_dir}/sprites/hero.anim.json"
            "s none SPRITE_ANIM s/walk.anim ${_gputest_dir}/sprites/walk.anim.json"
    )
    # tileasset 블록(spec-31 OS2b): 아틀라스 텍스처 + 타일셋 JSON 둘 + 타일맵 JSON(굽지 않고 그대로 — 새 종류 TILE_SET·TILE_MAP, 칸은 base64).
    yr_add_pack(yr_gputest_tilemap OUTPUT gputest_tilemap.yrpack EMBED
        ROOT ${yr_gputest_textures_OUTPUT_DIR} DEPENDS yr_gputest_textures
        ENTRIES
            "m none TEXTURE m/atlas.tex tilemap_atlas.ktx2"
            "m none TILE_SET m/a.tileset ${_gputest_dir}/tilemaps/a.tileset.json"
            "m none TILE_SET m/b.tileset ${_gputest_dir}/tilemaps/b.tileset.json"
            "m none TILE_MAP m/level.tilemap ${_gputest_dir}/tilemaps/level.tilemap.json"
    )
    # mesh 블록(spec-07b K6c): glTF 표본을 F32·양자화 Lit 기술로 두 번 구움(yr_add_gltf) → 목록을 끼운 팩(EMBED) + Lit 기술 파일 둘.
    # datamesh 블록(K6d)은 같은 팩에 Lit 셰이더 여섯을 SHADER 애셋으로 넣어 데이터 파이프라인이 의존으로 부름(기술 글은 블록의 메모리 팩).
    yr_add_gltf(yr_gputest_mesh_f INPUT ${_gputest_dir}/models/mesh_sample.gltf PATH m/f BUNDLE mesh)
    yr_add_gltf(yr_gputest_mesh_q INPUT ${_gputest_dir}/models/mesh_sample.gltf PATH m/q BUNDLE mesh
        PIPELINES ${CMAKE_CURRENT_LIST_DIR}/scene/lit_quantized.yrpipe)
    yr_add_pack(yr_gputest_mesh OUTPUT gputest_mesh.yrpack EMBED
        ROOT ${CMAKE_CURRENT_LIST_DIR}/scene DEPENDS yr_gputest_mesh_f yr_gputest_mesh_q yr_scene_shaders
        ENTRIES
            "mesh none SHADER scene/lit.vert ${yr_scene_shaders_INCLUDE_DIR}/scene/lit.vert.yrsh"
            "mesh none SHADER scene/lit_tonemap.frag ${yr_scene_shaders_INCLUDE_DIR}/scene/lit_tonemap.frag.yrsh"
            "mesh none SHADER scene/lit_tonemap_srgb.frag ${yr_scene_shaders_INCLUDE_DIR}/scene/lit_tonemap_srgb.frag.yrsh"
            "mesh none SHADER scene/lit_cluster.vert ${yr_scene_shaders_INCLUDE_DIR}/scene/lit_cluster.vert.yrsh"
            "mesh none SHADER scene/lit_cluster_tonemap.frag ${yr_scene_shaders_INCLUDE_DIR}/scene/lit_cluster_tonemap.frag.yrsh"
            "mesh none SHADER scene/lit_cluster_tonemap_srgb.frag ${yr_scene_shaders_INCLUDE_DIR}/scene/lit_cluster_tonemap_srgb.frag.yrsh"
            "mesh none PIPELINE_DESC scene/lit lit.yrpipe"
            "mesh none PIPELINE_DESC scene/lit_quantized lit_quantized.yrpipe"
            "include ${yr_gputest_mesh_f_LIST}"
            "include ${yr_gputest_mesh_q_LIST}"
    )
    # gltfimport 블록(spec-54 GL2): 런타임 가져오기의 원본(mesh 블록과 같은 mesh_sample.gltf + 바깥 PNG 셋)을 굽지 않고 BLOB 으로.
    if(YERM_GLTF_IMPORT)
        yr_add_pack(yr_gputest_gltfsrc OUTPUT gputest_gltfsrc.yrpack EMBED
            ROOT ${_gputest_dir}/models
            ENTRIES
                "g none BLOB g/mesh_sample.gltf mesh_sample.gltf"
                "g none BLOB g/quadrant.png quadrant.png"
                "g none BLOB g/gradient.png gradient.png"
                "g none BLOB g/bumps.png bumps.png"
                "g none BLOB g/CesiumMan.glb CesiumMan.glb"
                "g none BLOB g/Fox.glb Fox.glb"
        )
    endif()
    # 장 블록(spec-12 J3): lighting·deferred·shadow 의 장면 배치(장 파일)와 시험 머티리얼 글, mesh_flat·mesh_expand 의 모델 장. J4: motionvec·ssr·ssao·probe 장면. android 는 파일 팩이 APK 에 없어 EMBED.
    yr_add_pack(yr_gputest_stages OUTPUT gputest_stages.yrpack EMBED
        ROOT ${_gputest_dir}/stages DEPENDS yr_gputest_textures
        ENTRIES
            "stages none STAGE stages/lighting.yrstage lighting.yrstage"
            "stages none STAGE stages/deferred.yrstage deferred.yrstage"
            "stages none STAGE stages/shadow.yrstage shadow.yrstage"
            "stages none STAGE stages/script.yrstage script.yrstage"
            "stages none STAGE stages/mesh_f_flat.yrstage mesh_f_flat.yrstage"
            "stages none STAGE stages/mesh_f_expand.yrstage mesh_f_expand.yrstage"
            "stages none STAGE stages/mesh_q_flat.yrstage mesh_q_flat.yrstage"
            "stages none STAGE stages/mesh_q_expand.yrstage mesh_q_expand.yrstage"
            "stages none STAGE stages/motionvec.yrstage motionvec.yrstage"
            "stages none STAGE stages/ssr.yrstage ssr.yrstage"
            "stages none STAGE stages/ssr_plate.yrstage ssr_plate.yrstage"
            "stages none STAGE stages/ssao.yrstage ssao.yrstage"
            "stages none STAGE stages/probegi.yrstage probegi.yrstage"
            "stages none STAGE stages/probeconv.yrstage probeconv.yrstage"
            "stages none STAGE stages/room_gray80.yrstage room_gray80.yrstage"
            "stages none STAGE stages/room_metal.yrstage room_metal.yrstage"
            "stages none STAGE stages/sun_x135.yrstage sun_x135.yrstage"
            "stages none STAGE stages/sun_x60.yrstage sun_x60.yrstage"
            "stages none STAGE stages/contactshadow_lights.yrstage contactshadow_lights.yrstage"
            "stages none STAGE stages/rtshadow.yrstage rtshadow.yrstage"
            "stages none STAGE stages/rtmask.yrstage rtmask.yrstage"
            "stages none STAGE stages/rtmaskpath.yrstage rtmaskpath.yrstage"
            "stages none STAGE stages/rtmaskgi.yrstage rtmaskgi.yrstage"
            "stages none STAGE stages/polyline2d.yrstage polyline2d.yrstage"
            "stages none STAGE stages/scissor2d.yrstage scissor2d.yrstage"
            "stages none STAGE stages/tileasset.yrstage tileasset.yrstage"
            "stages none MATERIAL_2D stages/mats2d/tile_nearest.yrmat2d mats2d/tile_nearest.yrmat2d"
            "stages none STAGE stages/sprite.yrstage sprite.yrstage"
            "stages none STAGE stages/deviceeffect.yrstage deviceeffect.yrstage"
            "stages none TEXTURE textures/j2d_sprite8 ${yr_gputest_textures_OUTPUT_DIR}/j2d_sprite8.ktx2"
            "stages none MATERIAL_2D stages/mats2d/sprite_solid_nearest.yrmat2d mats2d/sprite_solid_nearest.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/sprite_blended_nearest.yrmat2d mats2d/sprite_blended_nearest.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/sprite_red_solid.yrmat2d mats2d/sprite_red_solid.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/sprite_green_blended.yrmat2d mats2d/sprite_green_blended.yrmat2d"
            "stages none STAGE stages/nineslice.yrstage nineslice.yrstage"
            "stages none TEXTURE textures/j2d_nineslice24 ${yr_gputest_textures_OUTPUT_DIR}/j2d_nineslice24.ktx2"
            "stages none SPRITE_SHEET sprites/j2d_nineslice.sheet ${_gputest_dir}/sprites/j2d_nineslice.sheet.json"
            "stages none MATERIAL_2D stages/mats2d/nineslice_nearest.yrmat2d mats2d/nineslice_nearest.yrmat2d"
            "stages none STAGE stages/shape2d.yrstage shape2d.yrstage"
            "stages none STAGE stages/gradient2d.yrstage gradient2d.yrstage"
            "stages none STAGE stages/hl_lit.yrstage hl_lit.yrstage"
            "stages none STAGE stages/mask2d.yrstage mask2d.yrstage"
            "stages none TEXTURE textures/j2d_mask32 ${yr_gputest_textures_OUTPUT_DIR}/j2d_mask32.ktx2"
            "stages none TILE_MAP tilemaps/j2d_mask.tilemap ${_gputest_dir}/tilemaps/j2d_mask.tilemap.json"
            "stages none FONT fonts/j2d_bitmap_a ${_gputest_dir}/fonts/j2d_bitmap_a.yrfont"
            "stages none MATERIAL_2D stages/mats2d/nineslice_blended_nearest.yrmat2d mats2d/nineslice_blended_nearest.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/tile_blended_nearest.yrmat2d mats2d/tile_blended_nearest.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/text_gold.yrmat2d mats2d/text_gold.yrmat2d"
            "stages none TEXTURE textures/j2d_lit_albedo ${yr_gputest_textures_OUTPUT_DIR}/j2d_lit_albedo.ktx2"
            "stages none TEXTURE textures/j2d_lit_tilt ${yr_gputest_textures_OUTPUT_DIR}/j2d_lit_tilt.ktx2"
            "stages none TEXTURE textures/j2d_lit_ramp ${yr_gputest_textures_OUTPUT_DIR}/j2d_lit_ramp.ktx2"
            "stages none TEXTURE textures/j2d_lit_atlas ${yr_gputest_textures_OUTPUT_DIR}/j2d_lit_atlas.ktx2"
            "stages none TILE_SET tilemaps/j2d_lit.tileset ${_gputest_dir}/tilemaps/j2d_lit.tileset.json"
            "stages none TILE_MAP tilemaps/j2d_lit.tilemap ${_gputest_dir}/tilemaps/j2d_lit.tilemap.json"
            "stages none MATERIAL_2D stages/mats2d/lit_sprite_tilt.yrmat2d mats2d/lit_sprite_tilt.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/lit_sprite_ramp.yrmat2d mats2d/lit_sprite_ramp.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/lit_nineslice.yrmat2d mats2d/lit_nineslice.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/lit_tile.yrmat2d mats2d/lit_tile.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/lit_shape.yrmat2d mats2d/lit_shape.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/lit_polygon.yrmat2d mats2d/lit_polygon.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/lit_polyline.yrmat2d mats2d/lit_polyline.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/shape_pink.yrmat2d mats2d/shape_pink.yrmat2d"
            "stages none MATERIAL_2D stages/mats2d/sprite_veil.yrmat2d mats2d/sprite_veil.yrmat2d"
            "stages none TEXTURE textures/j2d_white16 ${yr_gputest_textures_OUTPUT_DIR}/j2d_white16.ktx2"
            "stages none TILE_SET tilemaps/j2d_scissor.tileset ${_gputest_dir}/tilemaps/j2d_scissor.tileset.json"
            "stages none TILE_MAP tilemaps/j2d_scissor.tilemap ${_gputest_dir}/tilemaps/j2d_scissor.tilemap.json"
            "stages none MATERIAL stages/mats/floor mats/floor.txt"
            "stages none MATERIAL stages/mats/red mats/red.txt"
            "stages none MATERIAL stages/mats/gold mats/gold.txt"
            "stages none MATERIAL stages/mats/glow mats/glow.txt"
            "stages none MATERIAL stages/mats/smooth mats/smooth.txt"
            "stages none MATERIAL stages/mats/custom mats/custom.txt"
            "stages none MATERIAL stages/mats/glass mats/glass.txt"
            "stages none MATERIAL stages/mats/gray mats/gray.txt"
            "stages none MATERIAL stages/mats/white_ds mats/white_ds.txt"
            "stages none MATERIAL stages/mats/ssr_r0 mats/ssr_r0.txt"
            "stages none MATERIAL stages/mats/ssr_r35 mats/ssr_r35.txt"
            "stages none MATERIAL stages/mats/ssr_r80 mats/ssr_r80.txt"
            "stages none MATERIAL stages/mats/black_ds mats/black_ds.txt"
            "stages none MATERIAL stages/mats/gray50_ds mats/gray50_ds.txt"
            "stages none MATERIAL stages/mats/gray80_ds mats/gray80_ds.txt"
            "stages none MATERIAL stages/mats/glow_dim mats/glow_dim.txt"
            "stages none MATERIAL stages/mats/smooth_r40 mats/smooth_r40.txt"
            "stages none MATERIAL stages/mats/glass_cyan mats/glass_cyan.txt"
            "stages none MATERIAL stages/mats/metal_ds mats/metal_ds.txt"
            "stages none MATERIAL stages/mats/matte_ds mats/matte_ds.txt"
            "stages none MATERIAL stages/mats/glass_ds mats/glass_ds.txt"
    )
    # script 블록(spec-37 JIe): 굽기 단위 gputest(tests/gpu/scripts) — 앱마다 같은 산출을 함께 씀(대상 이름 yerm_gputest)
    _yr_hard_scripts(yerm_gputest _gputest_yrs_sources _gputest_yrs_includes _gputest_yrs_target PROJECT ${_gputest_dir}/scripts/project.yrproject)
    foreach(b ${YR_BACKENDS})
        set(app yerm_gputest_${b})
        if(YR_PLATFORM STREQUAL "android")
            add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_gputest_sources} ${_gputest_headers} ${_gputest_yrs_sources})
            # yr_add_backend 와 같은 까닭(GameActivity JNI 진입점을 끌어옴)
            target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
        else()
            add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_gputest_sources} ${_gputest_headers} ${_gputest_yrs_sources})
        endif()
        target_include_directories(${app} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${_gputest_yrs_includes})   # 생성 코드는 "core/..." 꼴(src 기준)
        if(_gputest_yrs_target)
            add_dependencies(${app} ${_gputest_yrs_target})
        endif()
        get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
        get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
        target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
        if(_app_link_options)
            target_link_options(${app} PRIVATE ${_app_link_options})
        endif()
        target_compile_definitions(${app} PRIVATE YR_GPU_TEST)
        target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
        set_target_properties(${app} PROPERTIES FOLDER "test")
        yr_target_shaders(${app} yr_test_shaders ${b})
        yr_target_shaders(${app} yr_scene_shaders ${b})
        yr_target_shaders(${app} yr_sprite_shaders ${b})
        yr_target_shaders(${app} yr_ui_shaders ${b})
        yr_target_shaders(${app} yr_gputest_shaders ${b})
        yr_target_pack(${app} yr_gputest_ktx2)
        yr_target_pack(${app} yr_gputest_ui)
        yr_target_pack(${app} yr_gputest_textarea)
        yr_target_pack(${app} yr_gputest_spriteanim)
        if(YERM_EFFECT)
            yr_target_pack(${app} effects_pack)
        endif()
        yr_target_pack(${app} yr_gputest_tilemap)
        yr_target_pack(${app} yr_gputest_mesh)
        yr_target_pack(${app} yr_gputest_stages)
        if(YERM_PHYSICS2D)
            yr_target_pack(${app} platformer)
        endif()
        if(YERM_PHYSICS3D)
            yr_target_pack(${app} room3d)
        endif()
        if(YERM_GLTF_IMPORT)
            yr_target_pack(${app} yr_gputest_gltfsrc)
        endif()
        if(YR_PLATFORM STREQUAL "web")
            yr_web_app(${app})
        else()
            yr_target_assets(${app})
        endif()
    endforeach()
endif()

# 대기 꼴 시험 앱 yerm_gputest_wait_<b>(spec-49 EL4): 같은 틀(yr_gputest·잠금·요약 줄·플랫폼 배관)을 대기 꼴(yr_wait_loop_app)로 지어
# 대기 블록(block_waitloop)만 둡니다(yr_gputest_blocks.cpp 의 YR_WAIT_LOOP 표). 루프 꼴은 앱마다 빌드 때 정하므로 늘 도는 시험 앱과 따로입니다.
# PC·웹은 늘 만들고, android 는 gradle -Pyrgputestwait 가 넘기는 YERM_GPU_TEST_WAIT_APP 일 때만. 동적 꼴은 받지 않습니다.
option(YERM_GPU_TEST_WAIT_APP "android: 대기 꼴 시험 앱 yerm_gputest_wait_<b> 를 만듭니다(gradle -Pyrgputestwait)." OFF)
if((NOT YR_PLATFORM STREQUAL "android" OR YERM_GPU_TEST_WAIT_APP) AND NOT YR_ENGINE_DYNAMIC AND YERM_ENGINE_TARGETS)
    get_filename_component(_gputest_wait_dir ${CMAKE_CURRENT_SOURCE_DIR}/../tests/gpu ABSOLUTE)
    set(_gputest_wait_sources
        ${_gputest_wait_dir}/yr_gputest.cpp
        ${_gputest_wait_dir}/yr_gputest_blocks.cpp
        ${_gputest_wait_dir}/yr_gputest_lock.cpp
        ${_gputest_wait_dir}/yr_gputest_stb.cpp
        ${_gputest_wait_dir}/block_waitloop.cpp)
    if(MSVC)
        set_property(SOURCE ${_gputest_wait_sources} APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    endif()
    # 대기 블록은 진짜 OS 입력을 넣으려 창의 네이티브 핸들(HWND·android_app)을 봅니다(yr_gui_internal.h) — 이 파일에만 내부 표지.
    set_property(SOURCE ${_gputest_wait_dir}/block_waitloop.cpp APPEND PROPERTY COMPILE_DEFINITIONS YR_INTERNAL)
    foreach(b ${YR_BACKENDS})
        set(app yerm_gputest_wait_${b})
        if(YR_PLATFORM STREQUAL "android")
            add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_gputest_wait_sources})
            target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
        else()
            add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES} ${_gputest_wait_sources})
        endif()
        target_include_directories(${app} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        get_property(_app_link TARGET yr_gfx_${b} PROPERTY YR_APP_LINK)
        get_property(_app_link_options TARGET yr_gfx_${b} PROPERTY YR_APP_LINK_OPTIONS)
        target_link_libraries(${app} PRIVATE yr_gfx_${b} ${YR_PLATFORM_LINK} ${_app_link})
        if(_app_link_options)
            target_link_options(${app} PRIVATE ${_app_link_options})
        endif()
        target_compile_definitions(${app} PRIVATE YR_GPU_TEST)
        yr_wait_loop_app(${app})
        target_include_directories(${app} SYSTEM PRIVATE ${YR_EXTERNALS_DIR}/stb)
        set_target_properties(${app} PROPERTIES FOLDER "test")
        yr_target_shaders(${app} yr_test_shaders ${b})
        yr_target_shaders(${app} yr_scene_shaders ${b})
        yr_target_shaders(${app} yr_sprite_shaders ${b})
        yr_target_shaders(${app} yr_ui_shaders ${b})
        if(YR_PLATFORM STREQUAL "web")
            yr_web_app(${app})
        else()
            yr_target_assets(${app})
        endif()
    endforeach()
endif()

# ------------------------------------------------------------------ 라이팅 실험장 (spec-27, 모든 플랫폼 — 손 앱)
# GPU 측정 모듈(spec-29 GT ①·②a·②b): win DLL 하나(Vulkan·D3D11·D3D12·GL)(실행 파일 옆 — 같은 출력 폴더), android .so 하나
# (Vulkan·GLES — APK 에 앱 .so 와 함께, gradle 이 대상에 넣음), 엔진·그래픽스 라이브러리에 링크하지 않음.
# 엔진이 그래픽스 초기화 전에 올립니다. 백엔드 라이브러리가 기다리게 해 앱을 지으면 함께 지어짐(웹은 정적 연결 — 아래, linux 는 아직).
if(NOT YERM_GPU_PROFILE STREQUAL "OFF" AND (YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "android"))
    add_library(yr_gpuprofile SHARED
        ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile.cpp
        ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_vulkan.cpp
        ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_select.cpp
        ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_clock.cpp
        ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile.h
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_gpu_profile_abi.h)
    if(YR_PLATFORM STREQUAL "windows")
        target_sources(yr_gpuprofile PRIVATE
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_d3d11.cpp
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_d3d12.cpp
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_gl.cpp)
    else()
        target_sources(yr_gpuprofile PRIVATE ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_gles.cpp)
    endif()
    target_link_libraries(yr_gpuprofile PRIVATE yr_common)
    set_target_properties(yr_gpuprofile PROPERTIES FOLDER "engine")
    foreach(b ${YR_BACKENDS})
        if(TARGET yr_gfx_${b})
            add_dependencies(yr_gfx_${b} yr_gpuprofile)
        endif()
    endforeach()
elseif(NOT YERM_GPU_PROFILE STREQUAL "OFF" AND YR_PLATFORM STREQUAL "web")
    # 웹(spec-29 GT ②c): 모듈을 앱에 정적 연결 — 백엔드마다 따로(WebGPU 쪽이 wgpu 를 부르므로 WebGL 앱에 끌려 들어가지 않게).
    # 엔진(yr_gpu_profile.cpp)이 yrGpuProfileEntry 를 바로 부름.
    foreach(b webgl webgpu)
        if(NOT TARGET yr_gfx_${b})
            continue()
        endif()
        string(TOUPPER ${b} _B)
        add_library(yr_gpuprofile_${b} STATIC
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile.cpp
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_select.cpp
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_clock.cpp
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile_${b}.cpp
            ${CMAKE_CURRENT_LIST_DIR}/gpuprofile/yr_gpuprofile.h
            ${CMAKE_CURRENT_LIST_DIR}/core/yr_gpu_profile_abi.h)
        target_compile_definitions(yr_gpuprofile_${b} PRIVATE YR_GPUPROFILE_${_B})
        target_link_libraries(yr_gpuprofile_${b} PRIVATE yr_common)
        if(b STREQUAL "webgpu")
            target_link_libraries(yr_gpuprofile_${b} PRIVATE yr::emdawnwebgpu)
        endif()
        set_target_properties(yr_gpuprofile_${b} PROPERTIES FOLDER "engine")
        target_link_libraries(yr_gfx_${b} PUBLIC yr_gpuprofile_${b})
    endforeach()
endif()

# 프레임 캡처 모듈(spec-65 FC): win DLL 하나(실행 파일 옆 — 같은 출력 폴더), android .so 하나(APK 에 앱 .so 와 함께 — gradle 이 대상에 넣음), 웹은 백엔드마다 정적 연결. 백엔드를 모르므로 소스는 하나이고,
# 엔진에 링크하지 않아 DLL·.so 는 쓰는 엔진 소스(JSON·배열)를 함께 짓습니다. linux 는 아직.
if(NOT YERM_GPU_CAPTURE STREQUAL "OFF" AND (YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "android"))
    add_library(yr_gpucapture SHARED
        ${CMAKE_CURRENT_LIST_DIR}/gpucapture/yr_gpucapture.cpp
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_gpu_capture_abi.h
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_json.cpp
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_string.cpp
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_array.cpp
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_hash_map.cpp
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_log.cpp
        ${CMAKE_CURRENT_LIST_DIR}/core/yr_published.cpp)
    target_link_libraries(yr_gpucapture PRIVATE yr_common)
    if(YR_PLATFORM STREQUAL "android")
        target_link_libraries(yr_gpucapture PRIVATE ${YR_ANDROID_LOG})   # yr_log.cpp
    endif()
    set_target_properties(yr_gpucapture PROPERTIES FOLDER "engine")
    foreach(b ${YR_BACKENDS})
        if(TARGET yr_gfx_${b})
            add_dependencies(yr_gfx_${b} yr_gpucapture)
        endif()
    endforeach()
elseif(NOT YERM_GPU_CAPTURE STREQUAL "OFF" AND YR_PLATFORM STREQUAL "web")
    foreach(b webgl webgpu)
        if(NOT TARGET yr_gfx_${b})
            continue()
        endif()
        add_library(yr_gpucapture_${b} STATIC
            ${CMAKE_CURRENT_LIST_DIR}/gpucapture/yr_gpucapture.cpp
            ${CMAKE_CURRENT_LIST_DIR}/core/yr_gpu_capture_abi.h)
        target_link_libraries(yr_gpucapture_${b} PRIVATE yr_common)
        set_target_properties(yr_gpucapture_${b} PROPERTIES FOLDER "engine")
        target_link_libraries(yr_gfx_${b} PUBLIC yr_gpucapture_${b})
    endforeach()
endif()

# 샘플·저작도구는 엔진을 최상위로 지을 때만(spec-50 SM 축 2 — 서브모듈 꼴은 YERM_ENGINE_TARGETS OFF)
if(NOT YERM_ENGINE_TARGETS)
    return()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../samples/lightlab/lightlab.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/vectrace/vectrace.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/linewarp/linewarp.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/waitclock/waitclock.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/platformer/platformer.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/room3d/room3d.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/min2d/min2d.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/effects/effects.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../samples/hairboard/hairboard.cmake)

# ------------------------------------------------------------------ 저작도구 우로보로스 (spec-17 T1, Windows 만 — 축 11)
# 툴 화면이 장의 LIT 항목을 그리므로 2D 라이트 모듈이, 해석 단위를 싣고 묶어 서명하므로 스크립트 해석 실행 모듈이 있어야 함(spec-61). 게임 내보내기(YERM_EXPORT_CODE)는 툴 대상 없이
# 게임 exe 만 만들므로 모듈과 상관없이 들어감.
if(YR_PLATFORM STREQUAL "windows" AND ((YERM_LIGHT2D AND YERM_SCRIPT_RUNTIME) OR YERM_EXPORT_CODE))
    include(${CMAKE_CURRENT_LIST_DIR}/../tool/ouroboros/ouroboros.cmake)
elseif(YR_PLATFORM STREQUAL "windows")
    message(STATUS "YERM_LIGHT2D 나 YERM_SCRIPT_RUNTIME 이 꺼져 있어 저작도구 ouroboros 대상을 만들지 않습니다")
endif()
