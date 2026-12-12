# 셰이더 굽기. 도구(tools/yr_shaderc)는 호스트 실행 파일이라 이 구성 안에서 만들지 않고 찾기만 합니다.
# 웹·android 처럼 교차 빌드여도 도구는 호스트에서 돌고, 같은 원본에서 그 플랫폼에 필요한 블롭만 굽습니다.
#
#   yr_add_shaders(<이름> ROOT <원본 루트> [NO_ESSL] [INCLUDE <폴더>...] SOURCES <ROOT 기준 경로>...)
#       <이름> 커스텀 타겟과, 산출물 헤더가 들어 있는 폴더 <이름>_INCLUDE_DIR 을 만듭니다.
#       NO_ESSL: ESSL 3.0 블롭을 굽지 않음(다중 표본 텍스처처럼 ESSL 3.0 에 없는 것을 쓰는 빌트인 — 그 백엔드는 쓰지 않음).
#       남는 대상이 없으면(android gles3) 아무것도 굽지 않는 빈 타겟입니다.
#       원본 ROOT/a/b.vert → <빌드>/<이름>/a/b.vert.yrsh(asset 형식) + a/b_vert_yrsh.h(임베드, 배열 b_vert_yrsh 의 extern 선언·크기)
#       + a/b_vert_yrsh.cpp(배열 바이트). 바이트 .cpp 는 정적 라이브러리 <이름>_embed 로 빌드 폴더마다 한 번만 컴파일합니다(spec-22).
#   yr_target_shaders(<타겟> <이름> [<백엔드>])
#       타겟이 그 헤더를 #include "a/b_vert_yrsh.h" 로 쓸 수 있게 하고, 굽기를 먼저 하게 하고, <이름>_embed 를 링크합니다.
#       YERM_SHADER_STRIP 이 켜져 있고 백엔드를 주면(spec-26 — Release·내보내기 판) 그 백엔드의 블롭만 남긴 <이름>_embed_<백엔드> 를
#       대신 씁니다: <빌드>/<이름>_<백엔드>/a/b.vert.yrsh(다 든 컨테이너에서 yr_shaderc --strip 으로 벗긴 것 — 컴파일 없음, 블롭 바이트 같음)
#       + 그 헤더·바이트 .cpp(크기·머리가 달라 헤더도 백엔드마다). 백엔드가 읽는 대상이 이 묶음의 대상 전부와 같으면(android) 벗기지
#       않고 <이름>_embed, 하나도 없으면(NO_ESSL 묶음의 GLES·WebGL — 쓰지 않음) 역시 <이름>_embed 입니다. 엔진이 몰래 고르지 않고 이 칸으로만 정합니다.
#
# 다시 굽는 판단은 CMake 의 DEPFILE(도구가 include 까지 적음)과 도구 실행 파일의 시각만 봅니다.

if(CMAKE_HOST_WIN32)
    set(_yr_tool_default "${CMAKE_CURRENT_LIST_DIR}/../build/tools/yr_shaderc/bin/yr_shaderc.exe")
else()
    set(_yr_tool_default "${CMAKE_CURRENT_LIST_DIR}/../build/tools/yr_shaderc/bin/yr_shaderc")
endif()
set(YR_SHADER_TOOL "${_yr_tool_default}" CACHE FILEPATH "호스트용 셰이더 도구(tools/yr_shaderc) 실행 파일")
if(NOT EXISTS "${YR_SHADER_TOOL}")
    message(FATAL_ERROR
        "셰이더 도구가 없습니다: ${YR_SHADER_TOOL}\n"
        "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build_all.bat 는 알아서 합니다):\n"
        "  cmake -S tools/yr_shaderc -B build/tools/yr_shaderc -G Ninja\n"
        "  cmake --build build/tools/yr_shaderc\n"
        "다른 곳에 있으면 -DYR_SHADER_TOOL=<경로> 로 알려 주십시오.")
endif()

# Release·내보내기 판의 백엔드별 블롭(spec-26 축 2·4). 기본: 단일 구성 생성기의 Release 류에서 켬, 그 밖(Debug·다중 구성)에서 끔.
# T8 내보내기(tool/ouroboros/yr_tool_export)는 켜고 짓습니다. 이미 캐시에 있으면 그 값 그대로입니다.
if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
    set(_yr_shader_strip_default ON)
else()
    set(_yr_shader_strip_default OFF)
endif()
option(YERM_SHADER_STRIP "실행 파일마다 그 백엔드의 셰이더 블롭만 넣습니다(spec-26, <이름>_embed_<백엔드>)" ${_yr_shader_strip_default})

