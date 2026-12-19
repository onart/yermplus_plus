# MSVC 헤더 의존(/showIncludes) 접두어를 빌드 때 바이트에 맞춥니다(백로그 ND).
#
# 한국어 cl 은 /showIncludes 줄을 「참고: 포함 파일: 」로 찍고, 그 바이트는 그때 콘솔 코드 페이지를 따릅니다. ninja 는
# rules.ninja 의 msvc_deps_prefix 와 cl 출력을 바이트로 맞춰 헤더 의존을 적는데, CMake 는 이 접두어를 안에서 UTF-8 로
# 들고 있다가 generate 때 **그 순간 콘솔 코드 페이지**로 바꿔 씁니다. 그래서 CP949 콘솔에서 configure 한 폴더를 chcp 65001
# 아래(scripts/build.bat·testrec)에서 지으면 하나도 안 맞아 ninja 가 의존을 0 개로 적고(#deps 0), 헤더를 바꿔도 obj 를
# 다시 짓지 않습니다(옛 서명 링크 실패·옛 크기 new 로 힙 손상). VSLANG=1033 은 VS 영어 언어 팩이 없으면 듣지 않습니다.
#
# 두 가지로 씁니다.
#   include(YrMsvcDeps)        최상위 CMakeLists 의 project() 바로 뒤(엔진·tools/*). 접두어가 ASCII 가 아니면(한국어 등)
#                              콘솔을 65001 로 바꾸고 그 아래에서 cl 을 다시 돌려 접두어를 덮어씁니다 — generate 가 UTF-8
#                              바이트로 쓰므로 누가 어느 코드 페이지에서 configure 해도 빌드(65001)와 같습니다.
#                              CP949 콘솔에서 손으로 cmake 를 부르면 끝난 뒤에도 그 콘솔은 65001 로 남습니다(메시지로 알림).
#                              ninja 는 최상위 디렉터리의 변수만 읽으므로 하위 디렉터리에서 include 하면 듣지 않습니다.
#                              빌드 쪽은 cmake/yr_cl_deps.c 런처를 지어 C·C++ 컴파일러 앞에 끼웁니다(CMAKE_<LANG>_COMPILER_LAUNCHER).
#                              cl 은 빌드하는 콘솔의 코드 페이지(콘솔이 없으면 ANSI)로 찍으므로, 런처가 접두어만 UTF-8 로 바꿔
#                              ninja 에 넘깁니다 — vcvars 뒤 949 콘솔에서 cmake --build 를 바로 불러도 헤더 의존이 잡힙니다.
#   cmake -DYR_DIR=<빌드 폴더> -P cmake/YrMsvcDeps.cmake
#                              검사기(build.bat·testrec 이 빌드 전에 부름). 그 폴더 rules.ninja 의 접두어 바이트가 지금 콘솔에서
#                              cl 이(런처가 걸린 폴더면 런처를 거쳐) 찍는 바이트와 같은지 보고, 다르면 멈추고 다시 configure 하는 길을 알립니다(몰래 고치지 않음).
#                              rules.ninja 가 없거나 접두어가 없으면(구성 전·MSVC 아님) 그냥 통과.

