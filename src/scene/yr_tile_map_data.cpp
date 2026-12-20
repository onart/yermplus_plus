// 타일맵의 그래픽스 없는 부분(TileSet·TileLayer·TileMap 과 그 애셋 읽기, yr_tile_map.h). GPU 없이 단위 시험(tests/unit/tilemap)이 엮습니다.
#include "yr_tile_map.h"
#include "../core/yr_json.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>

namespace yr {
    namespace {
        /// TileLayer::editCount 의 다음 값(tick 스레드만 — 층끼리 겹치지 않게 하나로 셈).
        uint64_t layerEditClock = 0;
    }

    // ---------------------------------------------------------------- TileSet

    bool TileSet::setGrid(uint32_t textureWidth, uint32_t textureHeight, uint32_t tileWidth, uint32_t tileHeight, uint32_t spacing_,
                          uint32_t margin_, uint32_t columns) {
        if (!textureWidth || !textureHeight || !tileWidth || !tileHeight || !columns) {
            YR_DEBUG_ALERT("TileSet::setGrid: 0 크기");
            return false;
        }
        // 열 columns 개가 너비 안에 들어가야 함: margin + columns × tile + (columns − 1) × spacing ≤ 너비.
        const uint64_t usedX = uint64_t(margin_) + uint64_t(columns) * tileWidth + uint64_t(columns - 1) * spacing_;
        if (usedX > textureWidth) { YR_DEBUG_ALERT("TileSet::setGrid: 열이 텍스처를 넘음", columns); return false; }
        if (uint64_t(margin_) + tileHeight > textureHeight) { YR_DEBUG_ALERT("TileSet::setGrid: 한 행도 안 들어감"); return false; }
        const uint64_t rows = 1 + (uint64_t(textureHeight) - margin_ - tileHeight) / (uint64_t(tileHeight) + spacing_);
        const uint64_t n = rows * columns;
        texW = textureWidth;
        texH = textureHeight;
        tileW = tileWidth;
        tileH = tileHeight;
        gap = spacing_;
        edge = margin_;
        cols = columns;
        count = n > 65535 ? 65535u : uint32_t(n);
        anims.clear();
        frames.clear();
        animSlot.clear();
        animSlot.resize(count, uint8_t(0));
        kinds.clear();
        kinds.resize(count, uint8_t(0));
        return true;
    }

    bool TileSet::setAnimations(const TileAnimation* animations, uint32_t n) {
        if (n && !animations) { YR_DEBUG_ALERT("TileSet::setAnimations: nullptr", n); return false; }
        if (n > MAX_ANIMATIONS) { YR_DEBUG_ALERT("TileSet::setAnimations: 너무 많음", n); return false; }
        // 1. 검사(바뀌기 전에 모두).
        uint32_t total = 0;
        for (uint32_t i = 0; i < n; ++i) {
            const TileAnimation& a = animations[i];
            if (!a.tile || a.tile > count) { YR_DEBUG_ALERT("TileSet::setAnimations: 바탕 번호 범위 밖", i, a.tile); return false; }
            if (!a.frameCount || !a.frames) { YR_DEBUG_ALERT("TileSet::setAnimations: 빈 컷 목록", i); return false; }
            for (uint32_t j = 0; j < i; ++j) {
                if (animations[j].tile == a.tile) { YR_DEBUG_ALERT("TileSet::setAnimations: 바탕 번호 겹침", a.tile); return false; }
            }
            uint64_t period = 0;
            for (uint32_t k = 0; k < a.frameCount; ++k) {
                const TileAnimFrame& f = a.frames[k];
                if (!f.tile || f.tile > count) { YR_DEBUG_ALERT("TileSet::setAnimations: 컷 번호 범위 밖", i, k); return false; }
                if (!f.durationNs || f.durationNs > UINT64_MAX - period) { YR_DEBUG_ALERT("TileSet::setAnimations: 컷 시간", i, k); return false; }
                period += f.durationNs;
            }
            if (a.frameCount > UINT32_MAX - total) { YR_DEBUG_ALERT("TileSet::setAnimations: 컷이 너무 많음"); return false; }
            total += a.frameCount;
        }
        // 2. 옮김.
        anims.clear();
        frames.clear();
        anims.reserve(n);
        frames.reserve(total);
        for (uint8_t& s : animSlot) { s = 0; }
        for (uint32_t i = 0; i < n; ++i) {
            const TileAnimation& a = animations[i];
            Anim m;
            m.tile = a.tile;
            m.first = uint32_t(frames.size());
            m.frameCount = a.frameCount;
            m.period = 0;
            for (uint32_t k = 0; k < a.frameCount; ++k) {
                frames.pushBack(a.frames[k]);
                m.period += a.frames[k].durationNs;
            }
            anims.pushBack(m);
            animSlot[a.tile - 1u] = uint8_t(i + 1);
        }
        return true;
    }

