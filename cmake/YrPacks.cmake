# 애셋 팩 굽기. 도구(tools/yr_pack)는 호스트 실행 파일이라 이 구성 안에서 만들지 않고 찾기만 합니다.
# 팩(.yrpack)은 플랫폼과 무관합니다. 형식은 src/core/yr_pack_format.h, 런타임은 src/platform/yr_file.h 입니다.
#
#   yr_add_pack(<이름> OUTPUT <assets 기준 경로> [ROOT <폴더>] [EMBED] [DEPENDS <타겟>...]
#               ENTRIES "<묶음> <코덱> <타입> <가상 경로> <파일> [stream]" ...)
#       <이름> 커스텀 타겟을 만들고 <빌드>/<이름>/<OUTPUT> 에 팩을 굽습니다. ENTRIES 의 한 원소가 애셋 하나이고 칸의 뜻은
#       tools/yr_pack/yr_pack.cpp 머리 주석에 있습니다(칸 안에 공백 없음). <파일> 의 상대 경로는 ROOT(기본: 부른 CMakeLists 의 폴더) 기준.
#       DEPENDS 는 애셋을 만드는 타겟(yr_add_textures 등)이고 그것을 먼저 하게 합니다(그 뒤 바뀜은 DEPFILE 이 봄).
#       EMBED 면 아말가메이티드 헤더 <이름>_yrpack.h(배열 <이름>_yrpack 의 extern 선언, 크기 <이름>_yrpack_size)와 바이트 <이름>_yrpack.cpp 도 냅니다.
#       바이트 .cpp 는 정적 라이브러리 <이름>_embed 로 빌드 폴더마다 한 번만 컴파일하고 yr_target_pack 이 링크합니다(spec-22).
#   yr_target_pack(<타겟> <이름>)
#       타겟이 팩을 쓰게 합니다. 굽기를 먼저 하게 하고,
#         PC      실행 파일 옆 assets/<OUTPUT> 로 복사(팩마다 대상 <이름>_copy 하나 — 앱마다 하면 병렬 빌드에서 겹침, E36) → attachAssetPack("<OUTPUT>")
#         web     --preload-file 로 /assets/<OUTPUT> 에 실음   → attachAssetPack("<OUTPUT>")
#         android 파일 팩은 아직 APK 에 넣지 않습니다(gradle 이 저장소 assets/ 만 넣음). EMBED 를 쓰십시오.
#         EMBED   #include "<이름>_yrpack.h" 가 되게 함          → attachAssetPack(<이름>_yrpack, <이름>_yrpack_size)
#
# 다시 굽는 판단은 CMake 의 DEPFILE(도구가 목록·애셋 파일을 적음)과 도구 실행 파일의 시각만 봅니다.
# 목록 파일은 구성 때 내용이 바뀔 때만 다시 씁니다(file(CONFIGURE)).

# 기본 자리는 cmake/YrTools.cmake 가 정함(최상위 <엔진>/build/tools, 서브모듈 꼴은 전역 폴더 YERM_TOOLS_DIR — spec-50 SM2)
set(_yr_pack_tool_default "${YR_TOOL_BIN_yr_pack}/yr_pack${_yr_tool_suffix}")
set(YR_PACK_TOOL "${_yr_pack_tool_default}" CACHE FILEPATH "호스트용 애셋 팩 굽는 도구(tools/yr_pack) 실행 파일")

