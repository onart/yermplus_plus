#ifndef YR_MESH_FORMAT_H_
#define YR_MESH_FORMAT_H_

// 구운 메시(.yrmesh)의 파일 꼴(spec-07b K6a). 런타임 로더(yr_mesh_asset.h)와 가져오기 도구가 함께 씁니다. 엔진의 다른 헤더에 기대지 않습니다.
//
// 모든 값은 리틀 엔디언이고, 칸은 4 바이트 단위로 붙어 있습니다. 차례:
//   MeshFileHeader
//   MeshFileAttribute × attributeCount           정점 꼴(속성 표). GPU 판이 없으면 0 개일 수 있음.
//   MeshFileLod       × lodCount                  LOD 단계(0 이 원본). 1 이상.
//   MeshFilePart      × lodCount × partCount      단계마다 부분(단계 0 의 부분 0, 1, …, 단계 1 의 부분 0, …).
//   [GPU 판]   정점 vertexCount × vertexStride, 인덱스 indexCount × indexSize(+ 4 바이트 맞춤 0 채움)
//   [CPU 사본] 위치 vertexCount × float 3(꼴과 따로 빽빽하게), 인덱스 indexCount × uint32
// 파일 크기는 이 합과 같아야 합니다.
//
// 좌표는 엔진 규약(왼손, Y 위, 앞면 시계 방향)입니다. 도구가 굽는 때 바꿉니다(glTF 는 Z 를 뒤집음, spec-07b Q5).
// 인덱스 버퍼 하나를 모든 단계·부분이 나눠 쓰고, 부분은 삼각형 목록입니다(count 는 3 의 배수). 정점 버퍼도 단계끼리 나눠 씁니다.

#include <cstdint>

namespace yr {

    /// 'YRMS'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t MESH_FILE_MAGIC = 0x534D5259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다.
    constexpr uint32_t MESH_FILE_VERSION = 1;

    /// 정점 속성의 의미(glTF 속성 이름). 값이 파일에 그대로 들어가므로 새 의미는 맨 뒤에 붙입니다.
    enum class VertexSemantic : uint32_t {
        POSITION,
        NORMAL,
        /// float 넷, w = 종법선 부호(glTF 와 같음).
        TANGENT,
        TEXCOORD0,
        TEXCOORD1,
        COLOR0,
        JOINTS0,
        WEIGHTS0,
    };
    constexpr uint32_t VERTEX_SEMANTIC_COUNT = 8;

    /// 경계: 축 정렬 상자와 구. 메시 지역 좌표.
    struct MeshBounds {
        float aabbMin[3];
        float aabbMax[3];
        float center[3];
        float radius;
    };

    /// MeshFileHeader::flags
    enum MeshFileFlags : uint32_t {
        /// GPU 판(정점·인덱스 버퍼)이 있음. 없으면 CPU 사본만인 메시(가리개 전용 등).
        MESH_FILE_GPU = 1u << 0,
        /// CPU 사본(위치·u32 인덱스)이 있음.
        MESH_FILE_CPU_COPY = 1u << 1,
    };

    struct MeshFileHeader {
        uint32_t magic;
        uint32_t version;
        /// MeshFileFlags 의 합. GPU·CPU 사본 중 하나는 있어야 합니다.
        uint32_t flags;
        uint32_t vertexCount;
        /// GPU 판의 정점 하나 바이트 수(GPU 판이 없으면 0).
        uint32_t vertexStride;
        uint32_t attributeCount;
        /// 정점 안 위치(MeshCreationOptions::positionOffset·positionFormat). 형식은 MeshPositionFormat 의 값이고 POSITION 속성과 맞아야 합니다.
        uint32_t positionOffset;
        uint32_t positionFormat;
        uint32_t indexCount;
        /// GPU 판의 인덱스 바이트 수 2·4(GPU 판이 없으면 4 로 둠, CPU 사본은 늘 4).
        uint32_t indexSize;
        uint32_t partCount;
        uint32_t lodCount;
        /// 부분이 가리키는 머티리얼 칸 수. 칸 → 머티리얼 경로의 짝은 모델 애셋(또는 도구의 목록 파일)이 듭니다.
        uint32_t materialSlotCount;
        uint32_t reserved;
        /// 메시 전체(단계 0) 경계.
        MeshBounds bounds;
    };

    struct MeshFileAttribute {
        /// VertexSemantic
        uint32_t semantic;
        /// VertexType(yr_gfx_resource.h)의 값.
        uint32_t type;
        /// 성분 수 1~4.
        uint32_t components;
        /// 0 또는 1. 정수 형식을 [0, 1]·[-1, 1] 실수로 읽음. F32 면 0.
        uint32_t normalized;
        /// 정점 시작에서의 바이트 위치.
        uint32_t offset;
    };

    struct MeshFileLod {
        /// 이 단계의 기하 오차(메시 지역 단위). 단계 0 은 0.
        float error;
        uint32_t reserved;
    };

    struct MeshFilePart {
        /// 인덱스 버퍼 안 범위 [first, first + count). count 는 3 의 배수.
        uint32_t first;
        uint32_t count;
        /// < materialSlotCount. 한 부분의 칸은 단계끼리 같습니다.
        uint32_t materialSlot;
        uint32_t reserved;
        MeshBounds bounds;
    };

    static_assert(sizeof(MeshBounds) == 40, "mesh file layout");
    static_assert(sizeof(MeshFileHeader) == 96, "mesh file layout");
    static_assert(sizeof(MeshFileAttribute) == 20, "mesh file layout");
    static_assert(sizeof(MeshFileLod) == 8, "mesh file layout");
    static_assert(sizeof(MeshFilePart) == 56, "mesh file layout");
}

#endif // YR_MESH_FORMAT_H_
