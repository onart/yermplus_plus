// 가닥을 펴는 식(컴퓨트 hair_center·hair_strand·hair_clump 와 그리기 hair_draw_* 가 함께 씀).
// 부르는 쪽이 앞에 두는 것: 아래 *At 함수들, HAIR_LIMITS 면 limitOf, HAIR_COVERS 면 coverOf.
#ifndef HAIR_BUILD_GLSL_
#define HAIR_BUILD_GLSL_
#ifndef HAIR_LIMITS
#define HAIR_LIMITS 0
#endif
#ifndef HAIR_COVERS
#define HAIR_COVERS 0
#endif

uvec4 sourceAt(uint cell);
vec4 simAt(uint guide, uint k);       // 시뮬이 낸 자리
vec4 centerAt(uint clump, uint k);    // hair_center 가 낸 것
#if HAIR_LIMITS
HairLimit limitOf(uint i);
#endif
#if HAIR_COVERS
HairCover coverOf(uint i);
#endif

uvec4 counts, cells, run;
vec4 radii, shape, merge, vary;

HairRoot loadRoot(uint cell) { return HairRoot(uintBitsToFloat(sourceAt(cell)), sourceAt(cell + 1u), sourceAt(cell + 2u)); }

// 뿌리 r 이 섞는 기준 가닥 여섯의 번호와 무게(16 비트씩). 배열로 풀면 호출마다 임시 배열이 생겨 폰에서 느림.
uint guideOf(HairRoot r, uint i) { return ((i < 2u ? r.guides.x : i < 4u ? r.guides.y : r.guides.z) >> (16u * (i & 1u))) & 0xFFFFu; }
uint weightOf(HairRoot r, uint i) { return ((i < 2u ? r.guides.w : i < 4u ? r.rest.x : r.rest.y) >> (16u * (i & 1u))) & 0xFFFFu; }

// 묶인 가닥은 기준 가닥이 모두 같은 번째 마디에서 만나므로, 뿌리가 벗어난 만큼을 그 마디까지 줄여 묶음에 모입니다. 0 까지 줄이면 기준 가닥
// 사이가 비므로 묶음의 굵기에 맞는 만큼(TIED)은 남기고, 묶음을 나와 끝으로 가며 조금 풉니다.
float looseOf(uint tied, uint k) {
    const float TIED = 0.22;
    if (tied == 0u) { return 1.0; }
    return k < tied ? mix(1.0, TIED, float(k) / float(tied)) : TIED + 0.35 * float(k - tied) / float(SEGMENTS - tied);
}

// 뿌리 r 의 가닥에서 k 번째 점의 정지 자세: 기준 가닥마다 뿌리에서 벗어난 만큼을 무게로 섞음.
vec3 blendRest(HairRoot r, uint k) {
    vec3 sum = vec3(0.0), base = vec3(0.0);
    float total = 0.0;
    for (uint i = 0u; i < 6u; ++i) {
        float w = float(weightOf(r, i));
        uint at = guideCell(counts, cells, guideOf(r, i), 0u);
        sum += w * uintBitsToFloat(sourceAt(at + k).xyz);
        base += w * uintBitsToFloat(sourceAt(at).xyz);
        total += w;
    }
    total = max(total, 1.0);
    return sum / total + (r.root.xyz - base / total) * looseOf(r.rest.w >> 24u, k);
}

// 다발 한가운데의 곡선. 섞는 기준 가닥들이 움직이다 갈라지면(머리의 앞과 뒤로 나뉘어 떨어지는 등) 섞은 곡선은 그 사이 — 머릿속을 지납니다. 다발은 어느
// 한쪽으로 가야 하므로 가장 무거운 기준 가닥(leadOf)에서 정지 자세보다 멀어진 만큼(apartOf, 모든 마디의 최댓값) 나머지의 무게를 뺍니다(keepOf).
// 한 가닥의 모든 마디에 같은 무게라 곡선이 꺾이지 않고, 서서히 빠지므로 튀지 않습니다.
const float SPLIT_BEGIN = 0.35, SPLIT_END = 0.9;   // 벌어진 거리 / 머리 반지름(가로)
uint leadOf(HairRoot r) {
    uint best = 0u;
    for (uint i = 1u; i < 6u; ++i) { if (weightOf(r, i) > weightOf(r, best)) { best = i; } }
    return guideOf(r, best);
}
vec3 movedOf(uint guide, uint k) { return simAt(guide, k).xyz - uintBitsToFloat(sourceAt(guideCell(counts, cells, guide, k)).xyz); }
float apartOf(HairRoot r, uint i, uint k, vec3 leadMoved) { return length(movedOf(guideOf(r, i), k) - leadMoved); }
float keepOf(float widest) { return 1.0 - smoothstep(SPLIT_BEGIN, SPLIT_END, widest / radii.x); }

