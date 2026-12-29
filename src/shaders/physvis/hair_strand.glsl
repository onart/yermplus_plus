// 헤어 2/3: 가닥 점. 기준 가닥을 섞은 곡선을 다발 한가운데로 모으고(끝으로 갈수록), 머리 밖으로 밉니다. 묶음 하나 = 가닥 하나(합치면 몇 개마다 하나).
#include "hair_compute.glsl"

#if HAIR_LIMITS
shared uint parted;
#endif

// p 가 머리 겉면(조금 뜬 것 — radii.w)의 몇 배 거리인가.
float headDepth(vec3 p, vec4 radii) {
    vec2 f;
    vec3 q = p / radii.xyz;
    uint cell = headAt(q, f);
    return length(q) / (radii.w * headMix(source[headCell(counts, cells) + cell], f));
}

void main() {
    loadHead();
    vec4 radii = heads[gl_WorkGroupID.y].radii, shape = heads[gl_WorkGroupID.y].shape, vary = heads[gl_WorkGroupID.y].vary;
    uint strand = gl_WorkGroupID.x * heads[gl_WorkGroupID.y].run.z, k = gl_LocalInvocationID.x;
    // barrier 앞에서는 빠져나갈 수 없어, 없는 가닥·마디는 있는 것으로 돌려 계산만 하고 버림.
    bool used = strand < counts.y && k < POINTS;
    strand = min(strand, max(counts.y, 1u) - 1u);
    k = min(k, SEGMENTS);
#if HAIR_LIMITS
    if (gl_LocalInvocationIndex == 0u) { parted = 0u; }
    barrier();
#else
    if (!used) { return; }
#endif
    HairRoot r = loadRoot(strandCell(counts, cells, strand));
    uint clump = r.rest.z;
    // 길이 차: 같은 곡선을 짧게 읽음.
    float len = (1.0 - vary.x * uintBitsToFloat(source[clumpCell(cells, clump)].w)) * (1.0 - vary.y * r.root.w);
    float s = float(k) / float(SEGMENTS);
    float t = s * len * float(SEGMENTS);
    uint i = min(uint(t), SEGMENTS - 1u);
    float f = t - float(i);
    vec4 blended = mix(blendGuides(r, i, false), blendGuides(r, i + 1u, false), f);
    vec3 p = blended.xyz;
    vec3 c = mix(result[centerCell(cells, clump, i)].xyz, result[centerCell(cells, clump, i + 1u)].xyz, f);
    // 다발 안에서는 정지 자세보다 크게 벌어지지 않게. 움직이다 기준 가닥끼리 갈라지면 그 사이의 가닥이 얇은 부채처럼 펴지는데, 다발은 뭉쳐
    // 다니므로 틈은 다발과 다발 사이에 나야 합니다.
    HairRoot own = loadRoot(clumpCell(cells, clump));
    vec3 restSelf = mix(blendGuides(r, i, true), blendGuides(r, i + 1u, true), f).xyz, restCenter = mix(blendGuides(own, i, true), blendGuides(own, i + 1u, true), f).xyz;
    vec3 apart = p - c, restApart = restSelf - restCenter;
    float widest = 1.2 * length(restApart) + shape.w;
    apart *= widest / max(length(apart), widest);
    float gathered = (1.0 - shape.x * pow(s, shape.y)) * (1.0 + shape.z * s * s);
    vec3 o = apart * gathered;
    p = c + o;
    float e = headDepth(p, radii);
#if HAIR_LIMITS
    // 기준 가닥들이 머리의 양쪽으로 갈라지면 섞은 곡선이 머릿속을 지나고, 그대로 밀면 엉뚱한 쪽(얼굴)으로 나옴. 그런 가닥은 통째로 가장 무거운 기준
    // 가닥 하나를 따라감(마디마다 정하면 갈아타는 자리에서 가닥이 튐).
    // 모자가 없으면 위에서 내려온 머리에 덮여 보이지 않는 일이라 그대로 둠.
    uint bits = heads[gl_WorkGroupID.y].run.w;
    if (used && k > 0u && e < 0.7 && (bits & LIMIT_KEEPS) != 0u) { atomicOr(parted, 1u); }
    barrier();
    if (!used) { return; }
    if (parted != 0u) {
        p = mix(heaviestGuide(r, i), heaviestGuide(r, i + 1u), f);
        e = headDepth(p, radii);
    }
#endif
    if (e < 1.0 && k > 0u) { p /= max(e, 1e-3); }
#if HAIR_LIMITS
    // 움직임 제한: 가닥은 기준 가닥에서 다발 굵기만큼 벗어나므로 여기서도. 모자 안인가는 기준 가닥의 것(w)을 섞음 — 안 = 1, 갓 나온 마디 = 0.66 부터.
    if ((bits & LIMIT_COUNT) != 0u && k > 0u) {
        HairLimit first = heads[gl_WorkGroupID.y].limitTo[0];
        uint begin = 0u;
        if ((bits & LIMIT_KEEPS) != 0u && (blended.w > 0.0 || i < r.rest.w >> 24u)) {
            begin = 1u;
            // 가닥은 기준 가닥보다 위에서 났을 수 있어, 갓 챙 밑으로 나온 마디가 챙보다 높으면 챙 밑으로.
            if (blended.w > 0.83 || i < r.rest.w >> 24u) { p = pullIn(first, p); }
            else if (limitSpace(first, p).y > first.center.w) { p = leaveBelow(first, p); }
        }
        for (uint n = begin; n < (bits & LIMIT_COUNT); ++n) { p = pushOut(heads[gl_WorkGroupID.y].limitTo[n], p); }
    }
#endif
    result[pointCell(counts, cells, strand, k)] = vec4(p, 0.0);
    uint behind = 0u;
#if HAIR_COVERS
    // 정지 자세의 이 점을 덮는 덮개들.
    for (uint n = 0u; n < cells.w; ++n) {
        uvec3 bit = coverAt(heads[gl_WorkGroupID.y].covers[n], restCenter + restApart * gathered);
        if (bit.x != 0xFFFFFFFFu && (source[bit.x][bit.y] >> bit.z & 1u) != 0u) { behind |= 1u << n; }
    }
#endif
    result[pointCell(counts, cells, strand, k) + 1u] = vec4(o, float(behind));
}
