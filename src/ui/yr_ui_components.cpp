#include "yr_ui_components.h"
#include "yr_ui_document.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_root.h"
#include "yr_ui_values.h"
#include "../font/yr_font.h"
#include "../font/yr_string_table.h"
#include "../core/yr_log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace yr::ui {

    // ---- Text ----

    void Text::setText(std::string_view text) { setProperty("text", text); }

    void Text::setShownOverride(std::string_view text) {
        override_.assign(text.data(), text.size());
        hasOverride_ = true;
        shown_ = override_;
        cached_ = false;
        markLayoutDirty();
    }

    std::string_view Text::resolveText(std::string_view text) const {
        const Document* doc = root() ? root()->document() : nullptr;
        if (doc && doc->strings()) { return doc->strings()->resolve(text); }
        if (text.size() >= 2 && text[0] == '@' && text[1] == '@') { return text.substr(1); }
        return text;
    }

    void Text::onPropertiesResolved() {
        cached_ = false;
        bool found = false;
        std::string_view raw = property("text", &found);
        if (!found) { raw = text(); }
        shown_ = hasOverride_ ? std::string_view(override_) : resolveText(raw);

        const Document* doc = root() ? root()->document() : nullptr;
        fontCount_ = 0;
        const std::string_view fontList = property("font", &found);
        size_t pos = 0;
        for (std::string_view w = Values::nextWord(fontList, &pos); !w.empty(); w = Values::nextWord(fontList, &pos)) {
            const Font* f = doc ? doc->font(w) : nullptr;
            if (!f) { LOGWITH("ui: font not bound", type(), id(), w); continue; }
            if (fontCount_ == MAX_FONTS) { LOGWITH("ui: too many fonts", type(), id(), w); break; }
            fonts_[fontCount_++] = f;
        }

        // 하나씩 풀고, 틀린 값은 알리고 기본값.
        TextLayoutOptions o;
        fontSize_ = 16;
        sdf_ = true;
        color_ = 0xFFFFFFFFu;
        float minSize = 0;
        for (const char* name : { "font-size", "font-mode", "text-color", "text-align", "text-valign", "wrap", "overflow", "min-font-size",
                                  "line-spacing", "letter-spacing", "writing" }) {
            const std::string_view n = name;
            const std::string_view v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "font-size") {
                if (Values::parseFloat(v, &f) && f > 0) { fontSize_ = f; }
                else { bad = true; }
            }
            else if (n == "font-mode") {
                if (v == "sdf") { sdf_ = true; }
                else if (v == "bitmap") { sdf_ = false; }
                else { bad = true; }
            }
            else if (n == "text-color") {
                float c[4];
                if (Values::parseColor(v, c)) {
                    color_ = 0;
                    for (int k = 0; k < 4; ++k) { color_ |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                }
                else { bad = true; }
            }
            else if (n == "text-align") {
                if (v == "left") { o.horizontalAlign = TextHorizontalAlign::LEFT; }
                else if (v == "center") { o.horizontalAlign = TextHorizontalAlign::CENTER; }
                else if (v == "right") { o.horizontalAlign = TextHorizontalAlign::RIGHT; }
                else { bad = true; }
            }
            else if (n == "text-valign") {
                if (v == "top") { o.verticalAlign = TextVerticalAlign::TOP; }
                else if (v == "center") { o.verticalAlign = TextVerticalAlign::MIDDLE; }
                else if (v == "bottom") { o.verticalAlign = TextVerticalAlign::BOTTOM; }
                else { bad = true; }
            }
            else if (n == "wrap") {
                if (v == "true") { o.wrap = true; }
                else if (v == "false") { o.wrap = false; }
                else { bad = true; }
            }
            else if (n == "overflow") {
                if (v == "none") { o.overflow = TextOverflow::NONE; }
                else if (v == "clip") { o.overflow = TextOverflow::CLIP; }
                else if (v == "ellipsis") { o.overflow = TextOverflow::ELLIPSIS; }
                else if (v == "shrink") { o.overflow = TextOverflow::SHRINK; }
                else { bad = true; }
            }
            else if (n == "min-font-size") {
                if (Values::parseFloat(v, &f) && f > 0) { minSize = f; }
                else { bad = true; }
            }
            else if (n == "line-spacing") {
                if (Values::parseFloat(v, &f) && f > 0) { o.lineSpacing = f; }
                else { bad = true; }
            }
            else if (n == "letter-spacing") {
                if (Values::parseFloat(v, &f)) { o.letterSpacing = f; }
                else { bad = true; }
            }
            else if (n == "writing") {
                if (v == "horizontal") { o.direction = TextDirection::HORIZONTAL; }
                else if (v == "vertical") { o.direction = TextDirection::VERTICAL; }
                else { bad = true; }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        o.minSize = minSize;   // UI 단위(배치 때 배율을 곱함)
        options_ = o;
    }

    bool Text::layoutText(float boxWidth, float boxHeight) const {
        const Root* r = root();
        if (!r || fontCount_ == 0) { return false; }
        const float px = fontSize_ * r->scale();
        if (cached_ && boxWidth == cachedWidth_ && boxHeight == cachedHeight_ && px == cachedSize_) { return cachedOk_; }
        TextLayoutOptions o = options_;
        o.fonts = fonts_;
        o.fontCount = fontCount_;
        o.width = boxWidth;
        o.height = boxHeight;
        if (sdf_) {
            o.mode = FontStrikeMode::SDF;
            o.size = px;
        }
        else {
            // 그리는 크기에 가장 가까운, 첫 글꼴의 구운 비트맵 크기(같으면 큰 쪽). 없으면 그 크기 그대로(배치가 알리고 거절).
            o.mode = FontStrikeMode::BITMAP;
            o.size = px;
            float best = -1;
            for (uint32_t i = 0; i < fonts_[0]->strikeCount(); ++i) {
                const FontStrike& st = fonts_[0]->strike(i);
                if (st.mode != FontStrikeMode::BITMAP) { continue; }
                const float d = std::fabs(st.emPixels - px);
                if (best < 0 || d < best || (d == best && st.emPixels > o.size)) {
                    best = d;
                    o.size = st.emPixels;
                }
            }
        }
        if (o.overflow == TextOverflow::SHRINK) {
            o.minSize = options_.minSize * r->scale();
            if (!(o.minSize > 0) || o.minSize > o.size) { o.minSize = o.size; }
        }
        else { o.minSize = 0; }
        cachedOk_ = layout_.layout(shown_.data(), shown_.size(), o) == TextLayout::Result::OK;
        cached_ = true;
        cachedWidth_ = boxWidth;
        cachedHeight_ = boxHeight;
        cachedSize_ = px;
        return cachedOk_;
    }

    void Text::measureContent(float availWidth, float availHeight, float* width, float* height) {
        *width = 0;
        *height = 0;
        const Root* r = root();
        if (!r || fontCount_ == 0) { return; }
        const float s = r->scale();
        const bool vertical = options_.direction == TextDirection::VERTICAL;
        // 줄 길이 제한은 줄을 바꿀 때만(줄 방향 축).
        const float boxW = !vertical && options_.wrap && std::isfinite(availWidth) ? availWidth * s : 0.0f;
        const float boxH = vertical && options_.wrap && std::isfinite(availHeight) ? availHeight * s : 0.0f;
        if (!layoutText(boxW, boxH)) { return; }
        // 픽셀을 올림해 놓기의 반올림이 상자를 내용보다 작게 만들지 않게(그러면 그릴 때 줄이 다르게 바뀜).
        *width = std::ceil(layout_.contentWidth()) / s;
        *height = std::ceil(layout_.contentHeight()) / s;
    }

    void Text::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r || fontCount_ == 0 || shown_.empty()) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        float x = rc.x + pd.left * s, y = rc.y + pd.top * s;
        const float w = std::max(0.0f, rc.width - (pd.left + pd.right) * s), h = std::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        if (!layoutText(w, h)) { return; }
        if (!sdf_) {
            x = std::round(x);
            y = std::round(y);
        }
        list->addGlyphs(*this, layout_, fonts_, fontCount_, x, y, color_);
    }

    // ---- Image ----

    void Image::measureContent(float, float, float* width, float* height) {
        const Atlas::Region* r = imageRegion();
        *width = r ? float(r->width) : 0.0f;
        *height = r ? float(r->height) : 0.0f;
    }

    // ---- Button ----

    bool Button::owns(const Event& event) const {
        for (const Element* e = event.target; e; e = e->parent()) {
            if (e == this) { return true; }
            if (e->layered()) { return false; }   // 층으로 올린 하위(드롭다운 목록 등)는 제 것이 아님
        }
        return false;
    }

    void Button::click() {
        Event ev;
        ev.type = EventType::CLICK;
        emit(ev);
    }

    bool Button::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_ENTER) {
            if (enabled()) { addClass("hover"); }
            return false;
        }
        if (event.type == EventType::POINTER_LEAVE) {
            removeClass("hover");
            return false;
        }
        if (event.type == EventType::POINTER_CANCEL) {
            if (pressing_ && event.pointer == pointer_) {
                pressing_ = false;
                removeClass("pressed");
            }
            return false;
        }
        if (event.type == EventType::NAVIGATE) {
            if (event.target == this && event.navigation == Navigation::CONFIRM && enabled()) {
                click();
                return true;
            }
            return false;
        }
        if (!owns(event)) { return false; }
        if (event.type == EventType::POINTER_DOWN) {
            if (!enabled() || pressing_) { return false; }
            pressing_ = true;
            pointer_ = event.pointer;
            addClass("pressed");
            return false;
        }
        if (event.type == EventType::POINTER_MOVE || event.type == EventType::POINTER_UP) {
            if (!pressing_ || event.pointer != pointer_) { return false; }
            vec2 l;
            const Rect& r = rect();
            const bool inside = toLocal(event.pos, &l) && l.x >= r.x && l.x < r.x + r.width && l.y >= r.y && l.y < r.y + r.height;
            if (event.type == EventType::POINTER_MOVE) {
                if (inside) { addClass("pressed"); }
                else { removeClass("pressed"); }
                return false;
            }
            pressing_ = false;
            removeClass("pressed");
            if (inside && enabled()) { click(); }
            return false;
        }
        return false;
    }

    // ---- Check ----

    void Check::onPropertiesResolved() {
        Button::onPropertiesResolved();
        bool found = false;
        const std::string_view v = property("checked", &found);
        if (v != checkedText_) {
            checkedText_.assign(v.data(), v.size());
            if (v == "true") { checked_ = true; }
            else if (v == "false" || !found) { checked_ = false; }
            else { LOGWITH("ui: bad value", type(), id(), "checked", v); }
        }
        hasMarkColor_ = false;
        const std::string_view mc = property("mark-color", &found);
        if (found) {
            float c[4];
            if (Values::parseColor(mc, c)) {
                markColor_ = 0;
                for (int k = 0; k < 4; ++k) { markColor_ |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                hasMarkColor_ = true;
            }
            else { LOGWITH("ui: bad value", type(), id(), "mark-color", mc); }
        }
        markAtlas_ = nullptr;
        markRegion_ = nullptr;
        const std::string_view mi = property("mark-image", &found);
        if (found) {
            const size_t hash = mi.find('#');
            const Document* doc = root() ? root()->document() : nullptr;
            markAtlas_ = hash == std::string_view::npos || !doc ? nullptr : doc->atlas(mi.substr(0, hash));
            markRegion_ = markAtlas_ ? markAtlas_->region(mi.substr(hash + 1)) : nullptr;
            if (!markRegion_) {
                markAtlas_ = nullptr;
                LOGWITH("ui: bad value", type(), id(), "mark-image", mi);
            }
        }
        // 클래스를 값에 맞춤(바뀌면 이 갈래를 다시 풀고, 그때는 맞으므로 멈춤).
        if (checked_ != hasClass("checked")) {
            if (checked_) { addClass("checked"); }
            else { removeClass("checked"); }
        }
    }

    void Check::setChecked(bool checked) {
        if (checked == checked_) { return; }
        checked_ = checked;
        if (checked_) { addClass("checked"); }
        else { removeClass("checked"); }
        markDrawDirty();
    }

    void Check::click() {
        setChecked(!checked_);
        Event ev;
        ev.type = EventType::CHANGE;
        ev.value = checked_ ? 1.0f : 0.0f;
        emit(ev);
    }

    void Check::drawContent(DrawList* list) const {
        if (checked_ && root()) {
            const float s = root()->scale();
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const Rect box{ rc.x + pd.left * s, rc.y + pd.top * s, std::max(0.0f, rc.width - (pd.left + pd.right) * s),
                            std::max(0.0f, rc.height - (pd.top + pd.bottom) * s) };
            if (hasMarkColor_) {
                Quad q;
                q.rect = box;
                q.color = markColor_;
                list->add(*this, q);
            }
            if (markRegion_) { list->addRegion(*this, box, *markAtlas_, *markRegion_, s, 0xFFFFFFFFu); }
        }
        Button::drawContent(list);
    }

    // ---- Slider ----

    void Slider::onPropertiesResolved() {
        bool found = false;
        min_ = 0;
        max_ = 1;
        step_ = 0;
        thumbWidth_ = -1;
        hasFillColor_ = hasThumbColor_ = false;
        fillAtlas_ = thumbAtlas_ = nullptr;
        fillRegion_ = thumbRegion_ = nullptr;
        const Document* doc = root() ? root()->document() : nullptr;
        for (const char* name : { "min", "max", "step", "thumb-width", "fill-color", "thumb-color", "fill-image", "thumb-image" }) {
            const std::string_view n = name;
            const std::string_view v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "min" || n == "max") {
                if (Values::parseFloat(v, &f)) { (n == "min" ? min_ : max_) = f; }
                else { bad = true; }
            }
            else if (n == "step" || n == "thumb-width") {
                if (Values::parseFloat(v, &f) && f >= 0) { (n == "step" ? step_ : thumbWidth_) = f; }
                else { bad = true; }
            }
            else if (n == "fill-color" || n == "thumb-color") {
                float c[4];
                if (Values::parseColor(v, c)) {
                    uint32_t packed = 0;
                    for (int k = 0; k < 4; ++k) { packed |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                    if (n == "fill-color") {
                        fillColor_ = packed;
                        hasFillColor_ = true;
                    }
                    else {
                        thumbColor_ = packed;
                        hasThumbColor_ = true;
                    }
                }
                else { bad = true; }
            }
            else {
                const size_t hash = v.find('#');
                const Atlas* a = hash == std::string_view::npos || !doc ? nullptr : doc->atlas(v.substr(0, hash));
                const Atlas::Region* reg = a ? a->region(v.substr(hash + 1)) : nullptr;
                if (!reg) { bad = true; }
                else if (n == "fill-image") {
                    fillAtlas_ = a;
                    fillRegion_ = reg;
                }
                else {
                    thumbAtlas_ = a;
                    thumbRegion_ = reg;
                }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        const std::string_view v = property("value", &found);
        if (v != valueText_) {
            valueText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { value_ = min_; }
            else if (Values::parseFloat(v, &f)) { value_ = f; }
            else { LOGWITH("ui: bad value", type(), id(), "value", v); }
        }
        setValue(value_);
    }

    void Slider::setValue(float value) {
        float v = value;
        if (!(max_ > min_)) { v = min_; }
        else {
            if (step_ > 0) { v = min_ + std::round((v - min_) / step_) * step_; }
            v = std::min(std::max(v, min_), max_);
        }
        if (!std::isfinite(v)) { v = min_; }
        if (v == value_) { return; }
        value_ = v;
        markDrawDirty();
    }

    void Slider::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float bx = rc.x + pd.left * s, by = rc.y + pd.top * s;
        const float bw = std::max(0.0f, rc.width - (pd.left + pd.right) * s), bh = std::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        const float thumbW = thumbWidth_ < 0 ? bh : thumbWidth_ * s;
        const float travel = std::max(0.0f, bw - thumbW);
        const float t = max_ > min_ ? (value_ - min_) / (max_ - min_) : 0.0f;
        const float tx = bx + t * travel;
        const Rect fill{ bx, by, tx + thumbW * 0.5f - bx, bh };
        const Rect thumb{ tx, by, thumbW, bh };
        if (hasFillColor_) {
            Quad q;
            q.rect = fill;
            q.color = fillColor_;
            list->add(*this, q);
        }
        if (fillRegion_) { list->addRegion(*this, fill, *fillAtlas_, *fillRegion_, s, 0xFFFFFFFFu); }
        if (hasThumbColor_) {
            Quad q;
            q.rect = thumb;
            q.color = thumbColor_;
            list->add(*this, q);
        }
        if (thumbRegion_) { list->addRegion(*this, thumb, *thumbAtlas_, *thumbRegion_, s, 0xFFFFFFFFu); }
    }

    bool Slider::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_ENTER) {
            if (enabled()) { addClass("hover"); }
            return false;
        }
        if (event.type == EventType::POINTER_LEAVE) {
            removeClass("hover");
            return false;
        }
        if (event.type == EventType::POINTER_CANCEL) {
            if (dragging_ && event.pointer == pointer_) {
                dragging_ = false;
                removeClass("pressed");
            }
            return false;
        }
        if (!enabled()) { return false; }
        const float old = value_;
        if (event.type == EventType::NAVIGATE) {
            if (event.target != this || (event.navigation != Navigation::LEFT && event.navigation != Navigation::RIGHT)) { return false; }
            const float step = step_ > 0 ? step_ : (max_ - min_) * 0.1f;
            setValue(value_ + (event.navigation == Navigation::RIGHT ? step : -step));
        }
        else if (event.type == EventType::POINTER_DOWN || event.type == EventType::POINTER_MOVE || event.type == EventType::POINTER_UP) {
            if (event.type == EventType::POINTER_DOWN) {
                if (event.target != this) { return false; }
                dragging_ = true;
                pointer_ = event.pointer;
                addClass("pressed");
            }
            if (!dragging_ || event.pointer != pointer_) { return false; }
            if (event.type == EventType::POINTER_UP) {
                dragging_ = false;
                removeClass("pressed");
                return true;
            }
            const Root* r = root();
            vec2 l;
            if (r && toLocal(event.pos, &l)) {
                const float s = r->scale();
                const Rect& rc = rect();
                const Edges& pd = layout().padding;
                const float bx = rc.x + pd.left * s;
                const float bw = std::max(0.0f, rc.width - (pd.left + pd.right) * s), bh = std::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
                const float thumbW = thumbWidth_ < 0 ? bh : thumbWidth_ * s;
                const float travel = bw - thumbW;
                const float t = travel > 0 ? std::min(std::max((l.x - bx - thumbW * 0.5f) / travel, 0.0f), 1.0f) : 0.0f;
                setValue(min_ + t * (max_ - min_));
            }
        }
        else { return false; }
        if (value_ != old) {
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = value_;
            emit(ev);
        }
        return true;
    }

    // ---- Progress ----

    void Progress::onPropertiesResolved() {
        bool found = false;
        min_ = 0;
        max_ = 1;
        hasFillColor_ = false;
        fillAtlas_ = nullptr;
        fillRegion_ = nullptr;
        const Document* doc = root() ? root()->document() : nullptr;
        for (const char* name : { "min", "max", "fill-color", "fill-image" }) {
            const std::string_view n = name;
            const std::string_view v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "min" || n == "max") {
                if (Values::parseFloat(v, &f)) { (n == "min" ? min_ : max_) = f; }
                else { bad = true; }
            }
            else if (n == "fill-color") {
                float c[4];
                if (Values::parseColor(v, c)) {
                    fillColor_ = 0;
                    for (int k = 0; k < 4; ++k) { fillColor_ |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                    hasFillColor_ = true;
                }
                else { bad = true; }
            }
            else {
                const size_t hash = v.find('#');
                fillAtlas_ = hash == std::string_view::npos || !doc ? nullptr : doc->atlas(v.substr(0, hash));
                fillRegion_ = fillAtlas_ ? fillAtlas_->region(v.substr(hash + 1)) : nullptr;
                if (!fillRegion_) {
                    fillAtlas_ = nullptr;
                    bad = true;
                }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        const std::string_view v = property("value", &found);
        if (v != valueText_) {
            valueText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { value_ = min_; }
            else if (Values::parseFloat(v, &f)) { value_ = f; }
            else { LOGWITH("ui: bad value", type(), id(), "value", v); }
        }
        setValue(value_);
    }

    void Progress::setValue(float value) {
        float v = max_ > min_ ? std::min(std::max(value, min_), max_) : min_;
        if (!std::isfinite(v)) { v = min_; }
        if (v == value_) { return; }
        value_ = v;
        markDrawDirty();
    }

    void Progress::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float bw = std::max(0.0f, rc.width - (pd.left + pd.right) * s), bh = std::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        const float t = max_ > min_ ? (value_ - min_) / (max_ - min_) : 0.0f;
        const Rect fill{ rc.x + pd.left * s, rc.y + pd.top * s, bw * t, bh };
        if (hasFillColor_) {
            Quad q;
            q.rect = fill;
            q.color = fillColor_;
            list->add(*this, q);
        }
        if (fillRegion_) { list->addRegion(*this, fill, *fillAtlas_, *fillRegion_, s, 0xFFFFFFFFu); }
    }

    // ---- ScrollList ----

    void ScrollList::onPropertiesResolved() {
        resolvedLayout().mode = LayoutMode::COLUMN;
        setResolvedClip(true);
        setCullChildren(true);
        bool found = false;
        wheelStep_ = 40;
        dragThreshold_ = 8;
        for (const char* name : { "wheel-step", "drag-threshold" }) {
            const std::string_view n = name;
            const std::string_view v = property(n, &found);
            if (!found) { continue; }
            float f = 0;
            if (Values::parseFloat(v, &f) && f >= 0) { (n == "wheel-step" ? wheelStep_ : dragThreshold_) = f; }
            else { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        const std::string_view v = property("scroll-y", &found);
        if (v != scrollText_) {
            scrollText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { scroll_ = 0; }
            else if (Values::parseFloat(v, &f) && f >= 0) { scroll_ = f; }   // 자르기는 놓인 뒤(setScroll·조작)
            else { LOGWITH("ui: bad value", type(), id(), "scroll-y", v); }
            setChildOffset(vec2{ 0, -scroll_ });
        }
    }

    float ScrollList::maxScroll() const {
        const Root* r = root();
        if (!r) { return 0; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float top = rc.y + pd.top * s;
        const float view = rc.height - (pd.top + pd.bottom) * s;
        float bottom = top;
        for (size_t i = 0; i < childCount(); ++i) {
            const Element* c = child(i);
            if (!c->layout().visible || c->layered()) { continue; }
            bottom = std::max(bottom, c->rect().y + c->rect().height + c->layout().margin.bottom * s);
        }
        return s > 0 ? std::max(0.0f, (bottom - top - view) / s) : 0.0f;
    }

    void ScrollList::setScroll(float y) {
        const float v = std::isfinite(y) ? std::min(std::max(y, 0.0f), maxScroll()) : 0.0f;
        if (v == scroll_) { return; }
        scroll_ = v;
        setChildOffset(vec2{ 0, -scroll_ });
    }

    bool ScrollList::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_CANCEL) {
            // 스스로 빼앗을 때 올라오는 것은 무시(그 아래 행이 받은 것)
            if (event.pointer == pointer_ && !stealing_) { tracking_ = dragging_ = false; }
            return false;
        }
        if (!enabled()) { return false; }
        Root* r = root();
        const float old = scroll_;
        bool eaten = false;
        if (event.type == EventType::WHEEL) {
            setScroll(scroll_ - event.delta.y * wheelStep_);
            eaten = scroll_ != old;   // 끝이면 바깥 스크롤이 받게
        }
        else if (event.type == EventType::POINTER_DOWN) {
            tracking_ = true;
            dragging_ = false;
            pointer_ = event.pointer;
            startY_ = event.pos.y;
            startScroll_ = scroll_;
            return false;   // 행(버튼)의 누름은 그대로
        }
        else if (event.type == EventType::POINTER_MOVE) {
            if (!tracking_ || event.pointer != pointer_ || !r) { return false; }
            const float s = r->scale();
            const float dy = event.pos.y - startY_;
            if (!dragging_ && std::fabs(dy) > dragThreshold_ * s) {
                dragging_ = true;
                stealing_ = true;
                r->capturePointer(pointer_, this);
                stealing_ = false;
            }
            if (!dragging_) { return false; }
            setScroll(startScroll_ - dy / s);
            eaten = true;
        }
        else if (event.type == EventType::POINTER_UP) {
            if (!tracking_ || event.pointer != pointer_) { return false; }
            const bool was = dragging_;
            tracking_ = dragging_ = false;
            return was;
        }
        else if (event.type == EventType::NAVIGATE && (event.navigation == Navigation::UP || event.navigation == Navigation::DOWN)) {
            // 포커스가 안의 행에 있으면 다음 행의 포커스 후보로(행 순서).
            Element* row = event.target;
            while (row && row->parent() != this) { row = row->parent(); }
            if (!row || !r) { return false; }
            size_t index = 0;
            while (child(index) != row) { ++index; }
            const int dir = event.navigation == Navigation::DOWN ? 1 : -1;
            Element* found = nullptr;
            Element* foundRow = nullptr;
            std::vector<Element*> stack;
            for (ptrdiff_t j = ptrdiff_t(index) + dir; !found && j >= 0 && j < ptrdiff_t(childCount()); j += dir) {
                stack.assign(1, child(size_t(j)));
                while (!found && !stack.empty()) {
                    Element* e = stack.back();
                    stack.pop_back();
                    if (!e->layout().visible || e->layered()) { continue; }
                    if (e->focusable() && e->enabled()) {
                        found = e;
                        foundRow = child(size_t(j));
                    }
                    for (size_t k = e->childCount(); k-- > 0;) { stack.push_back(e->child(k)); }
                }
            }
            if (!found) { return false; }
            const float s = r->scale();
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const float view = (rc.height - (pd.top + pd.bottom) * s) / s;
            const float rowTop = (foundRow->rect().y - (rc.y + pd.top * s)) / s;
            const float rowBottom = rowTop + foundRow->rect().height / s;
            if (rowTop < scroll_) { setScroll(rowTop); }
            else if (rowBottom > scroll_ + view) { setScroll(rowBottom - view); }
            r->setFocus(found);
            eaten = true;
        }
        else { return false; }
        if (scroll_ != old) {
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = scroll_;
            emit(ev);
        }
        return eaten;
    }

    // ---- Dropdown ----

    void Dropdown::onPropertiesResolved() {
        Button::onPropertiesResolved();
        if (!codeOptions_) {
            options_.clear();
            for (size_t i = 0; i < childCount(); ++i) {
                const Element* c = child(i);
                if (c->type() != "option") { continue; }
                // 요소 글만 봄(자식의 속성은 아직 풀리지 않았을 수 있음 — 부모가 먼저 풀림)
                const std::string_view t = resolveText(c->text());
                options_.emplace_back(t.data(), t.size());
            }
        }
        bool found = false;
        const std::string_view v = property("selected", &found);
        if (v != selectedText_) {
            selectedText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { selected_ = 0; }
            else if (Values::parseFloat(v, &f) && f >= 0 && f == std::floor(f)) { selected_ = uint32_t(f); }
            else { LOGWITH("ui: bad value", type(), id(), "selected", v); }
        }
        if (selected_ >= options_.size()) { selected_ = 0; }
        setShownOverride(options_.empty() ? std::string_view() : std::string_view(options_[selected_]));
    }

    void Dropdown::setSelected(uint32_t index) {
        if (index >= options_.size() || index == selected_) { return; }
        close();
        selected_ = index;
        setShownOverride(options_[selected_]);
    }

    void Dropdown::setOptions(const std::vector<std::string>& options) {
        close();
        options_ = options;
        codeOptions_ = true;
        if (selected_ >= options_.size()) { selected_ = 0; }
        setShownOverride(options_.empty() ? std::string_view() : std::string_view(options_[selected_]));
    }

    void Dropdown::click() {
        if (list_) { close(); }
        else { open(); }
    }

    void Dropdown::open() {
        Root* r = root();
        if (list_ || !r || options_.empty()) { return; }
        const float s = r->scale();
        const Edges& pd = layout().padding;
        // 목록은 이 성분의 내용 상자 바로 아래(층이라 이 성분의 크기에 들지 않음).
        const float below = s > 0 ? rect().height / s - pd.top - pd.bottom : 0.0f;
        char margin[64];
        std::snprintf(margin, sizeof(margin), "%g 0 0 0", double(below));
        Element* l = addChild("panel");
        if (!l) { return; }
        l->addClass("dropdown-list");
        l->setProperty("layout", "column");
        l->setProperty("width", "fill");
        l->setProperty("margin", margin);
        std::string label;
        for (size_t i = 0; i < options_.size(); ++i) {
            Element* it = l->addChild("button");
            it->addClass("dropdown-item");
            if (i == selected_) { it->addClass("selected"); }
            it->setProperty("focusable", "true");
            // 이미 풀린 글이라 "@" 로 시작하면 "@@" 로 막음
            label.assign(options_[i].size() && options_[i][0] == '@' ? "@" : "");
            label += options_[i];
            it->setProperty("text", label);
        }
        list_ = l;
        r->pushLayer(l, true);
        addClass("open");
        r->setFocus(l->child(selected_));
    }

    void Dropdown::close() {
        Root* r = root();
        if (!list_ || !r) { return; }
        Element* l = list_;
        list_ = nullptr;
        r->popLayer(l);
        removeChild(l);
        removeClass("open");
        r->setFocus(this);
    }

    bool Dropdown::onEvent(const Event& event) {
        if (list_) {
            if (event.type == EventType::CLICK && event.target && event.target->parent() == list_) {
                uint32_t index = 0;
                while (list_->child(index) != event.target) { ++index; }
                close();
                if (index != selected_) {
                    selected_ = index;
                    setShownOverride(options_[selected_]);
                    Event ev;
                    ev.type = EventType::CHANGE;
                    ev.value = float(index);
                    emit(ev);
                }
                return true;
            }
            if (event.type == EventType::OUTSIDE_PRESS && event.target == list_) {
                close();
                return true;
            }
            if (event.type == EventType::NAVIGATE && event.navigation == Navigation::CANCEL) {
                close();
                return true;
            }
        }
        return Button::onEvent(event);
    }

    // ---- Option ----

    void Option::onPropertiesResolved() { resolvedLayout().visible = false; }
}

namespace yr::ui {

    // ---- TextField ----

    bool TextField::replaceSelection(const char32_t* chars, size_t count) {
        const uint32_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
        if (a == b && count == 0) { return false; }
        chars_.erase(chars_.begin() + a, chars_.begin() + b);
        chars_.insert(chars_.begin() + a, chars, chars + count);
        caret_ = anchor_ = a + uint32_t(count);
        return true;
    }

    void TextField::rebuild() {
        // 확정 글과 보이는 글(캐럿 자리에 조합)을 UTF-8 로. 보이는 글은 Text 의 배치가 그립니다(setShownOverride).
        value_.clear();
        std::string shown;
        const size_t n = chars_.size();
        for (size_t i = 0; i <= n; ++i) {
            if (i == caret_) {
                for (char32_t c : comp_) {
                    if (c < 0x80) { shown.push_back(char(c)); }
                    else if (c < 0x800) { shown.push_back(char(0xC0 | (c >> 6))); shown.push_back(char(0x80 | (c & 0x3F))); }
                    else if (c < 0x10000) {
                        shown.push_back(char(0xE0 | (c >> 12))); shown.push_back(char(0x80 | ((c >> 6) & 0x3F))); shown.push_back(char(0x80 | (c & 0x3F)));
                    }
                    else {
                        shown.push_back(char(0xF0 | (c >> 18))); shown.push_back(char(0x80 | ((c >> 12) & 0x3F)));
                        shown.push_back(char(0x80 | ((c >> 6) & 0x3F))); shown.push_back(char(0x80 | (c & 0x3F)));
                    }
                }
            }
            if (i == n) { break; }
            const char32_t c = chars_[i];
            const size_t at = value_.size();
            if (c < 0x80) { value_.push_back(char(c)); }
            else if (c < 0x800) { value_.push_back(char(0xC0 | (c >> 6))); value_.push_back(char(0x80 | (c & 0x3F))); }
            else if (c < 0x10000) {
                value_.push_back(char(0xE0 | (c >> 12))); value_.push_back(char(0x80 | ((c >> 6) & 0x3F))); value_.push_back(char(0x80 | (c & 0x3F)));
            }
            else {
                value_.push_back(char(0xF0 | (c >> 18))); value_.push_back(char(0x80 | ((c >> 12) & 0x3F)));
                value_.push_back(char(0x80 | ((c >> 6) & 0x3F))); value_.push_back(char(0x80 | (c & 0x3F)));
            }
            shown.append(value_, at, std::string::npos);
        }
        setShownOverride(shown);
        markDrawDirty();
    }

    void TextField::onPropertiesResolved() {
        bool found = false;
        const std::string_view raw = property("text", &found);
        if (raw != valueText_ || !followed_) {
            followed_ = true;
            valueText_.assign(raw.data(), raw.size());
            // 처음 글: "@키" 를 풀고 UTF-8 → 코드 포인트(제어 문자·틀린 바이트는 버림 — 한 줄)
            const std::string_view s = found ? resolveText(raw) : std::string_view();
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
                chars_.push_back(u);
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
            const std::string_view v = property(name, &found);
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
        const float w = std::max(0.0f, rc.width - (pd.left + pd.right) * s), h = std::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        if (!layoutText(0, 0)) { return false; }
        // 세로 자리: text-valign 대로(배치는 내용 높이로 했으므로 여기서 상자에 맞춤)
        const float f = options_.verticalAlign == TextVerticalAlign::TOP ? 0.0f : options_.verticalAlign == TextVerticalAlign::MIDDLE ? 0.5f : 1.0f;
        *y = y0 + (h - layout_.contentHeight()) * f;
        // 밀기: 캐럿(조합 중이면 조합 안 커서)이 상자 안에 오게, 끝 뒤가 비면 당김
        const float caret = caretX(caret_ + std::min(compCursor_, uint32_t(comp_.size())));
        const float end = caretX(uint32_t(chars_.size() + comp_.size()));
        if (caret - scroll_ > w) { scroll_ = caret - w; }
        if (caret - scroll_ < 0) { scroll_ = caret; }
        scroll_ = std::max(0.0f, std::min(scroll_, std::max(0.0f, end - w)));
        if (!sdf_) { scroll_ = std::round(scroll_); }
        *x = x0;
        *width = w;
        return true;
    }

    float TextField::caretX(uint32_t i) const {
        const std::vector<TextCaret>& c = layout_.carets();
        if (c.empty()) { return 0.0f; }
        return c[std::min(size_t(i), c.size() - 1)].x;   // 한 줄·제어 문자 없음 → 경계 i 가 i 번째
    }

    Rect TextField::caretRect() const {
        float x = 0, y = 0, w = 0;
        const Root* r = root();
        if (!place(&x, &y, &w)) { return Rect{ rect().x, rect().y, 1, rect().height }; }
        const float cx = caretX(caret_ + std::min(compCursor_, uint32_t(comp_.size())));
        return Rect{ x + cx - scroll_, y + layout_.contentY(), std::max(1.0f, std::round(r->scale())), layout_.contentHeight() };
    }

    void TextField::drawContent(DrawList* list) const {
        float x0 = 0, y0 = 0, w = 0;
        if (!place(&x0, &y0, &w)) { return; }
        const Root* r = root();
        const float s = r->scale();
        const float ox = x0 - scroll_;
        const float lineTop = y0 + layout_.contentY(), lineH = layout_.contentHeight();
        const float thin = std::max(1.0f, std::round(s));
        const uint32_t m = uint32_t(comp_.size());
        // 선택(글 뒤). 조합은 캐럿 자리에 끼므로 캐럿 뒤 경계는 조합 길이만큼 밀림.
        if (caret_ != anchor_) {
            const uint32_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
            const uint32_t pa = a + (a > caret_ ? m : 0u), pb = b + (b > caret_ ? m : 0u);
            const float l = std::max(x0, ox + caretX(pa)), rr = std::min(x0 + w, ox + caretX(pb));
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
                const float cut = std::min(gw, x0 - gx);
                u0 += (u1 - u0) * (cut / gw);
                gw -= cut;
                gx = x0;
            }
            if (gx + gw > x0 + w && gw > 0) {
                const float cut = std::min(gw, gx + gw - (x0 + w));
                u1 -= (u1 - u0) * (cut / gw);
                gw -= cut;
            }
            if (!(gw > 0)) { continue; }
            q.rect = Rect{ gx, y0 + g.y, gw, g.height };
            q.u0 = u0; q.v0 = g.v0; q.u1 = u1; q.v1 = g.v1;
            q.sdfEdge = strike.sdfOnEdge;
            q.rotated = false;
            q.insetU = 0.5f / float(std::max(1u, font.pageWidth(g.page)));
            q.insetV = 0.5f / float(std::max(1u, font.pageHeight(g.page)));
            q.texture = &font.page(g.page);
            list->add(*this, q);
        }
        // 조합 밑줄(기준선 아래 한 줄)
        if (m) {
            const float l = std::max(x0, ox + caretX(caret_)), rr = std::min(x0 + w, ox + caretX(caret_ + m));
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
            const float cx = ox + caretX(caret_ + std::min(compCursor_, m));
            if (cx >= x0 - 0.5f && cx <= x0 + w + 0.5f) {
                Quad c;
                c.rect = Rect{ std::max(x0, std::min(cx, x0 + w - thin)), lineTop, thin, lineH };
                c.color = hasCaretColor_ ? caretColor_ : color_;
                list->add(*this, c);
            }
        }
    }

    void TextField::pasteText(std::string_view s) {
        std::vector<char32_t> in;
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
            in.push_back(u);
        }
        if (!enabled() || !comp_.empty() || !replaceSelection(in.data(), in.size())) { return; }
        rebuild();
        Event ev;
        ev.type = EventType::CHANGE;
        emit(ev);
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
                    std::vector<char32_t> c;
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
                comp_.assign(event.text, event.text + event.length);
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
                const uint32_t lo = std::min(caret_, anchor_), hi = std::max(caret_, anchor_);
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
                        std::string out;
                        for (uint32_t i = lo; i < hi; ++i) {
                            const char32_t c = chars_[i];
                            if (c < 0x80) { out.push_back(char(c)); }
                            else if (c < 0x800) { out.push_back(char(0xC0 | (c >> 6))); out.push_back(char(0x80 | (c & 0x3F))); }
                            else if (c < 0x10000) {
                                out.push_back(char(0xE0 | (c >> 12))); out.push_back(char(0x80 | ((c >> 6) & 0x3F))); out.push_back(char(0x80 | (c & 0x3F)));
                            }
                            else {
                                out.push_back(char(0xF0 | (c >> 18))); out.push_back(char(0x80 | ((c >> 12) & 0x3F)));
                                out.push_back(char(0x80 | ((c >> 6) & 0x3F))); out.push_back(char(0x80 | (c & 0x3F)));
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
