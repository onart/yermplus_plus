#include "yr_ui_root.h"
#include "yr_ui_drive_record.h"
#include "yr_ui_document.h"
#include "yr_ui_draw_list.h"
#include "yr_ui_style.h"
#include "yr_ui_values.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <atomic>
#include <cmath>
#include <limits>
#include "../core/yr_unique_ptr.h"

namespace yr::ui {

    /// 색인에 든 선택자 하나.
    struct Root::StyleRef {
        const StyleSheet* sheet;
        uint32_t rule;
        uint32_t selector;
        /// 규칙 순서(스타일 순서 → 스타일 안 규칙 순서). 같은 우선순위면 큰 쪽이 이깁니다.
        uint32_t order;
    };

    /// 공개 입력 함수 안. 가장 바깥이 끝날 때 미룬 버리기를 합니다.
    struct Root::InputScope {
        Root* root;
        explicit InputScope(Root* r) : root(r) { ++root->inputDepth_; }
        ~InputScope() {
            if (--root->inputDepth_ == 0 && root->dispatching_ == 0) { root->flushRemovals(); }
        }
        InputScope(const InputScope&) = delete;
        InputScope& operator=(const InputScope&) = delete;
    };

    namespace {
        /// 쌓기의 남는 길이를 비중으로 나누기 — 한계가 있는 채움이 있을 때만 씁니다(재기·놓기가 같은 셈).
        class FillDivider {
        public:
            struct Item {
                float weight;
                SizeLimit limit;
                float size;
                bool frozen;
            };
            Array<Item> items;

            /// 비중대로 나눈 길이가 한계에 걸리면, 자른 양의 합이 늘린 쪽이면 최소에 걸린 것을, 줄인 쪽이면 최대에 걸린 것을 굳히고 남은 길이를
            /// 나머지가 다시 나눕니다. 한 번에 하나 이상 굳으므로 많아야 항목 수만큼 돕니다.
            void divide(float room) {
                size_t open = items.size();
                while (open) {
                    float weight = 0, left = room, over = 0;
                    for (const Item& i : items) {
                        if (i.frozen) { left -= i.size; }
                        else { weight += i.weight; }
                    }
                    left = yr::max(0.0f, left);
                    for (Item& i : items) {
                        if (i.frozen) { continue; }
                        i.size = left * i.weight / weight;
                        over += i.limit.clamp(i.size) - i.size;
                    }
                    size_t froze = 0;
                    for (Item& i : items) {
                        if (i.frozen) { continue; }
                        const float cut = i.limit.clamp(i.size);
                        if (over == 0 || (over > 0 && cut > i.size) || (over < 0 && cut < i.size)) {
                            i.size = cut;
                            i.frozen = true;
                            ++froze;
                        }
                    }
                    open -= froze;
                    if (!froze) { return; }   // NaN 등
                }
            }
        };
    }

    Root::Root() = default;
    Root::~Root() {
#if YR_UI_DRIVE
        if (recorder_) { recorder_->remove(this); }
#endif
        // 트리가 문서의 글을 가리키므로 문서 핸들보다 먼저 놓습니다.
        pendingRemovals_.clear();
        top_.reset();
    }

    Root::Result Root::build(const AssetRef<Document>& document, const Registry& registry) {
        if (!document.get()) { return Result::NO_DOCUMENT; }
        return build(document.get(), new detail::RefHolder<Document, false>(document), registry);
    }

    Root::Result Root::build(const AssetRefMT<Document>& document, const Registry& registry) {
        if (!document.get()) { return Result::NO_DOCUMENT; }
        return build(document.get(), new detail::RefHolder<Document, true>(document), registry);
    }