    bool TileSet::setCollision(const uint8_t* k, uint32_t n) {
        if (n && !k) { YR_DEBUG_ALERT("TileSet::setCollision: nullptr", n); return false; }
        if (n > count) { YR_DEBUG_ALERT("TileSet::setCollision: 타일 수보다 많음", n, count); return false; }
        for (uint32_t i = 0; i < count; ++i) { kinds[i] = i < n ? k[i] : uint8_t(0); }
        return true;
    }

    uint8_t TileSet::collision(uint16_t tile) const noexcept {
        return tile && tile <= count ? kinds[tile - 1u] : uint8_t(0);
    }

    uint32_t TileSet::animationOf(uint16_t tile) const noexcept {
        if (!tile || tile > count) { return NONE; }
        const uint8_t s = animSlot[tile - 1u];
        return s ? uint32_t(s - 1u) : NONE;
    }

    uint16_t TileSet::animatedTile(uint32_t a, uint64_t timeNs) const noexcept {
        if (a >= anims.size()) { return 0; }
        const Anim& m = anims[a];
        uint64_t t = timeNs % m.period;
        for (uint32_t k = 0; k < m.frameCount; ++k) {
            const TileAnimFrame& f = frames[m.first + k];
            if (t < f.durationNs) { return f.tile; }
            t -= f.durationNs;
        }
        return frames[m.first + m.frameCount - 1].tile;   // 닿지 않음(t < period)
    }

    vec4 TileSet::tileUv(uint16_t tile) const noexcept {
        if (!tile || tile > count) { return vec4(0, 0, 0, 0); }
        const uint32_t i = tile - 1u, row = i / cols, col = i - row * cols;
        // 정점 셰이더(tile.vert)와 같은 식: 첫 타일 uv + (열, 행) × 건너는 uv, 타일 uv 크기.
        const float u0 = float(edge) / float(texW), v0 = float(edge) / float(texH);
        const float su = float(tileW + gap) / float(texW), sv = float(tileH + gap) / float(texH);
        const float tu = float(tileW) / float(texW), tv = float(tileH) / float(texH);
        const float x = u0 + float(col) * su, y = v0 + float(row) * sv;
        return vec4(x, y, x + tu, y + tv);
    }

    vec2 TileSet::cellUv(TileCell c, const vec2& corner) const noexcept {
        const vec4 r = tileUv(c.tile);
        // 그림에 D → X → Y 차례로 적용 = 읽는 점에는 거꾸로(Y, X, 그다음 D) 적용.
        float tx = corner.x, ty = corner.y;
        if (c.flags & TILE_FLIP_X) { tx = 1.0f - tx; }
        if (c.flags & TILE_FLIP_Y) { ty = 1.0f - ty; }
        if (c.flags & TILE_FLIP_D) { const float s = tx; tx = ty; ty = s; }
        return vec2(r.x + tx * (r.z - r.x), r.y + ty * (r.w - r.y));
    }

    // ---------------------------------------------------------------- TileLayer

