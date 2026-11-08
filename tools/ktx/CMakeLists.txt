# KTX-Software 의 ktx 도구(호스트 전용, spec-07a K5). 저장소에 소스를 두지 않고 고정된 판을 내려받아(SHA256 대조) ktx 하나만 빌드합니다.
# 텍스처 굽기(cmake/YrTextures.cmake 의 yr_add_textures)가 `ktx create` 를 부릅니다. 런타임에는 libktx 를 넣지 않습니다
# (런타임 KTX2 읽기는 src/core/yr_ktx2.*).
#
#   cmake -S tools/ktx -B build/tools/ktx -G Ninja
#   cmake --build build/tools/ktx            → build/tools/ktx/bin/ktx(.exe)
#
# 판을 바꾸려면 아래 두 값(주소·SHA256)을 함께 바꿉니다. 꾸러미는 시험 자료까지 약 210MB 입니다(한 번만 내려받음).
cmake_minimum_required(VERSION 3.22)
project(yr_ktx_tool NONE)

set(YR_KTX_VERSION "4.4.2")
set(YR_KTX_URL "https://github.com/KhronosGroup/KTX-Software/archive/refs/tags/v${YR_KTX_VERSION}.tar.gz")
set(YR_KTX_SHA256 "9412cb45045a503005acd47d98f9e8b47154634a50b4df21e17a1dfa8971d323")

include(ExternalProject)
set(_bin "${CMAKE_BINARY_DIR}/bin")
ExternalProject_Add(ktx_software
    URL "${YR_KTX_URL}"
    URL_HASH SHA256=${YR_KTX_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${CMAKE_BINARY_DIR}/ktx"
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        -DBUILD_SHARED_LIBS=OFF
        -DKTX_FEATURE_TOOLS=ON
        -DKTX_FEATURE_TESTS=OFF
        -DKTX_FEATURE_DOC=OFF
        -DKTX_FEATURE_LOADTEST_APPS=OFF
        -DKTX_FEATURE_JNI=OFF
        -DKTX_FEATURE_PY=OFF
        -DKTX_FEATURE_GL_UPLOAD=OFF
        -DKTX_FEATURE_VK_UPLOAD=OFF
        -DBASISU_SUPPORT_OPENCL=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target ktxtools --config Release
    # ktx 가 빌드 폴더 어디에 생기는지는 생성기·플랫폼마다 달라(Release/ 아래 등) 찾아서 bin/ 에 둡니다.
    INSTALL_COMMAND ${CMAKE_COMMAND} -DSEARCH=<BINARY_DIR> -DDEST=${_bin} -P "${CMAKE_CURRENT_LIST_DIR}/copy_ktx.cmake"
    BUILD_BYPRODUCTS "${_bin}/ktx${CMAKE_EXECUTABLE_SUFFIX}")
