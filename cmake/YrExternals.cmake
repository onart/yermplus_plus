# externals를 IMPORTED / 일반 타겟으로 감싸서, 사용처가 경로를 몰라도 되게 합니다.
# target_link_directories + 라이브러리 이름 조합은 쓰지 않습니다. 파일이 없어도
# 구성 시점에는 조용히 넘어가고 링크 단계에서야 터지기 때문입니다.

# ---------------------------------------------------------------- glfw (windows / linux)
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
    add_subdirectory(${YR_EXTERNALS_DIR}/glfw ${CMAKE_BINARY_DIR}/externals/glfw EXCLUDE_FROM_ALL)
    foreach(t glfw update_mappings)
        if(TARGET ${t})
            set_target_properties(${t} PROPERTIES FOLDER "externals/glfw")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------- glad (데스크톱 OpenGL 로더)
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux")
    add_library(yr_glad STATIC ${YR_EXTERNALS_DIR}/glad/glad.c)
    # glad.c가 <glad/glad.h>를 찾으므로 externals/ 자체가 인클루드 루트가 됩니다.
    target_include_directories(yr_glad PUBLIC ${YR_EXTERNALS_DIR})
    target_link_libraries(yr_glad PUBLIC ${CMAKE_DL_LIBS})
    set_target_properties(yr_glad PROPERTIES FOLDER "externals")
    add_library(yr::glad ALIAS yr_glad)
endif()

# ---------------------------------------------------------------- vulkan
# 헤더는 항상 벤더링된 것을 씁니다(버전 고정). 로더는 플랫폼마다 다릅니다.
if(YR_PLATFORM STREQUAL "windows" OR YR_PLATFORM STREQUAL "linux" OR YR_PLATFORM STREQUAL "android")
    add_library(yr_vulkan INTERFACE)
    target_include_directories(yr_vulkan INTERFACE ${YR_EXTERNALS_DIR})

    if(YR_PLATFORM STREQUAL "windows")
        set(_vk_lib ${YR_EXTERNALS_DIR}/vulkan/vulkan-1.lib)
        if(NOT EXISTS ${_vk_lib})
            message(FATAL_ERROR "vulkan 임포트 라이브러리를 찾을 수 없습니다: ${_vk_lib}")
        endif()
        add_library(yr_vulkan_loader UNKNOWN IMPORTED)
        set_target_properties(yr_vulkan_loader PROPERTIES IMPORTED_LOCATION ${_vk_lib})
        target_link_libraries(yr_vulkan INTERFACE yr_vulkan_loader)
        target_compile_definitions(yr_vulkan INTERFACE VK_USE_PLATFORM_WIN32_KHR)

    elseif(YR_PLATFORM STREQUAL "linux")
        # 시스템 로더를 우선 사용하고, 없으면 벤더링된 것으로 떨어집니다.
        find_library(YR_VULKAN_LOADER NAMES vulkan)
        if(NOT YR_VULKAN_LOADER)
            set(YR_VULKAN_LOADER ${YR_EXTERNALS_DIR}/vulkan/libvulkan.so CACHE FILEPATH "" FORCE)
            message(STATUS "[yerm] 시스템 vulkan 로더 없음. 벤더링된 libvulkan.so를 사용합니다.")
        endif()
        add_library(yr_vulkan_loader UNKNOWN IMPORTED)
        set_target_properties(yr_vulkan_loader PROPERTIES IMPORTED_LOCATION ${YR_VULKAN_LOADER})
        target_link_libraries(yr_vulkan INTERFACE yr_vulkan_loader)
        target_compile_definitions(yr_vulkan INTERFACE VK_USE_PLATFORM_XLIB_KHR)

    else() # android: 로더는 NDK가 제공합니다.
        target_link_libraries(yr_vulkan INTERFACE vulkan)
        target_compile_definitions(yr_vulkan INTERFACE VK_USE_PLATFORM_ANDROID_KHR)
    endif()

    add_library(yr::vulkan ALIAS yr_vulkan)
endif()

# ---------------------------------------------------------------- wasm_webgpu (web)
if(YR_PLATFORM STREQUAL "web")
    add_library(yr_wasm_webgpu STATIC
        ${YR_EXTERNALS_DIR}/wasm_webgpu/lib_webgpu.cpp
        ${YR_EXTERNALS_DIR}/wasm_webgpu/lib_webgpu_cpp11.cpp
    )
    target_include_directories(yr_wasm_webgpu PUBLIC ${YR_EXTERNALS_DIR})
    # .js 라이브러리는 링크 단계 인자이므로 INTERFACE link option으로 전파합니다.
    target_link_options(yr_wasm_webgpu INTERFACE
        "SHELL:--js-library ${YR_EXTERNALS_DIR}/wasm_webgpu/lib_webgpu.js"
        "SHELL:--js-library ${YR_EXTERNALS_DIR}/wasm_webgpu/library_miniprintf.js"
    )
    set_target_properties(yr_wasm_webgpu PROPERTIES FOLDER "externals")
    add_library(yr::wasm_webgpu ALIAS yr_wasm_webgpu)
endif()
