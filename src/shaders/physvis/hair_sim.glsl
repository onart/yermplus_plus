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
// 당겨 묶은 구간(뿌리 ~ 묶음)의 마찰(길이 단위/초²): 두피와 서로에게 눌린 머리라, 머리에 대해 미끄러지는 속도가 한 단계에 이만큼씩 줄고 그보다 느리면
// 멈춥니다. 양 끝이 잡힌 구간은 길이 맞추기와 묶음에 모으기가 서로를 밀어, 이것이 없으면 가만히 있는 머리에서도 떨림이 가라앉지 않습니다.
// 속도에 비례하는 감쇠로 하면 정지 자세로 당기지 않는(hold 0) 머리가 몇십 초에 걸쳐 흘러내립니다.
const float TIED_FRICTION = 60.0;
uvec4 counts, cells;
vec4 radii, hold;
HairStep now;
#if HAIR_LIMITS
uint limitBits;
#else
const uint limitBits = 0u;
#endif
uint headIndex;
bool covered;                         // 덮개가 있음(가두는 제한과는 함께 못 씀)
HairLimit hat;                        // 첫 제한, 이 단계의 자리(되풀이마다 다시 읽지 않게)
float limitTime;                      // 이 단계의 끝이 프레임의 어디인가 0 ~ 1

// 묶음마다 이어진 마디 자리의 합(고정 소수 — 더하는 차례와 상관없이 같은 값)과 수.
const float FIXED = 1048576.0;
shared int tieSum[MAX_TIES * 4u];
#if HAIR_LIMITS == 2
shared vec4 limits[MAX_LIMITS * 4u];   // 이 단계의 제한(되풀이 안에서 버퍼를 읽고 섞지 않게)
#endif

vec3 tieCenter(uint tie) {
    int members = tieSum[tie * 4u + 3u];
    if (members == 0) { return uintBitsToFloat(source[tieCell(counts, cells, tie)].xyz); }
    return vec3(tieSum[tie * 4u], tieSum[tie * 4u + 1u], tieSum[tie * 4u + 2u]) / (FIXED * float(members));
}

// p 쪽으로 머리 겉면이 타원체의 몇 배 거리인가.
float headRatio(vec3 p) {
    vec2 f;
    uint cell = headAt(p / radii.xyz, f);
    return headMix(source[headCell(counts, cells) + cell], f);
}

HairLimit limitAt(uint i) {
    return HairLimit(mix(heads[headIndex].limitFrom[i].row0, heads[headIndex].limitTo[i].row0, limitTime), mix(heads[headIndex].limitFrom[i].row1, heads[headIndex].limitTo[i].row1, limitTime),
                     mix(heads[headIndex].limitFrom[i].row2, heads[headIndex].limitTo[i].row2, limitTime), mix(heads[headIndex].limitFrom[i].center, heads[headIndex].limitTo[i].center, limitTime));
}

// 첫 제한(모자)과의 사이: 안에 든 마디, 갓 챙 밑으로 나온 마디(바로 앞이 안), 밖의 마디.
const uint INSIDE = 0u, LEAVING = 1u, OUTSIDE = 2u;
vec3 limited(vec3 p, uint place) {
    p = place == OUTSIDE ? pushOut(hat, p) : place == INSIDE ? pullIn(hat, p) : leaveBelow(hat, p);
#if HAIR_LIMITS == 2
    for (uint i = 1u; i < (limitBits & LIMIT_COUNT); ++i) { p = pushOut(HairLimit(limits[i * 4u], limits[i * 4u + 1u], limits[i * 4u + 2u], limits[i * 4u + 3u]), p); }
#endif
    return p;
}

// 단위 벡터 a 를 b 로 보내는 가장 짧은 회전을 x 에.
vec3 turn(vec3 a, vec3 b, vec3 x) {
    float c = dot(a, b);
    if (c < -0.999) { return x; }
    vec3 v = cross(a, b);
    return x * c + cross(v, x) + v * (dot(v, x) / (1.0 + c));
}