function(yr_add_pack name)
    cmake_parse_arguments(A "EMBED" "OUTPUT;ROOT" "ENTRIES;DEPENDS" ${ARGN})
    if(NOT A_OUTPUT OR NOT A_ENTRIES)
        message(FATAL_ERROR "yr_add_pack(${name}): OUTPUT 과 ENTRIES 가 필요합니다.")
    endif()
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "yr_add_pack(${name}): 모르는 인자 ${A_UNPARSED_ARGUMENTS}")
    endif()
    if(IS_ABSOLUTE "${A_OUTPUT}" OR A_OUTPUT MATCHES "\\.\\.")
        message(FATAL_ERROR "yr_add_pack(${name}): OUTPUT 은 assets 기준 상대 경로입니다: ${A_OUTPUT}")
    endif()
    if(NOT EXISTS "${YR_PACK_TOOL}")
        message(FATAL_ERROR
            "애셋 팩 굽는 도구가 없습니다: ${YR_PACK_TOOL}\n"
            "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build.sh 는 알아서 합니다):\n"
            "  cmake -S tools/yr_pack -B build/tools/yr_pack\n"
            "  cmake --build build/tools/yr_pack --config Release\n"
            "다른 곳에 있으면 -DYR_PACK_TOOL=<경로> 로 알려 주십시오.")
    endif()
    if(A_ROOT)
        get_filename_component(root "${A_ROOT}" ABSOLUTE)
    else()
        set(root "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()

    set(out_root "${CMAKE_BINARY_DIR}/${name}")
    set(pack "${out_root}/${A_OUTPUT}")
    set(list_file "${out_root}/${name}.yrpack.list")
    set(dep "${out_root}/${name}.yrpack.d")
    string(MAKE_C_IDENTIFIER "${name}" symbol)
    set(symbol "${symbol}_yrpack")
    set(header "${out_root}/${symbol}.h")

    set(content "# yr_add_pack(${name}) 이 만든 목록입니다. 고치지 마십시오.\n")
    foreach(e ${A_ENTRIES})
        string(APPEND content "${e}\n")
    endforeach()
    set(YR_PACK_LIST_CONTENT "${content}")
    file(CONFIGURE OUTPUT "${list_file}" CONTENT "@YR_PACK_LIST_CONTENT@" @ONLY)

    set(outputs "${pack}")
    set(cmd "${YR_PACK_TOOL}" "${list_file}" -o "${pack}" --root "${root}" --depfile "${dep}")
    if(A_EMBED)
        set(embed "${out_root}/${symbol}.cpp")
        list(APPEND outputs "${header}" "${embed}")
        list(APPEND cmd --header "${header}" --source "${embed}" --symbol ${symbol})
    endif()
    add_custom_command(
        OUTPUT ${outputs}
        COMMAND ${cmd}
        DEPENDS "${list_file}" "${YR_PACK_TOOL}"
        DEPFILE "${dep}"
        COMMENT "애셋 팩 굽기 ${name} → ${A_OUTPUT}"
        VERBATIM)

    add_custom_target(${name} DEPENDS ${outputs})
    if(A_DEPENDS)
        add_dependencies(${name} ${A_DEPENDS})
    endif()
    if(A_EMBED)
        add_library(${name}_embed STATIC "${embed}")
        target_link_libraries(${name}_embed PRIVATE yr_common)
        add_dependencies(${name}_embed ${name})
        set_target_properties(${name}_embed PROPERTIES FOLDER "packs")
    endif()
    set_target_properties(${name} PROPERTIES FOLDER "packs")
    if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
        get_filename_component(odir "${A_OUTPUT}" DIRECTORY)
        add_custom_target(${name}_copy
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets/${odir}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${pack}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets/${A_OUTPUT}"
            VERBATIM)
        add_dependencies(${name}_copy ${name})
        set_target_properties(${name}_copy PROPERTIES FOLDER "packs")
    endif()
    set_property(TARGET ${name} PROPERTY YR_PACK_FILE "${pack}")
    set_property(TARGET ${name} PROPERTY YR_PACK_OUTPUT "${A_OUTPUT}")
    set_property(TARGET ${name} PROPERTY YR_PACK_EMBED ${A_EMBED})
    set_property(TARGET ${name} PROPERTY YR_PACK_INCLUDE_DIR "${out_root}")
endfunction()

function(yr_target_pack target name)
    get_property(pack TARGET ${name} PROPERTY YR_PACK_FILE)
    get_property(output TARGET ${name} PROPERTY YR_PACK_OUTPUT)
    get_property(embed TARGET ${name} PROPERTY YR_PACK_EMBED)
    get_property(dir TARGET ${name} PROPERTY YR_PACK_INCLUDE_DIR)
    add_dependencies(${target} ${name})
    if(embed)
        target_include_directories(${target} PRIVATE "${dir}")
        target_link_libraries(${target} PRIVATE ${name}_embed)
    endif()
    if(YR_PLATFORM STREQUAL "web")
        target_link_options(${target} PRIVATE "SHELL:--preload-file ${pack}@/assets/${output}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${pack}")
    elseif(YR_PLATFORM STREQUAL "android")
        # 파일 팩은 아직 APK 에 넣지 않습니다(위 머리 주석). EMBED 만 씁니다.
    else()
        add_dependencies(${target} ${name}_copy)
    endif()
endfunction()
