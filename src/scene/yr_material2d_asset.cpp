#include "yr_material2d_asset.h"
#include "../core/yr_json.h"

#include <cmath>
#include <cstring>

namespace yr {
    namespace {
        /// JSON 문법 오류 자리의 줄(1 부터).
        uint32_t lineAt(const char* text, size_t size, size_t at) {
            uint32_t l = 1;
            const size_t end = at < size ? at : size;
            for (size_t i = 0; i < end; ++i) { if (text[i] == '\n') { ++l; } }
            return l;
        }

        const char* const KIND_NAMES[MATERIAL2D_KIND_COUNT] = { "sprite", "nineslice", "shape", "polyline", "polygon", "tile", "text" };
        constexpr uint32_t MODE_COUNT = 4;
        const char* const MODE_NAMES[MODE_COUNT] = { "SOLID", "BLENDED", "LIT", "PMA" };
        const char* const MODE_PATH_NAMES[MODE_COUNT] = { "solid", "blended", "lit", "pma" };

        bool textureKind(Material2DKind k) { return k == Material2DKind::SPRITE || k == Material2DKind::NINE_SLICE || k == Material2DKind::TILE; }

        /// 빌트인 표(종류 × 모드, 되지 않는 짝도 칸은 있음 — builtin 이 supports 로 거름).
        struct BuiltinTable {
            Material2DAsset entries[MATERIAL2D_KIND_COUNT][MODE_COUNT];
            BuiltinTable() {
                for (uint32_t k = 0; k < MATERIAL2D_KIND_COUNT; ++k) {
                    for (uint32_t m = 0; m < MODE_COUNT; ++m) {
                        entries[k][m].kind = Material2DKind(k);
                        entries[k][m].mode = SpriteMode(m);
                    }
                }
            }
        };
        const BuiltinTable& builtinTable() {
            static const BuiltinTable t;
            return t;
        }
    }

    bool Material2DAsset::supports(Material2DKind kind, SpriteMode mode) {
        if (uint32_t(kind) >= MATERIAL2D_KIND_COUNT || uint32_t(mode) >= MODE_COUNT) { return false; }
        if (textureKind(kind)) { return true; }
        if (kind == Material2DKind::TEXT) { return mode == SpriteMode::BLENDED; }
        return mode == SpriteMode::BLENDED || mode == SpriteMode::LIT;   // 도형 셋: 미리 곱한 블렌드 + setLit
    }

    const char* Material2DAsset::kindName(Material2DKind kind) {
        return uint32_t(kind) < MATERIAL2D_KIND_COUNT ? KIND_NAMES[uint32_t(kind)] : "";
    }

    const Material2DAsset* Material2DAsset::builtin(StringView path) {
        if (!path.startsWith(PREFIX)) { return nullptr; }
        const StringView rest = path.substr(3);
        for (uint32_t k = 0; k < MATERIAL2D_KIND_COUNT; ++k) {
            const size_t kl = std::strlen(KIND_NAMES[k]);
            if (rest.size() <= kl + 1 || !rest.startsWith(KIND_NAMES[k]) || rest[kl] != '-') { continue; }
            const StringView mode = rest.substr(kl + 1);
            for (uint32_t m = 0; m < MODE_COUNT; ++m) {
                if (mode == MODE_PATH_NAMES[m] && supports(Material2DKind(k), SpriteMode(m))) { return &builtinTable().entries[k][m]; }
            }
            return nullptr;
        }
        return nullptr;
    }

    const Material2DAsset* Material2DAsset::defaultFor(Material2DKind kind) {
        if (uint32_t(kind) >= MATERIAL2D_KIND_COUNT) { return nullptr; }
        return &builtinTable().entries[uint32_t(kind)][uint32_t(SpriteMode::BLENDED)];
    }

    Material2DAsset::Result Material2DAsset::parse(const char* text, size_t size, Material2DAsset* out, uint32_t* line) {
        *out = Material2DAsset();
        if (line) { *line = 0; }
        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) { *line = lineAt(text, size, errorAt); }
            return Result::JSON;
        }
        if (!doc.isObject()) { return Result::NOT_OBJECT; }
        static const char* const KEYS[] = { "kind", "mode", "color", "height", "heightScale", "specular", "snap", "filter", "normalTexture", "heightTexture",
                                             "specularTexture", "custom" };
        for (size_t i = 0; i < doc.size(); ++i) {
            bool known = false;
            for (const char* k : KEYS) { known = known || std::strcmp(doc.keyAt(i), k) == 0; }
            if (!known) { return Result::NOT_OBJECT; }
        }

        Material2DAsset a;
        const Json* kind = doc.find("kind");
        if (!kind || !kind->isString()) { return Result::BAD_KIND; }
        {
            size_t len = 0;
            const char* s = kind->asString(&len);
            const StringView name(s, len);
            uint32_t k = 0;
            while (k < MATERIAL2D_KIND_COUNT && !(name == KIND_NAMES[k])) { ++k; }
            if (k == MATERIAL2D_KIND_COUNT) { return Result::BAD_KIND; }
            a.kind = Material2DKind(k);
        }
        if (const Json* mode = doc.find("mode")) {
            if (!mode->isString()) { return Result::BAD_MODE; }
            size_t len = 0;
            const char* s = mode->asString(&len);
            const StringView name(s, len);
            uint32_t m = 0;
            while (m < MODE_COUNT && !(name == MODE_NAMES[m])) { ++m; }
            if (m == MODE_COUNT) { return Result::BAD_MODE; }
            a.mode = SpriteMode(m);
        }
        if (!supports(a.kind, a.mode)) { return Result::BAD_MODE; }
