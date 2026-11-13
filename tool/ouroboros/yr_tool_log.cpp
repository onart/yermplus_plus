#include "yr_tool_log.h"
#include "../../src/font/yr_font.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_root.h"
#include "../../src/ui/yr_ui_values.h"

#include <algorithm>
#include <cmath>

namespace yr::tool {

    // ---- LogBuffer ----

    LogBuffer::~LogBuffer() { uninstall(); }

    void LogBuffer::install() {
        if (installed_) { return; }
        installed_ = true;
        previousUser_ = detail::logSinkUser.load();
        previous_ = setLogSink(&LogBuffer::sink, this);
    }

    void LogBuffer::uninstall() {
        if (!installed_) { return; }
        installed_ = false;
        setLogSink(previous_, previousUser_);
        previous_ = nullptr;
        previousUser_ = nullptr;
    }

    void LogBuffer::sink(LogLevel level, const char* line, size_t length, void* user) {
        LogBuffer* self = static_cast<LogBuffer*>(user);
        size_t n = length;
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) { --n; }
        {
            std::lock_guard<std::mutex> lock(self->mutex_);
            self->pending_.push_back(Line{ level, std::string(line, n) });
        }
        if (self->previous_) { self->previous_(level, line, length, self->previousUser_); }
    }

    void LogBuffer::drain(std::vector<Line>* out) {
        std::vector<Line> got;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            got.swap(pending_);
        }
        for (Line& l : got) { out->push_back(std::move(l)); }
    }

    // ---- LogList ----

    void LogList::onPropertiesResolved() {
        ui::Text::onPropertiesResolved();
        options_.wrap = false;
        options_.overflow = TextOverflow::NONE;
        options_.horizontalAlign = TextHorizontalAlign::LEFT;
        options_.verticalAlign = TextVerticalAlign::MIDDLE;
        options_.direction = TextDirection::HORIZONTAL;
        options_.collectCarets = false;
        rowHeight_ = 18;
        colors_[0] = color_;
        colors_[1] = 0xFF60D0FFu;
        colors_[2] = 0xFF6060FFu;
        bool found = false;
        for (const char* name : { "row-height", "info-color", "warning-color", "failure-color" }) {
            const std::string_view n = name;
            const std::string_view v = property(n, &found);
            if (!found) { continue; }
            float f = 0, c[4];
            bool bad = false;
            if (n == "row-height") {
                if (ui::Values::parseFloat(v, &f) && f > 0) { rowHeight_ = f; }
                else { bad = true; }
            }
            else if (ui::Values::parseColor(v, c)) {
                uint32_t rgba = 0;
                for (int k = 0; k < 4; ++k) { rgba |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                colors_[n == "info-color" ? 0 : n == "warning-color" ? 1 : 2] = rgba;
            }
            else { bad = true; }
            if (bad) { LOGWITH("ui: bad value", type(), id(), n, v); }
        }
        for (const Entry& e : lines_) { e.laidSize = -1; }
    }

    void LogList::append(LogLevel level, std::string_view text) {
        size_t n = text.size();
        while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) { --n; }
        Entry e;
        e.level = level;
        e.text.assign(text.data(), n);
        lines_.push_back(std::move(e));
        const uint64_t seq = firstSeq_ + lines_.size() - 1;
        if (show_[uint8_t(level) < 3 ? uint8_t(level) : 0]) { shownSeq_.push_back(seq); }
        while (lines_.size() > MAX_LINES) {
            lines_.pop_front();
            ++firstSeq_;
            if (!shownSeq_.empty() && shownSeq_.front() < firstSeq_) {
                shownSeq_.pop_front();
                if (top_ > 0) { --top_; }   // 같은 줄을 보게
            }
        }
        markDrawDirty();
    }

    void LogList::clearLines() {
        firstSeq_ += lines_.size();
        lines_.clear();
        shownSeq_.clear();
        top_ = 0;
        follow_ = true;
        markDrawDirty();
    }

    bool LogList::shown(LogLevel level) const noexcept { return uint8_t(level) < 3 && show_[uint8_t(level)]; }

    void LogList::setShown(LogLevel level, bool on) {
        const uint8_t k = uint8_t(level);
        if (k >= 3 || show_[k] == on) { return; }
        show_[k] = on;
        shownSeq_.clear();
        for (size_t i = 0; i < lines_.size(); ++i) {
            if (show_[uint8_t(lines_[i].level) < 3 ? uint8_t(lines_[i].level) : 0]) { shownSeq_.push_back(firstSeq_ + i); }
        }
        top_ = std::min(top_, shownSeq_.size());
        markDrawDirty();
    }

    std::string_view LogList::shownLine(size_t i) const {
        if (i >= shownSeq_.size()) { return {}; }
        return lines_[size_t(shownSeq_[i] - firstSeq_)].text;
    }

    void LogList::setTopRow(size_t row) {
        const ui::Root* r = root();
        const float s = r ? r->scale() : 1.0f;
        const ui::Edges& pd = layout().padding;
        const float view = s > 0 ? (rect().height - (pd.top + pd.bottom) * s) / s : 0.0f;
        const size_t fit = size_t(std::floor(std::max(0.0f, view) / rowHeight_ + 1e-4f));
        const size_t most = shownSeq_.size() > fit ? shownSeq_.size() - fit : 0;
        top_ = std::min(row, most);
        follow_ = top_ == most;
        markDrawDirty();
    }

    void LogList::measureContent(float, float, float* width, float* height) {
        *width = 0;
        *height = 0;
    }

    void LogList::drawContent(ui::DrawList* list) const {
        const ui::Root* r = root();
        if (!r || fontCount_ == 0) { return; }
        const float s = r->scale();
        const ui::Rect& rc = rect();
        const ui::Edges& pd = layout().padding;
        const float x0 = rc.x + pd.left * s, y0 = rc.y + pd.top * s;
        const float h = std::max(0.0f, rc.height - (pd.top + pd.bottom) * s);
        const float rowPx = rowHeight_ * s;
        if (!(rowPx > 0)) { return; }
        const size_t fit = size_t(std::floor(h / rowPx + 1e-4f));
        const size_t most = shownSeq_.size() > fit ? shownSeq_.size() - fit : 0;
        const size_t first = follow_ ? most : std::min(top_, most);
        const size_t end = std::min(shownSeq_.size(), first + fit);
        // 글자 크기: Text 와 같은 셈(비트맵이면 첫 글꼴의 가장 가까운 굽기)
        TextLayoutOptions o = options_;
        o.fonts = fonts_;
        o.fontCount = fontCount_;
        o.width = 0;
        o.height = rowPx;
        o.minSize = 0;
        o.size = fontSize_ * s;
        o.mode = sdf_ ? FontStrikeMode::SDF : FontStrikeMode::BITMAP;
        if (!sdf_) {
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
        for (size_t row = first; row < end; ++row) {
            const Entry& e = lines_[size_t(shownSeq_[row] - firstSeq_)];
            if (e.text.empty()) { continue; }
            if (e.laidSize != o.size || e.laidHeight != rowPx) {
                e.laidOk = e.layout.layout(e.text.data(), e.text.size(), o) == TextLayout::Result::OK;
                e.laidSize = o.size;
                e.laidHeight = rowPx;
            }
            if (!e.laidOk) { continue; }
            float y = y0 + float(row - first) * rowPx, x = x0;
            if (!sdf_) {
                x = std::round(x);
                y = std::round(y);
            }
            const uint8_t k = uint8_t(e.level) < 3 ? uint8_t(e.level) : 0;
            list->addGlyphs(*this, e.layout, fonts_, fontCount_, x, y, colors_[k]);
        }
    }

    bool LogList::onEvent(const ui::Event& event) {
        if (event.type != ui::EventType::WHEEL) { return false; }
        const ui::Root* r = root();
        const float s = r ? r->scale() : 1.0f;
        const ui::Edges& pd = layout().padding;
        const float view = s > 0 ? (rect().height - (pd.top + pd.bottom) * s) / s : 0.0f;
        const size_t fit = size_t(std::floor(std::max(0.0f, view) / rowHeight_ + 1e-4f));
        const size_t most = shownSeq_.size() > fit ? shownSeq_.size() - fit : 0;
        const size_t now = follow_ ? most : std::min(top_, most);
        const long long step = (long long)std::lround(-event.delta.y * 3.0f);
        const long long next = std::max(0LL, (long long)now + step);
        const size_t before = top_;
        const bool wasFollowing = follow_;
        setTopRow(size_t(next));
        return top_ != before || follow_ != wasFollowing;
    }
}
