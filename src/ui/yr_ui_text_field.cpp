// 글 받는 성분 바탕(TextInput)과 한 줄 입력칸(TextField). 선언은 yr_ui_components.h.
#include "yr_ui_components.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_root.h"
#include "yr_ui_values.h"
#include "../font/yr_font.h"
#include "../core/yr_log.h"
#include "../core/yr_algorithm.h"

#include <cmath>

namespace yr::ui {

    // ---- TextField ----

    bool TextField::replaceSelection(const char32_t* chars, size_t count) {
        const uint32_t a = yr::min(caret_, anchor_), b = yr::max(caret_, anchor_);
        if (a == b && count == 0) { return false; }
        chars_.erase(chars_.begin() + a, chars_.begin() + b);
        chars_.insert(chars_.begin() + a, chars, chars + count);
        caret_ = anchor_ = a + uint32_t(count);
        return true;
    }

    void TextField::rebuild() {
        // 확정 글과 보이는 글(캐럿 자리에 조합)을 UTF-8 로. 보이는 글은 Text 의 배치가 그립니다(setShownOverride).
        value_.clear();
        String shown;
        const size_t n = chars_.size();
        for (size_t i = 0; i <= n; ++i) {
            if (i == caret_) {
                for (char32_t c : comp_) {
                    if (c < 0x80) { shown.pushBack(char(c)); }
                    else if (c < 0x800) { shown.pushBack(char(0xC0 | (c >> 6))); shown.pushBack(char(0x80 | (c & 0x3F))); }
                    else if (c < 0x10000) {
                        shown.pushBack(char(0xE0 | (c >> 12))); shown.pushBack(char(0x80 | ((c >> 6) & 0x3F))); shown.pushBack(char(0x80 | (c & 0x3F)));
                    }
                    else {
                        shown.pushBack(char(0xF0 | (c >> 18))); shown.pushBack(char(0x80 | ((c >> 12) & 0x3F)));
                        shown.pushBack(char(0x80 | ((c >> 6) & 0x3F))); shown.pushBack(char(0x80 | (c & 0x3F)));
                    }
                }
            }
            if (i == n) { break; }
            const char32_t c = chars_[i];
            const size_t at = value_.size();
            if (c < 0x80) { value_.pushBack(char(c)); }
            else if (c < 0x800) { value_.pushBack(char(0xC0 | (c >> 6))); value_.pushBack(char(0x80 | (c & 0x3F))); }
            else if (c < 0x10000) {
                value_.pushBack(char(0xE0 | (c >> 12))); value_.pushBack(char(0x80 | ((c >> 6) & 0x3F))); value_.pushBack(char(0x80 | (c & 0x3F)));
            }
            else {
                value_.pushBack(char(0xF0 | (c >> 18))); value_.pushBack(char(0x80 | ((c >> 12) & 0x3F)));
                value_.pushBack(char(0x80 | ((c >> 6) & 0x3F))); value_.pushBack(char(0x80 | (c & 0x3F)));
            }
            shown.append(StringView(value_).substr(at));
        }
        setShownOverride(shown);
        markDrawDirty();
    }

