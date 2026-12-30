// 헤어 0/3(spec-33 H2): 기준 가닥 시뮬. 디스패치 한 번이 한 프레임의 단계 전부 — 모든 머리를 함께, 작업 묶음 하나 = 머리 하나, 호출 하나 = 기준 가닥 하나(128 이 넘으면 몇 개씩).
//   기준 가닥은 저마다 제 자리만 읽고 써서 버퍼 배리어가 없습니다. 만나는 것은 묶음뿐이고 그 합은 공유 메모리로 모읍니다.
//   한 단계는 뿌리에서 끝까지(FTL — 앞 점이 이끌고 길이는 늘 정확).
//   좌표는 머리 지역입니다. 단계마다 머리가 움직인 만큼을 거꾸로 곱해(move) 세계에 멈춰 있던 점을 새 머리 좌표로 옮기므로 관성이 생기고,
//   뿌리는 늘 두피에 정확히 붙습니다. 속도는 세계에 대한 속도를 머리 축으로 적은 것.
//   점마다: 적분(중력·공기 끌림과 바람) → 머리에서 본 정지 자세의 마디 방향으로 당김(뿌리 쪽) → 굽힘(앞 마디의 틀에서 본 정지 자세의 방향) → 머리·층 밖으로 밀고 길이 맞춤.
//   DFTL: 뒤 점을 맞추느라 옮긴 만큼을 앞 점의 속도에서 돌려받아, 앞 점이 끌려오지 않아 생기는 꾸물거림을 줄임.
// 묶인 가닥은 한 단계를 둘로 나눔: 뿌리 ~ 묶인 마디를 묶이지 않은 듯 움직이고, 그 마디들의 가운데가 이번 단계의 묶음 자리(묶음은 제 자리를 따로
// 갖지 않음), 마디를 그리로 모은 뒤 나머지 끝까지를 이어서 움직입니다. 가닥은 묶음 앞뒤로 한 줄이고 마디의 길이는 어디서나 지켜집니다(닿지 않으면
// 길이가 이김).
// 움직임 제한(HairLimit): 미는 것은 머리와 함께 점을 밖으로 밉니다. 가두는 것(모자)은 뿌리에서 이어서 그 안에 있는 마디만 가두고 정지 자세의 방향에 붙잡아
// 모자와 함께 움직이게 합니다(자리의 w = 1, 챙 밑으로 나온 뒤 세 마디에 걸쳐 0 으로). 당겨 묶은 구간은
// 챙 밑에서 나 올라가도 모자 안입니다(묶고 나서 쓴 것). 한번 챙 밑으로 나온 뒤의 마디에게 모자는 밖에서 부딪치는 것이라, 날려 올라가도 안으로 빨려 들지 않습니다.
// 모자 안은 머리 좌표에서 늘 같으므로 모자를 쓰거나 바꾼 프레임에만 계산하고(뿌리에서 이어 몇 마디인지를 뿌리 속도의 w 에 적음), 그 뒤로는
// (LIMIT_SETTLED) 그 다음 마디부터 움직입니다. 묶음이 모자 안이면 뿌리 ~ 묶음은 챙 밑에 드러난 마디까지 통째로 굳습니다(팽팽하게 당겨진 것).
// 깊이 제한(HairCover): 정지 자세가 마스크에 덮인 마디는 모두 굳힙니다 — 뿌리에서 마지막 뒤 마디까지 통째로(그 사이에 낀 앞 마디는 양 끝이 잡혀 있음). 덮개를
// 바꾸거나 되돌린 프레임에만 판정해 그 수를 뿌리 속도의 w 에 적고, 그 뒤로는 모자 안(LIMIT_SETTLED)처럼 다음 마디부터 움직입니다.
// 머리카락끼리의 충돌은 없습니다(겹침의 앞뒤는 그릴 때 뿌리 고도로 정함).
// 셰이더는 셋: HAIR_LIMITS 0 = 제한 없음, 1 = 모자뿐, 2 = 미는 제한도. 폰(Adreno)은 마디마다의 되풀이 안에 제한을 도는 고리가 있기만 해도 시뮬이
// 두 배로 느려집니다(붙잡기와 모자만으로는 거의 그대로).
#include "hair_data.glsl"

layout(local_size_x = 128) in;

readonly YR_DYNAMIC_SSBO(0, 0, Source) { uvec4 source[]; };
layout(set = 1, binding = 0, std430) readonly buffer Heads { HairHead heads[]; };
layout(set = 2, binding = 0, std430) buffer Sim { vec4 state[]; };

