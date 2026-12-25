# externals를 IMPORTED / 일반 타겟으로 감싸서, 사용처가 경로를 몰라도 되게 합니다.
# target_link_directories + 라이브러리 이름 조합은 쓰지 않습니다. 파일이 없어도
# 구성 시점에는 조용히 넘어가고 링크 단계에서야 터지기 때문입니다.

# ---------------------------------------------------------------- glfw (windows / linux)
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
    add_subdirectory(${YR_EXTERNALS_DIR}/glfw ${CMAKE_BINARY_DIR}/externals/glfw EXCLUDE_FROM_ALL)
    foreach(t glfw update_mappings)
        if(TARGET ${t})
            set_target_properties(${t} PROPERTIES FOLDER "externals/glfw")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------- glad (데스크톱 OpenGL 로더)
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
    add_library(yr_glad STATIC ${YR_EXTERNALS_DIR}/glad/glad.c)
    # glad.c가 <glad/glad.h>를 찾으므로 externals/ 자체가 인클루드 루트가 됩니다.
    target_include_directories(yr_glad PRIVATE ${YR_EXTERNALS_DIR})
    target_link_libraries(yr_glad PUBLIC ${CMAKE_DL_LIBS})
    set_target_properties(yr_glad PROPERTIES FOLDER "externals")
    add_library(yr::glad ALIAS yr_glad)
endif()

# ---------------------------------------------------------------- miniaudio + stb_vorbis (전 플랫폼, YERM_AUDIO)
# 구현부는 miniaudio_impl.c 하나에 모읍니다. stb_vorbis 는 miniaudio 의 ogg 디코더로도 쓰이고,
# 우리 쪽에서 직접 부를 때는 STB_VORBIS_HEADER_ONLY 로 <stb/stb_vorbis.c> 를 넣습니다.
# 설정 매크로는 miniaudio.h 를 넣는 모든 곳에서 같아야 하므로 PUBLIC 입니다.
#   MA_NO_ENGINE, MA_NO_RESOURCE_MANAGER  노드 그래프를 우리가 직접 돌리므로 엔진은 쓰지 않음
if(YERM_AUDIO)
add_library(yr_miniaudio STATIC ${YR_EXTERNALS_DIR}/miniaudio/miniaudio_impl.c)
target_include_directories(yr_miniaudio PUBLIC ${YR_EXTERNALS_DIR})
target_compile_definitions(yr_miniaudio PUBLIC MA_NO_ENGINE MA_NO_RESOURCE_MANAGER)
if(MSVC)
    target_compile_options(yr_miniaudio PRIVATE /utf-8)
else()
    # stb_vorbis.c 원본의 포인터 비교 경고(clang). 원본은 고치지 않습니다.
    target_compile_options(yr_miniaudio PRIVATE -Wno-tautological-compare)
