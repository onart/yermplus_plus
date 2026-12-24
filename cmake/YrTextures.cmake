# 텍스처 굽기(spec-07a K5). 원본 그림(PNG 등) → KTX2. KTX-Software 의 `ktx create` 를 부릅니다. 도구(tools/ktx)는 호스트 실행 파일이라
# 이 구성 안에서 만들지 않고 찾기만 합니다. 구운 .ktx2 는 플랫폼과 무관하고, 런타임은 src/core/yr_ktx2.* 가 직접 읽습니다.
#
#   yr_add_textures(<이름> ROOT <설정 루트> SOURCES <ROOT 기준 경로>...)
#       <이름> 커스텀 타겟과, 산출물 폴더 <이름>_OUTPUT_DIR 을 만듭니다.
#       설정 ROOT/ui/button.texbake → <빌드>/<이름>/ui/button.ktx2
#       팩에 넣으려면 yr_add_pack(... ROOT ${<이름>_OUTPUT_DIR} DEPENDS <이름> ENTRIES "... TEXTURE ui/button ui/button.ktx2")
#
# 설정 파일(.texbake)은 줄마다 `키 = 값`입니다(# 으로 시작하는 줄과 빈 줄은 건너뜀). 값 안에 공백이 있으면 여러 개입니다(inputs).
#   inputs  = <원본>...            필수. 설정 파일 폴더 기준. 2d 는 1장, cube 는 6장(+X -X +Y -Y +Z -Z), array 는 층마다 1장.
#   type    = 2d | array | cube    기본 2d.
#   format  = <VkFormat 이름>      기본 R8G8B8A8_SRGB(ktx --format). encode 가 none 이면 그 포맷 그대로 담깁니다.
#                                  원본 값은 바꾸지 않고 담습니다(_SRGB 면 sRGB 로, 아니면 선형으로 봄 — ktx --assign-tf).
#   encode  = uastc | basis-lz | none   기본 uastc(UASTC LDR 4×4). basis-lz 는 ETC1S.
#   mipmaps = yes | no             기본 yes(밉 사슬을 만듦).
#   zstd    = 0 ~ 22               기본 18(uastc·none 의 초압축 수준, 0 이면 끔). basis-lz 에는 쓰지 않습니다.
#
# 다시 굽는 판단은 설정 파일·원본·도구의 시각입니다. 원본 목록이 바뀌면 구성을 다시 합니다(설정 파일이 CMAKE_CONFIGURE_DEPENDS).
# 도구는 yr_add_textures 를 부를 때만 찾습니다.

# 기본 자리는 cmake/YrTools.cmake 가 정함(최상위 <엔진>/build/tools, 서브모듈 꼴은 전역 폴더 YERM_TOOLS_DIR — spec-50 SM2)
set(_yr_ktx_tool_default "${YR_TOOL_BIN_ktx}/ktx${_yr_tool_suffix}")
set(YR_KTX_TOOL "${_yr_ktx_tool_default}" CACHE FILEPATH "호스트용 KTX2 도구(tools/ktx, KTX-Software 의 ktx) 실행 파일")

