# 플랫폼 판별과 전 타겟 공통 컴파일 설정.
#
# 여기서 만드는 yr_common은 INTERFACE 타겟이므로, 이것을 링크하는 모든 타겟이
# 같은 표준/경고/인클루드 경로를 받습니다. 디렉터리 수준 add_compile_*()는
# "타겟 생성 시점"에 스냅샷되어 순서에 따라 조용히 누락되므로 쓰지 않습니다.

if(EMSCRIPTEN)
    set(YR_PLATFORM "web")
elseif(ANDROID)
    set(YR_PLATFORM "android")
elseif(WIN32)
    set(YR_PLATFORM "windows")
elseif(UNIX AND NOT APPLE)
    set(YR_PLATFORM "linux")
else()
    message(FATAL_ERROR "지원하지 않는 플랫폼입니다: ${CMAKE_SYSTEM_NAME}")
endif()

string(TOUPPER ${YR_PLATFORM} YR_PLATFORM_UPPER)
message(STATUS "[yerm] platform  : ${YR_PLATFORM}")
message(STATUS "[yerm] generator : ${CMAKE_GENERATOR}")
if(YR_MULTI_CONFIG)
    message(STATUS "[yerm] configs   : ${CMAKE_CONFIGURATION_TYPES}")
else()
    message(STATUS "[yerm] config    : ${CMAKE_BUILD_TYPE}")
endif()

# 동적 꼴(YERM_ENGINE_DLL, spec-17 T5)은 Windows 만. 그 밖의 플랫폼은 선택을 무시하고 늘 정적입니다.
set(YR_ENGINE_DYNAMIC OFF)
if(YERM_ENGINE_DLL AND YR_PLATFORM STREQUAL "windows")
    set(YR_ENGINE_DYNAMIC ON)
    message(STATUS "[yerm] engine    : dll (yerm_engine_<backend>)")
endif()

if(MSVC)
    # CMP0091 NEW 전제. 이 변수는 디렉터리 범위를 타고 내려가므로, externals 를
    # add_subdirectory 하기 전에 설정해야 glfw 같은 하위 프로젝트까지 함께 적용됩니다.
    #
    # glfw 3.3 은 자체적으로 CMAKE_C_FLAGS 의 "/MD" 를 "/MT" 로 치환하는데,
    # CMP0091 NEW 에서는 CMake 가 애초에 플래그에 /MD 를 넣지 않으므로 그 치환이
    # 아무 일도 하지 않습니다. 그래서 이 변수로 직접 지정해야 합니다.
    if(YERM_MSVC_STATIC_RUNTIME AND NOT YR_ENGINE_DYNAMIC)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE) # glfw 자체 옵션도 맞춰 둠
        message(STATUS "[yerm] msvc crt  : static (/MT, /MTd)")
    else()
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        set(USE_MSVC_RUNTIME_LIBRARY_DLL ON CACHE BOOL "" FORCE)
        message(STATUS "[yerm] msvc crt  : dynamic (/MD, /MDd)")
    endif()
endif()

add_library(yr_common INTERFACE)
target_compile_features(yr_common INTERFACE cxx_std_17)
target_compile_definitions(yr_common INTERFACE YR_PLATFORM_${YR_PLATFORM_UPPER})
if(YR_ENGINE_DYNAMIC)
    # 동적 꼴 전체(엔진 DLL·툴·호스트·게임 DLL). 엔진 DLL 을 짓는 쪽은 YR_ENGINE_BUILD 를 더 받습니다(src/core/yr_engine_dll.h).
    target_compile_definitions(yr_common INTERFACE YR_ENGINE_DLL)
endif()

if(MSVC)
    target_compile_options(yr_common INTERFACE /utf-8 /W3 /permissive-)
else()
    target_compile_options(yr_common INTERFACE -Wall -Wno-nullability-completeness)
endif()

# 링커가 안 부르는 것을 버리게(spec-61 Z1a). 엔진 소스는 앱 타깃마다 컴파일되므로 앱에는 yr_common 으로, externals 는 디렉터리 범위로 붙입니다
# (externals 를 add_subdirectory 하기 전인 여기서).
#   MSVC     /Gw: 전역 자료도 항목마다 COMDAT 으로 — 없으면 obj 의 자료(셰이더 블롭·표)를 함수 하나만 불러도 통째로 끌어옴(Z0: min2d exe 6.12 → 3.19 MB).
#            /OPT:ICF 가 같은 읽기 전용 자료를 한 주소로 접을 수 있으므로, 주소를 열쇠로 쓰는 정적 변수는 쓰기 가능하게 둡니다(yr_asset_manager.h LoaderKey).
#   android  기호 숨김: .so 가 모든 기호를 내보내면 내보낸 것이 다 뿌리가 되어 --gc-sections 가 못 버림(Z0: min2d 에 glTF·UI·스크립트 컴파일러까지).
#            내보낼 것은 JNIEXPORT(visibility default)를 단 JNI 진입점과 game-activity 의 GameActivity_onCreate(미리 지은 정적 라이브러리)뿐입니다.
if(MSVC)
    add_compile_options(/Gw)
    target_compile_options(yr_common INTERFACE /Gw)
