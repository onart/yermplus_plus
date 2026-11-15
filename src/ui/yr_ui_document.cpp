#include "yr_ui_document.h"
#include "yr_ui_style.h"
#include "yr_ui_values.h"
#include "../core/yr_log.h"

namespace yr::ui {

    Document::Result Document::parse(const char* text, size_t size, Document* out, uint32_t* line) {
        *out = Document{};
        Document d;
        if (d.tree_.parse(text, size, line) != XmlTree::Result::OK) { return Result::XML; }
        const XmlTree& t = d.tree_;
        if (t.str(t.node(0).name) != "ui") {
            if (line) { *line = t.node(0).line; }
            return Result::NOT_UI;
        }
        bool found = false;
        const StringView ref = t.attributeValue(0, "reference", &found);
        if (found) {
            float wh[2];
            if (Values::parseFloats(ref, wh, 2) != 2 || !(wh[0] > 0) || !(wh[1] > 0)) {
                if (line) { *line = t.node(0).line; }
                return Result::BAD_REFERENCE;
            }
            d.referenceWidth_ = wh[0];
            d.referenceHeight_ = wh[1];
        }
        // 겹친 id 는 알리기만 합니다(루트가 앞 것을 씀). 문서는 작아 차례로 봅니다.
        Array<StringView> ids;
        for (uint32_t i = 1; i < t.nodeCount(); ++i) {
            const StringView id = t.attributeValue(i, "id", &found);
            if (!found) { continue; }
            for (StringView seen : ids) {
                if (seen == id) {
                    LOGWITH("ui document: duplicate id", id, "line", t.node(i).line);
                    break;
                }
            }
            ids.pushBack(id);
        }
        *out = std::move(d);
        return Result::OK;
    }

    void Document::dependencies(Array<AssetId>* out) const {
        const XmlTree& t = tree_;
        bool found = false;
        const StringView style = t.attributeValue(0, "style", &found);
        size_t pos = 0;
        for (StringView w = Values::nextWord(style, &pos); !w.empty(); w = Values::nextWord(style, &pos)) {
            bool seen = false;
            for (const AssetId& id : *out) { seen = seen || (id.type == AssetType::UI_STYLE && id.path == w); }
            if (!seen) { out->pushBack(AssetId{ AssetType::UI_STYLE, String(w) }); }
        }
        const StringView strings = t.attributeValue(0, "strings", &found);
        if (found && !strings.empty()) { out->pushBack(AssetId{ AssetType::STRING_TABLE, String(strings) }); }
        for (uint32_t i = 0; i < t.nodeCount(); ++i) {
            const XmlTree::Node& n = t.node(i);
            for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
                StyleSheet::collectAssetPaths(t.str(t.attribute(a).name), t.str(t.attribute(a).value), out);
            }
        }
    }

    Document::Result Document::attachDependencies() {
        styles_.clear();
        strings_ = nullptr;
        bool found = false;
        const StringView style = tree_.attributeValue(0, "style", &found);
        size_t pos = 0;
        for (StringView w = Values::nextWord(style, &pos); !w.empty(); w = Values::nextWord(style, &pos)) {
            const StyleSheet* s = static_cast<const StyleSheet*>(binding_.find(AssetType::UI_STYLE, w));
            if (!s) { return Result::DEPENDENCY; }
            styles_.pushBack(s);
        }
        const StringView strings = tree_.attributeValue(0, "strings", &found);
        if (found && !strings.empty()) {
            strings_ = static_cast<const StringTable*>(binding_.find(AssetType::STRING_TABLE, strings));
            if (!strings_) { return Result::DEPENDENCY; }
        }
        return Result::OK;
    }

    const Font* Document::font(StringView path) const {
        if (const void* f = binding_.find(AssetType::FONT, path)) { return static_cast<const Font*>(f); }
        for (const StyleSheet* s : styles_) {
            if (const void* f = s->binding().find(AssetType::FONT, path)) { return static_cast<const Font*>(f); }
        }
        return nullptr;
    }

    const Atlas* Document::atlas(StringView path) const {
        if (const void* a = binding_.find(AssetType::UI_ATLAS, path)) { return static_cast<const Atlas*>(a); }
        for (const StyleSheet* s : styles_) {
            if (const void* a = s->binding().find(AssetType::UI_ATLAS, path)) { return static_cast<const Atlas*>(a); }
        }
        return nullptr;
    }
}
