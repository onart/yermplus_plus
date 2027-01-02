# ------------------------------------------------------------------ 3D 방 견본 팩 (spec-59 PJ5)
# 견본 앱 yerm_room3d_<b>(room3d.cmake)과 GPU 시험 블록 physics3dreplay 가 같이 쓰는 EMBED 팩 room3d: 장과 글 머티리얼(R3Material —
# "r g b a 금속 거칠기 방출r g b", r3_game.cpp 의 로더). 시험 앱이 이 팩을 링크하므로 gputest 앱 고리보다 먼저 src/CMakeLists.txt 가 넣습니다
# (3D 물리가 켜졌을 때만).
set(_r3_dir ${CMAKE_CURRENT_LIST_DIR})
yr_add_pack(room3d OUTPUT room3d.yrpack EMBED
    ROOT ${_r3_dir}/assets
    ENTRIES
        "r3 none STAGE r3/room.yrstage room.yrstage"
        "r3 none RENDER_PLAN r3/room.yrplan room.yrplan"
        "r3 none MATERIAL r3/mats/floor mats/floor.txt"
        "r3 none MATERIAL r3/mats/wall mats/wall.txt"
        "r3 none MATERIAL r3/mats/stone mats/stone.txt"
        "r3 none MATERIAL r3/mats/ramp mats/ramp.txt"
        "r3 none MATERIAL r3/mats/lift mats/lift.txt"
        "r3 none MATERIAL r3/mats/ledge mats/ledge.txt"
        "r3 none MATERIAL r3/mats/crate mats/crate.txt"
        "r3 none MATERIAL r3/mats/zone mats/zone.txt"
        "r3 none MATERIAL r3/mats/player mats/player.txt"
)
