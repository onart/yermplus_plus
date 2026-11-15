#include "yr_material_asset.h"

#include "yr_algorithm.h"
#include <cstring>

namespace yr {

    MaterialAsset::Result MaterialAsset::open(const uint8_t* data, size_t size, MaterialAsset* out) {
        if (size < 8) { return Result::TRUNCATED; }
        MaterialFileHeader h;
        std::memcpy(&h.magic, data, 4);
        std::memcpy(&h.version, data + 4, 4);
        if (h.magic != MATERIAL_FILE_MAGIC) { return Result::BAD_MAGIC; }
        if (h.version != MATERIAL_FILE_VERSION) { return Result::BAD_VERSION; }
        if (size < sizeof(MaterialFileHeader)) { return Result::TRUNCATED; }
        std::memcpy(&h, data, sizeof(h));

        // 크기: 항마다 2^37 아래라 합이 넘치지 않습니다.
        const uint64_t propsAt = sizeof(MaterialFileHeader);
        const uint64_t texAt = propsAt + uint64_t(h.propertyCount) * sizeof(MaterialFileProperty);
        const uint64_t strAt = texAt + uint64_t(h.textureCount) * sizeof(MaterialFileTexture);
        const uint64_t end = strAt + ((uint64_t(h.stringBytes) + 3) & ~uint64_t(3));
        if (end > size) { return Result::TRUNCATED; }
        if (end < size) { return Result::CORRUPT; }
        const char* const strings = reinterpret_cast<const char*>(data + strAt);
        auto inStrings = [&](uint32_t offset, uint32_t length) { return uint64_t(offset) + length <= h.stringBytes; };

        MaterialAsset m;
        m.textures_.resize(h.textureCount);
        for (uint32_t i = 0; i < h.textureCount; ++i) {
            MaterialFileTexture t;
            std::memcpy(&t, data + texAt + uint64_t(i) * sizeof(t), sizeof(t));
            if (!inStrings(t.pathOffset, t.pathLength) || !inStrings(t.sourceOffset, t.sourceLength)) { return Result::CORRUPT; }
            if ((t.flags & ~uint32_t(MATERIAL_TEXTURE_BAKED | MATERIAL_TEXTURE_SRGB | MATERIAL_TEXTURE_TRANSFORM)) != 0) { return Result::CORRUPT; }
            const bool baked = (t.flags & MATERIAL_TEXTURE_BAKED) != 0;
            // 구운 것만 경로가 있고, sRGB 표시는 구운 것에만
            if (baked != (t.pathLength != 0) || (!baked && (t.flags & MATERIAL_TEXTURE_SRGB) != 0)) { return Result::CORRUPT; }
            MaterialTexture& o = m.textures_[i];
            o.path.assign(strings + t.pathOffset, t.pathLength);
            o.source.assign(strings + t.sourceOffset, t.sourceLength);
            o.baked = baked;
            o.srgb = (t.flags & MATERIAL_TEXTURE_SRGB) != 0;
            o.transform = (t.flags & MATERIAL_TEXTURE_TRANSFORM) != 0;
            o.texCoord = t.texCoord;
            o.magFilter = t.magFilter;
            o.minFilter = t.minFilter;
            o.wrapS = t.wrapS;
            o.wrapT = t.wrapT;
            o.offset[0] = t.offset[0];
            o.offset[1] = t.offset[1];
            o.rotation = t.rotation;
            o.scale[0] = t.scale[0];
            o.scale[1] = t.scale[1];
            o.transformTexCoord = t.transformTexCoord;
        }

        m.properties_.resize(h.propertyCount);
        for (uint32_t i = 0; i < h.propertyCount; ++i) {
            MaterialFileProperty p;
            std::memcpy(&p, data + propsAt + uint64_t(i) * sizeof(p), sizeof(p));
            if (!inStrings(p.keyOffset, p.keyLength) || p.type >= MATERIAL_VALUE_TYPE_COUNT) { return Result::CORRUPT; }
            MaterialProperty& o = m.properties_[i];
            o.key.assign(strings + p.keyOffset, p.keyLength);
            // 이분 탐색의 전제: 키가 바이트 사전순으로 엄격히 늘어남(겹침 없음).
            if (i > 0 && !(m.properties_[i - 1].key < o.key)) { return Result::CORRUPT; }
            o.type = MaterialValueType(p.type);
            switch (o.type) {
            case MaterialValueType::FLOAT:
            case MaterialValueType::VEC2:
            case MaterialValueType::VEC3:
            case MaterialValueType::VEC4:
                std::memcpy(o.number, p.value, sizeof(o.number));
                break;
            case MaterialValueType::INT:
                std::memcpy(&o.integer, &p.value[0], 4);
                break;
            case MaterialValueType::BOOL:
                if (p.value[0] > 1) { return Result::CORRUPT; }
                o.integer = int32_t(p.value[0]);
                break;
            case MaterialValueType::STRING:
                if (!inStrings(p.value[0], p.value[1])) { return Result::CORRUPT; }
                o.text.assign(strings + p.value[0], p.value[1]);
                break;
            case MaterialValueType::TEXTURE:
                if (p.value[0] >= h.textureCount) { return Result::CORRUPT; }
                o.texture = p.value[0];
                break;
            }
        }
        *out = std::move(m);
        return Result::OK;
    }

    const MaterialProperty* MaterialAsset::find(const char* key) const noexcept {
        auto it = yr::lowerBound(properties_.begin(), properties_.end(), key,
                                   [](const MaterialProperty& p, const char* k) { return p.key.compare(k) < 0; });
        if (it == properties_.end() || it->key.compare(key) != 0) { return nullptr; }
        return &*it;
    }

    const MaterialTexture* MaterialAsset::findTexture(const char* key) const noexcept {
        const MaterialProperty* p = find(key);
        if (!p || p->type != MaterialValueType::TEXTURE) { return nullptr; }
        return &textures_[p->texture];
    }
}
