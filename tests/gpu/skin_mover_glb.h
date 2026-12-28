#ifndef YR_TESTS_SKIN_MOVER_GLB_H_
#define YR_TESTS_SKIN_MOVER_GLB_H_

// 뿌리 관절이 바인드 자세의 메시 경계를 벗어나는 작은 스킨 .glb(앱 요청 E39 시험용, unit/anim·gpu/animmodel_bounds 가 같이 씀).
// 노드 0 뿌리 → 1 스킨 메시(1×1 사각형, 원점 중심)·2 관절. 클립 하나: 관절이 0.1 초 동안 x 로 0 → SKIN_MOVER_DISTANCE.

#include "../../src/core/yr_array.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace yr {
    constexpr float SKIN_MOVER_DISTANCE = 10.0f;

    /// clipName 은 클립의 JSON 이름 칸(쉼표까지, 이름 없는 클립은 "").
    inline Array<uint8_t> skinMoverGlb(const char* clipName = "\"name\":\"move\",") {
        struct Bin {
            float pos[4][3], nrm[4][3], uv[4][2];
            uint8_t jnt[4][4];
            float wgt[4][4], ibm[16], time[2], move[2][3];
            uint16_t idx[6];
        } b = { { { -0.5f, -0.5f, 0 }, { 0.5f, -0.5f, 0 }, { 0.5f, 0.5f, 0 }, { -0.5f, 0.5f, 0 } },
                { { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 } },
                { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } },
                {},
                { { 1, 0, 0, 0 }, { 1, 0, 0, 0 }, { 1, 0, 0, 0 }, { 1, 0, 0, 0 } },
                { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 },
                { 0.0f, 0.1f },
                { { 0, 0, 0 }, { SKIN_MOVER_DISTANCE, 0, 0 } },
                { 0, 1, 2, 0, 2, 3 } };
        static_assert(sizeof(Bin) == 316, "glb bin");
        char json[2600];
        int n = std::snprintf(json, sizeof(json),
            "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
            "\"nodes\":[{\"name\":\"root\",\"children\":[1,2]},{\"name\":\"quad\",\"mesh\":0,\"skin\":0},{\"name\":\"mover\"}],"
            "\"materials\":[{\"name\":\"m\",\"doubleSided\":true}],"
            "\"meshes\":[{\"name\":\"quad\",\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"JOINTS_0\":3,\"WEIGHTS_0\":4},"
            "\"indices\":8,\"material\":0}]}],"
            "\"skins\":[{\"joints\":[2],\"inverseBindMatrices\":5}],"
            "\"animations\":[{%s\"channels\":[{\"sampler\":0,\"target\":{\"node\":2,\"path\":\"translation\"}}],"
            "\"samplers\":[{\"input\":6,\"output\":7}]}],"
            "\"buffers\":[{\"byteLength\":316}],\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":48},{\"buffer\":0,\"byteOffset\":48,\"byteLength\":48},"
            "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":32},{\"buffer\":0,\"byteOffset\":128,\"byteLength\":16},"
            "{\"buffer\":0,\"byteOffset\":144,\"byteLength\":64},{\"buffer\":0,\"byteOffset\":208,\"byteLength\":64},"
            "{\"buffer\":0,\"byteOffset\":272,\"byteLength\":8},{\"buffer\":0,\"byteOffset\":280,\"byteLength\":24},"
            "{\"buffer\":0,\"byteOffset\":304,\"byteLength\":12}],\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\",\"min\":[-0.5,-0.5,0],\"max\":[0.5,0.5,0]},"
            "{\"bufferView\":1,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"},{\"bufferView\":2,\"componentType\":5126,\"count\":4,\"type\":\"VEC2\"},"
            "{\"bufferView\":3,\"componentType\":5121,\"count\":4,\"type\":\"VEC4\"},{\"bufferView\":4,\"componentType\":5126,\"count\":4,\"type\":\"VEC4\"},"
            "{\"bufferView\":5,\"componentType\":5126,\"count\":1,\"type\":\"MAT4\"},"
            "{\"bufferView\":6,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[0.1]},"
            "{\"bufferView\":7,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},{\"bufferView\":8,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"}]}", clipName);
        Array<uint8_t> out;
        if (n <= 0 || size_t(n) + 4 >= sizeof(json)) { return out; }
        while (n % 4) { json[n++] = ' '; }
        const uint32_t head[5] = { 0x46546C67u, 2u, uint32_t(12 + 8 + n + 8 + sizeof(b)), uint32_t(n), 0x4E4F534Au };
        const uint32_t bin[2] = { uint32_t(sizeof(b)), 0x004E4942u };
        out.resize(head[2]);
        uint8_t* p = out.data();
        std::memcpy(p, head, sizeof(head)); p += sizeof(head);
        std::memcpy(p, json, size_t(n)); p += n;
        std::memcpy(p, bin, sizeof(bin)); p += sizeof(bin);
        std::memcpy(p, &b, sizeof(b));
        return out;
    }
}

#endif // YR_TESTS_SKIN_MOVER_GLB_H_