// 뿌리에서 이어서 모자나 덮개에 붙잡힌 마디의 수.
uint stillOf(uint speed) { return covered || (limitBits & LIMIT_KEEPS) != 0u ? uint(state[speed].w) : 0u; }

// 묶인 마디를 묶음 안의 제 자리로 모음. 거꾸로(묶음 → 뿌리) 끌고 바로(뿌리 → 묶음) 맞추기를 번갈아 하고, 옮겨진 만큼 속도에 더함.
void gather(uint rest, uint at, uint speed, uint link, float dt) {
    uint tied = link & 0xFFu, tie = (link >> 8u) - 1u;
    // 묶인 마디까지만: 호출마다의 배열이 크면 폰 GPU 가 메모리로 흘려 묶이지 않은 머리까지 느려짐.
    vec3 p[TIE_NODE + 1u];
    float len[TIE_NODE + 1u], shell[TIE_NODE + 1u];
    vec3 before = uintBitsToFloat(source[rest].xyz);
    for (uint k = 0u; k <= tied; ++k) {
        vec4 r = uintBitsToFloat(source[rest + k]);
        p[k] = state[at + k].xyz;
        len[k] = max(length(r.xyz - before), 1e-6);
        shell[k] = r.w;
        before = r.xyz;
    }
    // 모자에 붙잡혀 굳은 마디는 그대로 두고 그 뒤만.
    uint still = stillOf(speed), base = covered || (limitBits & LIMIT_SETTLED) != 0u ? min(still, tied - 1u) : 0u;
    vec3 goal = tieCenter(tie) + before - uintBitsToFloat(source[tieCell(counts, cells, tie)].xyz);
    for (int n = 0; n < 6; ++n) {
        p[tied] = goal;
        for (uint k = tied - 1u; k > base; --k) {
            vec3 d = p[k] - p[k + 1u];
            p[k] = p[k + 1u] + d * (len[k + 1u] / max(length(d), 1e-6));
            float e = length(p[k] / (radii.xyz * shell[k])) / headRatio(p[k]);
            if (e < 1.0) { p[k] /= max(e, 1e-3); }
            if (limitBits != 0u) { p[k] = limited(p[k], (limitBits & LIMIT_KEEPS) != 0u ? INSIDE : OUTSIDE); }
        }
        for (uint k = base + 1u; k <= tied; ++k) {
            vec3 d = p[k] - p[k - 1u];
            p[k] = p[k - 1u] + d * (len[k] / max(length(d), 1e-6));
        }
    }
    for (uint k = base + 1u; k <= tied; ++k) {
        if (k > still) { state[speed + k].xyz += (p[k] - state[at + k].xyz) / dt; }
        state[at + k].xyz = p[k];
    }
}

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

