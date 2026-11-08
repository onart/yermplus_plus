#ifndef YR_MODEL_FORMAT_H_
#define YR_MODEL_FORMAT_H_

// 모델(.yrmodel)의 파일 꼴(spec-07b Q1). 가져오기 도구(tools/yr_gltf)가 쓰고 런타임 로더(K6c)가 읽습니다. 노드 트리와, 메시마다 머티리얼
// 칸 → 머티리얼 경로의 짝을 드는 불변 데이터입니다. 씬에 펼치는 것은 윗단입니다. 엔진의 다른 헤더에 기대지 않습니다.
//
// 모든 값은 리틀 엔디언이고 칸은 4 바이트 단위로 붙어 있습니다. 차례:
//   ModelFileHeader
//   ModelFileMesh × meshCount       메시 애셋(MESH)의 가상 경로와 그 칸 범위.
//   ModelFileSlot × slotCount       메시의 머티리얼 칸 차례대로 머티리얼 애셋(MATERIAL)의 가상 경로.
//   ModelFileNode × nodeCount       부모가 자식보다 앞(깊이 우선). 뿌리가 여럿일 수 있습니다.
//   글자 칸 stringBytes(이름·경로, 끝 0 없음) + 4 바이트 맞춤 0 채움
// 파일 크기는 이 합과 같아야 합니다.
//
// 변환은 엔진 규약(왼손, Y 위)입니다. 도구가 굽는 때 바꿉니다(glTF 는 Z 를 뒤집음: 이동 z → −z, 쿼터니언 (x, y, z, w) → (−x, −y, z, w)).
// 노드의 지역 변환 = 이동 · 회전 · 크기(크기 먼저). glTF 의 행렬 노드는 도구가 이렇게 나눕니다.

#include <cstdint>

namespace yr {

    /// 'YRMD'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t MODEL_FILE_MAGIC = 0x444D5259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다.
    constexpr uint32_t MODEL_FILE_VERSION = 1;
    /// 부모·메시가 없음.
    constexpr uint32_t MODEL_FILE_NONE = 0xFFFFFFFFu;

    struct ModelFileHeader {
        uint32_t magic;
        uint32_t version;
        uint32_t meshCount;
        uint32_t slotCount;
        uint32_t nodeCount;
        uint32_t stringBytes;
    };

    struct ModelFileMesh {
        uint32_t pathOffset;
        uint32_t pathLength;
        /// 이 메시의 칸은 ModelFileSlot [firstSlot, firstSlot + slotCount). slotCount 는 메시의 materialSlotCount 와 같습니다.
        uint32_t firstSlot;
        uint32_t slotCount;
    };

    struct ModelFileSlot {
        uint32_t pathOffset;
        uint32_t pathLength;
    };

    struct ModelFileNode {
        uint32_t nameOffset;
        uint32_t nameLength;
        /// 부모 노드 번호(< 이 노드 번호) 또는 MODEL_FILE_NONE.
        uint32_t parent;
        /// ModelFileMesh 번호 또는 MODEL_FILE_NONE.
        uint32_t mesh;
        float translation[3];
        /// 쿼터니언 (x, y, z, w).
        float rotation[4];
        float scale[3];
    };

    static_assert(sizeof(ModelFileHeader) == 24, "model file layout");
    static_assert(sizeof(ModelFileMesh) == 16, "model file layout");
    static_assert(sizeof(ModelFileSlot) == 8, "model file layout");
    static_assert(sizeof(ModelFileNode) == 56, "model file layout");
}

#endif // YR_MODEL_FORMAT_H_
