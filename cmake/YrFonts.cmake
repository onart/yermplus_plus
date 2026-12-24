# 글꼴 굽기. 도구(tools/yr_fontbake)는 호스트 실행 파일이라 이 구성 안에서 만들지 않고 찾기만 합니다.
# 구운 .yrfont 는 플랫폼과 무관합니다(페이지는 .basis, 변환은 런타임의 yr::Font). 교차 빌드여도 같은 파일입니다.
#
#   yr_add_fonts(<이름> ROOT <설정 루트> SOURCES <ROOT 기준 경로>...)
#       <이름> 커스텀 타겟과, 산출물 헤더가 들어 있는 폴더 <이름>_INCLUDE_DIR 을 만듭니다.
#       설정 ROOT/a/ui_ko.fontbake → <빌드>/<이름>/a/ui_ko.yrfont + a/ui_ko_yrfont.h(임베드, 배열 ui_ko_yrfont)
#       설정 파일의 꼴은 tools/yr_fontbake/yr_fontbake.cpp 머리 주석에 있습니다(줄마다 `키 = 값`).
#   yr_target_fonts(<타겟> <이름>)
#       타겟이 그 헤더를 #include "a/ui_ko_yrfont.h" 로 쓸 수 있게 하고, 굽기를 먼저 하게 합니다.
#
# 다시 굽는 판단은 CMake 의 DEPFILE(도구가 설정·글꼴 파일을 적음)과 도구 실행 파일의 시각만 봅니다.
# 도구는 yr_add_fonts 를 부를 때만 찾습니다(굽는 글꼴이 없는 구성은 도구 없이도 됩니다).

# 기본 자리는 cmake/YrTools.cmake 가 정함(최상위 <엔진>/build/tools, 서브모듈 꼴은 전역 폴더 YERM_TOOLS_DIR — spec-50 SM2)
set(_yr_font_tool_default "${YR_TOOL_BIN_yr_fontbake}/yr_fontbake${_yr_tool_suffix}")
set(YR_FONT_TOOL "${_yr_font_tool_default}" CACHE FILEPATH "호스트용 글꼴 굽는 도구(tools/yr_fontbake) 실행 파일")

function(yr_add_fonts name)
    cmake_parse_arguments(A "" "ROOT" "SOURCES" ${ARGN})
    if(NOT A_ROOT OR NOT A_SOURCES)
        message(FATAL_ERROR "yr_add_fonts(${name}): ROOT 와 SOURCES 가 필요합니다.")
    endif()
    if(NOT EXISTS "${YR_FONT_TOOL}")
        message(FATAL_ERROR
            "글꼴 굽는 도구가 없습니다: ${YR_FONT_TOOL}\n"
            "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build.sh 는 알아서 합니다):\n"
            "  cmake -S tools/yr_fontbake -B build/tools/yr_fontbake -G Ninja\n"
            "  cmake --build build/tools/yr_fontbake\n"
            "다른 곳에 있으면 -DYR_FONT_TOOL=<경로> 로 알려 주십시오.")
    endif()
    get_filename_component(root "${A_ROOT}" ABSOLUTE)
    set(out_root "${CMAKE_BINARY_DIR}/${name}")

    set(outputs "")
    set(sources "")
    set(symbols "")
    foreach(rel ${A_SOURCES})
        set(src "${root}/${rel}")
        if(NOT EXISTS "${src}")
            message(FATAL_ERROR "yr_add_fonts(${name}): 설정이 없습니다: ${src}")
        endif()
        get_filename_component(dir "${rel}" DIRECTORY)
        get_filename_component(stem "${rel}" NAME_WE)
        string(MAKE_C_IDENTIFIER "${stem}" symbol)
        set(symbol "${symbol}_yrfont")
        # 배열 이름은 파일 이름에서 나오므로, 폴더가 달라도 이름이 같으면 링크 때 겹칩니다. 미리 막습니다.
        if(symbol IN_LIST symbols)
            message(FATAL_ERROR "yr_add_fonts(${name}): 산출물 배열 이름 ${symbol} 이 겹칩니다(${rel}). 파일 이름을 바꾸십시오.")
        endif()
        list(APPEND symbols ${symbol})
        # 페이지 꼴(encode, 안 적으면 도구의 기본 uastc)이 이 빌드가 읽을 수 있는 것인지. 뒤에 적은 줄이 이깁니다(도구와 같음).
        if(NOT YERM_TEXTURE_TRANSCODE)
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
            set(encode "uastc")
            file(STRINGS "${src}" lines ENCODING UTF-8 REGEX "^[ \t]*encode[ \t]*=")
            foreach(line ${lines})
                string(REGEX REPLACE "^[ \t]*encode[ \t]*=[ \t]*([a-z0-9]*).*$" "\\1" encode "${line}")
            endforeach()
            if(NOT encode STREQUAL "raw")
                message(WARNING "yr_add_fonts(${name}): ${rel}: encode = ${encode} 인데 YERM_TEXTURE_TRANSCODE 가 꺼져 있어 이 빌드의 앱은 "
                    "읽지 못합니다(Font::Result::NOT_BUILT). encode = raw 로 굽거나 옵션을 켜십시오.")
            endif()
        endif()
        list(APPEND sources "${src}")

        if(dir)
            set(out_dir "${out_root}/${dir}")
        else()
            set(out_dir "${out_root}")
        endif()
        set(yrfont "${out_dir}/${stem}.yrfont")
        set(header "${out_dir}/${symbol}.h")
        set(dep "${out_dir}/${stem}.yrfont.d")
        add_custom_command(
            OUTPUT "${yrfont}" "${header}"
            COMMAND "${YR_FONT_TOOL}" "${src}" -o "${yrfont}" --header "${header}" --symbol ${symbol} --depfile "${dep}"
            DEPENDS "${src}" "${YR_FONT_TOOL}"
            DEPFILE "${dep}"
            COMMENT "글꼴 굽기 ${rel}"
            VERBATIM)
        list(APPEND outputs "${yrfont}" "${header}")
    endforeach()

    add_custom_target(${name} DEPENDS ${outputs} SOURCES ${sources})
    set_target_properties(${name} PROPERTIES FOLDER "fonts")
    set(${name}_INCLUDE_DIR "${out_root}" PARENT_SCOPE)
    set_property(TARGET ${name} PROPERTY YR_FONT_INCLUDE_DIR "${out_root}")
endfunction()

function(yr_target_fonts target name)
    get_property(dir TARGET ${name} PROPERTY YR_FONT_INCLUDE_DIR)
    target_include_directories(${target} PRIVATE "${dir}")
    add_dependencies(${target} ${name})
endfunction()
