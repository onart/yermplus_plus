// 헤어 셰이더 공용(HairStrandRenderer, spec-33 H1): 뿌리 배치(yr_hair_groom.h 의 HairRoot)와 push.
#ifndef HAIR_DATA_GLSL_
#define HAIR_DATA_GLSL_

const uint SEGMENTS = 40u;            // HairGuide::SEGMENTS
const uint POINTS = SEGMENTS + 1u;

// 버퍼 둘(셰이더 규칙: 세트마다 저장 버퍼 하나). 자리는 다발 수·가닥 수(counts.x·y)에서 정해집니다.
//   원본 uvec4   다발 뿌리(3 칸씩) | 가닥 뿌리(3 칸씩) | 기준 가닥의 정지 자세(float 비트, 기준 가닥마다 POINTS — 자리, 층)
//              | 묶음(2 칸씩 — 정지 자세의 자리, 축 xyz 와 굵기 w)
//              기준 가닥의 뿌리 점의 w 는 층 대신 (묶음 번호 + 1) << 8 | 묶인 마디, 안 묶이면 0.
//   결과 vec4    다발 한가운데(다발마다 POINTS — 길이 줄이기 전)
//              | 다발 상태(다발마다 POINTS — 굵기(반지름), 촘촘함, 합침 m, 합친 띠의 반폭)
//              | 가닥 점(가닥마다 POINTS × 2 — 자리, 다발 한가운데에서 벗어난 만큼)
//              | 시뮬한 기준 가닥의 자리(기준 가닥마다 POINTS) | 그 속도(같은 꼴) | 묶음 자리 — hair_sim.comp·hair_tie.comp 가 씀. 앞의 셋은 이 자리를 섞음
uint clumpCell(uint clump) { return clump * 3u; }
uint strandCell(uvec4 counts, uint strand) { return (counts.x + strand) * 3u; }
uint guideCell(uvec4 counts, uint guide, uint k) { return (counts.x + counts.y) * 3u + guide * POINTS + k; }
uint centerCell(uint clump, uint k) { return clump * POINTS + k; }
uint stateCell(uvec4 counts, uint clump, uint k) { return (counts.x + clump) * POINTS + k; }
uint pointCell(uvec4 counts, uint strand, uint k) { return (counts.x + strand) * POINTS * 2u + k * 2u; }

uint simPointCell(uvec4 counts, uint guide, uint k) { return ((counts.x + counts.y) * 2u + guide) * POINTS + k; }
uint simSpeedCell(uvec4 counts, uint guides, uint guide, uint k) { return ((counts.x + counts.y) * 2u + guides + guide) * POINTS + k; }

uint tieCell(uvec4 counts, uint guides, uint tie) { return guideCell(counts, guides, 0u) + tie * 2u; }
uint simTieCell(uvec4 counts, uint guides, uint tie) { return ((counts.x + counts.y) * 2u + guides * 2u) * POINTS + tie; }

struct HairRoot {
    vec4 root;          // 자리 xyz, 난수 w
    uvec4 guides;       // xyz = 기준 가닥 번호(16 비트 둘씩), w = 무게 0·1
    uvec4 rest;         // xy = 무게 2 ~ 5, z = 가닥: 다발 번호 · 다발: 첫 가닥, w = 아래 24 비트 다발: 가닥 수, 위 8 비트 묶인 마디(0 = 안 묶임)
};
#endif
