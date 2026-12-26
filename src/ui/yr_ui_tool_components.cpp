// 툴용 성분(Split·TabGroup·ContextMenu·TreeView·NumberField·Viewport). 선언은 yr_ui_components.h.
#include "yr_ui_components.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_root.h"
#include "yr_ui_values.h"
#include "../font/yr_font.h"
#include "../core/yr_log.h"
#include "../core/yr_algorithm.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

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
                markPart(t);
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

    void TabGroup::choose(uint32_t index) {
        if (index >= pageCount() || index == selected_) { return; }
        setSelected(index);
        Event ev;
        ev.type = EventType::CHANGE;
        ev.value = float(index);
        emit(ev);
    }

    bool TabGroup::onEvent(const Event& event) {
        Root* r = root();
        if (!r) { return false; }
        const bool onTab = bar_ && event.target && event.target->parent() == bar_;
        if (event.type == EventType::CLICK && onTab) {
            uint32_t index = 0;
            while (bar_->child(index) != event.target) { ++index; }
            choose(index);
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

    void TreeView::emitChange(uint32_t before) {
        if (selected_ == before) { return; }
        Event ev;
        ev.type = EventType::CHANGE;
        ev.value = selected_ == NONE ? -1.0f : float(selected_);
        emit(ev);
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
            emitChange(before);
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
        emitChange(before);
        return true;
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
                markPart(it);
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

    void ContextMenu::choose(uint32_t index) {
        close();
        Event ev;
        ev.type = EventType::CHANGE;
        ev.value = float(index);
        emit(ev);
    }

    bool ContextMenu::onEvent(const Event& event) {
        if (!open_) { return false; }
        if (event.type == EventType::CLICK && event.target && event.target->parent() == this) {
            uint32_t index = 0;
            while (child(index) != event.target) { ++index; }
            choose(index);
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
        emitChange(old, submit);
    }

    void NumberField::emitChange(float old, bool submit) {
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
            emitChange(old, false);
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
        markPart(f);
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