    bool TileLayer::resize(uint32_t width, uint32_t height, uint32_t chunkSize) {
        if (!width || !height || width > 65535 || height > 65535) { YR_DEBUG_ALERT("TileLayer::resize: 크기", width, height); return false; }
        if (!chunkSize || chunkSize > 256) { YR_DEBUG_ALERT("TileLayer::resize: 청크 크기", chunkSize); return false; }
        Array<TileCell> next;
        next.resize(size_t(width) * height);
        const uint32_t kw = yr::min(width, w), kh = yr::min(height, h);
        for (uint32_t y = 0; y < kh; ++y) {
            for (uint32_t x = 0; x < kw; ++x) { next[size_t(y) * width + x] = data[size_t(y) * w + x]; }
        }
        data = static_cast<Array<TileCell>&&>(next);
        w = width;
        h = height;
        chunk = chunkSize;
        cx = (width + chunkSize - 1) / chunkSize;
        cy = (height + chunkSize - 1) / chunkSize;
        dirty.clear();
        dirty.resize(size_t(cx) * cy, uint8_t(0));
        markAllDirty();
        return true;
    }

    TileCell TileLayer::getTile(uint32_t x, uint32_t y) const noexcept {
        return x < w && y < h ? data[size_t(y) * w + x] : TileCell();
    }

    bool TileLayer::setTile(uint32_t x, uint32_t y, TileCell c) {
        if (x >= w || y >= h) { YR_DEBUG_ALERT("TileLayer::setTile: 범위 밖", x, y); return false; }
        TileCell& d = data[size_t(y) * w + x];
        if (d.tile == c.tile && d.flags == c.flags && d.reserved == c.reserved) { return true; }
        d = c;
        edits = ++layerEditClock;
        const uint32_t k = (y / chunk) * cx + x / chunk;
        if (!dirty[k]) { dirty[k] = 1; ++dirtyCount; }
        return true;
    }

    bool TileLayer::setTiles(const TileCell* cells_, uint32_t n) {
        if (n != uint64_t(w) * h || (n && !cells_)) { YR_DEBUG_ALERT("TileLayer::setTiles: 칸 수", n); return false; }
        for (uint32_t i = 0; i < n; ++i) { data[i] = cells_[i]; }
        markAllDirty();
        return true;
    }

    void TileLayer::clearChunkDirty(uint32_t k) noexcept {
        if (k < dirty.size() && dirty[k]) { dirty[k] = 0; --dirtyCount; }
    }

    void TileLayer::markAllDirty() noexcept {
        edits = ++layerEditClock;
        for (uint8_t& d : dirty) { d = 1; }
        dirtyCount = uint32_t(dirty.size());
    }

    // ---------------------------------------------------------------- TileMap

    bool TileMap::setCellSize(const vec2& s) {
        if (!(std::isfinite(s.x) && std::isfinite(s.y) && s.x > 0 && s.y > 0)) { YR_DEBUG_ALERT("TileMap::setCellSize: 양의 유한값이 아님"); return false; }
        cell = s;
        return true;
    }

    bool TileMap::setOrigin(const vec2& o) {
        if (!(std::isfinite(o.x) && std::isfinite(o.y))) { YR_DEBUG_ALERT("TileMap::setOrigin: 유한하지 않음"); return false; }
        origin = o;
        return true;
    }

    uint32_t TileMap::addLayer(uint32_t width, uint32_t height, const TileSet* set, uint32_t chunkSize) {
        TileLayer l;
        if (!l.resize(width, height, chunkSize)) { return NONE; }
        l.setTileSet(set);
        l.setSortPriority(int16_t(yr::min<size_t>(layers.size(), 32767)));
        const uint32_t i = uint32_t(layers.size());
        layers.pushBack(static_cast<TileLayer&&>(l));
        return i;
    }

    AABB2D TileMap::bounds(bool nonEmptyOnly) const {
        AABB2D b;
        for (const TileLayer& l : layers) {
            uint32_t x0 = 0, y0 = 0, x1 = l.width(), y1 = l.height();   // 칸 [x0, x1) × [y0, y1)
            if (nonEmptyOnly) {
                x0 = l.width(); y0 = l.height(); x1 = 0; y1 = 0;
                const TileCell* c = l.cells();
                for (uint32_t y = 0; y < l.height(); ++y) {
                    for (uint32_t x = 0; x < l.width(); ++x) {
                        if (!c[size_t(y) * l.width() + x].tile) { continue; }
                        x0 = yr::min(x0, x); y0 = yr::min(y0, y);
                        x1 = yr::max(x1, x + 1); y1 = yr::max(y1, y + 1);
                    }
                }
                if (x0 >= x1) { continue; }
            }
            const vec2 lo(origin.x + float(x0) * cell.x, origin.y + float(y0) * cell.y);
            const vec2 hi(origin.x + float(x1) * cell.x, origin.y + float(y1) * cell.y);
            b.min.x = yr::min(b.min.x, lo.x); b.min.y = yr::min(b.min.y, lo.y);
            b.max.x = yr::max(b.max.x, hi.x); b.max.y = yr::max(b.max.y, hi.y);
        }
        return b;
    }