    void TextField::onPropertiesResolved() {
        bool found = false;
        const StringView raw = property("text", &found);
        if (raw != valueText_ || !followed_) {
            followed_ = true;
            valueText_.assign(raw.data(), raw.size());
            // 처음 글: "@키" 를 풀고 UTF-8 → 코드 포인트(제어 문자·틀린 바이트는 버림 — 한 줄)
            const StringView s = found ? resolveText(raw) : StringView();
            chars_.clear();
            for (size_t i = 0; i < s.size();) {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                const int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
                if (len == 0 || i + size_t(len) > s.size()) { ++i; continue; }
                char32_t u = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
                bool ok = true;
                for (int k = 1; k < len; ++k) {
                    ok = ok && (static_cast<unsigned char>(s[i + size_t(k)]) & 0xC0) == 0x80;
                    u = (u << 6) | (static_cast<unsigned char>(s[i + size_t(k)]) & 0x3F);
                }
                i += size_t(len);
                if (!ok || u < 0x20 || (u >= 0x7F && u <= 0x9F) || (u >= 0xD800 && u <= 0xDFFF) || u > 0x10FFFF) { continue; }
                chars_.pushBack(u);
            }
            caret_ = anchor_ = uint32_t(chars_.size());
            scroll_ = 0;
            rebuild();   // 보이는 글을 먼저 둬야 아래 Text 가 그것을 씀
        }
        Text::onPropertiesResolved();
        // 늘 한 줄·왼쪽·가로, 글자 경계를 모음
        options_.wrap = false;
        options_.overflow = TextOverflow::NONE;
        options_.horizontalAlign = TextHorizontalAlign::LEFT;
        options_.direction = TextDirection::HORIZONTAL;
        options_.collectCarets = true;
        hasCaretColor_ = false;
        selectionColor_ = 0x80CC6633u;
        for (const char* name : { "caret-color", "selection-color" }) {
            const StringView v = property(name, &found);
            if (!found) { continue; }
            float c[4];
            if (!Values::parseColor(v, c)) {
                LOGWITH("ui: bad value", type(), id(), name, v);
                continue;
            }
            uint32_t rgba = 0;
            for (int k = 0; k < 4; ++k) { rgba |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
            if (name[0] == 'c') {
                caretColor_ = rgba;
                hasCaretColor_ = true;
            }
            else { selectionColor_ = rgba; }
        }
    }

    bool TextField::place(float* x, float* y, float* width) const {
        const Root* r = root();
        if (!r || fontCount_ == 0) { return false; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float x0 = rc.x + pd.left * s, y0 = rc.y + pd.top * s;
        const float w = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), h = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        if (!layoutText(0, 0)) { return false; }
        // 세로 자리: text-valign 대로(배치는 내용 높이로 했으므로 여기서 상자에 맞춤)
        const float f = options_.verticalAlign == TextVerticalAlign::TOP ? 0.0f : options_.verticalAlign == TextVerticalAlign::MIDDLE ? 0.5f : 1.0f;
        *y = y0 + (h - layout_.contentHeight()) * f;
        // 밀기: 캐럿(조합 중이면 조합 안 커서)이 상자 안에 오게, 끝 뒤가 비면 당김
        const float caret = caretX(caret_ + yr::min(compCursor_, uint32_t(comp_.size())));
        const float end = caretX(uint32_t(chars_.size() + comp_.size()));
        if (caret - scroll_ > w) { scroll_ = caret - w; }
        if (caret - scroll_ < 0) { scroll_ = caret; }
        scroll_ = yr::max(0.0f, yr::min(scroll_, yr::max(0.0f, end - w)));
        if (!sdf_) { scroll_ = std::round(scroll_); }
        *x = x0;
        *width = w;
        return true;
    }

    float TextField::caretX(uint32_t i) const {
        const Array<TextCaret>& c = layout_.carets();
        if (c.empty()) { return 0.0f; }
        return c[yr::min(size_t(i), c.size() - 1)].x;   // 한 줄·제어 문자 없음 → 경계 i 가 i 번째
    }

    Rect TextField::caretRect() const {
        float x = 0, y = 0, w = 0;
        const Root* r = root();
        if (!place(&x, &y, &w)) { return Rect{ rect().x, rect().y, 1, rect().height }; }
        const float cx = caretX(caret_ + yr::min(compCursor_, uint32_t(comp_.size())));
        return Rect{ x + cx - scroll_, y + layout_.contentY(), yr::max(1.0f, std::round(r->scale())), layout_.contentHeight() };
    }

    void TextField::drawContent(DrawList* list) const {
        float x0 = 0, y0 = 0, w = 0;
        if (!place(&x0, &y0, &w)) { return; }
        const Root* r = root();
        const float s = r->scale();
        const float ox = x0 - scroll_;
        const float lineTop = y0 + layout_.contentY(), lineH = layout_.contentHeight();
        const float thin = yr::max(1.0f, std::round(s));
        const uint32_t m = uint32_t(comp_.size());
        // 선택(글 뒤). 조합은 캐럿 자리에 끼므로 캐럿 뒤 경계는 조합 길이만큼 밀림.
        if (caret_ != anchor_) {
            const uint32_t a = yr::min(caret_, anchor_), b = yr::max(caret_, anchor_);
            const uint32_t pa = a + (a > caret_ ? m : 0u), pb = b + (b > caret_ ? m : 0u);
            const float l = yr::max(x0, ox + caretX(pa)), rr = yr::min(x0 + w, ox + caretX(pb));
            if (rr > l) {
                Quad q;
                q.rect = Rect{ l, lineTop, rr - l, lineH };
                q.color = selectionColor_;
                list->add(*this, q);
            }
        }
        // 글자: Text 와 같은 배치를 밀어 놓고 내용 상자 밖은 가로로 잘라 냄(uv 도 같은 비율)
        Quad q;
        q.color = color_;
        for (const GlyphQuad& g : layout_.quads()) {
            if (g.font >= fontCount_ || !fonts_[g.font]) { continue; }
            const Font& font = *fonts_[g.font];
            const uint32_t st = layout_.strikeOf(g.font);
            if (st >= font.strikeCount() || g.page >= font.pageCount()) { continue; }
            const FontStrike& strike = font.strike(st);
            q.kind = strike.mode == FontStrikeMode::BITMAP ? ItemKind::BITMAP_GLYPH : ItemKind::SDF_GLYPH;
            float gx = ox + g.x, gw = g.width, u0 = g.u0, u1 = g.u1;
            if (gx < x0 && gw > 0) {
                const float cut = yr::min(gw, x0 - gx);
                u0 += (u1 - u0) * (cut / gw);
                gw -= cut;
                gx = x0;
            }
            if (gx + gw > x0 + w && gw > 0) {
                const float cut = yr::min(gw, gx + gw - (x0 + w));
                u1 -= (u1 - u0) * (cut / gw);
                gw -= cut;
            }
            if (!(gw > 0)) { continue; }
            q.rect = Rect{ gx, y0 + g.y, gw, g.height };
            q.u0 = u0; q.v0 = g.v0; q.u1 = u1; q.v1 = g.v1;
            q.sdfEdge = strike.sdfOnEdge;
            q.rotated = false;
            q.insetU = 0.5f / float(yr::max(1u, font.pageWidth(g.page)));
            q.insetV = 0.5f / float(yr::max(1u, font.pageHeight(g.page)));
            q.texture = &font.page(g.page);
            list->add(*this, q);
        }
        // 조합 밑줄(기준선 아래 한 줄)
        if (m) {
            const float l = yr::max(x0, ox + caretX(caret_)), rr = yr::min(x0 + w, ox + caretX(caret_ + m));
            if (rr > l) {
                Quad u;
                const float base = y0 + layout_.carets()[0].y;
                u.rect = Rect{ l, base + thin, rr - l, thin };
                u.color = color_;
                list->add(*this, u);
            }
        }
        // 캐럿(포커스 중, 상자 안일 때 — 끝에 닿으면 상자 안쪽으로 붙임)
        if (r->focus() == this) {
            const float cx = ox + caretX(caret_ + yr::min(compCursor_, m));
            if (cx >= x0 - 0.5f && cx <= x0 + w + 0.5f) {
                Quad c;
                c.rect = Rect{ yr::max(x0, yr::min(cx, x0 + w - thin)), lineTop, thin, lineH };
                c.color = hasCaretColor_ ? caretColor_ : color_;
                list->add(*this, c);
            }
        }
    }

    void TextField::pasteText(StringView s) { change(s, false); }

    void TextField::change(StringView s, bool all) {
        Array<char32_t> in;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            const int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
            if (len == 0 || i + size_t(len) > s.size()) { ++i; continue; }
            char32_t u = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
            bool ok = true;
            for (int k = 1; k < len; ++k) {
                ok = ok && (static_cast<unsigned char>(s[i + size_t(k)]) & 0xC0) == 0x80;
                u = (u << 6) | (static_cast<unsigned char>(s[i + size_t(k)]) & 0x3F);
            }
            i += size_t(len);
            if (!ok || (u >= 0xD800 && u <= 0xDFFF) || u > 0x10FFFF || (u >= 0x7F && u <= 0x9F)) { continue; }
            if (u < 0x20) {
                if (u == '\t' || u == '\n') { u = ' '; }   // 한 줄: 줄바꿈·탭은 공백, 그 밖의 제어 문자(\r 등)는 버림
                else { continue; }
            }
            in.pushBack(u);
        }
        if (!enabled() || !comp_.empty()) { return; }
        if (all) {
            if (in.size() == chars_.size() && yr::equal(in.begin(), in.end(), chars_.begin())) { return; }
            anchor_ = 0;
            caret_ = uint32_t(chars_.size());
        }
        if (!replaceSelection(in.data(), in.size())) { return; }
        rebuild();
        Event ev;
        ev.type = EventType::CHANGE;
        emit(ev);
    }

