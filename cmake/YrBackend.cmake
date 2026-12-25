# 그래픽스 백엔드 하나를 타겟 두 개로 만듭니다.
#
#   yr_gfx_<name>  STATIC  : 백엔드 구현. YR_USE_<API>를 PUBLIC 정의로 들고 있으므로
#                            자기 자신과 소비자(실행 파일)가 항상 같은 매크로로 컴파일됩니다.
#   yerm_<name>            : 실행 파일(데스크톱/웹) 또는 공유 라이브러리(안드로이드).
#                            코어 소스도 YR_USE_<API>에 분기하므로 백엔드마다 다시 컴파일합니다.
#
# 컴파일되는 파일은 각 디렉터리의 sources.cmake 에 손으로 적습니다. 헤더만 자동으로
# 걷습니다. 이유는 README의 "소스 추가"를 보십시오. 요지는, 트리에 있지만 아직
# 빌드하지 않는 파일을 둘 수 있어야 한다는 것입니다.

# 구성 때마다 초기화. 캐시에만 두어 add_subdirectory 경계를 넘어 누적됩니다.
set(YR_BACKENDS "" CACHE INTERNAL "구성된 백엔드 목록" FORCE)

# 헤더는 컴파일 대상이 아니라 IDE 표시용이므로 자동으로 걷어도 안전합니다.
set(YR_HEADER_PATTERNS "*.h;*.hpp;*.inl")

