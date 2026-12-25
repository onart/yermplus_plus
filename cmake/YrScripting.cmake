# 굽는 스크립트(spec-37 JIa·JIb — .yrs 선언 → C++ 헤더·등록). 도구(tools/yr_scripting)는 호스트 실행 파일이라 이 구성 안에서 만들지 않고 찾기만 합니다.
# 엔진 구성(CMakeLists.txt)과 게임 DLL 쪽(cmake/YrGameDll.cmake)이 모두 include 합니다.
#
# 게임 쪽은 따로 부르지 않습니다. 세 길(yr_add_game_dll — 동적·내보내기, yr_add_ouroboros — 정적 툴)이 프로젝트 파일의 "units"(굽기 단위, JIb)를 읽어
# 단위 폴더의 .yrs 를 저절로 다 넣습니다(폴더에 더한 파일은 다시 구성할 때 — CONFIGURE_DEPENDS).
#     PROJECT   읽을 프로젝트 파일. 기본: YERM_PROJECT_FILE(툴이 빌드 때 넘김). 없거나 "units" 가 없으면 빈 등록만.
# 단위마다(산출은 <빌드>/yrs/<대상 이름>/<단위>/, 그 폴더가 대상의 include 경로):
#   스텁   단위 폴더의 .h(있으면) → stubs/<단위>.yrstub, 단위가 "engine" 을 참조하면 엔진 모듈 표(src/yr_modules.json)마다 stubs/<모듈>.yrstub
#          (yr_scripting --stub, clang 은 YR_SCRIPTING_CLANG — 비면 vswhere 로 찾은 Visual Studio 의 LLVM clang-cl). 다시 만들기는 clang depfile.
#   생성   yr_scripting --project --unit → <원본>.yrs.h·<단위>.yrs.h·<단위>.yrs.reg.cpp(registerHardParts_<단위>), 원본마다 몸체 <원본>.yrs.cpp. 모든 단위의 .yrs 를 읽음(이름 겹침 검사).
# 대상마다 yrs/<대상>/hard_parts.cpp 가 yr::game::registerHardParts 하나로 단위 등록을 참조 차례(참조되는 단위 먼저)대로 부릅니다(들머리가 부름).
# 같은 파일에 yr::game::scriptPolicy() — 프로젝트 파일의 units.<이름>.permissions·scriptSigners 만 뽑은 해석 단위 권한 정책 글(ScriptPolicy 꼴, 내보낸 게임이 읽음).
#
# 산출은 내용이 바뀔 때만 다시 써서, 몸체만 바뀐 스크립트는 그것을 쓰는 C++ 를 다시 짓지 않습니다(OUTPUT 은 표지 파일, 산출은 BYPRODUCTS).

# 기본 자리는 cmake/YrTools.cmake 가 정함(최상위 <엔진>/build/tools, 서브모듈 꼴은 전역 폴더 YERM_TOOLS_DIR — spec-50 SM2)
set(_yr_scripting_tool_default "${YR_TOOL_BIN_yr_scripting}/yr_scripting${_yr_tool_suffix}")
get_filename_component(_yr_scripting_tool_default "${_yr_scripting_tool_default}" ABSOLUTE)
get_filename_component(_yr_scripting_src "${CMAKE_CURRENT_LIST_DIR}/../src" ABSOLUTE)
set(YR_SCRIPTING_TOOL "${_yr_scripting_tool_default}" CACHE FILEPATH "호스트용 굽는 스크립트 생성기(tools/yr_scripting) 실행 파일")
set(YR_SCRIPTING_CLANG "" CACHE FILEPATH "스텁을 만들 clang-cl(비면 vswhere 로 Visual Studio 의 LLVM 구성 요소 — 공식 LLVM 을 지어 넣을 자리)")