# 백엔드가 읽는 블롭 대상(yr_gfx.h backendShaderTargets 와 같은 짝).
function(_yr_backend_shader_targets backend out_var)
    if(backend STREQUAL "vulkan")
        set(t spirv)
    elseif(backend STREQUAL "d3d11")
        set(t dxbc)
    elseif(backend STREQUAL "d3d12")
        set(t dxil)
    elseif(backend STREQUAL "gl3")
        set(t glsl)
    elseif(backend STREQUAL "gles3")
        set(t essl essl_fetch)
    elseif(backend STREQUAL "webgl")
        set(t essl)
    elseif(backend STREQUAL "webgpu")
        set(t wgsl)
    else()
        message(FATAL_ERROR "셰이더 대상을 정할 수 없는 백엔드: ${backend}")
    endif()
    set(${out_var} "${t}" PARENT_SCOPE)
endfunction()

# 플랫폼에 필요한 블롭. 컨테이너 형식은 같고 블롭 목록만 다릅니다.
# android 의 YERM_ANDROID_BACKEND 는 src/ 에서 정해지므로 함수를 부를 때 읽습니다.
function(_yr_shader_targets out_var)
    if(YR_PLATFORM STREQUAL "windows")
        set(t "spirv,glsl,dxbc,dxil")
    elseif(YR_PLATFORM STREQUAL "linux")
        set(t "spirv,glsl")
    elseif(YR_PLATFORM STREQUAL "android" AND YERM_ANDROID_BACKEND STREQUAL "gles3")
        set(t "essl,essl_fetch")   # essl_fetch: 입력 첨부 셰이더의 framebuffer fetch 판(사슬 엮기, 입력 첨부가 없으면 도구가 만들지 않음)
    elseif(YR_PLATFORM STREQUAL "android")
        set(t "spirv")
    elseif(YR_PLATFORM STREQUAL "web")
        set(t "essl,wgsl")
    else()
        message(FATAL_ERROR "셰이더 대상을 정할 수 없는 플랫폼: ${YR_PLATFORM}")
    endif()
    set(${out_var} "${t}" PARENT_SCOPE)
endfunction()

function(yr_add_shaders name)
    cmake_parse_arguments(A "NO_ESSL" "ROOT" "INCLUDE;SOURCES" ${ARGN})
    if(NOT A_ROOT OR NOT A_SOURCES)
        message(FATAL_ERROR "yr_add_shaders(${name}): ROOT 와 SOURCES 가 필요합니다.")
    endif()
    get_filename_component(root "${A_ROOT}" ABSOLUTE)
    _yr_shader_targets(targets)
    if(A_NO_ESSL)
        string(REPLACE "," ";" targets "${targets}")
        list(REMOVE_ITEM targets essl essl_fetch)
        string(REPLACE ";" "," targets "${targets}")
        if(targets STREQUAL "")
            set(A_SOURCES "")
        endif()
    endif()
    set(out_root "${CMAKE_BINARY_DIR}/${name}")

    set(include_args "")
    foreach(d ${A_INCLUDE})
        get_filename_component(d "${d}" ABSOLUTE)
        list(APPEND include_args -I "${d}")
    endforeach()

    set(outputs "")
    set(embeds "")
    set(sources "")
    set(symbols "")
    foreach(rel ${A_SOURCES})
        set(src "${root}/${rel}")
        if(NOT EXISTS "${src}")
            message(FATAL_ERROR "yr_add_shaders(${name}): 원본이 없습니다: ${src}")
        endif()
        get_filename_component(dir "${rel}" DIRECTORY)
        get_filename_component(file "${rel}" NAME)
        string(REPLACE "." "_" symbol "${file}")
        set(symbol "${symbol}_yrsh")
        # 배열 이름은 파일 이름에서 나오므로, 폴더가 달라도 이름이 같으면 링크 때 겹칩니다. 미리 막습니다.
        if(symbol IN_LIST symbols)
            message(FATAL_ERROR "yr_add_shaders(${name}): 산출물 배열 이름 ${symbol} 이 겹칩니다(${rel}). 파일 이름을 바꾸십시오.")
        endif()
        list(APPEND symbols ${symbol})
        list(APPEND sources "${src}")

        if(dir)
            set(out_dir "${out_root}/${dir}")
        else()
            set(out_dir "${out_root}")
        endif()
        set(yrsh "${out_dir}/${file}.yrsh")
        set(header "${out_dir}/${symbol}.h")
        set(embed "${out_dir}/${symbol}.cpp")
        set(dep "${out_dir}/${file}.d")
        add_custom_command(
            OUTPUT "${yrsh}" "${header}" "${embed}"
            COMMAND "${YR_SHADER_TOOL}" "${src}" -o "${yrsh}" --header "${header}" --source "${embed}" --symbol ${symbol}
                    --depfile "${dep}" --targets ${targets} ${include_args}
            DEPENDS "${src}" "${YR_SHADER_TOOL}"
            DEPFILE "${dep}"
            COMMENT "셰이더 굽기 ${rel} (${targets})"
            VERBATIM)
        list(APPEND outputs "${yrsh}" "${header}" "${embed}")
        list(APPEND embeds "${embed}")
    endforeach()

    add_custom_target(${name} DEPENDS ${outputs} SOURCES ${sources})
    set_target_properties(${name} PROPERTIES FOLDER "shaders")
    # 배열 바이트(빌드 폴더마다 한 번 컴파일, 쓰는 실행 파일들이 같이 링크). 구울 것이 없으면 빈 INTERFACE 입니다.
    if(embeds)
        add_library(${name}_embed STATIC ${embeds})
        target_link_libraries(${name}_embed PRIVATE yr_common)
        add_dependencies(${name}_embed ${name})
        set_target_properties(${name}_embed PROPERTIES FOLDER "shaders")
    else()
        add_library(${name}_embed INTERFACE)
    endif()
    set(${name}_INCLUDE_DIR "${out_root}" PARENT_SCOPE)
    set_property(TARGET ${name} PROPERTY YR_SHADER_INCLUDE_DIR "${out_root}")
    # 벗기기(yr_target_shaders 의 백엔드별 embed)가 쓰는 것: 대상 목록, 원본 ROOT 기준 경로, 배열 이름(같은 차례)
    set_property(TARGET ${name} PROPERTY YR_SHADER_TARGETS "${targets}")
    set_property(TARGET ${name} PROPERTY YR_SHADER_SOURCES "${A_SOURCES}")
    set_property(TARGET ${name} PROPERTY YR_SHADER_SYMBOLS "${symbols}")