function(yr_add_textures name)
    cmake_parse_arguments(A "" "ROOT" "SOURCES" ${ARGN})
    if(NOT A_ROOT OR NOT A_SOURCES)
        message(FATAL_ERROR "yr_add_textures(${name}): ROOT 와 SOURCES 가 필요합니다.")
    endif()
    if(NOT EXISTS "${YR_KTX_TOOL}")
        message(FATAL_ERROR
            "KTX2 도구가 없습니다: ${YR_KTX_TOOL}\n"
            "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build.sh 는 알아서 합니다. KTX-Software 를 한 번 내려받습니다):\n"
            "  cmake -S tools/ktx -B build/tools/ktx -G Ninja\n"
            "  cmake --build build/tools/ktx\n"
            "다른 곳에 있으면 -DYR_KTX_TOOL=<경로> 로 알려 주십시오.")
    endif()
    get_filename_component(root "${A_ROOT}" ABSOLUTE)
    set(out_root "${CMAKE_BINARY_DIR}/${name}")

    set(outputs "")
    set(sources "")
    foreach(rel ${A_SOURCES})
        set(src "${root}/${rel}")
        if(NOT EXISTS "${src}")
            message(FATAL_ERROR "yr_add_textures(${name}): 설정이 없습니다: ${src}")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
        get_filename_component(src_dir "${src}" DIRECTORY)
        get_filename_component(dir "${rel}" DIRECTORY)
        get_filename_component(stem "${rel}" NAME_WE)

        # 설정 읽기
        set(inputs "")
        set(type "2d")
        set(format "R8G8B8A8_SRGB")
        set(encode "uastc")
        set(mipmaps "yes")
        set(zstd "18")
        file(STRINGS "${src}" lines ENCODING UTF-8)
        foreach(line ${lines})
            string(STRIP "${line}" line)
            if(line STREQUAL "" OR line MATCHES "^#")
                continue()
            endif()
            if(NOT line MATCHES "^([a-z]+)[ \t]*=[ \t]*(.*)$")
                message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: '키 = 값' 이 아닌 줄: ${line}")
            endif()
            set(key "${CMAKE_MATCH_1}")
            string(STRIP "${CMAKE_MATCH_2}" value)
            if(key STREQUAL "inputs")
                separate_arguments(inputs UNIX_COMMAND "${value}")
            elseif(key MATCHES "^(type|format|encode|mipmaps|zstd)$")
                set(${key} "${value}")
            else()
                message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: 모르는 키 ${key}")
            endif()
        endforeach()

        list(LENGTH inputs count)
        if(count EQUAL 0)
            message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: inputs 가 없습니다.")
        endif()
        # 원본의 전달 함수를 포맷에 맞춥니다(SRGB 포맷이면 sRGB, 아니면 선형). 그림의 바이트가 바뀌지 않고 그대로 담깁니다.
        # (PNG 에 정보가 없을 때 ktx 는 sRGB 로 보고 UNORM 에 담으며 선형으로 바꾸므로, 노멀·마스크 같은 자료가 달라집니다.)
        if(format MATCHES "_SRGB$")
            set(tf srgb)
        else()
            set(tf linear)
        endif()
        set(args create --format ${format} --assign-tf ${tf})
        if(type STREQUAL "2d")
            if(NOT count EQUAL 1)
                message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: 2d 는 원본이 1장입니다(${count}).")
            endif()
        elseif(type STREQUAL "cube")
            if(NOT count EQUAL 6)
                message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: cube 는 원본이 6장입니다(${count}).")
            endif()
            list(APPEND args --cubemap)
        elseif(type STREQUAL "array")
            list(APPEND args --layers ${count})
        else()
            message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: type 은 2d·array·cube 중 하나입니다: ${type}")
        endif()
        if(encode STREQUAL "uastc" OR encode STREQUAL "basis-lz")
            list(APPEND args --encode ${encode})
            if(NOT YERM_TEXTURE_TRANSCODE)
                message(WARNING "yr_add_textures(${name}): ${rel}: encode = ${encode} 인데 YERM_TEXTURE_TRANSCODE 가 꺼져 있어 이 빌드의 앱은 "
                    "읽지 못합니다(Ktx2File::Result::NOT_BUILT). encode = none 으로 굽거나 옵션을 켜십시오.")
            endif()
        elseif(NOT encode STREQUAL "none")
            message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: encode 는 uastc·basis-lz·none 중 하나입니다: ${encode}")
        endif()
        if(mipmaps STREQUAL "yes")
            list(APPEND args --generate-mipmap)
        elseif(NOT mipmaps STREQUAL "no")
            message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: mipmaps 는 yes·no 입니다: ${mipmaps}")
        endif()
        if(NOT zstd MATCHES "^[0-9]+$" OR zstd GREATER 22)
            message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: zstd 는 0~22 입니다: ${zstd}")
        endif()
        if(NOT zstd EQUAL 0 AND NOT encode STREQUAL "basis-lz")
            list(APPEND args --zstd ${zstd})
        endif()

        set(files "")
        foreach(i ${inputs})
            if(IS_ABSOLUTE "${i}")
                set(f "${i}")
            else()
                set(f "${src_dir}/${i}")
            endif()
            if(NOT EXISTS "${f}")
                message(FATAL_ERROR "yr_add_textures(${name}): ${rel}: 원본이 없습니다: ${f}")
            endif()
            list(APPEND files "${f}")
        endforeach()

        if(dir)
            set(out_dir "${out_root}/${dir}")
        else()
            set(out_dir "${out_root}")
        endif()
        set(ktx2 "${out_dir}/${stem}.ktx2")
        add_custom_command(
            OUTPUT "${ktx2}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${out_dir}"
            COMMAND "${YR_KTX_TOOL}" ${args} ${files} "${ktx2}"
            DEPENDS "${src}" ${files} "${YR_KTX_TOOL}"
            COMMENT "텍스처 굽기 ${rel} (${type}, ${encode})"
            VERBATIM)
        list(APPEND outputs "${ktx2}")
        list(APPEND sources "${src}")
    endforeach()

    add_custom_target(${name} DEPENDS ${outputs} SOURCES ${sources})
    set_target_properties(${name} PROPERTIES FOLDER "textures")
    set(${name}_OUTPUT_DIR "${out_root}" PARENT_SCOPE)
endfunction()
