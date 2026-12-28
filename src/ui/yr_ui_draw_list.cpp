#include "yr_ui_draw_list.h"
#include "yr_ui_root.h"
#include "../font/yr_font.h"
#include "../font/yr_text_layout.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>

namespace yr::ui {

    namespace {
        /// 목록 판 번호(tick 전용). 0 은 "올린 적 없음"이라 1 부터.
        uint64_t nextVersion = 0;
    }

    DrawList::DrawList() : version_(++nextVersion) {}
    DrawList::~DrawList() = default;

    void DrawList::clear() {
        instances_.clear();
        runs_.clear();
        version_ = ++nextVersion;
    }

    void DrawList::add(const Element& e, const Quad& q) {
        if (!e.root_ || e.drawSerial_ != e.root_->drawSerial_) { return; }   // 마지막 변환 셈에서 빠진 성분(숨김·클립 밖 등)
        const Rect& r = q.rect;
        const float values[16] = { r.x, r.y, r.width, r.height, q.u0, q.v0, q.u1, q.v1, q.sdfEdge, q.insetU, q.insetV,
                                   q.cornerRadius[0], q.cornerRadius[1], q.cornerRadius[2], q.cornerRadius[3], q.strokeWidth };
        for (float v : values) {
            if (!std::isfinite(v)) { return; }
        }
        if (!(r.width > 0) || !(r.height > 0)) { return; }

        // 화면 평행사변형: 원점 + x 축 + y 축. 귀퉁이 (0,0) 이 uv (u0, v0) 입니다: 보통은 왼쪽 위·너비·높이, 돌린 글자는
        // 오른쪽 위(uv (u0, v0))에서 x 축이 아래(높이), y 축이 왼쪽(−너비).
        const Affine& w = e.world_;
        const float px = q.rotated ? r.x + r.width : r.x;
        const float ex[2] = { q.rotated ? 0.0f : r.width, q.rotated ? r.height : 0.0f };
        const float ey[2] = { q.rotated ? -r.width : 0.0f, q.rotated ? 0.0f : r.height };
        const vec2 o = w.apply(px, r.y);
        const float ax = w.a * ex[0] + w.c * ex[1], ay = w.b * ex[0] + w.d * ex[1];
        const float bx = w.a * ey[0] + w.c * ey[1], by = w.b * ey[0] + w.d * ey[1];
        float clip[6] = { 0.5f, 0.5f, 0, 0, 0, 0 };   // 클립 없음: 늘 가운데(기울기 0 → 덮임 1)
        if (e.hasClipState_) {
            // 컬링: 화면 경계 상자가 클립의 경계 상자와 겹치지 않으면 넣지 않음.
            const float xs[4] = { o.x, o.x + ax, o.x + bx, o.x + ax + bx };
            const float ys[4] = { o.y, o.y + ay, o.y + by, o.y + ay + by };
            const float x0 = yr::min(yr::min(xs[0], xs[1]), yr::min(xs[2], xs[3])), x1 = yr::max(yr::max(xs[0], xs[1]), yr::max(xs[2], xs[3]));
            const float y0 = yr::min(yr::min(ys[0], ys[1]), yr::min(ys[2], ys[3])), y1 = yr::max(yr::max(ys[0], ys[1]), yr::max(ys[2], ys[3]));
            const Rect& c = e.cull_;
            if (x1 <= c.x || x0 >= c.x + c.width || y1 <= c.y || y0 >= c.y + c.height) { return; }
            const Affine& m = e.clipMap_;
            const vec2 co = m.apply(px, r.y);
            clip[0] = co.x; clip[1] = co.y;
            clip[2] = m.a * ex[0] + m.c * ex[1]; clip[3] = m.b * ex[0] + m.d * ex[1];
            clip[4] = m.a * ey[0] + m.c * ey[1]; clip[5] = m.b * ey[0] + m.d * ey[1];
        }

        // 인스턴스: pos0 (원점, x 축) · pos1 (y 축, 클립 원점) · 클립 축 둘 · uv · 매개변수(종류, SDF 경계, 묶기 inset u·v) · 색.
        // 둥근 사각형은 uv 자리에 반경 넷, 매개변수에 (종류, 테두리 두께, 반너비, 반높이).
        float kind;
        if (q.kind == ItemKind::COLOR) { kind = q.pma ? -1.0f : 0.0f; }
        else if (q.kind == ItemKind::BITMAP_GLYPH) { kind = 1.0f; }
        else if (q.kind == ItemKind::SDF_GLYPH) { kind = 2.0f; }
        else if (q.kind == ItemKind::ROUND_RECT) { kind = 3.0f; }
        else {
            YR_DEBUG_ALERT("DrawList::add: 모르는 항목 종류", static_cast<uint32_t>(q.kind));
            return;
        }
        float f[20] = { o.x, o.y, ax, ay, bx, by, clip[0], clip[1], clip[2], clip[3], clip[4], clip[5],
                              q.u0, q.v0, q.u1, q.v1, kind, q.sdfEdge, q.insetU, q.insetV };
        if (q.kind == ItemKind::ROUND_RECT) {
            for (int k = 0; k < 4; ++k) { f[12 + k] = yr::max(q.cornerRadius[k], 0.0f); }
            f[17] = yr::max(q.strokeWidth, 0.0f);
            f[18] = r.width * 0.5f;
            f[19] = r.height * 0.5f;
        }
        const float alpha = std::round(float(q.color >> 24) * e.drawOpacity_);
        const uint8_t rgba[4] = { uint8_t(q.color), uint8_t(q.color >> 8), uint8_t(q.color >> 16), uint8_t(yr::clamp(alpha, 0.0f, 255.0f)) };
        const size_t at = instances_.size();
        instances_.resize(at + INSTANCE_STRIDE);
        std::memcpy(instances_.data() + at, f, sizeof(f));
        std::memcpy(instances_.data() + at + sizeof(f), rgba, 4);

        // 줄: 앞 줄과 텍스처·블렌드가 같으면 잇고, 아니면 새로.
        const uint32_t index = uint32_t(at / INSTANCE_STRIDE);
        detail::GfxObject* const t = q.texture ? q.texture->get() : nullptr;
        const bool pma = q.pma && q.kind == ItemKind::COLOR;
        if (!runs_.empty() && runs_.back().texture.get() == t && runs_.back().pma == pma) { ++runs_.back().count; }
        else { runs_.pushBack(Run{ q.texture ? *q.texture : Texture(), index, 1, pma }); }
        version_ = ++nextVersion;
    }

