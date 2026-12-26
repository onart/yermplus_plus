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
//   ModelFileSkin × skinCount       골격(v2, spec-58 AN1): 관절 목록 구간.
//   ModelFileJoint × jointCount     골격마다 [firstJoint, firstJoint + jointCount) — 정점의 JOINTS0 번호가 이 구간 안 번호입니다.
//   글자 칸 stringBytes(이름·경로, 끝 0 없음) + 4 바이트 맞춤 0 채움
// 파일 크기는 이 합과 같아야 합니다.
//
// 변환은 엔진 규약(왼손, Y 위)입니다. 도구가 굽는 때 바꿉니다(glTF 는 Z 를 뒤집음: 이동 z → −z, 쿼터니언 (x, y, z, w) → (−x, −y, z, w)).
// 노드의 지역 변환 = 이동 · 회전 · 크기(크기 먼저). glTF 의 행렬 노드는 도구가 이렇게 나눕니다.
// 스킨(v2): 스킨 메시 노드는 skin 을 가리킵니다. 관절 행렬 = 관절 노드의 모델 공간 변환 · 역바인드 행렬이고, 스킨 메시는 자기 노드 변환
// 대신 모델 공간에 놓입니다(glTF 규약 — 스킨 메시 노드의 변환은 쓰지 않음). 역바인드 행렬은 행 우선(rmat4 와 같은 저장, 열벡터를
// 오른쪽에 곱함)이고 엔진 좌표로 바꾼 것입니다(Z 뒤집기 S = diag(1, 1, −1, 1) 로 S·M·S, 이동 칸에 배율).
// 스킨 경계(v3): 스킨 메시 노드는 skinBounds 를 가집니다 — 쉼 자세와 같은 glTF 의 모든 클립에서 스킨한 정점이 지나는 자리를 덮는 고정
// AABB(노드 지역)에 조금의 여유를 두고 메시 경계와 합친 것입니다. 스킨 항목의 컬링 경계로 그대로 씁니다(프레임마다 셈하지 않음).
// 다른 파일의 클립이나 덮어쓴 관절은 벗어날 수 있습니다. 그때는 쓰는 쪽이 항목의 경계를 넓힙니다.

#include <cstdint>

namespace yr {

    /// 'YRMD'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t MODEL_FILE_MAGIC = 0x444D5259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다.
    constexpr uint32_t MODEL_FILE_VERSION = 3;
    /// 부모·메시가 없음.
    constexpr uint32_t MODEL_FILE_NONE = 0xFFFFFFFFu;

    struct ModelFileHeader {
        uint32_t magic;
        uint32_t version;
        uint32_t meshCount;
        uint32_t slotCount;
        uint32_t nodeCount;
        uint32_t stringBytes;
        uint32_t skinCount;
        uint32_t jointCount;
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
        /// ModelFileSkin 번호 또는 MODEL_FILE_NONE(v2). 메시가 있을 때만 뜻이 있습니다.
        uint32_t skin;
        /// 스킨 경계(v3, 노드 지역). skin 이 MODEL_FILE_NONE 이면 0.
        float skinBoundsMin[3];
        float skinBoundsMax[3];
    };

    struct ModelFileSkin {
        uint32_t firstJoint;
        uint32_t jointCount;
        /// 골격 뿌리 노드(glTF skeleton, 없으면 MODEL_FILE_NONE). 참고용 — 관절 행렬은 모델 공간에서 지음.
        uint32_t skeleton;
        uint32_t reserved;
    };

    struct ModelFileJoint {
        /// 관절 노드 번호(< nodeCount).
        uint32_t node;
        /// 역바인드 행렬(행 우선 4x4, 엔진 좌표).
        float inverseBind[16];
    };

    static_assert(sizeof(ModelFileHeader) == 32, "model file layout");
    static_assert(sizeof(ModelFileMesh) == 16, "model file layout");
    static_assert(sizeof(ModelFileSlot) == 8, "model file layout");
    static_assert(sizeof(ModelFileNode) == 84, "model file layout");
    static_assert(sizeof(ModelFileSkin) == 16, "model file layout");
    static_assert(sizeof(ModelFileJoint) == 68, "model file layout");
}

#endif // YR_MODEL_FORMAT_H_