    Root::Result Root::build(const Document* doc, detail::ErasedRef* owner, const Registry& registry) {
        if (dispatching_ || inputDepth_) {
            YR_DEBUG_ALERT("Root::build: called inside an event");
            delete owner;
            return Result::BUSY;
        }
        // 옛 트리는 옛 문서의 글을 가리키므로 먼저 버립니다.
        layers_.clear();
        pointers_.clear();
        pendingRemovals_.clear();
        arranged_.clear();
        anyFloating_ = false;
        focus_ = nullptr;
        top_.reset();
        registry_ = &registry;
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
                    styleRefs_.pushBack(StyleRef{ sheet, r, s, order });
                    if (sel.id.size) { byId_[st.str(sel.id)].pushBack(index); }
                    else if (sel.classCount) { byClass_[st.str(sheet->classes()[sel.firstClass])].pushBack(index); }
                    else { byType_[st.str(sel.type)].pushBack(index); }
                }
            }
        }

        // ---- 트리. 노드 번호가 문서 순서라 부모가 늘 먼저 만들어집니다 ----
        const XmlTree& t = doc->tree();
        Array<Element*> byNode(t.nodeCount(), nullptr);
        for (uint32_t i = 0; i < t.nodeCount(); ++i) {
            const XmlTree::Node& n = t.node(i);
            UniquePtr<Element> owned = registry.create(t.str(n.name));
            Element* e = owned.get();
            e->root_ = this;
            e->node_ = i;
            e->type_ = t.str(n.name);
            e->text_ = t.str(n.text);
            bool found = false;
            e->id_ = t.attributeValue(i, "id", &found);
            if (!e->id_.empty()) { ids_.tryEmplace(e->id_, e); }   // 겹치면 앞 것(문서가 읽을 때 알림)
            const StringView cls = t.attributeValue(i, "class", &found);
            size_t pos = 0;
            for (StringView w = Values::nextWord(cls, &pos); !w.empty(); w = Values::nextWord(cls, &pos)) {
                if (!e->hasClass(w)) { e->classes_.pushBack(w); }
            }
            byNode[i] = e;
            if (n.parent == XmlTree::NONE) { top_ = std::move(owned); }
            else {
                e->parent_ = byNode[n.parent];
                e->parent_->children_.pushBack(std::move(owned));
            }
        }
        restyle(top_.get());
        forceArrange_ = true;
        drawDirty_ = true;
        placeDirty_ = true;
        return Result::OK;
    }

    void Root::restyle(Element* start) {
        const XmlTree& t = document_->tree();
        Array<Element*> stack{ start };
        Array<Pair<uint64_t, uint32_t>> matches;            // (우선순위 열쇠, styleRefs_ 번호)
        Array<const Array<uint32_t>*> lists;
        Array<Element::Property> pending;                         // 낮은 우선순위부터
        Element* redone = nullptr;                                      // disabled 클래스를 맞추려 다시 푼 성분
        while (!stack.empty()) {
            Element* e = stack.back();
            stack.popBack();

            // ---- 맞는 선택자. 성분의 id·클래스·종류로 색인을 보고, 복합 선택자 전체를 확인합니다 ----
            matches.clear();
            lists.clear();
            if (!e->id_.empty()) {
                auto it = byId_.locate(e->id_);
                if (it != byId_.end()) { lists.pushBack(&it->second); }
            }
            for (StringView c : e->classes_) {
                auto it = byClass_.locate(c);
                if (it != byClass_.end()) { lists.pushBack(&it->second); }
            }
            {
                auto it = byType_.locate(e->type_);
                if (it != byType_.end()) { lists.pushBack(&it->second); }
            }
            for (const Array<uint32_t>* list : lists) {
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
                    matches.pushBack(Pair<uint64_t, uint32_t>{ (uint64_t(sel.specificity) << 32) | ref.order, ri });
                }
            }
            yr::sort(matches.begin(), matches.end());

            // ---- 낮은 우선순위부터 모은 뒤, 뒤(높은 쪽)부터 이름마다 처음 것만 남깁니다 ----
            pending.clear();
            for (const auto& m : matches) {
                const StyleRef& ref = styleRefs_[m.second];
                const XmlTree& st = ref.sheet->tree();
                const XmlTree::Node& rn = st.node(ref.sheet->rules()[ref.rule].node);
                for (uint32_t a = rn.firstAttribute; a < rn.firstAttribute + rn.attributeCount; ++a) {
                    const StringView name = st.str(st.attribute(a).name);
                    if (name == "select") { continue; }
                    pending.pushBack(Element::Property{ name, st.str(st.attribute(a).value) });
                }
            }
            if (e->node_ != Element::NO_NODE) {
                const XmlTree::Node& n = t.node(e->node_);
                for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
                    const StringView name = t.str(t.attribute(a).name);
                    if (name == "id" || name == "class") { continue; }
                    // 최상위 요소의 문서 값(Document 가 읽음)
                    if (e->node_ == 0 && (name == "reference" || name == "style" || name == "strings")) { continue; }
                    pending.pushBack(Element::Property{ name, t.str(t.attribute(a).value) });
                }
            }
            for (const auto& kv : e->sets_) { pending.pushBack(Element::Property{ kv.first, kv.second }); }
            e->properties_.clear();
            for (size_t i = pending.size(); i-- > 0;) {
                bool seen = false;
                for (const Element::Property& p : e->properties_) { seen = seen || p.name == pending[i].name; }
                if (!seen) { e->properties_.pushBack(pending[i]); }
            }
            // 물려받기(축 3: 글자 값만). 부모는 먼저 풀렸습니다.
            if (e->parent_) {
                static const StringView INHERITED[] = { "font", "font-size", "text-color", "font-mode" };
                for (StringView name : INHERITED) {
                    bool mine = false, theirs = false;
                    e->property(name, &mine);
                    if (mine) { continue; }
                    const StringView v = e->parent_->property(name, &theirs);
                    if (theirs) { e->properties_.pushBack(Element::Property{ name, v }); }
                }
            }

            // ---- 배치·그리기 속성 풀기. 틀린 값은 알리고 기본값 ----
            Layout L;
            float rotation = 0, scale = 1, opacity = 1;
            vec2 offset{ 0, 0 };
            uint32_t background = 0, tint = 0xFFFFFFFFu, borderColor = 0;
            float radius[4] = { 0, 0, 0, 0 }, borderWidth = 0;
            bool hasBackground = false, clip = false, focusable = false, enabled = true;
            HitMode hit = e->parent_ ? HitMode::SELF : HitMode::PASS;   // 최상위는 대상 전체라 기본 통과
            CursorShape cursor = CursorShape::ARROW;
            bool hasCursor = false;
            const Atlas* imageAtlas = nullptr;
            const Atlas::Region* imageRegion = nullptr;
            for (const Element::Property& p : e->properties_) {
                bool bad = false;
                if (p.name == "width" || p.name == "height") {
                    SizeSpec* spec = p.name == "width" ? &L.width : &L.height;
                    size_t pos = 0;
                    const StringView w0 = Values::nextWord(p.value, &pos);
                    const StringView w1 = Values::nextWord(p.value, &pos);
                    const StringView w2 = Values::nextWord(p.value, &pos);
                    float v = 0;
                    if (w0 == "fit" && w1.empty()) { *spec = SizeSpec{ SizeMode::FIT, 0 }; }
                    else if (w0 == "fill" && w1.empty()) { *spec = SizeSpec{ SizeMode::FILL, 1 }; }
                    else if (w0 == "fill" && w2.empty() && Values::parseFloat(w1, &v) && v > 0) { *spec = SizeSpec{ SizeMode::FILL, v }; }
                    else if (w1.empty() && Values::parseFloat(w0, &v) && v >= 0) { *spec = SizeSpec{ SizeMode::FIXED, v }; }
                    else { bad = true; }
                }
                else if (p.name == "min-width" || p.name == "max-width" || p.name == "min-height" || p.name == "max-height") {
                    SizeLimit* limit = p.name == "min-width" || p.name == "max-width" ? &L.widthLimit : &L.heightLimit;
                    float v = 0;
                    if (Values::parseFloat(p.value, &v) && v >= 0) {
                        (p.name == "min-width" || p.name == "min-height" ? limit->min : limit->max) = v;
                        L.limited = true;
                    }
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
                    static const StringView NAMES[] = { "top-left", "top", "top-right", "left", "center", "right", "bottom-left", "bottom", "bottom-right" };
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
                else if (p.name == "background" || p.name == "tint" || p.name == "border-color") {
                    float c[4];
                    if (Values::parseColor(p.value, c)) {
                        uint32_t packed = 0;
                        for (int k = 0; k < 4; ++k) { packed |= uint32_t(std::lround(c[k] * 255.0f)) << (8 * k); }
                        if (p.name == "background") {
                            background = packed;
                            hasBackground = true;
                        }
                        else if (p.name == "tint") { tint = packed; }
                        else { borderColor = packed; }
                    }
                    else { bad = true; }
                }
                else if (p.name == "radius") {
                    float v[4];
                    const int n = Values::parseFloats(p.value, v, 4);
                    bad = n != 1 && n != 4;
                    for (int k = 0; k < n && !bad; ++k) { bad = v[k] < 0; }
                    for (int k = 0; k < 4 && !bad; ++k) { radius[k] = v[n == 1 ? 0 : k]; }
                }
                else if (p.name == "border-width") { bad = !Values::parseFloat(p.value, &borderWidth) || borderWidth < 0; }
                else if (p.name == "clip") {
                    if (p.value == "true") { clip = true; }
                    else if (p.value == "false") { clip = false; }
                    else { bad = true; }
                }
                else if (p.name == "hit") {
                    if (p.value == "self") { hit = HitMode::SELF; }
                    else if (p.value == "pass") { hit = HitMode::PASS; }
                    else if (p.value == "none") { hit = HitMode::NONE; }
                    else { bad = true; }
                }
                else if (p.name == "cursor") {
                    static constexpr StringView NAMES[size_t(CursorShape::COUNT)] = {
                        "arrow", "text", "pointer", "crosshair", "ew-resize", "ns-resize", "nwse-resize", "nesw-resize", "move", "not-allowed"
                    };
                    size_t k = 0;
                    while (k < size_t(CursorShape::COUNT) && NAMES[k] != p.value) { ++k; }
                    if (k < size_t(CursorShape::COUNT)) {
                        cursor = CursorShape(k);
                        hasCursor = true;
                    }
                    else { bad = true; }
                }
                else if (p.name == "focusable") {
                    if (p.value == "true") { focusable = true; }
                    else if (p.value == "false") { focusable = false; }
                    else { bad = true; }
                }
                else if (p.name == "enabled") {
                    if (p.value == "true") { enabled = true; }
                    else if (p.value == "false") { enabled = false; }
                    else { bad = true; }
                }
                else if (p.name == "image") {
                    // 아틀라스 경로#구획
                    const size_t hash = p.value.find('#');
                    imageAtlas = hash == String::NPOS ? nullptr : document_->atlas(p.value.substr(0, hash));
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
                    if (p.name == "border-width") { borderWidth = 0; }
                    // background·tint·border-color·radius·clip·image·hit·cursor·focusable·enabled 는 틀린 값이면 대입하지 않으므로 기본값 그대로입니다(같은 이름은 하나뿐).
                }
            }
            // enabled 와 disabled 클래스를 맞춥니다. 클래스가 바뀌면 선택자가 달라지므로 이 성분을 한 번 더 풉니다
            // (스타일이 그 클래스로 enabled 를 다시 뒤집으면 두 번째에서 멈춤 — 클래스와 값이 어긋난 채로 둠).
            if (enabled == e->hasClass("disabled") && redone != e) {
                if (enabled) { e->classes_.erase(yr::find(e->classes_.begin(), e->classes_.end(), StringView("disabled"))); }
                else { e->classes_.pushBack("disabled"); }
                redone = e;
                stack.pushBack(e);
                continue;
            }
            e->layout_ = L;
            if (e->parent_ && e->parent_->childrenHidden_ && e->parent_->shownChild_ != e) { e->layout_.visible = false; }
            e->limited_ = L.limited;
            e->limit_[0] = L.widthLimit;
            e->limit_[1] = L.heightLimit;
            e->rotation_ = rotation;
            e->scale_ = scale;
            e->offset_ = offset;
            e->opacity_ = opacity;
            e->background_ = background;
            e->hasBackground_ = hasBackground;
            e->tint_ = tint;
            for (int k = 0; k < 4; ++k) { e->radius_[k] = radius[k]; }
            e->borderWidth_ = borderWidth;
            e->borderColor_ = borderColor;
            e->clip_ = clip;
            e->hit_ = hit;
            e->cursor_ = cursor;
            e->hasCursor_ = hasCursor;
            e->focusable_ = focusable;
            e->enabled_ = enabled;
            e->imageAtlas_ = imageAtlas;
            e->imageRegion_ = imageRegion;
            e->measureDirty_ = true;
            e->arrangeDirty_ = true;
            e->onPropertiesResolved();
            for (size_t i = e->children_.size(); i-- > 0;) { stack.pushBack(e->children_[i].get()); }
        }
        start->markLayoutDirty();
    }

    void Root::setTarget(const Rect& pixels) {
        if (pixels.x == target_.x && pixels.y == target_.y && pixels.width == target_.width && pixels.height == target_.height) { return; }
        target_ = pixels;
        forceArrange_ = true;
        drawDirty_ = true;
        placeDirty_ = true;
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
        placeDirty_ = true;
    }

    float Root::scale() const noexcept {
        if (document_ && document_->referenceWidth() > 0) {
            return yr::min(target_.width / document_->referenceWidth(), target_.height / document_->referenceHeight());
        }
        return userScale_;
    }

    Element* Root::find(StringView id) const {
        auto it = ids_.locate(id);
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
        top_->limited_ = false;
        if (forceArrange_) { top_->measureDirty_ = true; }
        measure(top_.get(), w, h);
        arrange(top_.get(), Rect{ 0, 0, w, h });
        forceArrange_ = false;
        // 놓인 뒤 알림. 알림 안에서 성분이 버려지면 destroy 가 목록에서 뺍니다.
        while (!arranged_.empty()) {
            Element* e = arranged_.front();
            arranged_.erase(arranged_.begin());
            e->onArranged();
        }
        // 알림 안에서 버린 성분(이벤트 처리 중이라 미뤘던 것)
        if (dispatching_ == 0 && inputDepth_ == 0) { flushRemovals(); }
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
            float boxAvail = yr::max(0.0f, avail[k] - marginLo[k] - marginHi[k]);
            const bool fixed = spec[k].mode == SizeMode::FIXED;
            if (fixed) { size[k] = spec[k].value; }
            if (e->limited_) {
                boxAvail = e->limit_[k].clamp(boxAvail);
                size[k] = e->limit_[k].clamp(size[k]);
            }
            inner[k] = yr::max(0.0f, (fixed ? size[k] : boxAvail) - padLo[k] - padHi[k]);
        }
        // 떠 있는 창: 부모의 내용 상자를 넘지 않게(최소 크기는 지킴).
        if (anyFloating_) {
            for (const auto& c : e->children_) {
                if (!c->floating_) { continue; }
                const float w = yr::min(c->layout_.widthLimit.max, inner[0]), h = yr::min(c->layout_.heightLimit.max, inner[1]);
                if (c->limited_ && w == c->limit_[0].max && h == c->limit_[1].max) { continue; }
                c->limited_ = true;
                c->limit_[0].max = w;
                c->limit_[1].max = h;
                c->measureDirty_ = true;
                c->arrangeDirty_ = true;
            }
        }

        float content[2] = { 0, 0 };
        if (L.mode == LayoutMode::ANCHOR) {
            for (const auto& c : e->children_) {
                measure(c.get(), inner[0], inner[1]);
                if (c->layered_) { continue; }   // 층은 부모 크기에 들지 않음
                content[0] = yr::max(content[0], c->desiredWidth_);
                content[1] = yr::max(content[1], c->desiredHeight_);
            }
        }
        else if (L.mode == LayoutMode::ROW || L.mode == LayoutMode::COLUMN) {
            // 쌓기: 주축 m, 교차축 x. 채우지 않는 자식은 주축 제한 없이 재고, 채우는 자식은 남는 길이를 비중으로 나눠 잽니다.
            // 채우는 자식의 여백은 남는 길이에서 먼저 뺍니다(놓기와 같은 셈).
            const int m = L.mode == LayoutMode::ROW ? 0 : 1, x = 1 - m;
            float sum = 0, cross = 0, totalWeight = 0;
            uint32_t visible = 0;
            bool limitedFill = false;
            for (const auto& c : e->children_) {
                if (!c->layout_.visible) { measure(c.get(), 0, 0); continue; }
                if (c->layered_) { measure(c.get(), inner[0], inner[1]); continue; }
                ++visible;
                const SizeSpec cs = m == 0 ? c->layout_.width : c->layout_.height;
                if (cs.mode == SizeMode::FILL) {
                    totalWeight += cs.value;
                    limitedFill = limitedFill || c->limited_;
                    sum += m == 0 ? c->layout_.margin.left + c->layout_.margin.right : c->layout_.margin.top + c->layout_.margin.bottom;
                    continue;
                }
                float a[2];
                a[m] = INF;
                a[x] = inner[x];
                measure(c.get(), a[0], a[1]);
                const float d[2] = { c->desiredWidth_, c->desiredHeight_ };
                sum += d[m];
                cross = yr::max(cross, d[x]);
            }
            const float gaps = visible > 1 ? L.gap * float(visible - 1) : 0.0f;
            const float remaining = yr::max(0.0f, inner[m] - sum - gaps);
            FillDivider fills;
            if (limitedFill && std::isfinite(inner[m])) {
                for (const auto& c : e->children_) {
                    const SizeSpec cs = m == 0 ? c->layout_.width : c->layout_.height;
                    if (!c->layout_.visible || c->layered_ || cs.mode != SizeMode::FILL) { continue; }
                    fills.items.pushBack(FillDivider::Item{ cs.value, c->limited_ ? c->limit_[m] : SizeLimit{}, 0, false });
                }
                fills.divide(remaining);
            }
            size_t fill = 0;
            for (const auto& c : e->children_) {
                if (!c->layout_.visible || c->layered_) { continue; }
                const SizeSpec cs = m == 0 ? c->layout_.width : c->layout_.height;
                if (cs.mode != SizeMode::FILL) { continue; }
                const float marginMain = m == 0 ? c->layout_.margin.left + c->layout_.margin.right : c->layout_.margin.top + c->layout_.margin.bottom;
                float a[2];
                a[m] = !fills.items.empty() ? fills.items[fill++].size + marginMain
                     : std::isfinite(inner[m]) ? remaining * cs.value / totalWeight + marginMain : INF;
                a[x] = inner[x];
                measure(c.get(), a[0], a[1]);
                const float d[2] = { c->desiredWidth_, c->desiredHeight_ };
                sum += d[m] - marginMain;   // 여백은 앞에서 더함
                cross = yr::max(cross, d[x]);
            }
            content[m] = sum + gaps;
            content[x] = cross;
        }
        else {
            YR_DEBUG_ALERT("ui: unexpected layout mode", int(L.mode));
        }
        float cw = 0, ch = 0;
        e->measureContent(inner[0], inner[1], &cw, &ch);
        content[0] = yr::max(content[0], cw);
        content[1] = yr::max(content[1], ch);
        for (int k = 0; k < 2; ++k) {
            if (spec[k].mode != SizeMode::FIXED) {
                size[k] = content[k] + padLo[k] + padHi[k];
                if (e->limited_) { size[k] = e->limit_[k].clamp(size[k]); }
            }
        }
        e->desiredWidth_ = size[0] + marginLo[0] + marginHi[0];
        e->desiredHeight_ = size[1] + marginLo[1] + marginHi[1];
    }

    void Root::arrange(Element* e, const Rect& box) {
        const bool same = box.x == e->box_.x && box.y == e->box_.y && box.width == e->box_.width && box.height == e->box_.height;
        if (!forceArrange_ && !e->arrangeDirty_ && same) { return; }
        e->box_ = box;
        e->arrangeDirty_ = false;
        // 놓기가 돌면 그림·변환도 다시(놓기 전에 그리기·입력이 먼저 셌을 수 있음).
        drawDirty_ = true;
        placeDirty_ = true;
        const Layout& L = e->layout_;
        // 화면 픽셀: 모서리를 반올림(이웃한 성분 사이에 틈이 생기지 않게 크기가 아니라 모서리를)
        const float s = scale();
        const float x0 = std::round(target_.x + box.x * s), y0 = std::round(target_.y + box.y * s);
        const float x1 = std::round(target_.x + (box.x + box.width) * s), y1 = std::round(target_.y + (box.y + box.height) * s);
        e->rect_ = Rect{ x0, y0, x1 - x0, y1 - y0 };
        if (!L.visible) {
            e->rect_.width = 0;
            e->rect_.height = 0;
        }
        // 놓기가 돌았으면 알림(사각형이 같아도 배율·padding 이 바뀌었을 수 있음 — 받는 쪽이 견줌).
        if (e->arrangeNotify_ && yr::find(arranged_.begin(), arranged_.end(), e) == arranged_.end()) { arranged_.pushBack(e); }
        if (!L.visible) { return; }
        // 재었던 크기와 다른 상자(채움·늘이기)면 그 크기로 다시 잽니다(하위의 내용이 상자를 따르게).
        const float mw = box.width + L.margin.left + L.margin.right, mh = box.height + L.margin.top + L.margin.bottom;
        if (e->desiredWidth_ != mw || e->desiredHeight_ != mh) { measure(e, mw, mh); }

        const float innerPos[2] = { box.x + L.padding.left, box.y + L.padding.top };
        const float innerSize[2] = { yr::max(0.0f, box.width - L.padding.left - L.padding.right), yr::max(0.0f, box.height - L.padding.top - L.padding.bottom) };
        // 떠 있는 창: 재기 때와 내용 상자가 다르면(채움 등) 그 크기로 다시 잼.
        if (anyFloating_) {
            for (const auto& c : e->children_) {
                if (!c->floating_) { continue; }
                const float w = yr::min(c->layout_.widthLimit.max, innerSize[0]), h = yr::min(c->layout_.heightLimit.max, innerSize[1]);
                if (c->limited_ && w == c->limit_[0].max && h == c->limit_[1].max) { continue; }
                c->limited_ = true;
                c->limit_[0].max = w;
                c->limit_[1].max = h;
                c->measureDirty_ = true;
                c->arrangeDirty_ = true;
                measure(c.get(), c->availWidth_, c->availHeight_);
            }
        }
        // 성분 종류가 자식을 맡는 경우(split·tabs 등)
        if (e->arrangeChildren(Rect{ innerPos[0], innerPos[1], innerSize[0], innerSize[1] })) { return; }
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
                    size[k] = yr::max(0.0f, size[k]);
                    if (c->limited_) { size[k] = c->limit_[k].clamp(size[k]); }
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
        bool limitedFill = false;
        for (const auto& c : e->children_) {
            const Layout& cl = c->layout_;
            if (!cl.visible || c->layered_) { continue; }
            ++visible;
            const SizeSpec cs = m == 0 ? cl.width : cl.height;
            const float lo = m == 0 ? cl.margin.left : cl.margin.top, hi = m == 0 ? cl.margin.right : cl.margin.bottom;
            if (cs.mode == SizeMode::FILL) {
                totalWeight += cs.value;
                limitedFill = limitedFill || c->limited_;
                sum += lo + hi;
            }
            else {
                sum += m == 0 ? c->desiredWidth_ : c->desiredHeight_;
            }
        }
        const float gaps = visible > 1 ? L.gap * float(visible - 1) : 0.0f;
        const float remaining = yr::max(0.0f, innerSize[m] - sum - gaps);
        FillDivider fills;
        if (limitedFill) {
            for (const auto& c : e->children_) {
                const SizeSpec cs = m == 0 ? c->layout_.width : c->layout_.height;
                if (!c->layout_.visible || c->layered_ || cs.mode != SizeMode::FILL) { continue; }
                fills.items.pushBack(FillDivider::Item{ cs.value, c->limited_ ? c->limit_[m] : SizeLimit{}, 0, false });
            }
            fills.divide(remaining);
        }
        size_t fill = 0;
        float cursor = innerPos[m];
        for (const auto& c : e->children_) {
            const Layout& cl = c->layout_;
            if (!cl.visible) {
                arrange(c.get(), Rect{ innerPos[0], innerPos[1], 0, 0 });
                continue;
            }
            if (c->layered_) {
                // 층: 쌓기 차례에 들지 않고 내용 상자 왼쪽 위에 원하는 크기로
                arrange(c.get(), Rect{ innerPos[0] + cl.margin.left, innerPos[1] + cl.margin.top,
                                       yr::max(0.0f, c->desiredWidth_ - cl.margin.left - cl.margin.right),
                                       yr::max(0.0f, c->desiredHeight_ - cl.margin.top - cl.margin.bottom) });
                continue;
            }
            const SizeSpec spec[2] = { cl.width, cl.height };
            const float lo[2] = { cl.margin.left, cl.margin.top }, hi[2] = { cl.margin.right, cl.margin.bottom };
            const float desired[2] = { c->desiredWidth_, c->desiredHeight_ };
            float pos[2], size[2];
            if (spec[m].mode == SizeMode::FILL) { size[m] = limitedFill ? fills.items[fill++].size : remaining * spec[m].value / totalWeight; }
            else if (spec[m].mode == SizeMode::FIXED) { size[m] = spec[m].value; }
            else if (spec[m].mode == SizeMode::FIT) { size[m] = desired[m] - lo[m] - hi[m]; }
            else { YR_DEBUG_ALERT("ui: unexpected size mode", int(spec[m].mode)); size[m] = 0; }
            size[m] = yr::max(0.0f, size[m]);
            if (spec[x].mode == SizeMode::FIXED) { size[x] = spec[x].value; }
            else if (spec[x].mode == SizeMode::FILL || (spec[x].mode == SizeMode::FIT && L.align == Align::STRETCH)) { size[x] = innerSize[x] - lo[x] - hi[x]; }
            else if (spec[x].mode == SizeMode::FIT) { size[x] = desired[x] - lo[x] - hi[x]; }
            else { YR_DEBUG_ALERT("ui: unexpected size mode", int(spec[x].mode)); size[x] = 0; }
            size[x] = yr::max(0.0f, size[x]);
            if (c->limited_) {
                size[m] = c->limit_[m].clamp(size[m]);
                size[x] = c->limit_[x].clamp(size[x]);
            }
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
        placeIfDirty();
        if (!drawDirty_ && lastList_ == list && lastListVersion_ == list->version_) { return; }
        list->clear();
        if (top_) { draw(top_.get(), list); }
        for (const Layer& l : layers_) { draw(l.element, list); }
        drawDirty_ = false;
        lastList_ = list;
        lastListVersion_ = list->version_;
    }

    void Root::placeIfDirty() {
        if (!placeDirty_) { return; }
        ++drawSerial_;
        const float s = scale();
        if (top_ && s > 0 && std::isfinite(s)) { place(top_.get(), Affine{}, Affine{}, false, Rect{}, 1.0f, false); }
        placeDirty_ = false;
    }

    void Root::place(Element* e, const Affine& parent, const Affine& clip, bool clipped, const Rect& cull, float opacity, bool cullSelf) {
        if (!e->layout_.visible || e->removing_) { return; }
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
        if (cullSelf) {
            const vec2 w[4] = { world.apply(r.x, r.y), world.apply(r.x + r.width, r.y), world.apply(r.x, r.y + r.height), world.apply(r.x + r.width, r.y + r.height) };
            const float sx0 = yr::min(yr::min(w[0].x, w[1].x), yr::min(w[2].x, w[3].x)), sx1 = yr::max(yr::max(w[0].x, w[1].x), yr::max(w[2].x, w[3].x));
            const float sy0 = yr::min(yr::min(w[0].y, w[1].y), yr::min(w[2].y, w[3].y)), sy1 = yr::max(yr::max(w[0].y, w[1].y), yr::max(w[2].y, w[3].y));
            if (!(sx1 > cull.x) || !(sx0 < cull.x + cull.width) || !(sy1 > cull.y) || !(sy0 < cull.y + cull.height)) { return; }
        }
        e->world_ = world;
        e->clipMap_ = clipped ? clip * local : Affine{};
        e->cull_ = cull;
        e->hasClipState_ = clipped;
        e->drawOpacity_ = op;
        e->drawSerial_ = drawSerial_;
        // 그리는 차례: 창들이 차지한 자리에 창들을 앞으로 가져온 차례로 넣습니다(같으면 트리 순서). 창 아닌 자식은 제자리.
        e->paintOrder_.clear();
        if (e->reordered_) {
            Array<Element*> windows;
            for (auto& c : e->children_) {
                if (!c->floating_) { continue; }
                size_t at = windows.size();
                while (at > 0 && windows[at - 1]->raise_ > c->raise_) { --at; }
                windows.insert(windows.begin() + ptrdiff_t(at), c.get());
            }
            size_t next = 0;
            for (auto& c : e->children_) { e->paintOrder_.pushBack(c->floating_ ? windows[next++] : c.get()); }
        }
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
                bx0 = yr::max(bx0, yr::min(yr::min(c[0].x, c[1].x), yr::min(c[2].x, c[3].x)));
                bx1 = yr::min(bx1, yr::max(yr::max(c[0].x, c[1].x), yr::max(c[2].x, c[3].x)));
                by0 = yr::max(by0, yr::min(yr::min(c[0].y, c[1].y), yr::min(c[2].y, c[3].y)));
                by1 = yr::min(by1, yr::max(yr::max(c[0].y, c[1].y), yr::max(c[2].y, c[3].y)));
            }
            if (!(bx1 > bx0) || !(by1 > by0)) { return; }
            // 내용 상자의 대상 좌표 경계 상자. 바깥 클립 밖이면 하위를 통째로 건너뜀.
            const vec2 w[4] = { world.apply(bx0, by0), world.apply(bx1, by0), world.apply(bx0, by1), world.apply(bx1, by1) };
            float sx0 = yr::min(yr::min(w[0].x, w[1].x), yr::min(w[2].x, w[3].x)), sx1 = yr::max(yr::max(w[0].x, w[1].x), yr::max(w[2].x, w[3].x));
            float sy0 = yr::min(yr::min(w[0].y, w[1].y), yr::min(w[2].y, w[3].y)), sy1 = yr::max(yr::max(w[0].y, w[1].y), yr::max(w[2].y, w[3].y));
            if (clipped) {
                sx0 = yr::max(sx0, cull.x);
                sy0 = yr::max(sy0, cull.y);
                sx1 = yr::min(sx1, cull.x + cull.width);
                sy1 = yr::min(sy1, cull.y + cull.height);
                if (!(sx1 > sx0) || !(sy1 > sy0)) { return; }
            }
            childCull = Rect{ sx0, sy0, sx1 - sx0, sy1 - sy0 };
            const float iw = 1.0f / (bx1 - bx0), ih = 1.0f / (by1 - by0);
            childClip = Affine{ iw, 0, 0, ih, -bx0 * iw, -by0 * ih };
            childClipped = true;
        }
        // 자식 옮기기(스크롤): 자식의 부모 좌표를 옮긴 것으로 봅니다(클립은 이 성분 기준 그대로).
        const vec2 shift{ e->childOffset_.x * s, e->childOffset_.y * s };
        const bool shifted = shift.x != 0 || shift.y != 0;
        const Affine move{ 1, 0, 0, 1, shift.x, shift.y };
        const Affine childWorld = shifted ? world * move : world;
        if (shifted && childClipped) { childClip = childClip * move; }
        const bool cullKids = e->cullChildren_ && e->clip_;
        for (auto& c : e->children_) {
            // 층으로 올린 갈래는 조상의 클립을 따르지 않습니다.
            if (c->layered_) { place(c.get(), childWorld, Affine{}, false, Rect{}, op, false); }
            else { place(c.get(), childWorld, childClip, childClipped, childCull, op, cullKids); }
        }
    }

    void Root::draw(Element* e, DrawList* list) {
        if (e->drawSerial_ != drawSerial_) { return; }   // 이번 변환 셈에서 빠진 갈래
        // 자기 그림: 배경 → 그림 → 테두리 → 내용 → 자식(층으로 올린 것은 빼고) → 겹침.
        const Rect& r = e->rect_;
        const float s = scale(), border = e->borderWidth_ * s;
        if (e->hasBackground_) {
            Quad q;
            q.rect = r;
            q.color = e->background_;
            const float* rad = e->radius_;
            if (rad[0] > 0 || rad[1] > 0 || rad[2] > 0 || rad[3] > 0) {
                q.kind = ItemKind::ROUND_RECT;
                // 불투명한 테두리가 덮을 자리는 테두리 폭의 반(짧은 변의 1/4 까지)만큼 물립니다(둥근 경계 픽셀에서 배경색이 테두리 밖으로 비치지 않게).
                const float inset = (e->borderColor_ >> 24) == 255 && e->drawOpacity_ >= 1 ? yr::min(border * 0.5f, yr::min(r.width, r.height) * 0.25f) : 0.0f;
                q.rect = Rect{ r.x + inset, r.y + inset, r.width - inset * 2, r.height - inset * 2 };
                for (int k = 0; k < 4; ++k) { q.cornerRadius[k] = yr::max(rad[k] * s - inset, 0.0f); }
            }
            list->add(*e, q);
        }
        if (e->imageRegion_) { list->addRegion(*e, r, *e->imageAtlas_, *e->imageRegion_, s, e->tint_); }
        if (border > 0 && (e->borderColor_ >> 24)) {
            Quad q;
            q.kind = ItemKind::ROUND_RECT;
            q.rect = r;
            q.color = e->borderColor_;
            q.strokeWidth = border;
            for (int k = 0; k < 4; ++k) { q.cornerRadius[k] = e->radius_[k] * s; }
            list->add(*e, q);
        }
        e->drawContent(list);
        const bool reordered = !e->paintOrder_.empty();
        for (size_t i = 0; i < e->children_.size(); ++i) {
            Element* c = reordered ? e->paintOrder_[i] : e->children_[i].get();
            if (!c->layered_) { draw(c, list); }
        }
        if (e->overlay_) { e->drawOverlay(list); }
    }

    // ---- 입력 ----

    Element* Root::hit(Element* e, vec2 pos, int64_t pointer) {
        if (e->drawSerial_ != drawSerial_ || e->hit_ == HitMode::NONE) { return nullptr; }
        // 겹침은 자식 위에 그려지므로 먼저.
        if (e->overlay_) {
            Affine inv;
            if (e->world_.inverse(&inv)) {
                const vec2 l = inv.apply(pos.x, pos.y);
                bool in = true;
                if (e->hasClipState_) {
                    const vec2 c = e->clipMap_.apply(l.x, l.y);
                    in = c.x >= 0 && c.x < 1 && c.y >= 0 && c.y < 1;
                }
                if (in && e->hitOverlay(l, pointer)) { return e; }
            }
        }
        // 뒤의 자식이 위에 그려지므로 뒤에서부터, 갈래 안에서는 리프가 위.
        const bool reordered = !e->paintOrder_.empty();
        for (size_t i = e->children_.size(); i-- > 0;) {
            Element* c = reordered ? e->paintOrder_[i] : e->children_[i].get();
            if (c->layered_) { continue; }
            if (Element* h = hit(c, pos, pointer)) { return h; }
        }
        if (e->hit_ != HitMode::SELF) { return nullptr; }
        Affine inv;
        if (!e->world_.inverse(&inv)) { return nullptr; }
        const vec2 l = inv.apply(pos.x, pos.y);
        const Rect& r = e->rect_;
        if (!(l.x >= r.x && l.x < r.x + r.width && l.y >= r.y && l.y < r.y + r.height)) { return nullptr; }
        if (e->hasClipState_) {
            const vec2 c = e->clipMap_.apply(l.x, l.y);
            if (!(c.x >= 0 && c.x < 1 && c.y >= 0 && c.y < 1)) { return nullptr; }
        }
        return e;
    }

    Element* Root::hitTest(vec2 pos, int64_t pointer, Element** blocking) {
        *blocking = nullptr;
        placeIfDirty();
        for (size_t i = layers_.size(); i-- > 0;) {
            Element* l = layers_[i].element;
            if (Element* h = hit(l, pos, pointer)) { return h; }
            if (layers_[i].blockBelow && l->drawSerial_ == drawSerial_) {
                *blocking = l;
                return nullptr;
            }
        }
        return top_ ? hit(top_.get(), pos, pointer) : nullptr;
    }

    bool Root::dispatch(Element* target, Event ev) {
        if (!target) { return false; }
        ev.target = target;
        ev.shift = (modifiers_ & 3) != 0;
        ev.control = (modifiers_ & 12) != 0;
        ev.source = source_;
        ev.driveTag = driveTag_;
        vec2 local;
        if (target->toLocal(ev.pos, &local)) { ev.local = local; }
#if YR_UI_DRIVE
        if (recorder_ && source_ == EventSource::USER) { recorder_->observe(this, target, ev); }
#endif
        ++dispatching_;
        bool eaten = false;
        for (Element* e = target; e && !eaten; e = e->parent_) {
            if (e->handler_) {
                // 핸들러가 자기 핸들러를 바꿔도 이번 부름이 끝까지 가게 사본으로 부릅니다.
                const Element::EventHandler h = e->handler_;
                eaten = h(*e, ev);
            }
            if (!eaten) { eaten = e->onEvent(ev); }
        }
        --dispatching_;   // 미룬 버리기는 공개 입력 함수(InputScope)가 끝날 때
        return eaten;
    }

    void Root::send(Element* e, Event ev) {
        ev.target = e;
        ev.shift = (modifiers_ & 3) != 0;
        ev.control = (modifiers_ & 12) != 0;
        ev.source = source_;
        ev.driveTag = driveTag_;
        vec2 local;
        if (e->toLocal(ev.pos, &local)) { ev.local = local; }
        ++dispatching_;
        if (e->handler_) {
            const Element::EventHandler h = e->handler_;
            h(*e, ev);
        }
        e->onEvent(ev);
        --dispatching_;
    }

    Root::PointerState* Root::pointerState(int64_t pointer, bool create) {
        for (PointerState& p : pointers_) {
            if (p.pointer == pointer) { return &p; }
        }
        if (!create) { return nullptr; }
        pointers_.pushBack(PointerState{ pointer, {}, nullptr });
        return &pointers_.back();
    }

    void Root::hover(PointerState* state, Element* hit, vec2 pos) {
        // 새 사슬을 먼저 들고(이벤트 안에서 보이는 상태가 새 것이게) 옛 사슬과 견줍니다.
        Array<Element*> old;
        old.swap(state->hover);
        state->pos = pos;
        for (Element* e = hit; e; e = e->parent_) { state->hover.pushBack(e); }
        const Array<Element*>& now = state->hover;
        Event ev;
        ev.pointer = state->pointer;
        ev.pos = pos;
        ev.type = EventType::POINTER_LEAVE;
        for (Element* e : old) {
            if (yr::find(now.begin(), now.end(), e) == now.end()) { send(e, ev); }
        }
        ev.type = EventType::POINTER_ENTER;
        for (size_t i = now.size(); i-- > 0;) {
            if (yr::find(old.begin(), old.end(), now[i]) == old.end()) { send(now[i], ev); }
        }
    }

    bool Root::pointerDown(int64_t pointer, vec2 pos) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::pointerDown: called inside an event"); return false; }
        InputScope scope(this);
        Element* blocking;
        Element* h = hitTest(pos, pointer, &blocking);
        PointerState* st = pointerState(pointer, h != nullptr);
        if (st) { hover(st, h, pos); }
        Event ev;
        ev.pointer = pointer;
        ev.pos = pos;
        if (!h) {
            if (st && !st->capture) { pointers_.erase(pointers_.begin() + (st - pointers_.data())); }
            if (!blocking) { return false; }
            ev.type = EventType::OUTSIDE_PRESS;
            dispatch(blocking, ev);
            return true;
        }
        // 누른 창(과 그것을 품은 창)을 앞으로. 하위가 누름을 먹어도 되게 이벤트보다 먼저 합니다.
        if (anyFloating_) {
            for (Element* w = h; w; w = w->parent_) { w->raise(); }
        }
        Element* f = h;
        while (f && !(f->focusable_ && f->enabled_)) { f = f->parent_; }
        setFocus(f);
        st->capture = h;
        ev.type = EventType::POINTER_DOWN;
        dispatch(h, ev);
        return true;
    }

    bool Root::pointerMove(int64_t pointer, vec2 pos) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::pointerMove: called inside an event"); return false; }
        InputScope scope(this);
        Element* blocking;
        Element* h = hitTest(pos, pointer, &blocking);
        PointerState* st = pointerState(pointer, h != nullptr);
        if (st) { hover(st, h, pos); }
        Event ev;
        ev.type = EventType::POINTER_MOVE;
        ev.pointer = pointer;
        ev.pos = pos;
        if (dragSource_ && dragPointer_ == pointer) { dragPos_ = pos; }
        if (st && st->capture) {
            dispatch(st->capture, ev);
            return true;
        }
        if (h) {
            dispatch(h, ev);
            return true;
        }
        if (st) { pointers_.erase(pointers_.begin() + (st - pointers_.data())); }
        return blocking != nullptr;
    }

    bool Root::pointerUp(int64_t pointer, vec2 pos) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::pointerUp: called inside an event"); return false; }
        InputScope scope(this);
        Element* blocking;
        Element* h = hitTest(pos, pointer, &blocking);
        PointerState* st = pointerState(pointer, h != nullptr);
        if (st) { hover(st, h, pos); }
        Event ev;
        ev.type = EventType::POINTER_UP;
        ev.pointer = pointer;
        ev.pos = pos;
        if (st && st->capture) {
            Element* c = st->capture;
            st->capture = nullptr;
            if (st->hover.empty()) { pointers_.erase(pointers_.begin() + (st - pointers_.data())); }
            dispatch(c, ev);
            // 끌기 짐: 뗀 자리에 맞은 성분부터 DROP(독점한 성분이 뗌을 먼저 받음). 뗌 처리 중 성분이 버려졌을 수 있어 다시 맞춰 봅니다.
            if (dragSource_ && dragPointer_ == pointer) {
                Element* source = dragSource_;
                const String payload = std::move(dragPayload_);
                dragSource_ = nullptr;
                dragPayload_.clear();
                Element* dropAt = hitTest(pos, pointer, &blocking);
                if (dropAt) {
                    Event d;
                    d.type = EventType::DROP;
                    d.pointer = pointer;
                    d.pos = pos;
                    d.dragSource = source;
                    d.payload = payload;
                    dispatch(dropAt, d);
                }
            }
            return true;
        }
        if (h) {
            dispatch(h, ev);
            return true;
        }
        if (st) { pointers_.erase(pointers_.begin() + (st - pointers_.data())); }
        return blocking != nullptr;
    }

    bool Root::beginDrag(int64_t pointer, Element* source, StringView payload) {
        PointerState* st = pointerState(pointer, false);
        if (!source || dragSource_ || !st || !st->capture) { return false; }
        dragSource_ = source;
        dragPointer_ = pointer;
        dragPayload_.assign(payload.data(), payload.size());
        return true;
    }

    CursorShape Root::wantedCursor() const {
        for (const PointerState& p : pointers_) {
            if (p.pointer != -1) { continue; }
            const Element* e = p.capture ? p.capture : (p.hover.empty() ? nullptr : p.hover.front());
            return e ? e->cursorAt(p.pos) : CursorShape::ARROW;
        }
        return CursorShape::ARROW;
    }

    void Root::cancelDrag() noexcept {
        dragSource_ = nullptr;
        dragPayload_.clear();
    }

    void Root::pointerLeave(int64_t pointer) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::pointerLeave: called inside an event"); return; }
        InputScope scope(this);
        if (dragSource_ && dragPointer_ == pointer) { cancelDrag(); }
        PointerState* st = pointerState(pointer, false);
        if (!st) { return; }
        st->capture = nullptr;
        hover(st, nullptr, vec2{ 0, 0 });
        pointers_.erase(pointers_.begin() + (st - pointers_.data()));
    }

    bool Root::wheel(vec2 pos, vec2 delta) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::wheel: called inside an event"); return false; }
        InputScope scope(this);
        Element* blocking;
        Element* h = hitTest(pos, -1, &blocking);
        if (!h) { return blocking != nullptr; }
        Event ev;
        ev.type = EventType::WHEEL;
        ev.pointer = -1;
        ev.pos = pos;
        ev.delta = delta;
        dispatch(h, ev);
        return true;
    }

    bool Root::key(Key k, bool down, bool repeat) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::key: called inside an event"); return false; }
        InputScope scope(this);
        // 수식키는 포커스와 상관없이 셉니다(포인터 이벤트의 shift·control).
        const uint8_t bit = k == Key::LEFT_SHIFT ? 1 : k == Key::RIGHT_SHIFT ? 2 : k == Key::LEFT_CONTROL ? 4 : k == Key::RIGHT_CONTROL ? 8 : 0;
        if (bit) { modifiers_ = uint8_t(down || repeat ? (modifiers_ | bit) : (modifiers_ & ~bit)); }
        Event ev;
        ev.type = EventType::KEY;
        ev.key = k;
        ev.down = down || repeat;
        ev.repeat = repeat;
        return dispatch(focus_, ev);
    }

    bool Root::compose(const char32_t* text, uint32_t length, uint32_t cursor) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::compose: called inside an event"); return false; }
        InputScope scope(this);
        Event ev;
        ev.type = EventType::COMPOSE;
        ev.text = length ? text : nullptr;
        ev.length = text ? length : 0;
        ev.cursor = cursor < ev.length ? cursor : ev.length;
        return dispatch(focus_, ev);
    }

    bool Root::text(char32_t codepoint) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::text: called inside an event"); return false; }
        InputScope scope(this);
        Event ev;
        ev.type = EventType::TEXT;
        ev.codepoint = codepoint;
        return dispatch(focus_, ev);
    }

    bool Root::navigate(Navigation n) {
        if (dispatching_) { YR_DEBUG_ALERT("Root::navigate: called inside an event"); return false; }
        InputScope scope(this);
        Event ev;
        ev.type = EventType::NAVIGATE;
        ev.navigation = n;
        if (focus_) {
            if (dispatch(focus_, ev)) { return true; }
        }
        else if (n == Navigation::CANCEL && !layers_.empty()) {
            return dispatch(layers_.back().element, ev);
        }
        vec2 dir;
        if (n == Navigation::LEFT) { dir = vec2{ -1, 0 }; }
        else if (n == Navigation::RIGHT) { dir = vec2{ 1, 0 }; }
        else if (n == Navigation::UP) { dir = vec2{ 0, -1 }; }
        else if (n == Navigation::DOWN) { dir = vec2{ 0, 1 }; }
        else if (n == Navigation::CONFIRM || n == Navigation::CANCEL) { return false; }
        else { YR_DEBUG_ALERT("Root::navigate: unexpected navigation", int(n)); return false; }

        // 받을 수 있는 층: 위 층부터, 막는 층(숨지 않은 것)에서 멈춤. 막지 않으면 바닥 트리까지.
        placeIfDirty();
        Array<Element*> regions;
        bool blocked = false;
        for (size_t i = layers_.size(); i-- > 0 && !blocked;) {
            regions.pushBack(layers_[i].element);
            blocked = layers_[i].blockBelow && layers_[i].element->drawSerial_ == drawSerial_;
        }
        if (!blocked && top_) { regions.pushBack(top_.get()); }
        // 후보: 층마다 트리 순서(앞 순회, 층으로 올린 갈래는 그 층에서). 클립 안에 가운데가 있는 focusable 성분.
        Array<Element*> candidates, stack;
        bool focusActive = false;
        for (Element* region : regions) {
            stack.pushBack(region);
            while (!stack.empty()) {
                Element* e = stack.back();
                stack.popBack();
                if (e->drawSerial_ != drawSerial_) { continue; }
                if (e == focus_) { focusActive = true; }
                const Rect& r = e->rect_;
                const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
                bool inside = true;
                if (e->hasClipState_) {
                    const vec2 c = e->clipMap_.apply(cx, cy);
                    inside = c.x >= 0 && c.x < 1 && c.y >= 0 && c.y < 1;
                }
                if (e->focusable_ && e->enabled_ && inside) { candidates.pushBack(e); }
                for (size_t i = e->children_.size(); i-- > 0;) {
                    if (!e->children_[i]->layered_) { stack.pushBack(e->children_[i].get()); }
                }
            }
        }
        Element* next = nullptr;
        if (focusActive) {
            const Rect& fr = focus_->rect_;
            const vec2 from = focus_->world_.apply(fr.x + fr.width * 0.5f, fr.y + fr.height * 0.5f);
            float best = std::numeric_limits<float>::infinity();
            for (Element* c : candidates) {
                if (c == focus_) { continue; }
                const Rect& r = c->rect_;
                const vec2 to = c->world_.apply(r.x + r.width * 0.5f, r.y + r.height * 0.5f);
                const float dx = to.x - from.x, dy = to.y - from.y;
                const float along = dx * dir.x + dy * dir.y;
                if (!(along > 0)) { continue; }
                const float score = along + 2.0f * std::fabs(dx * dir.y - dy * dir.x);
                if (score < best) {
                    best = score;
                    next = c;
                }
            }
        }
        else if (!candidates.empty()) { next = candidates[0]; }
        if (!next) { return false; }
        setFocus(next);
        return true;
    }

    void Root::setFocus(Element* e) {
        if (e && e->root_ != this) { YR_DEBUG_ALERT("Root::setFocus: element of another root"); return; }
        if (e == focus_) { return; }
        InputScope scope(this);
        Element* old = focus_;
        focus_ = e;
        if (old) { old->removeClass("focused"); }
        if (e) { e->addClass("focused"); }
        Event ev;
        if (old) {
            ev.type = EventType::BLUR;
            send(old, ev);
        }
        // BLUR 안에서 포커스를 또 바꿨으면 그쪽이 이깁니다.
        if (e && focus_ == e) {
            ev.type = EventType::FOCUS;
            send(e, ev);
        }
    }

    void Root::pushLayer(Element* e, bool blockBelow) {
        if (!e || e->root_ != this || e == top_.get()) { YR_DEBUG_ALERT("Root::pushLayer: not a non-top element of this root"); return; }
        if (e->layered_) { YR_DEBUG_ALERT("Root::pushLayer: already a layer"); return; }
        e->layered_ = true;
        layers_.pushBack(Layer{ e, blockBelow });
        e->parent_->markLayoutDirty();   // 부모 크기에서 빠짐
        drawDirty_ = true;
        placeDirty_ = true;
    }

    void Root::popLayer(Element* e) {
        for (size_t i = 0; i < layers_.size(); ++i) {
            if (layers_[i].element != e) { continue; }
            layers_.erase(layers_.begin() + ptrdiff_t(i));
            e->layered_ = false;
            e->parent_->markLayoutDirty();
            drawDirty_ = true;
            placeDirty_ = true;
            return;
        }
    }

    // ---- 위치 없는 조작(spec-66 UD) ----

