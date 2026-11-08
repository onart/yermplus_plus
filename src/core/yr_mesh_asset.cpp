#include "yr_mesh_asset.h"
#include "yr_gfx.h"

#include <cmath>
#include <cstring>

namespace yr {

    static_assert(uint32_t(VertexType::F32) == 0 && uint32_t(VertexType::I8) == 1 && uint32_t(VertexType::I16) == 2 &&
        uint32_t(VertexType::I32) == 3 && uint32_t(VertexType::U8) == 4 && uint32_t(VertexType::U16) == 5 &&
        uint32_t(VertexType::U32) == 6, "MeshFileAttribute::type holds VertexType values");
    static_assert(uint32_t(MeshPositionFormat::FLOAT3) == 0 && uint32_t(MeshPositionFormat::FLOAT2) == 1 &&
        uint32_t(MeshPositionFormat::SNORM16X4) == 2 && uint32_t(MeshPositionFormat::SNORM16X2) == 3,
        "MeshFileHeader::positionFormat holds MeshPositionFormat values");

    MeshAsset::Result MeshAsset::open(std::vector<uint8_t>&& bytes, MeshAsset* out) {
        const uint8_t* const data = bytes.data();
        const size_t size = bytes.size();

        // 머리
        if (size < 8) { return Result::TRUNCATED; }
        MeshFileHeader h;
        std::memcpy(&h.magic, data, 4);
        std::memcpy(&h.version, data + 4, 4);
        if (h.magic != MESH_FILE_MAGIC) { return Result::BAD_MAGIC; }
        if (h.version != MESH_FILE_VERSION) { return Result::BAD_VERSION; }
        if (size < sizeof(MeshFileHeader)) { return Result::TRUNCATED; }
        std::memcpy(&h, data, sizeof(MeshFileHeader));

        const bool gpu = (h.flags & MESH_FILE_GPU) != 0;
        const bool cpu = (h.flags & MESH_FILE_CPU_COPY) != 0;
        if ((h.flags & ~uint32_t(MESH_FILE_GPU | MESH_FILE_CPU_COPY)) != 0 || (!gpu && !cpu)) { return Result::CORRUPT; }
        if (h.vertexCount == 0 || h.indexCount == 0 || h.lodCount == 0 || h.partCount == 0) { return Result::CORRUPT; }
        if (h.positionFormat > uint32_t(MeshPositionFormat::SNORM16X2)) { return Result::CORRUPT; }
        if (gpu) {
            // 보폭 상한은 Vulkan 의 maxVertexInputBindingStride 보장 최소값입니다(크기 셈이 넘치지 않게도 함).
            if (h.vertexStride == 0 || h.vertexStride > 2048 || h.attributeCount == 0 || h.attributeCount > VERTEX_SEMANTIC_COUNT) { return Result::CORRUPT; }
            if (h.indexSize != 2 && h.indexSize != 4) { return Result::CORRUPT; }
        }
        else {
            if (h.vertexStride != 0 || h.attributeCount != 0 || h.indexSize != 4) { return Result::CORRUPT; }
        }

        // 크기: 표 → GPU 판 → CPU 사본. 항마다 2^44 아래라 합이 넘치지 않습니다(부분 표만 먼저 따로 봄).
        const uint64_t partEntries = uint64_t(h.lodCount) * h.partCount;
        if (partEntries > size / sizeof(MeshFilePart)) { return Result::TRUNCATED; }
        const uint64_t attributesAt = sizeof(MeshFileHeader);
        const uint64_t lodsAt = attributesAt + uint64_t(h.attributeCount) * sizeof(MeshFileAttribute);
        const uint64_t partsAt = lodsAt + uint64_t(h.lodCount) * sizeof(MeshFileLod);
        const uint64_t gpuAt = partsAt + partEntries * sizeof(MeshFilePart);
        uint64_t cpuAt = gpuAt;
        uint64_t gpuIndicesAt = gpuAt;
        if (gpu) {
            gpuIndicesAt = gpuAt + uint64_t(h.vertexCount) * h.vertexStride;
            cpuAt = gpuIndicesAt + ((uint64_t(h.indexCount) * h.indexSize + 3) & ~uint64_t(3));
        }
        uint64_t end = cpuAt;
        if (cpu) { end = cpuAt + uint64_t(h.vertexCount) * 12 + uint64_t(h.indexCount) * 4; }
        if (end > size) { return Result::TRUNCATED; }
        if (end < size) { return Result::CORRUPT; }

        MeshAsset m;

        // 속성 표
        m.attributes_.resize(h.attributeCount);
        uint32_t seen = 0;
        const MeshFileAttribute* position = nullptr;
        MeshFileAttribute positionAttribute{};
        for (uint32_t i = 0; i < h.attributeCount; ++i) {
            MeshFileAttribute a;
            std::memcpy(&a, data + attributesAt + uint64_t(i) * sizeof(MeshFileAttribute), sizeof(a));
            if (a.semantic >= VERTEX_SEMANTIC_COUNT || a.type > uint32_t(VertexType::U32) || a.components == 0 || a.components > 4 || a.normalized > 1) { return Result::CORRUPT; }
            if (a.type == uint32_t(VertexType::F32) && a.normalized != 0) { return Result::CORRUPT; }
            uint32_t scalar = 0;
            if (a.type == uint32_t(VertexType::F32) || a.type == uint32_t(VertexType::I32) || a.type == uint32_t(VertexType::U32)) { scalar = 4; }
            else if (a.type == uint32_t(VertexType::I16) || a.type == uint32_t(VertexType::U16)) { scalar = 2; }
            else if (a.type == uint32_t(VertexType::I8) || a.type == uint32_t(VertexType::U8)) { scalar = 1; }
            else { return Result::CORRUPT; }
            if (uint64_t(a.offset) + uint64_t(scalar) * a.components > h.vertexStride) { return Result::CORRUPT; }
            if ((seen & (1u << a.semantic)) != 0) { return Result::CORRUPT; }
            seen |= 1u << a.semantic;
            if (a.semantic == uint32_t(VertexSemantic::POSITION)) { positionAttribute = a; position = &positionAttribute; }
            m.attributes_[i] = MeshVertexAttribute{ VertexSemantic(a.semantic), VertexType(a.type), a.components, a.normalized != 0, a.offset };
        }
        if (gpu) {
            // 위치 칸(가속 구조가 읽는 꼴)은 POSITION 속성과 같아야 합니다.
            if (!position || position->offset != h.positionOffset) { return Result::CORRUPT; }
            bool same = false;
            if (h.positionFormat == uint32_t(MeshPositionFormat::FLOAT3)) { same = position->type == uint32_t(VertexType::F32) && position->components == 3; }
            else if (h.positionFormat == uint32_t(MeshPositionFormat::FLOAT2)) { same = position->type == uint32_t(VertexType::F32) && position->components == 2; }
            else if (h.positionFormat == uint32_t(MeshPositionFormat::SNORM16X4)) { same = position->type == uint32_t(VertexType::I16) && position->components == 4 && position->normalized != 0; }
            else if (h.positionFormat == uint32_t(MeshPositionFormat::SNORM16X2)) { same = position->type == uint32_t(VertexType::I16) && position->components == 2 && position->normalized != 0; }
            else { return Result::CORRUPT; }
            if (!same) { return Result::CORRUPT; }
        }

        // LOD 단계·부분
        m.lods_.resize(h.lodCount);
        for (uint32_t i = 0; i < h.lodCount; ++i) {
            MeshFileLod l;
            std::memcpy(&l, data + lodsAt + uint64_t(i) * sizeof(MeshFileLod), sizeof(l));
            if (!std::isfinite(l.error) || l.error < 0.0f || (i == 0 && l.error != 0.0f)) { return Result::CORRUPT; }
            m.lods_[i] = MeshLod{ l.error };
        }
        m.parts_.resize(size_t(partEntries));
        for (size_t i = 0; i < size_t(partEntries); ++i) {
            MeshFilePart p;
            std::memcpy(&p, data + partsAt + uint64_t(i) * sizeof(MeshFilePart), sizeof(p));
            if (uint64_t(p.first) + p.count > h.indexCount || p.count % 3 != 0 || p.materialSlot >= h.materialSlotCount) { return Result::CORRUPT; }
            // 한 부분의 머티리얼 칸은 단계끼리 같습니다.
            if (i >= h.partCount && p.materialSlot != m.parts_[i % h.partCount].materialSlot) { return Result::CORRUPT; }
            m.parts_[i] = MeshPart{ p.first, p.count, p.materialSlot, p.bounds };
        }

        // 인덱스가 정점 안인지 봅니다(GPU 판과 CPU 사본 각각).
        if (gpu) {
            const uint8_t* idx = data + gpuIndicesAt;
            if (h.indexSize == 2) {
                for (uint32_t i = 0; i < h.indexCount; ++i) {
                    uint16_t v;
                    std::memcpy(&v, idx + size_t(i) * 2, 2);
                    if (v >= h.vertexCount) { return Result::CORRUPT; }
                }
            }
            else {
                for (uint32_t i = 0; i < h.indexCount; ++i) {
                    uint32_t v;
                    std::memcpy(&v, idx + size_t(i) * 4, 4);
                    if (v >= h.vertexCount) { return Result::CORRUPT; }
                }
            }
        }
        if (cpu) {
            m.cpuPositions_.resize(size_t(h.vertexCount) * 3);
            std::memcpy(m.cpuPositions_.data(), data + cpuAt, size_t(h.vertexCount) * 12);
            m.cpuIndices_.resize(h.indexCount);
            std::memcpy(m.cpuIndices_.data(), data + cpuAt + uint64_t(h.vertexCount) * 12, size_t(h.indexCount) * 4);
            for (uint32_t i = 0; i < h.indexCount; ++i) {
                if (m.cpuIndices_[i] >= h.vertexCount) { return Result::CORRUPT; }
            }
        }

        if (gpu) {
            // 지문: 보폭 ≤ 2048·칸 ≤ 8 을 위에서 보았으므로 add 가 늘 됩니다.
            for (const MeshVertexAttribute& a : m.attributes_) { m.layout_.add(a.semantic, a.type, a.components, a.normalized, a.offset); }
            m.layout_.stride = uint16_t(h.vertexStride);
        }
        m.bounds_ = h.bounds;
        m.vertexCount_ = h.vertexCount;
        m.vertexStride_ = h.vertexStride;
        m.indexCount_ = h.indexCount;
        m.indexSize_ = h.indexSize;
        m.positionOffset_ = h.positionOffset;
        m.positionFormat_ = MeshPositionFormat(h.positionFormat);
        m.partCount_ = h.partCount;
        m.materialSlotCount_ = h.materialSlotCount;
        m.hasGpu_ = gpu;
        if (gpu) {
            m.gpuOffset_ = size_t(gpuAt);
            m.bytes_ = std::move(bytes);
        }
        *out = std::move(m);
        return Result::OK;
    }

    MeshAsset::Result MeshAsset::createMesh() {
        if (!hasGpu_ || mesh_) { return Result::OK; }
        const uint8_t* vertices = bytes_.data() + gpuOffset_;
        MeshCreationOptions o;
        o.vertices = vertices;
        o.vertexCount = vertexCount_;
        o.vertexStride = vertexStride_;
        o.indices = vertices + size_t(vertexCount_) * vertexStride_;
        o.indexCount = indexCount_;
        o.indexSize = indexSize_;
        o.fixed = true;
        o.positionOffset = positionOffset_;
        o.positionFormat = positionFormat_;
        Mesh created = Graphics::createMesh(o);
        if (!created) { return Result::GRAPHICS; }
        mesh_ = std::move(created);
        std::vector<uint8_t>().swap(bytes_);
        gpuOffset_ = 0;
        return Result::OK;
    }

    const MeshVertexAttribute* MeshAsset::findAttribute(VertexSemantic semantic) const noexcept {
        for (const MeshVertexAttribute& a : attributes_) {
            if (a.semantic == semantic) { return &a; }
        }
        return nullptr;
    }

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
