# GPU 시험 틀(spec-04n G8c). 시험 앱 타깃 yerm_gputest_<backend> 에만 들어갑니다(src/CMakeLists.txt). 손으로 적습니다.
# 블록을 더하면 파일을 여기에, 이름을 yr_gputest_blocks.cpp 의 표에 적습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_gputest.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gputest_blocks.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gputest_lock.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gputest_stb.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_pattern.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_datamesh.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_proxybox.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_rayquery.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_rtshadow.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_deferred.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_deferredperf.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_fontperf.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_fontreal.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_gbuffer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_glyph.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_ktx2.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_lighting.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_mesh.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_shadow.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_sprite.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_subpass.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_ui.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_uiperf.cpp
    ${CMAKE_CURRENT_LIST_DIR}/block_viewray.cpp
)
