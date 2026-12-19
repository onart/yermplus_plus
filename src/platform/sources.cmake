# 플랫폼별 구현. 디렉터리로 나누지 않고 접미사로 구분합니다.
#   _pc      windows, linux
#   _web     emscripten
#   _mobile  android
#
# 컴파일되지 않는 것들도 타겟에는 넣되 HEADER_FILE_ONLY 로 표시해,
# IDE 에서는 보이지만 빌드에는 들어가지 않게 합니다.

set(_plat_all
    ${CMAKE_CURRENT_LIST_DIR}/yr_entry_pc.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_entry_web.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_entry_mobile.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gui_pc.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gui_web.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gui_mobile.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_debug_alert_pc.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_file_std.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_file_mobile.cpp
)

if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
    set(_plat_suffix pc)
elseif(YR_PLATFORM STREQUAL "web")
    set(_plat_suffix web)
elseif(YR_PLATFORM STREQUAL "android")
    set(_plat_suffix mobile)
else()
    message(FATAL_ERROR "platform: 지원하지 않는 플랫폼입니다: ${YR_PLATFORM}")
endif()

set(_plat_active
    ${CMAKE_CURRENT_LIST_DIR}/yr_entry_${_plat_suffix}.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gui_${_plat_suffix}.cpp
)
# YR_DEBUG_ALERT 의 오류창(Windows 만 내용이 있음 — linux 는 빈 파일)
if(_plat_suffix STREQUAL "pc")
    list(APPEND _plat_active ${CMAKE_CURRENT_LIST_DIR}/yr_debug_alert_pc.cpp)
endif()
# 파일 읽기는 PC 와 web 이 표준 입출력 구현 하나를 같이 씁니다.
if(_plat_suffix STREQUAL "mobile")
    list(APPEND _plat_active ${CMAKE_CURRENT_LIST_DIR}/yr_file_mobile.cpp)
else()
    list(APPEND _plat_active ${CMAKE_CURRENT_LIST_DIR}/yr_file_std.cpp)
endif()

foreach(f ${_plat_all})
    if(NOT f IN_LIST _plat_active)
        set_source_files_properties(${f} PROPERTIES HEADER_FILE_ONLY ON)
    endif()
endforeach()

# 플랫폼 공통. yr_file.cpp 는 낱개 파일 위의 AssetStream·애셋 팩(zstd·LZ4 풀기)입니다.
set(YR_SOURCES ${_plat_all} ${CMAKE_CURRENT_LIST_DIR}/yr_input.cpp ${CMAKE_CURRENT_LIST_DIR}/yr_input_record.cpp ${CMAKE_CURRENT_LIST_DIR}/yr_file.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_storage.cpp ${CMAKE_CURRENT_LIST_DIR}/yr_settings.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_window_mode.cpp)
