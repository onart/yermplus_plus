// 광선 기법의 맞은 점이 삼각형 기하를 읽는 길(yr_scene.h 머리말 "광선"의 기하 접근, SceneGeometryAccess, spec-09b RT3b).
// 지금은 기하 풀(POOL) 하나입니다: SceneAccelBuilder 가 BLAS 메시의 버퍼 한 벌(MeshByteLayout 배치)을 저장 버퍼 하나(geometryPool, uint
// 단어)에 GPU 로 복사해 두고, 인스턴스 저장 버퍼의 칸 번호마다 표 칸(geometryTable, YrSceneGeometry)을 둡니다. 바인드리스가 들어오면
// 메시 버퍼를 그대로 읽는 판을 여기에 더하고 yrSceneTriangle 의 몸만 갈아 끼웁니다(부르는 셰이더는 그대로).
// 넣기 전에 단어 읽기 매크로 YR_SCENE_GEOMETRY_POOL_WORD(i)·YR_SCENE_GEOMETRY_TABLE_WORD(i)(풀·표의 i 번 uint)를 정합니다 — 세트마다
// 저장 버퍼 변수가 하나(배열)라 부르는 셰이더가 자기 버퍼 배열의 원소로 잇습니다.
// 위치·인덱스는 4 바이트 단어로 읽으므로 정점 간격·위치 오프셋은 4 의 배수여야 합니다(빌더가 아니면 그 칸을 무효로 둠).
#ifndef YR_SCENE_GEOMETRY_GLSL_
#define YR_SCENE_GEOMETRY_GLSL_

#define YR_MESH_POSITION_FLOAT3 0u
#define YR_MESH_POSITION_FLOAT2 1u
#define YR_MESH_POSITION_SNORM16X4 2u
#define YR_MESH_POSITION_SNORM16X2 3u

// 인스턴스 저장 버퍼 칸(yr_scene.h SceneInstanceRecord, 144B).
struct YrSceneInstance {
    vec4 world[3];      // 지역 → 월드 3×4, 행 우선
    vec4 prevWorld[3];
    uvec4 ids;          // 움직임 구분, 구획 안 번호, 기하 종류, 0
    vec4 albedo;        // 대표 알베도(선형, w = 1)
    vec4 emissive;      // 대표 방출(선형, w = 0)
};

// 표 칸 하나(32B, 인스턴스 칸 번호 자리). 바이트 위치는 풀 안입니다.
struct YrSceneGeometry {
    uint vertexByte;    // 그 메시 정점 0 의 자리
    uint stride;        // 정점 간격
    uint positionOffset;
    uint positionFormat; // YR_MESH_POSITION_*
    uint indexByte;     // 인덱스 0 의 자리(인덱스 없으면 무시)
    uint indexSize;     // 2·4, 인덱스 없으면 0
    uint first;         // 그 항목의 첫 인덱스(인덱스 없으면 첫 정점) — BLAS 의 삼각형 p 는 first + 3p + (0, 1, 2)
    uint valid;         // 1 이면 읽을 수 있음
};

uint yrGeometryWord(uint byteOffset) {
    return YR_SCENE_GEOMETRY_POOL_WORD(byteOffset >> 2u);
}

YrSceneGeometry yrGeometryEntry(uint record) {
    uint o = record * 8u;
    YrSceneGeometry g;
    g.vertexByte = YR_SCENE_GEOMETRY_TABLE_WORD(o);
    g.stride = YR_SCENE_GEOMETRY_TABLE_WORD(o + 1u);
    g.positionOffset = YR_SCENE_GEOMETRY_TABLE_WORD(o + 2u);
    g.positionFormat = YR_SCENE_GEOMETRY_TABLE_WORD(o + 3u);
    g.indexByte = YR_SCENE_GEOMETRY_TABLE_WORD(o + 4u);
    g.indexSize = YR_SCENE_GEOMETRY_TABLE_WORD(o + 5u);
    g.first = YR_SCENE_GEOMETRY_TABLE_WORD(o + 6u);
    g.valid = YR_SCENE_GEOMETRY_TABLE_WORD(o + 7u);
    return g;
}

uint yrGeometryIndex(YrSceneGeometry g, uint k) {
    if (g.indexSize == 0u) { return g.first + k; }
    uint b = g.indexByte + (g.first + k) * g.indexSize;
    uint w = yrGeometryWord(b & ~3u);
    if (g.indexSize == 2u) { return (b & 2u) != 0u ? (w >> 16u) : (w & 0xFFFFu); }
    return w;
}

vec3 yrGeometryPosition(YrSceneGeometry g, uint v) {
    uint b = g.vertexByte + v * g.stride + g.positionOffset;
    if (g.positionFormat == YR_MESH_POSITION_FLOAT3) {
        return uintBitsToFloat(uvec3(yrGeometryWord(b), yrGeometryWord(b + 4u), yrGeometryWord(b + 8u)));
    }
    if (g.positionFormat == YR_MESH_POSITION_FLOAT2) {
        return vec3(uintBitsToFloat(uvec2(yrGeometryWord(b), yrGeometryWord(b + 4u))), 0.0);
    }
    if (g.positionFormat == YR_MESH_POSITION_SNORM16X4) {
        return vec3(unpackSnorm2x16(yrGeometryWord(b)), unpackSnorm2x16(yrGeometryWord(b + 4u)).x);
    }
    return vec3(unpackSnorm2x16(yrGeometryWord(b)), 0.0);
}

// 인스턴스 칸 record 의 BLAS 삼각형 primitive 의 지역 위치 셋. 읽을 수 없으면 false.
bool yrSceneTriangle(uint record, uint primitive, out vec3 a, out vec3 b, out vec3 c) {
    YrSceneGeometry g = yrGeometryEntry(record);
    a = b = c = vec3(0.0);
    if (g.valid == 0u) { return false; }
    a = yrGeometryPosition(g, yrGeometryIndex(g, primitive * 3u));
    b = yrGeometryPosition(g, yrGeometryIndex(g, primitive * 3u + 1u));
    c = yrGeometryPosition(g, yrGeometryIndex(g, primitive * 3u + 2u));
    return true;
}

// 인스턴스 칸의 지역 → 월드.
vec3 yrSceneToWorld(YrSceneInstance inst, vec3 p) {
    vec4 h = vec4(p, 1.0);
    return vec3(dot(inst.world[0], h), dot(inst.world[1], h), dot(inst.world[2], h));
}

#endif
