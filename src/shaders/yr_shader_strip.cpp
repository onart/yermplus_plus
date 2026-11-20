#include "yr_shader_strip.h"

#include <cstring>

#include "yr_shader_blob.h"

namespace yr {

    ShaderStrip::Result ShaderStrip::strip(const void* data, size_t size, uint32_t targets, Array<uint8_t>* out) {
        if(targets == 0 || (targets >> SHADER_TARGET_COUNT) != 0) { return Result::BAD_TARGETS; }
        ShaderBlob blob;
        if(ShaderBlob::open(data, size, &blob) != ShaderBlob::Result::OK) { return Result::BAD_INPUT; }
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        ShaderFileHeader h;
        std::memcpy(&h, bytes, sizeof(h));

        // 남긴 집합: 벗긴 컨테이너면 그 집합과의 교집합
        uint32_t kept = targets;
        if(h.flags & SHADER_FLAG_STRIPPED) { kept &= (h.flags & SHADER_FLAG_KEPT_MASK) >> SHADER_FLAG_KEPT_SHIFT; }

        // 늘어놓기는 yr_shaderc buildContainer 와 같음: 머리, 정점 입력, 결합 쌍, 4 정렬, 대상 순서로 블롭(텍스트는 끝 NUL), 블롭마다 4 정렬
        Array<uint8_t> o;
        o.assign(sizeof(h), 0);
        const uint32_t viBytes = h.vertexInputCount * uint32_t(sizeof(ShaderVertexInput));
        const uint32_t cpBytes = h.combinedPairCount * uint32_t(sizeof(ShaderCombinedPair));
        const uint32_t viOffset = uint32_t(o.size());
        o.insert(o.end(), bytes + h.vertexInputOffset, bytes + h.vertexInputOffset + viBytes);
        const uint32_t cpOffset = uint32_t(o.size());
        o.insert(o.end(), bytes + h.combinedPairOffset, bytes + h.combinedPairOffset + cpBytes);
        while(o.size() % 4) { o.pushBack(0); }
        h.vertexInputOffset = viOffset;
        h.combinedPairOffset = cpOffset;
        for(uint32_t t = 0; t < SHADER_TARGET_COUNT; ++t) {
            ShaderBlobRange& r = h.blobs[t];
            if(r.size == 0) { continue; }
            if(!(kept & (1u << t))) {
                r = ShaderBlobRange{ 0, 0 };
                continue;
            }
            const bool text = t == uint32_t(ShaderTarget::GLSL) || t == uint32_t(ShaderTarget::ESSL) || t == uint32_t(ShaderTarget::WGSL) ||
                              t == uint32_t(ShaderTarget::ESSL_FETCH);
            const uint32_t from = r.offset;
            r.offset = uint32_t(o.size());
            o.insert(o.end(), bytes + from, bytes + from + r.size + (text ? 1u : 0u));
            while(o.size() % 4) { o.pushBack(0); }
        }
        h.flags = (h.flags & SHADER_FLAG_RAY_QUERY) | SHADER_FLAG_STRIPPED | (kept << SHADER_FLAG_KEPT_SHIFT);
        h.fileSize = uint32_t(o.size());
        std::memcpy(o.data(), &h, sizeof(h));
        *out = std::move(o);
        return Result::OK;
    }
}