    void DrawList::addScreen(const Quad& q) {
        const Rect& r = q.rect;
        const float values[16] = { r.x, r.y, r.width, r.height, q.u0, q.v0, q.u1, q.v1, q.sdfEdge, q.insetU, q.insetV,
                                   q.cornerRadius[0], q.cornerRadius[1], q.cornerRadius[2], q.cornerRadius[3], q.strokeWidth };
        for (float v : values) {
            if (!std::isfinite(v)) { return; }
        }
        if (!(r.width > 0) || !(r.height > 0)) { return; }
        // add 와 같은 인스턴스 꼴(단위 변환, 클립 없음, 투명도 1): 돌린 글자는 오른쪽 위에서 x 축이 아래, y 축이 왼쪽.
        const float px = q.rotated ? r.x + r.width : r.x;
        const float ax = q.rotated ? 0.0f : r.width, ay = q.rotated ? r.height : 0.0f;
        const float bx = q.rotated ? -r.width : 0.0f, by = q.rotated ? 0.0f : r.height;
        float kind;
        if (q.kind == ItemKind::COLOR) { kind = q.pma ? -1.0f : 0.0f; }
        else if (q.kind == ItemKind::BITMAP_GLYPH) { kind = 1.0f; }
        else if (q.kind == ItemKind::SDF_GLYPH) { kind = 2.0f; }
        else if (q.kind == ItemKind::ROUND_RECT) { kind = 3.0f; }
        else {
            YR_DEBUG_ALERT("DrawList::addScreen: 모르는 항목 종류", static_cast<uint32_t>(q.kind));
            return;
        }
        float f[20] = { px, r.y, ax, ay, bx, by, 0.5f, 0.5f, 0, 0, 0, 0,
                              q.u0, q.v0, q.u1, q.v1, kind, q.sdfEdge, q.insetU, q.insetV };
        if (q.kind == ItemKind::ROUND_RECT) {
            for (int k = 0; k < 4; ++k) { f[12 + k] = yr::max(q.cornerRadius[k], 0.0f); }
            f[17] = yr::max(q.strokeWidth, 0.0f);
            f[18] = r.width * 0.5f;
            f[19] = r.height * 0.5f;
        }
        const uint8_t rgba[4] = { uint8_t(q.color), uint8_t(q.color >> 8), uint8_t(q.color >> 16), uint8_t(q.color >> 24) };
        const size_t at = instances_.size();
        instances_.resize(at + INSTANCE_STRIDE);
        std::memcpy(instances_.data() + at, f, sizeof(f));
        std::memcpy(instances_.data() + at + sizeof(f), rgba, 4);
        const uint32_t index = uint32_t(at / INSTANCE_STRIDE);
        detail::GfxObject* const t = q.texture ? q.texture->get() : nullptr;
        const bool pma = q.pma && q.kind == ItemKind::COLOR;
        if (!runs_.empty() && runs_.back().texture.get() == t && runs_.back().pma == pma) { ++runs_.back().count; }
        else { runs_.pushBack(Run{ q.texture ? *q.texture : Texture(), index, 1, pma }); }
        version_ = ++nextVersion;
    }

