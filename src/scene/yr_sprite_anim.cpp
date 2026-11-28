// 컷 애니메이션 애셋 읽기·묶기와 재생기(yr_sprite_anim.h). 그래픽스를 부르지 않습니다(컴포넌트는 yr_sprite_anim_renderer.cpp).
#include "yr_sprite_anim.h"
#include "../core/yr_json.h"

#include <cmath>
#include <cstring>

namespace yr {
    namespace {
        uint32_t lineAt(const char* text, size_t size, size_t at) {
            uint32_t l = 1;
            const size_t end = at < size ? at : size;
            for (size_t i = 0; i < end; ++i) { if (text[i] == '\n') { ++l; } }
            return l;
        }

        bool onlyKeys(const Json& o, const char* const* keys, size_t n) {
            for (size_t i = 0; i < o.size(); ++i) {
                bool known = false;
                for (size_t k = 0; k < n && !known; ++k) { known = std::strcmp(o.keyAt(i), keys[k]) == 0; }
                if (!known) { return false; }
            }
            return true;
        }

        /// 비지 않은 글 칸.
        bool text(const Json* j, const char** p, size_t* n) {
            if (!j || !j->isString()) { return false; }
            *p = j->asString(n);
            return *n > 0;
        }
    }

    SpriteAnimation::Result SpriteAnimation::parse(const char* source, size_t size, SpriteAnimation* out, uint32_t* line) {
        *out = SpriteAnimation();
        if (line) { *line = 0; }
        size_t errorAt = 0;
        const Json doc = Json::parse(source, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) { *line = lineAt(source, size, errorAt); }
            return Result::JSON;
        }
        static const char* const TOP[] = { "sheet", "clips" };
        static const char* const CLIP[] = { "name", "loop", "cuts", "tags" };
        static const char* const CUT[] = { "sprite", "ms", "sheet" };
        static const char* const TAG[] = { "name", "cut" };
        if (!doc.isObject() || !onlyKeys(doc, TOP, 2)) { return Result::NOT_OBJECT; }
        const char* p = nullptr;
        size_t n = 0;
        if (!text(doc.find("sheet"), &p, &n)) { return Result::NO_SHEET; }
        SpriteAnimation a;
        a.sheetPaths_.pushBack(String(p, n));
        const Json* clips = doc.find("clips");
        if (!clips || !clips->isArray() || clips->size() == 0) { return Result::NO_CLIPS; }
        for (size_t ci = 0; ci < clips->size(); ++ci) {
            const Json& c = clips->at(ci);
            if (!c.isObject() || !onlyKeys(c, CLIP, 4) || !text(c.find("name"), &p, &n)) { return Result::BAD_CLIP; }
            SpriteClip clip;
            clip.name = String(p, n);
            if (const Json* loop = c.find("loop")) {
                if (!loop->isString()) { return Result::BAD_CLIP; }
                const char* l = loop->asString();
                if (std::strcmp(l, "repeat") == 0) { clip.loop = SpriteLoop::REPEAT; }
                else if (std::strcmp(l, "once") == 0) { clip.loop = SpriteLoop::ONCE; }
                else if (std::strcmp(l, "pingpong") == 0) { clip.loop = SpriteLoop::PINGPONG; }
                else { return Result::BAD_CLIP; }
            }
            const Json* cuts = c.find("cuts");
            if (!cuts || !cuts->isArray() || cuts->size() == 0) { return Result::BAD_CLIP; }
            clip.firstCut = uint32_t(a.cuts_.size());
            clip.cutCount = uint32_t(cuts->size());
            for (size_t k = 0; k < cuts->size(); ++k) {
                const Json& u = cuts->at(k);
                if (!u.isObject() || !onlyKeys(u, CUT, 3) || !text(u.find("sprite"), &p, &n)) { return Result::BAD_CUT; }
                String sprite(p, n);
                const Json* ms = u.find("ms");
                if (!ms || !ms->isNumber()) { return Result::BAD_CUT; }
                const double v = ms->asDouble();
                if (!std::isfinite(v) || !(v > 0.0) || v > 1e9) { return Result::BAD_CUT; }   // 1e9 ms ≈ 11.6 일(ns 합이 넘치지 않게)
                SpriteCut cut;
                cut.durationNs = uint64_t(std::llround(v * 1e6));
                if (cut.durationNs == 0) { cut.durationNs = 1; }
                if (const Json* sh = u.find("sheet")) {
                    if (!text(sh, &p, &n)) { return Result::BAD_CUT; }
                    const StringView path(p, n);
                    uint32_t idx = NONE;
                    for (uint32_t s = 0; s < a.sheetPaths_.size() && idx == NONE; ++s) { if (StringView(a.sheetPaths_[s]) == path) { idx = s; } }
                    if (idx == NONE) { idx = uint32_t(a.sheetPaths_.size()); a.sheetPaths_.pushBack(String(path)); }
                    cut.sheet = idx;
                }
                clip.durationNs += cut.durationNs;
                a.cuts_.pushBack(cut);
                a.cutSprites_.pushBack(std::move(sprite));
            }
            clip.firstTag = uint32_t(a.tags_.size());
            if (const Json* tags = c.find("tags")) {
                if (!tags->isArray()) { return Result::BAD_TAG; }
                for (size_t k = 0; k < tags->size(); ++k) {
                    const Json& t = tags->at(k);
                    if (!t.isObject() || !onlyKeys(t, TAG, 2) || !text(t.find("name"), &p, &n)) { return Result::BAD_TAG; }
                    const Json* cut = t.find("cut");
                    if (!cut || !cut->isInteger() || cut->asInt64() < 0 || cut->asInt64() >= int64_t(clip.cutCount)) { return Result::BAD_TAG; }
                    SpriteTag tag;
                    tag.name = String(p, n);
                    tag.cut = uint32_t(cut->asInt64());
                    a.tags_.pushBack(std::move(tag));
                }
            }
            clip.tagCount = uint32_t(a.tags_.size()) - clip.firstTag;
            if (!a.clipNames_.tryEmplace(clip.name.clone(), uint32_t(a.clips_.size())).second) { return Result::DUPLICATE_CLIP; }
            a.clips_.pushBack(std::move(clip));
        }
        *out = std::move(a);
        return Result::OK;
    }

    void SpriteAnimation::dependencies(Array<AssetId>* out) const {
        for (const String& s : sheetPaths_) { out->pushBack(AssetId{ AssetType::SPRITE_SHEET, s.clone() }); }
    }

    SpriteAnimation::Result SpriteAnimation::attachSheets(const SpriteSheet* const* sheets, uint32_t count) {
        if (count != sheetPaths_.size()) { return Result::SHEET; }
        for (uint32_t i = 0; i < count; ++i) { if (!sheets[i]) { return Result::SHEET; } }
        if (cutSprites_.size() == cuts_.size()) {   // 아직 이름(처음 묶음)
            for (size_t i = 0; i < cuts_.size(); ++i) {
                const uint32_t idx = sheets[cuts_[i].sheet]->find(cutSprites_[i]);
                if (idx == SpriteSheet::NONE) { return Result::SPRITE; }
                cuts_[i].sprite = idx;
            }
            cutSprites_.clear();
        }
        sheets_.clear();
        for (uint32_t i = 0; i < count; ++i) { sheets_.pushBack(sheets[i]); }
        return Result::OK;
    }

    uint32_t SpriteAnimation::findClip(StringView name) const {
        const uint32_t* i = clipNames_.find(name);
        return i ? *i : NONE;
    }

    // ---------------------------------------------------------------- 재생기

    void SpriteAnimator::setAnimation(const SpriteAnimation* animation) {
        anim = animation;
        clipIndex = NONE;
        step = 0;
        timeInCut = 0;
        carry = 0.0;
        done = false;
        skipped = 0;
        entered.clear();
        taggedNow.clear();
    }

    bool SpriteAnimator::play(uint32_t clip, bool restart) {
        if (!anim || clip >= anim->clips().size()) { return false; }
        if (!restart && clip == clipIndex) { paused = false; return true; }
        clipIndex = clip;
        step = 0;
        timeInCut = 0;
        carry = 0.0;
        done = false;
        paused = false;
        skipped = 0;
        entered.clear();
        taggedNow.clear();
        enter(0);
        return true;
    }

    bool SpriteAnimator::play(StringView clipName, bool restart) {
        return anim && play(anim->findClip(clipName), restart);
    }

    void SpriteAnimator::setSpeed(float s) noexcept {
        if (std::isfinite(s) && s >= 0.0f) { speedScale = s; }
    }

    uint32_t SpriteAnimator::cut() const noexcept {
        if (!anim || clipIndex == NONE) { return NONE; }
        const uint32_t n = anim->clips()[clipIndex].cutCount;
        return step < n ? step : 2 * n - 2 - step;
    }

    const SpriteCut* SpriteAnimator::currentCut() const noexcept {
        const uint32_t c = cut();
        return c == NONE ? nullptr : &anim->cuts()[anim->clips()[clipIndex].firstCut + c];
    }

    void SpriteAnimator::enter(uint32_t cutInClip) {
        entered.pushBack(cutInClip);
        const SpriteClip& c = anim->clips()[clipIndex];
        for (uint32_t t = 0; t < c.tagCount; ++t) {
            if (anim->tags()[c.firstTag + t].cut == cutInClip) { taggedNow.pushBack(c.firstTag + t); }
        }
    }

    void SpriteAnimator::update(uint64_t dtNs) {
        entered.clear();
        taggedNow.clear();
        skipped = 0;
        if (!anim || clipIndex == NONE || paused || done) { return; }
        const SpriteClip& c = anim->clips()[clipIndex];
        const SpriteCut* cuts = anim->cuts().data() + c.firstCut;
        const uint32_t n = c.cutCount;
        const bool ping = c.loop == SpriteLoop::PINGPONG && n >= 2;
        const uint32_t length = ping ? 2 * n - 2 : n;

        uint64_t adv = dtNs;
        if (speedScale != 1.0f) {
            const double scaled = double(dtNs) * double(speedScale) + carry;
            adv = uint64_t(scaled);
            carry = scaled - double(adv);
        }
        // 한 바퀴의 두 배를 넘으면 가운데 온 바퀴를 접습니다(위상은 그대로).
        if (c.loop != SpriteLoop::ONCE) {
            const uint64_t period = ping ? 2 * c.durationNs - cuts[0].durationNs - cuts[n - 1].durationNs : c.durationNs;
            if (period > 0 && adv > 2 * period) {
                const uint64_t k = adv / period - 1;
                adv -= k * period;
                skipped = k > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(k);
            }
        }
        while (adv > 0) {
            const uint32_t ci = step < n ? step : 2 * n - 2 - step;
            const uint64_t left = cuts[ci].durationNs - timeInCut;
            if (adv < left) { timeInCut += adv; break; }
            adv -= left;
            if (step + 1 < length) { ++step; }
            else if (c.loop == SpriteLoop::ONCE) { timeInCut = cuts[ci].durationNs; done = true; break; }
            else { step = 0; }
            timeInCut = 0;
            enter(step < n ? step : 2 * n - 2 - step);
        }
    }
}
