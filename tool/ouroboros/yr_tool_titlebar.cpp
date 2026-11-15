#include "yr_tool_titlebar.h"

#include "../../src/core/yr_log.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_root.h"
#include "../../src/ui/yr_ui_values.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include "../../src/core/yr_string.h"

namespace yr::tool {

    // ---- TitleBar ----

    void TitleBar::onPropertiesResolved() {
        ui::Text::onPropertiesResolved();
        options_.wrap = false;
        options_.overflow = TextOverflow::NONE;
        options_.horizontalAlign = TextHorizontalAlign::LEFT;
        options_.verticalAlign = TextVerticalAlign::MIDDLE;
        options_.collectCarets = false;
        buttonWidth_ = 46;
        glyphColor_ = color_;
        hoverColor_ = 0x18000000u;
        pressColor_ = 0x30000000u;
        closeHoverColor_ = 0xFF1C2BC4u;
        closeGlyphColor_ = 0xFFFFFFFFu;
        bool found = false;
        for (const char* name : { "button-width", "glyph-color", "hover-color", "press-color", "close-hover-color", "close-glyph-color" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            float f = 0, c[4];
            bool bad = false;
            if (n == "button-width") {
                if (ui::Values::parseFloat(v, &f) && f > 0) { buttonWidth_ = f; }
                else { bad = true; }
            }
            else if (ui::Values::parseColor(v, c)) {
                uint32_t rgba = 0;
                for (int k = 0; k < 4; ++k) { rgba |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                if (n == "glyph-color") { glyphColor_ = rgba; }
                else if (n == "hover-color") { hoverColor_ = rgba; }
                else if (n == "press-color") { pressColor_ = rgba; }
                else if (n == "close-hover-color") { closeHoverColor_ = rgba; }
                else if (n == "close-glyph-color") { closeGlyphColor_ = rgba; }
            }
            else { bad = true; }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
    }

    TitleBar::Part TitleBar::partAt(vec2 pos) const {
        const ui::Rect& r = rect();
        if (!(pos.x >= r.x && pos.x < r.x + r.width && pos.y >= r.y && pos.y < r.y + r.height)) { return Part::NONE; }
        const ui::Root* root_ = root();
        const float bw = buttonWidth_ * (root_ ? root_->scale() : 1.0f);
        const float fromRight = r.x + r.width - pos.x;
        if (fromRight < bw) { return Part::CLOSE; }
        if (fromRight < 2 * bw) { return Part::MAXIMIZE; }
        if (fromRight < 3 * bw) { return Part::MINIMIZE; }
        return Part::CAPTION;
    }

    void TitleBar::setMaximized(bool maximized) {
        if (maximized_ == maximized) { return; }
        maximized_ = maximized;
        markDrawDirty();
    }

    void TitleBar::drawContent(ui::DrawList* list) const {
        ui::Text::drawContent(list);   // 제목(왼쪽). 단추 자리와 겹칠 만큼 긴 제목은 단추가 덮음
        const ui::Root* r = root();
        if (!r) { return; }
        const float s = r->scale();
        const ui::Rect& rc = rect();
        const float bw = std::round(buttonWidth_ * s);
        const float t = yr::max(1.0f, std::round(s));    // 선 굵기
        const float g = std::round(10.0f * s);            // 기호 상자
        const Part parts[3] = { Part::CLOSE, Part::MAXIMIZE, Part::MINIMIZE };
        for (int i = 0; i < 3; ++i) {
            const Part p = parts[i];
            const float bx = std::round(rc.x + rc.width) - bw * float(i + 1), by = std::round(rc.y), bh = std::round(rc.height);
            const bool close = p == Part::CLOSE;
            const bool hot = hover_ == p || pressed_ == p;
            ui::Quad q;
            if (hot) {
                q.rect = ui::Rect{ bx, by, bw, bh };
                q.color = close ? closeHoverColor_ : (pressed_ == p ? pressColor_ : hoverColor_);
                list->add(*this, q);
            }
            q.color = close && hot ? closeGlyphColor_ : glyphColor_;
            const float gx = bx + std::round((bw - g) * 0.5f), gy = by + std::round((bh - g) * 0.5f);
            if (p == Part::MINIMIZE) {
                q.rect = ui::Rect{ gx, gy + std::round(g * 0.5f), g, t };
                list->add(*this, q);
            }
            else if (p == Part::MAXIMIZE) {
                // 네모 하나(최대화) 또는 뒤 네모의 위·오른쪽 + 앞 네모(되돌리기)
                const float o = maximized_ ? std::round(2.0f * s) : 0.0f;
                const float fx = gx, fy = gy + o, fw = g - o;
                const ui::Rect front[4] = { { fx, fy, fw, t }, { fx, fy + fw - t, fw, t }, { fx, fy, t, fw }, { fx + fw - t, fy, t, fw } };
                for (const ui::Rect& e : front) {
                    q.rect = e;
                    list->add(*this, q);
                }
                if (maximized_) {
                    q.rect = ui::Rect{ gx + o, gy, fw, t };
                    list->add(*this, q);
                    q.rect = ui::Rect{ gx + g - t, gy, t, fw };
                    list->add(*this, q);
                }
            }
            else if (p == Part::CLOSE) {
                // 대각선 둘을 굵기 t 의 점으로(계단)
                const int n = int(g);
                for (int k = 0; k + int(t) <= n; ++k) {
                    q.rect = ui::Rect{ gx + float(k), gy + float(k), t, t };
                    list->add(*this, q);
                    q.rect = ui::Rect{ gx + float(n) - t - float(k), gy + float(k), t, t };
                    list->add(*this, q);
                }
            }
            else { return; }   // 단추 아닌 부분은 없음
        }
    }

    bool TitleBar::onEvent(const ui::Event& event) {
        if (event.type == ui::EventType::POINTER_LEAVE) {
            if (hover_ != Part::NONE) {
                hover_ = Part::NONE;
                markDrawDirty();
            }
            return false;
        }
        if (event.type == ui::EventType::POINTER_CANCEL) {
            if (pressed_ != Part::NONE && event.pointer == pointer_) {
                pressed_ = Part::NONE;
                markDrawDirty();
            }
            return false;
        }
        const bool button = [&] {
            const Part p = partAt(event.pos);
            return p == Part::MINIMIZE || p == Part::MAXIMIZE || p == Part::CLOSE;
        }();
        if (event.type == ui::EventType::POINTER_MOVE) {
            const Part p = partAt(event.pos);
            const Part h = (event.pointer == -1 && button) ? p : Part::NONE;
            if (h != hover_) {
                hover_ = h;
                markDrawDirty();
            }
            return false;
        }
        if (event.type == ui::EventType::POINTER_DOWN) {
            if (!button || pressed_ != Part::NONE || event.pointer != -1) { return false; }
            pressed_ = partAt(event.pos);
            pointer_ = event.pointer;
            markDrawDirty();
            return true;
        }
        if (event.type == ui::EventType::POINTER_UP) {
            if (pressed_ == Part::NONE || event.pointer != pointer_) { return false; }
            const Part p = pressed_;
            pressed_ = Part::NONE;
            markDrawDirty();
            if (partAt(event.pos) == p) {
                ui::Event ev;
                ev.type = ui::EventType::CLICK;
                ev.value = float(uint8_t(p));
                emit(ev);
            }
            return true;
        }
        return false;
    }

    // ---- WindowDrag ----

    uint8_t WindowDrag::edgeAt(int x, int y, int width, int height, int band) {
        if (x < 0 || y < 0 || x >= width || y >= height) { return NONE; }
        uint8_t e = NONE;
        if (x < band) { e |= LEFT; }
        else if (x >= width - band) { e |= RIGHT; }
        if (y < band) { e |= TOP; }
        else if (y >= height - band) { e |= BOTTOM; }
        return e;
    }

    void WindowDrag::begin(uint8_t mode, int screenX, int screenY, const Rect& window) {
        mode_ = mode;
        startX_ = screenX;
        startY_ = screenY;
        start_ = window;
    }

    WindowDrag::Rect WindowDrag::update(int screenX, int screenY) const {
        const int dx = screenX - startX_, dy = screenY - startY_;
        Rect r = start_;
        if (mode_ == MOVE) {
            r.x += dx;
            r.y += dy;
            return r;
        }
        if (mode_ & LEFT) {
            r.width = yr::max(minWidth, start_.width - dx);
            r.x = start_.x + start_.width - r.width;
        }
        else if (mode_ & RIGHT) { r.width = yr::max(minWidth, start_.width + dx); }
        if (mode_ & TOP) {
            r.height = yr::max(minHeight, start_.height - dy);
            r.y = start_.y + start_.height - r.height;
        }
        else if (mode_ & BOTTOM) { r.height = yr::max(minHeight, start_.height + dy); }
        return r;
    }
}
