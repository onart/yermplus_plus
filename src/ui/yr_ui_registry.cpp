#include "yr_ui_registry.h"
#include "yr_ui_components.h"
#include "../core/yr_unique_ptr.h"

namespace yr::ui {

    const Registry& Registry::builtin() {
        static const Registry table = [] {
            Registry r;
            r.add("panel", [] { return UniquePtr<Element>(new Panel()); });
            r.add("text", [] { return UniquePtr<Element>(new Text()); });
            r.add("image", [] { return UniquePtr<Element>(new Image()); });
            r.add("button", [] { return UniquePtr<Element>(new Button()); });
            r.add("check", [] { return UniquePtr<Element>(new Check()); });
            r.add("slider", [] { return UniquePtr<Element>(new Slider()); });
            r.add("progress", [] { return UniquePtr<Element>(new Progress()); });
            r.add("scroll", [] { return UniquePtr<Element>(new ScrollList()); });
            r.add("dropdown", [] { return UniquePtr<Element>(new Dropdown()); });
            r.add("option", [] { return UniquePtr<Element>(new Option()); });
            r.add("input", [] { return UniquePtr<Element>(new TextField()); });
            r.add("textarea", [] { return UniquePtr<Element>(new TextArea()); });
            r.add("split", [] { return UniquePtr<Element>(new Split()); });
            r.add("tabs", [] { return UniquePtr<Element>(new TabGroup()); });
            r.add("tree", [] { return UniquePtr<Element>(new TreeView()); });
            r.add("number", [] { return UniquePtr<Element>(new NumberField()); });
            r.add("menu", [] { return UniquePtr<Element>(new ContextMenu()); });
            r.add("window", [] { return UniquePtr<Element>(new FloatingWindow()); });
            r.add("viewport", [] { return UniquePtr<Element>(new Viewport()); });
            return r;
        }();
        return table;
    }

    void Registry::add(StringView type, Factory factory) {
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].first != type) { continue; }
            if (factory) { entries_[i].second = factory; }
            else { entries_.erase(entries_.begin() + ptrdiff_t(i)); }
            return;
        }
        if (factory) { entries_.pushBack(Pair<DeepCopyString, Factory>{ DeepCopyString(String(type)), factory }); }
    }

    bool Registry::has(StringView type) const {
        for (const auto& e : entries_) {
            if (e.first == type) { return true; }
        }
        return false;
    }

    UniquePtr<Element> Registry::create(StringView type) const {
        for (const auto& e : entries_) {
            if (e.first == type) { return e.second(); }
        }
        return makeUnique<Element>();
    }
}