const uint MAX_TIES = 8u;             // HairGroom::MAX_TIES
// 묶음마다 이어진 마디 자리의 합(고정 소수 — 더하는 차례와 상관없이 같은 값)과 수.
const float FIXED = 1048576.0;
shared int tieSum[MAX_TIES * 4u];
#if HAIR_LIMITS == 2
shared vec4 limits[MAX_LIMITS * 4u];   // 이 단계의 제한(되풀이 안에서 버퍼를 읽고 섞지 않게)
#endif
#include "hair_sim_node.glsl"
#if HAIR_LIMITS == 2
vec3 pushAll(vec3 p) {
    for (uint i = 1u; i < (limitBits & LIMIT_COUNT); ++i) { p = pushOut(HairLimit(limits[i * 4u], limits[i * 4u + 1u], limits[i * 4u + 2u], limits[i * 4u + 3u]), p); }
    return p;
}
#endif

uvec4 sourceAt(uint cell) { return source[cell]; }

vec3 tieCenter(uint tie) {
    int members = tieSum[tie * 4u + 3u];
    if (members == 0) { return uintBitsToFloat(source[tieCell(counts, cells, tie)].xyz); }
    return vec3(tieSum[tie * 4u], tieSum[tie * 4u + 1u], tieSum[tie * 4u + 2u]) / (FIXED * float(members));
}

HairLimit limitAt(uint i) {
    return HairLimit(mix(heads[headIndex].limitFrom[i].row0, heads[headIndex].limitTo[i].row0, limitTime), mix(heads[headIndex].limitFrom[i].row1, heads[headIndex].limitTo[i].row1, limitTime),
                     mix(heads[headIndex].limitFrom[i].row2, heads[headIndex].limitTo[i].row2, limitTime), mix(heads[headIndex].limitFrom[i].center, heads[headIndex].limitTo[i].center, limitTime));
}

// 뿌리에서 이어서 모자나 덮개에 붙잡힌 마디의 수.
uint stillOf(uint speed) { return covered || (limitBits & LIMIT_KEEPS) != 0u ? uint(state[speed].w) : 0u; }

void toRest(uint guide) {
    uint rest = guideCell(counts, cells, guide, 0u), at = simPointCell(cells, guide, 0u), speed = simSpeedCell(counts, cells, guide, 0u);
    for (uint k = 0u; k <= SEGMENTS; ++k) {
        state[at + k] = vec4(uintBitsToFloat(source[rest + k].xyz), 1.0);
        state[speed + k] = vec4(0.0);
    }
}

// 덮개의 뒤를 판정해 그 마디까지 정지 자세로 굳힘.
void judge(uint guide) {
    uint rest = guideCell(counts, cells, guide, 0u), at = simPointCell(cells, guide, 0u), speed = simSpeedCell(counts, cells, guide, 0u), still = 0u;
    for (uint k = 1u; k <= SEGMENTS; ++k) {
        for (uint i = 0u; i < cells.w; ++i) {
            uvec3 bit = coverAt(heads[headIndex].covers[i], uintBitsToFloat(source[rest + k].xyz));
            if (bit.x != 0xFFFFFFFFu && (source[bit.x][bit.y] >> bit.z & 1u) != 0u) { still = k; }
        }
    }
    for (uint k = 1u; k <= still; ++k) {
        state[at + k] = vec4(uintBitsToFloat(source[rest + k].xyz), 1.0);
        state[speed + k] = vec4(0.0);
    }
    state[speed] = vec4(0.0, 0.0, 0.0, float(still));
}

// 묶인 마디를 묶음의 합에 더함. 묶음 안에서 제 몫의 자리(정지 자세에서 묶음 가운데로부터 벗어난 만큼)는 뺌.
void addToTie(uint guide) {
    uint rest = guideCell(counts, cells, guide, 0u), link = source[rest].w, k = link & 0xFFu;
    if (k == 0u) { return; }
    uint tie = (link >> 8u) - 1u;
    vec3 center = uintBitsToFloat(source[tieCell(counts, cells, tie)].xyz);
    ivec3 p = ivec3(round((state[simPointCell(cells, guide, k)].xyz - (uintBitsToFloat(source[rest + k].xyz) - center)) * FIXED));
    atomicAdd(tieSum[tie * 4u], p.x);
    atomicAdd(tieSum[tie * 4u + 1u], p.y);
    atomicAdd(tieSum[tie * 4u + 2u], p.z);
    atomicAdd(tieSum[tie * 4u + 3u], 1);
}