elseif(YR_PLATFORM STREQUAL "android")
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
    target_compile_options(yr_common INTERFACE -fvisibility=hidden -fvisibility-inlines-hidden)
endif()

# 이 프로그램은 예외를 쓰지 않습니다(사용자 결정). 오류는 반환값으로 알리고, 있을 수 없는 상태는
# 디버그에서 YR_DEBUG_ALERT 로 멈춥니다. 표준 라이브러리가 던질 자리(할당 실패 등)는 그대로 종료됩니다.
# MSVC 는 CMake 가 CMAKE_CXX_FLAGS 에 기본으로 넣는 /EHsc 를 걷어 내야 /EHs-c- 와 부딪히지 않습니다(D9025).
# 디렉터리 범위 변수라 externals 를 add_subdirectory 하기 전인 여기서 걷습니다.
if(MSVC)
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    target_compile_options(yr_common INTERFACE /EHs-c-)
    target_compile_definitions(yr_common INTERFACE _HAS_EXCEPTIONS=0)
else()
    target_compile_options(yr_common INTERFACE -fno-exceptions)
endif()

# 웹: wasm SIMD128 을 켜고 SSE2 intrinsic 을 그것으로 옮겨 받습니다(yr_hardware.h, x86-64 의 무조건 경로 재사용).
# wasm SIMD 를 못 돌리는 브라우저(Chrome 91·Firefox 89·Safari 16.4 이전)에서는 로드가 실패하므로 YERM_WEB_SIMD 로 끌 수 있습니다.
if(EMSCRIPTEN)
    if(YERM_WEB_SIMD)
        target_compile_options(yr_common INTERFACE -msimd128 -msse2)
    endif()
    message(STATUS "[yerm] web simd  : ${YERM_WEB_SIMD}")
endif()