# ---------------------------------------------------------------------------
# <dir>/sources.cmake 를 읽습니다. 그 파일은 YR_SOURCES 를 정의해야 하고,
# 경로는 ${CMAKE_CURRENT_LIST_DIR} 기준으로 씁니다.
function(yr_read_sources out_var dir)
    set(list_file ${CMAKE_CURRENT_SOURCE_DIR}/${dir}/sources.cmake)
    if(NOT EXISTS ${list_file})
        message(FATAL_ERROR "소스 목록이 없습니다: ${list_file}")
    endif()
    set(YR_SOURCES "")
    include(${list_file})
    if(NOT YR_SOURCES)
        message(FATAL_ERROR "${list_file} 가 YR_SOURCES 를 정의하지 않았습니다.")
    endif()
    foreach(f ${YR_SOURCES})
        if(NOT EXISTS ${f})
            message(FATAL_ERROR "${list_file} 에 적힌 파일이 없습니다: ${f}")
        endif()
    endforeach()
    set(${out_var} ${YR_SOURCES} PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# 디렉터리의 헤더를 걷습니다. 하위 디렉터리까지 훑습니다.
# 빌드 결과에 영향을 주지 않으므로 CONFIGURE_DEPENDS 지원 여부가 문제되지 않습니다.
function(yr_glob_headers out_var dir)
    set(patterns "")
    foreach(p ${YR_HEADER_PATTERNS})
        list(APPEND patterns ${dir}/${p})
    endforeach()
    file(GLOB_RECURSE found CONFIGURE_DEPENDS ${patterns})
    set(${out_var} ${found} PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# 이미 만들어진 백엔드에 소스를 더합니다. 백엔드 디렉터리 바깥의 파일을 끌어올 때 씁니다.
#
#   yr_gfx_add_sources(vulkan gfx/shared/foo.cpp gfx/shared/bar.cpp)
function(yr_gfx_add_sources backend)
    if(NOT TARGET yr_gfx_${backend})
        message(FATAL_ERROR "yr_gfx_${backend} 타겟이 없습니다. yr_add_backend(${backend} ...)가 먼저 와야 합니다.")
    endif()
    if(NOT ARGN)
        message(FATAL_ERROR "yr_gfx_add_sources(${backend}): 추가할 파일이 없습니다.")
    endif()
    target_sources(yr_gfx_${backend} PRIVATE ${ARGN})
    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${ARGN})
endfunction()

# ---------------------------------------------------------------------------
# PC: 저장소 assets/ 를 실행 파일 옆(bin/$<CONFIG>/assets)으로 복사합니다(yr_file.h). android 는 gradle, web 은 --preload-file(yr_web_app).
#   yr_target_assets(<타겟>)   실행 파일(또는 엔진 DLL)이 이 복사에 기대게 합니다. PC 가 아니면 아무것도 안 함.
# 앱마다 POST_BUILD 로 복사하면 병렬 빌드에서 여러 앱이 같은 파일을 동시에 써 가끔 실패하므로(앱 요청 E36), 복사 대상은 빌드에 하나입니다.
# 산출물을 따로 두지 않아 빌드할 때마다 돕니다. 자리는 CMAKE_RUNTIME_OUTPUT_DIRECTORY — 타겟의 RUNTIME_OUTPUT_DIRECTORY 를 바꾸면 못 따라갑니다.
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
    add_custom_target(yr_assets_copy
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${YR_ASSET_DIR}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets"
        VERBATIM)
    set_target_properties(yr_assets_copy PROPERTIES FOLDER "packs")
endif()
function(yr_target_assets target)
    if(TARGET yr_assets_copy)
        add_dependencies(${target} yr_assets_copy)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 웹 앱 꼴(spec-46 WS). 웹 실행 파일마다 부릅니다(엔진 앱·GPU 시험 앱·samples). YERM_WEB_SHELL 을 따라:
#   default  <앱>.html — emscripten 기본 셸(출력창이 있어 디버그용)
#   minimal  <앱>.html — src/platform/web/yr_shell_minimal.html(캔버스 하나, iframe 으로 삽입)
#   module   <앱>.mjs  — ES6 모듈. 받는 페이지가 createYerm({ canvas, print, printErr, locateFile }) 로 부름. YR_WEB_MODULE 이
#            정의되어 창이 document.title 을 건드리지 않고 캔버스 크기는 받는 쪽 CSS 크기 × devicePixelRatio 를 따름(yr_gui_web.cpp).
#            예시 받는 페이지 <앱>.html(src/platform/web/yr_module_host.html.in)을 옆에 둠 — GPU 시험 길(gputest_web)이 그대로 염.
# assets 가 바뀌면 다시 링크하도록 LINK_DEPENDS 도 겁니다(--preload-file 은 링크 때 싣고, 목록은 구성 시점 기준).
# 엔진 디렉터리 범위 변수(YR_ASSET_DIR 등)는 바깥 앱 리포의 앱 폴더에서 부르면 보이지 않으므로(spec-50 SM) 이 파일 위치에서 셈합니다.
function(yr_web_app app)
    get_filename_component(YR_WEB_SHELL_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/platform/web" ABSOLUTE)
    get_filename_component(_asset_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../assets" ABSOLUTE)
    file(GLOB_RECURSE _assets CONFIGURE_DEPENDS ${_asset_dir}/*)
    set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${_assets})
    # 앱 쓰기 폴더 /yr_data·/yr_cache 의 IDBFS(platform/yr_storage.cpp, spec-55 ST)
    target_link_options(${app} PRIVATE "-lidbfs.js")
    if(YERM_WEB_SHELL STREQUAL "default")
        set_target_properties(${app} PROPERTIES SUFFIX ".html")
    elseif(YERM_WEB_SHELL STREQUAL "minimal")
        set_target_properties(${app} PROPERTIES SUFFIX ".html")
        target_link_options(${app} PRIVATE "SHELL:--shell-file ${YR_WEB_SHELL_DIR}/yr_shell_minimal.html")
        set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${YR_WEB_SHELL_DIR}/yr_shell_minimal.html)
    elseif(YERM_WEB_SHELL STREQUAL "module")
        set_target_properties(${app} PROPERTIES SUFFIX ".mjs")
        target_compile_definitions(${app} PRIVATE YR_WEB_MODULE)
        target_link_options(${app} PRIVATE "SHELL:-s MODULARIZE=1" "SHELL:-s EXPORT_ES6=1" "SHELL:-s EXPORT_NAME=createYerm")
        set(YR_WEB_APP ${app})
        configure_file(${YR_WEB_SHELL_DIR}/yr_module_host.html.in ${CMAKE_CURRENT_BINARY_DIR}/${app}_host.html @ONLY)
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/${app}_host.html $<TARGET_FILE_DIR:${app}>/${app}.html
            VERBATIM)
    else()
        message(FATAL_ERROR "YERM_WEB_SHELL 은 default·minimal·module 중 하나여야 합니다: ${YERM_WEB_SHELL}")
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 대기 꼴 앱(spec-49 EL). 루프를 이벤트·주기 작업 예정 시각·Context::wake·엔진 결과 전달·FrameHold 로만 돌릴 앱 타깃마다 부릅니다.
# 루프 꼴은 앱의 성격이라 빌드 때 정하고 실행 중·시작 시 바꾸는 길은 없습니다(사용자 2026-12-09). 엔진 소스가 앱 타깃마다 함께
# 컴파일되므로 앱 타깃에 YR_WAIT_LOOP 하나를 붙이면 됩니다(yr_app.cpp·yr_update.cpp·yr_gui_*.cpp 가 봄).
# 동적 꼴(YR_ENGINE_DYNAMIC, spec-17 T5)은 엔진 DLL 이 백엔드당 하나라 받지 않습니다.
function(yr_wait_loop_app app)
    if(YR_ENGINE_DYNAMIC)
        message(FATAL_ERROR "yr_wait_loop_app(${app}): 동적 꼴(YR_ENGINE_DYNAMIC)은 대기 꼴을 받지 않습니다 — 엔진 DLL 이 백엔드당 하나입니다.")
    endif()
    target_compile_definitions(${app} PRIVATE YR_WAIT_LOOP)
endfunction()

# ---------------------------------------------------------------------------
# 백엔드 정의.
#
#   yr_add_backend(vulkan
#       API   VULKAN          # YR_USE_VULKAN 이 됩니다
#       DIR   gfx/vulkan      # DIR/sources.cmake 를 읽고, DIR 아래 헤더를 걷습니다
#       LINK  yr::vulkan      # 백엔드가 요구하는 라이브러리
#       APP_LINK / APP_LINK_OPTIONS    # 실행 파일에만 붙일 것 (선택)
#   )
function(yr_add_backend name)
    cmake_parse_arguments(A "" "API;DIR" "LINK;APP_LINK;APP_LINK_OPTIONS" ${ARGN})

    if(NOT A_API)
        message(FATAL_ERROR "yr_add_backend(${name}): API 인자가 필요합니다.")
    endif()
    if(NOT A_DIR)
        message(FATAL_ERROR "yr_add_backend(${name}): DIR 인자가 필요합니다.")
    endif()
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "yr_add_backend(${name}): 알 수 없는 인자 ${A_UNPARSED_ARGUMENTS}")
    endif()

    yr_read_sources(_sources ${A_DIR})
    yr_glob_headers(_headers ${A_DIR})

    set(gfx yr_gfx_${name})
    if(YR_ENGINE_DYNAMIC)
        # 동적 꼴(spec-17 T5): 엔진 DLL 에 목적 파일로 들어가야 WINDOWS_EXPORT_ALL_SYMBOLS 가 함수를 내보냅니다(정적 라이브러리는 안 훑음).
        add_library(${gfx} OBJECT ${_sources} ${_headers})
        target_compile_definitions(${gfx} PRIVATE YR_ENGINE_BUILD)
    else()
        add_library(${gfx} STATIC ${_sources} ${_headers})
    endif()
    target_link_libraries(${gfx} PUBLIC yr_common ${A_LINK})
    target_compile_definitions(${gfx} PUBLIC YR_USE_${A_API})
    # 엔진 소스 표식. PRIVATE 라 이 라이브러리를 링크하는 실행 파일로는 퍼지지 않습니다.
    # core·platform 쪽은 src/CMakeLists.txt 가 소스 단위로 붙입니다.
    target_compile_definitions(${gfx} PRIVATE YR_INTERNAL)
    set_target_properties(${gfx} PROPERTIES FOLDER "gfx")
    # 실행 파일에만 붙이는 것. 같은 백엔드의 다른 앱 타깃(GPU 시험 앱, src/CMakeLists.txt)이 읽어 똑같이 붙입니다.
    set_property(TARGET ${gfx} PROPERTY YR_APP_LINK ${A_APP_LINK})
    set_property(TARGET ${gfx} PROPERTY YR_APP_LINK_OPTIONS ${A_APP_LINK_OPTIONS})
    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${_sources} ${_headers})

    if(YR_ENGINE_DYNAMIC)
        # 동적 꼴(spec-17 T5): 엔진 DLL 하나(엔진 코어 + 이 백엔드). 앱 들머리(yr_app_main.cpp)·main(yr_entry_pc.cpp)은 각 exe 몫입니다.
        set(app yerm_engine_${name})
        set(_engine_sources ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES})
        list(FILTER _engine_sources EXCLUDE REGEX "/(yr_app_main|yr_entry_pc)\\.cpp$")
        add_library(${app} SHARED ${_engine_sources})
        # 백엔드의 정의·헤더 경로·라이브러리는 쓰는 쪽(툴·호스트·게임 DLL)도 받습니다(목적 파일은 이 DLL 에만 — CMake 의 OBJECT 규칙).
        target_link_libraries(${app} PUBLIC ${gfx} PRIVATE ${YR_PLATFORM_LINK} ${A_APP_LINK})
        target_compile_definitions(${app} PRIVATE YR_ENGINE_BUILD)
        set_target_properties(${app} PROPERTIES FOLDER "engine" WINDOWS_EXPORT_ALL_SYMBOLS ON)
        yr_target_assets(${app})
        list(APPEND YR_BACKENDS ${name})
        set(YR_BACKENDS "${YR_BACKENDS}" CACHE INTERNAL "구성된 백엔드 목록")
        return()
    endif()

    # 서브모듈 꼴(spec-50 SM, YERM_ENGINE_TARGETS OFF): 기본 앱 yerm_<b> 은 만들지 않습니다 — 앱 리포가 yr_add_app 으로 자기 앱을 만듦.
    if(NOT YERM_ENGINE_TARGETS)
        list(APPEND YR_BACKENDS ${name})
        set(YR_BACKENDS "${YR_BACKENDS}" CACHE INTERNAL "구성된 백엔드 목록")
        return()
    endif()

    set(app yerm_${name})
    if(YR_PLATFORM STREQUAL "android")
        add_library(${app} SHARED ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES})
    else()
        add_executable(${app} ${YR_CORE_SOURCES} ${YR_ENTRY_SOURCES})
    endif()
    target_link_libraries(${app} PRIVATE ${gfx} ${YR_PLATFORM_LINK} ${A_APP_LINK})
    set_target_properties(${app} PROPERTIES FOLDER "app")

    if(A_APP_LINK_OPTIONS)
        target_link_options(${app} PRIVATE ${A_APP_LINK_OPTIONS})
    endif()

    # Windows 비콘솔 빌드: 서브시스템을 GUI로 바꾸되 진입점은 main() 그대로 둡니다.
    if(YR_PLATFORM STREQUAL "windows" AND NOT YERM_USE_CONSOLE)
        set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE ON)
        if(MSVC)
            target_link_options(${app} PRIVATE /ENTRY:mainCRTStartup)
        endif()
    endif()

    if(YR_PLATFORM STREQUAL "web")
        yr_web_app(${app})
    else()
        yr_target_assets(${app})
    endif()

    # GameActivity 의 JNI 진입점은 정적 라이브러리 안에 있고 우리 코드가 참조하지 않으므로,
    # 강제로 끌어오지 않으면 링커가 버립니다. 그러면 Java 의 onCreate 가
    # UnsatisfiedLinkError(initializeNativeCode) 로 죽습니다. GameActivity 문서의 방법입니다.
    if(YR_PLATFORM STREQUAL "android")
        target_link_options(${app} PRIVATE "-Wl,-u,Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
    endif()

    # Visual Studio에서 처음 등록된 백엔드를 시작 프로젝트로 잡습니다.
    if(MSVC AND NOT YR_BACKENDS)
        set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ${app})
    endif()

    list(APPEND YR_BACKENDS ${name})
    set(YR_BACKENDS "${YR_BACKENDS}" CACHE INTERNAL "구성된 백엔드 목록")
endfunction()

function(yr_report_backends)
    message(STATUS "[yerm] backends  : ${YR_BACKENDS}")
    foreach(b ${YR_BACKENDS})
        if(YR_ENGINE_DYNAMIC)
            message(STATUS "[yerm]   yerm_engine_${b}")
        elseif(TARGET yerm_${b})   # 서브모듈 꼴(YERM_ENGINE_TARGETS OFF)은 기본 앱이 없음
            message(STATUS "[yerm]   yerm_${b}")
        endif()
    endforeach()
endfunction()
