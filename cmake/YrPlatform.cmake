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

if(MSVC AND YERM_MSVC_STATIC_RUNTIME)
    # CMP0091 NEW 전제. externals(glfw 포함)까지 함께 적용되도록 서브디렉터리 추가 전에 설정합니다.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE) # glfw 3.3 자체 옵션
endif()

add_library(yr_common INTERFACE)
target_compile_features(yr_common INTERFACE cxx_std_17)
target_include_directories(yr_common INTERFACE
    ${CMAKE_SOURCE_DIR}/src
    ${YR_EXTERNALS_DIR}
)
target_compile_definitions(yr_common INTERFACE YR_PLATFORM_${YR_PLATFORM_UPPER})

if(MSVC)
    target_compile_options(yr_common INTERFACE /utf-8 /W3 /permissive-)
else()
    target_compile_options(yr_common INTERFACE -Wall -Wno-nullability-completeness)
endif()

if(NOT YERM_USE_CONSOLE)
    target_compile_definitions(yr_common INTERFACE YR_NO_CONSOLE)
endif()