# x86-64 네이티브(웹 제외)면 SSE2 위 단계를 런타임에 고를 수 있습니다(yr_hardware.h 의 YR_SIMD_X86_DISPATCH 와 같은 조건).
if(NOT EMSCRIPTEN AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
    set(YR_SIMD_X86_DISPATCH ON)
else()
    set(YR_SIMD_X86_DISPATCH OFF)
endif()
message(STATUS "[yerm] x86 simd dispatch : ${YR_SIMD_X86_DISPATCH}")

# yr_apply_simd_flags(<소스들>)
# 이름이 <모듈>_<단계>.cpp(단계: sse3 ssse3 sse4_1 sse4_2 avx avx2)인 소스에만 그 단계의 컴파일 플래그를 붙입니다.
# 나머지 소스는 x86-64 기본(SSE2)으로 남아야 낮은 단계 CPU 에서도 돕니다.
#   GCC/Clang: x86-64 기본이 SSE2 라 그 위 intrinsic 은 플래그 없이 컴파일되지 않습니다(-msse3 ~ -mavx2 -mfma).
#   MSVC:      intrinsic 은 플래그 없이도 되지만, AVX 계열은 /arch 로 그 파일 전체를 VEX 로 만들어 SSE↔AVX 전환 비용을 피합니다.
# x86-64 네이티브가 아니면(ARM64, 웹) 아무것도 붙이지 않습니다. 그 파일의 내용은 #if YR_SIMD_X86_DISPATCH 로 비웁니다.
# 소스 속성은 디렉터리 범위라 실행 파일을 만드는 디렉터리에서 부르십시오.
function(yr_apply_simd_flags)
    if(NOT YR_SIMD_X86_DISPATCH)
        return()
    endif()
    foreach(f ${ARGN})
        get_filename_component(name ${f} NAME_WE)
        if(NOT name MATCHES "_(sse3|ssse3|sse4_1|sse4_2|avx|avx2)$")
            continue()
        endif()
        set(level ${CMAKE_MATCH_1})
        if(MSVC)
            if(level STREQUAL "avx")
                set(flags /arch:AVX)
            elseif(level STREQUAL "avx2")
                set(flags /arch:AVX2)
            else()
                set(flags "")   # SSE3 ~ SSE4.2 는 MSVC 에 따로 켤 플래그가 없음
            endif()
        else()
            if(level STREQUAL "sse3")
                set(flags -msse3)
            elseif(level STREQUAL "ssse3")
                set(flags -mssse3)
            elseif(level STREQUAL "sse4_1")
                set(flags -msse4.1)
            elseif(level STREQUAL "sse4_2")
                set(flags -msse4.2)
            elseif(level STREQUAL "avx")
                set(flags -mavx)
            elseif(level STREQUAL "avx2")
                set(flags -mavx2 -mfma)   # SimdLevel::AVX2 는 FMA 포함
            endif()
        endif()
        if(flags)
            set_property(SOURCE ${f} APPEND PROPERTY COMPILE_OPTIONS ${flags})
        endif()
    endforeach()
endfunction()

if(NOT YERM_USE_CONSOLE)
    target_compile_definitions(yr_common INTERFACE YR_NO_CONSOLE)
endif()

if(NOT YERM_LOG)
    target_compile_definitions(yr_common INTERFACE YR_NO_LOG)
endif()

# Debug Parameter(spec-11 Q4): AUTO 는 정의를 넣지 않고 헤더가 NDEBUG 로 고름(Debug 켬·Release 끔).
if(YERM_DEBUG_PARAM STREQUAL "ON")
    target_compile_definitions(yr_common INTERFACE YR_DEBUG_PARAM=1)
elseif(YERM_DEBUG_PARAM STREQUAL "OFF")
    target_compile_definitions(yr_common INTERFACE YR_DEBUG_PARAM=0)
elseif(NOT YERM_DEBUG_PARAM STREQUAL "AUTO")
    message(FATAL_ERROR "YERM_DEBUG_PARAM 은 AUTO·ON·OFF 중 하나입니다: ${YERM_DEBUG_PARAM}")
endif()

# UI 조작(spec-66 UD): AUTO 는 정의를 넣지 않고 yr_ui_drive.h 가 NDEBUG 로 고름(Debug 켬·Release 끔).
if(YERM_UI_DRIVE STREQUAL "ON")
    target_compile_definitions(yr_common INTERFACE YR_UI_DRIVE=1)
elseif(YERM_UI_DRIVE STREQUAL "OFF")
    target_compile_definitions(yr_common INTERFACE YR_UI_DRIVE=0)
elseif(NOT YERM_UI_DRIVE STREQUAL "AUTO")
    message(FATAL_ERROR "YERM_UI_DRIVE 은 AUTO·ON·OFF 중 하나입니다: ${YERM_UI_DRIVE}")
endif()

# GPU 측정(spec-29 GT): AUTO 는 정의를 넣지 않고 yr_gfx.h 가 NDEBUG 로 고름(Debug 켬·Release 끔).
if(YERM_GPU_PROFILE STREQUAL "ON")
    target_compile_definitions(yr_common INTERFACE YR_GPU_PROFILE=1)
elseif(YERM_GPU_PROFILE STREQUAL "OFF")
    target_compile_definitions(yr_common INTERFACE YR_GPU_PROFILE=0)
elseif(NOT YERM_GPU_PROFILE STREQUAL "AUTO")
    message(FATAL_ERROR "YERM_GPU_PROFILE 은 AUTO·ON·OFF 중 하나입니다: ${YERM_GPU_PROFILE}")
endif()

# 프레임 캡처(spec-65 FC): AUTO 는 정의를 넣지 않고 yr_gpu_capture_abi.h 가 NDEBUG 로 고름(Debug 켬·Release 끔).
if(YERM_GPU_CAPTURE STREQUAL "ON")
    target_compile_definitions(yr_common INTERFACE YR_GPU_CAPTURE=1)
elseif(YERM_GPU_CAPTURE STREQUAL "OFF")
    target_compile_definitions(yr_common INTERFACE YR_GPU_CAPTURE=0)
elseif(NOT YERM_GPU_CAPTURE STREQUAL "AUTO")
    message(FATAL_ERROR "YERM_GPU_CAPTURE 는 AUTO·ON·OFF 중 하나입니다: ${YERM_GPU_CAPTURE}")
endif()

# ECS update 프로파일(spec-45 V): AUTO 는 정의를 넣지 않고 yr_update_profile.h 가 NDEBUG 로 고름(Debug 켬·Release 끔).
if(YERM_UPDATE_PROFILE STREQUAL "ON")
    target_compile_definitions(yr_common INTERFACE YR_UPDATE_PROFILE=1)
elseif(YERM_UPDATE_PROFILE STREQUAL "OFF")
    target_compile_definitions(yr_common INTERFACE YR_UPDATE_PROFILE=0)
elseif(NOT YERM_UPDATE_PROFILE STREQUAL "AUTO")
    message(FATAL_ERROR "YERM_UPDATE_PROFILE 은 AUTO·ON·OFF 중 하나입니다: ${YERM_UPDATE_PROFILE}")
endif()
