#include "yr_ui_element.h"
#include "yr_ui_drive.h"
#include "yr_ui_registry.h"
#include "yr_ui_root.h"
#include "../core/yr_log.h"
#include "../core/yr_unique_ptr.h"
#include <cmath>

namespace yr::ui {

    Element::Element() = default;
    Element::~Element() = default;

    bool Element::hasClass(StringView name) const {
        for (StringView c : classes_) {
            if (c == name) { return true; }
        }
        return false;
    }

    void Element::addClass(StringView name) {
        if (name.empty() || hasClass(name)) { return; }
        ownedClasses_.emplaceBack(name);
        classes_.pushBack(ownedClasses_.back());
        if (root_) { root_->restyle(this); }
    }

    void Element::removeClass(StringView name) {
        for (size_t i = 0; i < classes_.size(); ++i) {
            if (classes_[i] != name) { continue; }
            classes_.erase(classes_.begin() + ptrdiff_t(i));
            if (root_) { root_->restyle(this); }
            return;
        }
    }

    StringView Element::property(StringView name, bool* found) const {
        for (const Property& p : properties_) {
            if (p.name == name) {
                *found = true;
                return p.value;
            }
        }
        *found = false;
        return {};
    }

    void Element::setProperty(StringView name, StringView value) {
        bool set = false;
        for (auto& kv : sets_) {
            if (kv.first == name) {
                kv.second.assign(value.data(), value.size());
                set = true;
                break;
            }
        }
        if (!set) { sets_.pushBack(Pair<String, String>{ String(name), String(value) }); }
        if (root_) { root_->restyle(this); }
    }

    void Element::markLayoutDirty() {
        // 루트까지 올라갑니다. 숨긴 갈래는 재기에서 하위를 건너뛰므로 "부모가 더러우면 위도 더럽다"가 늘 맞지는 않아 끝까지 갑니다.
        for (Element* e = this; e; e = e->parent_) {
            e->measureDirty_ = true;
            e->arrangeDirty_ = true;
        }
        if (root_) {
            root_->drawDirty_ = true;
            root_->placeDirty_ = true;
        }
    }

    void Element::setRotation(float degrees) noexcept {
        rotation_ = degrees;
        markDrawDirty();
    }

    void Element::setScale(float s) noexcept {
        scale_ = s;
        markDrawDirty();
    }

    void Element::setOffset(vec2 o) noexcept {
        offset_ = o;
        markDrawDirty();
    }

    void Element::setOpacity(float a) noexcept {
        opacity_ = a;
        markDrawDirty();
    }

    void Element::markDrawDirty() noexcept {
        if (root_) {
            root_->drawDirty_ = true;
            root_->placeDirty_ = true;
        }
    }

    void Element::setEventHandler(EventHandler handler) { handler_ = std::move(handler); }

    bool Element::toLocal(vec2 pos, vec2* local) const {
        if (!root_) { return false; }
        root_->placeIfDirty();
        if (drawSerial_ != root_->drawSerial_) { return false; }
        Affine inv;
        if (!world_.inverse(&inv)) { return false; }
        *local = inv.apply(pos.x, pos.y);
        return true;
    }

    bool Element::onEvent(const Event&) { return false; }

    DriveResult Element::onDrive(const DriveCommand&, bool) { return DriveResult::UNSUPPORTED; }

    bool Element::onRecord(const Event&, DriveCommand*) const { return false; }

    bool Element::shown() const noexcept {
        // Root::place 가 갈래를 건너뛰는 조건과 같음(클립만 뺌).
        float opacity = 1;
        for (const Element* e = this; e; e = e->parent_) {
            opacity *= e->opacity_;
            if (!e->layout_.visible || e->removing_ || !(e->scale_ != 0) || !std::isfinite(e->scale_) || !std::isfinite(e->rotation_)
                || !std::isfinite(e->offset_.x) || !std::isfinite(e->offset_.y)) { return false; }
        }
        return opacity > 0;
    }

