// 그리기로 도는 시뮬의 한 단계(hair_sim.glsl 의 moveGuide). 조각 하나 = 기준 가닥의 마디 하나.
// 뒤 마디는 앞 마디의 새 자리에 매달리므로, 조각마다 뿌리에서 제 마디까지(앞 마디의 속도를 되돌려받는 몫 때문에 하나 더) 다시 돕니다.
// 되풀이가 마디 수의 제곱으로 늘지 않게 사슬을 몇 마디씩 끊어 패스를 나누고(run.w), 앞 패스가 낸 마디에서 이어 돕니다. 패스는 제가 셈할 칸만 덮습니다
// (hair_draw_strip.vert).
// 모자나 덮개에 굳은 마디의 수(뿌리 속도의 w)도 뿌리의 조각이 다시 돌며 셉니다. 다른 마디의 속도의 w = swell(끊은 자리에서 이어받음).
//   HAIR_TAIL 0    뿌리에서 묶인 마디까지(안 묶이면 run.w 까지). 정지 자세로 되돌리는 일도 여기서
//   HAIR_TAIL 1    묶음에 모으고, 묶인 마디가 run.w 보다 앞이면 거기까지. 묶인 머리가 있을 때만
//   HAIR_TAIL 2    앞 패스에 이어서
//   HAIR_LIMITS    hair_sim.glsl 과 같음(0 = 없음, 1 = 모자뿐, 2 = 미는 제한도)
//   HAIR_JUDGE 1   덮개의 뒤를 판정하는 일도(그 프레임의 첫 패스만 — 조각마다 마스크를 다 비추므로 따로)
#include "hair_draw.glsl"
#include "hair_sim_node.glsl"
#if HAIR_TAIL == 1
layout(set = 2, binding = 0) uniform utexture2D tieTexture;
#endif

layout(push_constant) uniform Push {
    uvec4 run;                        // 남은 단계 수(이번 것 포함), 이번 프레임의 첫 패스인가, 머리마다의 기준 가닥 칸 수, 이 패스의 첫 마디 | 마지막 마디 << 8 | 덮는 칸(hair_draw_strip.vert)
} pc;
layout(location = 0) out uvec4 outPlace;
layout(location = 1) out uvec4 outSpeed;

uint slot;
bool resets;
#if HAIR_JUDGE
bool judges;
uint behind;                          // 덮개의 뒤로 판정한 마지막 마디
#endif

vec3 tieCenter(uint tie) {
#if HAIR_TAIL == 1
    vec4 c = uintBitsToFloat(texelFetch(tieTexture, ivec2(tie, headIndex), 0));
    if (c.w > 0.0) { return c.xyz; }
#endif
    return uintBitsToFloat(sourceAt(tieCell(counts, cells, tie)).xyz);
}

vec4 placeAt(uint k) {
    bool rests = resets;
#if HAIR_JUDGE
    rests = rests || (judges && k > 0u && k <= behind);
#endif
    if (rests) { return vec4(uintBitsToFloat(sourceAt(chainRest + k).xyz), 1.0); }
    return uintBitsToFloat(texelFetch(placeTexture, stateTexel(slot, k), 0));
}
vec4 speedAt(uint k) {
#if HAIR_JUDGE
    if (judges && k <= behind) { return vec4(0.0, 0.0, 0.0, k == 0u ? float(behind) : 0.0); }
#endif
    return resets ? vec4(0.0) : uintBitsToFloat(texelFetch(speedTexture, stateTexel(slot, k), 0));
}

#if HAIR_LIMITS
HairLimit limitAt(uint i) {
    HairLimit a = headLimit(headIndex, HEAD_LIMITS_FROM, i), b = headLimit(headIndex, HEAD_LIMITS_TO, i);
    return HairLimit(mix(a.row0, b.row0, limitTime), mix(a.row1, b.row1, limitTime), mix(a.row2, b.row2, limitTime), mix(a.center, b.center, limitTime));
}
#endif

#if HAIR_LIMITS == 2
// 단계의 제한을 배열에 담아 두면 폰(Adreno)이 임시 배열을 메모리로 흘려 수십 배 느려지므로 쓸 때마다 읽음. 대개는 감싸는 공 밖이라 한 칸으로 끝남.
vec3 pushAll(vec3 p) {
    for (uint i = 1u; i < (limitBits & LIMIT_COUNT); ++i) {
        vec4 reach = uintBitsToFloat(headBits(headIndex, HEAD_REACH + i));
        vec3 d = p - reach.xyz;
        if (dot(d, d) < reach.w) { p = pushOut(limitAt(i), p); }
    }
    return p;
}
#endif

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
#if HAIR_JUDGE
    judges = pc.run.y != 0u && (run.y & 2u) != 0u;
    behind = 0u;
    if (judges) {
        for (uint i = 0u; i < cells.w; ++i) {
            HairCover c = headCover(headIndex, i);
            for (uint j = behind + 1u; j <= SEGMENTS; ++j) {
                uvec3 bit = coverAt(c, uintBitsToFloat(sourceAt(rest + j).xyz));
                if (bit.x != 0xFFFFFFFFu && (sourceAt(bit.x)[bit.y] >> bit.z & 1u) != 0u) { behind = j; }
            }
        }
    }
