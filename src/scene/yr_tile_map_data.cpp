// 타일맵의 그래픽스 없는 부분(TileSet·TileLayer·TileMap, yr_tile_map.h). GPU 없이 단위 시험(tests/unit/tilemap)이 이 파일만 엮습니다.
#include "yr_tile_map.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>

namespace yr {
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
}