endfunction()

function(yr_target_shaders target name)
    get_property(dir TARGET ${name} PROPERTY YR_SHADER_INCLUDE_DIR)
    get_property(all TARGET ${name} PROPERTY YR_SHADER_TARGETS)
    string(REPLACE "," ";" all "${all}")
    set(backend "${ARGV2}")
    set(keep "")
    if(YERM_SHADER_STRIP AND backend)
        _yr_backend_shader_targets(${backend} wanted)
        foreach(t ${all})
            if(t IN_LIST wanted)
                list(APPEND keep ${t})
            endif()
        endforeach()
        list(LENGTH keep nkeep)
        list(LENGTH all nall)
        if(nkeep EQUAL nall)
            set(keep "")   # 다 남음(android) — 공용 embed 그대로
        endif()
    endif()
    if(NOT keep)
        target_include_directories(${target} PRIVATE "${dir}")
        add_dependencies(${target} ${name})
        target_link_libraries(${target} PRIVATE ${name}_embed)
        return()
    endif()

    # 백엔드별 벗긴 embed(묶음·백엔드마다 한 번 — 처음 부를 때 만듦)
    set(strip_root "${CMAKE_BINARY_DIR}/${name}_${backend}")
    if(NOT TARGET ${name}_embed_${backend})
        get_property(rels TARGET ${name} PROPERTY YR_SHADER_SOURCES)
        get_property(syms TARGET ${name} PROPERTY YR_SHADER_SYMBOLS)
        string(REPLACE ";" "," keep_arg "${keep}")
        set(outputs "")
        set(embeds "")
        set(i 0)
        foreach(rel ${rels})
            list(GET syms ${i} symbol)
            math(EXPR i "${i} + 1")
            get_filename_component(sub "${rel}" DIRECTORY)
            get_filename_component(file "${rel}" NAME)
            if(sub)
                set(in_dir "${dir}/${sub}")
                set(out_dir "${strip_root}/${sub}")
            else()
                set(in_dir "${dir}")
                set(out_dir "${strip_root}")
            endif()
            set(yrsh "${out_dir}/${file}.yrsh")
            set(header "${out_dir}/${symbol}.h")
            set(embed "${out_dir}/${symbol}.cpp")
            add_custom_command(
                OUTPUT "${yrsh}" "${header}" "${embed}"
                COMMAND "${YR_SHADER_TOOL}" --strip "${in_dir}/${file}.yrsh" --targets ${keep_arg} -o "${yrsh}"
                        --header "${header}" --source "${embed}" --symbol ${symbol}
                DEPENDS "${in_dir}/${file}.yrsh" "${YR_SHADER_TOOL}"
                COMMENT "셰이더 벗기기 ${rel} (${keep_arg})"
                VERBATIM)
            list(APPEND outputs "${yrsh}" "${header}" "${embed}")
            list(APPEND embeds "${embed}")
        endforeach()
        add_custom_target(${name}_${backend} DEPENDS ${outputs})
        add_dependencies(${name}_${backend} ${name})
        set_target_properties(${name}_${backend} PROPERTIES FOLDER "shaders")
        add_library(${name}_embed_${backend} STATIC ${embeds})
        target_link_libraries(${name}_embed_${backend} PRIVATE yr_common)
        add_dependencies(${name}_embed_${backend} ${name}_${backend})
        set_target_properties(${name}_embed_${backend} PROPERTIES FOLDER "shaders")
    endif()
    target_include_directories(${target} PRIVATE "${strip_root}")
    add_dependencies(${target} ${name}_${backend})
    target_link_libraries(${target} PRIVATE ${name}_embed_${backend})
endfunction()
