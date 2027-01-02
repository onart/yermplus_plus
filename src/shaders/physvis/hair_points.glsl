// 그리기의 정점 셰이더가 원본과 펴진 점을 읽는 자리(세트 0): HAIR_TEXTURES 0 = 컴퓨트가 쓴 저장 버퍼, 1 = 그리기로 편 텍스처(HairDrawSim).
// HAIR_SOURCE_ONLY 면 원본만(머리 바탕). 머리는 view(loadView 뒤).
#ifndef HAIR_SOURCE_ONLY
#define HAIR_SOURCE_ONLY 0
#endif
#if HAIR_TEXTURES
#include "hair_texels.glsl"
layout(set = 0, binding = 0) uniform utexture2D sourceTexture;
uvec4 sourceAt(uint cell) { return texelFetch(sourceTexture, sourceTexel(cell), 0); }
#if !HAIR_SOURCE_ONLY
layout(set = 0, binding = 1) uniform utexture2D pointTexture;
layout(set = 0, binding = 2) uniform utexture2D offsetTexture;
layout(set = 0, binding = 3) uniform utexture2D clumpTexture;
layout(set = 0, binding = 4) uniform utexture2D tieTexture;
vec4 pointAt(uint strand, uint k) { return uintBitsToFloat(texelFetch(pointTexture, strandTexel(view.cells.z, strand / view.flags.w, k), 0)); }
vec4 offsetAt(uint strand, uint k) { return uintBitsToFloat(texelFetch(offsetTexture, strandTexel(view.cells.z, strand / view.flags.w, k), 0)); }
vec4 clumpAt(uint clump, uint k) { return uintBitsToFloat(texelFetch(clumpTexture, clumpTexel(view.cells.z, clump, k), 0)); }
vec3 tieAt(uint tie) { return uintBitsToFloat(texelFetch(tieTexture, ivec2(tie, view.cells.y), 0).xyz); }
#endif
#elif HAIR_SOURCE_ONLY
readonly YR_DYNAMIC_SSBO(0, 0, Source) { uvec4 source[]; };
uvec4 sourceAt(uint cell) { return source[cell]; }
#else
layout(set = 0, binding = 0, std430) readonly buffer Points { vec4 result[]; };
readonly YR_DYNAMIC_SSBO(0, 1, Source) { uvec4 source[]; };
uvec4 sourceAt(uint cell) { return source[cell]; }
vec4 pointAt(uint strand, uint k) { return result[pointCell(view.counts, view.cells, strand / view.flags.w, k)]; }
vec4 offsetAt(uint strand, uint k) { return result[pointCell(view.counts, view.cells, strand / view.flags.w, k) + 1u]; }
vec4 clumpAt(uint clump, uint k) { return result[stateCell(view.counts, view.cells, clump, k)]; }
vec3 tieAt(uint tie) { return result[tiePointCell(view.counts, view.cells, tie)].xyz; }
#endif
