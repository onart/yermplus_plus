// 그리기로 도는 시뮬의 한 단계(hair_sim.glsl 의 moveGuide). 조각 하나 = 기준 가닥의 마디 하나.
// 뒤 마디는 앞 마디의 새 자리에 매달리므로, 조각마다 뿌리에서 제 마디까지(앞 마디의 속도를 되돌려받는 몫 때문에 하나 더) 다시 돕니다.
//   HAIR_TAIL 0  뿌리에서 묶인 마디까지(안 묶이면 끝까지). 정지 자세로 되돌리는 일도 여기서
//   HAIR_TAIL 1  묶음에 모으고 그 뒤를 끝까지. 묶인 머리가 있을 때만
#define HAIR_LIMITS 0
#include "hair_draw.glsl"
#include "hair_sim_node.glsl"
#if HAIR_TAIL
layout(set = 2, binding = 0) uniform utexture2D tieTexture;
#endif

layout(push_constant) uniform Push {
    uvec4 run;                        // 남은 단계 수(이번 것 포함), 이번 프레임의 첫 패스인가, 머리마다의 기준 가닥 칸 수
} pc;
layout(location = 0) out uvec4 outPlace;
layout(location = 1) out uvec4 outSpeed;

uint slot;
bool resets;

vec3 tieCenter(uint tie) {
#if HAIR_TAIL
    vec4 c = uintBitsToFloat(texelFetch(tieTexture, ivec2(tie, headIndex), 0));
    if (c.w > 0.0) { return c.xyz; }
#endif
    return uintBitsToFloat(sourceAt(tieCell(counts, cells, tie)).xyz);
}

vec4 placeAt(uint k) {
    if (resets) { return vec4(uintBitsToFloat(sourceAt(chainRest + k).xyz), 1.0); }
    return uintBitsToFloat(texelFetch(placeTexture, stateTexel(slot, k), 0));
}
vec4 speedAt(uint k) { return resets ? vec4(0.0) : uintBitsToFloat(texelFetch(speedTexture, stateTexel(slot, k), 0)); }

void main() {
    uvec2 at = uvec2(gl_FragCoord.xy);
    uint k = at.x % POINTS;
    slot = at.y * STATE_GUIDES + at.x / POINTS;
    headIndex = slot / pc.run.z;
    outPlace = outSpeed = uvec4(0u);
    if (headIndex >= uint(textureSize(headTexture, 0).y)) { return; }
    uint guide = slot % pc.run.z;
    counts = headBits(headIndex, HEAD_COUNTS);
    if (guide >= counts.z) { return; }
    cells = headBits(headIndex, HEAD_CELLS_AT);
    uvec4 run = headBits(headIndex, HEAD_RUN);
    resets = pc.run.y != 0u && (run.y & 1u) != 0u;
    uint rest = guideCell(counts, cells, guide, 0u);
    chainRest = rest;
    vec4 place = placeAt(k), speed = speedAt(k);
    uint link = sourceAt(rest).w;
    readLink(link);
    // 단계가 적은 머리는 마지막 단계들에 맞춰 돎. 돌지 않는 조각은 읽은 것을 그대로 넘김(두 벌을 번갈아 쓰므로).
    bool runs = pc.run.x > 0u && pc.run.x <= run.x;
#if HAIR_TAIL
    uint first = tied + 1u, last = SEGMENTS;
    runs = runs && tied > 0u;
#else
    uint first = 1u, last = tied > 0u ? tied : SEGMENTS;
    runs = runs && k > 0u && k <= last;
#endif
    if (runs) {
        radii = uintBitsToFloat(headBits(headIndex, HEAD_RADII));
        hold = uintBitsToFloat(headBits(headIndex, HEAD_HOLD));
        covered = false;
        still = 0u;
        uint s = HEAD_STEPS + (run.x - pc.run.x) * 6u;
        now.move0 = uintBitsToFloat(headBits(headIndex, s));
        now.move1 = uintBitsToFloat(headBits(headIndex, s + 1u));
        now.move2 = uintBitsToFloat(headBits(headIndex, s + 2u));
        now.gravity = uintBitsToFloat(headBits(headIndex, s + 3u));
        now.wind = uintBitsToFloat(headBits(headIndex, s + 4u));
        now.time = uintBitsToFloat(headBits(headIndex, s + 5u));
        vec3 p1 = vec3(0.0), p2 = vec3(0.0);
#if HAIR_TAIL
        for (uint j = 0u; j <= tied; ++j) { knot[j] = placeAt(j).xyz; }
        gather(rest, link, 0u);
        p1 = knot[tied];
        p2 = knot[tied - 1u];
        if (k <= tied) {
            speed.xyz += (knot[k] - place.xyz) / now.gravity.w;
            place.xyz = knot[k];
        }
#endif
        if (k + 1u >= first) {
            beginChain(rest, first, p1, p2, HAIR_TAIL != 0, false);
            uint end = min(k + 1u, last);
            for (uint j = first; j <= end; ++j) {
                moveNode(j, placeAt(j).xyz, speedAt(j).xyz);
                if (j == k) {
                    place = nodePlace;
                    speed = vec4(nodeSpeed, 0.0);
                }
                else if (j > k) { speed.xyz -= nodeKick; }
            }
        }
    }
    outPlace = floatBitsToUint(place);
    outSpeed = floatBitsToUint(speed);
}
