// 헤어 그리기의 공용 자리: 머리마다의 보기·머티리얼(세트 1)과 콜마다의 push.
// 한 콜이 같은 타깃의 머리 전부를 그립니다. 정점 셰이더는 인스턴스 번호로 머리를 찾아 loadView 로 view 를 채우고 vHead 로 넘깁니다.
// 저장 버퍼가 없는 백엔드도 같은 셰이더를 쓰도록 보기는 어디서나 텍스처입니다(머리마다 한 줄, HairView 그대로의 비트).
#ifndef HAIR_DATA_GLSL_
#extension GL_EXT_samplerless_texture_functions : require
#endif
#include "hair_limit.glsl"
struct HairView {
    uvec4 counts, cells;         // hair_data.glsl. cells.w = 묶음마다 뒤로 판정한 덮개(4 비트씩)
    uvec4 flags;                 // 그리는가: 바탕(1 = 통째, 2 = 두피만), 가닥, 머리끈. w = 가닥을 몇 개마다 하나만 그리는가
    vec4 eye;           // 눈, w = 화면 가운데를 옮길 만큼(NDC x)
    vec4 forward;       // 앞, w = tan(세로 반각)
    vec4 right;         // 오른쪽, w = tan(가로 반각)
    vec4 up;            // 위, w = 가까운 평면
    vec4 light;         // 빛 쪽 방향(세계), w = 고른 빛
    vec4 headRadii;     // xyz, w = 가닥 반폭
    vec4 hairline0, hairline1;   // 두피 끝(HairGroom::hairline)
    vec4 hairColor;     // 머리색, w = 다발 색 차
    vec4 skinColor;     // 피부색, w = 가닥 색 차
    vec4 shade;         // 반사 세기, 반사 날카로움, 다발 입체감, 보기 꼴(0 = 그림, 1 = 합침 m, 2 = 다발, 3 = 뿌리 고도)
    vec4 bandColor;     // 머리끈 색
    vec4 order;         // x = 뿌리 고도로 앞뒤를 정하는 깊이 보정의 세기(세계 단위), y = 화면 가운데를 옮길 만큼(NDC y, 위가 양수)
    vec4 toonShadow, toonLight, toonGloss;   // 카툰 단계 색(머리색 = 기본), w = 경계(HairToon)
    vec4 toon;          // x = 다발 띠의 결: 0 = 없는 머티리얼(반듯한 띠), 1 = 결이 픽셀보다 가늘어 뺌(꼴은 2 와 같음), 2 = 넣음(HAIR_CLUMP 1 로 구운 셰이더), y = 경계의 부드러움
    vec4 line;          // 외곽선 색, w = 굵기(픽셀 — 굵힌 띠로 그리지 않는 머리는 0)
    vec4 lineDepth;     // x = 겹친 다발 사이에 선이 생기는 깊이 차, yzw = 그림체의 결·색 차·마른 끝(HairPaint)
    vec4 custom0, custom1;       // 응용 셰이더의 것(HairView::custom)
    uvec4 limitBits;    // x = 제한의 수와 꼴(LIMIT_*), y = 그릴 제한의 도형(차례로 비트 하나씩), z = 앞뒤에 치는 덮개(비트들)
};
layout(set = 1, binding = 0) uniform utexture2D viewTexture;
uint viewIndex;
HairView view;                   // 쓰지 않는 칸은 컴파일러가 읽기까지 지움
uvec4 viewBits(uint cell) { return texelFetch(viewTexture, ivec2(cell, viewIndex), 0); }
void loadView(uint index) {
    viewIndex = index;
    view.counts = viewBits(0u);
    view.cells = viewBits(1u);
    view.flags = viewBits(2u);
    view.eye = uintBitsToFloat(viewBits(3u));
    view.forward = uintBitsToFloat(viewBits(4u));
    view.right = uintBitsToFloat(viewBits(5u));
    view.up = uintBitsToFloat(viewBits(6u));
    view.light = uintBitsToFloat(viewBits(7u));
    view.headRadii = uintBitsToFloat(viewBits(8u));
    view.hairline0 = uintBitsToFloat(viewBits(9u));
    view.hairline1 = uintBitsToFloat(viewBits(10u));
    view.hairColor = uintBitsToFloat(viewBits(11u));
    view.skinColor = uintBitsToFloat(viewBits(12u));
    view.shade = uintBitsToFloat(viewBits(13u));
    view.bandColor = uintBitsToFloat(viewBits(14u));
    view.order = uintBitsToFloat(viewBits(15u));
    view.toonShadow = uintBitsToFloat(viewBits(16u));
    view.toonLight = uintBitsToFloat(viewBits(17u));
    view.toonGloss = uintBitsToFloat(viewBits(18u));
    view.toon = uintBitsToFloat(viewBits(19u));
    view.line = uintBitsToFloat(viewBits(20u));
    view.lineDepth = uintBitsToFloat(viewBits(21u));
    view.custom0 = uintBitsToFloat(viewBits(22u));
    view.custom1 = uintBitsToFloat(viewBits(23u));
    view.limitBits = viewBits(24u);
}
HairLimit viewLimit(uint i) {
    uint at = 25u + i * 4u;
    return HairLimit(uintBitsToFloat(viewBits(at)), uintBitsToFloat(viewBits(at + 1u)), uintBitsToFloat(viewBits(at + 2u)), uintBitsToFloat(viewBits(at + 3u)));
}

