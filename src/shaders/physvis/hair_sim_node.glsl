// 기준 가닥 시뮬의 식(hair_sim.glsl 의 머리말). 컴퓨트(hair_sim.glsl)와 그리기 핑퐁(hair_draw_sim.frag)이 함께 씁니다.
// 부르는 쪽이 앞에 두는 것: uvec4 sourceAt(uint cell)(원본의 한 칸), vec3 tieCenter(uint tie)(이번 단계의 묶음 자리), HAIR_LIMITS,
// HAIR_LIMITS 2 면 vec3 pushAll(vec3 p)(첫 제한 말고 미는 제한들로 밂 — 이 단계의 자리).
#ifndef HAIR_SIM_NODE_GLSL_
#define HAIR_SIM_NODE_GLSL_

uvec4 sourceAt(uint cell);
vec3 tieCenter(uint tie);
#if HAIR_LIMITS == 2
vec3 pushAll(vec3 p);
#endif

// HAIR_KEEPS 0 = 가두는 제한(모자)이 없는 판(HAIR_LIMITS 2 와만). 모자의 갈래가 있기만 해도 폰에서 느려지므로 셰이더를 따로 둠.
#ifndef HAIR_KEEPS
#define HAIR_KEEPS 1
#endif
#if HAIR_KEEPS
#define LIMITS_KEEP ((limitBits & LIMIT_KEEPS) != 0u)
#define LIMITS_SETTLED ((limitBits & LIMIT_SETTLED) != 0u)
#else
#define LIMITS_KEEP false
#define LIMITS_SETTLED false
#endif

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

// 당겨 묶은 구간(뿌리 ~ 묶음)의 마찰(길이 단위/초²): 두피와 서로에게 눌린 머리라, 머리에 대해 미끄러지는 속도가 한 단계에 이만큼씩 줄고 그보다 느리면
// 멈춥니다. 양 끝이 잡힌 구간은 길이 맞추기와 묶음에 모으기가 서로를 밀어, 이것이 없으면 가만히 있는 머리에서도 떨림이 가라앉지 않습니다.
// 속도에 비례하는 감쇠로 하면 정지 자세로 당기지 않는(hold 0) 머리가 몇십 초에 걸쳐 흘러내립니다.
const float TIED_FRICTION = 60.0;
// p 쪽으로 머리 겉면이 타원체의 몇 배 거리인가.
float headRatio(vec3 p) {
    vec2 f;
    uint cell = headAt(p / radii.xyz, f);
    return headMix(sourceAt(headCell(counts, cells) + cell), f);
}