endif()
if(YR_PLATFORM STREQUAL "linux")
    find_package(Threads REQUIRED)
    target_link_libraries(yr_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
set_target_properties(yr_miniaudio PROPERTIES FOLDER "externals")
add_library(yr::miniaudio ALIAS yr_miniaudio)
endif()

# ---------------------------------------------------------------- D3D12MA (windows, D3D12 백엔드)
# D3D12MemoryAllocator v3.2.0(GPUOpen). Vulkan 의 VMA 와 같은 자리입니다. 구현부가 cpp 하나라 정적 라이브러리로 묶습니다.
if(YR_PLATFORM STREQUAL "windows")
    add_library(yr_d3d12ma STATIC ${YR_EXTERNALS_DIR}/d3d12ma/D3D12MemAlloc.cpp)
    target_include_directories(yr_d3d12ma PUBLIC ${YR_EXTERNALS_DIR})
    target_link_libraries(yr_d3d12ma PUBLIC d3d12 dxgi)
    set_target_properties(yr_d3d12ma PROPERTIES FOLDER "externals")
    add_library(yr::d3d12ma ALIAS yr_d3d12ma)
endif()

# ---------------------------------------------------------------- basisu 변환기 (전 플랫폼, YERM_TEXTURE_TRANSCODE)
# Basis Universal v2_50(Binomial LLC, Apache-2.0, NOTICE 함께)의 transcoder/ 만 둡니다. 인코더는 굽는 도구(H3) 몫입니다.
# KTX2 는 끕니다(zstd 를 들이지 않음, 글꼴 페이지는 .basis 그대로 — yr_font_format.h). 엔진이 내지 않는 대상(PVRTC·ATC·FXT1)도 끕니다.
# KTX2 두 매크로는 헤더도 보므로 PUBLIC, 나머지는 구현부만 보므로 PRIVATE 입니다. 원본은 고치지 않고 경고는 끕니다.
if(YERM_TEXTURE_TRANSCODE)
add_library(yr_basisu STATIC ${YR_EXTERNALS_DIR}/basisu/transcoder/basisu_transcoder.cpp)
target_include_directories(yr_basisu PUBLIC ${YR_EXTERNALS_DIR})
target_compile_definitions(yr_basisu PUBLIC BASISD_SUPPORT_KTX2=0 BASISD_SUPPORT_KTX2_ZSTD=0
    PRIVATE BASISD_SUPPORT_PVRTC1=0 BASISD_SUPPORT_PVRTC2=0 BASISD_SUPPORT_ATC=0 BASISD_SUPPORT_FXT1=0)
if(MSVC)
    target_compile_options(yr_basisu PRIVATE /utf-8 /W0 /EHs-c-)
    target_compile_definitions(yr_basisu PRIVATE _HAS_EXCEPTIONS=0)   # 엔진과 같게(예외 없음)
else()
    target_compile_options(yr_basisu PRIVATE -w -fno-exceptions)
endif()
set_target_properties(yr_basisu PROPERTIES FOLDER "externals")
add_library(yr::basisu ALIAS yr_basisu)
endif()

# ---------------------------------------------------------------- zstd 풀기 (전 플랫폼)
# zstd v1.5.7(Meta, BSD, 릴리스 tar.gz 를 내려받아 lib/ 의 common·compress·decompress 와 머리 셋만 둠). 런타임은 풀기만 빌드하고
# 압축(compress/)은 굽는 도구(tools/yr_pack) 몫입니다. 애셋 팩의 zstd 영역을 풀고, K5 에서 basisu 의 KTX2 zstd 풀기도 이것을 씁니다.
#   ZSTD_DISABLE_ASM      huf_decompress_amd64.S 를 쓰지 않음(MSVC 는 원래 안 씀, 다른 컴파일러도 C 경로 하나로)
#   ZSTD_LEGACY_SUPPORT=0 옛 형식(v0.x) 풀기 없음
# 쓰는 곳은 <zstd/zstd.h> 로 넣습니다(externals/ 가 인클루드 루트). 원본은 고치지 않고 경고는 끕니다.
set(_zstd ${YR_EXTERNALS_DIR}/zstd)
add_library(yr_zstd STATIC
    ${_zstd}/common/debug.c
    ${_zstd}/common/entropy_common.c
    ${_zstd}/common/error_private.c
    ${_zstd}/common/fse_decompress.c
    ${_zstd}/common/xxhash.c
    ${_zstd}/common/zstd_common.c
    ${_zstd}/decompress/huf_decompress.c
    ${_zstd}/decompress/zstd_ddict.c
    ${_zstd}/decompress/zstd_decompress.c
    ${_zstd}/decompress/zstd_decompress_block.c
)
target_include_directories(yr_zstd PUBLIC ${YR_EXTERNALS_DIR})
target_compile_definitions(yr_zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0)
if(MSVC)
    target_compile_options(yr_zstd PRIVATE /W0)
else()
    target_compile_options(yr_zstd PRIVATE -w)
endif()
set_target_properties(yr_zstd PROPERTIES FOLDER "externals")
add_library(yr::zstd ALIAS yr_zstd)

# ---------------------------------------------------------------- LZ4 풀기 (전 플랫폼)
# LZ4 v1.10.0(Yann Collet, BSD-2, 릴리스 tar.gz 의 lib/ 에서 lz4.c·lz4.h·lz4hc.c·lz4hc.h). 런타임은 lz4.c(블록 형식) 하나이고
# 풀기만 부릅니다(압축 함수는 같은 파일에 있지만 링크에서 빠짐). lz4hc 는 굽는 도구 몫입니다. 쓰는 곳은 <lz4/lz4.h>.
add_library(yr_lz4 STATIC ${YR_EXTERNALS_DIR}/lz4/lz4.c)
target_include_directories(yr_lz4 PUBLIC ${YR_EXTERNALS_DIR})
if(MSVC)
    target_compile_options(yr_lz4 PRIVATE /W0)
else()
    target_compile_options(yr_lz4 PRIVATE -w)
endif()
set_target_properties(yr_lz4 PROPERTIES FOLDER "externals")
add_library(yr::lz4 ALIAS yr_lz4)

# ---------------------------------------------------------------- meshoptimizer·mikktspace (glTF 가져오기, YERM_GLTF_IMPORT)
# meshoptimizer v1.3(Arseny Kapoulkine, MIT, src/*.cpp)·mikktspace 3e895b4(Morten S. Mikkelsen, zlib 꼴, master 최신 — 릴리스 없음).
# 굽기 도구(tools/yr_gltf)와 같은 원본입니다. 엔진 모듈 src/scene/yr_gltf_import 가 양자화·정점 다시 잇기·접선에 씁니다
# (cgltf 는 헤더 하나라 그 .cpp 에서 구현). 원본은 고치지 않고 경고는 끕니다.
if(YERM_GLTF_IMPORT)
    file(GLOB _meshopt_sources ${YR_EXTERNALS_DIR}/meshoptimizer/*.cpp)
    add_library(yr_meshopt STATIC ${_meshopt_sources})
    add_library(yr_mikk STATIC ${YR_EXTERNALS_DIR}/mikktspace/mikktspace.c)
    foreach(t yr_meshopt yr_mikk)
        if(MSVC)
            target_compile_options(${t} PRIVATE /W0)
        else()
            target_compile_options(${t} PRIVATE -w)
        endif()
        set_target_properties(${t} PROPERTIES FOLDER "externals")
        # 런타임 굽기가 도구(MSVC — 합치지 않음)와 같은 바이트를 내야 함(gpu/gltfimport): clang·gcc 의 기본 FMA 합침(-ffp-contract=on)이면
        # arm64 에서 접선을 만드는 sphere 의 바이트가 다름(S23, 2026-12-22 — 끄면 같음, 어긋난 칸은 MikkTSpace 접선으로 추정). 원본은 고치지 않음.
        if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                target_compile_options(${t} PRIVATE /clang:-ffp-contract=off)
            else()
                target_compile_options(${t} PRIVATE -ffp-contract=off)
            endif()
        endif()
    endforeach()
    if(MSVC)
        target_compile_options(yr_meshopt PRIVATE /EHs-c-)
        target_compile_definitions(yr_meshopt PRIVATE _HAS_EXCEPTIONS=0)   # 엔진과 같게(예외 없음)
    else()
        target_compile_options(yr_meshopt PRIVATE -fno-exceptions)
    endif()
    add_library(yr::meshopt ALIAS yr_meshopt)
    add_library(yr::mikk ALIAS yr_mikk)
endif()

# ---------------------------------------------------------------- Monocypher (전 플랫폼)
# Monocypher 4.0.3(Loup Vaillant, BSD-2 / CC0, monocypher.org 릴리스의 src/ 와 src/optional/ 의 ed25519). 해석 단위 원본 묶음의
# Ed25519 서명(spec-51 JR5d) 만 부릅니다. 쓰는 곳은 <monocypher/monocypher-ed25519.h>.
if(YERM_SCRIPT_RUNTIME)
    add_library(yr_monocypher STATIC ${YR_EXTERNALS_DIR}/monocypher/monocypher.c ${YR_EXTERNALS_DIR}/monocypher/monocypher-ed25519.c)
    target_include_directories(yr_monocypher PUBLIC ${YR_EXTERNALS_DIR})
    if(MSVC)
        target_compile_options(yr_monocypher PRIVATE /W0)
    else()
        target_compile_options(yr_monocypher PRIVATE -w)
    endif()
    set_target_properties(yr_monocypher PROPERTIES FOLDER "externals")
    add_library(yr::monocypher ALIAS yr_monocypher)
endif()

# ---------------------------------------------------------------- Box2D (2D 물리, YERM_PHYSICS2D)
# Box2D v3.2.0(Erin Catto, MIT, github.com/erincatto/box2d 태그 v3.2.0 의 include/·src/·LICENSE·CMakeLists.txt).
# 원본의 CMakeLists 를 그대로 add_subdirectory 합니다(최상위가 아니면 샘플·시험·벤치·pthreads 는 원본이 스스로 끔).
# SIMD 는 원본 그대로: x64 SSE2 + AVX2 런타임 디스패치, arm64 NEON, 웹 wasm SIMD128(SSE2 길) — 웹에서 YERM_WEB_SIMD 를 끄면 스칼라.
# 원본이 디렉터리 범위로 -ffp-contract=off(결정성)를 겁니다. 원본은 고치지 않습니다.
if(YERM_PHYSICS2D)
    if(YR_PLATFORM STREQUAL "web" AND NOT YERM_WEB_SIMD)
        set(BOX2D_DISABLE_SIMD ON CACHE BOOL "" FORCE)
    endif()
    add_subdirectory(${YR_EXTERNALS_DIR}/box2d ${CMAKE_BINARY_DIR}/externals/box2d EXCLUDE_FROM_ALL)
    if(MSVC)
        # 원본 소스는 BOM 없는 UTF-8(island.c·timer.c 의 주석 글자) — 시스템 코드 페이지로 읽지 않게(C4819)
        target_compile_options(box2d PRIVATE /utf-8)
    endif()
    # 월드 자리는 정적 배열(하나 약 2.8 KB): 원본 기본 128 이면 물리를 안 쓰는 앱에도 349 KB 가 남아 16 으로 줄임(spec-61).
    # constants.h 가 #ifndef 로 열어 둔 정의라 원본은 그대로. 공개 헤더의 값이라 PUBLIC.
    target_compile_definitions(box2d PUBLIC B2_MAX_WORLDS=16)
    set_target_properties(box2d PROPERTIES FOLDER "externals")
    add_library(yr::box2d ALIAS box2d)
endif()

# ---------------------------------------------------------------- Jolt (3D 물리, YERM_PHYSICS3D)
# Jolt Physics v5.7.0(Jorrit Rouwe, MIT, github.com/jrouwe/JoltPhysics 태그 v5.7.0 = 커밋 cf16769b 의 Jolt/·Build/·LICENSE).
# 원본의 Build/CMakeLists.txt 를 그대로 add_subdirectory 합니다(최상위가 아니면 시험·샘플·뷰어는 원본이 스스로 끔). 원본은 고치지 않습니다.
# 원본 옵션 이름(USE_AVX 등)이 엔진 쪽 변수와 섞이지 않게 함수 범위에서 정합니다(CMP0077: 보통 변수가 option() 을 이김).
#   결정성: CROSS_PLATFORM_DETERMINISTIC 켬(spec-59 축 10 — FMA 끔, clang 은 원본이 -ffp-contract=off).
#   SIMD: x64 SSE4.2 기준(AVX·AVX2·F16C·LZCNT·TZCNT·FMA 끔, spec-59 축 1). arm64 NEON, 웹 wasm SIMD(YERM_WEB_SIMD 끄면 스칼라).
#     MSVC + Ninja 면 원본이 CMAKE_VS_PLATFORM_NAME 을 못 보아 SSE4 정의를 안 내므로 PUBLIC 정의로 같게 맞춥니다(MSVC 는 /arch 없이 SSE4 intrinsic).
#   배정밀도 끔, 예외 끔(원본 기본), RTTI 켬(엔진과 같게 — 엔진이 Jolt 클래스를 상속해, 끄면 clang 계열(웹·android)에서 부모 typeinfo 가 없어 링크 안 됨),
#   단언은 원본 기본(Debug 에만 JPH_DEBUG), 경고를 오류로 보기 끔, IPO 끔,
#   GPU 연산(헤어 — DX12·VK·MTL·CPU compute) 끔, 설치 타깃 끔, MSVC 런타임은 엔진 것을 따름(CMAKE_MSVC_RUNTIME_LIBRARY).
#   Jolt 프로파일러·ObjectStream(직렬화) 끔, 디버그 렌더러는 모든 구성에 켬(spec-59 축 11 — DebugDraw3D 로 넘김, 맥락 함수로 켜고 끔).
#   ObjectLayer 64 비트(ObjectLayerPairFilterMask: category 32 + mask 32, spec-59 축 4 — 2D 와 같은 uint32 category·mask).
function(_yr_add_jolt)
    set(CROSS_PLATFORM_DETERMINISTIC ON)
    set(DOUBLE_PRECISION OFF)
    set(OBJECT_LAYER_BITS 64 CACHE STRING "" FORCE)   # 원본이 CACHE 로 정함(CMP0126 OLD 라 보통 변수가 지워짐)
    set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
    set(DEBUG_RENDERER_IN_DISTRIBUTION ON)   # 모든 구성(RelWithDebInfo·MinSizeRel 포함)
    set(ENABLE_OBJECT_STREAM OFF)
    set(USE_SSE4_1 ON)
    set(USE_SSE4_2 ON)
    set(USE_AVX OFF)
    set(USE_AVX2 OFF)
    set(USE_AVX512 OFF)
    set(USE_LZCNT OFF)
    set(USE_TZCNT OFF)
    set(USE_F16C OFF)
    set(USE_FMADD OFF)
    if(YR_PLATFORM STREQUAL "web" AND YERM_WEB_SIMD)
        set(USE_WASM_SIMD ON)
    else()
        set(USE_WASM_SIMD OFF)
    endif()
    set(CPP_EXCEPTIONS_ENABLED OFF)
    set(CPP_RTTI_ENABLED ON)
    set(ENABLE_ALL_WARNINGS OFF)
    set(INTERPROCEDURAL_OPTIMIZATION OFF)
    set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF)
    set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF)
    set(GENERATE_DEBUG_SYMBOLS OFF)
    set(OVERRIDE_CXX_FLAGS OFF)
    set(ENABLE_INSTALL OFF)
    set(JPH_BUILD_SHARED_LIBS OFF)
    set(JPH_USE_DX12 OFF)
    set(JPH_USE_VK OFF)
    set(JPH_USE_MTL OFF)
    set(JPH_USE_CPU_COMPUTE OFF)
    add_subdirectory(${YR_EXTERNALS_DIR}/jolt/Build ${CMAKE_BINARY_DIR}/externals/jolt EXCLUDE_FROM_ALL)
    if(MSVC AND NOT CMAKE_VS_PLATFORM_NAME AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
        target_compile_definitions(Jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)
    endif()
    if(MSVC)
        target_compile_options(Jolt PRIVATE /utf-8)
    endif()
    if(YR_PLATFORM STREQUAL "web")
        # 스텝이 emscripten 기본 스택(64 KB)을 넘침. 원본의 웹 시험·예제와 같은 1 MB. Jolt 를 링크하는 앱에만 붙음.
        target_link_options(Jolt INTERFACE "SHELL:-s STACK_SIZE=1048576")
    endif()
    set_target_properties(Jolt PROPERTIES FOLDER "externals")
endfunction()
if(YERM_PHYSICS3D)
    _yr_add_jolt()
    add_library(yr::jolt ALIAS Jolt)
endif()

# ---------------------------------------------------------------- vulkan
# 헤더는 항상 벤더링된 것을 씁니다(버전 고정). 로더는 플랫폼마다 다릅니다.
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux" OR YR_PLATFORM STREQUAL "android")
    add_library(yr_vulkan INTERFACE)

    if(YR_PLATFORM STREQUAL "windows")
        set(_vk_lib ${YR_EXTERNALS_DIR}/vulkan/vulkan-1.lib)
        if(NOT EXISTS ${_vk_lib})
            message(FATAL_ERROR "vulkan 임포트 라이브러리를 찾을 수 없습니다: ${_vk_lib}")
        endif()
        add_library(yr_vulkan_loader UNKNOWN IMPORTED)
        set_target_properties(yr_vulkan_loader PROPERTIES IMPORTED_LOCATION ${_vk_lib})
        target_link_libraries(yr_vulkan INTERFACE yr_vulkan_loader)
        target_compile_definitions(yr_vulkan INTERFACE VK_USE_PLATFORM_WIN32_KHR)

    elseif(YR_PLATFORM STREQUAL "linux")
        # 시스템 로더를 우선 사용하고, 없으면 벤더링된 것으로 떨어집니다.
        find_library(YR_VULKAN_LOADER NAMES vulkan)
        if(NOT YR_VULKAN_LOADER)
            set(YR_VULKAN_LOADER ${YR_EXTERNALS_DIR}/vulkan/libvulkan.so CACHE FILEPATH "" FORCE)
            message(STATUS "[yerm] 시스템 vulkan 로더 없음. 벤더링된 libvulkan.so를 사용합니다.")
        endif()
        add_library(yr_vulkan_loader UNKNOWN IMPORTED)
        set_target_properties(yr_vulkan_loader PROPERTIES IMPORTED_LOCATION ${YR_VULKAN_LOADER})
        target_link_libraries(yr_vulkan INTERFACE yr_vulkan_loader)
        target_compile_definitions(yr_vulkan INTERFACE VK_USE_PLATFORM_XLIB_KHR)

    else() # android: 로더는 NDK가 제공합니다.
        target_link_libraries(yr_vulkan INTERFACE vulkan)
        target_compile_definitions(yr_vulkan INTERFACE VK_USE_PLATFORM_ANDROID_KHR)
    endif()

    add_library(yr::vulkan ALIAS yr_vulkan)
endif()

# ---------------------------------------------------------------- webgpu (web)
if(YR_PLATFORM STREQUAL "web")
    # Dawn이 제공하는 emscripten 포트. 표준 webgpu.h(webgpu-native 헤더)를 구현하므로
    # 나중에 데스크톱 WebGPU 백엔드를 붙여도 같은 C API를 씁니다.
    # 포트 플래그는 컴파일과 링크 양쪽에 필요합니다. INTERFACE 타겟으로 묶어 두면
    # 이것을 링크하는 정적 라이브러리와 그 소비자인 실행 파일에 각각 전파됩니다.
    add_library(yr_emdawnwebgpu INTERFACE)
    target_compile_options(yr_emdawnwebgpu INTERFACE --use-port=emdawnwebgpu)
    target_link_options(yr_emdawnwebgpu INTERFACE --use-port=emdawnwebgpu)
    add_library(yr::emdawnwebgpu ALIAS yr_emdawnwebgpu)
endif()