layout(push_constant) uniform Push {
    vec4 target;        // x = 세로 부호(크기 2 면 클립 깊이가 -w ~ w 인 백엔드), y = sRGB 로 쓰는 타깃이면 1, z = 화면 높이(픽셀), w = 덮인 만큼을 알파로(MSAA)
    uvec4 draw;         // 첫 머리(views 의 번호), 머리 하나의 인스턴스 수, 가닥을 몇 마디마다 하나로 그리는가, 머리 바탕: 꼴(flags.x 가 이 값인 머리만) · 가닥과 머리끈: 0 = 모두, 1 = 덮개의 뒤, 2 = 앞, 3 = 모두 그리되 앞뒤를 가림(hair_id.frag)
} pc;

// 역 Z 의 클립 깊이(가까운 평면 1, 무한대 0). shift = 눈 쪽으로 당기는 만큼.
float clipDepth(float z, float shift) {
    float d = view.up.w * z / max(z - shift, view.up.w);
    return abs(pc.target.x) > 1.5 ? d * 2.0 - z : d;
}

vec4 project(vec3 world) {
    vec3 v = world - view.eye.xyz;
    float z = dot(v, view.forward.xyz);
    return vec4(dot(v, view.right.xyz) / view.right.w + view.eye.w * z, sign(pc.target.x) * (dot(v, view.up.xyz) / view.forward.w + view.order.y * z), clipDepth(z, 0.0), z);
}

// 제한 i 가 깊이 보정을 막을 수 있는 공(한가운데, 반지름²): 제한을 감싸고 보정이 닿는 거리만큼 더한 것.
vec4 viewReach(uint i) { return uintBitsToFloat(viewBits(25u + MAX_LIMITS * 4u + i)); }

#ifndef HAIR_BRIM_MARGIN
#define HAIR_BRIM_MARGIN 0.18   // limitShift 가 챙 밑 얼마까지 막는가. 챙에 꼭짓점을 맞추는 다발 띠는 0
#endif

// p 에서 눈 쪽(단위 방향)으로 깊이를 당길 수 있는 만큼: 그 사이에 제한의 면(모자의 안쪽, 손의 뒤쪽)이 있으면 거기까지만 — 뿌리 고도 보정이
// 머리카락을 모자 밖으로 꺼내지 않게.
float limitShift(vec3 p, vec3 toEye, float shift) {
    uint count = shift > 0.0 ? view.limitBits.x & LIMIT_COUNT : 0u;   // 멀리 미는 보정은 막을 것이 없음
    for (uint i = 0u; i < count; ++i) {
        vec4 reach = viewReach(i);
        vec3 apart = p - reach.xyz;
        if (dot(apart, apart) > reach.w) { continue; }
        HairLimit l = viewLimit(i);
        vec3 q = limitSpace(l, p), d = vec3(dot(l.row0.xyz, toEye), dot(l.row1.xyz, toEye), dot(l.row2.xyz, toEye));
        float a = dot(d, d), b = dot(q, d), c = dot(q, q) - 1.0, root = b * b - a * c;
        if (root <= 0.0) { continue; }
        root = sqrt(root);
        // 정점 사이에서 깊이가 섞이므로 한 마디 남짓 밑에서부터 막음 — 챙 바로 밑 정점이 다 당겨지면 그 위의 픽셀이 모자 앞으로 나옴.
        float cut = l.center.w - HAIR_BRIM_MARGIN;
        // 가까운 면이 앞에 있으면 그것, 이미 안이면 나가는 면. 잘려 없는 쪽이면 지나침.
        float enter = (-b - root) / a, leave = (-b + root) / a;
        if (enter > 0.0 && q.y + d.y * enter > cut) { shift = min(shift, enter * 0.7); }
        else if (leave > 0.0 && q.y + d.y * leave > cut) { shift = min(shift, leave * 0.7); }
    }
    return shift;
}

// 방향 d 가 두피 끝보다 얼마나 위인가(HairGroom::scalpHeight).
float scalpHeight(vec3 d) {
    float r = length(d.xz);
    float t = ((r > 1e-6 ? d.z / r : 0.0) * 0.5 + 0.5) * 7.0;
    int i = min(int(t), 6);
    float line[8] = float[8](view.hairline0.x, view.hairline0.y, view.hairline0.z, view.hairline0.w, view.hairline1.x, view.hairline1.y, view.hairline1.z, view.hairline1.w);
    float a = line[max(i - 1, 0)], b = line[i], c = line[i + 1], e = line[min(i + 2, 7)], f = t - float(i);
    return d.y - (b + 0.5 * f * (c - a + f * (2.0 * a - 5.0 * b + 4.0 * c - e + f * (3.0 * (b - c) + e - a))));
}

// 카툰 단계 색: 밝기 v 0 ~ 1 에서 그늘 → 기본 → 밝음.
vec3 toonTone(float v, vec3 base) {
    float soft = max(view.toon.y, 1e-4);
    vec3 c = mix(view.toonShadow.xyz, base, smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v));
    return mix(c, view.toonLight.xyz, smoothstep(view.toonLight.w - soft, view.toonLight.w + soft, v));
}

// 그리지 않을 인스턴스: 넓이 없는 삼각형.
vec4 nowhere() { return vec4(2.0, 2.0, 0.5, 1.0); }

// 색은 화면(sRGB) 값으로 정합니다. sRGB 타깃이면 하드웨어가 다시 인코딩하므로 선형으로 풀어 씀.
vec3 encode(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return pc.target.y > 0.5 ? mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)) : c;
}
