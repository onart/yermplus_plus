// 헤어 셰이더 공용(HairBatch, spec-33 H1): 뿌리 배치(yr_hair_groom.h 의 HairRoot)와 push.
#ifndef HAIR_DATA_GLSL_
#define HAIR_DATA_GLSL_
#extension GL_EXT_samplerless_texture_functions : require
#include "yr_shader.glsl"
#include "hair_limit.glsl"

const uint SEGMENTS = 24u;            // HairGuide::SEGMENTS
const uint POINTS = SEGMENTS + 1u;
const uint TIE_NODE = 8u;             // HairGroom::TIE_NODE

// 버퍼(셰이더 규칙: 세트마다 저장 버퍼는 정적·동적 하나씩). 한 묶음(HairBatch)의 머리들이 함께 쓰고, 머리마다의 처음 칸은 cells, 수는 counts 에 있습니다.
//   counts  다발 수, 가닥 수, 기준 가닥 수, 묶음 수
//   cells   원본의 처음, 시뮬 상태의 처음, 가닥 점의 처음
//   원본 uvec4   (스타일마다) 다발 뿌리(3 칸씩) | 가닥 뿌리(3 칸씩) | 기준 가닥의 정지 자세(float 비트, 기준 가닥마다 POINTS — 자리, 층)
//              | 묶음(2 칸씩 — 정지 자세의 자리, 축 xyz 와 굵기 w) | 머리 겉면의 표(HEAD_CELLS² 칸, 칸마다 네 귀의 값 — HairGroom::headRatio)
//              | 가닥마다 POINTS — 정지 자세에서 다발 한가운데로부터 벗어난 만큼. 첫 칸은 대신(그것은 뿌리 둘의 차이) 섞은 기준 가닥의 뿌리에서 제 뿌리까지
//              스타일들 뒤에 덮개(HairCover)의 마스크(픽셀마다 비트 하나, 위 줄부터)
//              기준 가닥의 뿌리 점의 w 는 층 대신 (묶음 번호 + 1) << 8 | 묶인 마디, 안 묶이면 0.
//   시뮬 vec4    (머리마다) 기준 가닥의 자리(기준 가닥마다 POINTS, w = 뿌리에서 여기까지 모자 안인가) | 그 속도(같은 꼴) | 묶음 자리 — hair_sim.comp 가 씀
//   점 vec4      (이번 프레임에 그릴 머리마다) 다발 한가운데(다발마다 POINTS — 길이 줄이기 전)
//              | 다발 상태(다발마다 POINTS — 굵기(반지름), 촘촘함, 합침 m, 합친 띠의 반폭)
//              | 묶음 자리(그리기용 사본) | 가닥 점(편 가닥마다 POINTS × 2 — 자리, 다발 한가운데에서 벗어난 만큼과 w = 뒤로 판정한 덮개의 비트들)
//              가닥을 step 개마다 하나만 펴면 편 것끼리 붙여 놓음: built = 가닥 번호 / step
uint clumpCell(uvec4 cells, uint clump) { return cells.x + clump * 3u; }
uint strandCell(uvec4 counts, uvec4 cells, uint strand) { return cells.x + (counts.x + strand) * 3u; }
uint guideCell(uvec4 counts, uvec4 cells, uint guide, uint k) { return cells.x + (counts.x + counts.y) * 3u + guide * POINTS + k; }
uint tieCell(uvec4 counts, uvec4 cells, uint tie) { return guideCell(counts, cells, counts.z, 0u) + tie * 2u; }

// 머리 겉면: 방향마다 타원체의 몇 배 거리인가. q = 자리 / 타원체 반지름(길이는 상관없음).
//   vec2 f; uint cell = headAt(q, f);  float ratio = headMix(source[headCell(counts, cells) + cell], f);
const uint HEAD_CELLS = 32u;          // HairGroom::HEAD_CELLS
uint headCell(uvec4 counts, uvec4 cells) { return tieCell(counts, cells, counts.w); }
uint restApartCell(uvec4 counts, uvec4 cells, uint strand, uint k) { return headCell(counts, cells) + HEAD_CELLS * HEAD_CELLS + strand * POINTS + k; }
uint headAt(vec3 q, out vec2 f) {
    q /= max(abs(q.x) + abs(q.y) + abs(q.z), 1e-6);
    vec2 o = q.y < 0.0 ? (1.0 - abs(q.zx)) * vec2(q.x < 0.0 ? -1.0 : 1.0, q.z < 0.0 ? -1.0 : 1.0) : q.xz;
    o = (o * 0.5 + 0.5) * float(HEAD_CELLS);
    vec2 cell = clamp(floor(o), vec2(0.0), vec2(float(HEAD_CELLS - 1u)));
    f = o - cell;
    return uint(cell.y) * HEAD_CELLS + uint(cell.x);
}
float headMix(uvec4 cell, vec2 f) {
    vec4 c = uintBitsToFloat(cell);
    vec2 row = mix(c.xz, c.yw, f.x);
    return mix(row.x, row.y, f.y);
}