# 스크립트 쪽 소스는 a*b+c 를 합치지 않음(spec-51 JR6e): 구운 몸체(.yrs.cpp)와 해석 쪽(src/script — VM·엔진 API 표)이 같은 값을 내야 하는데,
# clang·gcc 의 기본 FMA 합침(-ffp-contract=on)이면 TU 마다 inline 된 엔진 수학(length·dot·cross 등)이 달리 합쳐져 android 에서 1 ulp
# 어긋남(unit/scriptdiff). MSVC 는 기본으로 합치지 않음. 엔진 나머지의 합침은 그대로. 소스 속성은 디렉터리 범위 — 대상을 만드는 곳에서 부름.
function(yr_script_fp_strict)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            set_property(SOURCE ${ARGN} APPEND PROPERTY COMPILE_OPTIONS "/clang:-ffp-contract=off")
        else()
            set_property(SOURCE ${ARGN} APPEND PROPERTY COMPILE_OPTIONS "-ffp-contract=off")
        endif()
    endif()
endfunction()
set(YERM_PROJECT_FILE "" CACHE FILEPATH "굽는 스크립트의 \"units\"·\"parts\" 를 읽을 프로젝트 파일(project.yrproject — 툴이 빌드 때 넘김)")

# 스텁용 clang-cl 경로를 out 에(못 찾으면 FATAL_ERROR).
function(_yr_scripting_clang out)
    if(YR_SCRIPTING_CLANG)
        set(${out} "${YR_SCRIPTING_CLANG}" PARENT_SCOPE)
        return()
    endif()
    set(vswhere "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer/vswhere.exe")
    if(EXISTS "${vswhere}")
        execute_process(COMMAND "${vswhere}" -latest -products * -property installationPath OUTPUT_VARIABLE vs OUTPUT_STRIP_TRAILING_WHITESPACE)
        file(TO_CMAKE_PATH "${vs}" vs)
        if(EXISTS "${vs}/VC/Tools/Llvm/x64/bin/clang-cl.exe")
            set(${out} "${vs}/VC/Tools/Llvm/x64/bin/clang-cl.exe" PARENT_SCOPE)
            return()
        endif()
    endif()
    message(FATAL_ERROR "굽는 스크립트 스텁에 쓸 clang-cl 이 없습니다 — Visual Studio 의 \"C++ Clang tools for Windows\" 구성 요소를 깔거나 -DYR_SCRIPTING_CLANG=<clang-cl.exe> 로 알려 주십시오.")
endfunction()