    bool TileMap::cellAt(uint32_t li, const vec2& p, uint32_t* x, uint32_t* y) const {
        if (li >= layers.size()) { YR_DEBUG_ALERT("TileMap::cellAt: 층 범위 밖", li); return false; }
        const TileLayer& l = layers[li];
        const float fx = std::floor((p.x - origin.x) / cell.x), fy = std::floor((p.y - origin.y) / cell.y);
        if (!(fx >= 0 && fy >= 0 && fx < float(l.width()) && fy < float(l.height()))) { return false; }
        if (x) { *x = uint32_t(fx); }
        if (y) { *y = uint32_t(fy); }
        return true;
    }

    uint32_t TileMap::overlap(uint32_t li, const AABB2D& r, TileHit* out, uint32_t capacity, uint8_t minCollision) const {
        if (li >= layers.size()) { YR_DEBUG_ALERT("TileMap::overlap: 층 범위 밖", li); return 0; }
        if (capacity && !out) { YR_DEBUG_ALERT("TileMap::overlap: nullptr", capacity); return 0; }
        const TileLayer& l = layers[li];
        if (!(r.min.x < r.max.x && r.min.y < r.max.y)) { return 0; }   // 넓이 없음(빈 AABB 포함)
        // 칸 x 의 [x, x + 1) × cell 이 (r.min, r.max) 와 넓이로 겹침 = x < (max − o) / c 이고 x + 1 > (min − o) / c.
        const float ax = (r.min.x - origin.x) / cell.x, bx = (r.max.x - origin.x) / cell.x;
        const float ay = (r.min.y - origin.y) / cell.y, by = (r.max.y - origin.y) / cell.y;
        const float W = float(l.width()), H = float(l.height());
        const float fx0 = yr::max(0.0f, std::floor(ax)), fy0 = yr::max(0.0f, std::floor(ay));
        const float fx1 = yr::min(W, std::ceil(bx)), fy1 = yr::min(H, std::ceil(by));   // 끝 칸(배타)
        if (!(fx0 < fx1 && fy0 < fy1)) { return 0; }
        const uint32_t x0 = uint32_t(fx0), y0 = uint32_t(fy0), x1 = uint32_t(fx1), y1 = uint32_t(fy1);
        const TileSet* set = l.tileSet();
        const TileCell* c = l.cells();
        uint32_t found = 0;
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = x0; x < x1; ++x) {
                const TileCell v = c[size_t(y) * l.width() + x];
                const uint8_t kind = set ? set->collision(v.tile) : uint8_t(0);
                if (minCollision && kind < minCollision) { continue; }
                if (found < capacity) {
                    TileHit& hit = out[found];
                    hit.x = x;
                    hit.y = y;
                    hit.cell = v;
                    hit.collision = kind;
                }
                ++found;
            }
        }
        return found;
    }

    // ---------------------------------------------------------------- 애셋 읽기(OS2b)

    namespace {
        /// JSON 문법 오류 자리의 줄(1 부터).
        uint32_t tileLineAt(const char* text, size_t size, size_t at) {
            uint32_t l = 1;
            const size_t end = at < size ? at : size;
            for (size_t i = 0; i < end; ++i) { if (text[i] == '\n') { ++l; } }
            return l;
        }

        /// 0 이상 정수(상한 max)면 true.
        bool readUint(const Json* j, uint64_t max, uint32_t* out) {
            if (!j || !j->isInteger()) { return false; }
            const int64_t v = j->asInt64();
            if (v < 0 || uint64_t(v) > max) { return false; }
            *out = uint32_t(v);
            return true;
        }
    }

    TileSet::Result TileSet::parse(const char* text, size_t size, TileSet* out, uint32_t* line) {
        *out = TileSet();
        if (line) { *line = 0; }
        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) { *line = tileLineAt(text, size, errorAt); }
            return Result::JSON;
        }
        if (!doc.isObject()) { return Result::NOT_OBJECT; }
        static const char* const KEYS[] = { "texture", "tile", "spacing", "margin", "columns", "animations", "collision" };
        for (size_t i = 0; i < doc.size(); ++i) {
            bool known = false;
            for (const char* k : KEYS) { known = known || std::strcmp(doc.keyAt(i), k) == 0; }
            if (!known) { return Result::NOT_OBJECT; }
        }
        const Json* tex = doc.find("texture");
        if (!tex || !tex->isString()) { return Result::NO_TEXTURE; }
        size_t tlen = 0;
        const char* tp = tex->asString(&tlen);
        if (tlen == 0) { return Result::NO_TEXTURE; }

        TileSet s;
        s.texturePath_ = String(tp, tlen);
        const Json* tile = doc.find("tile");
        if (!tile || !tile->isArray() || tile->size() != 2 || !readUint(&tile->at(0), 65535, &s.pendTileW) || !readUint(&tile->at(1), 65535, &s.pendTileH) ||
            !s.pendTileW || !s.pendTileH) {
            return Result::BAD_GRID;
        }
        const Json* spacing = doc.find("spacing");
        const Json* margin = doc.find("margin");
        const Json* columns = doc.find("columns");
        if ((spacing && !readUint(spacing, 65535, &s.pendSpacing)) || (margin && !readUint(margin, 65535, &s.pendMargin)) ||
            (columns && (!readUint(columns, 65535, &s.pendColumns) || !s.pendColumns))) {
            return Result::BAD_GRID;
        }

        if (const Json* anims = doc.find("animations")) {
            if (!anims->isArray()) { return Result::BAD_ANIMATION; }
            for (size_t i = 0; i < anims->size(); ++i) {
                const Json& a = anims->at(i);
                if (!a.isObject()) { return Result::BAD_ANIMATION; }
                for (size_t k = 0; k < a.size(); ++k) {
                    if (std::strcmp(a.keyAt(k), "tile") != 0 && std::strcmp(a.keyAt(k), "frames") != 0) { return Result::BAD_ANIMATION; }
                }
                uint32_t base = 0;
                const Json* frames = a.find("frames");
                if (!readUint(a.find("tile"), 65535, &base) || !base || !frames || !frames->isArray() || frames->size() == 0) { return Result::BAD_ANIMATION; }
                PendingAnim p;
                p.tile = uint16_t(base);
                p.first = uint32_t(s.pendFrames.size());
                p.frameCount = uint32_t(frames->size());
                for (size_t k = 0; k < frames->size(); ++k) {
                    const Json& f = frames->at(k);
                    if (!f.isObject()) { return Result::BAD_ANIMATION; }
                    for (size_t q = 0; q < f.size(); ++q) {
                        if (std::strcmp(f.keyAt(q), "tile") != 0 && std::strcmp(f.keyAt(q), "ms") != 0) { return Result::BAD_ANIMATION; }
                    }
                    uint32_t t = 0;
                    const Json* ms = f.find("ms");
                    if (!readUint(f.find("tile"), 65535, &t) || !t || !ms || !ms->isNumber()) { return Result::BAD_ANIMATION; }
                    const double m = ms->asDouble();
                    if (!(std::isfinite(m) && m > 0 && m < 1e12)) { return Result::BAD_ANIMATION; }   // 1e12 ms ≈ 32 년(ns 합이 넘치지 않게)
                    TileAnimFrame fr;
                    fr.tile = uint16_t(t);
                    fr.durationNs = yr::max<uint64_t>(1, uint64_t(std::llround(m * 1e6)));
                    s.pendFrames.pushBack(fr);
                }
                s.pendAnims.pushBack(p);
            }
        }

        if (const Json* coll = doc.find("collision")) {
            if (!coll->isObject()) { return Result::BAD_COLLISION; }
            for (size_t i = 0; i < coll->size(); ++i) {
                const char* key = coll->keyAt(i);
                uint32_t t = 0;
                if (!key[0]) { return Result::BAD_COLLISION; }
                for (const char* c = key; *c; ++c) {
                    if (*c < '0' || *c > '9') { return Result::BAD_COLLISION; }
                    t = t * 10 + uint32_t(*c - '0');
                    if (t > 65535) { return Result::BAD_COLLISION; }
                }
                uint32_t kind = 0;
                if (!t || !readUint(&coll->at(i), 255, &kind)) { return Result::BAD_COLLISION; }
                s.pendKinds.pushBack(uint16_t(t));
                s.pendKinds.pushBack(uint16_t(kind));
            }
        }
        *out = static_cast<TileSet&&>(s);
        return Result::OK;
    }

    void TileSet::dependencies(Array<AssetId>* out) const {
        out->pushBack(AssetId{ AssetType::TEXTURE, texturePath_.clone() });
    }

    TileSet::Result TileSet::attachTexture(const Texture* texture, uint32_t width, uint32_t height) {
        texture_ = nullptr;
        count = 0;
        if (!texture || !width || !height) { return Result::TEXTURE; }
        uint32_t c = pendColumns;
        if (!c) {   // 텍스처 너비에 드는 만큼: margin + c × tile + (c − 1) × spacing ≤ 너비
            if (uint64_t(pendMargin) + pendTileW > width) { return Result::TEXTURE; }
            c = uint32_t((uint64_t(width) - pendMargin + pendSpacing) / (uint64_t(pendTileW) + pendSpacing));
        }
        // 격자 거절은 알림 없이 TEXTURE 로(애셋 오류는 Result 로 알림).
        const uint64_t usedX = uint64_t(pendMargin) + uint64_t(c) * pendTileW + uint64_t(c - 1) * pendSpacing;
        if (usedX > width || uint64_t(pendMargin) + pendTileH > height) { return Result::TEXTURE; }
        if (!setGrid(width, height, pendTileW, pendTileH, pendSpacing, pendMargin, c)) { return Result::TEXTURE; }

        // 애니: 번호 범위·겹침·상한(setAnimations 와 같은 규칙, 알림 없이 Result 로).
        if (pendAnims.size() > MAX_ANIMATIONS) { count = 0; return Result::BAD_ANIMATION; }
        Array<TileAnimation> as;
        as.reserve(pendAnims.size());
        for (size_t i = 0; i < pendAnims.size(); ++i) {
            const PendingAnim& p = pendAnims[i];
            if (p.tile > count) { count = 0; return Result::BAD_ANIMATION; }
            for (size_t j = 0; j < i; ++j) { if (pendAnims[j].tile == p.tile) { count = 0; return Result::BAD_ANIMATION; } }
            for (uint32_t k = 0; k < p.frameCount; ++k) { if (pendFrames[p.first + k].tile > count) { count = 0; return Result::BAD_ANIMATION; } }
            TileAnimation a;
            a.tile = p.tile;
            a.frames = pendFrames.data() + p.first;
            a.frameCount = p.frameCount;
            as.pushBack(a);
        }
        if (!setAnimations(as.data(), uint32_t(as.size()))) { count = 0; return Result::BAD_ANIMATION; }
        for (size_t i = 0; i + 1 < pendKinds.size(); i += 2) {
            if (pendKinds[i] > count) { count = 0; anims.clear(); frames.clear(); return Result::BAD_COLLISION; }
            kinds[pendKinds[i] - 1u] = uint8_t(pendKinds[i + 1]);
        }
        texture_ = texture;
        return Result::OK;
    }

    TileMap::Result TileMap::parse(const char* text, size_t size, TileMap* out, uint32_t* line) {
        *out = TileMap();
        if (line) { *line = 0; }
        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) { *line = tileLineAt(text, size, errorAt); }
            return Result::JSON;
        }
        if (!doc.isObject()) { return Result::NOT_OBJECT; }
        for (size_t i = 0; i < doc.size(); ++i) {
            const char* k = doc.keyAt(i);
            if (std::strcmp(k, "cell") != 0 && std::strcmp(k, "origin") != 0 && std::strcmp(k, "layers") != 0) { return Result::NOT_OBJECT; }
        }
        TileMap m;
        const Json* cellJ = doc.find("cell");
        if (!cellJ || !cellJ->isArray() || cellJ->size() != 2 || !cellJ->at(0).isNumber() || !cellJ->at(1).isNumber()) { return Result::BAD_GRID; }
        const vec2 cs(cellJ->at(0).asFloat(), cellJ->at(1).asFloat());
        if (!(std::isfinite(cs.x) && std::isfinite(cs.y) && cs.x > 0 && cs.y > 0)) { return Result::BAD_GRID; }
        m.cell = cs;
        if (const Json* o = doc.find("origin")) {
            if (!o->isArray() || o->size() != 2 || !o->at(0).isNumber() || !o->at(1).isNumber()) { return Result::BAD_GRID; }
            const vec2 org(o->at(0).asFloat(), o->at(1).asFloat());
            if (!(std::isfinite(org.x) && std::isfinite(org.y))) { return Result::BAD_GRID; }
            m.origin = org;
        }
        const Json* layersJ = doc.find("layers");
        if (!layersJ || !layersJ->isArray()) { return Result::BAD_LAYER; }
        Array<uint8_t> bytes;
        for (size_t li = 0; li < layersJ->size(); ++li) {
            const Json& L = layersJ->at(li);
            if (!L.isObject()) { return Result::BAD_LAYER; }
            static const char* const KEYS[] = { "name", "tileset", "size", "chunk", "priority", "cells" };
            for (size_t i = 0; i < L.size(); ++i) {
                bool known = false;
                for (const char* k : KEYS) { known = known || std::strcmp(L.keyAt(i), k) == 0; }
                if (!known) { return Result::BAD_LAYER; }
            }
            const Json* ts = L.find("tileset");
            if (!ts || !ts->isString()) { return Result::BAD_LAYER; }
            size_t plen = 0;
            const char* pp = ts->asString(&plen);
            if (!plen) { return Result::BAD_LAYER; }
            const Json* sz = L.find("size");
            uint32_t w = 0, h = 0, chunk = 32;
            if (!sz || !sz->isArray() || sz->size() != 2 || !readUint(&sz->at(0), 65535, &w) || !readUint(&sz->at(1), 65535, &h) || !w || !h) {
                return Result::BAD_LAYER;
            }
            if (const Json* c = L.find("chunk")) { if (!readUint(c, 256, &chunk) || !chunk) { return Result::BAD_LAYER; } }
            int16_t priority = int16_t(li > 32767 ? 32767 : li);
            if (const Json* p = L.find("priority")) {
                if (!p->isInteger() || p->asInt64() < -32768 || p->asInt64() > 32767) { return Result::BAD_LAYER; }
                priority = int16_t(p->asInt64());
            }
            TileLayer layer;
            if (const Json* nm = L.find("name")) {
                if (!nm->isString()) { return Result::BAD_LAYER; }
                size_t nlen = 0;
                const char* np = nm->asString(&nlen);
                const StringView name(np, nlen);
                if (nlen && m.findLayer(name) != NONE) { return Result::DUPLICATE_LAYER; }
                layer.setName(name);
            }
            if (!layer.resize(w, h, chunk)) { return Result::BAD_LAYER; }
            layer.setSortPriority(priority);
            if (const Json* cellsJ = L.find("cells")) {
                if (!cellsJ->isString()) { return Result::BAD_CELLS; }
                size_t n = 0;
                const char* b64 = cellsJ->asString(&n);
                // base64(표준 글자, = 채움, 빈칸 없음) → 바이트.
                if (n % 4 != 0) { return Result::BAD_CELLS; }
                bytes.clear();
                bytes.reserve(n / 4 * 3);
                for (size_t i = 0; i < n; i += 4) {
                    uint32_t v = 0;
                    uint32_t pad = 0;
                    for (size_t k = 0; k < 4; ++k) {
                        const char ch = b64[i + k];
                        uint32_t d = 0;
                        if (ch >= 'A' && ch <= 'Z') { d = uint32_t(ch - 'A'); }
                        else if (ch >= 'a' && ch <= 'z') { d = uint32_t(ch - 'a') + 26; }
                        else if (ch >= '0' && ch <= '9') { d = uint32_t(ch - '0') + 52; }
                        else if (ch == '+') { d = 62; }
                        else if (ch == '/') { d = 63; }
                        else if (ch == '=' && i + 4 == n && k >= 2) { ++pad; }
                        else { return Result::BAD_CELLS; }
                        if (pad && ch != '=') { return Result::BAD_CELLS; }   // = 뒤에 글자
                        v = (v << 6) | d;
                    }
                    bytes.pushBack(uint8_t(v >> 16));
                    if (pad < 2) { bytes.pushBack(uint8_t(v >> 8)); }
                    if (pad < 1) { bytes.pushBack(uint8_t(v)); }
                }
                if (bytes.size() != size_t(w) * h * 4) { return Result::BAD_CELLS; }
                Array<TileCell> cells;
                cells.resize(size_t(w) * h);
                for (size_t i = 0; i < cells.size(); ++i) {
                    const uint8_t* q = bytes.data() + i * 4;
                    if ((q[2] & ~7u) != 0 || q[3] != 0) { return Result::BAD_CELLS; }
                    cells[i].tile = uint16_t(q[0] | (uint32_t(q[1]) << 8));
                    cells[i].flags = q[2];
                }
                layer.setTiles(cells.data(), uint32_t(cells.size()));
            }
            // 타일셋 경로: 서로 다른 것마다 번호 하나.
            uint32_t set = uint32_t(m.tileSetPaths_.size());
            for (uint32_t i = 0; i < m.tileSetPaths_.size(); ++i) {
                if (m.tileSetPaths_[i].size() == plen && std::memcmp(m.tileSetPaths_[i].data(), pp, plen) == 0) { set = i; break; }
            }
            if (set == m.tileSetPaths_.size()) { m.tileSetPaths_.pushBack(String(pp, plen)); }
            m.layerSet_.pushBack(set);
            m.layers.pushBack(static_cast<TileLayer&&>(layer));
        }
        *out = static_cast<TileMap&&>(m);
        return Result::OK;
    }

    void TileMap::dependencies(Array<AssetId>* out) const {
        for (const String& p : tileSetPaths_) { out->pushBack(AssetId{ AssetType::TILE_SET, p.clone() }); }
    }

    TileMap::Result TileMap::attachTileSets(const TileSet* const* sets, uint32_t n) {
        if (n != tileSetPaths_.size() || (n && !sets)) { return Result::TILESET; }
        for (uint32_t i = 0; i < n; ++i) { if (!sets[i]) { return Result::TILESET; } }
        for (size_t l = 0; l < layers.size(); ++l) {
            const TileSet* s = sets[layerSet_[l]];
            const TileCell* c = layers[l].cells();
            const size_t cells = size_t(layers[l].width()) * layers[l].height();
            for (size_t i = 0; i < cells; ++i) { if (c[i].tile > s->tileCount()) { return Result::BAD_CELLS; } }
            layers[l].setTileSet(s);
        }
        return Result::OK;
    }

    void TileMap::copyFrom(const TileMap& o) {
        layers.clear();
        layers.reserve(o.layers.size());
        for (const TileLayer& s : o.layers) {
            TileLayer l;
            l.resize(s.width(), s.height(), s.chunkSize());
            l.setTiles(s.cells(), s.width() * s.height());
            l.setName(s.name());
            l.setTileSet(s.tileSet());
            l.setSortPriority(s.getSortPriority());
            l.markAllDirty();
            layers.pushBack(static_cast<TileLayer&&>(l));
        }
        cell = o.cell;
        origin = o.origin;
        time = 0;
    }

    uint32_t TileMap::findLayer(StringView name) const {
        if (!name.size()) { return NONE; }
        for (size_t i = 0; i < layers.size(); ++i) {
            const StringView n = layers[i].name();
            if (n.size() == name.size() && std::memcmp(n.data(), name.data(), n.size()) == 0) { return uint32_t(i); }
        }
        return NONE;
    }
}
