// 움직임 제한(HairLimit, yr_hair_batch.h): 잘린 타원체. 좌표는 머리 지역.
#ifndef HAIR_LIMIT_GLSL_
#define HAIR_LIMIT_GLSL_

const uint MAX_LIMITS = 6u;           // HairBatch::MAX_LIMITS
// 제한의 수와 꼴(머리마다 uint 하나): 아래 8 비트 = 수, 그 위 비트가 서 있으면 첫 제한이 가두는 것(모자).
const uint LIMIT_COUNT = 0xFFu;
const uint LIMIT_KEEPS = 0x100u;
const uint LIMIT_SETTLED = 0x200u;    // (시뮬만) 모자가 지난 단계와 같은 자리 — 안에 든 마디는 이미 계산돼 있음

struct HairLimit {
    vec4 row0, row1, row2;   // 머리 좌표 → 단위 구(행)
    vec4 center;             // 한가운데, w = 자르는 높이(단위 구의 y — 이보다 위만 있음)
};

vec3 limitSpace(HairLimit l, vec3 p) { return vec3(dot(l.row0, vec4(p, 1.0)), dot(l.row1, vec4(p, 1.0)), dot(l.row2, vec4(p, 1.0))); }

// 안에 든 점을 면 밖으로(그려지는 어깨와 겹치지 않게 조금 바깥). 한가운데에서 뻗는 방향이 아니라 면에 곧은 방향으로 밀어, 납작한 어깨 위에서 옆으로 미끄러지지 않게.
const float OUT_SCALE = 1.03;
vec3 pushOut(HairLimit l, vec3 p) {
    vec3 q = limitSpace(l, p);
    float e = length(q);
    if (e >= OUT_SCALE || q.y <= l.center.w) { return p; }
    if (e < 0.3) { return l.center.xyz + (p - l.center.xyz) * (OUT_SCALE / max(e, 1e-3)); }
    vec3 slope = (l.row0.xyz * q.x + l.row1.xyz * q.y + l.row2.xyz * q.z) / e;
    return p + slope * ((OUT_SCALE - e) / dot(slope, slope));
}

// 밖에 나간 점을 면 바로 안으로(그려지는 모자와 겹치지 않게 조금 안쪽).
const float KEEP_SCALE = 0.96;
vec3 pullIn(HairLimit l, vec3 p) {
    vec3 q = limitSpace(l, p);
    float e = length(q);
    return e <= KEEP_SCALE || q.y <= l.center.w ? p : l.center.xyz + (p - l.center.xyz) * (KEEP_SCALE / e);
}

// 챙 밑으로 갓 나온 마디: 자른 높이 밑이면서 모자의 둘레 안. 앞 마디(모자 안)와 잇는 선분이 모자의 면을 가로지르지 않고 입구로 나가게.
vec3 leaveBelow(HairLimit l, vec3 p) {
    float e = length(limitSpace(l, p));
    if (e > KEEP_SCALE) { p = l.center.xyz + (p - l.center.xyz) * (KEEP_SCALE / e); }
    float over = limitSpace(l, p).y - l.center.w;
    return over > 0.0 ? p - l.row1.xyz * (over / dot(l.row1.xyz, l.row1.xyz)) : p;
}
#endif
