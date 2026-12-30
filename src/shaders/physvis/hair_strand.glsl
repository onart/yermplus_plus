// 헤어 2/3: 가닥 점. 기준 가닥을 섞은 곡선을 다발 한가운데로 모으고(끝으로 갈수록), 머리 밖으로 밉니다. 묶음 하나 = 가닥 하나(합치면 몇 개마다 하나).
#include "hair_compute.glsl"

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
    if (strand >= counts.y || k >= POINTS) { return; }
    HairRoot r = loadRoot(strandCell(counts, cells, strand));
    uint clump = r.rest.z;
    // 길이 차: 같은 곡선을 짧게 읽음.
    float len = float(r.rest.w >> 8u & 0xFFFFu) / 65535.0 * (1.0 - vary.x * uintBitsToFloat(source[clumpCell(cells, clump)].w)) * (1.0 - vary.y * r.root.w);
    float s = float(k) / float(SEGMENTS);
    float t = s * len * float(SEGMENTS);
    uint i = min(uint(t), SEGMENTS - 1u);
    float f = t - float(i);
    vec4 blended = mix(blendGuides(r, i, false), blendGuides(r, i + 1u, false), f);
    vec3 p = blended.xyz;
    vec4 center = mix(result[centerCell(cells, clump, i)], result[centerCell(cells, clump, i + 1u)], f);
    vec3 c = center.xyz;
    // 다발 안에서는 정지 자세보다 크게 벌어지지 않게. 움직이다 기준 가닥끼리 갈라지면 그 사이의 가닥이 얇은 부채처럼 펴지는데, 다발은 뭉쳐
    // 다니므로 틈은 다발과 다발 사이에 나야 합니다.
    HairRoot own = loadRoot(clumpCell(cells, clump));
    vec3 restSelf = mix(blendGuides(r, i, true), blendGuides(r, i + 1u, true), f).xyz, restCenter = mix(blendGuides(own, i, true), blendGuides(own, i + 1u, true), f).xyz;
    // 갈라져 한쪽 기준 가닥을 따라간 다발(center.w)은 제 가닥들의 섞은 자리를 믿을 수 없으므로 그 가닥과 나란히 — 뿌리 사이의 간격 그대로.
    // 정지 자세의 벌어짐을 쓰면, 정수리처럼 사방으로 퍼지며 난 다발은 한쪽으로 넘어간 뒤에도 그 부챗살이 허공에 남음.
    vec3 restApart = restSelf - restCenter, beside = (r.root.xyz - own.root.xyz) * looseOf(r.rest.w >> 24u, i);
    vec3 apart = mix(p - c, beside, min(center.w * 4.0, 1.0));
    float widest = 1.2 * length(restApart) + shape.w;
    apart *= widest / max(length(apart), widest);
    // 둥근 단면: 뿌리의 원판을 흐르는 쪽에 수직으로 세움. 흐르는 쪽으로 벌어진 만큼(띠에서는 앞뒤 어긋남)이 두께가 됨.
    uint tied = r.rest.w >> 24u, round = own.rest.w >> 16u & 0xFFu;
    if (round != 0u) {
        vec3 from = blendGuides(own, tied, true).xyz, out0 = normalize(own.root.xyz / (radii.xyz * radii.xyz));
        // 뿌리에서의 틀: 너비(side)와 흐르는 쪽(along). 흐르는 쪽은 정지 자세의 가운데까지로 잡아 움직여도 그대로.
        vec3 along0 = normalize(blendGuides(own, (tied + SEGMENTS) / 2u, true).xyz - from + vec3(0.0, -1e-4, 0.0));
        vec3 side0 = cross(along0, out0);
        side0 = dot(side0, side0) > 1e-4 ? normalize(side0) : normalize(cross(along0, abs(along0.x) < 0.7 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0)));
        // 이 마디의 틀: along0 을 지금의 접선으로 가장 적게 돌림.
        vec3 along = result[centerCell(cells, clump, i + 1u)].xyz - result[centerCell(cells, clump, i)].xyz;
        along = dot(along, along) > 1e-10 ? normalize(along) : along0;
        vec3 side = side0 - (along0 + along) * (dot(along, side0) / max(1.0 + dot(along0, along), 0.05));
        side = normalize(side - along * dot(along, side));
        vec3 rel = r.root.xyz - own.root.xyz;
        vec3 disk = (side * dot(rel, side0) + cross(along, side) * dot(rel, cross(side0, out0))) * looseOf(tied, i);
        // 구역 지름의 세 배를 지나는 동안 서서히(묶였으면 묶음을 나와서부터). 거리는 정지 자세의 것이라 움직여도 떨리지 않음.
        float came = max(t - float(tied), 0.0) * distance(blendGuides(own, tied + 1u, true).xyz, from);
        apart = mix(apart, disk, smoothstep(0.0, 6.0 * float(round) / 255.0, came));
    }
    float gathered = (1.0 - shape.x * pow(s, shape.y)) * (1.0 + shape.z * s * s);
    vec3 o = apart * gathered;
    p = c + o;
    float e = headDepth(p, radii);
    if (e < 1.0 && k > 0u) { p /= max(e, 1e-3); }
#if HAIR_LIMITS
    // 움직임 제한: 가닥은 기준 가닥에서 다발 굵기만큼 벗어나므로 여기서도. 모자 안인가는 기준 가닥의 것(w)을 섞음 — 안 = 1, 갓 나온 마디 = 0.66 부터.
    uint bits = heads[gl_WorkGroupID.y].run.w;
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