# cl /showIncludes 를 한 번 돌려 출력을 돌려줍니다. dir: 작업 폴더, compiler: cl 경로, out: 출력 변수, encoding: execute_process ENCODING,
# 다음 인자(있으면): cl 앞에 끼울 런처(yr_cl_deps.exe) — 빌드가 부르는 꼴 그대로.
# bat 하나로 chcp 65001 과 cl 을 같은 cmd 안에서 돌립니다(콘솔이 없을 때 — IDE 가 파이프로 부를 때 — 도 cl 이 UTF-8 로 찍게).
function(_yr_msvc_deps_run dir compiler chcp out encoding)
    file(MAKE_DIRECTORY ${dir})
    file(WRITE ${dir}/foo.h "\n")
    file(WRITE ${dir}/main.c "#include \"foo.h\"\nint main(void){return 0;}\n")
    file(TO_NATIVE_PATH "${compiler}" _cl)
    set(_bat "@echo off\r\n")
    if(chcp)
        string(APPEND _bat "chcp 65001 >nul\r\n")
    endif()
    set(_launch "")
    if(ARGV5)
        file(TO_NATIVE_PATH "${ARGV5}" _launch)
        set(_launch "\"${_launch}\" ")
    endif()
    string(APPEND _bat "${_launch}\"${_cl}\" /nologo /showIncludes /c main.c\r\n")
    file(WRITE ${dir}/show.bat "${_bat}")
    # 전체 경로로 부름: NoDefaultCurrentDirectoryInExePath 가 켜진 환경에서는 cmd 가 현재 폴더의 bat 를 찾지 않음.
    file(TO_NATIVE_PATH "${dir}/show.bat" _nbat)
    execute_process(COMMAND cmd /d /c "${_nbat}"
        WORKING_DIRECTORY ${dir}
        OUTPUT_VARIABLE _out ERROR_VARIABLE _err RESULT_VARIABLE _res
        ENCODING ${encoding})
    if(NOT _res EQUAL 0)
        set(_out "")
    endif()
    set(${out} "${_out}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------ 검사기(-P)
if(CMAKE_SCRIPT_MODE_FILE)
    if(NOT YR_DIR)
        message(FATAL_ERROR "YrMsvcDeps: -DYR_DIR=<빌드 폴더> 가 필요합니다.")
    endif()
    get_filename_component(YR_DIR "${YR_DIR}" ABSOLUTE)
    set(_rules "${YR_DIR}/CMakeFiles/rules.ninja")
    if(NOT EXISTS "${_rules}" OR NOT EXISTS "${YR_DIR}/CMakeCache.txt")
        return()
    endif()
    # rules.ninja 의 접두어 바이트(16진). 줄 하나를 찾아 줄 끝(0d·0a)까지 바이트 단위로 읽습니다.
    file(READ "${_rules}" _hex HEX)
    string(HEX "msvc_deps_prefix = " _key)
    string(FIND "${_hex}" "${_key}" _at)
    if(_at EQUAL -1)
        return()
    endif()
    math(EXPR _odd "${_at} % 2")
    if(_odd)
        message(FATAL_ERROR "YrMsvcDeps: ${_rules} 를 읽지 못했습니다(접두어 자리가 바이트 경계가 아님).")
    endif()
    string(LENGTH "${_key}" _klen)
    math(EXPR _at "${_at} + ${_klen}")
    string(LENGTH "${_hex}" _len)
    set(_want "")
    while(_at LESS _len)
        string(SUBSTRING "${_hex}" ${_at} 2 _b)
        if(_b STREQUAL "0d" OR _b STREQUAL "0a")
            break()
        endif()
        string(APPEND _want "${_b}")
        math(EXPR _at "${_at} + 2")
    endwhile()
    if(_want STREQUAL "")
        return()
    endif()
    # 이 폴더의 컴파일러(C++ 가 없으면 C)를 지금 콘솔 그대로 돌림 — 빌드가 볼 바이트.
    file(STRINGS "${YR_DIR}/CMakeCache.txt" _cc REGEX "^CMAKE_CXX_COMPILER:[A-Z]+=")
    if(NOT _cc)
        file(STRINGS "${YR_DIR}/CMakeCache.txt" _cc REGEX "^CMAKE_C_COMPILER:[A-Z]+=")
    endif()
    string(REGEX REPLACE "^[^=]*=" "" _cc "${_cc}")
    file(STRINGS "${YR_DIR}/CMakeCache.txt" _src REGEX "^CMAKE_HOME_DIRECTORY:[A-Z]+=")
    string(REGEX REPLACE "^[^=]*=" "" _src "${_src}")
    if(NOT EXISTS "${_cc}")
        message(FATAL_ERROR "YrMsvcDeps: ${YR_DIR} 의 컴파일러를 찾지 못했습니다: ${_cc}")
    endif()
    # 런처(cmake/yr_cl_deps.c)가 걸린 폴더는 빌드처럼 런처를 거쳐 돌림 — 그러면 어느 콘솔에서든 UTF-8 접두어가 나와 통과.
    # 런처가 없는 옛 폴더는 cl 을 그대로 돌려, 콘솔이 65001 이 아니면 멈춥니다(다시 configure 하면 런처가 들어감).
    set(_launch "")
    file(STRINGS "${YR_DIR}/build.ninja" _uses REGEX "yr_cl_deps\\.exe" LIMIT_COUNT 1)
    if(_uses AND EXISTS "${YR_DIR}/CMakeFiles/YrMsvcDeps/launcher/yr_cl_deps.exe")
        set(_launch "${YR_DIR}/CMakeFiles/YrMsvcDeps/launcher/yr_cl_deps.exe")
    endif()
    _yr_msvc_deps_run("${YR_DIR}/CMakeFiles/YrMsvcDeps" "${_cc}" OFF _out NONE "${_launch}")
    if(_out STREQUAL "")
        message(FATAL_ERROR "YrMsvcDeps: ${_cc} /showIncludes 를 돌리지 못했습니다(${YR_DIR}/CMakeFiles/YrMsvcDeps).")
    endif()
    string(HEX "${_out}" _got)
    string(FIND "${_got}" "${_want}" _hit)
    if(_hit EQUAL -1)
        execute_process(COMMAND cmd /d /c chcp OUTPUT_VARIABLE _cp)
        string(REGEX MATCH "[0-9]+" _cp "${_cp}")
        file(TO_NATIVE_PATH "${YR_DIR}" _ndir)
        file(TO_NATIVE_PATH "${_src}" _nsrc)
        message(FATAL_ERROR
            "[yerm] 헤더 의존 접두어가 맞지 않습니다: ${_ndir}\n"
            "  rules.ninja msvc_deps_prefix 바이트: ${_want}\n"
            "  지금 콘솔(코드 페이지 ${_cp})에서 cl 이 찍는 줄: ${_got}\n"
            "  이대로 지으면 ninja 가 헤더 의존을 못 잡아(#deps 0) 헤더를 바꿔도 obj 를 다시 짓지 않습니다.\n"
            "  고치는 길(어느 콘솔에서든): cmake -S \"${_nsrc}\" -B \"${_ndir}\"   — 다시 configure 하면 cmake/YrMsvcDeps.cmake 가 접두어를 맞춥니다.\n"
            "  빌드를 65001 이 아닌 콘솔에서 직접 돌렸다면 chcp 65001 뒤에 짓거나 scripts/build.bat 을 쓰십시오.")
    endif()
    return()
endif()

# ------------------------------------------------------------------ configure(include)
if(NOT CMAKE_HOST_WIN32 OR NOT CMAKE_GENERATOR MATCHES "Ninja")
    return()
endif()
if(CMAKE_CL_SHOWINCLUDES_PREFIX STREQUAL "" OR CMAKE_CL_SHOWINCLUDES_PREFIX MATCHES "^[ -~]*$")
    return()   # MSVC 가 아니거나 접두어가 ASCII(영어 cl·clang-cl) — 코드 페이지와 무관
endif()
get_property(_yr_langs GLOBAL PROPERTY ENABLED_LANGUAGES)
if("CXX" IN_LIST _yr_langs)
    set(_yr_cl "${CMAKE_CXX_COMPILER}")
else()
    set(_yr_cl "${CMAKE_C_COMPILER}")
endif()
execute_process(COMMAND cmd /d /c chcp OUTPUT_VARIABLE _yr_cp)
string(REGEX MATCH "[0-9]+" _yr_cp "${_yr_cp}")
# bat 안의 chcp 65001 이 공유 콘솔도 65001 로 바꿈 → generate 가 UTF-8 로 씀. cl 출력도 UTF-8 이라 UTF8 로 풂.
_yr_msvc_deps_run("${CMAKE_BINARY_DIR}/CMakeFiles/YrMsvcDeps" "${_yr_cl}" ON _yr_out UTF8)
if(_yr_out MATCHES "(^|\n)([^:\n][^:\n]+:[^:\n]*[^: \n][^: \n]:?[ \t]+)([A-Za-z]:\\\\|\\./|\\.\\\\|/)")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}")
    set(CMAKE_C_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}")
    # 빌드 쪽: 위 접두어는 UTF-8 바이트로 적히지만 cl 은 빌드하는 콘솔의 코드 페이지로 찍습니다(65001 이 아닌 콘솔에서 cmake --build 를
    # 바로 부르면 다시 #deps 0). cmake/yr_cl_deps.c 런처를 지어 컴파일러 앞에 끼우면 cl 출력의 접두어만 UTF-8 로 바꿔 ninja 에 넘기므로
    # 누가 어느 콘솔에서 지어도 맞습니다. 접두어나 소스가 바뀐 때만 다시 짓습니다. 짓지 못하면 경고만 하고 런처 없이 갑니다(검사기가 막음).
    set(_yr_ld "${CMAKE_BINARY_DIR}/CMakeFiles/YrMsvcDeps/launcher")
    string(HEX "${CMAKE_MATCH_2}" _yr_hex)
    string(REGEX REPLACE "(..)" "\\\\x\\1" _yr_esc "${_yr_hex}")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/yr_cl_deps.c" _yr_src)
    string(SHA1 _yr_stamp "${_yr_hex}\n${_yr_cl}\n${_yr_src}")
    set(_yr_exe "${_yr_ld}/yr_cl_deps.exe")
    set(_yr_old "")
    if(EXISTS "${_yr_ld}/stamp.txt")
        file(READ "${_yr_ld}/stamp.txt" _yr_old)
    endif()
    if(NOT EXISTS "${_yr_exe}" OR NOT _yr_old STREQUAL _yr_stamp)
        file(MAKE_DIRECTORY "${_yr_ld}")
        file(REMOVE "${_yr_ld}/stamp.txt")
        file(WRITE "${_yr_ld}/yr_cl_deps_prefix.h" "#define YR_CL_DEPS_PREFIX \"${_yr_esc}\"\n")
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_LIST_DIR}/yr_cl_deps.c" _yr_nsrc)
        execute_process(COMMAND "${_yr_cl}" /nologo /utf-8 /O1 /MT /W4 /WX /I. "${_yr_nsrc}" /Fe:yr_cl_deps.exe /Fo:yr_cl_deps.obj
            WORKING_DIRECTORY "${_yr_ld}" OUTPUT_VARIABLE _yr_bout ERROR_VARIABLE _yr_berr RESULT_VARIABLE _yr_bres)
        if(_yr_bres EQUAL 0 AND EXISTS "${_yr_exe}")
            file(WRITE "${_yr_ld}/stamp.txt" "${_yr_stamp}")
        else()
            file(REMOVE "${_yr_exe}")
            message(WARNING "[yerm] 헤더 의존 런처(cmake/yr_cl_deps.c)를 짓지 못했습니다 — 65001 콘솔에서만 헤더 의존이 잡힙니다.\n${_yr_bout}${_yr_berr}")
        endif()
    endif()
    if(EXISTS "${_yr_exe}")
        foreach(_yr_lang C CXX)
            if(NOT CMAKE_${_yr_lang}_COMPILER_LAUNCHER MATCHES "yr_cl_deps\\.exe")
                list(PREPEND CMAKE_${_yr_lang}_COMPILER_LAUNCHER "${_yr_exe}")   # 이 런처가 맨 앞: 뒤의 명령줄을 그대로 부름
            endif()
        endforeach()
    endif()
    unset(_yr_ld)
    unset(_yr_hex)
    unset(_yr_esc)
    unset(_yr_src)
    unset(_yr_stamp)
    unset(_yr_exe)
    unset(_yr_old)
else()
    message(WARNING "[yerm] cl /showIncludes 접두어를 다시 얻지 못했습니다 — CMake 가 찾은 값을 그대로 씁니다.\n${_yr_out}")
endif()
if(NOT _yr_cp STREQUAL "65001")
    message(STATUS "[yerm] 헤더 의존 접두어를 빌드(65001)와 맞추려고 이 콘솔의 코드 페이지를 ${_yr_cp} → 65001 로 바꿨습니다(되돌리려면 chcp ${_yr_cp}).")
endif()
unset(_yr_langs)
unset(_yr_cl)
unset(_yr_cp)
unset(_yr_out)