// 묶인 마디를 모으고 옮겨진 만큼 속도에 더함.
void gatherGuide(uint rest, uint at, uint speed, uint link, float dt) {
    // 모자에 붙잡혀 굳은 마디는 그대로 두고 그 뒤만.
    uint fast = stillOf(speed), base = covered || (limitBits & LIMIT_SETTLED) != 0u ? min(fast, tied - 1u) : 0u;
    for (uint k = 0u; k <= tied; ++k) { knot[k] = state[at + k].xyz; }
    gather(rest, link, base);
    for (uint k = base + 1u; k <= tied; ++k) {
        if (k > fast) { state[speed + k].xyz += (knot[k] - state[at + k].xyz) / dt; }
        state[at + k].xyz = knot[k];
    }
}

// 한 단계. tail 이 false 면 뿌리에서 묶인 마디까지(안 묶이면 끝까지), true 면 묶음에 모으고 그 뒤를 끝까지.
void moveGuide(uint guide, bool tail) {
    uint rest = guideCell(counts, cells, guide, 0u), at = simPointCell(cells, guide, 0u), speed = simSpeedCell(counts, cells, guide, 0u);
    uint link = source[rest].w, first = 1u, last = SEGMENTS;
    readLink(link);
    bool settled = covered || (limitBits & LIMIT_SETTLED) != 0u;
    still = tail || settled ? stillOf(speed) : 0u;
    if (!tail) {
        state[speed] = vec4(0.0, 0.0, 0.0, float(still));
        if (tied > 0u) { last = tied; }
    }
    else {
        if (tied == 0u) { return; }
        if (!settled || still < tied) { gatherGuide(rest, at, speed, link, now.gravity.w); }
        first = tied + 1u;
    }
    if (settled && still >= first) { first = still + 1u; }
    if (first > last) { return; }
    beginChain(rest, first, state[at + first - 1u].xyz, state[at + max(first, 2u) - 2u].xyz, tail, settled);
    for (uint k = first; k <= last; ++k) {
        moveNode(k, state[at + k].xyz, state[speed + k].xyz);
        state[at + k] = nodePlace;
        state[speed + k] = vec4(nodeSpeed, 0.0);
        if (k > 1u) { state[speed + k - 1u].xyz -= nodeKick; }
    }
#if HAIR_LIMITS
    if (!settled) { state[speed].w = float(still); }
#endif
}

void main() {
    uint own = gl_LocalInvocationIndex, size = gl_WorkGroupSize.x, head = gl_WorkGroupID.x;
    counts = heads[head].counts;
    cells = heads[head].cells;
    radii = heads[head].radii;
    hold = heads[head].hold;
    uvec4 run = heads[head].run;
    headIndex = head;
#if HAIR_LIMITS
    limitBits = run.w;
#endif
    covered = cells.w > 0u;
    if ((run.y & 1u) != 0u) { for (uint g = own; g < counts.z; g += size) { toRest(g); } }
    if ((run.y & 2u) != 0u) { for (uint g = own; g < counts.z; g += size) { judge(g); } }
    // 되풀이 수가 상수인 것은 barrier 가 있는 반복은 모든 호출이 똑같이 돌아야 하기 때문(버퍼에서 읽은 수로는 컴파일러가 확인하지 못함).
    for (uint i = 0u; i < MAX_STEPS; ++i) {
        bool runs = i < run.x;
        if (runs) { now = heads[head].steps[i]; limitTime = float(i + 1u) / float(run.x); }
#if HAIR_LIMITS
        if (runs) { hat = limitAt(0u); }
#endif
#if HAIR_LIMITS == 2
        if (runs && own < MAX_LIMITS) {
            HairLimit l = limitAt(own);
            limits[own * 4u] = l.row0;
            limits[own * 4u + 1u] = l.row1;
            limits[own * 4u + 2u] = l.row2;
            limits[own * 4u + 3u] = l.center;
        }
#endif
        if (runs && own < MAX_TIES * 4u) { tieSum[own] = 0; }
        barrier();
        if (runs) { for (uint g = own; g < counts.z; g += size) { moveGuide(g, false); addToTie(g); } }
        barrier();
        if (runs) { for (uint g = own; g < counts.z; g += size) { moveGuide(g, true); } }
        barrier();
    }
    // 머리끈이 읽을 자리.
    if (own < counts.w) {
        vec3 center = run.x > 0u ? tieCenter(own) : uintBitsToFloat(source[tieCell(counts, cells, own)].xyz);
        state[simTieCell(counts, cells, own)] = vec4(center, 0.0);
    }
}