    bool Element::emit(Event event) {
        if (!root_) { return false; }
        return root_->dispatch(this, event);
    }

    void Element::setChildOffset(vec2 offset) noexcept {
        if (offset.x == childOffset_.x && offset.y == childOffset_.y) { return; }
        childOffset_ = offset;
        markDrawDirty();
    }

    void Element::setCullChildren(bool cull) noexcept {
        if (cull == cullChildren_) { return; }
        cullChildren_ = cull;
        markDrawDirty();
    }

    void Element::setOverlay(bool on) noexcept {
        if (on == overlay_) { return; }
        overlay_ = on;
        markDrawDirty();
    }

    void Element::setFloating(bool on) noexcept {
        floating_ = on;
        if (on && root_) { root_->anyFloating_ = true; }
    }

    void Element::raise() noexcept {
        if (!floating_ || !root_ || !parent_) { return; }
        if (raise_ && raise_ == root_->raiseSerial_) { return; }   // 이미 마지막으로 가져온 것
        raise_ = ++root_->raiseSerial_;
        parent_->reordered_ = true;
        markDrawDirty();
    }

    void Element::drawOverlay(DrawList*) const {}
    bool Element::hitOverlay(vec2, int64_t) const { return false; }

    Element* Element::addChild(StringView type, const Registry* registry) {
        if (!root_) { return nullptr; }
        const Registry& reg = registry ? *registry : *root_->registry_;
        UniquePtr<Element> owned = reg.create(type);
        Element* e = owned.get();
        e->root_ = root_;
        e->parent_ = this;
        e->node_ = NO_NODE;
        e->ownedType_.assign(type.data(), type.size());
        e->type_ = e->ownedType_;
        children_.pushBack(std::move(owned));
        root_->restyle(e);
        onChildrenChanged();
        return e;
    }

    bool Element::removeChild(Element* child) {
        if (!child || child->parent_ != this || !root_) { return false; }
        root_->remove(child);
        return true;
    }

    bool Element::moveTo(Element* newParent, size_t index) {
        if (!root_ || !parent_ || layered_ || removing_ || !newParent || newParent->root_ != root_ || newParent->removing_) { return false; }
        for (const Element* a = newParent; a; a = a->parent_) {
            if (a == this) { return false; }
        }
        Element* old = parent_;
        UniquePtr<Element> owned;
        for (size_t i = 0; i < old->children_.size(); ++i) {
            if (old->children_[i].get() == this) {
                owned = std::move(old->children_[i]);
                old->children_.erase(old->children_.begin() + ptrdiff_t(i));
                break;
            }
        }
        if (index > newParent->children_.size()) { index = newParent->children_.size(); }
        newParent->children_.insert(newParent->children_.begin() + ptrdiff_t(index), std::move(owned));
        parent_ = newParent;
        old->markLayoutDirty();
        markDrawDirty();   // 옛 부모의 그리는 차례(paintOrder_)에서 빠지게
        root_->restyle(this);   // 물려받는 속성이 새 부모를 따르게(배치는 restyle 이 더럽힘)
        old->onChildrenChanged();
        if (newParent != old) { newParent->onChildrenChanged(); }
        return true;
    }

    bool Element::arrangeChildren(const Rect&) { return false; }

    void Element::arrangeChild(Element* child, const Rect& box) {
        if (!root_ || !child || child->parent_ != this) { YR_DEBUG_ALERT("Element::arrangeChild: not a child"); return; }
        root_->arrange(child, box);
    }

    void Element::onChildrenChanged() {}

    void Element::onArranged() {}

    void Element::drawContent(DrawList*) const {}

    void Element::measureContent(float, float, float* width, float* height) {
        *width = 0;
        *height = 0;
    }

    void Element::onPropertiesResolved() {}

    CursorShape Element::cursorAt(vec2) const {
        for (const Element* e = this; e; e = e->parent_) {
            if (e->hasCursor_) { return e->cursor_; }
        }
        return CursorShape::ARROW;
    }
}
