# ------------------------------------------------------------------ 이펙트 견본 앱 (spec-68 FX1e)
# 견본 이펙트를 골라 보는 앱 effects_<b>. JSON(assets/*.yreffect)을 저장하면 바로 바뀝니다(fx_app.cpp). 앱 리포와 같은 길(yr_add_app)로 짓습니다.
# 이펙트 모듈(YERM_EFFECT)을 끄거나, 동적 꼴이거나, android 면 만들지 않습니다.
if(NOT TARGET effects_pack OR YR_ENGINE_DYNAMIC OR YR_PLATFORM STREQUAL "android")
    return()
endif()

set(_fx_dir ${CMAKE_CURRENT_LIST_DIR})
yr_add_fonts(effects_fonts ROOT ${_fx_dir}/fonts SOURCES label.fontbake)
yr_add_pack(effects_app_pack OUTPUT effects_app.yrpack EMBED
    ROOT ${_fx_dir}/assets DEPENDS effects_fonts
    ENTRIES
        "fx none FONT fx/font ${effects_fonts_INCLUDE_DIR}/label.yrfont"
        "fx none STAGE fx/viewer.yrstage viewer.yrstage"
        "fx none TIMELINE fx/slash.timeline slash.timeline.json"
        "fx none TIMELINE fx/wave.timeline wave.timeline.json"
)
yr_add_app(effects SOURCES ${_fx_dir}/fx_app.cpp PACKS effects_pack effects_app_pack)
# 고친 JSON 을 읽을 폴더(PC 만).
if(NOT YR_PLATFORM STREQUAL "web")
    set_property(SOURCE ${_fx_dir}/fx_app.cpp APPEND PROPERTY COMPILE_DEFINITIONS "YR_EFFECTS_DIR=\"${_fx_dir}/assets/\"")
endif()
if(MSVC)
    set_property(SOURCE ${_fx_dir}/fx_app.cpp APPEND PROPERTY COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
endif()