// 첫 제한(모자)과의 사이: 안에 든 마디, 갓 챙 밑으로 나온 마디(바로 앞이 안), 밖의 마디.
const uint INSIDE = 0u, LEAVING = 1u, OUTSIDE = 2u;
vec3 limited(vec3 p, uint place) {
#if HAIR_KEEPS
    p = place == OUTSIDE ? pushOut(hat, p) : place == INSIDE ? pullIn(hat, p) : leaveBelow(hat, p);
#else
    p = pushOut(hat, p);
#endif
#if HAIR_LIMITS == 2
    p = pushAll(p);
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

// 묶인 마디를 묶음 안의 제 자리로 모음(knot 에 지금 자리를 담아 부르면 모은 자리). 거꾸로(묶음 → 뿌리) 끌고 바로(뿌리 → 묶음) 맞추기를 번갈아 함.
// 묶인 마디까지만: 호출마다의 배열이 크면 폰 GPU 가 메모리로 흘려 묶이지 않은 머리까지 느려짐.
vec3 knot[TIE_NODE + 1u];
void gather(uint rest, uint link, uint base) {
    uint tied = link & 0xFFu, tie = (link >> 8u) - 1u;
    float len[TIE_NODE + 1u], shell[TIE_NODE + 1u];
    vec3 before = uintBitsToFloat(sourceAt(rest).xyz);
    for (uint k = 0u; k <= tied; ++k) {
        vec4 r = uintBitsToFloat(sourceAt(rest + k));
        len[k] = max(length(r.xyz - before), 1e-6);
        shell[k] = r.w;
        before = r.xyz;
    }
    vec3 goal = tieCenter(tie) + before - uintBitsToFloat(sourceAt(tieCell(counts, cells, tie)).xyz);
    for (int n = 0; n < 6; ++n) {
        knot[tied] = goal;
        for (uint k = tied - 1u; k > base; --k) {
            vec3 d = knot[k] - knot[k + 1u];
            knot[k] = knot[k + 1u] + d * (len[k + 1u] / max(length(d), 1e-6));
            float e = length(knot[k] / (radii.xyz * shell[k])) / headRatio(knot[k]);
            if (e < 1.0) { knot[k] /= max(e, 1e-3); }
            if (limitBits != 0u) { knot[k] = limited(knot[k], LIMITS_KEEP ? INSIDE : OUTSIDE); }
        }
        for (uint k = base + 1u; k <= tied; ++k) {
            vec3 d = knot[k] - knot[k - 1u];
            knot[k] = knot[k - 1u] + d * (len[k] / max(length(d), 1e-6));
        }
    }
}

// 가닥 하나를 뿌리에서 끝으로 도는 사슬: beginChain 뒤에 마디마다 moveNode. 결과는 node* 에.
vec3 parent, restParent, direction, restDirection;   // 앞 마디의 자리(지금·정지 자세)와 거기까지의 방향
uint chainRest, tied, lying, hung, still;   // lying 까지는 두피에 붙들림(당겨 묶은 구간이거나 손으로 빗은 구간). 빗은 것은 hung 까지 차츰 풀림
bool held, bound;                     // 앞 마디까지 모자 안에서 이어져 왔는가, 묶음이 모자 안인가(뿌리 ~ 묶음이 통째로 붙잡힘)
float inHat, swell;                   // swell = 눌렸던 머리가 부푼 층으로 돌아가는 상한 — 챙에서 멀어지며 서서히
vec4 nodePlace;                       // 자리, w = 모자 안인가
vec3 nodeSpeed, nodeKick;             // nodeKick = 앞 마디의 속도에서 돌려받을 몫(DFTL)

void readLink(uint link) {
    tied = link & 0xFFu;
    lying = max(tied, link >> 16u & 0xFFu);
    hung = link >> 24u;
}

// first 마디부터. p1·p2 = 지금의 first - 1, first - 2 번째 마디(first 가 1 이면 보지 않음).
void beginChain(uint rest, uint first, vec3 p1, vec3 p2, bool tail, bool settled) {
    chainRest = rest;
    restParent = uintBitsToFloat(sourceAt(rest + first - 1u).xyz);
    parent = first == 1u ? restParent : p1;
    restDirection = vec3(0.0);
    direction = vec3(0.0);
    if (first > 1u) {
        restDirection = normalize(restParent - uintBitsToFloat(sourceAt(rest + first - 2u).xyz));
        direction = normalize(parent - p2);
    }
    bool keeps = LIMITS_KEEP;
    held = keeps;
    swell = 1.0e3;
    bound = false;
    if (keeps) {
        held = limitSpace(hat, parent).y > hat.center.w;
        if (settled && still > 0u && still + 1u == first && (!tail || still > tied)) { swell = 1.01; }
        bound = tied > 0u && limitSpace(hat, uintBitsToFloat(sourceAt(rest + tied).xyz)).y > hat.center.w;
    }
    inHat = held ? 1.0 : 0.0;
}

// old·v = 이 마디의 앞 단계의 자리와 속도.
void moveNode(uint k, vec3 old, vec3 v) {
    uint rest = chainRest;
    float dt = now.gravity.w, windLength = length(now.wind.xyz), time = now.time.x;
    vec3 windDirection = now.wind.xyz / max(windLength, 1e-6);
    vec4 r = uintBitsToFloat(sourceAt(rest + k));     // 정지 자세, w = 이 점이 들어가지 못하는 타원체의 비율
    vec3 restStep = r.xyz - restParent;
    float len = max(length(restStep), 1e-6);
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
#if HAIR_KEEPS
    held = (bound && k <= tied) || (held && limitSpace(hat, parent + restStep).y > hat.center.w);
    if (held) {
        place = INSIDE;
        p = parent + restStep;
        if (still + 1u == k) { still = k; }
    }
    swell = held ? 1.01 : swell + 0.012;
#endif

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
    nodePlace = vec4(p, inHat);
    // 제한에 닿은 마디는 쓸려 느려지고, 밀린 만큼을 앞 마디로 되돌리지 않음 — 되돌리면 어깨에 얹힌 머리가 윗마디를 차올려 뭉침.
    nodeSpeed = held ? vec3(0.0) : (p - from) / dt * (touches ? 0.5 : 1.0);
    // 겉면이 민 몫은 머리가 받는 것이라 빼고 되돌림 — 되돌리면 앞 마디가 두피 쪽으로 차이고 거기서 다시 밀려 나와, 두피를 가로질러 걸린 머리가 끝없이 들썩임.
    // 묶인 마디는 묶음 전체와 함께 버티므로 꼬리에 덜 끌림.
    nodeKick = k > 1u && !before && !held && !touches ? hold.w * (k == lying + 1u ? 0.3 : 1.0) * (p - free - shove) / dt : vec3(0.0);
    direction = (p - parent) / len;
    restDirection = restStep / len;
    parent = p;
    restParent = r.xyz;
}
#endif
