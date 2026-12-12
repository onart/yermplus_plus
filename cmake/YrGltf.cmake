# glTF 가져오기(spec-07b K6c). glTF·glb → 메시·머티리얼 속성 표·모델·KTX2 + yr_pack 목록(tools/yr_gltf). 도구는 호스트 실행 파일이라
# 이 구성 안에서 만들지 않고 찾기만 합니다. 산출물은 플랫폼과 무관합니다.
#
#   yr_add_gltf(<이름> INPUT <in.gltf|in.glb> PATH <가상 경로 머리> [BUNDLE <묶음>] [PIPELINES <a.yrpipe>...] [ARGS <도구 인자>...])
#       <이름> 커스텀 타겟과 산출물 폴더 <빌드>/<이름> 을 만들고, 부른 쪽에 목록 파일 경로 <이름>_LIST 를 둡니다
#       (<폴더>/<입력 이름>.yrpack.lst, 파일 경로는 그 폴더 기준). 인자의 뜻은 tools/yr_gltf/yr_gltf.cpp 머리 주석입니다.
#       PIPELINES 가 없으면 도구의 기본(src/scene/lit.yrpipe)입니다. ARGS 는 그대로 넘깁니다(--optimize, --lod 3 등).
#       팩에 넣으려면 yr_add_pack(... DEPENDS <이름> ENTRIES "include ${<이름>_LIST}") — 목록을 빌드 때 끼웁니다(yr_pack 의 include 줄).
#
# 다시 굽는 판단은 도구가 쓰는 depfile(glTF·버퍼·이미지·기술 파일)과 도구 실행 파일의 시각입니다. 텍스처 굽기는 KTX 도구(YR_KTX_TOOL)를 씁니다.

if(CMAKE_HOST_WIN32)
    set(_yr_gltf_tool_default "${CMAKE_CURRENT_LIST_DIR}/../build/tools/yr_gltf/bin/yr_gltf.exe")
else()
    set(_yr_gltf_tool_default "${CMAKE_CURRENT_LIST_DIR}/../build/tools/yr_gltf/bin/yr_gltf")
endif()
set(YR_GLTF_TOOL "${_yr_gltf_tool_default}" CACHE FILEPATH "호스트용 glTF 가져오기 도구(tools/yr_gltf) 실행 파일")

function(yr_add_gltf name)
    cmake_parse_arguments(A "" "INPUT;PATH;BUNDLE" "PIPELINES;ARGS" ${ARGN})
    if(NOT A_INPUT OR NOT A_PATH)
        message(FATAL_ERROR "yr_add_gltf(${name}): INPUT 과 PATH 가 필요합니다.")
    endif()
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "yr_add_gltf(${name}): 모르는 인자 ${A_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT EXISTS "${YR_GLTF_TOOL}")
        message(FATAL_ERROR
            "glTF 가져오기 도구가 없습니다: ${YR_GLTF_TOOL}\n"
            "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build.sh 는 알아서 합니다):\n"
            "  cmake -S tools/yr_gltf -B build/tools/yr_gltf\n"
            "  cmake --build build/tools/yr_gltf --config Release\n"
            "다른 곳에 있으면 -DYR_GLTF_TOOL=<경로> 로 알려 주십시오.")
    endif()
    if(NOT EXISTS "${YR_KTX_TOOL}")
        message(FATAL_ERROR "yr_add_gltf(${name}): KTX2 도구가 없습니다: ${YR_KTX_TOOL} (cmake/YrTextures.cmake 머리 주석)")
    endif()
    get_filename_component(input "${A_INPUT}" ABSOLUTE)
    if(NOT EXISTS "${input}")
        message(FATAL_ERROR "yr_add_gltf(${name}): 입력이 없습니다: ${input}")
    endif()
    # 도구의 산출 이름: 입력 이름(확장자 뺌)을 ASCII 소문자로, 공백은 _
    get_filename_component(stem "${input}" NAME_WE)
    string(TOLOWER "${stem}" stem)
    string(REPLACE " " "_" stem "${stem}")

    set(out_dir "${CMAKE_BINARY_DIR}/${name}")
    set(list_file "${out_dir}/${stem}.yrpack.lst")
    set(dep "${out_dir}/${name}.d")
    set(cmd "${YR_GLTF_TOOL}" "${input}" -o "${out_dir}" --path "${A_PATH}" --depfile "${dep}" --ktx "${YR_KTX_TOOL}")
    if(A_BUNDLE)
        list(APPEND cmd --bundle "${A_BUNDLE}")
    endif()
    set(pipes "")
    foreach(p ${A_PIPELINES})
        get_filename_component(pa "${p}" ABSOLUTE)
        list(APPEND cmd --pipeline "${pa}")
        list(APPEND pipes "${pa}")
    endforeach()
    list(APPEND cmd ${A_ARGS})
    add_custom_command(
        OUTPUT "${list_file}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${out_dir}"
        COMMAND ${cmd}
        DEPENDS "${input}" ${pipes} "${YR_GLTF_TOOL}" "${YR_KTX_TOOL}"
        DEPFILE "${dep}"
        COMMENT "glTF 가져오기 ${name} ← ${A_INPUT}"
        VERBATIM)
    add_custom_target(${name} DEPENDS "${list_file}" SOURCES "${input}")
    set_target_properties(${name} PROPERTIES FOLDER "models")
    set(${name}_LIST "${list_file}" PARENT_SCOPE)
endfunction()
