#include "yr_lit_asset.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstring>

namespace yr {

    /// Lit 이 아는 텍스처 키(LitTexture 차례).
    static const char* const LIT_TEXTURE_KEYS[LIT_TEXTURE_COUNT] = {
        "baseColorTexture", "normalTexture", "metallicRoughnessTexture", "emissiveTexture",
    };
    static_assert(uint32_t(LitTexture::BASE_COLOR) == 0 && uint32_t(LitTexture::NORMAL) == 1 && uint32_t(LitTexture::METALLIC_ROUGHNESS) == 2 &&
                  uint32_t(LitTexture::EMISSIVE) == 3, "LIT_TEXTURE_KEYS follows LitTexture");

    bool AssetLoader<LitMaterial>::checkContext(const Context& context) {
        if (!context.pipeline || !context.descriptor) { YR_DEBUG_ALERT("AssetLoader<LitMaterial>: 파이프라인·기술이 없음"); return false; }
        if (!context.pipeline->isCreated()) { YR_DEBUG_ALERT("AssetLoader<LitMaterial>: 만들지 않은 LitPipeline"); return false; }
        PipelineCreationOptions po;
        context.pipeline->depthPrepassOptions(&po);
        if (!context.descriptor->vertexLayout().matches(po)) {
            YR_DEBUG_ALERT("AssetLoader<LitMaterial>: 기술의 정점 꼴이 LitPipeline 의 정점 꼴과 다름", context.descriptor->name(),
                           uint32_t(context.pipeline->getVertexFormat()));
            return false;
        }
        return true;
    }

    bool AssetLoader<LitMaterial>::dependencies(const Context& context, const std::vector<uint8_t>& bytes, std::vector<AssetId>* out, uint32_t* detail) {
        MaterialAsset table;
        const MaterialAsset::Result r = MaterialAsset::open(bytes.data(), bytes.size(), &table);
        if (r != MaterialAsset::Result::OK) { *detail = uint32_t(r); return false; }
        for (uint32_t s = 0; s < LIT_TEXTURE_COUNT; ++s) {
            if (!context.descriptor->findTexture(LIT_TEXTURE_KEYS[s])) { continue; }   // 기술에 없는 키는 부르지 않음
            const MaterialTexture* t = table.findTexture(LIT_TEXTURE_KEYS[s]);
            if (!t || !t->baked) { continue; }
            out->push_back(AssetId{ AssetType::TEXTURE, t->path });
        }
        return true;
    }

    bool AssetLoader<LitMaterial>::decode(const Context& context, std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
        const MaterialAsset::Result r = MaterialAsset::open(bytes.data(), bytes.size(), &out->table);
        if (r != MaterialAsset::Result::OK) { *detail = uint32_t(r); return false; }
        // dependencies 와 같은 차례로 의존 번호를 셉니다.
        uint32_t next = 0;
        for (uint32_t s = 0; s < LIT_TEXTURE_COUNT; ++s) {
            out->textureDeps[s] = ~0u;
            if (!context.descriptor->findTexture(LIT_TEXTURE_KEYS[s])) { continue; }
            const MaterialTexture* t = out->table.findTexture(LIT_TEXTURE_KEYS[s]);
            if (!t || !t->baked) { continue; }
            out->textureDeps[s] = next++;
        }
        return true;
    }

    bool AssetLoader<LitMaterial>::build(const Context& context, const Staged& staged, const Texture* const* textures, LitMaterial* out, uint32_t* detail) {
        const MaterialAsset& table = staged.table;
        const PipelineDescriptor& desc = *context.descriptor;
        // 값: 표 → 기술의 기본값 → glTF 기본값(타입이 다른 것은 없는 것으로 봄)
        float base[4] = { 1, 1, 1, 1 }, metallic = 1, roughness = 1, emissive[3] = { 0, 0, 0 }, strength = 1, normalScale = 1;
        bool blend = false, doubleSided = false;
        struct Number { const char* key; MaterialValueType type; float* to; uint32_t n; };
        const Number numbers[6] = {
            { "baseColorFactor", MaterialValueType::VEC4, base, 4 },
            { "metallicFactor", MaterialValueType::FLOAT, &metallic, 1 },
            { "roughnessFactor", MaterialValueType::FLOAT, &roughness, 1 },
            { "emissiveFactor", MaterialValueType::VEC3, emissive, 3 },
            { "KHR_materials_emissive_strength.emissiveStrength", MaterialValueType::FLOAT, &strength, 1 },
            { "normalTexture.scale", MaterialValueType::FLOAT, &normalScale, 1 },
        };
        for (const Number& n : numbers) {
            const MaterialProperty* p = table.find(n.key);
            if (p && p->type == n.type) { std::memcpy(n.to, p->number, sizeof(float) * n.n); continue; }
            const PipelineDescriptor::Value* v = desc.findValue(n.key);
            if (v && v->type == n.type) { std::memcpy(n.to, v->number, sizeof(float) * n.n); }
        }
        {
            const MaterialProperty* p = table.find("alphaMode");
            const PipelineDescriptor::Value* v = desc.findValue("alphaMode");
            if (p && p->type == MaterialValueType::STRING) { blend = p->text == "BLEND"; }
            else if (v && v->type == MaterialValueType::STRING) { blend = v->text == "BLEND"; }
        }
        {
            const MaterialProperty* p = table.find("doubleSided");
            const PipelineDescriptor::Value* v = desc.findValue("doubleSided");
            if (p && p->type == MaterialValueType::BOOL) { doubleSided = p->integer != 0; }
            else if (v && v->type == MaterialValueType::BOOL) { doubleSided = v->integer != 0; }
        }
        // 범위(setter 의 디버그 알림은 프로그래머 잘못용이라, 자료 잘못은 여기서 거절)
        bool ok = std::isfinite(normalScale) && std::isfinite(strength) && strength >= 0.0f &&
                  metallic >= 0.0f && metallic <= 1.0f && roughness >= 0.0f && roughness <= 1.0f;
        for (float c : base) { ok = ok && c >= 0.0f && std::isfinite(c); }
        vec3 e(emissive[0] * strength, emissive[1] * strength, emissive[2] * strength);
        ok = ok && e.x >= 0.0f && e.y >= 0.0f && e.z >= 0.0f && std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.z);
        if (!ok) { *detail = uint32_t(LitMaterialLoadResult::BAD_VALUE); return false; }

        // 만들기 전에 값·텍스처를 넣어 두면 create 가 한 번에 올리고 세트를 만듭니다.
        out->setBaseColor(vec4(base[0], base[1], base[2], base[3]));
        out->setMetallic(metallic);
        out->setRoughness(roughness);
        out->setEmissive(e);
        out->setNormalScale(normalScale);
        out->setDoubleSided(doubleSided);
        for (uint32_t s = 0; s < LIT_TEXTURE_COUNT; ++s) {
            if (textures[s]) { out->setTexture(LitTexture(s), textures[s]); }
        }
        if (!context.pipeline->isCreated() || !out->create(*context.pipeline, blend ? LitMode::BLENDED : LitMode::SOLID)) {
            *detail = uint32_t(LitMaterialLoadResult::GRAPHICS);
            return false;
        }
        return true;
    }
}