uint simPointCell(uvec4 cells, uint guide, uint k) { return cells.y + guide * POINTS + k; }
uint simSpeedCell(uvec4 counts, uvec4 cells, uint guide, uint k) { return cells.y + (counts.z + guide) * POINTS + k; }
uint simTieCell(uvec4 counts, uvec4 cells, uint tie) { return cells.y + counts.z * 2u * POINTS + tie; }

uint centerCell(uvec4 cells, uint clump, uint k) { return cells.z + clump * POINTS + k; }
uint stateCell(uvec4 counts, uvec4 cells, uint clump, uint k) { return cells.z + (counts.x + clump) * POINTS + k; }
uint pointCell(uvec4 counts, uvec4 cells, uint built, uint k) { return cells.z + (counts.x + built) * POINTS * 2u + counts.w + k * 2u; }
uint tiePointCell(uvec4 counts, uvec4 cells, uint tie) { return cells.z + counts.x * POINTS * 2u + tie; }

const uint MAX_STEPS = 8u;            // HairBatch 의 MAX_SIM_STEPS
struct HairStep {
    vec4 move0, move1, move2;   // 앞 단계의 머리 좌표 → 이번 머리 좌표(행)
    vec4 gravity;               // 머리 좌표의 중력 xyz, 단계 시간 w
    vec4 wind;                  // 머리 좌표의 바람 속도 xyz, 한 단계에 공기를 따라가는 비율 w
    vec4 time;                  // 바람의 때 x(주기 20π)
};
// 깊이 제한(HairCover): 머리 좌표의 점 p 를 마스크에 비춤. 정지 자세의 점이 마스크에 덮이면 그 그림의 뒤.
const uint MAX_COVERS = 4u;           // HairBatch::MAX_COVERS
struct HairCover {
    vec4 u, v;                  // 머리 좌표 → 마스크의 가로·세로 0 ~ 1(위가 0)
    uvec4 mask;                 // 원본에서 처음 칸, 가로, 세로
};
// 비출 비트의 자리: 칸, 성분, 비트. 마스크 밖이면 칸이 0xFFFFFFFF.
uvec3 coverAt(HairCover c, vec3 p) {
    vec2 at = vec2(dot(c.u, vec4(p, 1.0)), dot(c.v, vec4(p, 1.0)));
    if (at.x < 0.0 || at.y < 0.0 || at.x >= 1.0 || at.y >= 1.0) { return uvec3(0xFFFFFFFFu, 0u, 0u); }
    uint bit = min(uint(at.y * float(c.mask.z)), c.mask.z - 1u) * c.mask.y + min(uint(at.x * float(c.mask.y)), c.mask.y - 1u);
    return uvec3(c.mask.x + bit / 128u, bit / 32u % 4u, bit % 32u);
}

// 이번 프레임에 계산할 머리 하나(HairBatch 의 HeadData).
struct HairHead {
    uvec4 counts, cells;
    uvec4 run;                  // 단계 수, 먼저 할 일(1 = 정지 자세로 되돌림, 2 = 덮개의 뒤를 판정함), 가닥을 몇 개마다 하나만 쓰는가(가닥 합치기), 제한의 수와 꼴(LIMIT_*)
    vec4 radii;                 // 머리 타원체 반지름 xyz, 가닥이 들어가지 못하는 비율 w
    vec4 hold;                  // 정지 자세의 방향으로 당김(1/s²), 바람의 흔들림, 굽힘(1/s²), DFTL
    vec4 shape;                 // 모음, 모음 지수, 끝 벌어짐, 가닥 반폭
    vec4 merge;                 // 합침 세기, 촘촘함 문턱 아래·위, 합친 띠 굵기 배율
    vec4 vary;                  // 다발 길이 차, 가닥 길이 차
    HairLimit limitFrom[MAX_LIMITS];   // 이번 프레임의 처음(그때의 머리 좌표)과 끝
    HairLimit limitTo[MAX_LIMITS];
    HairCover covers[MAX_COVERS];      // 수는 cells.w
    vec4 reach[MAX_LIMITS];            // 제한을 이번 프레임 내내 감싸는 공(한가운데, 반지름²)
    HairStep steps[MAX_STEPS];
};

struct HairRoot {
    vec4 root;          // 자리 xyz, 난수 w
    uvec4 guides;       // xyz = 기준 가닥 번호(16 비트 둘씩), w = 무게 0·1
    uvec4 rest;         // xy = 무게 2 ~ 5, z = 가닥: 다발 번호 · 다발: 첫 가닥, w = 아래 24 비트 가닥: 두피 끝(8 비트) · 어디까지 자라는가(16 비트, 65535 = 끝까지) · 다발: 가닥 수, 위 8 비트 묶인 마디(0 = 안 묶임)
};
#endif
