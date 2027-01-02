// 텍스처로 도는 길(HairDrawSim, spec-33)의 배치: 저장 버퍼 대신 RGBA32_UINT 텍스처(float 은 비트 그대로)이고, 줄 하나에 여럿을 나란히 놓습니다.
#ifndef HAIR_TEXELS_GLSL_
#define HAIR_TEXELS_GLSL_
const uint SOURCE_WIDTH = 1024u;      // HairDrawSim::SOURCE_WIDTH
const uint STATE_GUIDES = 32u;        // HairDrawSim::STATE_GUIDES
const uint CLUMPS_ROW = 32u;          // HairDrawSim::CLUMPS_ROW
const uint STRANDS_ROW = 80u;         // HairDrawSim::STRANDS_ROW

ivec2 sourceTexel(uint cell) { return ivec2(cell % SOURCE_WIDTH, cell / SOURCE_WIDTH); }
ivec2 stateTexel(uint slot, uint k) { return ivec2(slot % STATE_GUIDES * POINTS + k, slot / STATE_GUIDES); }
// 머리마다의 첫 줄(rows): 아래 16 비트 = 가닥 점, 위 = 다발.
ivec2 strandTexel(uint rows, uint built, uint k) { return ivec2(built % STRANDS_ROW * POINTS + k, (rows & 0xFFFFu) + built / STRANDS_ROW); }   // built = 가닥 번호 / 몇 개마다 하나
ivec2 clumpTexel(uint rows, uint clump, uint k) { return ivec2(clump % CLUMPS_ROW * POINTS + k, (rows >> 16u) + clump / CLUMPS_ROW); }
#endif
