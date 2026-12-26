#include "yr_ui_components.h"
#include "yr_ui_document.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_root.h"
#include "yr_ui_values.h"
#include "../font/yr_font.h"
#include "../font/yr_string_table.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace yr::ui {

    // ---- Text ----

    void Text::setText(StringView text) { setProperty("text", text); }

    void Text::setShownOverride(StringView text) {
        override_.assign(text.data(), text.size());
        hasOverride_ = true;
        shown_ = override_;
        cached_ = false;
        markLayoutDirty();
    }

    StringView Text::resolveText(StringView text) const {
        const Document* doc = root() ? root()->document() : nullptr;
        if (doc && doc->strings()) { return doc->strings()->resolve(text); }
        if (text.size() >= 2 && text[0] == '@' && text[1] == '@') { return text.substr(1); }
        return text;
    }

    void Text::onPropertiesResolved() {
        cached_ = false;
        bool found = false;
        StringView raw = property("text", &found);
        if (!found) { raw = text(); }
        shown_ = hasOverride_ ? StringView(override_) : resolveText(raw);

        const Document* doc = root() ? root()->document() : nullptr;
        fontCount_ = 0;
        const StringView fontList = property("font", &found);
        size_t pos = 0;
        for (StringView w = Values::nextWord(fontList, &pos); !w.empty(); w = Values::nextWord(fontList, &pos)) {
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
            const StringView n = name;
            const StringView v = property(n, &found);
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
        const float w = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), h = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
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
        const StringView v = property("checked", &found);
        if (v != checkedText_) {
            checkedText_.assign(v.data(), v.size());
            if (v == "true") { checked_ = true; }
            else if (v == "false" || !found) { checked_ = false; }
            else { LOGWITH("ui: bad value", type(), id(), "checked", v); }
        }
        hasMarkColor_ = false;
        const StringView mc = property("mark-color", &found);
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
        const StringView mi = property("mark-image", &found);
        if (found) {
            const size_t hash = mi.find('#');
            const Document* doc = root() ? root()->document() : nullptr;
            markAtlas_ = hash == String::NPOS || !doc ? nullptr : doc->atlas(mi.substr(0, hash));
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

    void Check::click() { change(!checked_); }

    void Check::change(bool checked) {
        if (checked == checked_) { return; }
        setChecked(checked);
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
            const Rect box{ rc.x + pd.left * s, rc.y + pd.top * s, yr::max(0.0f, rc.width - (pd.left + pd.right) * s),
                            yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s) };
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

    // ---- ValueFormat ----

    void ValueFormat::read(const Element& e) {
        *this = ValueFormat();
        bool found = false;
        for (const char* name : { "precision", "scientific-above", "prefix", "suffix", "percent" }) {
            const StringView n = name;
            const StringView v = e.property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "precision") {
                bad = !Values::parseFloat(v, &f) || f < 0 || f > 9 || f != std::floor(f);
                if (!bad) {
                    precision = int(f);
                    hasPrecision = true;
                }
            }
            else if (n == "scientific-above") {
                bad = !Values::parseFloat(v, &f) || !(f >= 0);
                if (!bad) { scientificAbove = f; }
            }
            else if (n == "prefix") { prefix.assign(v.data(), v.size()); }
            else if (n == "suffix") { suffix.assign(v.data(), v.size()); }
            else if (n == "percent") {
                if (v == "true") { percent = true; }
                else if (v == "false") { percent = false; }
                else { bad = true; }
            }
            if (bad) { LOGWITH("ui: bad value", e.type(), e.id(), n, v); }
        }
    }

    void ValueFormat::writeNumber(float v, String* out) const {
        char buf[64];
        // |값| > scientific-above 는 지수 표기(number 와 같은 규칙)
        if (scientificAbove == 0 || std::fabs(v) > scientificAbove) { std::snprintf(buf, sizeof(buf), "%.*e", precision, double(v)); }
        else { std::snprintf(buf, sizeof(buf), "%.*f", precision, double(v)); }
        out->assign(StringView(buf));
    }

    void ValueFormat::write(float v, float min, float max, String* out) const {
        String number;
        if (percent) {
            writeNumber(max > min ? (v - min) / (max - min) * 100.0f : 0.0f, &number);
            number.pushBack('%');
        }
        else { writeNumber(v, &number); }
        out->assign(prefix.view());
        out->append(number.view());
        out->append(suffix.view());
    }

    // ---- Slider ----

    void Slider::onPropertiesResolved() {
        Text::onPropertiesResolved();
        bool found = false;
        min_ = 0;
        max_ = 1;
        step_ = 0;
        thumbWidth_ = -1;
        hasFillColor_ = hasThumbColor_ = false;
        hasFillRadius_ = false;
        for (float& r : fillRadius_) { r = 0; }
        for (float& r : thumbRadius_) { r = 0; }
        fillAtlas_ = thumbAtlas_ = nullptr;
        fillRegion_ = thumbRegion_ = nullptr;
        place_ = ValuePlace::END;
        show_ = ValueShow::ALWAYS;
        valueWidth_ = 48;
        valueEdit_ = true;
        const Document* doc = root() ? root()->document() : nullptr;
        for (const char* name : { "min", "max", "step", "thumb-width", "fill-color", "thumb-color", "fill-image", "thumb-image", "fill-radius", "thumb-radius", "value-place", "value-show",
                                  "value-width", "value-edit" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "min" || n == "max") {
                if (Values::parseFloat(v, &f)) { (n == "min" ? min_ : max_) = f; }
                else { bad = true; }
            }
            else if (n == "step" || n == "thumb-width" || n == "value-width") {
                if (Values::parseFloat(v, &f) && f >= 0) { (n == "step" ? step_ : n == "thumb-width" ? thumbWidth_ : valueWidth_) = f; }
                else { bad = true; }
            }
            else if (n == "value-place") {
                if (v == "thumb") { place_ = ValuePlace::THUMB; }
                else if (v == "inside") { place_ = ValuePlace::INSIDE; }
                else if (v == "end") { place_ = ValuePlace::END; }
                else { bad = true; }
            }
            else if (n == "value-show") {
                if (v == "always") { show_ = ValueShow::ALWAYS; }
                else if (v == "active") { show_ = ValueShow::ACTIVE; }
                else if (v == "never") { show_ = ValueShow::NEVER; }
                else { bad = true; }
            }
            else if (n == "value-edit") {
                if (v == "true" || v == "false") { valueEdit_ = v == "true"; }
                else { bad = true; }
            }
            else if (n == "fill-radius" || n == "thumb-radius") {
                float four[4];
                const int count = Values::parseFloats(v, four, 4);
                bad = count != 1 && count != 4;
                for (int k = 0; k < count && !bad; ++k) { bad = four[k] < 0; }
                for (int k = 0; k < 4 && !bad; ++k) { (n == "fill-radius" ? fillRadius_ : thumbRadius_)[k] = four[count == 1 ? 0 : k]; }
                if (n == "fill-radius" && !bad) { hasFillRadius_ = true; }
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
                const Atlas* a = hash == String::NPOS || !doc ? nullptr : doc->atlas(v.substr(0, hash));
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
        // end 칸에 아무것도 나올 수 없으면(값 글을 그릴 글꼴이 없음 — 입력칸도 같은 글꼴, 또는 글도 입력도 끔) 칸을 두지 않고
        // 막대가 다 씁니다(E15 — 글꼴 없는 게이지가 오른쪽 48 을 비워 100% 손잡이가 끝에 닿지 않음). 크기·배치·그리기·누르기가 모두 이 값을 씀.
        if (place_ == ValuePlace::END && (fontCount_ == 0 || (show_ == ValueShow::NEVER && !valueEdit_))) { valueWidth_ = 0; }
        format_.read(*this);
        // precision 이 없고 step 이 정수면 정수로(spec-28 축 2).
        if (!format_.hasPrecision && step_ > 0 && step_ == std::floor(step_)) { format_.precision = 0; }
        // 값 글은 한 줄, 세로 가운데, thumb·inside 는 가로 가운데(end 는 text-align 그대로).
        options_.wrap = false;
        options_.verticalAlign = TextVerticalAlign::MIDDLE;
        if (place_ != ValuePlace::END) { options_.horizontalAlign = TextHorizontalAlign::CENTER; }
        const StringView v = property("value", &found);
        if (v != valueText_) {
            valueText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { value_ = min_; }
            else if (Values::parseFloat(v, &f)) { value_ = f; }
            else { LOGWITH("ui: bad value", type(), id(), "value", v); }
        }
        setValue(value_);
        reformat();
    }

    void Slider::reformat() {
        format_.write(value_, min_, max_, &formatted_);
        setShownOverride(formatted_);
    }

    void Slider::setValue(float value) {
        float v = value;
        if (!(max_ > min_)) { v = min_; }
        else {
            if (step_ > 0) { v = min_ + std::round((v - min_) / step_) * step_; }
            v = yr::min(yr::max(v, min_), max_);
        }
        if (!std::isfinite(v)) { v = min_; }
        if (v == value_) { return; }
        value_ = v;
        reformat();
        markDrawDirty();
    }

    void Slider::measureContent(float availWidth, float availHeight, float* width, float* height) {
        Text::measureContent(availWidth, availHeight, width, height);
        *width = place_ == ValuePlace::END ? valueWidth_ : 0.0f;
    }

    bool Slider::arrangeChildren(const Rect& content) {
        if (!field_) { return false; }
        if (place_ == ValuePlace::END) {
            const float w = yr::min(valueWidth_, content.width);
            arrangeChild(field_, Rect{ content.x + content.width - w, content.y, w, content.height });
        }
        else { arrangeChild(field_, content); }
        return true;
    }

    void Slider::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float bx = rc.x + pd.left * s, by = rc.y + pd.top * s;
        const float cw = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), bh = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        // end 면 막대는 오른쪽 칸을 뺀 너비.
        const float cell = place_ == ValuePlace::END ? yr::min(valueWidth_ * s, cw) : 0.0f;
        const float bw = cw - cell;
        const float thumbW = thumbWidth_ < 0 ? bh : thumbWidth_ * s;
        const float travel = yr::max(0.0f, bw - thumbW);
        const float t = max_ > min_ ? (value_ - min_) / (max_ - min_) : 0.0f;
        const float tx = bx + t * travel;
        const Rect fill{ bx, by, tx + thumbW * 0.5f - bx, bh };
        const Rect thumb{ tx, by, thumbW, bh };
        if (hasFillColor_) {
            Quad q;
            q.rect = fill;
            q.color = fillColor_;
            // 채움의 반경: fill-radius, 없으면 바탕의 radius 에서 padding 을 뺀 것(바탕 안쪽 곡선과 나란하게). 막대의 짧은 변 반까지 줄입니다.
            float most = 0;
            if (hasFillRadius_) {
                for (int k = 0; k < 4; ++k) { q.cornerRadius[k] = fillRadius_[k] * s; }
            }
            else {
                const float* rad = radius();
                const float top = yr::max(yr::max(rad[0], rad[1]), yr::max(rad[2], rad[3])) * s;
                const float shrink = top > 0 ? yr::min(1.0f, yr::min(rc.width, rc.height) * 0.5f / top) : 0.0f;
                const float pads[4] = { yr::max(pd.left, pd.top), yr::max(pd.right, pd.top), yr::max(pd.right, pd.bottom), yr::max(pd.left, pd.bottom) };
                for (int k = 0; k < 4; ++k) { q.cornerRadius[k] = yr::max((rad[k] * shrink - pads[k]) * s, 0.0f); }
            }
            for (float c : q.cornerRadius) { most = yr::max(most, c); }
            if (most > 0) {
                q.kind = ItemKind::ROUND_RECT;
                const float limit = yr::min(1.0f, yr::min(bw, bh) * 0.5f / most);
                for (float& c : q.cornerRadius) { c *= limit; }
                // 짧은 채움도 모양을 지키게 둥근 양 끝이 들어갈 너비까지는 늘립니다. 값이 최소면 그리지 않습니다(너비 0 은 add 가 뺌).
                q.rect.width = t > 0 ? yr::max(fill.width, most * limit * 2.0f) : 0.0f;
            }
            list->add(*this, q);
        }
        if (fillRegion_) { list->addRegion(*this, fill, *fillAtlas_, *fillRegion_, s, 0xFFFFFFFFu); }
        if (hasThumbColor_) {
            Quad q;
            q.rect = thumb;
            q.color = thumbColor_;
            for (int k = 0; k < 4; ++k) {
                q.cornerRadius[k] = thumbRadius_[k] * s;
                if (thumbRadius_[k] > 0) { q.kind = ItemKind::ROUND_RECT; }
            }
            list->add(*this, q);
        }
        if (thumbRegion_) { list->addRegion(*this, thumb, *thumbAtlas_, *thumbRegion_, s, 0xFFFFFFFFu); }
        // 값 글(입력 중에는 input 이 대신).
        const bool active = hasClass("hover") || hasClass("pressed");
        if (field_ || fontCount_ == 0 || show_ == ValueShow::NEVER || (show_ == ValueShow::ACTIVE && !active)) { return; }
        Rect box{ bx + bw, by, cell, bh };
        if (place_ == ValuePlace::INSIDE) { box = Rect{ bx, by, bw, bh }; }
        else if (place_ == ValuePlace::THUMB) { box = Rect{ tx + thumbW * 0.5f - cw, by, cw * 2.0f, bh }; }
        if (!layoutText(box.width, box.height)) { return; }
        float x = box.x, y = box.y;
        if (!sdf_) {
            x = std::round(x);
            y = std::round(y);
        }
        list->addGlyphs(*this, layout_, fonts_, fontCount_, x, y, color_);
    }

    void Slider::beginEdit() {
        Root* r = root();
        if (field_ || !r) { return; }
        TextField* f = dynamic_cast<TextField*>(addChild("input"));
        if (!f) { YR_DEBUG_ALERT("Slider: no input in the registry"); return; }
        String number;
        format_.writeNumber(value_, &number);
        markPart(f);
        f->addClass("value-input");
        f->setProperty("text", number.view());
        f->setProperty("focusable", "true");
        // 입력칸의 이벤트를 먼저 받음: 확정·취소, 입력 중 글 바뀜(CHANGE·SUBMIT)은 바깥에 보이지 않게 먹음(number 와 같은 꼴).
        f->setEventHandler([this](Element&, const Event& ev) {
            if (!field_) { return false; }
            if (ev.type == EventType::BLUR) {
                finishEdit(true);
                return false;
            }
            if (ev.type == EventType::SUBMIT) {
                finishEdit(true);
                return true;
            }
            if (ev.type == EventType::KEY && ev.key == Key::ESCAPE && ev.down) {
                finishEdit(false);
                return true;
            }
            return ev.type == EventType::CHANGE;
        });
        field_ = f;
        addClass("editing");
        markDrawDirty();
        r->setFocus(f);
    }

    void Slider::finishEdit(bool commit) {
        TextField* f = field_;
        if (!f) { return; }
        field_ = nullptr;   // BLUR 핸들러가 다시 부르지 않게
        Root* r = root();
        const float old = value_;
        if (commit) {
            const String text(f->text());
            char* end = nullptr;
            const double d = std::strtod(text.cStr(), &end);
            while (end && (*end == ' ' || *end == '\t')) { ++end; }
            if (!text.empty() && end && *end == '\0') { setValue(float(d)); }
        }
        if (r && r->focus() == f) { r->setFocus(this); }
        removeChild(f);
        removeClass("editing");
        markDrawDirty();
        emitChange(old);
    }

    void Slider::emitChange(float old) {
        if (value_ == old) { return; }
        Event ev;
        ev.type = EventType::CHANGE;
        ev.value = value_;
        emit(ev);
    }

    bool Slider::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_ENTER) {
            if (enabled()) { addClass("hover"); }
            markDrawDirty();
            return false;
        }
        if (event.type == EventType::POINTER_LEAVE) {
            removeClass("hover");
            markDrawDirty();
            return false;
        }
        if (event.type == EventType::POINTER_CANCEL) {
            if (dragging_ && event.pointer == pointer_) {
                dragging_ = false;
                longPress_ = false;
                removeClass("pressed");
            }
            return false;
        }
        if (!enabled() || field_) { return false; }
        const Root* r = root();
        const float old = value_;
        if (event.type == EventType::NAVIGATE) {
            if (event.target != this) { return false; }
            if (event.navigation == Navigation::CONFIRM) {
                if (!valueEdit_) { return false; }
                beginEdit();
                return true;
            }
            if (event.navigation != Navigation::LEFT && event.navigation != Navigation::RIGHT) { return false; }
            const float step = step_ > 0 ? step_ : (max_ - min_) * 0.1f;
            setValue(value_ + (event.navigation == Navigation::RIGHT ? step : -step));
        }
        else if (event.type == EventType::POINTER_DOWN || event.type == EventType::POINTER_MOVE || event.type == EventType::POINTER_UP) {
            vec2 l{};
            const bool local = r && toLocal(event.pos, &l);
            const float s = r ? r->scale() : 1.0f;
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const float bx = rc.x + pd.left * s;
            const float cw = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), bh = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
            const float cell = place_ == ValuePlace::END ? yr::min(valueWidth_ * s, cw) : 0.0f;
            const float bw = cw - cell;
            if (event.type == EventType::POINTER_DOWN) {
                if (event.target != this) { return false; }
                // end 칸을 누름 → 입력 모드(끌기 아님).
                if (place_ == ValuePlace::END && local && l.x >= bx + bw) {
                    if (valueEdit_) { beginEdit(); }
                    return true;
                }
                const double now = TimePoint::now().sinceEpoch().seconds();
                // 마우스: 0.4 초 안에 두 번 누르면 입력 모드. value-edit 가 거짓이면 둘 다 보지 않음(보통 끌기).
                if (valueEdit_ && event.pointer < 0) {
                    if (lastPress_ >= 0 && now - lastPress_ < 0.4) {
                        lastPress_ = -1;
                        beginEdit();
                        return true;
                    }
                    lastPress_ = now;
                }
                // 터치: 길게 누르기 후보(뗄 때 봄).
                else if (valueEdit_) {
                    longPress_ = true;
                    pressTime_ = now;
                    pressPos_ = event.pos;
                    pressValue_ = value_;
                }
                dragging_ = true;
                pointer_ = event.pointer;
                addClass("pressed");
                markDrawDirty();
            }
            if (!dragging_ || event.pointer != pointer_) { return false; }
            if (longPress_ && event.type == EventType::POINTER_MOVE) {
                const float dx = event.pos.x - pressPos_.x, dy = event.pos.y - pressPos_.y;
                if (dx * dx + dy * dy > 36.0f * s * s) { longPress_ = false; }
            }
            if (event.type == EventType::POINTER_UP) {
                dragging_ = false;
                removeClass("pressed");
                markDrawDirty();
                if (longPress_ && TimePoint::now().sinceEpoch().seconds() - pressTime_ >= 0.5) {
                    longPress_ = false;
                    // 누른 자리로 옮긴 값은 되돌림.
                    setValue(pressValue_);
                    emitChange(old);
                    beginEdit();
                    return true;
                }
                longPress_ = false;
                return true;
            }
            if (local) {
                const float thumbW = thumbWidth_ < 0 ? bh : thumbWidth_ * s;
                const float travel = bw - thumbW;
                const float t = travel > 0 ? yr::min(yr::max((l.x - bx - thumbW * 0.5f) / travel, 0.0f), 1.0f) : 0.0f;
                setValue(min_ + t * (max_ - min_));
            }
        }
        else { return false; }
        emitChange(old);
        return true;
    }

    // ---- Progress ----

    void Progress::onPropertiesResolved() {
        Text::onPropertiesResolved();
        bool found = false;
        min_ = 0;
        max_ = 1;
        hasFillColor_ = false;
        hasFillRadius_ = false;
        for (float& r : fillRadius_) { r = 0; }
        fillAtlas_ = nullptr;
        fillRegion_ = nullptr;
        place_ = ValuePlace::INSIDE;
        show_ = ValueShow::ALWAYS;
        valueWidth_ = 48;
        const Document* doc = root() ? root()->document() : nullptr;
        for (const char* name : { "min", "max", "fill-color", "fill-image", "fill-radius", "value-place", "value-show", "value-width" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "min" || n == "max") {
                if (Values::parseFloat(v, &f)) { (n == "min" ? min_ : max_) = f; }
                else { bad = true; }
            }
            else if (n == "value-width") {
                if (Values::parseFloat(v, &f) && f >= 0) { valueWidth_ = f; }
                else { bad = true; }
            }
            else if (n == "value-place") {
                if (v == "thumb") { place_ = ValuePlace::THUMB; }
                else if (v == "inside") { place_ = ValuePlace::INSIDE; }
                else if (v == "end") { place_ = ValuePlace::END; }
                else { bad = true; }
            }
            else if (n == "value-show") {
                if (v == "always") { show_ = ValueShow::ALWAYS; }
                else if (v == "active") { show_ = ValueShow::ACTIVE; }
                else if (v == "never") { show_ = ValueShow::NEVER; }
                else { bad = true; }
            }
            else if (n == "fill-radius") {
                float four[4];
                const int count = Values::parseFloats(v, four, 4);
                bad = count != 1 && count != 4;
                for (int k = 0; k < count && !bad; ++k) { bad = four[k] < 0; }
                for (int k = 0; k < 4 && !bad; ++k) { fillRadius_[k] = four[count == 1 ? 0 : k]; }
                if (!bad) { hasFillRadius_ = true; }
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
                fillAtlas_ = hash == String::NPOS || !doc ? nullptr : doc->atlas(v.substr(0, hash));
                fillRegion_ = fillAtlas_ ? fillAtlas_->region(v.substr(hash + 1)) : nullptr;
                if (!fillRegion_) {
                    fillAtlas_ = nullptr;
                    bad = true;
                }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        // end 칸에 글이 나올 수 없으면(글꼴 없음·value-show never) 칸을 두지 않음(slider 와 같음, E15).
        if (place_ == ValuePlace::END && (fontCount_ == 0 || show_ == ValueShow::NEVER)) { valueWidth_ = 0; }
        format_.read(*this);
        // 백분율은 precision 이 없으면 정수로.
        if (!format_.hasPrecision && format_.percent) { format_.precision = 0; }
        options_.wrap = false;
        options_.verticalAlign = TextVerticalAlign::MIDDLE;
        if (place_ != ValuePlace::END) { options_.horizontalAlign = TextHorizontalAlign::CENTER; }
        const StringView v = property("value", &found);
        if (v != valueText_) {
            valueText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { value_ = min_; }
            else if (Values::parseFloat(v, &f)) { value_ = f; }
            else { LOGWITH("ui: bad value", type(), id(), "value", v); }
        }
        setValue(value_);
        reformat();
    }

    void Progress::reformat() {
        format_.write(value_, min_, max_, &formatted_);
        setShownOverride(formatted_);
    }

    void Progress::setValue(float value) {
        float v = max_ > min_ ? yr::min(yr::max(value, min_), max_) : min_;
        if (!std::isfinite(v)) { v = min_; }
        if (v == value_) { return; }
        value_ = v;
        reformat();
        markDrawDirty();
    }

    void Progress::measureContent(float availWidth, float availHeight, float* width, float* height) {
        Text::measureContent(availWidth, availHeight, width, height);
        *width = place_ == ValuePlace::END ? valueWidth_ : 0.0f;
    }

    bool Progress::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_ENTER) {
            addClass("hover");
            markDrawDirty();
        }
        else if (event.type == EventType::POINTER_LEAVE) {
            removeClass("hover");
            markDrawDirty();
        }
        return false;
    }

    void Progress::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float bx = rc.x + pd.left * s, by = rc.y + pd.top * s;
        const float cw = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), bh = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        const float cell = place_ == ValuePlace::END ? yr::min(valueWidth_ * s, cw) : 0.0f;
        const float bw = cw - cell;
        const float t = max_ > min_ ? (value_ - min_) / (max_ - min_) : 0.0f;
        const Rect fill{ bx, by, bw * t, bh };
        if (hasFillColor_) {
            Quad q;
            q.rect = fill;
            q.color = fillColor_;
            // 채움의 반경: fill-radius, 없으면 바탕의 radius 에서 padding 을 뺀 것(바탕 안쪽 곡선과 나란하게). 막대의 짧은 변 반까지 줄입니다.
            float most = 0;
            if (hasFillRadius_) {
                for (int k = 0; k < 4; ++k) { q.cornerRadius[k] = fillRadius_[k] * s; }
            }
            else {
                const float* rad = radius();
                const float top = yr::max(yr::max(rad[0], rad[1]), yr::max(rad[2], rad[3])) * s;
                const float shrink = top > 0 ? yr::min(1.0f, yr::min(rc.width, rc.height) * 0.5f / top) : 0.0f;
                const float pads[4] = { yr::max(pd.left, pd.top), yr::max(pd.right, pd.top), yr::max(pd.right, pd.bottom), yr::max(pd.left, pd.bottom) };
                for (int k = 0; k < 4; ++k) { q.cornerRadius[k] = yr::max((rad[k] * shrink - pads[k]) * s, 0.0f); }
            }
            for (float c : q.cornerRadius) { most = yr::max(most, c); }
            if (most > 0) {
                q.kind = ItemKind::ROUND_RECT;
                const float limit = yr::min(1.0f, yr::min(bw, bh) * 0.5f / most);
                for (float& c : q.cornerRadius) { c *= limit; }
                // 짧은 채움도 모양을 지키게 둥근 양 끝이 들어갈 너비까지는 늘립니다. 값이 최소면 그리지 않습니다(너비 0 은 add 가 뺌).
                q.rect.width = t > 0 ? yr::max(fill.width, most * limit * 2.0f) : 0.0f;
            }
            list->add(*this, q);
        }
        if (fillRegion_) { list->addRegion(*this, fill, *fillAtlas_, *fillRegion_, s, 0xFFFFFFFFu); }
        if (fontCount_ == 0 || show_ == ValueShow::NEVER || (show_ == ValueShow::ACTIVE && !hasClass("hover"))) { return; }
        Rect box{ bx + bw, by, cell, bh };
        if (place_ == ValuePlace::INSIDE) { box = Rect{ bx, by, bw, bh }; }
        else if (place_ == ValuePlace::THUMB) { box = Rect{ bx + bw * t - cw, by, cw * 2.0f, bh }; }
        if (!layoutText(box.width, box.height)) { return; }
        float x = box.x, y = box.y;
        if (!sdf_) {
            x = std::round(x);
            y = std::round(y);
        }
        list->addGlyphs(*this, layout_, fonts_, fontCount_, x, y, color_);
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
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            float f = 0;
            if (Values::parseFloat(v, &f) && f >= 0) { (n == "wheel-step" ? wheelStep_ : dragThreshold_) = f; }
            else { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        bool bar = true;
        touchOnly_ = false;
        scrollbarColor_ = 0x60FFFFFFu;
        scrollbarWidth_ = 6;
        for (const char* name : { "drag-pointer", "scrollbar", "scrollbar-color", "scrollbar-width" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0, c[4];
            if (n == "drag-pointer") {
                if (v == "touch") { touchOnly_ = true; }
                else if (v != "all") { bad = true; }
            }
            else if (n == "scrollbar") {
                if (v == "false") { bar = false; }
                else if (v != "true") { bad = true; }
            }
            else if (n == "scrollbar-width") {
                if (Values::parseFloat(v, &f) && f >= 0) { scrollbarWidth_ = f; }
                else { bad = true; }
            }
            else if (Values::parseColor(v, c)) {
                scrollbarColor_ = 0;
                for (int k = 0; k < 4; ++k) { scrollbarColor_ |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
            }
            else { bad = true; }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        setOverlay(bar);
        setArrangeNotify(true);
        const StringView v = property("scroll-y", &found);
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
            bottom = yr::max(bottom, c->rect().y + c->rect().height + c->layout().margin.bottom * s);
        }
        return s > 0 ? yr::max(0.0f, (bottom - top - view) / s) : 0.0f;
    }

    void ScrollList::setScroll(float y) {
        const float v = std::isfinite(y) ? yr::min(yr::max(y, 0.0f), maxScroll()) : 0.0f;
        if (v == scroll_) { return; }
        scroll_ = v;
        setChildOffset(vec2{ 0, -scroll_ });
    }

    void ScrollList::onArranged() {
        const Root* r = root();
        if (!r || !layout().visible) { return; }
        const Edges& pd = layout().padding;
        if (rect().height > (pd.top + pd.bottom) * r->scale() && scroll_ > maxScroll()) { setScroll(scroll_); }
    }

    void ScrollList::drawOverlay(DrawList* list) const {
        const Root* r = root();
        const float most = maxScroll();
        if (!r || !(most > 0)) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float view = rc.height - (pd.top + pd.bottom) * s;
        if (!(view > 0)) { return; }
        // 엄지 높이 = 보기 × 보기 / 내용(막대 굵기의 두 배 이상, 보기 이하)
        const float bar = yr::max(1.0f, std::round(scrollbarWidth_ * s));
        const float th = yr::min(view, yr::max(bar * 2.0f, view * view / (view + most * s)));
        Quad q;
        q.rect = Rect{ rc.x + rc.width - bar, rc.y + pd.top * s + (view - th) * yr::min(scroll_ / most, 1.0f), bar, th };
        q.color = scrollbarColor_;
        list->add(*this, q);
    }

    bool ScrollList::hitOverlay(vec2 local, int64_t) const {
        const Root* r = root();
        if (!r || !enabled()) { return false; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float bar = yr::max(1.0f, std::round(scrollbarWidth_ * s));
        return local.x >= rc.x + rc.width - bar && local.x < rc.x + rc.width && local.y >= rc.y + pd.top * s
            && local.y < rc.y + rc.height - pd.bottom * s && maxScroll() > 0;
    }

    bool ScrollList::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_CANCEL) {
            // 스스로 빼앗을 때 올라오는 것은 무시(그 아래 행이 받은 것)
            if (event.pointer == pointer_ && !stealing_) { tracking_ = dragging_ = barDragging_ = false; }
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
        else if (barDragging_ || (event.type == EventType::POINTER_DOWN && event.target == this && event.pointer >= -1 && overlay() && hitOverlay(event.local, event.pointer))) {
            // 막대: 엄지 위면 잡고, 아니면 그 자리로 엄지 가운데를 옮김. 끄는 동안 다른 포인터·방향 이동은 받지 않음.
            if (!barDragging_) {
                barDragging_ = true;
                tracking_ = dragging_ = false;
                pointer_ = event.pointer;
                barGrab_ = -1;
            }
            else if (event.pointer != pointer_ || (event.type != EventType::POINTER_MOVE && event.type != EventType::POINTER_UP)) { return false; }
            if (event.type == EventType::POINTER_UP) { barDragging_ = false; }
            const float s = r ? r->scale() : 0.0f, most = maxScroll();
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const float view = rc.height - (pd.top + pd.bottom) * s;
            if (!(s > 0) || !(most > 0) || !(view > 0)) { return true; }   // 끄는 사이 내용이 줄어 넘치지 않음
            const float bar = yr::max(1.0f, std::round(scrollbarWidth_ * s));
            const float th = yr::min(view, yr::max(bar * 2.0f, view * view / (view + most * s)));
            const float top = rc.y + pd.top * s;
            if (barGrab_ < 0) {
                const float ty = top + (view - th) * yr::min(scroll_ / most, 1.0f);
                barGrab_ = event.local.y >= ty && event.local.y < ty + th ? event.local.y - ty : th * 0.5f;
            }
            if (view > th) { setScroll((event.local.y - barGrab_ - top) / (view - th) * most); }
            eaten = true;
        }
        else if (event.type == EventType::POINTER_DOWN) {
            if (touchOnly_ && event.pointer < 0) { return false; }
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
            Array<Element*> stack;
            for (ptrdiff_t j = ptrdiff_t(index) + dir; !found && j >= 0 && j < ptrdiff_t(childCount()); j += dir) {
                stack.assign(1, child(size_t(j)));
                while (!found && !stack.empty()) {
                    Element* e = stack.back();
                    stack.popBack();
                    if (!e->layout().visible || e->layered()) { continue; }
                    if (e->focusable() && e->enabled()) {
                        found = e;
                        foundRow = child(size_t(j));
                    }
                    for (size_t k = e->childCount(); k-- > 0;) { stack.pushBack(e->child(k)); }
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
                const StringView t = resolveText(c->text());
                options_.emplaceBack(t.data(), t.size());
            }
            optionOff_.assign(options_.size(), 0);
        }
        bool found = false;
        const StringView v = property("selected", &found);
        if (v != selectedText_) {
            selectedText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { selected_ = 0; }
            else if (Values::parseFloat(v, &f) && f >= 0 && f == std::floor(f)) { selected_ = uint32_t(f); }
            else { LOGWITH("ui: bad value", type(), id(), "selected", v); }
        }
        if (selected_ >= options_.size()) { selected_ = 0; }
        setShownOverride(options_.empty() ? StringView() : StringView(options_[selected_]));
    }

    void Dropdown::setSelected(uint32_t index) {
        if (index >= options_.size() || index == selected_) { return; }
        close();
        selected_ = index;
        setShownOverride(options_[selected_]);
    }

    void Dropdown::setOptions(const Array<String>& options) {
        close();
        options_.clear();
        options_.reserve(options.size());
        for (const String& o : options) { options_.pushBack(o.clone()); }
        optionOff_.assign(options_.size(), 0);
        codeOptions_ = true;
        if (selected_ >= options_.size()) { selected_ = 0; }
        setShownOverride(options_.empty() ? StringView() : StringView(options_[selected_]));
    }

    void Dropdown::setOptionEnabled(size_t index, bool enabled) {
        if (index >= optionOff_.size() || (optionOff_[index] == 0) == enabled) { return; }
        optionOff_[index] = enabled ? 0 : 1;
        if (list_ && index < list_->childCount()) { list_->child(index)->setProperty("enabled", enabled ? "true" : "false"); }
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
        String label;
        for (size_t i = 0; i < options_.size(); ++i) {
            Element* it = l->addChild("button");
            markPart(it);
            it->addClass("dropdown-item");
            if (i == selected_) { it->addClass("selected"); }
            // 목록 폭을 다 채움(글 폭이면 항목 옆 빈 곳을 누를 때 목록 판이 눌림 — E5).
            it->setProperty("width", "fill");
            it->setProperty("focusable", "true");
            if (optionOff_[i]) { it->setProperty("enabled", "false"); }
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

    void Dropdown::choose(uint32_t index) {
        close();
        if (index == selected_) { return; }
        selected_ = index;
        setShownOverride(options_[selected_]);
        Event ev;
        ev.type = EventType::CHANGE;
        ev.value = float(index);
        emit(ev);
    }

    bool Dropdown::onEvent(const Event& event) {
        if (list_) {
            if (event.type == EventType::CLICK && event.target && event.target->parent() == list_) {
                uint32_t index = 0;
                while (list_->child(index) != event.target) { ++index; }
                if (optionOff_[index]) { return true; }   // 끈 항목(기초 성분은 끈 동안 누름이 없지만 코드로 온 CLICK 도 막음)
                choose(index);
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

    // ---- FloatingWindow ----

    void FloatingWindow::onPropertiesResolved() {
        resolvedLayout().mode = LayoutMode::COLUMN;
        setArrangeNotify(true);
        setFloating(true);
        setOffset(shift_);
        bool found = false;
        property("title", &titled_);
        movable_ = resizable_ = collapsible_ = true;
        closable_ = false;
        struct { const char* name; bool* value; } const flags[4] = {
            { "movable", &movable_ }, { "resizable", &resizable_ }, { "collapsible", &collapsible_ }, { "closable", &closable_ } };
        for (const auto& f : flags) {
            const StringView v = property(f.name, &found);
            if (!found) { continue; }
            if (v == "true") { *f.value = true; }
            else if (v == "false") { *f.value = false; }
            else { LOGWITH("ui: bad value", type(), id(), f.name, v); }
        }
        resizeWidth_ = 6;
        resizeWidthTouch_ = 16;
        struct { const char* name; float* value; } const widths[2] = { { "resize-width", &resizeWidth_ }, { "resize-width-touch", &resizeWidthTouch_ } };
        for (const auto& w : widths) {
            const StringView v = property(w.name, &found);
            if (!found) { continue; }
            float width = 0;
            if (Values::parseFloat(v, &width) && width >= 0) { *w.value = width; }
            else { LOGWITH("ui: bad value", type(), id(), w.name, v); }
        }
        setOverlay(resizable_);
        Layout& L = resolvedLayout();
        if (size_[0] > 0) { L.width = SizeSpec{ SizeMode::FIXED, size_[0] }; }
        if (size_[1] > 0) { L.height = SizeSpec{ SizeMode::FIXED, size_[1] }; }
        const bool folded = collapsed_ && titled_;
        if (folded) { L.height = SizeSpec{}; }
        setChildrenHidden(folded, bar_);
    }

    WindowState FloatingWindow::state() const {
        WindowState s;
        s.placed = placed_;
        s.position = pos_;
        s.size = vec2{ size_[0], size_[1] };
        s.collapsed = collapsed_;
        return s;
    }

    void FloatingWindow::setState(const WindowState& state) {
        if (!std::isfinite(state.position.x) || !std::isfinite(state.position.y) || !std::isfinite(state.size.x) || !std::isfinite(state.size.y)) {
            YR_DEBUG_ALERT("FloatingWindow::setState: not finite");
            return;
        }
        placed_ = state.placed;
        pos_ = state.position;
        size_[0] = yr::max(0.0f, state.size.x);
        size_[1] = yr::max(0.0f, state.size.y);
        setCollapsed(state.collapsed);
        // 정한 크기를 없애면 속성의 크기로 돌아가야 하므로 다시 풂
        addClass("resizing");
        removeClass("resizing");
        settle();
    }

    void FloatingWindow::setCollapsed(bool collapsed) {
        if (collapsed_ == collapsed) { return; }
        collapsed_ = collapsed;
        if (collapseButton_) { collapseButton_->setProperty("text", collapsed ? "+" : "-"); }
        if (collapsed) { addClass("collapsed"); }
        else { removeClass("collapsed"); }
    }

    void FloatingWindow::change(bool collapsed) {
        if (collapsed == collapsed_) { return; }
        setCollapsed(collapsed);
        Event ev;
        ev.type = EventType::CHANGE;
        collapsing_ = true;
        emit(ev);
        collapsing_ = false;   // 핸들러가 버려도 입력 함수가 끝날 때까지는 살아 있음(InputScope)
    }

    uint32_t FloatingWindow::resizeZone(vec2 local, int64_t pointer) const {
        const Root* r = root();
        if (!resizable_ || !enabled() || !r || !(r->scale() > 0)) { return 0; }
        const float s = r->scale();
        const Rect& rc = rect();
        // 왼·위·오른·아래 변까지(UI 단위)
        const float d[4] = { (local.x - rc.x) / s, (local.y - rc.y) / s, (rc.x + rc.width - local.x) / s, (rc.y + rc.height - local.y) / s };
        if (d[0] < 0 || d[1] < 0 || d[2] <= 0 || d[3] <= 0) { return 0; }
        const bool folded = collapsed_ && titled_;   // 접힌 동안은 너비만
        const uint32_t nearX = d[2] < resizeWidthTouch_ ? 4u : d[0] < resizeWidthTouch_ ? 1u : 0u;
        const uint32_t nearY = folded ? 0u : d[3] < resizeWidthTouch_ ? 8u : d[1] < resizeWidthTouch_ ? 2u : 0u;
        if (pointer >= 0 && nearX && (nearY == 8 || (nearY == 2 && !titled_))) { return nearX | nearY; }
        const uint32_t edgeX = d[2] < resizeWidth_ ? 4u : d[0] < resizeWidth_ ? 1u : 0u;
        const uint32_t edgeY = folded ? 0u : d[3] < resizeWidth_ ? 8u : d[1] < resizeWidth_ ? 2u : 0u;
        if (edgeX && edgeY) { return edgeX | edgeY; }
        if (edgeX) { return edgeX | nearY; }
        if (edgeY) { return edgeY | nearX; }
        return 0;
    }

    CursorShape FloatingWindow::cursorAt(vec2 pos) const {
        vec2 l;
        const uint32_t zone = zone_ ? zone_ : toLocal(pos, &l) ? resizeZone(l, -1) : 0;
        switch (zone) {
            case 1: case 4: return CursorShape::RESIZE_EW;
            case 2: case 8: return CursorShape::RESIZE_NS;
            case 1 | 2: case 4 | 8: return CursorShape::RESIZE_NWSE;
            case 1 | 8: case 4 | 2: return CursorShape::RESIZE_NESW;
            default: return Element::cursorAt(pos);
        }
    }

    vec2 FloatingWindow::position() const {
        const Root* r = root();
        if (!r || !parent() || !(r->scale() > 0)) { return pos_; }
        const float s = r->scale();
        const Rect& pr = parent()->rect();
        const Edges& pd = parent()->layout().padding;
        return vec2{ (rect().x - pr.x) / s - pd.left + shift_.x, (rect().y - pr.y) / s - pd.top + shift_.y };
    }

    void FloatingWindow::setPosition(vec2 p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) { YR_DEBUG_ALERT("FloatingWindow::setPosition: not finite"); return; }
        placed_ = true;
        pos_ = p;
        settle();
    }

    void FloatingWindow::settle() {
        const Root* r = root();
        if (!r || !parent() || !layout().visible || !(r->scale() > 0)) { return; }
        const float s = r->scale();
        const Rect& pr = parent()->rect();
        const Edges& pd = parent()->layout().padding;
        const Rect& rc = rect();
        const float lo[2] = { pr.x + pd.left * s, pr.y + pd.top * s };
        const float room[2] = { pr.width - (pd.left + pd.right) * s - rc.width, pr.height - (pd.top + pd.bottom) * s - rc.height };
        const float base[2] = { rc.x, rc.y }, want[2] = { pos_.x, pos_.y };
        float shift[2];
        for (int k = 0; k < 2; ++k) {
            // 부모보다 크면(최소 크기) 왼쪽 위에 맞춤
            const float at = placed_ ? want[k] * s : base[k] - lo[k];
            shift[k] = (std::round(lo[k] + yr::max(0.0f, yr::min(at, room[k]))) - base[k]) / s;
        }
        if (shift[0] == shift_.x && shift[1] == shift_.y) { return; }
        shift_ = vec2{ shift[0], shift[1] };
        setOffset(shift_);
    }

    void FloatingWindow::onChildrenChanged() {
        // 제목 줄이 버려졌으면 잊음(다음 놓기에 다시 만듦)
        bool alive = false;
        for (size_t i = 0; i < childCount() && !alive; ++i) { alive = child(i) == bar_; }
        if (!alive) {
            bar_ = collapseButton_ = closeButton_ = nullptr;
            setChildrenHidden(collapsed_ && titled_, nullptr);
        }
    }

    void FloatingWindow::onArranged() {
        if (titled_ && !bar_) {
            bar_ = addChild("panel");
            if (bar_) {
                setChildrenHidden(collapsed_, bar_);   // 아래에서 다시 풀릴 때 보이게
                bar_->addClass("window-bar");
                bar_->setProperty("layout", "row");
                bar_->setProperty("width", "fill");
                bar_->moveTo(this, 0);
                if (Element* t = bar_->addChild("text")) {
                    t->addClass("window-title");
                    t->setProperty("width", "fill");
                    t->setProperty("hit", "none");   // 누름은 제목 줄이 받음
                }
                collapseButton_ = bar_->addChild("button");
                if (collapseButton_) {
                    markPart(collapseButton_);
                    collapseButton_->addClass("window-collapse");
                    collapseButton_->setProperty("text", collapsed_ ? "+" : "-");
                }
                closeButton_ = bar_->addChild("button");
                if (closeButton_) {
                    markPart(closeButton_);
                    closeButton_->addClass("window-close");
                    closeButton_->setProperty("text", "x");
                }
            }
        }
        if (bar_) {
            if (bar_->layout().visible != titled_) { bar_->setProperty("visible", titled_ ? "true" : "false"); }
            bool found = false, had = false;
            const StringView title = property("title", &found);
            Element* t = bar_->childCount() ? bar_->child(0) : nullptr;
            if (found && t && (t->property("text", &had) != title || !had)) { t->setProperty("text", title); }
            if (collapseButton_ && collapseButton_->layout().visible != collapsible_) { collapseButton_->setProperty("visible", collapsible_ ? "true" : "false"); }
            if (closeButton_ && closeButton_->layout().visible != closable_) { closeButton_->setProperty("visible", closable_ ? "true" : "false"); }
        }
        settle();
    }

    bool FloatingWindow::onEvent(const Event& event) {
        const bool pointer = event.type == EventType::POINTER_DOWN || event.type == EventType::POINTER_MOVE || event.type == EventType::POINTER_UP;
        if (event.type == EventType::CLICK && event.target && (event.target == collapseButton_ || event.target == closeButton_)) {
            if (event.target == collapseButton_) { change(!collapsed_); }
            else {
                Event ev;
                ev.type = EventType::CLOSE;
                emit(ev);
            }
            return true;
        }
        if (event.type == EventType::POINTER_DOWN && !dragging_ && !zone_ && event.target == this && event.pointer >= -1) {
            const uint32_t zone = resizeZone(event.local, event.pointer);
            vec2 at;
            if (zone && parent() && parent()->toLocal(event.pos, &at)) {
                zone_ = zone;
                moved_ = false;
                pointer_ = event.pointer;
                grabAt_ = at;
                grabPos_ = position();
                grabSize_ = vec2{ rect().width / root()->scale(), rect().height / root()->scale() };
                addClass("resizing");
            }
            return true;
        }
        if (zone_ && event.pointer == pointer_ && (pointer || event.type == EventType::POINTER_CANCEL)) {
            vec2 at;
            if (event.type == EventType::POINTER_MOVE && root() && root()->scale() > 0 && parent() && parent()->toLocal(event.pos, &at)) {
                const float s = root()->scale();
                const Edges& pp = parent()->layout().padding;
                const Edges& p = layout().padding;
                Layout& L = resolvedLayout();
                const float room[2] = { parent()->rect().width / s - pp.left - pp.right, parent()->rect().height / s - pp.top - pp.bottom };
                const float least[2] = { 2 * resizeWidthTouch_, titled_ && bar_ ? bar_->rect().height / s + p.top + p.bottom : 2 * resizeWidthTouch_ };
                const SizeLimit limit[2] = { L.widthLimit, L.heightLimit };
                const float d[2] = { (at.x - grabAt_.x) / s, (at.y - grabAt_.y) / s };
                const float from[2] = { grabPos_.x, grabPos_.y }, size[2] = { grabSize_.x, grabSize_.y };
                float pos[2] = { placed_ ? pos_.x : from[0], placed_ ? pos_.y : from[1] };
                bool changed = false;
                for (int k = 0; k < 2; ++k) {
                    const bool low = (zone_ & (1u << k)) != 0, high = (zone_ & (4u << k)) != 0;
                    if (!low && !high) { continue; }
                    const float lo = yr::max(limit[k].min, least[k]), hi = yr::max(lo, limit[k].max);
                    float want, p0 = from[k];
                    if (low) {
                        // 먼 변은 그대로, 가까운 변만(부모 안에서)
                        const float end = from[k] + size[k];
                        p0 = yr::max(0.0f, yr::max(end - hi, yr::min(std::round((from[k] + d[k]) * s) / s, end - lo)));
                        want = end - p0;
                    }
                    else { want = yr::max(lo, yr::min(std::round((size[k] + d[k]) * s) / s, yr::min(hi, room[k] - from[k]))); }
                    if (want == (size_[k] > 0 ? size_[k] : size[k]) && (!placed_ || p0 == pos[k])) { continue; }
                    size_[k] = want;
                    pos[k] = p0;
                    (k == 0 ? L.width : L.height) = SizeSpec{ SizeMode::FIXED, want };
                    changed = true;
                }
                if (changed) {
                    // 자리는 놓은 뒤 onArranged 의 settle 이 새 크기로 맞춥니다.
                    placed_ = true;
                    pos_ = vec2{ pos[0], pos[1] };
                    moved_ = true;
                    markLayoutDirty();
                }
            }
            if (event.type == EventType::POINTER_UP || event.type == EventType::POINTER_CANCEL) {
                zone_ = 0;
                removeClass("resizing");
                if (moved_) {
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
            }
            return pointer;
        }
        if (event.type == EventType::POINTER_DOWN && !dragging_ && !zone_ && movable_ && enabled() && bar_ && event.target == bar_ && event.pointer >= -1) {
            vec2 at;
            if (parent() && parent()->toLocal(event.pos, &at)) {
                dragging_ = true;
                moved_ = false;
                pointer_ = event.pointer;
                grabAt_ = at;
                grabPos_ = position();
                bar_->addClass("dragging");
            }
            return true;
        }
        if (dragging_ && event.pointer == pointer_ && (pointer || event.type == EventType::POINTER_CANCEL)) {
            vec2 at;
            if (event.type == EventType::POINTER_MOVE && root() && root()->scale() > 0 && parent() && parent()->toLocal(event.pos, &at)) {
                const float s = root()->scale();
                const vec2 old = shift_;
                setPosition(vec2{ grabPos_.x + (at.x - grabAt_.x) / s, grabPos_.y + (at.y - grabAt_.y) / s });
                pos_ = position();   // 보이는 자리(부모 안으로 자른 것)를 기억
                moved_ = moved_ || shift_.x != old.x || shift_.y != old.y;
            }
            if (event.type == EventType::POINTER_UP || event.type == EventType::POINTER_CANCEL) {
                dragging_ = false;
                if (bar_) { bar_->removeClass("dragging"); }
                if (moved_) {
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
            }
        }
        return pointer || event.type == EventType::WHEEL;
    }
}
