// 그리기로 도는 헤어 시뮬(HairDrawSim, spec-33) 공용: 컴퓨트·저장 버퍼가 없는 백엔드의 길. 버퍼 대신 RGBA32_UINT 텍스처(float 은 비트 그대로)입니다.
//   원본    hair_data.glsl 의 원본을 가로 SOURCE_WIDTH 로 접은 것
//   머리 값 머리마다 한 줄, HairHead 그대로(칸 번호는 아래 HEAD_*)
//   상태    자리(w = 모자 안인가)와 속도(뿌리의 w = 굳은 마디 수) 두 장. 한 줄에 기준 가닥 STATE_GUIDES 개, 가닥마다 POINTS 칸
//   펴기    다발 한가운데 · 다발 상태 · 가닥 점과 벗어난 만큼(hair_texels.glsl). 머리 값의 cells.z = 머리의 첫 줄, vary.z = 이 줄 번호째로 펼 머리
//   묶음    가로 묶음, 세로 머리: 자리와 이어진 가닥 수
#ifndef HAIR_DRAW_GLSL_
#define HAIR_DRAW_GLSL_
#include "hair_data.glsl"
#include "hair_texels.glsl"

const uint HEAD_COUNTS = 0u, HEAD_CELLS_AT = 1u, HEAD_RUN = 2u, HEAD_RADII = 3u, HEAD_HOLD = 4u, HEAD_SHAPE = 5u, HEAD_MERGE = 6u, HEAD_VARY = 7u,
           HEAD_LIMITS_FROM = 8u, HEAD_LIMITS_TO = 32u, HEAD_COVERS = 56u, HEAD_REACH = 68u, HEAD_STEPS = 74u;

layout(set = 0, binding = 0) uniform utexture2D sourceTexture;
layout(set = 0, binding = 1) uniform utexture2D headTexture;
layout(set = 1, binding = 0) uniform utexture2D placeTexture;
layout(set = 1, binding = 1) uniform utexture2D speedTexture;

uvec4 sourceAt(uint cell) { return texelFetch(sourceTexture, sourceTexel(cell), 0); }
uvec4 headBits(uint head, uint cell) { return texelFetch(headTexture, ivec2(cell, head), 0); }
// at = HEAD_LIMITS_FROM 이나 HEAD_LIMITS_TO.
HairLimit headLimit(uint head, uint at, uint i) {
    at += i * 4u;
    return HairLimit(uintBitsToFloat(headBits(head, at)), uintBitsToFloat(headBits(head, at + 1u)), uintBitsToFloat(headBits(head, at + 2u)), uintBitsToFloat(headBits(head, at + 3u)));
}
HairCover headCover(uint head, uint i) {
    uint at = HEAD_COVERS + i * 3u;
    return HairCover(uintBitsToFloat(headBits(head, at)), uintBitsToFloat(headBits(head, at + 1u)), headBits(head, at + 2u));
}
#endif
