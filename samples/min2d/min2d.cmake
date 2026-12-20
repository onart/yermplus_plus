# ------------------------------------------------------------------ 최소 2D 견본 (spec-61 Z0)
# 스프라이트 하나·글 한 줄을 장 하나로 놓는 가장 작은 2D 앱. 빌드 모듈 고르기(Z)의 「최소 2D 앱」 측정 대상입니다(m2_app.cpp).
# 앱 리포와 같은 길(yr_add_app)로 짓습니다. 동적 꼴(YERM_ENGINE_DLL)에서는 만들지 않습니다(yr_add_app 이 받지 않음).
# android 는 YERM_MIN2D_APP 일 때만(gradle -Pyrmin2d — 다른 앱 빌드에 .so 가 끼지 않게).
option(YERM_MIN2D_APP "android: 최소 2D 견본 min2d_<b> 를 만듭니다(gradle -Pyrmin2d)." OFF)
if(YR_ENGINE_DYNAMIC OR (YR_PLATFORM STREQUAL "android" AND NOT YERM_MIN2D_APP))
    return()
endif()

set(_m2_dir ${CMAKE_CURRENT_LIST_DIR})
yr_add_textures(min2d_textures ROOT ${_m2_dir}/assets SOURCES sprite.texbake)
yr_add_fonts(min2d_fonts ROOT ${_m2_dir}/fonts SOURCES m2_mono.fontbake)
yr_add_pack(min2d_pack OUTPUT min2d.yrpack EMBED
    ROOT ${_m2_dir}/assets DEPENDS min2d_textures min2d_fonts
    ENTRIES
        "m2 none TEXTURE m2/sprite.tex ${min2d_textures_OUTPUT_DIR}/sprite.ktx2"
        "m2 none FONT m2/font ${min2d_fonts_INCLUDE_DIR}/m2_mono.yrfont"
        "m2 none STAGE m2/min2d.yrstage min2d.yrstage"
)
yr_add_app(min2d SOURCES ${_m2_dir}/m2_app.cpp PACKS min2d_pack)
if(MSVC)
    set_property(SOURCE ${_m2_dir}/m2_app.cpp APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()
