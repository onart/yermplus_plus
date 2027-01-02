# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_camera_rig2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_cluster.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_data_pipeline.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_deferred.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_gradient2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_lit.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_light2d_tiles.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_lit_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_mask2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_material.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_nine_slice.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_occlusion.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_pixel_art.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_render_plan.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_scene.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_scene2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_scene_accel.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_scene_occluder.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_seed_fill.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_seed_fill_gpu.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_line_fill.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_line_fill_gpu.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_line_warp_blend.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_line_warp_cover.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_warp_kernel.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_shadow_map.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_shape2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_sprite.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_sprite_anim.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_sprite_anim_renderer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_sprite_sheet.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tonemap.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_triangulate.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tile_map.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_anim_clip.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_animator3d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_skinning.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_timeline.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_timeline_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_input_replay.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_input_behavior.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tile_map_data.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_stage_scene.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_stage_scene2d.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_material2d_asset.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_depth_pyramid.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_unlit.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_debug_draw3d.cpp
)
# glTF 가져오기(spec-54 GL) — 최상위 옵션 YERM_GLTF_IMPORT.
if(YERM_GLTF_IMPORT)
    list(APPEND YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/yr_gltf_import.cpp ${CMAKE_CURRENT_LIST_DIR}/yr_gltf_importer.cpp)
endif()
# 2D 조명 패스(YERM_LIGHT2D). 빛 배정(yr_light2d_tiles.cpp)은 단위 시험도 써서 늘 짓습니다.
if(YERM_LIGHT2D)
    list(APPEND YR_SOURCES ${CMAKE_CURRENT_LIST_DIR}/yr_light2d.cpp)
endif()
# 고급 3D 조명(YERM_LIGHT3D_ADVANCED). 깊이 피라미드(yr_depth_pyramid.cpp)는 혼자서도 쓰여 늘 짓습니다.
if(YERM_LIGHT3D_ADVANCED)
    list(APPEND YR_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/yr_probe_gi.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_ray_shadow_mask.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_temporal.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_ambient_occlusion.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_screen_reflection.cpp
        ${CMAKE_CURRENT_LIST_DIR}/yr_contact_shadow.cpp
    )
endif()
