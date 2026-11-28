#include "yr_sprite_sheet.h"
#include "yr_nine_slice.h"
#include "../core/yr_json.h"

#include <cmath>
#include <cstring>

namespace yr {
    namespace {
        /// JSON 문법 오류 자리의 줄(1 부터).
        uint32_t lineAt(const char* text, size_t size, size_t at) {
            uint32_t l = 1;
            const size_t end = at < size ? at : size;
            for (size_t i = 0; i < end; ++i) { if (text[i] == '\n') { ++l; } }
            return l;
        }
    }

    SpriteSheet::Result SpriteSheet::parse(const char* text, size_t size, SpriteSheet* out, uint32_t* line) {
        *out = SpriteSheet();
        if (line) { *line = 0; }
        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) { *line = lineAt(text, size, errorAt); }
            return Result::JSON;
        }
        if (!doc.isObject()) { return Result::NOT_OBJECT; }
        for (size_t i = 0; i < doc.size(); ++i) {
            if (std::strcmp(doc.keyAt(i), "texture") != 0 && std::strcmp(doc.keyAt(i), "sprites") != 0) { return Result::NOT_OBJECT; }
        }
        const Json* tex = doc.find("texture");
        if (!tex || !tex->isString()) { return Result::NO_TEXTURE; }
        size_t tlen = 0;
        const char* tp = tex->asString(&tlen);
        if (tlen == 0) { return Result::NO_TEXTURE; }
        const Json* sprites = doc.find("sprites");
        if (!sprites || !sprites->isObject()) { return Result::NO_SPRITES; }

        SpriteSheet s;
        s.texturePath_ = String(tp, tlen);
        for (size_t i = 0; i < sprites->size(); ++i) {
            const char* name = sprites->keyAt(i);
            const Json& e = sprites->at(i);
            if (!name[0] || !e.isObject()) { return Result::BAD_SPRITE; }
            for (size_t k = 0; k < e.size(); ++k) {
                if (std::strcmp(e.keyAt(k), "rect") != 0 && std::strcmp(e.keyAt(k), "origin") != 0 && std::strcmp(e.keyAt(k), "slice") != 0) { return Result::BAD_SPRITE; }
            }
            const Json* rect = e.find("rect");
            const Json* origin = e.find("origin");
            if (!rect || !rect->isArray() || rect->size() != 4) { return Result::BAD_SPRITE; }
            const Json* slice = e.find("slice");
            if (origin && (!origin->isArray() || origin->size() != 2)) { return Result::BAD_SPRITE; }
            if (slice && (!slice->isArray() || slice->size() != 4)) { return Result::BAD_SPRITE; }
            float v[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
            for (size_t k = 0; k < 4; ++k) {
                if (!rect->at(k).isNumber()) { return Result::BAD_SPRITE; }
                v[k] = rect->at(k).asFloat();
            }
            for (size_t k = 0; origin && k < 2; ++k) {
                if (!origin->at(k).isNumber()) { return Result::BAD_SPRITE; }
                v[4 + k] = origin->at(k).asFloat();
            }
            for (size_t k = 0; slice && k < 4; ++k) {
                if (!slice->at(k).isNumber()) { return Result::BAD_SPRITE; }
                v[6 + k] = slice->at(k).asFloat();
            }
            for (float f : v) { if (!std::isfinite(f)) { return Result::BAD_SPRITE; } }
            if (v[0] == v[2] || v[1] == v[3]) { return Result::BAD_SPRITE; }
            if (v[6] < 0 || v[7] < 0 || v[8] < 0 || v[9] < 0) { return Result::BAD_SPRITE; }
            if (v[6] + v[8] > std::fabs(v[2] - v[0]) || v[7] + v[9] > std::fabs(v[3] - v[1])) { return Result::BAD_SPRITE; }
            Entry en;
            en.name = String(name);
            en.x0 = v[0]; en.y0 = v[1]; en.x1 = v[2]; en.y1 = v[3];
            en.originX = v[4]; en.originY = v[5];
            en.sliceLeft = v[6]; en.sliceTop = v[7]; en.sliceRight = v[8]; en.sliceBottom = v[9];
            if (!s.names_.tryEmplace(String(name), uint32_t(s.entries_.size())).second) { return Result::DUPLICATE_SPRITE; }
            s.entries_.pushBack(std::move(en));
        }
        *out = std::move(s);
        return Result::OK;
    }

    void SpriteSheet::dependencies(Array<AssetId>* out) const {
        out->pushBack(AssetId{ AssetType::TEXTURE, texturePath_.clone() });
    }

    SpriteSheet::Result SpriteSheet::attachTexture(const Texture* texture, uint32_t width, uint32_t height) {
        if (!texture || !width || !height) { return Result::TEXTURE; }
        const float w = float(width), h = float(height);
        for (const Entry& e : entries_) {
            const float lo[2] = { e.x0 < e.x1 ? e.x0 : e.x1, e.y0 < e.y1 ? e.y0 : e.y1 };
            const float hi[2] = { e.x0 < e.x1 ? e.x1 : e.x0, e.y0 < e.y1 ? e.y1 : e.y0 };
            if (lo[0] < 0 || lo[1] < 0 || hi[0] > w || hi[1] > h) { return Result::TEXTURE; }
        }
        for (Entry& e : entries_) {
            e.uv = vec4(e.x0 / w, e.y0 / h, e.x1 / w, e.y1 / h);
            // 안쪽 사각형: 그린 왼쪽(x0 쪽)의 여백은 뒤집히지 않았으면 왼 여백, 뒤집혔으면(x0 > x1) 오른 여백(텍스처 기준).
            const bool fx = e.x0 > e.x1, fy = e.y0 > e.y1;
            const float ix0 = fx ? e.x0 - e.sliceRight : e.x0 + e.sliceLeft, ix1 = fx ? e.x1 + e.sliceLeft : e.x1 - e.sliceRight;
            const float iy0 = fy ? e.y0 - e.sliceBottom : e.y0 + e.sliceTop, iy1 = fy ? e.y1 + e.sliceTop : e.y1 - e.sliceBottom;
            e.innerUv = vec4(ix0 / w, iy0 / h, ix1 / w, iy1 / h);
        }
        texture_ = texture;
        return Result::OK;
    }

    uint32_t SpriteSheet::find(StringView name) const {
        const uint32_t* i = names_.find(name);
        return i ? *i : NONE;
    }

    Sprite SpriteSheet::sprite(uint32_t i) const {
        Sprite s;
        if (i >= entries_.size()) { return s; }
        const Entry& e = entries_[i];
        const float w = std::fabs(e.x1 - e.x0), h = std::fabs(e.y1 - e.y0);
        s.size = vec2(w, h);
        s.pivot = vec2(e.originX / w, e.originY / h);
        s.uv = e.uv;
        return s;
    }

    NineSlice SpriteSheet::nineSlice(uint32_t i, const vec2& size, float borderScale) const {
        NineSlice n;
        if (i >= entries_.size()) { return n; }
        const Entry& e = entries_[i];
        const float w = std::fabs(e.x1 - e.x0), h = std::fabs(e.y1 - e.y0);
        const bool fx = e.x0 > e.x1, fy = e.y0 > e.y1;
        n.size = size;
        n.pivot = vec2(e.originX / w, e.originY / h);
        n.uv = e.uv;
        n.innerUv = e.innerUv;
        n.border = vec4((fx ? e.sliceRight : e.sliceLeft) * borderScale, (fy ? e.sliceBottom : e.sliceTop) * borderScale,
                        (fx ? e.sliceLeft : e.sliceRight) * borderScale, (fy ? e.sliceTop : e.sliceBottom) * borderScale);
        return n;
    }
}