// 다발 r 의 k 번째 점. keep01 … = 기준 가닥 여섯의 keepOf. w = 뺀 무게의 몫(strandPoint 가 봄).
vec4 centerPoint(HairRoot r, uint k, vec2 keep01, vec2 keep23, vec2 keep45) {
    vec3 sum = vec3(0.0), base = vec3(0.0);
    float total = 0.0, all = 0.0;
    for (uint i = 0u; i < 6u; ++i) {
        uint guide = guideOf(r, i);
        float w = float(weightOf(r, i));
        all += w;
        w *= (i < 2u ? keep01 : i < 4u ? keep23 : keep45)[i & 1u];
        sum += w * simAt(guide, k).xyz;
        base += w * uintBitsToFloat(sourceAt(guideCell(counts, cells, guide, 0u)).xyz);
        total += w;
    }
    total = max(total, 1.0);
    return vec4(sum / total + (r.root.xyz - base / total) * looseOf(r.rest.w >> 24u, k), 1.0 - total / max(all, 1.0));
}

// p 가 머리 겉면(조금 뜬 것 — radii.w)의 몇 배 거리인가.
float headDepth(vec3 p) {
    vec2 f;
    vec3 q = p / radii.xyz;
    uint cell = headAt(q, f);
    return length(q) / (radii.w * headMix(sourceAt(headCell(counts, cells) + cell), f));
}

// 가닥 점: 기준 가닥을 섞은 곡선을 다발 한가운데로 모으고(끝으로 갈수록), 머리 밖으로 밉니다. point = 자리, offset = 다발 한가운데에서 벗어난 만큼과 뒤로 판정한 덮개의 비트들.
void strandPoint(uint strand, uint k, out vec4 point, out vec4 offset) {
    HairRoot r = loadRoot(strandCell(counts, cells, strand));
    uint clump = r.rest.z;
    // 길이 차: 같은 곡선을 짧게 읽음.
    float len = float(r.rest.w >> 8u & 0xFFFFu) / 65535.0 * (1.0 - vary.x * uintBitsToFloat(sourceAt(clumpCell(cells, clump)).w)) * (1.0 - vary.y * r.root.w);
    float s = float(k) / float(SEGMENTS);
    float t = s * len * float(SEGMENTS);
    uint i = min(uint(t), SEGMENTS - 1u);
    float f = t - float(i);
    // 기준 가닥마다 뿌리에서 벗어난 만큼을 무게로 섞음. 제 뿌리까지의 몫과 정지 자세의 벌어짐은 움직이지 않으므로 구워 둔 것(HairBatch::pack).
    // w = 모자 안에서 이어져 온 정도.
    uint baked = restApartCell(counts, cells, strand, 0u), tied = r.rest.w >> 24u;
    vec4 blended = vec4(0.0);
    float total = 0.0;
    for (uint n = 0u; n < 6u; ++n) {
        float w = float(weightOf(r, n));
        uint guide = guideOf(r, n);
        blended += w * mix(simAt(guide, i), simAt(guide, i + 1u), f);
        total += w;
    }
    blended /= max(total, 1.0);
    blended.xyz += uintBitsToFloat(sourceAt(baked).xyz) * mix(looseOf(tied, i), looseOf(tied, i + 1u), f);
    vec3 p = blended.xyz;
    vec4 center = mix(centerAt(clump, i), centerAt(clump, i + 1u), f);
    vec3 c = center.xyz;
    // 다발 안에서는 정지 자세보다 크게 벌어지지 않게. 움직이다 기준 가닥끼리 갈라지면 그 사이의 가닥이 얇은 부채처럼 펴지는데, 다발은 뭉쳐
    // 다니므로 틈은 다발과 다발 사이에 나야 합니다.
    HairRoot own = loadRoot(clumpCell(cells, clump));
    // 갈라져 한쪽 기준 가닥을 따라간 다발(center.w)은 제 가닥들의 섞은 자리를 믿을 수 없으므로 그 가닥과 나란히 — 뿌리 사이의 간격 그대로.
    // 정지 자세의 벌어짐을 쓰면, 정수리처럼 사방으로 퍼지며 난 다발은 한쪽으로 넘어간 뒤에도 그 부챗살이 허공에 남음.
    vec3 rootApart = r.root.xyz - own.root.xyz, beside = rootApart * looseOf(tied, i);
    vec3 restApart = mix(i == 0u ? rootApart : uintBitsToFloat(sourceAt(baked + i).xyz), uintBitsToFloat(sourceAt(baked + i + 1u).xyz), f);
    vec3 apart = mix(p - c, beside, min(center.w * 4.0, 1.0));
    float widest = 1.2 * length(restApart) + shape.w;
    apart *= widest / max(length(apart), widest);
    // 둥근 단면: 뿌리의 원판을 흐르는 쪽에 수직으로 세움. 흐르는 쪽으로 벌어진 만큼(띠에서는 앞뒤 어긋남)이 두께가 됨.
    uint round = own.rest.w >> 16u & 0xFFu;
    if (round != 0u) {
        vec3 from = blendRest(own, tied), out0 = normalize(own.root.xyz / (radii.xyz * radii.xyz));
        // 뿌리에서의 틀: 너비(side)와 흐르는 쪽(along). 흐르는 쪽은 정지 자세의 가운데까지로 잡아 움직여도 그대로.
        vec3 along0 = normalize(blendRest(own, (tied + SEGMENTS) / 2u) - from + vec3(0.0, -1e-4, 0.0));
        vec3 side0 = cross(along0, out0);
        side0 = dot(side0, side0) > 1e-4 ? normalize(side0) : normalize(cross(along0, abs(along0.x) < 0.7 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0)));
        // 이 마디의 틀: along0 을 지금의 접선으로 가장 적게 돌림.
        vec3 along = centerAt(clump, i + 1u).xyz - centerAt(clump, i).xyz;
        along = dot(along, along) > 1e-10 ? normalize(along) : along0;
        vec3 side = side0 - (along0 + along) * (dot(along, side0) / max(1.0 + dot(along0, along), 0.05));
        side = normalize(side - along * dot(along, side));
        vec3 disk = (side * dot(rootApart, side0) + cross(along, side) * dot(rootApart, cross(side0, out0))) * looseOf(tied, i);
        // 구역 지름의 세 배를 지나는 동안 서서히(묶였으면 묶음을 나와서부터). 거리는 정지 자세의 것이라 움직여도 떨리지 않음.
        float came = max(t - float(tied), 0.0) * distance(blendRest(own, tied + 1u), from);
        apart = mix(apart, disk, smoothstep(0.0, 6.0 * float(round) / 255.0, came));
    }
    float gathered = (1.0 - shape.x * pow(s, shape.y)) * (1.0 + shape.z * s * s);
    vec3 o = apart * gathered;
    p = c + o;
    float e = headDepth(p);
    if (e < 1.0 && k > 0u) { p /= max(e, 1e-3); }
