# ------------------------------------------------------------------ 이펙트 견본 팩 (spec-68 FX1)
# 견본 앱 effects_<b>(effects.cmake)과 GPU 시험 블록 effect2d 가 같이 쓰는 EMBED 팩 effects_pack: 그림(KTX2)·시트·이펙트.
# 시험 앱이 이 팩을 링크하므로 gputest 앱 고리보다 먼저 src/CMakeLists.txt 가 넣습니다(YERM_EFFECT 일 때만). PNG 는 assets/make_textures.py 가 만듭니다.
set(_fx_dir ${CMAKE_CURRENT_LIST_DIR})
yr_add_textures(effects_textures ROOT ${_fx_dir}/assets
    SOURCES basic.texbake puff.texbake puff_motion.texbake aura.texbake swirl.texbake card.texbake star.texbake runner.texbake strip.texbake wave.texbake energy.texbake beam.texbake)
yr_add_pack(effects_pack OUTPUT effects_pack.yrpack EMBED
    ROOT ${effects_textures_OUTPUT_DIR} DEPENDS effects_textures
    ENTRIES
        "fx none TEXTURE fx/basic.tex basic.ktx2"
        "fx none TEXTURE fx/puff.tex puff.ktx2"
        "fx none TEXTURE fx/puff_motion.tex puff_motion.ktx2"
        "fx none TEXTURE fx/aura.tex aura.ktx2"
        "fx none TEXTURE fx/swirl.tex swirl.ktx2"
        "fx none TEXTURE fx/card.tex card.ktx2"
        "fx none TEXTURE fx/star.tex star.ktx2"
        "fx none TEXTURE fx/runner.tex runner.ktx2"
        "fx none TEXTURE fx/strip.tex strip.ktx2"
        "fx none TEXTURE fx/wave.tex wave.ktx2"
        "fx none TEXTURE fx/energy.tex energy.ktx2"
        "fx none TEXTURE fx/beam.tex beam.ktx2"
        "fx none SPRITE_SHEET fx/beam.sheet ${_fx_dir}/assets/beam.sheet.json"
        "fx none SPRITE_SHEET fx/wave.sheet ${_fx_dir}/assets/wave.sheet.json"
        "fx none SPRITE_SHEET fx/basic.sheet ${_fx_dir}/assets/basic.sheet.json"
        "fx none SPRITE_SHEET fx/puff.sheet ${_fx_dir}/assets/puff.sheet.json"
        "fx none SPRITE_SHEET fx/aura.sheet ${_fx_dir}/assets/aura.sheet.json"
        "fx none SPRITE_SHEET fx/card.sheet ${_fx_dir}/assets/card.sheet.json"
        "fx none SPRITE_SHEET fx/star.sheet ${_fx_dir}/assets/star.sheet.json"
        "fx none SPRITE_SHEET fx/runner.sheet ${_fx_dir}/assets/runner.sheet.json"
        "fx none SPRITE_SHEET fx/strip.sheet ${_fx_dir}/assets/strip.sheet.json"
        "fx none SPRITE_ANIM fx/runner.anim ${_fx_dir}/assets/runner.anim.json"
        "fx none EFFECT fx/flame.yreffect ${_fx_dir}/assets/flame.yreffect"
        "fx none EFFECT fx/puff.yreffect ${_fx_dir}/assets/puff.yreffect"
        "fx none EFFECT fx/aura.yreffect ${_fx_dir}/assets/aura.yreffect"
        "fx none EFFECT fx/burn.yreffect ${_fx_dir}/assets/burn.yreffect"
        "fx none EFFECT fx/hit.yreffect ${_fx_dir}/assets/hit.yreffect"
        "fx none EFFECT fx/explosion.yreffect ${_fx_dir}/assets/explosion.yreffect"
        "fx none EFFECT fx/run.yreffect ${_fx_dir}/assets/run.yreffect"
        "fx none EFFECT fx/bolt.yreffect ${_fx_dir}/assets/bolt.yreffect"
        "fx none EFFECT fx/slash.yreffect ${_fx_dir}/assets/slash.yreffect"
        "fx none EFFECT fx/wave.yreffect ${_fx_dir}/assets/wave.yreffect"
        "fx none EFFECT fx/laser.yreffect ${_fx_dir}/assets/laser.yreffect"
        "fx none EFFECT fx/lightning.yreffect ${_fx_dir}/assets/lightning.yreffect"
        "fx none EFFECT fx/fireworks.yreffect ${_fx_dir}/assets/fireworks.yreffect"
)
