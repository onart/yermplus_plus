#include "yr_ui_root.h"
#include "yr_ui_document.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_style.h"
#include "yr_ui_values.h"
#include "../core/yr_log.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yr::ui {

    /// 색인에 든 선택자 하나.
    struct Root::StyleRef {
        const StyleSheet* sheet;
        uint32_t rule;
        uint32_t selector;
        /// 규칙 순서(스타일 순서 → 스타일 안 규칙 순서). 같은 우선순위면 큰 쪽이 이깁니다.
        uint32_t order;
    };

    Root::Root() = default;
    Root::~Root() {
        // 트리가 문서의 글을 가리키므로 문서 핸들보다 먼저 놓습니다.
        top_.reset();
    }

    Root::Result Root::build(const AssetRef<Document>& document) {
        if (!document.get()) { return Result::NO_DOCUMENT; }
        return build(document.get(), new detail::RefHolder<Document, false>(document));
    }

    Root::Result Root::build(const AssetRefMT<Document>& document) {
        if (!document.get()) { return Result::NO_DOCUMENT; }
        return build(document.get(), new detail::RefHolder<Document, true>(document));
    }

    Root::Result Root::build(const Document* doc, detail::ErasedRef* owner) {
        // 옛 트리는 옛 문서의 글을 가리키므로 먼저 버립니다.
        top_.reset();
        ids_.clear();
        styleRefs_.clear();
        byId_.clear();
        byClass_.clear();
        byType_.clear();
        owner_.reset(owner);
        document_ = doc;

        // ---- 스타일 색인 ----
        uint32_t order = 0;
        for (const StyleSheet* sheet : doc->styles()) {
            const XmlTree& st = sheet->tree();
            for (uint32_t r = 0; r < uint32_t(sheet->rules().size()); ++r, ++order) {
                const StyleSheet::Rule& rule = sheet->rules()[r];
                for (uint32_t s = rule.firstSelector; s < rule.firstSelector + rule.selectorCount; ++s) {
                    const StyleSheet::Selector& sel = sheet->selectors()[s];
                    const uint32_t index = uint32_t(styleRefs_.size());
                    styleRefs_.push_back(StyleRef{ sheet, r, s, order });
                    if (sel.id.size) { byId_[st.str(sel.id)].push_back(index); }
                    else if (sel.classCount) { byClass_[st.str(sheet->classes()[sel.firstClass])].push_back(index); }
                    else { byType_[st.str(sel.type)].push_back(index); }
                }
            }
        }

        // ---- 트리. 노드 번호가 문서 순서라 부모가 늘 먼저 만들어집니다 ----
        const XmlTree& t = doc->tree();
        std::vector<Element*> byNode(t.nodeCount(), nullptr);
        for (uint32_t i = 0; i < t.nodeCount(); ++i) {
            const XmlTree::Node& n = t.node(i);
            auto owned = std::make_unique<Element>();
            Element* e = owned.get();
            e->root_ = this;
            e->node_ = i;
            e->type_ = t.str(n.name);
            e->text_ = t.str(n.text);
            bool found = false;
            e->id_ = t.attributeValue(i, "id", &found);
            if (!e->id_.empty()) { ids_.emplace(e->id_, e); }   // 겹치면 앞 것(문서가 읽을 때 알림)
            const std::string_view cls = t.attributeValue(i, "class", &found);
            size_t pos = 0;
            for (std::string_view w = Values::nextWord(cls, &pos); !w.empty(); w = Values::nextWord(cls, &pos)) {
                if (!e->hasClass(w)) { e->classes_.push_back(w); }
            }
            byNode[i] = e;
            if (n.parent == XmlTree::NONE) { top_ = std::move(owned); }
            else {
                e->parent_ = byNode[n.parent];
                e->parent_->children_.push_back(std::move(owned));
            }
        }
        restyle(top_.get());
        forceArrange_ = true;
        drawDirty_ = true;
        return Result::OK;
    }

    void Root::restyle(Element* start) {
        const XmlTree& t = document_->tree();
        std::vector<Element*> stack{ start };
        std::vector<std::pair<uint64_t, uint32_t>> matches;            // (우선순위 열쇠, styleRefs_ 번호)
        std::vector<const std::vector<uint32_t>*> lists;
        std::vector<Element::Property> pending;                         // 낮은 우선순위부터
        while (!stack.empty()) {
            Element* e = stack.back();
            stack.pop_back();

            // ---- 맞는 선택자. 성분의 id·클래스·종류로 색인을 보고, 복합 선택자 전체를 확인합니다 ----
            matches.clear();
            lists.clear();
            if (!e->id_.empty()) {
                auto it = byId_.find(e->id_);
                if (it != byId_.end()) { lists.push_back(&it->second); }
            }
            for (std::string_view c : e->classes_) {
                auto it = byClass_.find(c);
                if (it != byClass_.end()) { lists.push_back(&it->second); }
            }
            {
                auto it = byType_.find(e->type_);
                if (it != byType_.end()) { lists.push_back(&it->second); }
            }
            for (const std::vector<uint32_t>* list : lists) {
                for (uint32_t ri : *list) {
                    const StyleRef& ref = styleRefs_[ri];
                    const XmlTree& st = ref.sheet->tree();
                    const StyleSheet::Selector& sel = ref.sheet->selectors()[ref.selector];
                    bool ok = (!sel.type.size || st.str(sel.type) == e->type_) && (!sel.id.size || st.str(sel.id) == e->id_);
                    for (uint32_t c = sel.firstClass; ok && c < sel.firstClass + sel.classCount; ++c) {
                        ok = e->hasClass(st.str(ref.sheet->classes()[c]));
                    }
                    if (!ok) { continue; }
                    // 한 규칙의 선택자 여럿이 함께 맞으면(클래스 둘로 두 번 찾는 등) 같은 규칙이 두 번 들어가도 결과는 같습니다.
                    matches.emplace_back((uint64_t(sel.specificity) << 32) | ref.order, ri);
                }
            }
            std::sort(matches.begin(), matches.end());

            // ---- 낮은 우선순위부터 모은 뒤, 뒤(높은 쪽)부터 이름마다 처음 것만 남깁니다 ----
            pending.clear();
            for (const auto& m : matches) {
                const StyleRef& ref = styleRefs_[m.second];
                const XmlTree& st = ref.sheet->tree();
                const XmlTree::Node& rn = st.node(ref.sheet->rules()[ref.rule].node);
                for (uint32_t a = rn.firstAttribute; a < rn.firstAttribute + rn.attributeCount; ++a) {
                    const std::string_view name = st.str(st.attribute(a).name);
                    if (name == "select") { continue; }
                    pending.push_back(Element::Property{ name, st.str(st.attribute(a).value) });
                }
            }
            {
                const XmlTree::Node& n = t.node(e->node_);
                for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
                    const std::string_view name = t.str(t.attribute(a).name);
                    if (name == "id" || name == "class") { continue; }
                    // 최상위 요소의 문서 값(Document 가 읽음)
                    if (e->node_ == 0 && (name == "reference" || name == "style" || name == "strings")) { continue; }
                    pending.push_back(Element::Property{ name, t.str(t.attribute(a).value) });
                }
            }
            for (const auto& kv : e->sets_) { pending.push_back(Element::Property{ kv.first, kv.second }); }
            e->properties_.clear();
            for (size_t i = pending.size(); i-- > 0;) {
                bool seen = false;
                for (const Element::Property& p : e->properties_) { seen = seen || p.name == pending[i].name; }
                if (!seen) { e->properties_.push_back(pending[i]); }
            }
            // 물려받기(축 3: 글자 값만). 부모는 먼저 풀렸습니다.
            if (e->parent_) {
                static const std::string_view INHERITED[] = { "font", "font-size", "text-color" };
                for (std::string_view name : INHERITED) {
                    bool mine = false, theirs = false;
                    e->property(name, &mine);
                    if (mine) { continue; }
                    const std::string_view v = e->parent_->property(name, &theirs);
                    if (theirs) { e->properties_.push_back(Element::Property{ name, v }); }
                }
            }

            // ---- 배치·그리기 속성 풀기. 틀린 값은 알리고 기본값 ----
            Layout L;
            float rotation = 0, scale = 1, opacity = 1;
            vec2 offset{ 0, 0 };
            uint32_t background = 0, tint = 0xFFFFFFFFu;
            bool hasBackground = false, clip = false;
            const Atlas* imageAtlas = nullptr;
            const Atlas::Region* imageRegion = nullptr;
            for (const Element::Property& p : e->properties_) {
                bool bad = false;
                if (p.name == "width" || p.name == "height") {
                    SizeSpec* spec = p.name == "width" ? &L.width : &L.height;
                    size_t pos = 0;
                    const std::string_view w0 = Values::nextWord(p.value, &pos);
                    const std::string_view w1 = Values::nextWord(p.value, &pos);
                    const std::string_view w2 = Values::nextWord(p.value, &pos);
                    float v = 0;
                    if (w0 == "fit" && w1.empty()) { *spec = SizeSpec{ SizeMode::FIT, 0 }; }
                    else if (w0 == "fill" && w1.empty()) { *spec = SizeSpec{ SizeMode::FILL, 1 }; }
                    else if (w0 == "fill" && w2.empty() && Values::parseFloat(w1, &v) && v > 0) { *spec = SizeSpec{ SizeMode::FILL, v }; }
                    else if (w1.empty() && Values::parseFloat(w0, &v) && v >= 0) { *spec = SizeSpec{ SizeMode::FIXED, v }; }
                    else { bad = true; }
                }
                else if (p.name == "margin" || p.name == "padding") {
                    Edges* edges = p.name == "margin" ? &L.margin : &L.padding;
                    float v[4];
                    const int n = Values::parseFloats(p.value, v, 4);
                    if (n == 1) { *edges = Edges{ v[0], v[0], v[0], v[0] }; }
                    else if (n == 2) { *edges = Edges{ v[1], v[0], v[1], v[0] }; }
                    else if (n == 4) { *edges = Edges{ v[3], v[0], v[1], v[2] }; }   // 위 오른 아래 왼
                    else { bad = true; }
                }
                else if (p.name == "anchor") {
                    static const std::string_view NAMES[] = { "top-left", "top", "top-right", "left", "center", "right", "bottom-left", "bottom", "bottom-right" };
                    bad = true;
                    for (int i = 0; i < 9; ++i) {
                        if (p.value == NAMES[i]) { L.anchor = Anchor(i); bad = false; }
                    }
                }
                else if (p.name == "layout") {
                    if (p.value == "anchor") { L.mode = LayoutMode::ANCHOR; }
                    else if (p.value == "row") { L.mode = LayoutMode::ROW; }
                    else if (p.value == "column") { L.mode = LayoutMode::COLUMN; }
                    else { bad = true; }
                }
                else if (p.name == "align") {
                    if (p.value == "start") { L.align = Align::START; }
                    else if (p.value == "center") { L.align = Align::CENTER; }
                    else if (p.value == "end") { L.align = Align::END; }
                    else if (p.value == "stretch") { L.align = Align::STRETCH; }
                    else { bad = true; }
                }
                else if (p.name == "visible") {
                    if (p.value == "true") { L.visible = true; }
                    else if (p.value == "false") { L.visible = false; }
                    else { bad = true; }
                }
                else if (p.name == "gap") { bad = !Values::parseFloat(p.value, &L.gap) || L.gap < 0; }
                else if (p.name == "rotation") { bad = !Values::parseFloat(p.value, &rotation); }
                else if (p.name == "scale") { bad = !Values::parseFloat(p.value, &scale); }
                else if (p.name == "opacity") { bad = !Values::parseFloat(p.value, &opacity) || opacity < 0 || opacity > 1; }
                else if (p.name == "offset") {
                    float v[2];
                    if (Values::parseFloats(p.value, v, 2) == 2) { offset = vec2{ v[0], v[1] }; }
                    else { bad = true; }
                }
                else if (p.name == "background" || p.name == "tint") {
                    float c[4];
                    if (Values::parseColor(p.value, c)) {
                        uint32_t packed = 0;
                        for (int k = 0; k < 4; ++k) { packed |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                        if (p.name == "background") {
                            background = packed;
                            hasBackground = true;
                        }
                        else { tint = packed; }
                    }
                    else { bad = true; }
                }
                else if (p.name == "clip") {
                    if (p.value == "true") { clip = true; }
                    else if (p.value == "false") { clip = false; }
                    else { bad = true; }
                }
                else if (p.name == "image") {
                    // 아틀라스 경로#구획
                    const size_t hash = p.value.find('#');
                    imageAtlas = hash == std::string_view::npos ? nullptr : document_->atlas(p.value.substr(0, hash));
                    imageRegion = imageAtlas ? imageAtlas->region(p.value.substr(hash + 1)) : nullptr;
                    if (!imageRegion) {
                        imageAtlas = nullptr;
                        bad = true;
                    }
                }
                if (bad) {
                    LOGWITH("ui: bad value", e->type_, e->id_, p.name, p.value);
                    if (p.name == "gap") { L.gap = 0; }
                    if (p.name == "rotation") { rotation = 0; }
                    if (p.name == "scale") { scale = 1; }
                    if (p.name == "opacity") { opacity = 1; }
                    // background·tint·clip·image 는 틀린 값이면 대입하지 않으므로 기본값 그대로입니다(같은 이름은 하나뿐).
                }
            }
            e->layout_ = L;
            e->rotation_ = rotation;
            e->scale_ = scale;
            e->offset_ = offset;
            e->opacity_ = opacity;
            e->background_ = background;
            e->hasBackground_ = hasBackground;
            e->tint_ = tint;
            e->clip_ = clip;
            e->imageAtlas_ = imageAtlas;
            e->imageRegion_ = imageRegion;
            e->measureDirty_ = true;
            e->arrangeDirty_ = true;
            e->onPropertiesResolved();
            for (size_t i = e->children_.size(); i-- > 0;) { stack.push_back(e->children_[i].get()); }
        }
        start->markLayoutDirty();
    }

    void Root::setTarget(const Rect& pixels) {
        if (pixels.x == target_.x && pixels.y == target_.y && pixels.width == target_.width && pixels.height == target_.height) { return; }
        target_ = pixels;
        forceArrange_ = true;
        drawDirty_ = true;
    }

    void Root::setScale(float scale) {
        if (!(scale > 0) || !std::isfinite(scale)) {
            LOGWITH("ui: bad scale", scale);
            return;
        }
        if (scale == userScale_) { return; }
        userScale_ = scale;
        forceArrange_ = true;
        drawDirty_ = true;
    }

    float Root::scale() const noexcept {
        if (document_ && document_->referenceWidth() > 0) {
            return std::min(target_.width / document_->referenceWidth(), target_.height / document_->referenceHeight());
        }
        return userScale_;
    }

    Element* Root::find(std::string_view id) const {
        auto it = ids_.find(id);
        return it == ids_.end() ? nullptr : it->second;
    }

    void Root::update() {
        if (!top_) { return; }
        const float s = scale();
        if (!(s > 0) || !std::isfinite(s)) { return; }   // 대상이 0(최소화 등): 놓지 않음
        const float w = target_.width / s, h = target_.height / s;
        // 최상위 성분은 늘 대상 전체입니다.
        Layout& L = top_->layout_;
        L.width = SizeSpec{ SizeMode::FIXED, w };
        L.height = SizeSpec{ SizeMode::FIXED, h };
        L.margin = Edges{};
        if (forceArrange_) { top_->measureDirty_ = true; }
        measure(top_.get(), w, h);
        arrange(top_.get(), Rect{ 0, 0, w, h });
        forceArrange_ = false;
    }

    void Root::measure(Element* e, float availWidth, float availHeight) {
        if (!e->measureDirty_ && availWidth == e->availWidth_ && availHeight == e->availHeight_) { return; }
        e->measureDirty_ = false;
        e->availWidth_ = availWidth;
        e->availHeight_ = availHeight;
        const Layout& L = e->layout_;
        if (!L.visible) {
            e->desiredWidth_ = 0;
            e->desiredHeight_ = 0;
            return;
        }
        constexpr float INF = std::numeric_limits<float>::infinity();
        const float avail[2] = { availWidth, availHeight };
        const float marginLo[2] = { L.margin.left, L.margin.top }, marginHi[2] = { L.margin.right, L.margin.bottom };
        const float padLo[2] = { L.padding.left, L.padding.top }, padHi[2] = { L.padding.right, L.padding.bottom };
        const SizeSpec spec[2] = { L.width, L.height };
        // 원하는 크기: 고정이면 그 값, 내용에 맞춤·채움이면 내용 크기. 채움은 원하는 크기로는 내용만 내고(내용에 맞춘 부모가 채움 자식
        // 때문에 커지지 않게) 실제로 채우는 것은 놓기입니다. 하위가 쓸 수 있는 내용 상자는 고정이면 그 값, 아니면 받은 크기에서 셉니다.
        float size[2] = { 0, 0 }, inner[2] = { 0, 0 };
        for (int k = 0; k < 2; ++k) {
            const float boxAvail = std::max(0.0f, avail[k] - marginLo[k] - marginHi[k]);
            const bool fixed = spec[k].mode == SizeMode::FIXED;
            if (fixed) { size[k] = spec[k].value; }
            inner[k] = std::max(0.0f, (fixed ? size[k] : boxAvail) - padLo[k] - padHi[k]);
        }

        float content[2] = { 0, 0 };
        if (L.mode == LayoutMode::ANCHOR) {
            for (const auto& c : e->children_) {
                measure(c.get(), inner[0], inner[1]);
                content[0] = std::max(content[0], c->desiredWidth_);
                content[1] = std::max(content[1], c->desiredHeight_);
            }
        }
        else if (L.mode == LayoutMode::ROW || L.mode == LayoutMode::COLUMN) {
            // 쌓기: 주축 m, 교차축 x. 채우지 않는 자식은 주축 제한 없이 재고, 채우는 자식은 남는 길이를 비중으로 나눠 잽니다.
            // 채우는 자식의 여백은 남는 길이에서 먼저 뺍니다(놓기와 같은 셈).
            const int m = L.mode == LayoutMode::ROW ? 0 : 1, x = 1 - m;
            float sum = 0, cross = 0, totalWeight = 0;
            uint32_t visible = 0;
            for (const auto& c : e->children_) {
                if (!c->layout_.visible) { measure(c.get(), 0, 0); continue; }
                ++visible;
                const SizeSpec cs = m == 0 ? c->layout_.width : c->layout_.height;
                if (cs.mode == SizeMode::FILL) {
                    totalWeight += cs.value;
                    sum += m == 0 ? c->layout_.margin.left + c->layout_.margin.right : c->layout_.margin.top + c->layout_.margin.bottom;
                    continue;
                }
                float a[2];
                a[m] = INF;
                a[x] = inner[x];
                measure(c.get(), a[0], a[1]);
                const float d[2] = { c->desiredWidth_, c->desiredHeight_ };
                sum += d[m];
                cross = std::max(cross, d[x]);
            }
            const float gaps = visible > 1 ? L.gap * float(visible - 1) : 0.0f;
            const float remaining = std::max(0.0f, inner[m] - sum - gaps);
            for (const auto& c : e->children_) {
                if (!c->layout_.visible) { continue; }
                const SizeSpec cs = m == 0 ? c->layout_.width : c->layout_.height;
                if (cs.mode != SizeMode::FILL) { continue; }
                const float marginMain = m == 0 ? c->layout_.margin.left + c->layout_.margin.right : c->layout_.margin.top + c->layout_.margin.bottom;
                float a[2];
                a[m] = std::isfinite(inner[m]) ? remaining * cs.value / totalWeight + marginMain : INF;
                a[x] = inner[x];
                measure(c.get(), a[0], a[1]);
                const float d[2] = { c->desiredWidth_, c->desiredHeight_ };
                sum += d[m] - marginMain;   // 여백은 앞에서 더함
                cross = std::max(cross, d[x]);
            }
            content[m] = sum + gaps;
            content[x] = cross;
        }
        else {
            YR_DEBUG_ALERT("ui: unexpected layout mode", int(L.mode));
        }
        float cw = 0, ch = 0;
        e->measureContent(inner[0], inner[1], &cw, &ch);
        content[0] = std::max(content[0], cw);
        content[1] = std::max(content[1], ch);
        for (int k = 0; k < 2; ++k) {
            if (spec[k].mode != SizeMode::FIXED) { size[k] = content[k] + padLo[k] + padHi[k]; }
        }
        e->desiredWidth_ = size[0] + marginLo[0] + marginHi[0];
        e->desiredHeight_ = size[1] + marginLo[1] + marginHi[1];
    }

    void Root::arrange(Element* e, const Rect& box) {
        const bool same = box.x == e->box_.x && box.y == e->box_.y && box.width == e->box_.width && box.height == e->box_.height;
        if (!forceArrange_ && !e->arrangeDirty_ && same) { return; }
        e->box_ = box;
        e->arrangeDirty_ = false;
        const Layout& L = e->layout_;
        // 화면 픽셀: 모서리를 반올림(이웃한 성분 사이에 틈이 생기지 않게 크기가 아니라 모서리를)
        const float s = scale();
        const float x0 = std::round(target_.x + box.x * s), y0 = std::round(target_.y + box.y * s);
        const float x1 = std::round(target_.x + (box.x + box.width) * s), y1 = std::round(target_.y + (box.y + box.height) * s);
        e->rect_ = Rect{ x0, y0, x1 - x0, y1 - y0 };
        if (!L.visible) {
            e->rect_.width = 0;
            e->rect_.height = 0;
            return;
        }
        // 재었던 크기와 다른 상자(채움·늘이기)면 그 크기로 다시 잽니다(하위의 내용이 상자를 따르게).
        const float mw = box.width + L.margin.left + L.margin.right, mh = box.height + L.margin.top + L.margin.bottom;
        if (e->desiredWidth_ != mw || e->desiredHeight_ != mh) { measure(e, mw, mh); }

        const float innerPos[2] = { box.x + L.padding.left, box.y + L.padding.top };
        const float innerSize[2] = { std::max(0.0f, box.width - L.padding.left - L.padding.right), std::max(0.0f, box.height - L.padding.top - L.padding.bottom) };
        if (L.mode == LayoutMode::ANCHOR) {
            for (const auto& c : e->children_) {
                const Layout& cl = c->layout_;
                if (!cl.visible) {
                    arrange(c.get(), Rect{ innerPos[0], innerPos[1], 0, 0 });
                    continue;
                }
                const SizeSpec spec[2] = { cl.width, cl.height };
                const float lo[2] = { cl.margin.left, cl.margin.top }, hi[2] = { cl.margin.right, cl.margin.bottom };
                const float desired[2] = { c->desiredWidth_, c->desiredHeight_ };
                // 앵커 번호 = 줄 × 3 + 칸: 칸이 가로(왼·가운데·오른), 줄이 세로(위·가운데·아래)
                const int place[2] = { int(cl.anchor) % 3, int(cl.anchor) / 3 };
                float pos[2], size[2];
                for (int k = 0; k < 2; ++k) {
                    if (spec[k].mode == SizeMode::FIXED) { size[k] = spec[k].value; }
                    else if (spec[k].mode == SizeMode::FILL) { size[k] = innerSize[k] - lo[k] - hi[k]; }
                    else if (spec[k].mode == SizeMode::FIT) { size[k] = desired[k] - lo[k] - hi[k]; }
                    else { YR_DEBUG_ALERT("ui: unexpected size mode", int(spec[k].mode)); size[k] = 0; }
                    size[k] = std::max(0.0f, size[k]);
                    if (place[k] == 0) { pos[k] = innerPos[k] + lo[k]; }
                    else if (place[k] == 1) { pos[k] = innerPos[k] + lo[k] + (innerSize[k] - lo[k] - hi[k] - size[k]) * 0.5f; }
                    else if (place[k] == 2) { pos[k] = innerPos[k] + innerSize[k] - hi[k] - size[k]; }
                    else { YR_DEBUG_ALERT("ui: unexpected anchor", int(cl.anchor)); pos[k] = innerPos[k]; }
                }
                arrange(c.get(), Rect{ pos[0], pos[1], size[0], size[1] });
            }
            return;
        }
        // 쌓기
        if (L.mode != LayoutMode::ROW && L.mode != LayoutMode::COLUMN) {
            YR_DEBUG_ALERT("ui: unexpected layout mode", int(L.mode));
            return;
        }
        const int m = L.mode == LayoutMode::ROW ? 0 : 1, x = 1 - m;
        float sum = 0, totalWeight = 0;
        uint32_t visible = 0;
        for (const auto& c : e->children_) {
            const Layout& cl = c->layout_;
            if (!cl.visible) { continue; }
            ++visible;
            const SizeSpec cs = m == 0 ? cl.width : cl.height;
            const float lo = m == 0 ? cl.margin.left : cl.margin.top, hi = m == 0 ? cl.margin.right : cl.margin.bottom;
            if (cs.mode == SizeMode::FILL) {
                totalWeight += cs.value;
                sum += lo + hi;
            }
            else {
                sum += m == 0 ? c->desiredWidth_ : c->desiredHeight_;
            }
        }
        const float gaps = visible > 1 ? L.gap * float(visible - 1) : 0.0f;
        const float remaining = std::max(0.0f, innerSize[m] - sum - gaps);
        float cursor = innerPos[m];
        for (const auto& c : e->children_) {
            const Layout& cl = c->layout_;
            if (!cl.visible) {
                arrange(c.get(), Rect{ innerPos[0], innerPos[1], 0, 0 });
                continue;
            }
            const SizeSpec spec[2] = { cl.width, cl.height };
            const float lo[2] = { cl.margin.left, cl.margin.top }, hi[2] = { cl.margin.right, cl.margin.bottom };
            const float desired[2] = { c->desiredWidth_, c->desiredHeight_ };
            float pos[2], size[2];
            if (spec[m].mode == SizeMode::FILL) { size[m] = remaining * spec[m].value / totalWeight; }
            else if (spec[m].mode == SizeMode::FIXED) { size[m] = spec[m].value; }
            else if (spec[m].mode == SizeMode::FIT) { size[m] = desired[m] - lo[m] - hi[m]; }
            else { YR_DEBUG_ALERT("ui: unexpected size mode", int(spec[m].mode)); size[m] = 0; }
            size[m] = std::max(0.0f, size[m]);
            if (spec[x].mode == SizeMode::FIXED) { size[x] = spec[x].value; }
            else if (spec[x].mode == SizeMode::FILL || (spec[x].mode == SizeMode::FIT && L.align == Align::STRETCH)) { size[x] = innerSize[x] - lo[x] - hi[x]; }
            else if (spec[x].mode == SizeMode::FIT) { size[x] = desired[x] - lo[x] - hi[x]; }
            else { YR_DEBUG_ALERT("ui: unexpected size mode", int(spec[x].mode)); size[x] = 0; }
            size[x] = std::max(0.0f, size[x]);
            if (L.align == Align::CENTER) { pos[x] = innerPos[x] + lo[x] + (innerSize[x] - lo[x] - hi[x] - size[x]) * 0.5f; }
            else if (L.align == Align::END) { pos[x] = innerPos[x] + innerSize[x] - hi[x] - size[x]; }
            else if (L.align == Align::START || L.align == Align::STRETCH) { pos[x] = innerPos[x] + lo[x]; }
            else { YR_DEBUG_ALERT("ui: unexpected align", int(L.align)); pos[x] = innerPos[x] + lo[x]; }
            pos[m] = cursor + lo[m];
            cursor += lo[m] + size[m] + hi[m] + L.gap;
            arrange(c.get(), Rect{ pos[0], pos[1], size[0], size[1] });
        }
    }

    void Root::buildDrawList(DrawList* list) {
        if (!list) { YR_DEBUG_ALERT("Root::buildDrawList: nullptr"); return; }
        if (!drawDirty_ && lastList_ == list && lastListVersion_ == list->version_) { return; }
        list->clear();
        ++drawSerial_;
        const float s = scale();
        if (top_ && s > 0 && std::isfinite(s)) { draw(top_.get(), Affine{}, Affine{}, false, Rect{}, 1.0f, list); }
        drawDirty_ = false;
        lastList_ = list;
        lastListVersion_ = list->version_;
    }

    void Root::draw(Element* e, const Affine& parent, const Affine& clip, bool clipped, const Rect& cull, float opacity, DrawList* list) {
        if (!e->layout_.visible) { return; }
        const float op = opacity * e->opacity_;
        const float k = e->scale_;
        if (!(op > 0) || !(k != 0) || !std::isfinite(k) || !std::isfinite(e->rotation_) || !std::isfinite(e->offset_.x) || !std::isfinite(e->offset_.y)) { return; }
        const float s = scale();
        const Rect& r = e->rect_;

        // 자기 변환: 사각형 가운데를 중심으로 배율·회전(도, 시계 방향 — y 가 아래라 표준 회전 행렬), 그다음 offset(UI 단위).
        const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
        const float rad = e->rotation_ * (3.14159265358979f / 180.0f);
        const float cs = std::cos(rad) * k, sn = std::sin(rad) * k;
        const Affine local{ cs, sn, -sn, cs, cx + e->offset_.x * s - (cs * cx - sn * cy), cy + e->offset_.y * s - (sn * cx + cs * cy) };
        const Affine world = parent * local;
        e->world_ = world;
        e->clipMap_ = clipped ? clip * local : Affine{};
        e->cull_ = cull;
        e->hasClipState_ = clipped;
        e->drawOpacity_ = op;
        e->drawSerial_ = drawSerial_;

        // 자기 그림: 배경 → 그림 → 내용.
        if (e->hasBackground_) {
            Quad q;
            q.rect = r;
            q.color = e->background_;
            list->add(*e, q);
        }
        if (e->imageRegion_) { list->addRegion(*e, r, *e->imageAtlas_, *e->imageRegion_, s, e->tint_); }
        e->drawContent(list);
        if (e->children_.empty()) { return; }

        // 자식의 클립. 클립하지 않으면 이 성분의 것을 그대로(이 성분의 놓인 좌표 기준).
        Affine childClip = e->clipMap_;
        bool childClipped = clipped;
        Rect childCull = cull;
        if (e->clip_) {
            const Edges& pd = e->layout_.padding;
            float bx0 = r.x + pd.left * s, by0 = r.y + pd.top * s;
            float bx1 = r.x + r.width - pd.right * s, by1 = r.y + r.height - pd.bottom * s;
            if (clipped) {
                // 바깥 클립(0~1)을 이 성분의 좌표로 옮긴 경계 상자와 겹침(같은 각이면 정확).
                Affine inv;
                if (!e->clipMap_.inverse(&inv)) { return; }
                const vec2 c[4] = { inv.apply(0, 0), inv.apply(1, 0), inv.apply(0, 1), inv.apply(1, 1) };
                bx0 = std::max(bx0, std::min(std::min(c[0].x, c[1].x), std::min(c[2].x, c[3].x)));
                bx1 = std::min(bx1, std::max(std::max(c[0].x, c[1].x), std::max(c[2].x, c[3].x)));
                by0 = std::max(by0, std::min(std::min(c[0].y, c[1].y), std::min(c[2].y, c[3].y)));
                by1 = std::min(by1, std::max(std::max(c[0].y, c[1].y), std::max(c[2].y, c[3].y)));
            }
            if (!(bx1 > bx0) || !(by1 > by0)) { return; }
            // 내용 상자의 대상 좌표 경계 상자. 바깥 클립 밖이면 하위를 통째로 건너뜀.
            const vec2 w[4] = { world.apply(bx0, by0), world.apply(bx1, by0), world.apply(bx0, by1), world.apply(bx1, by1) };
            float sx0 = std::min(std::min(w[0].x, w[1].x), std::min(w[2].x, w[3].x)), sx1 = std::max(std::max(w[0].x, w[1].x), std::max(w[2].x, w[3].x));
            float sy0 = std::min(std::min(w[0].y, w[1].y), std::min(w[2].y, w[3].y)), sy1 = std::max(std::max(w[0].y, w[1].y), std::max(w[2].y, w[3].y));
            if (clipped) {
                sx0 = std::max(sx0, cull.x);
                sy0 = std::max(sy0, cull.y);
                sx1 = std::min(sx1, cull.x + cull.width);
                sy1 = std::min(sy1, cull.y + cull.height);
                if (!(sx1 > sx0) || !(sy1 > sy0)) { return; }
            }
            childCull = Rect{ sx0, sy0, sx1 - sx0, sy1 - sy0 };
            const float iw = 1.0f / (bx1 - bx0), ih = 1.0f / (by1 - by0);
            childClip = Affine{ iw, 0, 0, ih, -bx0 * iw, -by0 * ih };
            childClipped = true;
        }
        for (auto& c : e->children_) { draw(c.get(), world, childClip, childClipped, childCull, op, list); }
    }
}