// 한 단계. tail 이 false 면 뿌리에서 묶인 마디까지(안 묶이면 끝까지), true 면 묶음에 모으고 그 뒤를 끝까지.
void moveGuide(uint guide, bool tail) {
    uint rest = guideCell(counts, cells, guide, 0u), at = simPointCell(cells, guide, 0u), speed = simSpeedCell(counts, cells, guide, 0u);
    float dt = now.gravity.w;
    // lying 까지는 두피에 붙들림(당겨 묶은 구간이거나 손으로 빗은 구간). 빗은 것은 hung 까지 차츰 풀림.
    uint link = source[rest].w, tied = link & 0xFFu, lying = max(tied, link >> 16u & 0xFFu), hung = link >> 24u, first = 1u, last = SEGMENTS;
    bool settled = covered || (limitBits & LIMIT_SETTLED) != 0u;
    uint still = tail || settled ? stillOf(speed) : 0u;
    if (!tail) {
        state[speed] = vec4(0.0, 0.0, 0.0, float(still));
        if (tied > 0u) { last = tied; }
    }
    else {
        if (tied == 0u) { return; }
        if (!settled || still < tied) { gather(rest, at, speed, link, dt); }
        first = tied + 1u;
    }
    if (settled && still >= first) { first = still + 1u; }
    vec3 parent = state[at + first - 1u].xyz, restParent = uintBitsToFloat(source[rest + first - 1u].xyz);
    if (first == 1u) { parent = restParent; }
    vec3 restDirection = vec3(0.0), direction = vec3(0.0);
    if (first > 1u) {
        restDirection = normalize(restParent - uintBitsToFloat(source[rest + first - 2u].xyz));
        direction = normalize(parent - state[at + first - 2u].xyz);
    }
    // 앞 마디까지 모자 안에서 이어져 왔는가.
    bool keeps = (limitBits & LIMIT_KEEPS) != 0u, held = keeps;
    float swell = 1.0e3;   // 눌렸던 머리가 부푼 층으로 돌아가는 상한 — 챙에서 멀어지며 서서히
    bool bound = false;    // 묶음이 모자 안 — 뿌리 ~ 묶음이 통째로 붙잡힘
    if (keeps) {
        held = limitSpace(hat, parent).y > hat.center.w;
        if (settled && still > 0u && still + 1u == first && (!tail || still > tied)) { swell = 1.01; }
        bound = tied > 0u && limitSpace(hat, uintBitsToFloat(source[rest + tied].xyz)).y > hat.center.w;
    }
    float inHat = held ? 1.0 : 0.0;
    float windLength = length(now.wind.xyz), time = now.time.x;
    vec3 windDirection = now.wind.xyz / max(windLength, 1e-6);
    for (uint k = first; k <= last; ++k) {
        vec4 r = uintBitsToFloat(source[rest + k]);     // 정지 자세, w = 이 점이 들어가지 못하는 타원체의 비율
        vec3 restStep = r.xyz - restParent;
        float len = max(length(restStep), 1e-6);
        vec3 old = state[at + k].xyz, v = state[speed + k].xyz;
        vec3 from = vec3(dot(now.move0, vec4(old, 1.0)), dot(now.move1, vec4(old, 1.0)), dot(now.move2, vec4(old, 1.0)));
        v = vec3(dot(now.move0.xyz, v), dot(now.move1.xyz, v), dot(now.move2.xyz, v));

        // 바람: 바람 쪽으로 흘러가는 물결이라 이웃한 가닥이 함께 움직임. 진동수는 모두 0.1 의 배수(때가 되감겨도 이어짐).
        vec3 air = vec3(0.0);
        if (windLength > 0.0) {
            float along = dot(from, windDirection) * 2.0;
            float gust = 0.6 * sin(1.3 * time - along) + 0.4 * sin(3.1 * time - along * 1.7 + from.y * 1.5);
            air = now.wind.xyz * (1.0 + hold.y * gust);
            air.y += hold.y * windLength * 0.35 * sin(2.3 * time - along * 1.3 + 2.0 * from.x);
        }
        // 빗어 넘긴 머리는 제 무게에 처지지 않고 서 있던 것이므로, 머리가 바로 서 있고 마디가 정지 자세 쪽을 향하는 동안은 마디를 꺾는 중력만큼
        // 버팁니다(늘어뜨려진 마디는 꺾는 몫이 없어 그대로 흔들림). 기울거나 크게 벗어나면 풀립니다.
        vec3 lie = restStep / len, sag = vec3(0.0, -length(now.gravity.xyz), 0.0);
        float stand = max(-now.gravity.y, 0.0) / max(-sag.y, 1e-6) * max(dot(normalize(from - parent + lie * 1e-6), lie), 0.0);
        float bear = k <= lying ? 1.0 : k < hung ? float(hung - k) / float(hung - lying) : 0.0;
        // 묶음까지 당겨 묶은 구간은 팽팽하게 균형이 잡힌 것이라, 빗어 누인 구간은 두피에 붙어 있어 무게 전부를 버팀.
        v += (now.gravity.xyz - stand * (sag - (1.0 - bear) * lie * dot(sag, lie))) * dt;
        v += (air - v) * now.wind.w;
        if (bear > 0.0) {
            vec3 rigid = (old - from) / dt, slip = v - rigid;   // rigid = 머리와 한 덩어리일 때의 속도
            v = rigid + slip * max(1.0 - bear * TIED_FRICTION * dt / max(length(slip), 1e-6), 0.0);
        }

        vec3 p = from + v * dt;
        // 정지 자세의 자리가 아니라 마디의 방향으로 당깁니다. 자리로 당기면 앞 마디가 옮겨 간 뒤 길이가 정해진 가닥이 쭈그러듭니다.
        // 당겨 묶은 구간은 어디서나 세게(양 끝이 잡혀 있음). 묶음을 나온 꼬리는 그 세기에서 끝으로 가며 풀림 — 한데 조여진 머리는 묶음의 축을 따라 뻗어 나온 뒤에 처짐.
        float loose = k <= lying ? 1.0 : 1.0 - float(k - lying) / float(SEGMENTS - lying);
        float pull = hold.x * (lying > 0u ? 2.0 : 1.0) * loose * loose * dt * dt;
        p = mix(p, parent + restStep, pull / (1.0 + pull));
        vec3 aim = k > 1u ? turn(restDirection, direction, restStep) : restStep;
        float bend = hold.z * dt * dt;
        p = mix(p, parent + aim, bend / (1.0 + bend));

        // 모자 안의 마디: 정지 자세의 방향 그대로. 그 자리가 챙 밑이면 여기서부터 자유.
        uint place = held ? LEAVING : OUTSIDE;
        bool before = held;
        held = (bound && k <= tied) || (held && limitSpace(hat, parent + restStep).y > hat.center.w);
        if (held) {
            place = INSIDE;
            p = parent + restStep;
            if (still + 1u == k) { still = k; }
        }
        swell = held ? 1.01 : swell + 0.012;

        // 밀기와 길이 맞추기를 번갈아. 길이로 끝나므로 길이는 정확하고, 파고든 만큼은 되풀이로 줄어듦.
        vec3 free = p, shove = vec3(0.0);   // shove = 겉면이 민 몫
        bool touches = false;   // 제한에 닿음
        for (int n = 0; n < 4; ++n) {
            // 겉면의 높이는 그때그때의 자리에서 읽음 — 한 번 읽은 것으로 버티면 겉면이 급히 휘는 뒷덜미에서 밀기와 길이 맞추기가 어긋나 걸린 머리가 계속 흔들림.
            float e = length(p / radii.xyz) / (min(r.w, swell) * headRatio(p));
            bool pushed = e < 1.0;
            if (pushed) {
                vec3 inside = p;
                p /= max(e, 1e-3);
                shove += p - inside;
            }
            if (limitBits != 0u) {
                vec3 was = p;
                p = limited(p, place);
                touches = touches || p != was;
                pushed = pushed || p != was;
            }
            if (!pushed && n > 0) { break; }   // 밖에 있고 길이는 이미 맞음
            vec3 d = p - parent;
            float l = length(d);
            p = parent + (l > 1e-6 ? d / l : restStep / len) * len;
        }
        inHat = held ? 1.0 : max(inHat - 0.34, 0.0);
        state[at + k] = vec4(p, inHat);
        // 제한에 닿은 마디는 쓸려 느려지고, 밀린 만큼을 앞 마디로 되돌리지 않음 — 되돌리면 어깨에 얹힌 머리가 윗마디를 차올려 뭉침.
        state[speed + k] = vec4(held ? vec3(0.0) : (p - from) / dt * (touches ? 0.5 : 1.0), 0.0);
        // 겉면이 민 몫은 머리가 받는 것이라 빼고 되돌림 — 되돌리면 앞 마디가 두피 쪽으로 차이고 거기서 다시 밀려 나와, 두피를 가로질러 걸린 머리가 끝없이 들썩임.
        // 묶인 마디는 묶음 전체와 함께 버티므로 꼬리에 덜 끌림.
        if (k > 1u && !before && !held && !touches) { state[speed + k - 1u].xyz -= hold.w * (k == lying + 1u ? 0.3 : 1.0) * (p - free - shove) / dt; }
        direction = (p - parent) / len;
        restDirection = restStep / len;
        parent = p;
        restParent = r.xyz;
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
