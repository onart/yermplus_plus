# ------------------------------------------------------------------ 플랫포머 견본 팩 (spec-52 PH5)
# 견본 앱 yerm_platformer_<b>(platformer.cmake)과 GPU 시험 블록 physics2dreplay 가 같이 쓰는 EMBED 팩 platformer: 타일 그림(KTX2)·타일셋·
# 타일맵·장. 시험 앱이 이 팩을 링크하므로 gputest 앱 고리보다 먼저 src/CMakeLists.txt 가 넣습니다(2D 물리가 켜졌을 때만).
# 원본(assets/tiles.png·level.tilemap.json)은 assets/make_assets.py 가 만듭니다.
set(_pf_dir ${CMAKE_CURRENT_LIST_DIR})
yr_add_textures(platformer_textures
    ROOT    ${_pf_dir}/assets
    SOURCES tiles.texbake
)
yr_add_pack(platformer OUTPUT platformer.yrpack EMBED
    ROOT ${_pf_dir}/assets DEPENDS platformer_textures
    ENTRIES
        "pf none TEXTURE pf/tiles.tex ${platformer_textures_OUTPUT_DIR}/tiles.ktx2"
        "pf none TILE_SET pf/tiles.tileset tiles.tileset.json"
        "pf none TILE_MAP pf/level.tilemap level.tilemap.json"
        "pf none STAGE pf/level.yrstage level.yrstage"
)
