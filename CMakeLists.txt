cmake_minimum_required(VERSION 3.21)

# MSVC 런타임 라이브러리를 CMAKE_MSVC_RUNTIME_LIBRARY로 제어. project() 전에 설정해야 합니다.
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

project(yermplus_plus LANGUAGES C CXX)

# 엔진 루트(spec-50 SM). 최상위로 지을 때와 앱 리포가 add_subdirectory(engine) 으로 물 때(서브모듈) 모두 이 폴더입니다.
# CMAKE_SOURCE_DIR 는 서브모듈 꼴에서 앱 리포 루트이므로 엔진 파일을 가리킬 때는 이것을 씁니다.
set(YERM_ROOT ${CMAKE_CURRENT_LIST_DIR})
# 엔진의 GPU 시험 앱·샘플·저작도구·기본 앱 yerm_<b>(spec-50 SM 축 2). 최상위면 켜고, 앱 리포가 서브모듈로 물면 끕니다.
# 엔진 라이브러리(yr_gfx_<b>)·빌트인 셰이더·GPU 측정 모듈은 늘 짓고, 앱은 yr_add_app(cmake/YrApp.cmake)으로 만듭니다.
option(YERM_ENGINE_TARGETS "엔진의 시험·샘플·툴 대상을 짓습니다(최상위 기본 ON, 서브모듈 기본 OFF)." ${PROJECT_IS_TOP_LEVEL})

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR}/cmake)
include(YrMsvcDeps)   # 한국어 cl 의 /showIncludes 접두어를 빌드(65001) 바이트로 — 백로그 ND
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 제너레이터는 고정하지 않습니다. 각자 쓰던 빌드 도구를 CMake가 고르게 두고,
# 단일 구성(Unix Makefiles 등)과 다중 구성(Visual Studio 등)을 모두 지원합니다.
get_property(YR_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(YR_MULTI_CONFIG)
    set(CMAKE_CONFIGURATION_TYPES "Debug;Release" CACHE STRING "" FORCE)
elseif(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "빌드 구성" FORCE)
endif()

# 산출물 경로. 제너레이터 식이 들어 있으면 다중 구성 제너레이터가 설정 하위 폴더를
# 덧붙이지 않으므로, $<CONFIG>로 양쪽이 같은 배치(bin/Debug, bin/Release)를 만듭니다.
# 안드로이드는 AGP가 자기 경로를 쓰므로 건드리지 않습니다.
if(NOT ANDROID)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>")
endif()

set(YR_EXTERNALS_DIR ${CMAKE_CURRENT_LIST_DIR}/externals)
# 런타임에 읽는 파일(src/platform/yr_file.h). PC 는 실행 파일 옆으로 복사, web 은 --preload-file, android 는 gradle.
set(YR_ASSET_DIR ${CMAKE_CURRENT_LIST_DIR}/assets)

# 콘솔 모드. Windows에서는 서브시스템까지 바뀌고, 그 외 데스크톱에서는 YR_NO_CONSOLE 정의만 붙습니다.
option(YERM_USE_CONSOLE "콘솔 창을 띄우고 표준 출력을 사용합니다." ON)
# MSVC 정적 CRT. 기본값입니다.
# externals(glfw 등)까지 하나로 통일해야 CRT 불일치 링크 오류를 피할 수 있고,
# 나중에 붙일 shaderc_combined.lib 처럼 /MT 로만 배포되는 정적 라이브러리와도 맞습니다.
# 로그. OFF 면 YR_NO_LOG 가 정의되어 모든 로그 매크로가 사라집니다.
option(YERM_LOG "로그 출력을 켭니다." ON)
set(YERM_DEBUG_PARAM "AUTO" CACHE STRING "Debug Parameter(spec-11): AUTO = Debug 켬·Release(NDEBUG) 끔 | ON | OFF")
set_property(CACHE YERM_DEBUG_PARAM PROPERTY STRINGS AUTO ON OFF)
# UI 를 위치 없이 조작하기(spec-66 UD, ui/yr_ui_drive.h): AUTO = Debug 켬·Release 끔 | ON | OFF. 켜도 실행 중 ui::setDriveEnabled 로 켜야 함(시작은 꺼짐).
set(YERM_UI_DRIVE "AUTO" CACHE STRING "UI 조작(spec-66 UD): AUTO = Debug 켬·Release(NDEBUG) 끔 | ON | OFF")
set_property(CACHE YERM_UI_DRIVE PROPERTY STRINGS AUTO ON OFF)
# GPU 측정·디버그 이름(spec-29 GT): AUTO = Debug 켬·Release 끔 | ON | OFF. 켜면 측정 모듈 yr_gpuprofile 도 짓습니다(win DLL).
set(YERM_GPU_PROFILE "AUTO" CACHE STRING "GPU 측정(spec-29 GT): AUTO = Debug 켬·Release(NDEBUG) 끔 | ON | OFF")
set_property(CACHE YERM_GPU_PROFILE PROPERTY STRINGS AUTO ON OFF)
# 프레임 캡처(spec-65 FC): AUTO = Debug 켬·Release 끔 | ON | OFF. 켜면 캡처 모듈 yr_gpucapture 도 짓습니다(win DLL, android .so, 웹 정적).
set(YERM_GPU_CAPTURE "AUTO" CACHE STRING "프레임 캡처(spec-65 FC): AUTO = Debug 켬·Release(NDEBUG) 끔 | ON | OFF")
set_property(CACHE YERM_GPU_CAPTURE PROPERTY STRINGS AUTO ON OFF)
# ECS update 프로파일(spec-45 V): AUTO = Debug 켬·Release 끔 | ON | OFF. 켜면 실행 중 Context::setUpdateProfile 로 켬/끔(첫 값 켬).
set(YERM_UPDATE_PROFILE "AUTO" CACHE STRING "ECS update 프로파일(spec-45 V): AUTO = Debug 켬·Release(NDEBUG) 끔 | ON | OFF")
set_property(CACHE YERM_UPDATE_PROFILE PROPERTY STRINGS AUTO ON OFF)
# 웹 SIMD. ON 이면 wasm SIMD128 을 켜고 SSE2 경로를 그대로 씁니다(yr_hardware.h). OFF 면 SIMD 없이(판정 NONE)
# 빌드하므로 wasm SIMD 를 못 돌리는 옛 브라우저(Chrome 91·Firefox 89·Safari 16.4 이전)에서도 뜹니다. 웹 외에는 무시됩니다.
option(YERM_WEB_SIMD "웹에서 wasm SIMD128(SSE2 경로)을 켭니다." ON)
# 웹 앱 꼴(spec-46 WS). default = emscripten 기본 셸(로고·스피너·출력창, 디버그용) | minimal = 캔버스만 있는 페이지(iframe 삽입용) |
# module = ES6 모듈 <앱>.mjs(받는 페이지가 createYerm({ canvas, print, printErr, locateFile }) 로 부름, 예시 받는 페이지 <앱>.html 도 만듦).
# 웹 외에는 무시됩니다(cmake/YrBackend.cmake 의 yr_web_app).
set(YERM_WEB_SHELL "default" CACHE STRING "웹 앱 꼴(spec-46 WS): default | minimal | module")
set_property(CACHE YERM_WEB_SHELL PROPERTY STRINGS default minimal module)

option(YERM_MSVC_STATIC_RUNTIME "MSVC 정적 CRT(/MT, /MTd)를 사용합니다." ON)
# 동적 꼴(spec-17 T5 — 저작도구가 게임 DLL 을 올림). ON 이면 CRT 가 /MD 로 바뀌고(YERM_MSVC_STATIC_RUNTIME 무시), 엔진은 백엔드마다
# DLL yerm_engine_<b>, 툴 ouroboros_<b>·호스트 yerm_host_<b>·게임 DLL(yr_add_game_dll)이 그것을 씁니다. GPU 시험 앱·게임마다 툴 exe 는
# 정적 꼴에서만 만듭니다. Windows PC 개발만 — android·웹은 무시하고 늘 정적. 빌드 폴더는 프리셋 windows-dynamic-* 로 따로 둡니다.
option(YERM_ENGINE_DLL "Windows: 엔진을 백엔드마다 DLL 로 짓습니다(동적 꼴, 저작도구가 게임 DLL 을 올림)." OFF)
# 켤 모듈 목록(spec-61 Z2): 프리셋과 모듈 이름을 ';'(또는 ',')로 이어 적으면 적은 것만 켜고 아래 모듈 옵션 값은 보지 않습니다. 비우면 옵션마다.
#   프리셋  MIN2D = 모두 끔 | BASE3D = TEXTURE_TRANSCODE·AUDIO | ALL = 모두
#   모듈    아래 옵션 이름에서 YERM_ 을 뺀 것. 예: -DYERM_MODULES="MIN2D;AUDIO;PHYSICS2D"
# 툴 내보내기는 project.yrproject 의 "export".modules 를 이리로 넘깁니다(이름 표는 tool/ouroboros/yr_tool_project.h 의 MODULES 와 같게).
set(YERM_MODULES "" CACHE STRING "켤 모듈 목록(MIN2D·BASE3D·ALL·모듈 이름). 비우면 모듈 옵션마다 정합니다.")
set(YR_MODULES GLTF_IMPORT PHYSICS2D PHYSICS3D TEXTURE_TRANSCODE AUDIO LIGHT2D LIGHT3D_ADVANCED SCRIPT_RUNTIME EFFECT VOICE HAIR)
if(YERM_MODULES)
    string(REPLACE "," ";" _modules "${YERM_MODULES}")
    # 캐시가 아니라 보통 변수로 켜고 끔(option() 이 그대로 둠 — CMP0077). 목록을 비우면 옵션 값으로 돌아갑니다.
    foreach(m ${YR_MODULES})
        set(YERM_${m} OFF)
    endforeach()
    foreach(n ${_modules})
        string(STRIP "${n}" n)
        if(n STREQUAL "MIN2D")
            set(_on "")
        elseif(n STREQUAL "BASE3D")
            set(_on TEXTURE_TRANSCODE AUDIO)
        elseif(n STREQUAL "ALL")
            set(_on ${YR_MODULES})
        elseif(n IN_LIST YR_MODULES)
            set(_on ${n})
        else()
            message(FATAL_ERROR "YERM_MODULES: unknown name '${n}' (presets MIN2D BASE3D ALL, modules ${YR_MODULES})")
        endif()
        foreach(m ${_on})
            set(YERM_${m} ON)
        endforeach()
    endforeach()
endif()
# glTF 가져오기 모듈(spec-54 GL, src/scene/yr_gltf_import). 엔진 소스는 앱마다 파일 단위로 들어가므로, 쓰지 않는 앱은 OFF 로 이 모듈과
# cgltf·meshoptimizer·mikktspace 를 짓지도 링크하지도 않습니다.
option(YERM_GLTF_IMPORT "glTF 가져오기 모듈(spec-54 GL)과 cgltf·meshoptimizer·mikktspace 를 짓습니다." ON)
# 2D 물리 모듈(spec-52 PH, src/physics)과 Box2D. 쓰지 않는 앱은 OFF 로 짓지도 링크하지도 않습니다.
option(YERM_PHYSICS2D "2D 물리 모듈(spec-52 PH)과 Box2D 를 짓습니다." ON)
# 3D 물리 모듈(spec-59 PJ)과 Jolt. 쓰지 않는 앱은 OFF 로 짓지도 링크하지도 않습니다.
option(YERM_PHYSICS3D "3D 물리 모듈(spec-59 PJ)과 Jolt 를 짓습니다." ON)
# 텍스처 압축 변환 모듈(spec-61 Z, basisu). OFF 면 basisu 를 짓지도 링크하지도 않습니다. 압축하지 않은(encode = none) KTX2 와 raw 글꼴은
# 그대로 읽고, UASTC·ETC1S 텍스처(Ktx2File::open)와 BASIS 페이지 글꼴(Font::create)은 NOT_BUILT 로 거절합니다.
option(YERM_TEXTURE_TRANSCODE "텍스처 압축 변환 모듈(UASTC·ETC1S 텍스처와 압축 글꼴 페이지)과 basisu 를 짓습니다." ON)
# 오디오 모듈(spec-61 Z, src/audio)과 miniaudio·stb_vorbis. OFF 면 짓지도 링크하지도 않고 오디오 장치를 열지 않습니다.
# 끈 판에서 Audio·Sound·Voice·PcmStream 을 부르는 코드는 링크되지 않습니다(나눠 쓰려면 코드 정의 YR_AUDIO).
option(YERM_AUDIO "오디오 모듈(src/audio)과 miniaudio·stb_vorbis 를 짓습니다." ON)
# 2D 라이트 모듈(spec-61 Z, scene/yr_light2d — 높이 라이팅 spec-32). OFF 면 조명 패스 Lighting2D 와 2D 빌트인의 LIT 셰이더 판이 빠집니다.
# 끈 판에서 Lighting2D 를 부르는 코드는 링크되지 않고, LIT 머티리얼은 코드에서 false, .yrmat2d 에서 NOT_BUILT 입니다(나눠 쓰려면 코드 정의 YR_LIGHT2D).
option(YERM_LIGHT2D "2D 라이트 모듈(Lighting2D 와 LIT 머티리얼)을 짓습니다." ON)
# 고급 3D 조명 모듈(spec-61 Z): 광선 그림자(RAY_QUERY·RayShadowMask)·프로브 GI·화면 공간 효과(SSAO·SSR·접촉 그림자)·시간 기반(TAA·덧 선행 종류).
# OFF 면 그 노드들과 Lit 셰이더의 고급 판이 빠지고, 그림자 맵·forward+·deferred 조명은 남습니다. 끈 판에서 ProbeGI·AmbientOcclusion 등을 부르는
# 코드는 링크되지 않고, LitPipeline::create 에 고급 꼴을 주면 false(UNSUPPORTED·NOT_BUILT)입니다(나눠 쓰려면 코드 정의 YR_LIGHT3D_ADVANCED).
option(YERM_LIGHT3D_ADVANCED "고급 3D 조명 모듈(광선 그림자·프로브 GI·화면 공간·시간 기반)을 짓습니다." ON)
# 스크립트 해석 실행 모듈(spec-61 Z, src/script — spec-51)과 monocypher(원본 묶음 서명). OFF 면 컴파일러·VM·엔진 API 표를 짓지도 링크하지도 않습니다.
# .yrs 를 C++ 로 굽는 스크립트(spec-37)는 그대로 됩니다. 끈 판에서 ScriptRuntime 을 부르는 코드는 링크되지 않고(나눠 쓰려면 코드 정의
# YR_SCRIPT_RUNTIME), 해석 단위(mode "interpreted")가 있는 프로젝트의 내보내기는 구성 오류입니다. 저작도구는 이 모듈을 쓰므로 끈 구성은 툴을 만들지 않습니다.
option(YERM_SCRIPT_RUNTIME "스크립트 해석 실행 모듈(src/script)과 monocypher 를 짓습니다." ON)
# 이펙트 모듈(spec-68 FX, src/effect): 파티클 본체와 2D 그리기, 그 셰이더. OFF 면 짓지도 링크하지도 않습니다.
# 끈 판에서 EffectPlayer·EffectBatch2D 등을 부르는 코드는 링크되지 않습니다(나눠 쓰려면 코드 정의 YR_EFFECT).
# 끈 판의 거절: 이펙트 애셋(.yreffect)은 이유 NOT_BUILT, 장 파일의 Effect2D 부품은 등록하는 코드가 없으므로 UNKNOWN_PART.
option(YERM_EFFECT "이펙트 모듈(src/effect)을 짓습니다." ON)
# 목소리 합성 모듈(spec-67 VW, src/voice): 음소 열 → PCM. 오디오 모듈과 무관합니다(YERM_AUDIO 를 꺼도 됨). OFF 면 짓지도 링크하지도 않습니다.
# 끈 판에서 SpeechSynth·parseIpa 를 부르는 코드는 링크되지 않습니다(나눠 쓰려면 코드 정의 YR_VOICE).
option(YERM_VOICE "목소리 합성 모듈(src/voice)을 짓습니다." ON)
# 헤어 모듈(spec-33 PV, src/physvis): 머리 모양 기르기·시뮬·그리기, 그 셰이더. OFF 면 짓지도 링크하지도 않습니다.
# 끈 판에서 HairGroom·HairBatch 등을 부르는 코드는 링크되지 않고(나눠 쓰려면 코드 정의 YR_HAIR), 머리 스타일 애셋(.yrhair)은 이유 NOT_BUILT 로 거절합니다.
option(YERM_HAIR "헤어 모듈(src/physvis)을 짓습니다." ON)
set(_modules "")
foreach(m ${YR_MODULES})
    if(YERM_${m})
        list(APPEND _modules ${m})
    endif()
endforeach()
message(STATUS "yerm modules: ${_modules}")

include(YrPlatform)
include(YrExternals)
include(YrBackend)
include(YrTools)    # 호스트 도구 자리(spec-50 SM2) — 아래 굽는 모듈들보다 먼저
include(YrShaders)
include(YrFonts)
include(YrPacks)
include(YrTextures)
include(YrGltf)
include(YrScripting)
include(YrApp)

add_subdirectory(src)

yr_report_backends()

# 서브모듈 꼴(spec-50 SM): 앱 리포의 최상위 디렉터리가 엔진과 같은 설정으로 앱 대상을 만들도록 디렉터리 범위 변수를 올려 줍니다.
#   CMAKE_MSVC_RUNTIME_LIBRARY·CMAKE_CXX_FLAGS  CRT(/MT·/MD)와 /EHsc 걷기(cmake/YrPlatform.cmake) — 엔진 라이브러리와 같아야 링크됨
#   CMAKE_*_CL_SHOWINCLUDES_PREFIX               ninja 는 최상위 디렉터리의 것만 읽음(cmake/YrMsvcDeps.cmake)
#   CMAKE_*_COMPILER_LAUNCHER                    앱 대상도 접두어를 UTF-8 로 바꾸는 런처 yr_cl_deps 를 거치게(cmake/YrMsvcDeps.cmake)
#   CMAKE_*_OUTPUT_DIRECTORY                     앱 exe 가 엔진의 DLL(yr_gpuprofile 등)과 같은 bin/$<CONFIG> 에 놓이게
#   YERM_<모듈>                                  켠 모듈(YERM_MODULES 는 보통 변수로 정함) — 앱 쪽 CMake 가 읽을 수 있게
#   YERM_ROOT·YR_PLATFORM·YR_ENGINE_DYNAMIC      앱 쪽에서 부르는 yr_add_app·yr_add_shaders 류가 읽음
if(NOT PROJECT_IS_TOP_LEVEL)
    foreach(v YERM_ROOT YR_PLATFORM YR_ENGINE_DYNAMIC CMAKE_MSVC_RUNTIME_LIBRARY CMAKE_CXX_FLAGS
              CMAKE_CL_SHOWINCLUDES_PREFIX CMAKE_C_CL_SHOWINCLUDES_PREFIX CMAKE_CXX_CL_SHOWINCLUDES_PREFIX
              CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER
              CMAKE_RUNTIME_OUTPUT_DIRECTORY CMAKE_ARCHIVE_OUTPUT_DIRECTORY CMAKE_LIBRARY_OUTPUT_DIRECTORY)
        set(${v} "${${v}}" PARENT_SCOPE)
    endforeach()
    foreach(m ${YR_MODULES})
        set(YERM_${m} ${YERM_${m}} PARENT_SCOPE)
    endforeach()
endif()