# 세 길이 쓰는 안쪽 함수. <name> 은 부른 쪽의 대상 이름(같은 폴더의 다른 부름과 산출 자리를 나눔).
# <out_sources> 에 넣을 소스(hard_parts.cpp + 단위마다 <단위>.yrs.reg.cpp·몸체 <원본>.yrs.cpp), <out_includes> 에 include 폴더들, <out_target> 에 생성 대상(없으면 빈 글).
#   _yr_hard_scripts(<name> <out_sources> <out_includes> <out_target> PROJECT <파일>)
function(_yr_hard_scripts name out_sources out_includes out_target)
    cmake_parse_arguments(A "" "PROJECT" "" ${ARGN})
    set(out "${CMAKE_CURRENT_BINARY_DIR}/yrs/${name}")
    set(units "")
    # 해석 단위 권한 정책(spec-51 「JR 남은 것」 — ScriptPolicy): 프로젝트 파일의 units.<이름>.permissions 와 scriptSigners 만 뽑은 JSON 글을
    # hard_parts.cpp 의 yr::game::scriptPolicy() 로 구움(내보낸 게임의 호스트가 읽음 — exe 옆 game.json 을 고쳐 권한을 올릴 수 없게).
    set(policy_units "")
    set(policy_signers "[]")
    if(A_PROJECT)
        get_filename_component(project "${A_PROJECT}" ABSOLUTE)
        if(NOT EXISTS "${project}")
            message(FATAL_ERROR "굽는 스크립트: 프로젝트 파일이 없습니다: ${project}")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${project}")
        file(READ "${project}" project_text)
        string(JSON signers_json ERROR_VARIABLE no_signers GET "${project_text}" scriptSigners)
        if(NOT no_signers)
            set(policy_signers "${signers_json}")
        endif()
        string(JSON units_json ERROR_VARIABLE no_units GET "${project_text}" units)
        if(NOT no_units)
            string(JSON n LENGTH "${units_json}")
            if(n GREATER 0)
                math(EXPR last "${n} - 1")
                foreach(i RANGE ${last})
                    string(JSON u MEMBER "${units_json}" ${i})
                    string(JSON perm ERROR_VARIABLE no_perm GET "${units_json}" ${u} permissions)
                    if(NOT no_perm)
                        if(policy_units)
                            string(APPEND policy_units ", ")
                        endif()
                        string(APPEND policy_units "\"${u}\": {\"permissions\": ${perm}}")
                    endif()
                    # 해석 단위(mode "interpreted", spec-51 JR5c)는 굽지 않음 — 내보내기가 원본 묶음을 팩에 넣고 앱이 ScriptRuntime 으로 실음
                    string(JSON mode ERROR_VARIABLE no_mode GET "${units_json}" ${u} mode)
                    if(NOT no_mode AND mode STREQUAL "interpreted")
                        # 게임 DLL 구성(엔진 빌드 밖)에는 이 변수가 없음 — 그 길의 툴·호스트는 늘 모듈을 켠 판
                        if(DEFINED YERM_SCRIPT_RUNTIME AND NOT YERM_SCRIPT_RUNTIME)
                            message(FATAL_ERROR "unit '${u}' is interpreted but the script runtime is not built (YERM_SCRIPT_RUNTIME=OFF) - add SCRIPT_RUNTIME to YERM_MODULES or export.modules: ${project}")
                        endif()
                        continue()
                    endif()
                    list(APPEND units "${u}")
                endforeach()
            endif()
        endif()
    endif()
    set(policy_cpp "
    // 해석 단위 권한 정책(spec-51 — src/script/yr_script_policy.h 의 꼴, 프로젝트 파일에서 뽑음)
    const char* scriptPolicy() {
        return R\"yrpolicy({\"units\": {${policy_units}}, \"scriptSigners\": ${policy_signers}})yrpolicy\";
    }
")
    set(${out_target} "" PARENT_SCOPE)
    if(NOT units)
        # 굽기 단위 없음: 빈 등록(내용이 같으면 다시 쓰지 않음)
        file(CONFIGURE OUTPUT "${out}/hard_parts.cpp" CONTENT
"// 생성 파일(cmake/YrScripting.cmake, spec-37) - 굽기 단위가 없는 대상의 빈 등록.
#include \"core/yr_stage.h\"

namespace yr::game {
    void registerHardParts(StageRegistry&) {}
${policy_cpp}}
")
        set(${out_sources} "${out}/hard_parts.cpp" PARENT_SCOPE)
        set(${out_includes} "" PARENT_SCOPE)
        return()
    endif()
    if(NOT EXISTS "${YR_SCRIPTING_TOOL}")
        message(FATAL_ERROR
            "굽는 스크립트 생성기가 없습니다: ${YR_SCRIPTING_TOOL}\n"
            "먼저 호스트에서 도구를 빌드하십시오(scripts/build.bat·build.sh 는 알아서 합니다):\n"
            "  cmake -S tools/yr_scripting -B build/tools/yr_scripting\n"
            "  cmake --build build/tools/yr_scripting --config Release\n"
            "다른 곳에 있으면 -DYR_SCRIPTING_TOOL=<경로> 로 알려 주십시오.")
    endif()
    get_filename_component(project_dir "${project}" DIRECTORY)

    # 단위마다 폴더·참조·원본·C++ 헤더
    set(all_scripts "")
    set(engine_used OFF)
    foreach(u ${units})
        string(JSON folder GET "${units_json}" ${u} folder)
        get_filename_component(folder "${folder}" ABSOLUTE BASE_DIR "${project_dir}")
        set(unit_folder_${u} "${folder}")
        set(unit_refs_${u} "")
        string(JSON refs_json ERROR_VARIABLE no_refs GET "${units_json}" ${u} refs)
        if(NOT no_refs)
            string(JSON rn LENGTH "${refs_json}")
            if(rn GREATER 0)
                math(EXPR rlast "${rn} - 1")
                foreach(k RANGE ${rlast})
                    string(JSON ref GET "${refs_json}" ${k})
                    list(APPEND unit_refs_${u} "${ref}")
                    if(ref STREQUAL "engine")
                        set(engine_used ON)
                    endif()
                endforeach()
            endif()
        endif()
        file(GLOB_RECURSE scripts CONFIGURE_DEPENDS "${folder}/*.yrs")
        file(GLOB_RECURSE headers CONFIGURE_DEPENDS "${folder}/*.h")
        set(unit_scripts_${u} ${scripts})
        set(unit_headers_${u} ${headers})
        list(APPEND all_scripts ${scripts})
    endforeach()

    # 스텁: 단위 C++(헤더가 있으면)·엔진 모듈(엔진을 참조하는 단위가 있으면)
    set(stubs "")
    set(stub_includes -I "${_yr_scripting_src}" -I "${_yr_scripting_src}/core")
    # 플랫폼은 대상의 것(스텁은 호스트 clang 이 읽지만 WINDOWS_ONLY·ANDROID_ONLY 등은 대상 기준), 백엔드는 이름만 읽으므로 아무것이나 하나
    # (yr_config.h 가 정확히 하나를 요구).
    if(ANDROID)
        set(stub_defines -D YR_PLATFORM_ANDROID -D YR_USE_VULKAN)
    elseif(EMSCRIPTEN)
        set(stub_defines -D YR_PLATFORM_WEB -D YR_USE_WEBGPU)
    elseif(WIN32)
        set(stub_defines -D YR_PLATFORM_WINDOWS -D YR_USE_VULKAN)
    else()
        set(stub_defines -D YR_PLATFORM_LINUX -D YR_USE_VULKAN)
    endif()
    foreach(u ${units})
        if(unit_headers_${u})
            _yr_scripting_clang(clang)
            set(stub "${out}/stubs/${u}.yrstub")
            add_custom_command(
                OUTPUT "${stub}"
                COMMAND "${YR_SCRIPTING_TOOL}" --stub --clang "${clang}" --name ${u} --out "${stub}" --depfile "${stub}.d"
                        ${stub_includes} -I "${unit_folder_${u}}" ${stub_defines} --headers ${unit_headers_${u}}
                DEPENDS ${unit_headers_${u}} "${YR_SCRIPTING_TOOL}"
                DEPFILE "${stub}.d"
                COMMENT "굽기 단위 C++ 스텁 ${u}"
                VERBATIM)
            list(APPEND stubs "${stub}")
        endif()
    endforeach()
    if(engine_used)
        _yr_scripting_clang(clang)
        set(modules_file "${_yr_scripting_src}/yr_modules.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${modules_file}")
        file(READ "${modules_file}" modules_text)
        string(JSON mn LENGTH "${modules_text}")
        math(EXPR mlast "${mn} - 1")
        foreach(i RANGE ${mlast})
            string(JSON module MEMBER "${modules_text}" ${i})
            if(module MATCHES "^//")
                continue()
            endif()
            string(JSON list_json GET "${modules_text}" ${module})
            string(JSON hn LENGTH "${list_json}")
            set(module_headers "")
            math(EXPR hlast "${hn} - 1")
            foreach(k RANGE ${hlast})
                string(JSON h GET "${list_json}" ${k})
                list(APPEND module_headers "${_yr_scripting_src}/${h}")
            endforeach()
            set(stub "${out}/stubs/${module}.yrstub")
            add_custom_command(
                OUTPUT "${stub}"
                COMMAND "${YR_SCRIPTING_TOOL}" --stub --clang "${clang}" --name ${module} --out "${stub}" --depfile "${stub}.d"
                        --spell-root "${_yr_scripting_src}" ${stub_includes} ${stub_defines} --headers ${module_headers}
                DEPENDS ${module_headers} "${modules_file}" "${YR_SCRIPTING_TOOL}"
                DEPFILE "${stub}.d"
                COMMENT "엔진 모듈 스텁 ${module}"
                VERBATIM)
            list(APPEND stubs "${stub}")
        endforeach()
    endif()
    set(stub_args "")
    foreach(stub ${stubs})
        list(APPEND stub_args --stub "${stub}")
    endforeach()

    # 생성: 단위마다(모든 단위의 원본을 읽음 — 보이는 것은 자기·참조 단위만, 내는 것은 그 단위 것만)
    set(sources "")
    set(includes "")
    set(stamps "")
    foreach(u ${units})
        set(dir "${out}/${u}")
        set(byproducts "${dir}/${u}.yrs.h" "${dir}/${u}.yrs.reg.cpp")
        set(body_sources "")
        foreach(script ${unit_scripts_${u}})
            file(RELATIVE_PATH rel "${unit_folder_${u}}" "${script}")
            string(REGEX REPLACE "\\.yrs$" "" stem "${rel}")
            list(APPEND byproducts "${dir}/${stem}.yrs.h" "${dir}/${stem}.yrs.cpp")
            list(APPEND body_sources "${dir}/${stem}.yrs.cpp")
        endforeach()
        set(stamp "${dir}/yrs.stamp")
        add_custom_command(
            OUTPUT "${stamp}"
            BYPRODUCTS ${byproducts}
            COMMAND "${YR_SCRIPTING_TOOL}" --project "${project}" --unit ${u} --out "${dir}" --stamp "${stamp}" --depfile "${dir}/yrs.d" ${stub_args}
            DEPENDS ${all_scripts} ${stubs} "${project}" "${YR_SCRIPTING_TOOL}"
            DEPFILE "${dir}/yrs.d"
            COMMENT "굽는 스크립트 단위 ${u}"
            VERBATIM)
        set_source_files_properties("${dir}/${u}.yrs.reg.cpp" PROPERTIES GENERATED TRUE)
        list(APPEND sources "${dir}/${u}.yrs.reg.cpp" ${body_sources})
        set_source_files_properties(${body_sources} PROPERTIES GENERATED TRUE)
        yr_script_fp_strict(${body_sources})
        list(APPEND includes "${dir}")
        list(APPEND stamps "${stamp}")
    endforeach()

    # 모으는 등록: 참조되는 단위 먼저(순환은 툴·생성기가 막음 — 여기서는 단위 수만큼 돌아 남은 것을 뒤에)
    set(ordered "")
    set(left ${units})
    list(LENGTH units count)
    foreach(pass RANGE ${count})
        foreach(u ${left})
            set(ready ON)
            foreach(ref ${unit_refs_${u}})
                if(NOT ref STREQUAL "engine" AND NOT ref IN_LIST ordered)
                    set(ready OFF)
                endif()
            endforeach()
            if(ready)
                list(APPEND ordered ${u})
            endif()
        endforeach()
        list(REMOVE_ITEM left ${ordered})
    endforeach()
    list(APPEND ordered ${left})
    set(decls "")
    set(calls "")
    foreach(u ${ordered})
        string(APPEND decls "    void registerHardParts_${u}(StageRegistry& registry);\n")
        string(APPEND calls "        registerHardParts_${u}(registry);\n")
    endforeach()
    file(CONFIGURE OUTPUT "${out}/hard_parts.cpp" CONTENT
"// 생성 파일(cmake/YrScripting.cmake, spec-37 JIb) - 굽기 단위 등록을 참조 차례대로 부름(들머리가 registerParts 뒤에 부름).
#include \"core/yr_stage.h\"

namespace yr::game {
${decls}
    void registerHardParts(StageRegistry& registry) {
${calls}    }
${policy_cpp}}
")
    list(APPEND sources "${out}/hard_parts.cpp")

    set(target "${name}_hard_scripts")
    add_custom_target(${target} DEPENDS ${stamps} SOURCES ${all_scripts})
    set_target_properties(${target} PROPERTIES FOLDER "scripts")
    set(${out_sources} ${sources} PARENT_SCOPE)
    set(${out_includes} ${includes} PARENT_SCOPE)
    set(${out_target} ${target} PARENT_SCOPE)
endfunction()
