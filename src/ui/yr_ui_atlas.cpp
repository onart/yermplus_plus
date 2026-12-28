#include "yr_ui_atlas.h"
#include "yr_ui_values.h"
#include "yr_ui_xml.h"
#include "../core/yr_gfx_resource.h"

namespace yr::ui {

    void Atlas::dependencies(Array<AssetId>* out) const {
        out->pushBack(AssetId{ AssetType::TEXTURE, texturePath_.clone() });
    }

    const Atlas::Region* Atlas::region(StringView name) const {
        const uint32_t* it = names_.find(name);
        return it ? &regions_[*it] : nullptr;
    }

    Atlas::Result Atlas::attachTexture() {
        const Texture* t = static_cast<const Texture*>(binding_.find(AssetType::TEXTURE, texturePath_));
        if (!t) { return Result::TEXTURE; }
        const uint32_t w = t->width(), h = t->height();
        if (w == 0 || h == 0) { return Result::TEXTURE; }
        for (const Region& r : regions_) {
            if (uint64_t(r.x) + r.width > w || uint64_t(r.y) + r.height > h) { return Result::TEXTURE; }
        }
        for (Region& r : regions_) {
            r.u0 = float(r.x) / float(w);
            r.v0 = float(r.y) / float(h);
            r.u1 = float(r.x + r.width) / float(w);
            r.v1 = float(r.y + r.height) / float(h);
        }
        texture_ = t;
        return Result::OK;
    }

    Atlas::Result Atlas::parse(const char* text, size_t size, Atlas* out, uint32_t* line) {
        *out = Atlas{};
        XmlTree t;
        if (t.parse(text, size, line) != XmlTree::Result::OK) { return Result::XML; }
        Atlas a;
        Result result = Result::OK;
        uint32_t failLine = t.node(0).line;
        bool found = false;
        if (t.str(t.node(0).name) != "atlas") { result = Result::NOT_ATLAS; }
        else {
            const StringView tex = t.attributeValue(0, "texture", &found);
            if (!found || tex.empty()) { result = Result::NO_TEXTURE; }
            a.texturePath_ = String(tex);
            const StringView pma = t.attributeValue(0, "pma", &found);
            if (result == Result::OK && found) {
                if (pma == "true") { a.pma_ = true; }
                else if (pma != "false") { result = Result::BAD_PMA; }
            }
        }
        for (uint32_t c = t.node(0).firstChild; result == Result::OK && c != XmlTree::NONE; c = t.node(c).nextSibling) {
            failLine = t.node(c).line;
            if (t.str(t.node(c).name) != "region") { result = Result::NOT_REGION; break; }
            bool hasName = false, hasRect = false, hasSlice = false;
            const StringView name = t.attributeValue(c, "name", &hasName);
            const StringView rect = t.attributeValue(c, "rect", &hasRect);
            const StringView slice = t.attributeValue(c, "slice", &hasSlice);
            float r[4], s[4] = { 0, 0, 0, 0 };
            if (!hasName || name.empty() || !hasRect || Values::parseFloats(rect, r, 4) != 4) { result = Result::BAD_REGION; break; }
            if (hasSlice && Values::parseFloats(slice, s, 4) != 4) { result = Result::BAD_REGION; break; }
            // 픽셀은 0 이상 정수
            bool ok = true;
            for (float v : r) { ok = ok && v >= 0 && v <= 65536.0f && float(uint32_t(v)) == v; }
            for (float v : s) { ok = ok && v >= 0 && v <= 65536.0f && float(uint32_t(v)) == v; }
            Region g;
            if (ok) {
                g.x = uint32_t(r[0]); g.y = uint32_t(r[1]); g.width = uint32_t(r[2]); g.height = uint32_t(r[3]);
                g.sliceLeft = uint32_t(s[0]); g.sliceTop = uint32_t(s[1]); g.sliceRight = uint32_t(s[2]); g.sliceBottom = uint32_t(s[3]);
                ok = g.width > 0 && g.height > 0 && g.sliceLeft + g.sliceRight <= g.width && g.sliceTop + g.sliceBottom <= g.height;
            }
            if (!ok) { result = Result::BAD_REGION; break; }
            if (!a.names_.tryEmplace(String(name), uint32_t(a.regions_.size())).second) { result = Result::DUPLICATE_REGION; break; }
            a.regions_.pushBack(g);
        }
        if (result != Result::OK) {
            if (line) { *line = failLine; }
            return result;
        }
        *out = std::move(a);
        return Result::OK;
    }
}
