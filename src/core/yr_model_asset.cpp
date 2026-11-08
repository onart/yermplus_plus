#include "yr_model_asset.h"

#include <cstring>

namespace yr {

    ModelAsset::Result ModelAsset::open(const uint8_t* data, size_t size, ModelAsset* out) {
        if (size < 8) { return Result::TRUNCATED; }
        ModelFileHeader h;
        std::memcpy(&h.magic, data, 4);
        std::memcpy(&h.version, data + 4, 4);
        if (h.magic != MODEL_FILE_MAGIC) { return Result::BAD_MAGIC; }
        if (h.version != MODEL_FILE_VERSION) { return Result::BAD_VERSION; }
        if (size < sizeof(ModelFileHeader)) { return Result::TRUNCATED; }
        std::memcpy(&h, data, sizeof(h));

        // 크기: 항마다 2^38 아래라 합이 넘치지 않습니다.
        const uint64_t meshesAt = sizeof(ModelFileHeader);
        const uint64_t slotsAt = meshesAt + uint64_t(h.meshCount) * sizeof(ModelFileMesh);
        const uint64_t nodesAt = slotsAt + uint64_t(h.slotCount) * sizeof(ModelFileSlot);
        const uint64_t strAt = nodesAt + uint64_t(h.nodeCount) * sizeof(ModelFileNode);
        const uint64_t end = strAt + ((uint64_t(h.stringBytes) + 3) & ~uint64_t(3));
        if (end > size) { return Result::TRUNCATED; }
        if (end < size) { return Result::CORRUPT; }
        const char* const strings = reinterpret_cast<const char*>(data + strAt);
        auto inStrings = [&](uint32_t offset, uint32_t length) { return uint64_t(offset) + length <= h.stringBytes; };

        ModelAsset m;
        m.meshes_.resize(h.meshCount);
        for (uint32_t i = 0; i < h.meshCount; ++i) {
            ModelFileMesh f;
            std::memcpy(&f, data + meshesAt + uint64_t(i) * sizeof(f), sizeof(f));
            if (!inStrings(f.pathOffset, f.pathLength) || f.pathLength == 0) { return Result::CORRUPT; }
            if (uint64_t(f.firstSlot) + f.slotCount > h.slotCount) { return Result::CORRUPT; }
            m.meshes_[i].path.assign(strings + f.pathOffset, f.pathLength);
            m.meshes_[i].firstSlot = f.firstSlot;
            m.meshes_[i].slotCount = f.slotCount;
        }
        m.slots_.resize(h.slotCount);
        for (uint32_t i = 0; i < h.slotCount; ++i) {
            ModelFileSlot f;
            std::memcpy(&f, data + slotsAt + uint64_t(i) * sizeof(f), sizeof(f));
            if (!inStrings(f.pathOffset, f.pathLength) || f.pathLength == 0) { return Result::CORRUPT; }
            m.slots_[i].assign(strings + f.pathOffset, f.pathLength);
        }
        m.nodes_.resize(h.nodeCount);
        for (uint32_t i = 0; i < h.nodeCount; ++i) {
            ModelFileNode f;
            std::memcpy(&f, data + nodesAt + uint64_t(i) * sizeof(f), sizeof(f));
            if (!inStrings(f.nameOffset, f.nameLength)) { return Result::CORRUPT; }
            // 부모가 먼저(차례대로 돌며 부모의 월드 변환을 쓸 수 있게)
            if (f.parent != MODEL_FILE_NONE && f.parent >= i) { return Result::CORRUPT; }
            if (f.mesh != MODEL_FILE_NONE && f.mesh >= h.meshCount) { return Result::CORRUPT; }
            ModelNode& n = m.nodes_[i];
            n.name.assign(strings + f.nameOffset, f.nameLength);
            n.parent = f.parent;
            n.mesh = f.mesh;
            std::memcpy(n.translation, f.translation, sizeof(n.translation));
            std::memcpy(n.rotation, f.rotation, sizeof(n.rotation));
            std::memcpy(n.scale, f.scale, sizeof(n.scale));
        }
        *out = std::move(m);
        return Result::OK;
    }
}
