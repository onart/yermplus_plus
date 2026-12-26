// 여러 줄 글 편집기(TextArea, spec-48 ME). 선언은 yr_ui_components.h.
#include "yr_ui_components.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_root.h"
#include "yr_ui_values.h"
#include "../font/yr_font.h"
#include "../core/yr_log.h"
#include "../core/yr_algorithm.h"

#include <cmath>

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

    void TextArea::pasteText(StringView s) { change(s, false); }

    void TextArea::change(StringView s, bool all) {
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
        if (!enabled() || !comp_.empty()) { return; }
        if (all) {
            // 같은 글인지(줄 사이는 '\n')
            size_t at = 0;
            bool same = true;
            for (size_t l = 0; l < lines_.size() && same; ++l) {
                if (l > 0) { same = at < in.size() && in[at++] == U'\n'; }
                const Array<char32_t>& ln = lines_[l];
                same = same && in.size() - at >= ln.size() && yr::equal(ln.begin(), ln.end(), in.begin() + ptrdiff_t(at));
                at += ln.size();
            }
            if (same && at == in.size()) { return; }
            anchor_ = TextPosition{};
            caret_ = TextPosition{ uint32_t(lines_.size() - 1), uint32_t(lines_.back().size()) };
        }
        if (!replace(caret_, anchor_, in.data(), in.size(), Record::EDIT)) { return; }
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
