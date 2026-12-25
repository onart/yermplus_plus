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
        if (value_ != old) {
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = value_;
            emit(ev);
        }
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
                    if (value_ != old) {
                        Event ev;
                        ev.type = EventType::CHANGE;
                        ev.value = value_;
                        emit(ev);
                    }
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

    bool Dropdown::onEvent(const Event& event) {
        if (list_) {
            if (event.type == EventType::CLICK && event.target && event.target->parent() == list_) {
                uint32_t index = 0;
                while (list_->child(index) != event.target) { ++index; }
                if (optionOff_[index]) { return true; }   // 끈 항목(기초 성분은 끈 동안 누름이 없지만 코드로 온 CLICK 도 막음)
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

    void TextField::pasteText(StringView s) {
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
        if (!enabled() || !comp_.empty() || !replaceSelection(in.data(), in.size())) { return; }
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

namespace yr::ui {

    // ---- TextArea(spec-48 ME) ----

    // 칸 둘을 쓰는 글자(동아시아 넓은 글자 — 한글 자모·음절, CJK, 전각, 그림 글자). 오름차순 [처음, 끝].
    static constexpr char32_t TEXT_AREA_WIDE[][2] = {
        { 0x1100, 0x115F }, { 0x2E80, 0x303E }, { 0x3041, 0x33FF }, { 0x3400, 0x4DBF }, { 0x4E00, 0x9FFF }, { 0xA000, 0xA4CF },
        { 0xA960, 0xA97F }, { 0xAC00, 0xD7A3 }, { 0xF900, 0xFAFF }, { 0xFE30, 0xFE4F }, { 0xFF00, 0xFF60 }, { 0xFFE0, 0xFFE6 },
        { 0x1F300, 0x1F64F }, { 0x1F900, 0x1F9FF }, { 0x20000, 0x3FFFD },
    };

    StringView TextArea::text() const {
        if (!textValid_) {
            text_.clear();
            for (size_t l = 0; l < lines_.size(); ++l) {
                if (l) { text_.pushBack('\n'); }
                for (char32_t c : lines_[l]) {
                    if (c < 0x80) { text_.pushBack(char(c)); }
                    else if (c < 0x800) { text_.pushBack(char(0xC0 | (c >> 6))); text_.pushBack(char(0x80 | (c & 0x3F))); }
                    else if (c < 0x10000) {
                        text_.pushBack(char(0xE0 | (c >> 12))); text_.pushBack(char(0x80 | ((c >> 6) & 0x3F))); text_.pushBack(char(0x80 | (c & 0x3F)));
                    }
                    else {
                        text_.pushBack(char(0xF0 | (c >> 18))); text_.pushBack(char(0x80 | ((c >> 12) & 0x3F)));
                        text_.pushBack(char(0x80 | ((c >> 6) & 0x3F))); text_.pushBack(char(0x80 | (c & 0x3F)));
                    }
                }
            }
            textValid_ = true;
        }
        return text_;
    }

    const Array<char32_t>& TextArea::line(uint32_t i) const noexcept {
        static const Array<char32_t> none;
        return i < lines_.size() ? lines_[i] : none;
    }

    void TextArea::setCaret(TextPosition pos, bool extend) {
        pos.line = yr::min(pos.line, uint32_t(lines_.size() - 1));
        pos.column = yr::min(pos.column, uint32_t(lines_[pos.line].size()));
        caret_ = pos;
        if (!extend) { anchor_ = pos; }
        hasPreferred_ = false;
        if (!undo_.empty()) { undo_.back().typing = false; }
        keepCaretVisible();
        markDrawDirty();
    }

    bool TextArea::undo() {
        if (undo_.empty()) { return false; }
        Edit e = static_cast<Edit&&>(undo_.back());
        undo_.popBack();
        TextPosition b = e.at;   // 넣은 글의 끝
        for (char32_t c : e.inserted) {
            if (c == '\n') { ++b.line; b.column = 0; }
            else { ++b.column; }
        }
        comp_.clear();
        compCursor_ = 0;
        replace(e.at, b, e.removed.data(), e.removed.size(), Record::NONE);
        caret_ = e.caretBefore;
        anchor_ = e.anchorBefore;
        e.typing = false;
        redo_.pushBack(static_cast<Edit&&>(e));
        keepCaretVisible();
        return true;
    }

    bool TextArea::redo() {
        if (redo_.empty()) { return false; }
        Edit e = static_cast<Edit&&>(redo_.back());
        redo_.popBack();
        TextPosition b = e.at;   // 지운 글의 끝
        for (char32_t c : e.removed) {
            if (c == '\n') { ++b.line; b.column = 0; }
            else { ++b.column; }
        }
        comp_.clear();
        compCursor_ = 0;
        replace(e.at, b, e.inserted.data(), e.inserted.size(), Record::NONE);
        caret_ = e.caretAfter;
        anchor_ = e.anchorAfter;
        undo_.pushBack(static_cast<Edit&&>(e));
        keepCaretVisible();
        return true;
    }

    void TextArea::setMarks(const TextMark* marks, size_t count) {
        size_t total = 0;
        for (size_t i = 0; i < count; ++i) { total += marks[i].message.size(); }
        markText_.clear();
        markText_.reserve(total);
        for (size_t i = 0; i < count; ++i) { markText_.append(marks[i].message.data(), marks[i].message.size()); }
        marks_.assign(marks, count);
        size_t at = 0;
        for (TextMark& mk : marks_) {
            const size_t n = mk.message.size();
            mk.message = StringView(markText_.data() + at, n);
            at += n;
        }
        markDrawDirty();
    }

    const TextMark* TextArea::markAt(uint32_t line) const noexcept {
        for (const TextMark& mk : marks_) {
            if (mk.line == line) { return &mk; }
        }
        return nullptr;
    }

    void TextArea::setSyntax(const SyntaxTable* table) {
        syntax_ = table;
        lineStates_.clear();   // 그리기가 처음부터 다시 읽음
        markDrawDirty();
    }

    void TextArea::setScroll(float x, float y) {
        scrollX_ = yr::max(0.0f, x);
        scrollY_ = yr::max(0.0f, y);
        Place p;
        place(&p);   // 범위로 자름
        markDrawDirty();
    }

    bool TextArea::replace(TextPosition a, TextPosition b, const char32_t* chars, size_t count, Record record) {
        if (b.line < a.line || (b.line == a.line && b.column < a.column)) {
            const TextPosition t = a;
            a = b;
            b = t;
        }
        if (a.line == b.line && a.column == b.column && count == 0) { return false; }
        // 지울 글(되돌리기용)
        Array<char32_t> removed;
        for (uint32_t l = a.line; l <= b.line; ++l) {
            const Array<char32_t>& src = lines_[l];
            const uint32_t from = l == a.line ? a.column : 0, to = l == b.line ? b.column : uint32_t(src.size());
            removed.insert(removed.end(), src.data() + from, src.data() + to);
            if (l != b.line) { removed.pushBack(U'\n'); }
        }
        // 줄 고치기: a 앞 + 넣을 글 + b 뒤
        Array<char32_t> tail;
        tail.assign(lines_[b.line].data() + b.column, lines_[b.line].size() - b.column);
        lines_[a.line].erase(lines_[a.line].begin() + a.column, lines_[a.line].end());
        if (b.line > a.line) { lines_.erase(lines_.begin() + a.line + 1, lines_.begin() + b.line + 1); }
        const bool states = lineStates_.size() == lines_.size() + (b.line - a.line);   // 색칠 상태가 줄과 맞물려 있으면 같이 고침
        if (states && b.line > a.line) { lineStates_.erase(lineStates_.begin() + a.line + 1, lineStates_.begin() + b.line + 1); }
        uint32_t l = a.line;
        size_t start = 0;
        for (size_t i = 0; i <= count; ++i) {
            if (i < count && chars[i] != U'\n') { continue; }
            lines_[l].insert(lines_[l].end(), chars + start, chars + i);
            if (i == count) { break; }
            lines_.insert(lines_.begin() + l + 1, Array<char32_t>());
            if (states) { lineStates_.insert(lineStates_.begin() + l + 1, uint8_t(0)); }
            ++l;
            start = i + 1;
        }
        const TextPosition end{ l, uint32_t(lines_[l].size()) };
        // 표식(ME5): b 뒤 줄은 줄 수가 바뀐 만큼 옮김. a~b 사이에서 통째로 지워진 줄(a 뒤 ~ b 앞, b 줄은 남는 글이 없을 때,
        // 여러 줄에 걸쳐 열 0 부터 지운 a 줄)은 지움.
        // b 줄의 남은 글은 줄 l 로 감. a 줄을 머리(열 0)부터 고쳐 a 줄의 글이 모두 l 로 내려가면 표식도 l 로.
        if (!marks_.empty()) {
            uint32_t kept = 0;
            for (uint32_t i = 0; i < marks_.size(); ++i) {
                TextMark mk = marks_[i];
                if (mk.line > b.line) { mk.line = uint32_t(int64_t(mk.line) + int64_t(l) - int64_t(b.line)); }
                else if (mk.line == b.line && b.line > a.line) {
                    if (tail.empty()) { continue; }
                    mk.line = l;
                }
                else if (mk.line > a.line && mk.line < b.line) { continue; }
                else if (mk.line == a.line && b.line > a.line && a.column == 0) { continue; }   // a 줄 글이 머리부터 모두 지워짐
                else if (mk.line == a.line && a.line == b.line && a.column == 0 && !tail.empty()) { mk.line = l; }
                marks_[kept++] = mk;
            }
            marks_.resize(kept);
        }
        // 색칠: a.line 부터 다시 읽음. 앞에 남은 범위의 끝은 줄 수가 바뀐 만큼 옮김.
        if (syntaxDirty_) {
            const int64_t moved = syntaxTo_ > b.line ? int64_t(syntaxTo_) + int64_t(l) - int64_t(b.line) : int64_t(syntaxTo_);
            syntaxFrom_ = yr::min(syntaxFrom_, a.line);
            syntaxTo_ = uint32_t(yr::max(moved, int64_t(l)));
        }
        else {
            syntaxFrom_ = a.line;
            syntaxTo_ = l;
            syntaxDirty_ = true;
        }
        if (!states) { lineStates_.clear(); }   // 맞물리지 않았으면 그리기가 처음부터 다시 만듦
        lines_[l].insert(lines_[l].end(), tail.begin(), tail.end());
        // 되돌리기 기록
        if (record != Record::NONE) {
            bool merged = false;
            const bool oneChar = count == 1 && removed.empty() && chars[0] != U'\n';
            if (record == Record::TYPING && oneChar && !undo_.empty()) {
                Edit& last = undo_.back();
                const bool space = chars[0] == U' ' || chars[0] == U'\t';
                const bool lastSpace = !last.inserted.empty() && (last.inserted.back() == U' ' || last.inserted.back() == U'\t');
                if (last.typing && last.caretAfter.line == a.line && last.caretAfter.column == a.column && (space || !lastSpace)) {
                    last.inserted.pushBack(chars[0]);
                    last.caretAfter = last.anchorAfter = end;
                    merged = true;
                }
            }
            if (!merged && undoLimit_ > 0) {
                Edit e;
                e.at = a;
                e.removed.swap(removed);
                e.inserted.assign(chars, count);
                e.caretBefore = caret_;
                e.anchorBefore = anchor_;
                e.caretAfter = e.anchorAfter = end;
                e.typing = record == Record::TYPING && oneChar;
                if (!undo_.empty()) { undo_.back().typing = false; }
                undo_.pushBack(static_cast<Edit&&>(e));
                if (undo_.size() > undoLimit_) { undo_.erase(undo_.begin()); }
            }
            if (undoLimit_ == 0) { undo_.clear(); }
            redo_.clear();
        }
        caret_ = anchor_ = end;
        textValid_ = false;
        maxCellsValid_ = false;
        hasPreferred_ = false;
        markDrawDirty();
        return true;
    }

    bool TextArea::place(Place* out) const {
        const Root* r = root();
        if (!r || fontCount_ == 0 || !fonts_[0]) { return false; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        Place p;
        p.x = rc.x + pd.left * s;
        p.y = rc.y + pd.top * s;
        float w = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), h = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        // 굽기: SDF 는 요청 크기, 비트맵은 첫 글꼴의 구운 크기 가운데 가장 가까운 것(같으면 큰 쪽)
        const float px = fontSize_ * s;
        p.size = px;
        if (sdf_) {
            for (uint32_t i = 0; i < fontCount_; ++i) { p.strikes[i] = fonts_[i] ? fonts_[i]->findStrike(FontStrikeMode::SDF, px) : FONT_NO_STRIKE; }
        }
        else {
            float best = -1;
            for (uint32_t i = 0; i < fonts_[0]->strikeCount(); ++i) {
                const FontStrike& st = fonts_[0]->strike(i);
                if (st.mode != FontStrikeMode::BITMAP) { continue; }
                const float d = std::fabs(st.emPixels - px);
                if (best < 0 || d < best || (d == best && st.emPixels > p.size)) {
                    best = d;
                    p.size = st.emPixels;
                }
            }
            for (uint32_t i = 0; i < fontCount_; ++i) { p.strikes[i] = fonts_[i] ? fonts_[i]->findStrike(FontStrikeMode::BITMAP, p.size) : FONT_NO_STRIKE; }
        }
        if (p.strikes[0] == FONT_NO_STRIKE) { return false; }
        // 칸·줄: 첫 글꼴(고정폭)의 'M' 전진폭과 줄 높이
        const Font& f = *fonts_[0];
        const float k = p.size / float(f.unitsPerEm());
        const uint32_t g = f.glyphIndex(U'M');
        p.cell = g == FONT_NO_GLYPH ? p.size * 0.6f : float(f.glyph(g).advance) * k;
        p.ascent = float(f.ascent()) * k;
        p.lineHeight = float(f.ascent() - f.descent() + f.lineGap()) * k * options_.lineSpacing;
        if (!sdf_) {
            p.x = std::round(p.x);
            p.y = std::round(p.y);
            p.cell = std::round(p.cell);
            p.ascent = std::round(p.ascent);
            p.lineHeight = std::round(p.lineHeight);
        }
        if (!(p.cell > 0) || !(p.lineHeight > 0)) { return false; }
        // 여백: 표식 한 칸 + 줄 번호 자릿수(최소 2) + 띄움 한 칸
        p.gutterX = p.x;
        if (lineNumbers_) {
            uint32_t d = 1;
            for (size_t n = lines_.size(); n >= 10; n /= 10) { ++d; }
            p.digits = yr::max(2u, d);
            p.gutter = yr::min(w, float(p.digits + 2) * p.cell);
            p.x += p.gutter;
            w -= p.gutter;
        }
        // 내용 크기(끝 캐럿 자리로 한 칸 더)와 막대
        if (!maxCellsValid_) {
            maxCells_ = 0;
            for (uint32_t l = 0; l < lines_.size(); ++l) { maxCells_ = yr::max(maxCells_, cellOf(l, uint32_t(lines_[l].size()))); }
            maxCellsValid_ = true;
        }
        // 조합 중 글은 캐럿 줄을 그만큼 늘림(줄 끝에서 조합하면 그 칸까지 스크롤되게)
        uint32_t compCells = 0;
        for (char32_t c : comp_) {
            uint32_t cw = 1;
            if (c >= 0x1100) {
                for (const auto& range : TEXT_AREA_WIDE) {
                    if (c < range[0]) { break; }
                    if (c <= range[1]) { cw = 2; break; }
                }
            }
            compCells += cw;
        }
        const uint32_t caretLineCells = compCells ? cellOf(caret_.line, uint32_t(lines_[caret_.line].size())) + compCells : 0;
        p.contentWidth = float(yr::max(maxCells_, caretLineCells) + 1) * p.cell;
        p.contentHeight = float(lines_.size()) * p.lineHeight;
        p.bar = yr::max(1.0f, std::round(scrollbarWidth_ * s));
        p.vbar = p.contentHeight > h;
        p.hbar = p.contentWidth > w - (p.vbar ? p.bar : 0.0f);
        if (p.hbar && !p.vbar) { p.vbar = p.contentHeight > h - p.bar; }
        if (p.vbar) { w = yr::max(0.0f, w - p.bar); }
        if (p.hbar) { h = yr::max(0.0f, h - p.bar); }
        p.width = w;
        p.height = h;
        scrollX_ = yr::max(0.0f, yr::min(scrollX_, p.contentWidth - w));
        scrollY_ = yr::max(0.0f, yr::min(scrollY_, p.contentHeight - h));
        if (!sdf_) {
            scrollX_ = std::round(scrollX_);
            scrollY_ = std::round(scrollY_);
        }
        *out = p;
        return true;
    }

    uint32_t TextArea::cellOf(uint32_t line, uint32_t column) const {
        if (line >= lines_.size()) { return 0; }
        const Array<char32_t>& ln = lines_[line];
        const uint32_t n = yr::min(column, uint32_t(ln.size()));
        const uint32_t tab = yr::max(1u, tabSize_);
        uint32_t cell = 0;
        for (uint32_t i = 0; i < n; ++i) {
            const char32_t c = ln[i];
            uint32_t w = 1;
            if (c == U'\t') { w = tab - cell % tab; }
            else if (c >= 0x1100) {
                for (const auto& range : TEXT_AREA_WIDE) {
                    if (c < range[0]) { break; }
                    if (c <= range[1]) { w = 2; break; }
                }
            }
            cell += w;
        }
        return cell;
    }

    uint32_t TextArea::columnAt(uint32_t line, float cells) const {
        if (line >= lines_.size()) { return 0; }
        const Array<char32_t>& ln = lines_[line];
        const uint32_t tab = yr::max(1u, tabSize_);
        uint32_t cell = 0;
        for (uint32_t i = 0; i < ln.size(); ++i) {
            const char32_t c = ln[i];
            uint32_t w = 1;
            if (c == U'\t') { w = tab - cell % tab; }
            else if (c >= 0x1100) {
                for (const auto& range : TEXT_AREA_WIDE) {
                    if (c < range[0]) { break; }
                    if (c <= range[1]) { w = 2; break; }
                }
            }
            if (cells < float(cell) + float(w) * 0.5f) { return i; }
            cell += w;
        }
        return uint32_t(ln.size());
    }

    void TextArea::keepCaretVisible() {
        Place p;
        if (!place(&p)) { return; }
        uint32_t cc = cellOf(caret_.line, caret_.column);
        for (uint32_t i = 0; i < compCursor_ && i < comp_.size(); ++i) {
            const char32_t c = comp_[i];
            uint32_t w = 1;
            if (c >= 0x1100) {
                for (const auto& range : TEXT_AREA_WIDE) {
                    if (c < range[0]) { break; }
                    if (c <= range[1]) { w = 2; break; }
                }
            }
            cc += w;
        }
        const float cx = float(cc) * p.cell, cy = float(caret_.line) * p.lineHeight;
        if (cx + p.cell > scrollX_ + p.width) { scrollX_ = cx + p.cell - p.width; }
        if (cx < scrollX_) { scrollX_ = cx; }
        if (cy + p.lineHeight > scrollY_ + p.height) { scrollY_ = cy + p.lineHeight - p.height; }
        if (cy < scrollY_) { scrollY_ = cy; }
        place(&p);   // 범위로 자름
        markDrawDirty();
    }

    void TextArea::onPropertiesResolved() {
        bool found = false;
        const StringView raw = property("text", &found);
        if (raw != valueText_ || !followed_) {
            followed_ = true;
            valueText_.assign(raw.data(), raw.size());
            // 처음 글: "@키" 를 풀고 UTF-8 → 코드 포인트. 줄바꿈은 \n·\r\n·\r, 탭은 그대로, 그 밖의 제어 문자·틀린 바이트는 버림.
            const StringView s = found ? resolveText(raw) : StringView();
            lines_.clear();
            lines_.emplaceBack();
            bool cr = false;
            for (size_t i = 0; i < s.size();) {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                const int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
                if (len == 0 || i + size_t(len) > s.size()) { ++i; cr = false; continue; }
                char32_t u = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
                bool ok = true;
                for (int k = 1; k < len; ++k) {
                    ok = ok && (static_cast<unsigned char>(s[i + size_t(k)]) & 0xC0) == 0x80;
                    u = (u << 6) | (static_cast<unsigned char>(s[i + size_t(k)]) & 0x3F);
                }
                i += size_t(len);
                const bool lf = u == U'\n' && cr;   // \r\n 의 \n 은 이미 나눔
                cr = u == U'\r';
                if (lf) { continue; }
                if (u == U'\n' || u == U'\r') {
                    lines_.emplaceBack();
                    continue;
                }
                if (!ok || (u < 0x20 && u != U'\t') || (u >= 0x7F && u <= 0x9F) || (u >= 0xD800 && u <= 0xDFFF) || u > 0x10FFFF) { continue; }
                lines_.back().pushBack(u);
            }
            caret_ = anchor_ = TextPosition{};
            comp_.clear();
            compCursor_ = 0;
            undo_.clear();
            redo_.clear();
            scrollX_ = scrollY_ = 0;
            hasPreferred_ = false;
            textValid_ = false;
            maxCellsValid_ = false;
            lineStates_.clear();
            marks_.clear();   // 글을 통째로 바꾸면 표식도 비움
            markText_.clear();
            markDrawDirty();
        }
        Text::onPropertiesResolved();
        tabSize_ = 4;
        insertSpaces_ = true;
        undoLimit_ = 1000;
        hasCaretColor_ = false;
        selectionColor_ = 0x80CC6633u;
        scrollbarColor_ = 0x60FFFFFFu;
        scrollbarWidth_ = 6;
        maxCellsValid_ = false;   // 탭 폭이 바뀌었을 수 있음
        // 색칠 표: 속성 글이 바뀔 때만 따름(코드의 setSyntax 가 앞섬)
        {
            const StringView v = property("syntax", &found);
            const StringView now = found ? v : StringView();
            if (now != syntaxName_) {
                syntaxName_.assign(now.data(), now.size());
                syntax_ = now.empty() ? nullptr : findSyntax(now);
                if (!now.empty() && !syntax_) { LOGWITH("ui: bad value", type(), id(), "syntax", now); }
                lineStates_.clear();
            }
        }
        // 여백
        lineNumbers_ = true;
        hasGutterColor_ = false;
        gutterBackground_ = 0;
        for (const char* name : { "line-numbers", "gutter-color", "gutter-background" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            if (n == "line-numbers") {
                if (v == "true") { lineNumbers_ = true; }
                else if (v == "false") { lineNumbers_ = false; }
                else { bad = true; }
            }
            else {
                float c[4];
                if (Values::parseColor(v, c)) {
                    uint32_t rgba = 0;
                    for (int i = 0; i < 4; ++i) { rgba |= uint32_t(std::lround(c[i] * 255.0f)) << (8 * i); }
                    if (n == "gutter-color") {
                        gutterColor_ = rgba;
                        hasGutterColor_ = true;
                    }
                    else { gutterBackground_ = rgba; }
                }
                else { bad = true; }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        // 종류별 색(없으면 text-color)
        {
            static const char* const NAMES[SYNTAX_KIND_COUNT] = { nullptr, "syntax-keyword", "syntax-type", "syntax-builtin", "syntax-number",
                                                                  "syntax-string", "syntax-comment", "syntax-preprocessor", "syntax-operator" };
            hasSyntaxColor_ = 0;
            for (uint32_t k = 1; k < SYNTAX_KIND_COUNT; ++k) {
                const StringView v = property(NAMES[k], &found);
                if (!found) { continue; }
                float c[4];
                if (!Values::parseColor(v, c)) {
                    LOGWITH("ui: bad value", type(), id(), NAMES[k], v);
                    continue;
                }
                uint32_t rgba = 0;
                for (int i = 0; i < 4; ++i) { rgba |= uint32_t(std::lround(c[i] * 255.0f)) << (8 * i); }
                syntaxColors_[k] = rgba;
                hasSyntaxColor_ |= 1u << k;
            }
        }
        for (const char* name : { "tab-size", "insert-spaces", "undo-limit", "caret-color", "selection-color", "scrollbar-color", "scrollbar-width" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "tab-size" || n == "undo-limit") {
                if (Values::parseFloat(v, &f) && f >= (n == "tab-size" ? 1.0f : 0.0f) && f <= 1e6f && f == std::floor(f)) {
                    (n == "tab-size" ? tabSize_ : undoLimit_) = uint32_t(f);
                }
                else { bad = true; }
            }
            else if (n == "insert-spaces") {
                if (v == "true") { insertSpaces_ = true; }
                else if (v == "false") { insertSpaces_ = false; }
                else { bad = true; }
            }
            else if (n == "scrollbar-width") {
                if (Values::parseFloat(v, &f) && f >= 0) { scrollbarWidth_ = f; }
                else { bad = true; }
            }
            else {
                float c[4];
                if (Values::parseColor(v, c)) {
                    uint32_t rgba = 0;
                    for (int k = 0; k < 4; ++k) { rgba |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                    if (n == "caret-color") {
                        caretColor_ = rgba;
                        hasCaretColor_ = true;
                    }
                    else if (n == "selection-color") { selectionColor_ = rgba; }
                    else { scrollbarColor_ = rgba; }
                }
                else { bad = true; }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        while (undo_.size() > undoLimit_) { undo_.erase(undo_.begin()); }
    }

    void TextArea::measureContent(float, float, float* width, float* height) {
        // 크기는 width·height 로 정합니다(글로 늘지 않음 — 긴 글은 스크롤).
        *width = 0;
        *height = 0;
    }

    Rect TextArea::caretRect() const {
        Place p;
        if (!place(&p)) { return Rect{ rect().x, rect().y, 1, rect().height }; }
        uint32_t cc = cellOf(caret_.line, caret_.column);
        for (uint32_t i = 0; i < compCursor_ && i < comp_.size(); ++i) {
            const char32_t c = comp_[i];
            uint32_t w = 1;
            if (c >= 0x1100) {
                for (const auto& range : TEXT_AREA_WIDE) {
                    if (c < range[0]) { break; }
                    if (c <= range[1]) { w = 2; break; }
                }
            }
            cc += w;
        }
        return Rect{ p.x + float(cc) * p.cell - scrollX_, p.y + float(caret_.line) * p.lineHeight - scrollY_, yr::max(1.0f, std::round(root()->scale())), p.lineHeight };
    }

    void TextArea::drawContent(DrawList* list) const {
        Place p;
        if (!place(&p)) { return; }
        const Root* r = root();
        const float thin = yr::max(1.0f, std::round(r->scale()));
        const Rect box{ p.x, p.y, p.width, p.height };
        if (!(box.width > 0) || !(box.height > 0)) { return; }
        const uint32_t lastLine = uint32_t(lines_.size() - 1);
        const uint32_t first = yr::min(lastLine, uint32_t(scrollY_ / p.lineHeight));
        const uint32_t last = yr::min(lastLine, uint32_t((scrollY_ + p.height) / p.lineHeight));
        const bool caretFirst = caret_.line < anchor_.line || (caret_.line == anchor_.line && caret_.column < anchor_.column);
        const TextPosition lo = caretFirst ? caret_ : anchor_, hi = caretFirst ? anchor_ : caret_;
        const bool sel = lo.line != hi.line || lo.column != hi.column;
        const float left = p.x - scrollX_;
        const uint32_t tab = yr::max(1u, tabSize_);
        // 색칠 끝 상태: 줄과 맞물리지 않았으면 처음부터. 다시 읽을 첫 줄부터 보이는 마지막 줄까지 읽되, 편집이 닿은 줄을 지나 끝 상태가
        // 전과 같아지면 멈춤(아래는 그대로 맞음). 보이는 줄이 먼저 끝나면 그다음 줄부터 남겨 둠.
        if (syntax_) {
            if (lineStates_.size() != lines_.size()) {
                lineStates_.assign(lines_.size(), uint8_t(0xFF));   // 어느 상태와도 다름 — 끝까지 읽게
                syntaxFrom_ = 0;
                syntaxTo_ = lastLine;
                syntaxDirty_ = true;
            }
            if (syntaxDirty_ && syntaxFrom_ <= last) {
                bool done = true;
                for (uint32_t l = syntaxFrom_; l < lines_.size(); ++l) {
                    const Array<char32_t>& ln = lines_[l];
                    kinds_.resize(ln.size());
                    const uint8_t s = lexSyntaxLine(*syntax_, ln.data(), ln.size(), l ? lineStates_[l - 1] : uint8_t(0), kinds_.data());
                    const bool same = s == lineStates_[l];
                    lineStates_[l] = s;
                    if (l >= syntaxTo_ && same) { break; }
                    if (l == last && l + 1 < lines_.size()) {
                        syntaxFrom_ = l + 1;   // 보이지 않는 아래는 다음에(그 줄은 끝 상태가 같아도 한 번은 읽음)
                        syntaxTo_ = yr::max(syntaxTo_, l + 1);
                        done = false;
                        break;
                    }
                }
                if (done) { syntaxDirty_ = false; }
            }
        }
        // 여백: 배경, 표식 막대(왼쪽 한 칸), 줄 번호(오른쪽 맞춤, 띄움 한 칸 앞에서 끝남). 세로로만 스크롤.
        if (p.gutter > 0) {
            const Rect gbox{ p.gutterX, p.y, p.gutter, p.height };
            if (gutterBackground_) {
                Quad q;
                q.rect = gbox;
                q.color = gutterBackground_;
                list->add(*this, q);
            }
            for (const TextMark& mk : marks_) {
                if (!mk.gutterColor || mk.line < first || mk.line > last) { continue; }
                const float top = p.y + float(mk.line) * p.lineHeight - scrollY_;
                const float y0 = yr::max(gbox.y, top), y1 = yr::min(gbox.y + gbox.height, top + p.lineHeight);
                if (!(y1 > y0)) { continue; }
                Quad q;
                q.rect = Rect{ p.gutterX, y0, yr::min(p.cell, p.gutter), y1 - y0 };
                q.color = mk.gutterColor;
                list->add(*this, q);
            }
            const uint32_t numberColor = hasGutterColor_ ? gutterColor_ : (color_ & 0x00FFFFFFu) | (((color_ >> 24) / 2) << 24);
            const Font& font = *fonts_[0];
            for (uint32_t l = first; l <= last; ++l) {
                const float top = p.y + float(l) * p.lineHeight - scrollY_;
                float x = p.gutterX + float(p.digits + 1) * p.cell;
                for (uint32_t n = l + 1; n > 0; n /= 10) {
                    x -= p.cell;
                    const uint32_t g = font.glyphIndex(char32_t(U'0' + n % 10));
                    if (g != FONT_NO_GLYPH) { list->addGlyph(*this, font, p.strikes[0], g, x, top + p.ascent, p.size, numberColor, &gbox); }
                }
            }
        }
        for (uint32_t l = first; l <= last; ++l) {
            const float top = p.y + float(l) * p.lineHeight - scrollY_;
            const Array<char32_t>& ln = lines_[l];
            // 표식 줄 배경(선택 뒤)
            for (const TextMark& mk : marks_) {
                if (mk.line != l || !mk.lineColor) { continue; }
                const float y0 = yr::max(box.y, top), y1 = yr::min(box.y + box.height, top + p.lineHeight);
                if (!(y1 > y0)) { continue; }
                Quad q;
                q.rect = Rect{ box.x, y0, box.width, y1 - y0 };
                q.color = mk.lineColor;
                list->add(*this, q);
            }
            // 선택(글 뒤). 선택이 줄을 넘으면 줄 끝에 한 칸(줄바꿈)을 더 칠함.
            if (sel && l >= lo.line && l <= hi.line) {
                const uint32_t c0 = l == lo.line ? cellOf(l, lo.column) : 0;
                const uint32_t c1 = l == hi.line ? cellOf(l, hi.column) : cellOf(l, uint32_t(ln.size())) + 1;
                const float x0 = yr::max(box.x, left + float(c0) * p.cell), x1 = yr::min(box.x + box.width, left + float(c1) * p.cell);
                const float y0 = yr::max(box.y, top), y1 = yr::min(box.y + box.height, top + p.lineHeight);
                if (x1 > x0 && y1 > y0) {
                    Quad q;
                    q.rect = Rect{ x0, y0, x1 - x0, y1 - y0 };
                    q.color = selectionColor_;
                    list->add(*this, q);
                }
            }
            // 색칠 종류(보이는 줄만 — 앞 줄 끝 상태에서 읽음)
            if (syntax_) {
                kinds_.resize(ln.size());
                lexSyntaxLine(*syntax_, ln.data(), ln.size(), l ? lineStates_[l - 1] : uint8_t(0), kinds_.data());
            }
            // 글자. 조합 중 글은 캐럿 자리에 끼워 보이고(뒤 글자는 그만큼 밀림) 밑줄을 긋습니다.
            const uint32_t m = l == caret_.line ? uint32_t(comp_.size()) : 0u;
            const uint32_t total = uint32_t(ln.size()) + m;
            uint32_t cell = 0, compStart = 0, compEnd = 0;
            for (uint32_t k = 0; k < total; ++k) {
                const bool inComp = m && k >= caret_.column && k < caret_.column + m;
                const uint32_t at = k < caret_.column || !m ? k : k - m;   // 줄 안 자리(조합 글이 아니면)
                const char32_t c = inComp ? comp_[k - caret_.column] : ln[at];
                uint32_t ink = color_;
                if (syntax_ && !inComp) {
                    const uint32_t kind = uint32_t(kinds_[at]);
                    if (hasSyntaxColor_ & (1u << kind)) { ink = syntaxColors_[kind]; }
                }
                if (m && k == caret_.column) { compStart = cell; }
                uint32_t w = 1;
                if (c == U'\t') { w = tab - cell % tab; }
                else if (c >= 0x1100) {
                    for (const auto& range : TEXT_AREA_WIDE) {
                        if (c < range[0]) { break; }
                        if (c <= range[1]) { w = 2; break; }
                    }
                }
                const float x = left + float(cell) * p.cell;
                cell += w;
                if (inComp) { compEnd = cell; }
                if (x > box.x + box.width) {
                    if (m && k < caret_.column) { compStart = compEnd = 0; }   // 조합이 상자 밖
                    break;
                }
                if (c == U'\t' || c == U' ' || x + float(w) * p.cell < box.x) { continue; }
                // 글자를 가진 첫 글꼴(굽기가 있는 것). 대신 쓴 글꼴(한글 등)은 칸 가운데에.
                for (uint32_t fi = 0; fi < fontCount_; ++fi) {
                    if (!fonts_[fi] || p.strikes[fi] == FONT_NO_STRIKE) { continue; }
                    const Font& font = *fonts_[fi];
                    const uint32_t g = font.glyphIndex(c);
                    if (g == FONT_NO_GLYPH) { continue; }
                    const float adv = float(font.glyph(g).advance) * (p.size / float(font.unitsPerEm()));
                    const float pen = fi == 0 ? x : x + (float(w) * p.cell - adv) * 0.5f;
                    list->addGlyph(*this, font, p.strikes[fi], g, pen, top + p.ascent, p.size, ink, &box);
                    break;
                }
            }
            if (compEnd > compStart) {
                const float x0 = yr::max(box.x, left + float(compStart) * p.cell), x1 = yr::min(box.x + box.width, left + float(compEnd) * p.cell);
                const float y = top + p.ascent + thin;
                if (x1 > x0 && y >= box.y && y + thin <= box.y + box.height) {
                    Quad u;
                    u.rect = Rect{ x0, y, x1 - x0, thin };
                    u.color = color_;
                    list->add(*this, u);
                }
            }
        }
        // 캐럿(포커스 중)
        if (r->focus() == this) {
            const Rect c = caretRect();
            const float x0 = yr::max(box.x, c.x), x1 = yr::min(box.x + box.width, c.x + c.width);
            const float y0 = yr::max(box.y, c.y), y1 = yr::min(box.y + box.height, c.y + c.height);
            if (x1 > x0 && y1 > y0) {
                Quad q;
                q.rect = Rect{ x0, y0, x1 - x0, y1 - y0 };
                q.color = hasCaretColor_ ? caretColor_ : color_;
                list->add(*this, q);
            }
        }
        // 스크롤 막대(엄지만): 세로는 보기 상자 오른쪽, 가로는 아래
        if (p.vbar && p.contentHeight > p.height) {
            const float th = yr::max(p.bar * 2.0f, p.height * p.height / p.contentHeight);
            const float ty = p.y + (p.height - th) * (scrollY_ / (p.contentHeight - p.height));
            Quad q;
            q.rect = Rect{ p.x + p.width, ty, p.bar, th };
            q.color = scrollbarColor_;
            list->add(*this, q);
        }
        if (p.hbar && p.contentWidth > p.width) {
            const float tw = yr::max(p.bar * 2.0f, p.width * p.width / p.contentWidth);
            const float tx = p.x + (p.width - tw) * (scrollX_ / (p.contentWidth - p.width));
            Quad q;
            q.rect = Rect{ tx, p.y + p.height, tw, p.bar };
            q.color = scrollbarColor_;
            list->add(*this, q);
        }
    }

    void TextArea::pasteText(StringView s) {
        // UTF-8 → 코드 포인트. 줄바꿈은 \n·\r\n·\r, 탭은 그대로, 그 밖의 제어 문자·틀린 바이트는 버림.
        Array<char32_t> in;
        bool cr = false;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            const int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
            if (len == 0 || i + size_t(len) > s.size()) { ++i; cr = false; continue; }
            char32_t u = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
            bool ok = true;
            for (int k = 1; k < len; ++k) {
                ok = ok && (static_cast<unsigned char>(s[i + size_t(k)]) & 0xC0) == 0x80;
                u = (u << 6) | (static_cast<unsigned char>(s[i + size_t(k)]) & 0x3F);
            }
            i += size_t(len);
            const bool lf = u == U'\n' && cr;
            cr = u == U'\r';
            if (lf) { continue; }
            if (u == U'\r') { u = U'\n'; }
            if (!ok || (u < 0x20 && u != U'\t' && u != U'\n') || (u >= 0x7F && u <= 0x9F) || (u >= 0xD800 && u <= 0xDFFF) || u > 0x10FFFF) { continue; }
            in.pushBack(u);
        }
        if (!enabled() || !comp_.empty() || !replace(caret_, anchor_, in.data(), in.size(), Record::EDIT)) { return; }
        keepCaretVisible();
        Event ev;
        ev.type = EventType::CHANGE;
        emit(ev);
    }

    void TextArea::textContext(const char32_t** chars, size_t* count, uint32_t* anchor, uint32_t* caret) const {
        // IME 버퍼에는 캐럿 줄만(선택이 줄을 넘으면 캐럿 자리로 접음).
        const Array<char32_t>& ln = lines_[caret_.line];
        *chars = ln.data();
        *count = ln.size();
        *caret = caret_.column;
        *anchor = anchor_.line == caret_.line ? anchor_.column : caret_.column;
    }

    bool TextArea::onEvent(const Event& event) {
        const bool mine = event.target == this;
        // 낱말 글자: ASCII 영숫자·밑줄과 ASCII 밖 글자(한글 등)
        auto isWord = [](char32_t c) {
            return c == U'_' || (c >= U'0' && c <= U'9') || ((c | 0x20) >= U'a' && (c | 0x20) <= U'z') || c >= 0x80;
        };
        switch (event.type) {
            case EventType::FOCUS:
                markDrawDirty();
                return false;
            case EventType::BLUR: {
                pressing_ = false;
                dragBar_ = 0;
                shift_ = ctrl_ = false;
                if (!comp_.empty()) {
                    // 보이던 조합을 확정으로(플랫폼의 조합은 ui::Input 이 cancelComposition 으로 버림)
                    Array<char32_t> c;
                    c.swap(comp_);
                    compCursor_ = 0;
                    replace(caret_, anchor_, c.data(), c.size(), Record::EDIT);
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
                markDrawDirty();
                return false;
            }
            case EventType::TEXT: {
                if (!mine || !enabled()) { return false; }
                const char32_t c = event.codepoint;
                // Enter·Tab 은 KEY 로 받음(웹 숨긴 칸 등이 함께 보내는 제어 문자는 먹고 버림)
                if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) { return true; }
                comp_.clear();
                compCursor_ = 0;
                replace(caret_, anchor_, &c, 1, Record::TYPING);
                keepCaretVisible();
                Event ev;
                ev.type = EventType::CHANGE;
                emit(ev);
                return true;
            }
            case EventType::COMPOSE: {
                if (!mine || !enabled()) { return false; }
                bool changed = false;
                if (event.length && (caret_.line != anchor_.line || caret_.column != anchor_.column)) {
                    changed = replace(caret_, anchor_, nullptr, 0, Record::EDIT);   // 조합이 선택을 바꿈
                }
                comp_.assign(event.text, size_t(event.length));
                compCursor_ = event.cursor;
                keepCaretVisible();
                markDrawDirty();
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
                const uint32_t lastLine = uint32_t(lines_.size() - 1);
                const bool caretFirst = caret_.line < anchor_.line || (caret_.line == anchor_.line && caret_.column < anchor_.column);
                const TextPosition lo = caretFirst ? caret_ : anchor_, hi = caretFirst ? anchor_ : caret_;
                const bool sel = lo.line != hi.line || lo.column != hi.column;
                // 선택이 덮는 줄(끝이 줄 머리면 그 줄은 뺌)
                const uint32_t endLine = hi.line > lo.line && hi.column == 0 ? hi.line - 1 : hi.line;
                TextPosition c = caret_;
                bool moved = false, edited = false, keepPreferred = false;
                // 낱말 단위 앞·뒤 자리(Ctrl+방향·지우기): 공백을 건너고, 낱말이면 낱말 끝까지, 아니면 문장 부호 묶음 끝까지. 줄 끝에서는 줄을 넘음.
                TextPosition wordLeft = caret_, wordRight = caret_;
                if (ctrl_ && (k == Key::LEFT || k == Key::RIGHT || k == Key::BACKSPACE || k == Key::DEL)) {
                    const Array<char32_t>& ln = lines_[caret_.line];
                    uint32_t i = caret_.column;
                    if (i == 0) {
                        if (caret_.line > 0) { wordLeft = TextPosition{ caret_.line - 1, uint32_t(lines_[caret_.line - 1].size()) }; }
                    }
                    else {
                        while (i > 0 && (ln[i - 1] == U' ' || ln[i - 1] == U'\t')) { --i; }
                        if (i > 0 && isWord(ln[i - 1])) { while (i > 0 && isWord(ln[i - 1])) { --i; } }
                        else { while (i > 0 && ln[i - 1] != U' ' && ln[i - 1] != U'\t' && !isWord(ln[i - 1])) { --i; } }
                        wordLeft.column = i;
                    }
                    i = caret_.column;
                    const uint32_t n = uint32_t(ln.size());
                    if (i == n) {
                        if (caret_.line < lastLine) { wordRight = TextPosition{ caret_.line + 1, 0 }; }
                    }
                    else {
                        while (i < n && (ln[i] == U' ' || ln[i] == U'\t')) { ++i; }
                        if (i < n && isWord(ln[i])) { while (i < n && isWord(ln[i])) { ++i; } }
                        else { while (i < n && ln[i] != U' ' && ln[i] != U'\t' && !isWord(ln[i])) { ++i; } }
                        wordRight.column = i;
                    }
                }
                if (k == Key::LEFT || k == Key::RIGHT) {
                    if (!shift_ && sel) { c = k == Key::LEFT ? lo : hi; }   // 선택이 있으면 그 끝으로
                    else if (ctrl_) { c = k == Key::LEFT ? wordLeft : wordRight; }
                    else if (k == Key::LEFT) {
                        if (c.column > 0) { --c.column; }
                        else if (c.line > 0) { --c.line; c.column = uint32_t(lines_[c.line].size()); }
                    }
                    else {
                        if (c.column < lines_[c.line].size()) { ++c.column; }
                        else if (c.line < lastLine) { ++c.line; c.column = 0; }
                    }
                    moved = true;
                }
                else if (k == Key::UP || k == Key::DOWN || k == Key::PAGE_UP || k == Key::PAGE_DOWN) {
                    Place p;
                    const bool placed = place(&p);
                    if (ctrl_ && (k == Key::UP || k == Key::DOWN)) {
                        // Ctrl+위·아래: 캐럿은 두고 한 줄 스크롤
                        if (placed) { setScroll(scrollX_, scrollY_ + (k == Key::UP ? -p.lineHeight : p.lineHeight)); }
                        return true;
                    }
                    const uint32_t page = placed ? yr::max(1u, uint32_t(p.height / p.lineHeight) - 1u) : 10u;
                    const int64_t delta = k == Key::UP ? -1 : k == Key::DOWN ? 1 : k == Key::PAGE_UP ? -int64_t(page) : int64_t(page);
                    if (!hasPreferred_) {
                        preferredCell_ = float(cellOf(c.line, c.column));
                        hasPreferred_ = true;
                    }
                    const int64_t to = int64_t(c.line) + delta;
                    if (to < 0) { c = TextPosition{ 0, 0 }; }
                    else if (to > int64_t(lastLine)) { c = TextPosition{ lastLine, uint32_t(lines_[lastLine].size()) }; }
                    else {
                        c.line = uint32_t(to);
                        c.column = columnAt(c.line, preferredCell_);
                    }
                    if (placed && (k == Key::PAGE_UP || k == Key::PAGE_DOWN)) { scrollY_ = yr::max(0.0f, scrollY_ + float(delta) * p.lineHeight); }
                    keepPreferred = true;
                    moved = true;
                }
                else if (k == Key::HOME || k == Key::END) {
                    if (ctrl_) { c = k == Key::HOME ? TextPosition{ 0, 0 } : TextPosition{ lastLine, uint32_t(lines_[lastLine].size()) }; }
                    else if (k == Key::END) { c.column = uint32_t(lines_[c.line].size()); }
                    else {
                        // Home: 들여쓰기 끝 ↔ 줄 머리
                        const Array<char32_t>& ln = lines_[c.line];
                        uint32_t indent = 0;
                        while (indent < ln.size() && (ln[indent] == U' ' || ln[indent] == U'\t')) { ++indent; }
                        c.column = c.column == indent ? 0 : indent;
                    }
                    moved = true;
                }
                else if (k == Key::BACKSPACE || k == Key::DEL) {
                    TextPosition a = lo, b = hi;
                    if (!sel) {
                        if (k == Key::BACKSPACE) {
                            if (ctrl_) { a = wordLeft; }
                            else if (c.column > 0) {
                                // 들여쓰기 공백 안이면 앞 탭 멈춤까지
                                const Array<char32_t>& ln = lines_[c.line];
                                bool spaces = insertSpaces_;
                                for (uint32_t i = 0; i < c.column && spaces; ++i) { spaces = ln[i] == U' '; }
                                const uint32_t tab = yr::max(1u, tabSize_);
                                a.column = spaces ? ((c.column - 1) / tab) * tab : c.column - 1;
                            }
                            else if (c.line > 0) { a = TextPosition{ c.line - 1, uint32_t(lines_[c.line - 1].size()) }; }
                        }
                        else {
                            if (ctrl_) { b = wordRight; }
                            else if (c.column < lines_[c.line].size()) { b.column = c.column + 1; }
                            else if (c.line < lastLine) { b = TextPosition{ c.line + 1, 0 }; }
                        }
                    }
                    edited = replace(a, b, nullptr, 0, Record::EDIT);
                }
                else if (k == Key::ENTER || k == Key::NUMPAD_ENTER) {
                    // 줄바꿈 + 줄의 들여쓰기(캐럿 앞까지)
                    Array<char32_t> in;
                    in.pushBack(U'\n');
                    const Array<char32_t>& ln = lines_[lo.line];
                    for (uint32_t i = 0; i < lo.column && (ln[i] == U' ' || ln[i] == U'\t'); ++i) { in.pushBack(ln[i]); }
                    edited = replace(lo, hi, in.data(), in.size(), Record::EDIT);
                }
                else if (k == Key::TAB) {
                    const uint32_t tab = yr::max(1u, tabSize_);
                    if (shift_ || (sel && lo.line != hi.line)) {
                        // 줄 묶음 들여쓰기(Tab)·내어쓰기(Shift+Tab): 덮는 줄을 통째로 바꾸어 되돌리기 하나로
                        Array<char32_t> in;
                        int64_t firstDelta = 0, lastDelta = 0;
                        for (uint32_t l = lo.line; l <= endLine; ++l) {
                            if (l > lo.line) { in.pushBack(U'\n'); }
                            const Array<char32_t>& ln = lines_[l];
                            int64_t d = 0;
                            uint32_t from = 0;
                            if (shift_) {
                                if (!ln.empty() && ln[0] == U'\t') { from = 1; }
                                else { while (from < tab && from < ln.size() && ln[from] == U' ') { ++from; } }
                                d = -int64_t(from);
                            }
                            else if (!ln.empty()) {
                                if (insertSpaces_) { for (uint32_t i = 0; i < tab; ++i) { in.pushBack(U' '); } d = tab; }
                                else { in.pushBack(U'\t'); d = 1; }
                            }
                            in.insert(in.end(), ln.data() + from, ln.data() + ln.size());
                            if (l == lo.line) { firstDelta = d; }
                            if (l == endLine) { lastDelta = d; }
                        }
                        const TextPosition oldCaret = caret_, oldAnchor = anchor_;
                        edited = replace(TextPosition{ lo.line, 0 }, TextPosition{ endLine, uint32_t(lines_[endLine].size()) }, in.data(), in.size(), Record::EDIT);
                        // 선택(캐럿·anchor)을 줄마다 바뀐 만큼 옮김
                        for (TextPosition* q : { &caret_, &anchor_ }) {
                            const TextPosition o = q == &caret_ ? oldCaret : oldAnchor;
                            const int64_t d = o.line == lo.line ? firstDelta : o.line == endLine ? lastDelta : 0;
                            const int64_t col = o.line >= lo.line && o.line <= endLine ? int64_t(o.column) + d : int64_t(o.column);
                            q->line = o.line;
                            q->column = uint32_t(yr::max(int64_t(0), yr::min(col, int64_t(lines_[o.line].size()))));
                        }
                        if (edited && !undo_.empty()) {
                            undo_.back().caretAfter = caret_;
                            undo_.back().anchorAfter = anchor_;
                        }
                        keepCaretVisible();
                        if (edited) {
                            Event ev;
                            ev.type = EventType::CHANGE;
                            emit(ev);
                        }
                        return true;
                    }
                    Array<char32_t> in;
                    if (insertSpaces_) {
                        const uint32_t n = tab - cellOf(lo.line, lo.column) % tab;
                        for (uint32_t i = 0; i < n; ++i) { in.pushBack(U' '); }
                    }
                    else { in.pushBack(U'\t'); }
                    edited = replace(lo, hi, in.data(), in.size(), Record::EDIT);
                }
                else if (ctrl_ && k == Key::A) {
                    anchor_ = TextPosition{ 0, 0 };
                    caret_ = TextPosition{ lastLine, uint32_t(lines_[lastLine].size()) };
                    hasPreferred_ = false;
                    if (!undo_.empty()) { undo_.back().typing = false; }
                    keepCaretVisible();
                    markDrawDirty();
                    return true;
                }
                else if (ctrl_ && (k == Key::C || k == Key::X)) {
                    if (sel) {
                        String out;
                        for (uint32_t l = lo.line; l <= hi.line; ++l) {
                            const Array<char32_t>& ln = lines_[l];
                            const uint32_t from = l == lo.line ? lo.column : 0, to = l == hi.line ? hi.column : uint32_t(ln.size());
                            for (uint32_t i = from; i < to; ++i) {
                                const char32_t ch = ln[i];
                                if (ch < 0x80) { out.pushBack(char(ch)); }
                                else if (ch < 0x800) { out.pushBack(char(0xC0 | (ch >> 6))); out.pushBack(char(0x80 | (ch & 0x3F))); }
                                else if (ch < 0x10000) {
                                    out.pushBack(char(0xE0 | (ch >> 12))); out.pushBack(char(0x80 | ((ch >> 6) & 0x3F))); out.pushBack(char(0x80 | (ch & 0x3F)));
                                }
                                else {
                                    out.pushBack(char(0xF0 | (ch >> 18))); out.pushBack(char(0x80 | ((ch >> 12) & 0x3F)));
                                    out.pushBack(char(0x80 | ((ch >> 6) & 0x3F))); out.pushBack(char(0x80 | (ch & 0x3F)));
                                }
                            }
                            if (l != hi.line) { out.pushBack('\n'); }
                        }
                        clipboardOut_.swap(out);
                        hasClipboardOut_ = true;
                        if (k == Key::X) { edited = replace(lo, hi, nullptr, 0, Record::EDIT); }
                    }
                }
                else if (ctrl_ && k == Key::V) { pasteWanted_ = true; }
                else if (ctrl_ && (k == Key::Z || k == Key::Y)) {
                    edited = (k == Key::Y || shift_) ? redo() : undo();
                }
                else if (ctrl_ && k == Key::D) {
                    // 줄 복제: 덮는 줄을 그 아래에 한 벌 더, 선택은 새 줄로
                    Array<char32_t> in;
                    for (uint32_t l = lo.line; l <= endLine; ++l) {
                        in.pushBack(U'\n');
                        in.insert(in.end(), lines_[l].data(), lines_[l].data() + lines_[l].size());
                    }
                    const TextPosition oldCaret = caret_, oldAnchor = anchor_;
                    const TextPosition at{ endLine, uint32_t(lines_[endLine].size()) };
                    edited = replace(at, at, in.data(), in.size(), Record::EDIT);
                    const uint32_t added = endLine - lo.line + 1;
                    caret_ = TextPosition{ oldCaret.line + added, oldCaret.column };
                    anchor_ = TextPosition{ oldAnchor.line + added, oldAnchor.column };
                    if (edited && !undo_.empty()) {
                        undo_.back().caretAfter = caret_;
                        undo_.back().anchorAfter = anchor_;
                    }
                }
                else if (ctrl_ && shift_ && k == Key::K) {
                    // 줄 지우기: 덮는 줄을 줄바꿈과 함께
                    TextPosition a{ lo.line, 0 }, b{ endLine, uint32_t(lines_[endLine].size()) };
                    if (endLine < lastLine) { b = TextPosition{ endLine + 1, 0 }; }
                    else if (lo.line > 0) { a = TextPosition{ lo.line - 1, uint32_t(lines_[lo.line - 1].size()) }; }
                    const uint32_t col = caret_.column;
                    edited = replace(a, b, nullptr, 0, Record::EDIT);
                    const uint32_t l = yr::min(lo.line, uint32_t(lines_.size() - 1));
                    caret_ = anchor_ = TextPosition{ l, yr::min(col, uint32_t(lines_[l].size())) };
                    if (edited && !undo_.empty()) { undo_.back().caretAfter = undo_.back().anchorAfter = caret_; }
                }
                else { return false; }
                if (moved) {
                    caret_ = c;
                    if (!shift_) { anchor_ = c; }
                    if (!undo_.empty()) { undo_.back().typing = false; }
                }
                if (!keepPreferred) { hasPreferred_ = false; }
                keepCaretVisible();
                if (edited) {
                    Event ev;
                    ev.type = EventType::CHANGE;
                    emit(ev);
                }
                markDrawDirty();
                return true;
            }
            case EventType::WHEEL: {
                Place p;
                if (!place(&p)) { return false; }
                const float ox = scrollX_, oy = scrollY_;
                float dx = event.delta.x, dy = event.delta.y;
                if (event.shift && dx == 0) {
                    dx = dy;
                    dy = 0;
                }
                setScroll(scrollX_ - dx * 3.0f * p.cell, scrollY_ - dy * 3.0f * p.lineHeight);
                return scrollX_ != ox || scrollY_ != oy;   // 끝이면 바깥 스크롤이 받게
            }
            case EventType::POINTER_DOWN:
            case EventType::POINTER_MOVE:
            case EventType::POINTER_UP: {
                if (!mine) { return false; }
                Place p;
                const vec2 at = event.local;
                if (event.type == EventType::POINTER_DOWN) {
                    if (!enabled() || pressing_) { return true; }
                    pressing_ = true;
                    pointer_ = event.pointer;
                    dragBar_ = 0;
                    if (!place(&p)) { return true; }
                    // 막대를 누름: 엄지 위면 잡고, 아니면 그 자리로 엄지 가운데를 옮김
                    if (p.vbar && at.x >= p.x + p.width && at.x < p.x + p.width + p.bar && at.y >= p.y && at.y < p.y + p.height) {
                        const float th = yr::max(p.bar * 2.0f, p.height * p.height / p.contentHeight);
                        const float ty = p.y + (p.height - th) * (scrollY_ / yr::max(1.0f, p.contentHeight - p.height));
                        dragBar_ = 1;
                        barGrab_ = at.y >= ty && at.y < ty + th ? at.y - ty : th * 0.5f;
                    }
                    else if (p.hbar && at.y >= p.y + p.height && at.y < p.y + p.height + p.bar && at.x >= p.x && at.x < p.x + p.width) {
                        const float tw = yr::max(p.bar * 2.0f, p.width * p.width / p.contentWidth);
                        const float tx = p.x + (p.width - tw) * (scrollX_ / yr::max(1.0f, p.contentWidth - p.width));
                        dragBar_ = 2;
                        barGrab_ = at.x >= tx && at.x < tx + tw ? at.x - tx : tw * 0.5f;
                    }
                }
                else if (!pressing_ || event.pointer != pointer_) { return event.type != EventType::POINTER_MOVE; }
                else if (!place(&p)) { return true; }
                if (dragBar_ == 1) {
                    const float th = yr::max(p.bar * 2.0f, p.height * p.height / p.contentHeight);
                    const float room = p.height - th;
                    setScroll(scrollX_, room > 0 ? (at.y - barGrab_ - p.y) / room * (p.contentHeight - p.height) : 0.0f);
                }
                else if (dragBar_ == 2) {
                    const float tw = yr::max(p.bar * 2.0f, p.width * p.width / p.contentWidth);
                    const float room = p.width - tw;
                    setScroll(room > 0 ? (at.x - barGrab_ - p.x) / room * (p.contentWidth - p.width) : 0.0f, scrollY_);
                }
                if (event.type == EventType::POINTER_UP) { pressing_ = false; }
                if (dragBar_) {
                    if (event.type == EventType::POINTER_UP) { dragBar_ = 0; }
                    return true;
                }
                if (!comp_.empty()) { return true; }   // 조합 중에는 캐럿을 옮기지 않음(플랫폼 조합과 어긋나지 않게)
                // 누른 자리의 글 자리(상자 밖이면 가장 가까운 줄·열 — 끌면 따라 스크롤)
                const uint32_t lastLine = uint32_t(lines_.size() - 1);
                const float ly = (at.y - p.y + scrollY_) / p.lineHeight;
                const TextPosition pos{ ly <= 0 ? 0u : yr::min(lastLine, uint32_t(ly)), 0 };
                const TextPosition hit{ pos.line, columnAt(pos.line, (at.x - p.x + scrollX_) / p.cell) };
                if (event.type == EventType::POINTER_DOWN) {
                    const double now = TimePoint::now().sinceEpoch().seconds();
                    const bool again = now - lastClick_ < 0.4 && hit.line == clickAt_.line && hit.column == clickAt_.column && !shift_;
                    clicks_ = again ? uint8_t(clicks_ % 3 + 1) : uint8_t(1);
                    if (p.gutter > 0 && at.x < p.x) { clicks_ = 3; }   // 여백: 그 줄을 고르고 끌면 줄 단위
                    lastClick_ = now;
                    clickAt_ = hit;
                }
                // 이어 누른 수의 단위(글자·낱말·줄)로 hit 을 덮는 범위
                TextPosition u0 = hit, u1 = hit;
                if (clicks_ == 2) {
                    const Array<char32_t>& ln = lines_[hit.line];
                    const uint32_t n = uint32_t(ln.size());
                    uint32_t a = hit.column, b = hit.column;
                    const char32_t ch = a < n ? ln[a] : (a > 0 ? ln[a - 1] : U' ');
                    if (a == n && a > 0) { --a; b = a; }
                    if (n == 0) {}
                    else if (isWord(ch)) {
                        while (a > 0 && isWord(ln[a - 1])) { --a; }
                        while (b < n && isWord(ln[b])) { ++b; }
                    }
                    else if (ch == U' ' || ch == U'\t') {
                        while (a > 0 && (ln[a - 1] == U' ' || ln[a - 1] == U'\t')) { --a; }
                        while (b < n && (ln[b] == U' ' || ln[b] == U'\t')) { ++b; }
                    }
                    else { b = yr::min(n, a + 1); }
                    u0.column = a;
                    u1.column = b;
                }
                else if (clicks_ == 3) {
                    u0.column = 0;
                    u1 = hit.line < lastLine ? TextPosition{ hit.line + 1, 0 } : TextPosition{ hit.line, uint32_t(lines_[hit.line].size()) };
                }
                if (event.type == EventType::POINTER_DOWN) {
                    if (!undo_.empty()) { undo_.back().typing = false; }
                    if (shift_ && clicks_ == 1) {
                        caret_ = hit;
                        dragFrom_ = dragTo_ = anchor_;
                    }
                    else {
                        dragFrom_ = u0;
                        dragTo_ = u1;
                        anchor_ = u0;
                        caret_ = u1;
                    }
                }
                else if (clicks_ <= 1) { caret_ = hit; }
                else if (u0.line < dragFrom_.line || (u0.line == dragFrom_.line && u0.column < dragFrom_.column)) {
                    anchor_ = dragTo_;
                    caret_ = u0;
                }
                else {
                    anchor_ = dragFrom_;
                    caret_ = u1;
                }
                hasPreferred_ = false;
                keepCaretVisible();
                markDrawDirty();
                return true;
            }
            case EventType::POINTER_CANCEL:
                if (pressing_ && event.pointer == pointer_) {
                    pressing_ = false;
                    dragBar_ = 0;
                }
                return false;
            default:
                return false;
        }
    }
}

namespace yr::ui {

    // ---- Split ----

    void Split::onPropertiesResolved() {
        bool found = false;
        column_ = false;
        minSize_ = 24;
        handleSize_ = 4;
        hasHandleColor_ = false;
        for (const char* name : { "direction", "min-size", "handle-size", "handle-color" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            bool bad = false;
            float f = 0;
            if (n == "direction") {
                if (v == "row") { column_ = false; }
                else if (v == "column") { column_ = true; }
                else { bad = true; }
            }
            else if (n == "min-size" || n == "handle-size") {
                if (Values::parseFloat(v, &f) && f >= 0) { (n == "min-size" ? minSize_ : handleSize_) = f; }
                else { bad = true; }
            }
            else {
                float c[4];
                if (Values::parseColor(v, c)) {
                    handleColor_ = 0;
                    for (int k = 0; k < 4; ++k) { handleColor_ |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                    hasHandleColor_ = true;
                }
                else { bad = true; }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        const StringView v = property("ratio", &found);
        if (v != ratioText_) {
            ratioText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { ratio_ = 0.5f; }
            else if (Values::parseFloat(v, &f) && f >= 0 && f <= 1) { ratio_ = f; }
            else { LOGWITH("ui: bad value", type(), id(), "ratio", v); }
        }
    }

    void Split::setRatio(float ratio) {
        const float r = std::isfinite(ratio) ? yr::min(yr::max(ratio, 0.0f), 1.0f) : 0.5f;
        if (r == ratio_) { return; }
        ratio_ = r;
        markLayoutDirty();
    }

    bool Split::arrangeChildren(const Rect& content) {
        content_ = content;
        const int m = column_ ? 1 : 0, x = 1 - m;
        const float pos[2] = { content.x, content.y }, size[2] = { content.width, content.height };
        Element* panes[2] = { nullptr, nullptr };
        uint32_t n = 0;
        for (size_t i = 0; i < childCount() && n < 2; ++i) {
            Element* c = child(i);
            if (c->layout().visible && !c->layered()) { panes[n++] = c; }
        }
        // 칸 길이(주축): 둘이면 손잡이를 뺀 길이를 비율로, 하나면 전체.
        float lo[2] = { pos[m], pos[m] }, len[2] = { size[m], 0 };
        handle_ = Rect{ content.x, content.y, 0, 0 };
        if (n == 2) {
            const float avail = yr::max(0.0f, size[m] - handleSize_);
            float first = ratio_ * avail;
            if (avail >= 2 * minSize_) { first = yr::min(yr::max(first, minSize_), avail - minSize_); }
            len[0] = first;
            lo[1] = pos[m] + first + handleSize_;
            len[1] = avail - first;
            float h[4];
            h[m] = pos[m] + first;
            h[x] = pos[x];
            h[2 + m] = handleSize_;
            h[2 + x] = size[x];
            handle_ = Rect{ h[0], h[1], h[2], h[3] };
        }
        for (size_t i = 0; i < childCount(); ++i) {
            Element* c = child(i);
            const int k = c == panes[0] ? 0 : (c == panes[1] && n == 2) ? 1 : -1;
            if (k < 0) {
                arrangeChild(c, Rect{ content.x, content.y, 0, 0 });
                continue;
            }
            const Edges& mg = c->layout().margin;
            const float mlo[2] = { mg.left, mg.top }, mhi[2] = { mg.right, mg.bottom };
            float b[4];
            b[m] = lo[k] + mlo[m];
            b[2 + m] = yr::max(0.0f, len[k] - mlo[m] - mhi[m]);
            b[x] = pos[x] + mlo[x];
            b[2 + x] = yr::max(0.0f, size[x] - mlo[x] - mhi[x]);
            arrangeChild(c, Rect{ b[0], b[1], b[2], b[3] });
        }
        return true;
    }

    void Split::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r || !hasHandleColor_ || !(handle_.width > 0) || !(handle_.height > 0)) { return; }
        const float s = r->scale();
        const Rect& t = r->target();
        const float x0 = std::round(t.x + handle_.x * s), y0 = std::round(t.y + handle_.y * s);
        const float x1 = std::round(t.x + (handle_.x + handle_.width) * s), y1 = std::round(t.y + (handle_.y + handle_.height) * s);
        Quad q;
        q.rect = Rect{ x0, y0, x1 - x0, y1 - y0 };
        q.color = handleColor_;
        list->add(*this, q);
    }

    CursorShape Split::cursorAt(vec2) const { return column_ ? CursorShape::RESIZE_NS : CursorShape::RESIZE_EW; }

    bool Split::onEvent(const Event& event) {
        if (event.type == EventType::POINTER_CANCEL) {
            if (dragging_ && event.pointer == pointer_ && event.target == this) {
                dragging_ = false;
                removeClass("dragging");
            }
            return false;
        }
        Root* r = root();
        if (!r || !enabled()) { return false; }
        const int m = column_ ? 1 : 0;
        const float s = r->scale();
        if (!(s > 0)) { return false; }
        // 누른 자리(UI 단위, 내용 상자와 같은 좌표)
        const Rect& t = r->target();
        const float ux = (event.local.x - t.x) / s, uy = (event.local.y - t.y) / s;
        const float u[2] = { ux, uy };
        if (event.type == EventType::POINTER_DOWN) {
            if (event.target != this || dragging_) { return false; }
            const bool inside = ux >= handle_.x && ux < handle_.x + handle_.width && uy >= handle_.y && uy < handle_.y + handle_.height;
            if (!inside) { return false; }
            dragging_ = true;
            pointer_ = event.pointer;
            grab_ = u[m] - (m == 0 ? handle_.x : handle_.y);
            addClass("dragging");
            return true;
        }
        if (!dragging_ || event.pointer != pointer_) { return false; }
        if (event.type == EventType::POINTER_UP) {
            dragging_ = false;
            removeClass("dragging");
            return true;
        }
        if (event.type != EventType::POINTER_MOVE) { return false; }
        const float start = m == 0 ? content_.x : content_.y;
        const float avail = yr::max(0.0f, (m == 0 ? content_.width : content_.height) - handleSize_);
        if (!(avail > 0)) { return true; }
        float first = u[m] - grab_ - start;
        if (avail >= 2 * minSize_) { first = yr::min(yr::max(first, minSize_), avail - minSize_); }
        else { first = yr::min(yr::max(first, 0.0f), avail); }
        const float old = ratio_;
        setRatio(first / avail);
        if (ratio_ != old) {
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = ratio_;
            emit(ev);
        }
        return true;
    }

    // ---- TabGroup ----

    void TabGroup::onPropertiesResolved() {
        resolvedLayout().mode = LayoutMode::COLUMN;
        setArrangeNotify(true);
        bool found = false;
        const StringView v = property("selected", &found);
        if (v != selectedText_) {
            selectedText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { selected_ = 0; }
            else if (Values::parseFloat(v, &f) && f >= 0 && f == std::floor(f)) { selected_ = uint32_t(f); }
            else { LOGWITH("ui: bad value", type(), id(), "selected", v); }
            selectedPage_ = nullptr;   // 번호를 따름(sync 가 그 쪽을 잡음)
            if (bar_) { sync(); }
        }
    }

    size_t TabGroup::pageCount() const {
        size_t n = 0;
        for (size_t i = 0; i < childCount(); ++i) {
            const Element* c = child(i);
            if (c != bar_ && c != preview_ && c != overlay_) { ++n; }
        }
        return n;
    }

    Element* TabGroup::page(size_t index) const {
        for (size_t i = 0; i < childCount(); ++i) {
            Element* c = child(i);
            if (c == bar_ || c == preview_ || c == overlay_) { continue; }
            if (index-- == 0) { return c; }
        }
        return nullptr;
    }

    void TabGroup::setSelected(uint32_t index) {
        if (index >= pageCount() || index == selected_) { return; }
        selected_ = index;
        selectedPage_ = page(index);
        sync();
    }

    void TabGroup::onChildrenChanged() { sync(); }

    void TabGroup::onArranged() { sync(); }

    void TabGroup::sync() {
        if (syncing_ || !root()) { return; }
        syncing_ = true;
        if (!bar_) {
            Element* b = addChild("panel");
            if (b) {
                b->addClass("tab-bar");
                b->setProperty("layout", "row");
                b->setProperty("width", "fill");
                b->moveTo(this, 0);
                bar_ = b;
            }
        }
        // 고른 쪽: 같은 쪽이 남아 있으면 그 번호, 아니면 번호를 범위로 자름.
        const size_t n = pageCount();
        bool kept = false;
        for (size_t i = 0; selectedPage_ && i < n; ++i) {
            if (page(i) == selectedPage_) {
                selected_ = uint32_t(i);
                kept = true;
            }
        }
        if (!kept) {
            if (selected_ >= n) { selected_ = n ? uint32_t(n - 1) : 0; }
            selectedPage_ = n ? page(selected_) : nullptr;
        }
        bool found = false;
        for (size_t i = 0; i < n; ++i) {
            Element* p = page(i);
            if (p->property("width", &found) != "fill") { p->setProperty("width", "fill"); }
            if (p->property("height", &found) != "fill") { p->setProperty("height", "fill"); }
            const bool show = i == selected_;
            if (p->layout().visible != show) { p->setProperty("visible", show ? "true" : "false"); }
        }
        // 탭 버튼: 쪽마다 하나(남는 것은 숨김 — 버리지 않아 이벤트 중 미룬 버리기와 번호가 어긋나지 않음).
        if (bar_) {
            while (bar_->childCount() < n) {
                Element* t = bar_->addChild("button");
                if (!t) { break; }
                t->addClass("tab");
            }
            for (size_t i = 0; i < bar_->childCount(); ++i) {
                Element* t = bar_->child(i);
                const bool use = i < n;
                if (t->layout().visible != use) { t->setProperty("visible", use ? "true" : "false"); }
                if (!use) { continue; }
                const StringView title = page(i)->property("tab-title", &found);
                if (t->property("text", &found) != title || !found) { t->setProperty("text", title); }
                if ((i == selected_) != t->hasClass("selected")) {
                    if (i == selected_) { t->addClass("selected"); }
                    else { t->removeClass("selected"); }
                }
            }
        }
        syncing_ = false;
    }

    bool TabGroup::onEvent(const Event& event) {
        Root* r = root();
        if (!r) { return false; }
        const bool onTab = bar_ && event.target && event.target->parent() == bar_;
        if (event.type == EventType::CLICK && onTab) {
            uint32_t index = 0;
            while (bar_->child(index) != event.target) { ++index; }
            if (index < pageCount() && index != selected_) {
                setSelected(index);
                Event ev;
                ev.type = EventType::CHANGE;
                ev.value = float(index);
                emit(ev);
            }
            return true;
        }
        if (event.type == EventType::POINTER_CANCEL) {
            // 끌기를 시작하며 탭 버튼에게서 빼앗을 때 올라오는 것은 무시(target 이 버튼)
            if (event.pointer == pointer_ && event.target == this) {
                tracking_ = dragging_ = dropOk_ = false;
                if (preview_ && preview_->layout().visible) { preview_->setProperty("visible", "false"); }
                if (overlay_ && overlay_->layout().visible) { overlay_->setProperty("visible", "false"); }
            }
            else if (event.pointer == pointer_ && !dragging_) { tracking_ = false; }
            return false;
        }
        if (event.type == EventType::POINTER_DOWN) {
            if (!onTab || tracking_ || !enabled()) { return false; }
            size_t index = 0;
            while (bar_->child(index) != event.target) { ++index; }
            tracking_ = true;
            dragging_ = false;
            pointer_ = event.pointer;
            start_ = event.pos;
            dragPage_ = index;
            return false;   // 탭 버튼의 누름은 그대로(떼면 CLICK)
        }
        if ((event.type != EventType::POINTER_MOVE && event.type != EventType::POINTER_UP) || !tracking_ || event.pointer != pointer_) { return false; }
        const float s = r->scale();
        if (!dragging_) {
            if (event.type == EventType::POINTER_UP) {
                tracking_ = false;
                return false;
            }
            const float dx = event.pos.x - start_.x, dy = event.pos.y - start_.y;
            const float limit = 6.0f * s;
            if (dx * dx + dy * dy <= limit * limit || dragPage_ >= pageCount()) { return false; }
            dragging_ = true;
            r->capturePointer(pointer_, this);   // 탭 버튼은 POINTER_CANCEL(CLICK 없음)
            if (!preview_) {
                syncing_ = true;   // 쪽으로 세지 않게(preview_ 를 두기 전에 sync 가 돌지 않게)
                Element* p = addChild("panel");
                syncing_ = false;
                if (p) {
                    p->addClass("dock-preview");
                    p->setProperty("hit", "none");
                    p->setProperty("visible", "false");
                    // 테두리: 얇은 띠 넷(클래스 dock-preview-edge — 색은 스타일, 두께는 2 UI 단위 고정). border 속성(E28)이 생기기 전 꼴 — 아이로 둠.
                    static const char* const EDGES[4][3] = { { "top", "fill", "2" }, { "bottom", "fill", "2" }, { "left", "2", "fill" }, { "right", "2", "fill" } };
                    for (const auto& e : EDGES) {
                        if (Element* edge = p->addChild("panel")) {
                            edge->addClass("dock-preview-edge");
                            edge->setProperty("hit", "none");
                            edge->setProperty("anchor", e[0]);
                            edge->setProperty("width", e[1]);
                            edge->setProperty("height", e[2]);
                        }
                    }
                    preview_ = p;
                }
            }
            if (preview_ && !preview_->layered()) { r->pushLayer(preview_, false); }
            // 유령(끄는 탭 글, 커서를 따라감)과 다섯 칸 안내를 한 겹(overlay_, 스타일 없는 panel)에 담아 미리보기 위로 올림
            if (!overlay_) {
                syncing_ = true;
                Element* o = addChild("panel");
                syncing_ = false;
                if (o) {
                    o->setProperty("hit", "none");
                    o->setProperty("visible", "false");
                    Element* g = o->addChild("text");
                    if (g) {
                        g->addClass("dock-ghost");
                        g->setProperty("hit", "none");
                    }
                    overlay_ = o;
                    ghost_ = g;
                }
            }
            if (overlay_) {
                if (overlay_->layered()) { r->popLayer(overlay_); }   // 미리보기보다 늘 위
                r->pushLayer(overlay_, false);
                bool found = false;
                if (ghost_) { ghost_->setProperty("text", page(dragPage_)->property("tab-title", &found)); }
            }
        }

        // ---- 놓을 자리: 포인터 아래 가장 깊은 탭 묶음과 그 안의 구역 ----
        enum Zone { NO_ZONE, INTO, LEFT, RIGHT, TOP, BOTTOM };
        TabGroup* target = nullptr;
        Array<TabGroup*> groups;   // 보이는 탭 묶음 모두(안내 칸을 둘 곳)
        Array<Element*> stack{ r->top() };
        while (!stack.empty()) {
            Element* e = stack.back();
            stack.popBack();
            if (!e || !e->layout().visible) { continue; }
            if (TabGroup* g = dynamic_cast<TabGroup*>(e)) {
                groups.pushBack(g);
                vec2 l;
                const Rect& gr = g->rect();
                if (g->toLocal(event.pos, &l) && l.x >= gr.x && l.x < gr.x + gr.width && l.y >= gr.y && l.y < gr.y + gr.height) { target = g; }
            }
            for (size_t i = e->childCount(); i-- > 0;) { stack.pushBack(e->child(i)); }
        }
        Zone zone = NO_ZONE;
        Rect show{ 0, 0, 0, 0 };   // 미리 보일 사각형(픽셀)
        if (target) {
            vec2 l;
            target->toLocal(event.pos, &l);
            const Rect& gr = target->rect();
            const Element* tb = target->bar_;
            const bool inBar = tb && tb->layout().visible && l.y < tb->rect().y + tb->rect().height;
            const float bodyY = tb && tb->layout().visible ? tb->rect().y + tb->rect().height : gr.y;
            const float bodyH = yr::max(1.0f, gr.y + gr.height - bodyY);
            const float rx = (l.x - gr.x) / yr::max(1.0f, gr.width), ry = (l.y - bodyY) / bodyH;
            const float edge = yr::min(yr::min(rx, 1 - rx), yr::min(ry, 1 - ry));
            if (inBar || !(edge < 0.25f)) { zone = INTO; }
            else if (edge == rx) { zone = LEFT; }
            else if (edge == 1 - rx) { zone = RIGHT; }
            else if (edge == ry) { zone = TOP; }
            else { zone = BOTTOM; }
            // 자기 묶음: 가운데는 할 일 없음, 가장자리는 쪽이 둘 이상일 때만
            if (target == this && (zone == INTO || pageCount() < 2)) { zone = NO_ZONE; }
            const float hw = gr.width * 0.5f, hh = bodyH * 0.5f;
            if (zone == INTO) { show = gr; }
            else if (zone == LEFT) { show = Rect{ gr.x, bodyY, hw, bodyH }; }
            else if (zone == RIGHT) { show = Rect{ gr.x + hw, bodyY, gr.width - hw, bodyH }; }
            else if (zone == TOP) { show = Rect{ gr.x, bodyY, gr.width, hh }; }
            else if (zone == BOTTOM) { show = Rect{ gr.x, bodyY + hh, gr.width, bodyH - hh }; }
        }

        if (event.type == EventType::POINTER_MOVE) {
            if (preview_) {
                if (zone == NO_ZONE) {
                    if (preview_->layout().visible) { preview_->setProperty("visible", "false"); }
                }
                else if (s > 0) {
                    // 층으로 올린 자식은 이 묶음의 내용 상자 왼쪽 위 + margin 에 놓입니다.
                    const Edges& pd = layout().padding;
                    const float ox = rect().x + pd.left * s, oy = rect().y + pd.top * s;
                    char buf[96];
                    std::snprintf(buf, sizeof(buf), "%g 0 0 %g", double((show.y - oy) / s), double((show.x - ox) / s));
                    preview_->setProperty("margin", buf);
                    std::snprintf(buf, sizeof(buf), "%g", double(show.width / s));
                    preview_->setProperty("width", buf);
                    std::snprintf(buf, sizeof(buf), "%g", double(show.height / s));
                    preview_->setProperty("height", buf);
                    if (!preview_->layout().visible) { preview_->setProperty("visible", "true"); }
                }
            }
            if (overlay_ && s > 0) {
                // 겹의 아이는 겹(= 이 묶음 내용 상자 왼쪽 위)에서 margin 만큼. 유령은 커서 오른쪽 아래 12·8 UI 단위.
                const Edges& pd = layout().padding;
                const float ox = rect().x + pd.left * s, oy = rect().y + pd.top * s;
                char buf[96];
                if (ghost_) {
                    std::snprintf(buf, sizeof(buf), "%g 0 0 %g", double((event.pos.y - oy) / s + 8), double((event.pos.x - ox) / s + 12));
                    ghost_->setProperty("margin", buf);
                }
                // 안내: 묶음마다 다섯 칸(가운데·왼·오른·위·아래), 각 칸은 그 구역 안(가장자리 구역은 몸의 1/8 자리 — 구역 판정 1/4 안).
                // 자기 묶음은 가운데를 빼고, 쪽이 하나뿐이면 다 뺌. 커서가 있는 묶음·구역의 칸에 active.
                size_t used = 0;
                for (TabGroup* g : groups) {
                    const size_t first = g == this ? (pageCount() < 2 ? 5 : 1) : 0;
                    const Rect& gr = g->rect();
                    const Element* tb = g->bar_;
                    const float bodyY = tb && tb->layout().visible ? tb->rect().y + tb->rect().height : gr.y;
                    const float bodyH = yr::max(1.0f, gr.y + gr.height - bodyY);
                    const float cx = gr.x + gr.width * 0.5f, cy = bodyY + bodyH * 0.5f;
                    const vec2 at[5] = { vec2{ cx, cy }, vec2{ gr.x + gr.width * 0.125f, cy }, vec2{ gr.x + gr.width * 0.875f, cy },
                                         vec2{ cx, bodyY + bodyH * 0.125f }, vec2{ cx, bodyY + bodyH * 0.875f } };
                    const Zone zones[5] = { INTO, LEFT, RIGHT, TOP, BOTTOM };
                    for (size_t k = first; k < 5; ++k) {
                        if (used == guides_.size()) {
                            Element* q = overlay_->addChild("panel");
                            if (!q) { break; }
                            q->addClass("dock-guide");
                            q->setProperty("hit", "none");
                            guides_.pushBack(q);
                        }
                        Element* q = guides_[used++];
                        const Layout& ql = q->layout();
                        const float gw = (ql.width.mode == SizeMode::FIXED ? ql.width.value : 22.0f) * s;
                        const float gh = (ql.height.mode == SizeMode::FIXED ? ql.height.value : 22.0f) * s;
                        std::snprintf(buf, sizeof(buf), "%g 0 0 %g", double((at[k].y - gh * 0.5f - oy) / s), double((at[k].x - gw * 0.5f - ox) / s));
                        q->setProperty("margin", buf);
                        if (!ql.visible) { q->setProperty("visible", "true"); }
                        const bool on = g == target && zones[k] == zone;
                        if (on != q->hasClass("active")) {
                            if (on) { q->addClass("active"); }
                            else { q->removeClass("active"); }
                        }
                    }
                }
                for (size_t k = used; k < guides_.size(); ++k) {
                    if (guides_[k]->layout().visible) { guides_[k]->setProperty("visible", "false"); }
                }
                if (!overlay_->layout().visible) { overlay_->setProperty("visible", "true"); }
            }
            dropOk_ = zone != NO_ZONE;
            return true;
        }

        // ---- 뗌: 옮기기 ----
        tracking_ = dragging_ = dropOk_ = false;
        if (preview_) {
            if (preview_->layout().visible) { preview_->setProperty("visible", "false"); }
            r->popLayer(preview_);
        }
        if (overlay_) {
            if (overlay_->layout().visible) { overlay_->setProperty("visible", "false"); }
            r->popLayer(overlay_);
        }
        Element* moved = dragPage_ < pageCount() ? page(dragPage_) : nullptr;
        if (!moved || zone == NO_ZONE) { return true; }
        TabGroup* receiver = nullptr;
        if (zone == INTO) {
            moved->moveTo(target, target->childCount());
            receiver = target;
            for (size_t i = 0; i < target->pageCount(); ++i) {
                if (target->page(i) == moved) { target->setSelected(uint32_t(i)); }
            }
        }
        else {
            Element* host = target->parent();
            size_t at = 0;
            while (host && host->child(at) != target) { ++at; }
            Split* split = host ? dynamic_cast<Split*>(host->addChild("split")) : nullptr;
            if (!split) { YR_DEBUG_ALERT("TabGroup: no split in the registry"); return true; }
            split->moveTo(host, at);
            bool found = false;
            for (const char* name : { "width", "height" }) {
                const StringView v = target->property(name, &found);
                split->setProperty(name, found ? v : StringView("fill"));
            }
            split->setProperty("direction", zone == LEFT || zone == RIGHT ? "row" : "column");
            split->setProperty("ratio", "0.5");
            target->moveTo(split, 0);
            TabGroup* fresh = dynamic_cast<TabGroup*>(split->addChild("tabs"));
            if (!fresh) { YR_DEBUG_ALERT("TabGroup: no tabs in the registry"); return true; }
            for (const StringView c : classes()) {
                if (c != "focused" && c != "disabled" && c != "hover" && c != "pressed") { fresh->addClass(c); }
            }
            moved->moveTo(fresh, fresh->childCount());
            if (zone == LEFT || zone == TOP) { fresh->moveTo(split, 0); }
            receiver = fresh;
        }
        // 빈 묶음은 버림. 부모가 split 이면 남은 자식을 split 자리로 올리고 split 도 버림.
        if (pageCount() == 0 && parent()) {
            Element* host = parent();
            Split* split = dynamic_cast<Split*>(host);
            Element* up = split ? split->parent() : nullptr;
            if (split && up) {
                Element* other = nullptr;
                for (size_t i = 0; i < split->childCount(); ++i) {
                    Element* c = split->child(i);
                    if (c != this && !c->layered()) { other = c; }
                }
                size_t at = 0;
                while (up->child(at) != split) { ++at; }
                if (other) {
                    bool found = false;
                    for (const char* name : { "width", "height" }) {
                        const StringView v = split->property(name, &found);
                        if (found) { other->setProperty(name, v); }
                    }
                    other->moveTo(up, at);
                }
                up->removeChild(split);
            }
            else { host->removeChild(this); }
        }
        Event ev;
        ev.type = EventType::DOCK;
        receiver->emit(ev);
        return true;
    }

    CursorShape TabGroup::cursorAt(vec2 pos) const {
        if (dragging_) { return dropOk_ ? CursorShape::MOVE : CursorShape::NOT_ALLOWED; }
        return Element::cursorAt(pos);
    }

    // ---- TreeView ----

    uint32_t TreeView::addItem(uint32_t parent, StringView text) {
        if (parent != NONE && (parent >= items_.size() || !items_[parent].alive)) { return NONE; }
        uint32_t id;
        if (!free_.empty()) {
            id = free_.back();
            free_.popBack();
            items_[id] = Item();
        }
        else {
            id = uint32_t(items_.size());
            items_.emplaceBack();
        }
        Item& it = items_[id];
        it.alive = true;
        it.text.assign(text.data(), text.size());
        it.parent = parent;
        uint32_t& first = parent == NONE ? firstRoot_ : items_[parent].first;
        uint32_t& last = parent == NONE ? lastRoot_ : items_[parent].last;
        it.prev = last;
        if (last != NONE) { items_[last].next = id; }
        else { first = id; }
        last = id;
        rowsDirty_ = true;
        markDrawDirty();
        return id;
    }

    uint32_t TreeView::insertItem(uint32_t parent, uint32_t position, StringView text) {
        const uint32_t id = addItem(parent, text);
        if (id == NONE) { return NONE; }
        // 끝에 붙은 것을 position 번째 앞으로(옮기기와 같은 잇기)
        moveItem(id, parent, position);
        return id;
    }

    bool TreeView::moveItem(uint32_t item, uint32_t parent, uint32_t position) {
        if (item >= items_.size() || !items_[item].alive || (parent != NONE && (parent >= items_.size() || !items_[parent].alive))) { return false; }
        for (uint32_t a = parent; a != NONE; a = items_[a].parent) {
            if (a == item) { return false; }
        }
        Item& it = items_[item];
        // 떼기
        {
            uint32_t& first = it.parent == NONE ? firstRoot_ : items_[it.parent].first;
            uint32_t& last = it.parent == NONE ? lastRoot_ : items_[it.parent].last;
            if (it.prev != NONE) { items_[it.prev].next = it.next; }
            else { first = it.next; }
            if (it.next != NONE) { items_[it.next].prev = it.prev; }
            else { last = it.prev; }
        }
        // 잇기: position 번째 아이 앞(없으면 끝)
        uint32_t& first = parent == NONE ? firstRoot_ : items_[parent].first;
        uint32_t& last = parent == NONE ? lastRoot_ : items_[parent].last;
        uint32_t before = first;
        for (uint32_t k = 0; before != NONE && k < position; ++k) { before = items_[before].next; }
        it.parent = parent;
        it.next = before;
        it.prev = before != NONE ? items_[before].prev : last;
        if (it.prev != NONE) { items_[it.prev].next = item; }
        else { first = item; }
        if (before != NONE) { items_[before].prev = item; }
        else { last = item; }
        rowsDirty_ = true;
        setScroll(scroll_);
        markDrawDirty();
        return true;
    }

    void TreeView::setItemDim(uint32_t item, bool dim) {
        if (item >= items_.size() || !items_[item].alive || items_[item].dim == dim) { return; }
        items_[item].dim = dim;
        markDrawDirty();
    }

    void TreeView::removeItem(uint32_t item) {
        if (item >= items_.size() || !items_[item].alive) { return; }
        Item& it = items_[item];
        uint32_t& first = it.parent == NONE ? firstRoot_ : items_[it.parent].first;
        uint32_t& last = it.parent == NONE ? lastRoot_ : items_[it.parent].last;
        if (it.prev != NONE) { items_[it.prev].next = it.next; }
        else { first = it.next; }
        if (it.next != NONE) { items_[it.next].prev = it.prev; }
        else { last = it.prev; }
        Array<uint32_t> stack{ item };
        while (!stack.empty()) {
            const uint32_t i = stack.back();
            stack.popBack();
            for (uint32_t c = items_[i].first; c != NONE; c = items_[c].next) { stack.pushBack(c); }
            if (selected_ == i) { selected_ = NONE; }
            if (lastPressItem_ == i) { lastPressItem_ = NONE; }
            if (pressItem_ == i) { pressItem_ = NONE; }
            if (dropItem_ == i) { dropItem_ = NONE; }
            items_[i] = Item();
            free_.pushBack(i);
        }
        rowsDirty_ = true;
        setScroll(scroll_);
        markDrawDirty();
    }

    void TreeView::clear() {
        items_.clear();
        free_.clear();
        firstRoot_ = lastRoot_ = NONE;
        selected_ = lastPressItem_ = pressItem_ = dropItem_ = NONE;
        scroll_ = 0;
        rowsDirty_ = true;
        markDrawDirty();
    }

    void TreeView::setItemText(uint32_t item, StringView text) {
        if (item >= items_.size() || !items_[item].alive) { return; }
        items_[item].text.assign(text.data(), text.size());
        items_[item].laidSize = -1;
        markDrawDirty();
    }

    bool TreeView::expanded(uint32_t item) const { return item < items_.size() && items_[item].alive && items_[item].expanded; }

    void TreeView::setExpanded(uint32_t item, bool on) {
        if (item >= items_.size() || !items_[item].alive || items_[item].expanded == on) { return; }
        items_[item].expanded = on;
        rowsDirty_ = true;
        setScroll(scroll_);
        markDrawDirty();
    }

    void TreeView::setSelected(uint32_t item) {
        if (item != NONE && (item >= items_.size() || !items_[item].alive)) { return; }
        if (item == selected_) { return; }
        selected_ = item;
        markDrawDirty();
    }

    void TreeView::buildRows() const {
        if (!rowsDirty_) { return; }
        rowsDirty_ = false;
        rows_.clear();
        depths_.clear();
        uint32_t it = firstRoot_, depth = 0;
        while (it != NONE) {
            rows_.pushBack(it);
            depths_.pushBack(depth);
            if (items_[it].expanded && items_[it].first != NONE) {
                it = items_[it].first;
                ++depth;
                continue;
            }
            while (it != NONE && items_[it].next == NONE) {
                it = items_[it].parent;
                --depth;
            }
            if (it != NONE) { it = items_[it].next; }
        }
    }

    void TreeView::setScroll(float y) {
        buildRows();
        const Root* r = root();
        float v = 0;
        if (r && rowHeight_ > 0 && std::isfinite(y)) {
            const float s = r->scale();
            const Edges& pd = layout().padding;
            const float view = s > 0 ? (rect().height - (pd.top + pd.bottom) * s) / s : 0.0f;
            const float shown = std::floor(yr::max(0.0f, view) / rowHeight_ + 1e-4f);
            const float most = yr::max(0.0f, float(rows_.size()) - shown);
            v = yr::min(yr::max(std::floor(y / rowHeight_ + 1e-4f), 0.0f), most) * rowHeight_;
        }
        if (v == scroll_) { return; }
        scroll_ = v;
        markDrawDirty();
    }

    void TreeView::onPropertiesResolved() {
        Text::onPropertiesResolved();
        options_.wrap = false;
        options_.overflow = TextOverflow::NONE;
        options_.horizontalAlign = TextHorizontalAlign::LEFT;
        options_.verticalAlign = TextVerticalAlign::MIDDLE;
        options_.direction = TextDirection::HORIZONTAL;
        options_.collectCarets = false;
        bool found = false;
        rowHeight_ = 20;
        indent_ = 16;
        selectionColor_ = 0x80CC6633u;
        hasArrowColor_ = false;
        hasDimColor_ = false;
        dropColor_ = 0xFF3399FFu;
        draggable_ = property("draggable", &found) == "true";
        for (const char* name : { "row-height", "indent", "selection-color", "arrow-color", "dim-color", "drop-color" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            float f = 0, c[4];
            bool bad = false;
            if (n == "row-height") {
                if (Values::parseFloat(v, &f) && f > 0) { rowHeight_ = f; }
                else { bad = true; }
            }
            else if (n == "indent") {
                if (Values::parseFloat(v, &f) && f >= 0) { indent_ = f; }
                else { bad = true; }
            }
            else if (Values::parseColor(v, c)) {
                uint32_t rgba = 0;
                for (int k = 0; k < 4; ++k) { rgba |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                if (n == "selection-color") { selectionColor_ = rgba; }
                else if (n == "dim-color") {
                    dimColor_ = rgba;
                    hasDimColor_ = true;
                }
                else if (n == "drop-color") { dropColor_ = rgba; }
                else {
                    arrowColor_ = rgba;
                    hasArrowColor_ = true;
                }
            }
            else { bad = true; }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        for (const Item& it : items_) { it.laidSize = -1; }
        scroll_ = std::floor(scroll_ / rowHeight_ + 1e-4f) * rowHeight_;
    }

    void TreeView::measureContent(float, float, float* width, float* height) {
        *width = 0;
        *height = 0;
    }

    void TreeView::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r) { return; }
        buildRows();
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float x0 = rc.x + pd.left * s, y0 = rc.y + pd.top * s;
        const float w = yr::max(0.0f, rc.width - (pd.left + pd.right) * s), h = yr::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        const float rowPx = rowHeight_ * s, indentPx = indent_ * s;
        if (!(rowPx > 0)) { return; }
        const size_t first = size_t(scroll_ / rowHeight_ + 0.5f);
        const size_t shown = size_t(std::floor(h / rowPx + 1e-4f));
        const size_t end = yr::min(rows_.size(), first + shown);
        // 글자 크기: Text 와 같은 셈(비트맵이면 첫 글꼴의 가장 가까운 굽기)
        TextLayoutOptions o = options_;
        o.fonts = fonts_;
        o.fontCount = fontCount_;
        o.width = 0;
        o.height = rowPx;
        o.minSize = 0;
        o.size = fontSize_ * s;
        o.mode = sdf_ ? FontStrikeMode::SDF : FontStrikeMode::BITMAP;
        if (!sdf_ && fontCount_) {
            const float px = o.size;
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
        const uint32_t arrow = hasArrowColor_ ? arrowColor_ : color_;
        const uint32_t dim = hasDimColor_ ? dimColor_ : ((color_ & 0x00FFFFFFu) | (((color_ >> 24) / 2) << 24));
        // 끄는 중 놓일 자리(앞·뒤는 선, 안은 칠한 행)
        const bool showDrop = dropItem_ != NONE && dropPlace_ != DropPlace::NONE && r->dragging() && r->dragSource() == this;
        for (size_t row = first; row < end; ++row) {
            const Item& it = items_[rows_[row]];
            const float y = y0 + float(row - first) * rowPx;
            if (rows_[row] == selected_) {
                Quad q;
                q.rect = Rect{ x0, y, w, rowPx };
                q.color = selectionColor_;
                list->add(*this, q);
            }
            if (showDrop && rows_[row] == dropItem_) {
                Quad q;
                q.color = dropColor_;
                const float line = yr::max(1.0f, std::round(2 * s));
                const float lx = x0 + float(depths_[row]) * indentPx;
                if (dropPlace_ == DropPlace::BEFORE) { q.rect = Rect{ lx, y, w - (lx - x0), line }; }
                else if (dropPlace_ == DropPlace::AFTER) { q.rect = Rect{ lx, y + rowPx - line, w - (lx - x0), line }; }
                else {
                    q.rect = Rect{ x0, y, w, rowPx };
                    q.color = (dropColor_ & 0x00FFFFFFu) | (((dropColor_ >> 24) / 3) << 24);
                }
                list->add(*this, q);
            }
            const float ax = x0 + float(depths_[row]) * indentPx;
            if (it.first != NONE) {
                // 화살표: 조각 넷으로 세모(접힘 ▶, 펼침 ▼)
                const float a = yr::min(indentPx, rowPx) * 0.4f, q4 = a * 0.25f;
                const float cx = ax + indentPx * 0.5f, cy = y + rowPx * 0.5f;
                for (int k = 0; k < 4; ++k) {
                    Quad q;
                    q.color = arrow;
                    const float l = a * (1.0f - 0.25f * float(k));
                    if (it.expanded) { q.rect = Rect{ cx - l * 0.5f, cy - a * 0.5f + q4 * float(k), l, q4 }; }
                    else { q.rect = Rect{ cx - a * 0.5f + q4 * float(k), cy - l * 0.5f, q4, l }; }
                    list->add(*this, q);
                }
            }
            if (fontCount_ == 0 || it.text.empty()) { continue; }
            if (it.laidSize != o.size || it.laidHeight != rowPx) {
                it.laidOk = it.layout.layout(it.text.data(), it.text.size(), o) == TextLayout::Result::OK;
                it.laidSize = o.size;
                it.laidHeight = rowPx;
            }
            if (!it.laidOk) { continue; }
            float tx = ax + indentPx, ty = y;
            if (!sdf_) {
                tx = std::round(tx);
                ty = std::round(ty);
            }
            list->addGlyphs(*this, it.layout, fonts_, fontCount_, tx, ty, it.dim ? dim : color_);
        }
    }

    bool TreeView::onEvent(const Event& event) {
        Root* r = root();
        if (!r || !enabled()) { return false; }
        buildRows();
        const float s = r->scale();
        const uint32_t before = selected_;
        if (event.type == EventType::WHEEL) {
            const float old = scroll_;
            setScroll(scroll_ - event.delta.y * 3 * rowHeight_);
            return scroll_ != old;
        }
        // 놓일 자리: 행의 위 1/4 앞, 아래 1/4 뒤, 가운데 안. 행 밖(아래 빈 곳)이면 맨 위 끝(item NONE, AFTER).
        auto dropAt = [&](vec2 local, uint32_t* item, DropPlace* place) {
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const float ly = (local.y - (rc.y + pd.top * s)) / s;
            *item = NONE;
            *place = DropPlace::NONE;
            if (!(s > 0) || local.x < rc.x || local.x >= rc.x + rc.width || local.y < rc.y || local.y >= rc.y + rc.height) { return; }
            const float viewH = (rc.height - (pd.top + pd.bottom) * s) / s;
            const size_t row = ly >= 0 && ly < std::floor(viewH / rowHeight_ + 1e-4f) * rowHeight_ ? size_t(scroll_ / rowHeight_ + 0.5f) + size_t(ly / rowHeight_)
                                                                                                  : rows_.size();
            if (row >= rows_.size()) {
                *place = DropPlace::AFTER;
                return;
            }
            const float f = ly / rowHeight_ - std::floor(ly / rowHeight_);
            *item = rows_[row];
            *place = f < 0.25f ? DropPlace::BEFORE : f > 0.75f ? DropPlace::AFTER : DropPlace::INSIDE;
        };
        if (event.type == EventType::POINTER_MOVE) {
            if (pressItem_ == NONE || event.pointer != pressPointer_) { return false; }
            if (!r->dragging()) {
                const float dx = event.pos.x - pressPos_.x, dy = event.pos.y - pressPos_.y;
                if (!draggable_ || dragOut_ || dx * dx + dy * dy <= 16 * s * s) { return true; }
                dragOut_ = true;
                r->beginDrag(event.pointer, this, String::number(pressItem_));
            }
            if (r->dragSource() != this) { return true; }
            uint32_t item = NONE;
            DropPlace place = DropPlace::NONE;
            vec2 local;
            if (toLocal(event.pos, &local)) { dropAt(local, &item, &place); }
            if (item != dropItem_ || place != dropPlace_) {
                dropItem_ = item;
                dropPlace_ = place;
                markDrawDirty();
            }
            return true;
        }
        if (event.type == EventType::POINTER_UP || event.type == EventType::POINTER_CANCEL) {
            if (event.pointer == pressPointer_) {
                pressItem_ = NONE;
                dragOut_ = false;
                if (dropItem_ != NONE || dropPlace_ != DropPlace::NONE) {
                    dropItem_ = NONE;
                    dropPlace_ = DropPlace::NONE;
                    markDrawDirty();
                }
            }
            return false;
        }
        if (event.type == EventType::DROP) {
            // 자기 위에 놓인 것: 놓인 항목·자리를 채워 다시 냄(다시 낸 것은 place 가 차 있어 그대로 올라감)
            if (event.place != DropPlace::NONE) { return false; }
            Event ev = event;
            uint32_t item = NONE;
            DropPlace place = DropPlace::NONE;
            dropAt(event.local, &item, &place);
            if (place == DropPlace::NONE) { place = DropPlace::AFTER; }
            ev.value = item == NONE ? -1.0f : float(item);
            ev.place = place;
            emit(ev);
            return true;
        }
        if (event.type == EventType::POINTER_DOWN && event.pointer == -2) {
            // 오른 단추: 누른 행을 고르고(바뀌면 CHANGE) CONTEXT(value = 항목, 행 밖이면 -1). 끌기·펼치기는 하지 않음.
            if (event.target != this || !(s > 0)) { return false; }
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const float ly = (event.local.y - (rc.y + pd.top * s)) / s;
            const float viewH = (rc.height - (pd.top + pd.bottom) * s) / s;
            const size_t row = (ly >= 0 && ly < std::floor(viewH / rowHeight_ + 1e-4f) * rowHeight_) ? size_t(scroll_ / rowHeight_ + 0.5f) + size_t(ly / rowHeight_)
                                                                                                     : rows_.size();
            const uint32_t item = row < rows_.size() ? rows_[row] : NONE;
            if (item != NONE) { setSelected(item); }
            if (selected_ != before) {
                Event ev;
                ev.type = EventType::CHANGE;
                ev.value = selected_ == NONE ? -1.0f : float(selected_);
                emit(ev);
            }
            Event ev;
            ev.type = EventType::CONTEXT;
            ev.pointer = event.pointer;
            ev.pos = event.pos;
            ev.value = item == NONE ? -1.0f : float(item);
            emit(ev);
            return true;
        }
        if (event.type == EventType::POINTER_DOWN) {
            if (event.target != this || !(s > 0)) { return false; }
            const Rect& rc = rect();
            const Edges& pd = layout().padding;
            const float ly = (event.local.y - (rc.y + pd.top * s)) / s, lx = (event.local.x - (rc.x + pd.left * s)) / s;
            const float viewH = (rc.height - (pd.top + pd.bottom) * s) / s;
            if (!(ly >= 0) || ly >= std::floor(viewH / rowHeight_ + 1e-4f) * rowHeight_) { return true; }
            const size_t row = size_t(scroll_ / rowHeight_ + 0.5f) + size_t(ly / rowHeight_);
            if (row >= rows_.size()) { return true; }
            const uint32_t item = rows_[row];
            pressItem_ = item;
            pressPointer_ = event.pointer;
            pressPos_ = event.pos;
            dragOut_ = false;
            const bool parentRow = items_[item].first != NONE;
            const float ax = float(depths_[row]) * indent_;
            const double now = TimePoint::now().sinceEpoch().seconds();
            if (parentRow && lx >= ax && lx < ax + indent_) { setExpanded(item, !items_[item].expanded); }
            else {
                if (parentRow && item == lastPressItem_ && now - lastPressTime_ < 0.4) {
                    setExpanded(item, !items_[item].expanded);
                    lastPressItem_ = NONE;
                }
                else {
                    lastPressItem_ = item;
                    lastPressTime_ = now;
                }
                setSelected(item);
            }
        }
        else if (event.type == EventType::KEY) {
            const Key k = event.key;
            if (event.target != this || !event.down) { return false; }
            if (k != Key::UP && k != Key::DOWN && k != Key::LEFT && k != Key::RIGHT && k != Key::HOME && k != Key::END) { return false; }
            if (rows_.empty()) { return true; }
            size_t at = rows_.size();
            for (size_t i = 0; i < rows_.size(); ++i) {
                if (rows_[i] == selected_) { at = i; }
            }
            const bool has = at < rows_.size();
            if (k == Key::UP) { setSelected(rows_[has && at > 0 ? at - 1 : 0]); }
            else if (k == Key::DOWN) { setSelected(rows_[has ? yr::min(at + 1, rows_.size() - 1) : 0]); }
            else if (k == Key::HOME) { setSelected(rows_[0]); }
            else if (k == Key::END) { setSelected(rows_.back()); }
            else if (!has) { setSelected(rows_[0]); }
            else if (k == Key::LEFT) {
                const Item& it = items_[selected_];
                if (it.first != NONE && it.expanded) { setExpanded(selected_, false); }
                else if (it.parent != NONE) { setSelected(it.parent); }
            }
            else if (k == Key::RIGHT) {
                const Item& it = items_[selected_];
                if (it.first != NONE && !it.expanded) { setExpanded(selected_, true); }
                else if (it.first != NONE) { setSelected(it.first); }
            }
            // 고른 행을 보이게
            buildRows();
            for (size_t i = 0; i < rows_.size() && s > 0; ++i) {
                if (rows_[i] != selected_) { continue; }
                const Edges& pd = layout().padding;
                const float view = (rect().height - (pd.top + pd.bottom) * s) / s;
                const float fit = yr::max(1.0f, std::floor(view / rowHeight_ + 1e-4f));
                const float top = float(i) * rowHeight_;
                if (top < scroll_) { setScroll(top); }
                else if (top + rowHeight_ > scroll_ + fit * rowHeight_) { setScroll(top - (fit - 1) * rowHeight_); }
            }
        }
        else { return false; }
        if (selected_ != before) {
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = selected_ == NONE ? -1.0f : float(selected_);
            emit(ev);
        }
        return true;
    }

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
                    collapseButton_->addClass("window-collapse");
                    collapseButton_->setProperty("text", collapsed_ ? "+" : "-");
                }
                closeButton_ = bar_->addChild("button");
                if (closeButton_) {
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
            Event ev;
            ev.type = event.target == closeButton_ ? EventType::CLOSE : EventType::CHANGE;
            if (ev.type == EventType::CHANGE) { setCollapsed(!collapsed_); }
            emit(ev);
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

    // ---- ContextMenu ----

    void ContextMenu::onPropertiesResolved() {
        // 닫힌 동안 보이지 않음(마크업의 visible 보다 앞섬). 항목은 세로로.
        resolvedLayout().mode = LayoutMode::COLUMN;
        resolvedLayout().align = Align::STRETCH;   // 메뉴 너비 = 가장 긴 항목, 항목은 그 너비로
        if (!open_) { resolvedLayout().visible = false; }
        setArrangeNotify(true);
    }

    void ContextMenu::open(vec2 pos, const Array<String>& items) {
        Root* r = root();
        if (!r || items.empty()) { return; }
        close();
        // 항목 단추는 다시 씀(이벤트 안의 버리기는 미뤄져 번호가 어긋나므로 버리지 않음): 모자라면 더하고 남는 것은 숨김
        String label;
        for (size_t i = 0; i < items.size(); ++i) {
            Element* it = i < childCount() ? child(i) : addChild("button");
            if (!it) { return; }
            if (!it->hasClass("menu-item")) {
                it->addClass("menu-item");
                it->setProperty("focusable", "true");
            }
            label.assign(items[i].size() && items[i][0] == '@' ? "@" : "");   // 이미 풀린 글
            label += items[i];
            it->setProperty("text", label);
            it->setProperty("enabled", "true");
            it->setProperty("visible", "true");
        }
        for (size_t i = items.size(); i < childCount(); ++i) { child(i)->setProperty("visible", "false"); }
        open_ = true;
        at_ = pos;
        // 놓인 자리 = 부모 내용 상자 왼쪽 위 + margin(층) — 부모 기준으로 옮겨 둠, 대상 밖은 onArranged 가 밂
        const float s = r->scale();
        const Element* p = parent();
        float ox = 0, oy = 0;
        if (p) {
            const Edges& pd = p->layout().padding;
            ox = p->rect().x + pd.left * s;
            oy = p->rect().y + pd.top * s;
        }
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%g 0 0 %g", double(s > 0 ? (pos.y - oy) / s : 0), double(s > 0 ? (pos.x - ox) / s : 0));
        setProperty("margin", buf);
        setProperty("visible", "true");
        r->pushLayer(this, true);
        r->setFocus(child(0));   // Escape(CANCEL)가 메뉴로 오게
    }

    void ContextMenu::close() {
        Root* r = root();
        if (!open_) { return; }
        open_ = false;
        if (r && layered()) { r->popLayer(this); }
        setProperty("visible", "false");
    }

    void ContextMenu::setItemEnabled(size_t index, bool enabled) {
        if (!open_ || index >= childCount()) { return; }
        child(index)->setProperty("enabled", enabled ? "true" : "false");
    }

    void ContextMenu::onArranged() {
        Root* r = root();
        if (!open_ || !r) { return; }
        // 대상 밖으로 나가면 안쪽으로 밂(오른쪽·아래 끝에 맞추고, 그래도 넘치면 왼쪽·위 끝)
        const float s = r->scale();
        const Rect& t = r->target();
        const Rect& me = rect();
        float x = me.x, y = me.y;
        if (x + me.width > t.x + t.width) { x = t.x + t.width - me.width; }
        if (y + me.height > t.y + t.height) { y = t.y + t.height - me.height; }
        if (x < t.x) { x = t.x; }
        if (y < t.y) { y = t.y; }
        if ((x == me.x && y == me.y) || !(s > 0)) { return; }
        const Element* p = parent();
        float ox = 0, oy = 0;
        if (p) {
            const Edges& pd = p->layout().padding;
            ox = p->rect().x + pd.left * s;
            oy = p->rect().y + pd.top * s;
        }
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%g 0 0 %g", double((y - oy) / s), double((x - ox) / s));
        setProperty("margin", buf);
    }

    bool ContextMenu::onEvent(const Event& event) {
        if (!open_) { return false; }
        if (event.type == EventType::CLICK && event.target && event.target->parent() == this) {
            size_t index = 0;
            while (child(index) != event.target) { ++index; }
            close();
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = float(index);
            emit(ev);
            return true;
        }
        if (event.type == EventType::OUTSIDE_PRESS && event.target == this) {
            close();
            return true;
        }
        if (event.type == EventType::NAVIGATE && event.navigation == Navigation::CANCEL) {
            close();
            return true;
        }
        return false;
    }

    // ---- NumberField ----

    void NumberField::onPropertiesResolved() {
        Text::onPropertiesResolved();
        bool found = false;
        hasMin_ = hasMax_ = false;
        step_ = 0.01f;
        precision_ = 3;
        threshold_ = 3;
        scientificAbove_ = 1e7f;
        for (const char* name : { "min", "max", "drag-step", "precision", "drag-threshold", "scientific-above" }) {
            const StringView n = name;
            const StringView v = property(n, &found);
            if (!found) { continue; }
            float f = 0;
            bool bad = !Values::parseFloat(v, &f);
            if (!bad && n == "min") {
                min_ = f;
                hasMin_ = true;
            }
            else if (!bad && n == "max") {
                max_ = f;
                hasMax_ = true;
            }
            else if (!bad && n == "drag-step") { step_ = f; }
            else if (!bad && n == "precision") {
                bad = f < 0 || f > 9 || f != std::floor(f);
                if (!bad) { precision_ = int(f); }
            }
            else if (!bad && n == "drag-threshold") {
                bad = f < 0;
                if (!bad) { threshold_ = f; }
            }
            else if (!bad && n == "scientific-above") {
                bad = !(f >= 0);
                if (!bad) { scientificAbove_ = f; }
            }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        const StringView v = property("value", &found);
        float next = value_;
        if (v != valueText_) {
            valueText_.assign(v.data(), v.size());
            float f = 0;
            if (!found) { next = 0; }
            else if (Values::parseFloat(v, &f)) { next = f; }
            else { LOGWITH("ui: bad value", type(), id(), "value", v); }
        }
        formatted_.clear();   // 자릿수가 바뀌었을 수 있으므로 다시 씀
        value_ = std::nanf("");
        setValue(next);
        if (!std::isfinite(value_)) {
            value_ = 0;
            setValue(0);
        }
    }

    void NumberField::setValue(float value) {
        if (!std::isfinite(value)) { return; }
        float v = value;
        if (hasMin_ && v < min_) { v = min_; }
        if (hasMax_ && v > max_) { v = max_; }
        if (v == value_ && !formatted_.empty()) { return; }
        value_ = v;
        char buf[64];
        // |값| > scientific-above 는 지수 표기(소수 자릿수 = precision — 빈 AABB 의 ±3.4e38 같은 값이 칸을 넘치지 않게)
        if (scientificAbove_ == 0 || std::fabs(v) > scientificAbove_) { std::snprintf(buf, sizeof(buf), "%.*e", precision_, double(v)); }
        else { std::snprintf(buf, sizeof(buf), "%.*f", precision_, double(v)); }
        formatted_ = buf;
        setShownOverride(field_ ? StringView() : StringView(formatted_));
    }

    void NumberField::finishEdit(bool commit, bool submit) {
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
        setShownOverride(formatted_);
        if (r && r->focus() == f) { r->setFocus(this); }
        removeChild(f);
        if (value_ != old) {
            Event ev;
            ev.type = EventType::CHANGE;
            ev.value = value_;
            emit(ev);
        }
        if (submit) {
            Event ev;
            ev.type = EventType::SUBMIT;
            emit(ev);
        }
    }

    CursorShape NumberField::cursorAt(vec2) const { return CursorShape::RESIZE_EW; }

    bool NumberField::onEvent(const Event& event) {
        Root* r = root();
        if (!r) { return false; }
        if (event.type == EventType::POINTER_CANCEL) {
            if (pressing_ && event.pointer == pointer_) {
                pressing_ = false;
                if (dragging_) {
                    dragging_ = false;
                    removeClass("dragging");
                }
            }
            return false;
        }
        const float s = r->scale();
        if (event.type == EventType::POINTER_DOWN) {
            if (event.target != this || field_ || pressing_ || !enabled()) { return false; }
            pressing_ = true;
            dragging_ = false;
            pointer_ = event.pointer;
            startX_ = lastX_ = event.pos.x;
            return true;
        }
        if (!pressing_ || event.pointer != pointer_ || !(s > 0)) { return false; }
        if (event.type == EventType::POINTER_MOVE) {
            const float dx = event.pos.x - startX_;
            if (!dragging_ && std::fabs(dx) > threshold_ * s) {
                dragging_ = true;
                addClass("dragging");
                lastX_ = startX_ + (dx > 0 ? threshold_ : -threshold_) * s;   // 문턱 뒤부터 셈
            }
            if (!dragging_) { return true; }
            const float d = (event.pos.x - lastX_) / s;
            lastX_ = event.pos.x;
            const float mult = event.shift ? 0.1f : event.control ? 10.0f : 1.0f;
            const float old = value_;
            setValue(value_ + d * step_ * mult);
            if (value_ != old) {
                Event ev;
                ev.type = EventType::CHANGE;
                ev.value = value_;
                emit(ev);
            }
            return true;
        }
        if (event.type != EventType::POINTER_UP) { return false; }
        pressing_ = false;
        if (dragging_) {
            dragging_ = false;
            removeClass("dragging");
            Event ev;
            ev.type = EventType::SUBMIT;
            emit(ev);
            return true;
        }
        // 끌지 않고 뗌: 입력 모드
        TextField* f = dynamic_cast<TextField*>(addChild("input"));
        if (!f) { YR_DEBUG_ALERT("NumberField: no input in the registry"); return true; }
        f->setProperty("text", formatted_);
        f->setProperty("width", "fill");
        f->setProperty("height", "fill");
        f->setProperty("focusable", "true");
        // 입력칸의 이벤트를 먼저 받음: 확정·취소, 입력 중 글 바뀜(CHANGE·SUBMIT)은 바깥에 보이지 않게 먹음.
        f->setEventHandler([this](Element&, const Event& ev) {
            if (!field_) { return false; }
            if (ev.type == EventType::BLUR) {
                finishEdit(true, false);
                return false;
            }
            if (ev.type == EventType::SUBMIT) {
                finishEdit(true, true);
                return true;
            }
            if (ev.type == EventType::KEY && ev.key == Key::ESCAPE && ev.down) {
                finishEdit(false, false);
                return true;
            }
            return ev.type == EventType::CHANGE;
        });
        field_ = f;
        setShownOverride(StringView());
        r->setFocus(f);
        return true;
    }

    // ---- Viewport ----

    void Viewport::setTexture(const Texture& texture) {
        texture_ = texture;
        markDrawDirty();
    }

    void Viewport::onPropertiesResolved() { setArrangeNotify(true); }

    void Viewport::onArranged() {
        const Root* r = root();
        if (!r) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        const float w = yr::max(0.0f, std::round(rc.width - (pd.left + pd.right) * s));
        const float h = yr::max(0.0f, std::round(rc.height - (pd.top + pd.bottom) * s));
        if (uint32_t(w) == pixelWidth_ && uint32_t(h) == pixelHeight_) { return; }
        pixelWidth_ = uint32_t(w);
        pixelHeight_ = uint32_t(h);
        Event ev;
        ev.type = EventType::RESIZE;
        ev.size = vec2{ w, h };
        emit(ev);
    }

    void Viewport::drawContent(DrawList* list) const {
        const Root* r = root();
        if (!r || !texture_ || pixelWidth_ == 0 || pixelHeight_ == 0) { return; }
        const float s = r->scale();
        const Rect& rc = rect();
        const Edges& pd = layout().padding;
        Quad q;
        q.rect = Rect{ rc.x + pd.left * s, rc.y + pd.top * s, float(pixelWidth_), float(pixelHeight_) };
        q.texture = &texture_;
        list->add(*this, q);
    }
}