    void DrawList::addRegion(const Element& e, const Rect& rect, const Atlas& atlas, const Atlas::Region& g, float sliceScale, uint32_t color) {
        if (!atlas.texture() || !g.width || !g.height) { return; }
        Quad q;
        q.color = color;
        q.texture = atlas.texture();
        q.pma = atlas.pma();
        q.insetU = (g.u1 - g.u0) / float(g.width) * 0.5f;
        q.insetV = (g.v1 - g.v0) / float(g.height) * 0.5f;
        if (!(g.sliceLeft | g.sliceTop | g.sliceRight | g.sliceBottom)) {
            q.rect = rect;
            q.u0 = g.u0; q.v0 = g.v0; q.u1 = g.u1; q.v1 = g.v1;
            add(e, q);
            return;
        }
        // 9-slice: 화면 여백(텍셀 × sliceScale)이 사각형보다 크면 그 축을 같은 비율로 줄임.
        float l = float(g.sliceLeft) * sliceScale, rr = float(g.sliceRight) * sliceScale;
        float t = float(g.sliceTop) * sliceScale, b = float(g.sliceBottom) * sliceScale;
        if (l + rr > rect.width && l + rr > 0) { const float k = rect.width / (l + rr); l *= k; rr *= k; }
        if (t + b > rect.height && t + b > 0) { const float k = rect.height / (t + b); t *= k; b *= k; }
        const float du = (g.u1 - g.u0) / float(g.width), dv = (g.v1 - g.v0) / float(g.height);
        const float xs[4] = { rect.x, rect.x + l, rect.x + rect.width - rr, rect.x + rect.width };
        const float ys[4] = { rect.y, rect.y + t, rect.y + rect.height - b, rect.y + rect.height };
        const float us[4] = { g.u0, g.u0 + float(g.sliceLeft) * du, g.u1 - float(g.sliceRight) * du, g.u1 };
        const float vs[4] = { g.v0, g.v0 + float(g.sliceTop) * dv, g.v1 - float(g.sliceBottom) * dv, g.v1 };
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                q.rect = Rect{ xs[col], ys[row], xs[col + 1] - xs[col], ys[row + 1] - ys[row] };
                q.u0 = us[col]; q.u1 = us[col + 1];
                q.v0 = vs[row]; q.v1 = vs[row + 1];
                add(e, q);   // 크기 0 인 조각은 add 가 뺌
            }
        }
    }

    void DrawList::addGlyphs(const Element& e, const TextLayout& layout, const Font* const* fonts, uint32_t fontCount, float x, float y, uint32_t color) {
        Quad q;
        q.color = color;
        for (const GlyphQuad& g : layout.quads()) {
            if (g.font >= fontCount || !fonts[g.font]) { continue; }
            const Font& font = *fonts[g.font];
            const uint32_t s = layout.strikeOf(g.font);
            if (s >= font.strikeCount() || g.page >= font.pageCount()) { continue; }
            const FontStrike& strike = font.strike(s);
            if (strike.mode == FontStrikeMode::BITMAP) { q.kind = ItemKind::BITMAP_GLYPH; }
            else if (strike.mode == FontStrikeMode::SDF) { q.kind = ItemKind::SDF_GLYPH; }
            else {
                YR_DEBUG_ALERT("DrawList::addGlyphs: 모르는 굽기 모드", static_cast<uint32_t>(strike.mode));
                continue;
            }
            q.rect = Rect{ x + g.x, y + g.y, g.width, g.height };
            q.u0 = g.u0; q.v0 = g.v0; q.u1 = g.u1; q.v1 = g.v1;
            q.sdfEdge = strike.sdfOnEdge;
            q.rotated = g.rotated;
            q.insetU = 0.5f / float(yr::max(1u, font.pageWidth(g.page)));
            q.insetV = 0.5f / float(yr::max(1u, font.pageHeight(g.page)));
            q.texture = &font.page(g.page);
            add(e, q);
        }
    }

    void DrawList::addGlyph(const Element& e, const Font& font, uint32_t strike, uint32_t glyph, float penX, float penY, float size, uint32_t color,
                            const Rect* cut) {
        if (strike >= font.strikeCount() || glyph >= font.glyphCount()) { return; }
        const FontStrike& st = font.strike(strike);
        const FontGlyphRect& r = font.glyphRect(strike, glyph);
        if (r.page == FONT_NO_PAGE || r.page >= font.pageCount()) { return; }
        Quad q;
        q.color = color;
        float s = 1.0f;
        if (st.mode == FontStrikeMode::BITMAP) {
            q.kind = ItemKind::BITMAP_GLYPH;
            penX = std::round(penX);
            penY = std::round(penY);
        }
        else if (st.mode == FontStrikeMode::SDF) {
            q.kind = ItemKind::SDF_GLYPH;
            s = size / st.emPixels;
        }
        else {
            YR_DEBUG_ALERT("DrawList::addGlyph: 모르는 굽기 모드", static_cast<uint32_t>(st.mode));
            return;
        }
        const float pw = float(yr::max(1u, font.pageWidth(r.page))), ph = float(yr::max(1u, font.pageHeight(r.page)));
        q.rect = Rect{ penX + float(r.offsetX) * s, penY + float(r.offsetY) * s, float(r.width) * s, float(r.height) * s };
        q.u0 = float(r.x) / pw;
        q.v0 = float(r.y) / ph;
        q.u1 = float(r.x + r.width) / pw;
        q.v1 = float(r.y + r.height) / ph;
        if (cut) {
            // 네 변을 차례로 자름(잘린 몫만큼 uv 도)
            const float gw = q.rect.width, gh = q.rect.height;
            if (!(gw > 0) || !(gh > 0)) { return; }
            const float l = yr::max(q.rect.x, cut->x), t = yr::max(q.rect.y, cut->y);
            const float rr = yr::min(q.rect.x + gw, cut->x + cut->width), b = yr::min(q.rect.y + gh, cut->y + cut->height);
            if (!(rr > l) || !(b > t)) { return; }
            const float du = q.u1 - q.u0, dv = q.v1 - q.v0;
            const float u0 = q.u0 + du * ((l - q.rect.x) / gw), u1 = q.u0 + du * ((rr - q.rect.x) / gw);
            const float v0 = q.v0 + dv * ((t - q.rect.y) / gh), v1 = q.v0 + dv * ((b - q.rect.y) / gh);
            q.u0 = u0; q.u1 = u1; q.v0 = v0; q.v1 = v1;
            q.rect = Rect{ l, t, rr - l, b - t };
        }
        q.sdfEdge = st.sdfOnEdge;
        q.insetU = 0.5f / pw;
        q.insetV = 0.5f / ph;
        q.texture = &font.page(r.page);
        add(e, q);
    }
}