#if HAIR_LIMITS
    // 움직임 제한: 가닥은 기준 가닥에서 다발 굵기만큼 벗어나므로 여기서도. 모자 안인가는 기준 가닥의 것(w)을 섞음 — 안 = 1, 갓 나온 마디 = 0.66 부터.
    uint bits = run.w;
    if ((bits & LIMIT_COUNT) != 0u && k > 0u) {
        HairLimit first = limitOf(0u);
        uint begin = 0u;
        if ((bits & LIMIT_KEEPS) != 0u && (blended.w > 0.0 || i < tied)) {
            begin = 1u;
            // 가닥은 기준 가닥보다 위에서 났을 수 있어, 갓 챙 밑으로 나온 마디가 챙보다 높으면 챙 밑으로.
            if (blended.w > 0.83 || i < tied) { p = pullIn(first, p); }
            else if (limitSpace(first, p).y > first.center.w) { p = leaveBelow(first, p); }
        }
        for (uint n = begin; n < (bits & LIMIT_COUNT); ++n) { p = pushOut(limitOf(n), p); }
    }
#endif
    point = vec4(p, 0.0);
    uint behind = 0u;
#if HAIR_COVERS
    // 정지 자세의 이 점을 덮는 덮개들.
    vec3 restCenter = mix(blendRest(own, i), blendRest(own, i + 1u), f);
    for (uint n = 0u; n < cells.w; ++n) {
        uvec3 bit = coverAt(coverOf(n), restCenter + restApart * gathered);
        if (bit.x != 0xFFFFFFFFu && (sourceAt(bit.x)[bit.y] >> bit.z & 1u) != 0u) { behind |= 1u << n; }
    }
#endif
    offset = vec4(o, float(behind));
}

// 다발 마디마다 얼마나 촘촘한가. 가닥 폭의 합이 다발 폭의 몇 배인지를 세계 단위로 재므로 보는 거리·각도에 걸리지 않습니다.
// 촘촘하면 합침 m 이 1 로 가고, 가닥 띠가 서로 덮을 만큼 넓어져 한 덩어리로 그려집니다.
//   sum = 펴진 가닥 used 개의 벗어난 거리²의 합, count = 다발의 가닥 수, step = 가닥을 몇 개마다 하나만 폈는가(그 하나가 step 개 몫의 굵기)
vec4 clumpState(float sum, uint used, uint count, uint step) {
    float members = max(float(count), 1.0);
    float radius = 1.5 * sqrt(sum / max(float(used), 1.0)) + 1e-4;
    float cover = members * shape.w / radius;
    float m = merge.x * smoothstep(merge.y, max(merge.z, merge.y + 1e-3), cover);
    return vec4(radius, cover, m, max(merge.w * radius / sqrt(max(float(used), 1.0)), shape.w * float(step)));
}
#endif