#endif
    vec4 place = placeAt(k), speed = speedAt(k);
    uint link = sourceAt(rest).w;
    readLink(link);
    // 단계가 적은 머리는 마지막 단계들에 맞춰 돎. 돌지 않는 조각은 읽은 것을 그대로 넘김(두 벌을 번갈아 쓰므로).
    bool runs = pc.run.x > 0u && pc.run.x <= run.x;
    uint first = pc.run.w & 0xFFu, last = pc.run.w >> 8u & 0xFFu;
#if HAIR_TAIL == 0
    if (tied > 0u) { last = tied; }
#elif HAIR_TAIL == 1
    runs = runs && tied > 0u;
    first = tied + 1u;
#endif
    runs = runs && k <= last;
    if (runs) {
        radii = uintBitsToFloat(headBits(headIndex, HEAD_RADII));
        hold = uintBitsToFloat(headBits(headIndex, HEAD_HOLD));
        covered = cells.w > 0u;
        uint s = HEAD_STEPS + (run.x - pc.run.x) * 6u;
        now.move0 = uintBitsToFloat(headBits(headIndex, s));
        now.move1 = uintBitsToFloat(headBits(headIndex, s + 1u));
        now.move2 = uintBitsToFloat(headBits(headIndex, s + 2u));
        now.gravity = uintBitsToFloat(headBits(headIndex, s + 3u));
        now.wind = uintBitsToFloat(headBits(headIndex, s + 4u));
        now.time = uintBitsToFloat(headBits(headIndex, s + 5u));
#if HAIR_LIMITS
        limitBits = run.w;
        limitTime = float(run.x - pc.run.x + 1u) / float(run.x);
        hat = limitAt(0u);
#endif
        // still = 뿌리에서 이어서 모자나 덮개에 굳은 마디의 수. settled = 이미 계산돼 있어 그 다음 마디부터 움직임.
        bool keeps = (limitBits & LIMIT_KEEPS) != 0u, settled = covered || (limitBits & LIMIT_SETTLED) != 0u;
        still = covered || (keeps && (settled || HAIR_TAIL != 0)) ? uint(speedAt(0u).w) : 0u;
        vec3 p1 = vec3(0.0), p2 = vec3(0.0);
#if HAIR_TAIL == 1
        for (uint j = 0u; j <= tied; ++j) { knot[j] = placeAt(j).xyz; }
        if (!settled || still < tied) {
            uint base = settled ? min(still, tied - 1u) : 0u;
            gather(rest, link, base);
            if (k > base && k <= tied) {
                if (k > still) { speed.xyz += (knot[k] - place.xyz) / now.gravity.w; }
                place.xyz = knot[k];
            }
        }
        p1 = knot[tied];
        p2 = knot[tied - 1u];
#elif HAIR_TAIL == 2
        vec4 before = placeAt(first - 1u);
        float swelled = speedAt(first - 1u).w;
        bool resumes = keeps && first != tied + 1u && !(settled && still + 1u >= first);   // 묶음 바로 뒤가 아니면 모자와의 사이도 앞 마디에서 이어받음
        p1 = before.xyz;
        p2 = placeAt(first - 2u).xyz;
#endif
        if (settled && still >= first) {
            first = still + 1u;
            p1 = placeAt(first - 1u).xyz;
            p2 = placeAt(first - 2u).xyz;
        }
        bool counting = k == 0u && keeps && !settled && HAIR_TAIL != 2;   // 뿌리의 조각은 굳은 마디를 세러 돎
        if (counting || (first <= last && k > 0u && k + 1u >= first)) {
            beginChain(rest, first, p1, p2, HAIR_TAIL != 0, settled);
#if HAIR_TAIL == 2
            if (resumes) {
                held = before.w > 0.99;
                inHat = before.w;
                swell = swelled;
            }
#endif
            uint end = !counting ? min(k + 1u, last) : HAIR_TAIL == 0 && tied > 0u ? tied : SEGMENTS;
            for (uint j = first; j <= end; ++j) {
                moveNode(j, placeAt(j).xyz, speedAt(j).xyz);
                if (counting && !held) { break; }
                if (j == k) {
                    place = nodePlace;
                    speed = vec4(nodeSpeed, swell);
                }
                else if (j > k) { speed.xyz -= nodeKick; }
            }
        }
        if (k == 0u) { speed = vec4(0.0, 0.0, 0.0, float(still)); }
    }
    outPlace = floatBitsToUint(place);
    outSpeed = floatBitsToUint(speed);
}
