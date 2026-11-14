# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
# 헤더는 적지 않습니다 - 빌드에 영향이 없어 CMake가 자동으로 걷습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_app.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_app_main.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_engine_dll.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_update.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_generic_update.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_transform.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_exec_graph.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gfx.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gfx_resource.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gfx_pass.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_record_pool.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_system.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_hardware.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_shared_ptr.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ticket_vector.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_thread_pool.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_asset_manager.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_ktx2.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_mesh_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_material_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_model_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_pipeline_descriptor.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_stage_record.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_stage.cpp
)
