#include "yr_vertex_layout.h"

namespace yr {

    bool MeshVertexLayout::add(VertexSemantic semantic, VertexType type, uint32_t components, bool normalized, uint32_t offset) noexcept {
        if (count >= VERTEX_SEMANTIC_COUNT || offset > 0xFFFFu) { return false; }
        entries[count] = Entry{ uint8_t(semantic), uint8_t(type), uint8_t(components), uint8_t(normalized ? 1 : 0), uint16_t(offset) };
        ++count;
        return true;
    }

    const MeshVertexLayout::Entry* MeshVertexLayout::find(VertexSemantic semantic) const noexcept {
        for (uint32_t i = 0; i < count; ++i) {
            if (entries[i].semantic == uint8_t(semantic)) { return &entries[i]; }
        }
        return nullptr;
    }

    bool MeshVertexLayout::matches(const PipelineCreationOptions& pipeline) const noexcept {
        if (empty() || pipeline.vertexStride != stride) { return false; }
        for (uint32_t i = 0; i < pipeline.vertexAttributeCount; ++i) {
            const VertexAttribute& p = pipeline.vertexAttributes[i];
            bool found = false;
            for (uint32_t k = 0; k < count; ++k) {
                const Entry& a = entries[k];
                // 정규화는 정수 형식에서만 뜻이 있습니다(F32 는 파이프라인 쪽 값을 보지 않음).
                if (a.offset == p.offset && a.components == p.components && a.type == uint8_t(p.type) &&
                    (a.type == uint8_t(VertexType::F32) || (a.normalized != 0) == p.normalized)) { found = true; break; }
            }
            if (!found) { return false; }
        }
        return true;
    }

    bool MeshVertexLayout::operator==(const MeshVertexLayout& o) const noexcept {
        if (stride != o.stride || count != o.count) { return false; }
        for (uint32_t i = 0; i < count; ++i) {
            const Entry& a = entries[i];
            const Entry* b = o.find(VertexSemantic(a.semantic));
            if (!b || b->type != a.type || b->components != a.components || b->normalized != a.normalized || b->offset != a.offset) { return false; }
        }
        return true;
    }
}
