#include "yr_ui_element.h"
#include "yr_ui_root.h"

namespace yr::ui {

    Element::Element() = default;
    Element::~Element() = default;

    bool Element::hasClass(std::string_view name) const {
        for (std::string_view c : classes_) {
            if (c == name) { return true; }
        }
        return false;
    }

    void Element::addClass(std::string_view name) {
        if (name.empty() || hasClass(name)) { return; }
        ownedClasses_.emplace_back(name);
        classes_.push_back(ownedClasses_.back());
        if (root_) { root_->restyle(this); }
    }

    void Element::removeClass(std::string_view name) {
        for (size_t i = 0; i < classes_.size(); ++i) {
            if (classes_[i] != name) { continue; }
            classes_.erase(classes_.begin() + ptrdiff_t(i));
            if (root_) { root_->restyle(this); }
            return;
        }
    }

    std::string_view Element::property(std::string_view name, bool* found) const {
        for (const Property& p : properties_) {
            if (p.name == name) {
                *found = true;
                return p.value;
            }
        }
        *found = false;
        return {};
    }

    void Element::setProperty(std::string_view name, std::string_view value) {
        bool set = false;
        for (auto& kv : sets_) {
            if (kv.first == name) {
                kv.second.assign(value.data(), value.size());
                set = true;
                break;
            }
        }
        if (!set) { sets_.emplace_back(std::string(name), std::string(value)); }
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

    void Element::drawContent(DrawList*) const {}

    void Element::measureContent(float, float, float* width, float* height) {
        *width = 0;
        *height = 0;
    }

    void Element::onPropertiesResolved() {}
}