    CursorShape TextInput::cursorAt(vec2) const { return CursorShape::IBEAM; }

    void TextField::textContext(const char32_t** chars, size_t* count, uint32_t* anchor, uint32_t* caret) const {
        *chars = chars_.data();
        *count = chars_.size();
        *anchor = anchor_;
        *caret = caret_;
    }

    bool TextField::onEvent(const Event& event) {
        const bool mine = event.target == this;
        switch (event.type) {
            case EventType::FOCUS:
                markDrawDirty();
                return false;
            case EventType::BLUR: {
                pressing_ = false;
                shift_ = ctrl_ = false;
                if (!comp_.empty()) {
                    // 보이던 조합을 확정으로(플랫폼의 조합은 ui::Input 이 cancelComposition 으로 버림)
                    Array<char32_t> c;
                    c.swap(comp_);
                    compCursor_ = 0;
                    replaceSelection(c.data(), c.size());
                    rebuild();
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
                markDrawDirty();
                return false;
            }
            case EventType::TEXT: {
                if (!mine || !enabled()) { return false; }
                comp_.clear();   // 확정이 오면 그 조합은 끝(다음 조합은 COMPOSE 로 다시)
                compCursor_ = 0;
                replaceSelection(&event.codepoint, 1);
                rebuild();
                Event ev;
                ev.type = EventType::CHANGE;
                emit(ev);
                return true;
            }
            case EventType::COMPOSE: {
                if (!mine || !enabled()) { return false; }
                bool changed = false;
                if (event.length && caret_ != anchor_) { changed = replaceSelection(nullptr, 0); }   // 조합이 선택을 바꿈
                comp_.assign(event.text, size_t(event.length));
                compCursor_ = event.cursor;
                rebuild();
                if (changed) {
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
                return true;
            }
            case EventType::KEY: {
                const Key k = event.key;
                if (k == Key::LEFT_SHIFT || k == Key::RIGHT_SHIFT) {
                    shift_ = event.down;
                    return false;
                }
                if (k == Key::LEFT_CONTROL || k == Key::RIGHT_CONTROL || k == Key::LEFT_SUPER || k == Key::RIGHT_SUPER) {
                    ctrl_ = event.down;
                    return false;
                }
                if (!mine || !event.down || !enabled()) { return false; }
                const uint32_t n = uint32_t(chars_.size());
                const uint32_t lo = yr::min(caret_, anchor_), hi = yr::max(caret_, anchor_);
                bool moved = false, edited = false;
                if (k == Key::LEFT || k == Key::RIGHT || k == Key::HOME || k == Key::END) {
                    uint32_t c = caret_;
                    if (k == Key::HOME) { c = 0; }
                    else if (k == Key::END) { c = n; }
                    else if (!shift_ && lo != hi) { c = k == Key::LEFT ? lo : hi; }   // 선택이 있으면 그 끝으로
                    else if (k == Key::LEFT) { c = c > 0 ? c - 1 : 0; }
                    else { c = c < n ? c + 1 : n; }
                    caret_ = c;
                    if (!shift_) { anchor_ = c; }
                    moved = true;
                }
                else if (k == Key::BACKSPACE || k == Key::DEL) {
                    if (lo == hi) {
                        if (k == Key::BACKSPACE && caret_ > 0) { anchor_ = caret_ - 1; }
                        else if (k == Key::DEL && caret_ < n) { anchor_ = caret_ + 1; }
                    }
                    edited = replaceSelection(nullptr, 0);
                }
                else if (k == Key::ENTER || k == Key::NUMPAD_ENTER) {
                    if (!event.repeat) {
                        Event ev;
                        ev.type = EventType::SUBMIT;
                        emit(ev);
                    }
                    return true;
                }
                else if (ctrl_ && k == Key::A) {
                    anchor_ = 0;
                    caret_ = n;
                    moved = true;
                }
                else if (ctrl_ && (k == Key::C || k == Key::X)) {
                    if (lo != hi) {
                        String out;
                        for (uint32_t i = lo; i < hi; ++i) {
                            const char32_t c = chars_[i];
                            if (c < 0x80) { out.pushBack(char(c)); }
                            else if (c < 0x800) { out.pushBack(char(0xC0 | (c >> 6))); out.pushBack(char(0x80 | (c & 0x3F))); }
                            else if (c < 0x10000) {
                                out.pushBack(char(0xE0 | (c >> 12))); out.pushBack(char(0x80 | ((c >> 6) & 0x3F))); out.pushBack(char(0x80 | (c & 0x3F)));
                            }
                            else {
                                out.pushBack(char(0xF0 | (c >> 18))); out.pushBack(char(0x80 | ((c >> 12) & 0x3F)));
                                out.pushBack(char(0x80 | ((c >> 6) & 0x3F))); out.pushBack(char(0x80 | (c & 0x3F)));
                            }
                        }
                        clipboardOut_.swap(out);
                        hasClipboardOut_ = true;
                        if (k == Key::X) { edited = replaceSelection(nullptr, 0); }
                    }
                }
                else if (ctrl_ && k == Key::V) { pasteWanted_ = true; }
                else { return false; }
                if (edited) {
                    rebuild();
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
                else if (moved) { markDrawDirty(); }
                return true;
            }
            case EventType::POINTER_DOWN:
            case EventType::POINTER_MOVE:
            case EventType::POINTER_UP: {
                if (!mine) { return false; }
                if (event.type == EventType::POINTER_DOWN) {
                    if (!enabled() || pressing_) { return true; }
                    pressing_ = true;
                    pointer_ = event.pointer;
                }
                else if (!pressing_ || event.pointer != pointer_) { return event.type != EventType::POINTER_MOVE; }
                if (event.type == EventType::POINTER_UP) { pressing_ = false; }
                if (!comp_.empty()) { return true; }   // 조합 중에는 캐럿을 옮기지 않음(플랫폼 조합과 어긋나지 않게)
                // 누른 자리에 가장 가까운 글자 경계
                float x0 = 0, y0 = 0, w = 0;
                if (!place(&x0, &y0, &w)) { return true; }
                const float lx = event.local.x - x0 + scroll_;
                const uint32_t n = uint32_t(chars_.size());
                uint32_t best = 0;
                float bestD = -1;
                for (uint32_t i = 0; i <= n; ++i) {
                    const float d = std::fabs(caretX(i) - lx);
                    if (bestD < 0 || d < bestD) {
                        bestD = d;
                        best = i;
                    }
                }
                caret_ = best;
                if (event.type == EventType::POINTER_DOWN && !shift_) { anchor_ = best; }
                markDrawDirty();
                return true;
            }
            case EventType::POINTER_CANCEL:
                if (pressing_ && event.pointer == pointer_) { pressing_ = false; }
                return false;
            default:
                return false;
        }
    }
}