#if YR_UI_DRIVE
    namespace {
        std::atomic<bool> gDriveEnabled{ false };
    }

    void setDriveEnabled(bool enabled) noexcept { gDriveEnabled.store(enabled, std::memory_order_relaxed); }
    bool driveEnabled() noexcept { return gDriveEnabled.load(std::memory_order_relaxed); }

    DriveResult Root::drive(Element* e, const DriveCommand& command, uint32_t tag, bool execute) {
        if (!driveEnabled()) { return DriveResult::TURNED_OFF; }
        if (dispatching_) { return DriveResult::BUSY; }
        if (!e || e->root_ != this) { return DriveResult::NOT_FOUND; }
        for (const Element* a = e; a; a = a->parent_) {
            if (a->removing_) { return DriveResult::NOT_FOUND; }
        }
        // 숨음. hit 이 pass 인 성분은 자기가 눌리지 않습니다 — 단 접기·닫기·고르기는 안쪽 성분이 눌리는 성분이 있어 여기서 막지 않습니다
        // (자기가 눌리는 dropdown·tree 는 스스로 봄).
        if (!e->shown()) { return DriveResult::HIDDEN; }
        for (const Element* a = e; a; a = a->parent_) {
            if (a->hit_ == HitMode::NONE) { return DriveResult::HIDDEN; }
        }
        const DriveAction act = command.action;
        const bool byParts = act == DriveAction::SELECT || act == DriveAction::SET_COLLAPSED || act == DriveAction::CLOSE;
        if (e->hit_ != HitMode::SELF && !byParts) { return DriveResult::HIDDEN; }
        // 막힘: e 가 든 층(없으면 바닥)보다 위에 보이는 막는 층이 있음. 고르는 성분이 스스로 띄운 층(펼친 드롭다운의 목록)은 그 성분을 막지 않습니다.
        size_t above = 0;
        for (const Element* a = e; a && above == 0; a = a->parent_) {
            for (size_t i = 0; i < layers_.size() && a->layered_; ++i) {
                if (layers_[i].element == a) { above = i + 1; }
            }
        }
        for (size_t i = above; i < layers_.size(); ++i) {
            const Layer& l = layers_[i];
            if (!l.blockBelow || !l.element->shown()) { continue; }
            if (act == DriveAction::SELECT && l.element->parent_ == e) { continue; }
            return DriveResult::BLOCKED;
        }
        if (!e->enabled_) { return DriveResult::DISABLED; }
        if (!execute) { return e->onDrive(command, false); }
        // 조작하는 동안 이 루트의 이벤트에 출처를 답니다. 성분이 안쪽 성분을 조작한 것이면(겹침) 바깥 것을 그대로 둡니다.
        const bool outermost = source_ == EventSource::USER;
        if (outermost) {
            source_ = EventSource::DRIVE;
            driveTag_ = tag;
        }
        DriveResult result;
        {
            InputScope scope(this);
            result = e->onDrive(command, true);
        }
        if (outermost) {
            source_ = EventSource::USER;
            driveTag_ = 0;
        }
        return result;
    }

    bool Root::blocks(const Root& below) const {
        for (const Layer& l : layers_) {
            if (l.blockBelow && l.element->shown()) { return true; }
        }
        const Rect &t = target_, &b = below.target_;
        return top_ && top_->hit_ == HitMode::SELF && top_->shown() && t.x <= b.x && t.y <= b.y && t.x + t.width >= b.x + b.width
            && t.y + t.height >= b.y + b.height;
    }
