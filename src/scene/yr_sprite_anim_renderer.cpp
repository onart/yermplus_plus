// 컷 애니메이션 컴포넌트(yr_sprite_anim.h 의 SpriteAnimRenderer). 그래픽스를 부르는 쪽만 여기 둡니다(파싱·재생기는 yr_sprite_anim.cpp).
#include "yr_sprite_anim.h"
#include "../core/yr_log.h"

namespace yr {
    bool SpriteAnimRenderer::setAnimation(AssetRef<SpriteAnimation> animation, const SpritePipeline& pipeline, SpriteMode mode, const Sampler* sampler) {
        if (!animation.get() || animation->sheetCount() == 0) { YR_DEBUG_ALERT("SpriteAnimRenderer::setAnimation: 빈 애니메이션"); return false; }
        const uint32_t n = animation->sheetCount();
        UniquePtr<SpriteMaterial[]> mats(new SpriteMaterial[n]);
        for (uint32_t i = 0; i < n; ++i) {
            const SpriteSheet* sheet = animation->sheet(i);
            if (!sheet || !sheet->texture()) { YR_DEBUG_ALERT("SpriteAnimRenderer::setAnimation: 묶이지 않은 시트", i); return false; }
            if (!mats[i].create(pipeline, mode) || !mats[i].setTexture(sheet->texture(), sampler)) { return false; }   // 실패는 머티리얼이 알림
        }
        if (group && (animation->sheetCount() != 1 || animation->sheet(0) != anim->sheet(0))) {
            YR_DEBUG_ALERT("SpriteAnimRenderer::setAnimation: 묶음 시트 하나만 쓰지 않는 애니메이션(먼저 leave)");
            return false;
        }
        if (!group) { item.setMaterial(nullptr); }
        anim = std::move(animation);
        materials = std::move(mats);
        materialCount = n;
        animator.setAnimation(anim.get());
        shownSheet = shownSprite = ~0u;
        dirty = true;
        return refresh();
    }

    bool SpriteAnimRenderer::tick(uint64_t dtNs) {
        animator.update(dtNs);
        return refresh();
    }

    bool SpriteAnimRenderer::refresh() {
        if (group) { return true; }   // 묶음이 그림
        const SpriteCut* cut = anim.get() ? animator.currentCut() : nullptr;
        if (!cut) {   // 클립 없음: 그리지 않음
            if (shownSheet == ~0u && !dirty) { return true; }
            if (!batch.update(nullptr, 0)) { return false; }
            batch.apply(&item);
            shownSheet = shownSprite = ~0u;
            dirty = false;
            return true;
        }
        if (!dirty && cut->sheet == shownSheet && cut->sprite == shownSprite) { return true; }
        Sprite s = anim->sheet(cut->sheet)->sprite(cut->sprite);
        s.color = color;
        if (!batch.update(&s, 1)) { return false; }
        batch.apply(&item);
        item.setMaterial(cut->sheet < materialCount ? &materials[cut->sheet] : nullptr);
        shownSheet = cut->sheet;
        shownSprite = cut->sprite;
        dirty = false;
        return true;
    }
}