#if !defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (a.mode == SpriteMode::LIT) { return Result::NOT_BUILT; }
#endif
        if (const Json* custom = doc.find("custom")) {
            // 커스텀: kind 와 custom 만
            size_t len = 0;
            const char* s = custom->isString() ? custom->asString(&len) : nullptr;
            if (!s || len == 0 || doc.size() != 2) { return Result::BAD_VALUE; }
            a.customPath = String(StringView(s, len));
            *out = std::move(a);
            return Result::OK;
        }

        if (const Json* c = doc.find("color")) {
            if (!c->isArray() || c->size() != 4) { return Result::BAD_VALUE; }
            float v[4];
            for (size_t i = 0; i < 4; ++i) {
                if (!c->at(i).isNumber()) { return Result::BAD_VALUE; }
                v[i] = c->at(i).asFloat();
                if (!std::isfinite(v[i])) { return Result::BAD_VALUE; }
            }
            a.color = vec4(v[0], v[1], v[2], v[3]);
        }
        const bool lit = a.mode == SpriteMode::LIT;
        if (const Json* h = doc.find("height")) {
            if (!lit || !h->isNumber()) { return Result::BAD_VALUE; }
            a.height = h->asFloat();
            if (!std::isfinite(a.height)) { return Result::BAD_VALUE; }
        }
        if (const Json* h = doc.find("heightScale")) {
            if (!lit || !textureKind(a.kind) || !h->isNumber()) { return Result::BAD_VALUE; }
            a.heightScale = h->asFloat();
            if (!std::isfinite(a.heightScale)) { return Result::BAD_VALUE; }
        }
        if (const Json* s = doc.find("specular")) {
            if (!lit || !s->isArray() || s->size() != 2 || !s->at(0).isNumber() || !s->at(1).isNumber()) { return Result::BAD_VALUE; }
            a.roughness = s->at(0).asFloat();
            a.specularIntensity = s->at(1).asFloat();
            if (!(a.roughness >= 0.0f && a.roughness <= 1.0f && a.specularIntensity >= 0.0f && a.specularIntensity <= 1.0f)) { return Result::BAD_VALUE; }
        }
        if (const Json* s = doc.find("snap")) {
            if (a.kind != Material2DKind::TEXT || !s->isBool()) { return Result::BAD_VALUE; }
            a.snapSet = true;
            a.snap = s->asBool();
        }
        if (const Json* f = doc.find("filter")) {
            if (!textureKind(a.kind) || !f->isString()) { return Result::BAD_VALUE; }
            size_t len = 0;
            const char* s = f->asString(&len);
            const StringView name(s, len);
            if (name == "NEAREST") { a.nearest = true; }
            else if (!(name == "LINEAR")) { return Result::BAD_VALUE; }
        }
        static const char* const LIGHT_KEYS[LIGHT_TEXTURES] = { "normalTexture", "heightTexture", "specularTexture" };
        for (uint32_t i = 0; i < LIGHT_TEXTURES; ++i) {
            const Json* t = doc.find(LIGHT_KEYS[i]);
            if (!t) { continue; }
            if (!lit || !textureKind(a.kind) || !t->isString()) { return Result::BAD_VALUE; }
            size_t len = 0;
            const char* s = t->asString(&len);
            if (len == 0) { return Result::BAD_VALUE; }
            a.lightPaths[i] = String(StringView(s, len));
        }
        *out = std::move(a);
        return Result::OK;
    }

    void Material2DAsset::dependencies(Array<AssetId>* out) const {
        for (uint32_t i = 0; i < LIGHT_TEXTURES; ++i) {
            if (!lightPaths[i].empty()) { out->pushBack(AssetId{ AssetType::TEXTURE, lightPaths[i].clone() }); }
        }
    }

    bool Material2DAsset::hasLightTextures() const noexcept {
        for (uint32_t i = 0; i < LIGHT_TEXTURES; ++i) {
            if (!lightPaths[i].empty()) { return true; }
        }
        return false;
    }
}