#else
    void setDriveEnabled(bool) noexcept {}
    bool driveEnabled() noexcept { return false; }
    DriveResult Root::drive(Element*, const DriveCommand&, uint32_t, bool) { return DriveResult::NOT_BUILT; }
    bool Root::blocks(const Root&) const { return false; }
#endif

    bool Root::capturePointer(int64_t pointer, Element* e) {
        if (!e || e->root_ != this) { YR_DEBUG_ALERT("Root::capturePointer: not an element of this root"); return false; }
        PointerState* st = pointerState(pointer, false);
        if (!st || !st->capture) { return false; }
        Element* old = st->capture;
        if (old == e) { return true; }
        st->capture = e;
        InputScope scope(this);
        Event ev;
        ev.type = EventType::POINTER_CANCEL;
        ev.pointer = pointer;
        dispatch(old, ev);
        return true;
    }

    void Root::remove(Element* e) {
        if (dispatching_ || inputDepth_) {
            if (e->removing_) { return; }
            // 부모에서 바로 뗍니다(자식 수·배치는 지금 바뀜 — 자식을 다 지우는 돌기가 끝나게). 성분은 부르는 중인 핸들러가 있을 수 있어
            // 입력 함수가 끝날 때 놓습니다. parent_ 는 남겨 이번 이벤트의 올리기가 이어지게 합니다(부모도 그때까지 살아 있음).
            e->removing_ = true;
            Element* parent = e->parent_;
            for (size_t i = 0; i < parent->children_.size(); ++i) {
                if (parent->children_[i].get() == e) {
                    pendingRemovals_.pushBack(std::move(parent->children_[i]));
                    parent->children_.erase(parent->children_.begin() + ptrdiff_t(i));
                    break;
                }
            }
            parent->markLayoutDirty();
            drawDirty_ = true;
            placeDirty_ = true;
            parent->onChildrenChanged();
            return;
        }
        destroy(e);
    }

    void Root::flushRemovals() {
        while (!pendingRemovals_.empty()) {
            // 뺀 뒤 놓습니다. forget 이 이벤트를 줘(끌기 취소) 그 안에서 더 미뤄도 이 돌기가 받습니다.
            UniquePtr<Element> owned = std::move(pendingRemovals_.back());
            pendingRemovals_.popBack();
            forget(owned.get());
        }
    }

    void Root::destroy(Element* e) {
        forget(e);
        Element* parent = e->parent_;
        for (size_t i = 0; i < parent->children_.size(); ++i) {
            if (parent->children_[i].get() == e) {
                parent->children_.erase(parent->children_.begin() + ptrdiff_t(i));
                break;
            }
        }
        parent->markLayoutDirty();
        drawDirty_ = true;
        placeDirty_ = true;
        parent->onChildrenChanged();
    }

    void Root::forget(Element* e) {
        // 갈래의 성분을 루트 상태에서 모두 뺍니다.
        Array<Element*> stack{ e };
        while (!stack.empty()) {
            Element* x = stack.back();
            stack.popBack();
            if (focus_ == x) { focus_ = nullptr; }
            if (dragSource_ == x) { cancelDrag(); }
            for (PointerState& p : pointers_) {
                if (p.capture == x) { p.capture = nullptr; }
                p.hover.erase(yr::removeIf(p.hover.begin(), p.hover.end(), [&](const auto& e_) { return e_ == x; }), p.hover.end());
            }
            layers_.erase(yr::removeIf(layers_.begin(), layers_.end(), [x](const Layer& l) { return l.element == x; }), layers_.end());
            arranged_.erase(yr::removeIf(arranged_.begin(), arranged_.end(), [&](const auto& e_) { return e_ == x; }), arranged_.end());
            if (!x->id_.empty()) {
                auto it = ids_.locate(x->id_);
                if (it != ids_.end() && it->second == x) { ids_.erase(it); }
            }
            for (auto& c : x->children_) { stack.pushBack(c.get()); }
        }
        pointers_.erase(yr::removeIf(pointers_.begin(), pointers_.end(), [](const PointerState& p) { return p.hover.empty() && !p.capture; }), pointers_.end());
    }
}
