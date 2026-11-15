#include "yr_ui_registry.h"
#include "yr_ui_components.h"

namespace yr::ui {

    const Registry& Registry::builtin() {
        static const Registry table = [] {
            Registry r;
            r.add("panel", [] { return std::unique_ptr<Element>(new Panel()); });
            r.add("text", [] { return std::unique_ptr<Element>(new Text()); });
            r.add("image", [] { return std::unique_ptr<Element>(new Image()); });
            r.add("button", [] { return std::unique_ptr<Element>(new Button()); });
            r.add("check", [] { return std::unique_ptr<Element>(new Check()); });
            r.add("slider", [] { return std::unique_ptr<Element>(new Slider()); });
            r.add("progress", [] { return std::unique_ptr<Element>(new Progress()); });
            r.add("scroll", [] { return std::unique_ptr<Element>(new ScrollList()); });
            r.add("dropdown", [] { return std::unique_ptr<Element>(new Dropdown()); });
            r.add("option", [] { return std::unique_ptr<Element>(new Option()); });
            r.add("input", [] { return std::unique_ptr<Element>(new TextField()); });
            r.add("split", [] { return std::unique_ptr<Element>(new Split()); });
            r.add("tabs", [] { return std::unique_ptr<Element>(new TabGroup()); });
            r.add("tree", [] { return std::unique_ptr<Element>(new TreeView()); });
            r.add("number", [] { return std::unique_ptr<Element>(new NumberField()); });
            r.add("menu", [] { return std::unique_ptr<Element>(new ContextMenu()); });
            r.add("viewport", [] { return std::unique_ptr<Element>(new Viewport()); });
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

    std::unique_ptr<Element> Registry::create(StringView type) const {
        for (const auto& e : entries_) {
            if (e.first == type) { return e.second(); }
        }
        return std::make_unique<Element>();
    }
}
