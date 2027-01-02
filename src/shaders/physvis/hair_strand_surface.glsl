// 가닥의 색을 정하는 조각 셰이더의 틀(HairMaterial). 이것을 include 하고 strandColor 하나만 쓰면 됩니다. 엔진의 음영(hair_strand_plain·_toon·_debug.glsl)도 같은 꼴입니다.
//
//   #version 450
//   #pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
//   #define HAIR_SIDE 0                    // HairMaterialOptions::strandSide 로 줄 것은 1(같은 함수를 include 하는 파일을 따로)
//   #define HAIR_CLUMP 0                   // 안 적으면 0. HairMaterialOptions::clump·clumpSide 로 줄 것은 1 — 다발 띠(HairForm::CLUMPS)에 가닥의 결을 넣음
//   #define HAIR_LOCK 0                    // 안 적으면 0. HairMaterialOptions::lock·lockSide 로 줄 것은 1 — 덩어리(HairForm::LOCKS). across 가 꺾임 없이 이어짐
//   #include "hair_strand_surface.glsl"
//   vec3 strandColor(HairStrand h) { return view.hairColor.xyz * mix(0.4, 1.0, h.along); }
//
// 돌려주는 값은 화면(sRGB) 색입니다 — 타깃에 맞추는 것, 덮개의 앞뒤, MSAA 의 덮인 만큼은 틀이 합니다.
// 머리마다의 값은 view 의 칸들(hair_view.glsl: hairColor, light, custom0 …)에서 읽습니다. 텍스처·버퍼는 세트 2 에 선언하고
// HairMaterialOptions::set 으로 줍니다(세트 0·1·3 과 push 는 엔진의 것). 안 쓰는 갈래도 폰에서는 비싸므로 음영마다 셰이더를 따로 두십시오.
#ifndef HAIR_CLUMP
#define HAIR_CLUMP 0
#endif
#ifndef HAIR_LOCK
#define HAIR_LOCK 0
#endif
// 1 이면 float strandCut(HairStrand h) 도 씀: 그 자리를 남길 만큼 0 ~ 1 — 0.5 아래는 버림(MSAA 면 그만큼만 덮음). 붓질의 갈라진 끝처럼 띠를 뜯어낼 때.
#ifndef HAIR_CUT
#define HAIR_CUT 0
#endif
#include "hair_view.glsl"

layout(location = 0) in vec3 vPosition;
layout(location = 1) in vec3 vTangent;
layout(location = 2) in vec3 vOffset;
layout(location = 3) in vec4 vVary;
layout(location = 4) in vec4 vCover;
layout(location = 0) out vec4 outColor;

layout(location = 5) flat in uint vHead;

/// 가닥 위의 한 점. 자리·방향은 머리 좌표(view 의 것과 같음).
struct HairStrand {
    vec3 position;
    vec3 tangent;           // 뿌리 → 끝(단위)
    vec3 outward;           // 두피 바깥쪽(단위)
    vec3 normal;            // 다발을 둥근 덩어리로 본 법선(단위). 뿌리 쪽은 두피를 따름
    vec3 toEye, toLight;    // 단위
    float along;            // 뿌리 0 ~ 끝 1
    float across;           // 띠의 가로 -1 ~ 1
    float merge;            // 0 = 가닥 하나하나, 1 = 다발이 한 덩어리로 합쳐짐
    float clumpRandom, strandRandom;   // 0 ~ 1
    float rootHeight;       // 뿌리의 높이 0 ~ 1
#if HAIR_LOCK
    float sideways;         // 덩어리 한가운데에서 가로로 벗어난 길이(머리의 가로 반지름이 1). 덩어리가 좁아져도 잔무늬가 눌리지 않게 할 때
    float fine;             // 한 픽셀이 sideways 로 얼마인가
#endif
};

vec3 strandColor(HairStrand h);
#if HAIR_CUT
float strandCut(HairStrand h);
#endif

#if HAIR_CLUMP
// 다발 띠의 결: 가닥 굵기쯤의 칸마다 다른 값을 부드럽게 이음. 칸이 픽셀보다 촘촘해지면 한가운데 값으로.
float grainAt(float x, float across) {
    float c = floor(x), f = x - c;
    vec2 p = fract(vec2(c, c + 1.0) * 0.1031);
    p *= p + 33.33;
    p = fract(p * (p + p));
    return mix(0.5, mix(p.x, p.y, f * f * (3.0 - 2.0 * f)), clamp(1.6 - 2.0 * across, 0.0, 1.0));
}
#endif

void main() {
    loadView(vHead);
#if HAIR_CLUMP
    float fine = fwidth(vVary.w);   // 결의 좌표(hair_clump_vert.glsl). WebGPU 는 discard 뒤에서 미분을 못 부름
#endif
#if HAIR_LOCK
    float fine = fwidth(vCover.w) / view.headRadii.x;
#endif
#if HAIR_SIDE
    // 앞뒤 가운데 이번에 그리는 쪽만. discard 가 있기만 해도 폰의 깊이 거르기가 꺼지므로 셰이더를 따로 둠.
    if (pc.draw.w == 1u ? vCover.z <= 1e-4 : vCover.z > 1e-4) { discard; }
#endif
    HairStrand h;
    h.position = vPosition;
    h.along = vVary.x;
#if HAIR_LOCK
    h.across = vCover.w / max(vVary.w, 1e-6);
    h.sideways = vCover.w / view.headRadii.x;
    h.fine = fine;
#else
    h.across = vCover.w;
#endif
    h.merge = vVary.y;
    h.clumpRandom = vVary.z;
#if HAIR_CLUMP
    h.strandRandom = clamp(0.5 + 0.9 * (grainAt(vVary.w, fine) - 0.5) + 0.7 * (grainAt(vVary.w * 2.3, fine * 2.3) - 0.5), 0.0, 1.0);
#elif HAIR_LOCK
    h.strandRandom = 0.5;
#else
    h.strandRandom = vVary.w;
#endif
    h.rootHeight = vCover.y;
    h.toLight = view.light.xyz;
    h.toEye = normalize(view.eye.xyz - vPosition);
    h.tangent = normalize(vTangent);
    h.outward = normalize(vPosition / (view.headRadii.xyz * view.headRadii.xyz));
#if HAIR_CLUMP
    // 결마다 방향이 조금씩 달라 윤기 띠가 가닥처럼 어긋나고, 띠의 가장자리와 시작도 결을 따라 풀림.
    h.tangent = normalize(h.tangent + h.outward * (0.15 * (h.strandRandom - 0.5)));
    float solid = clamp((vCover.x - 0.75 * h.strandRandom) * 4.0, 0.0, 1.0) * (1.0 - smoothstep(0.7, 1.0, abs(vCover.w) + 0.3 * (h.strandRandom - 0.5)));
    // 깊이도 결마다 조금씩 뒤로 물려, 띠끼리 엇갈리는 자리가 반듯한 줄이 아니라 가닥처럼 들쭉날쭉하게. 창의 깊이 = 가까운 면 / 눈에서의 거리(clipDepth).
    gl_FragDepth = view.up.w / (view.up.w / max(gl_FragCoord.z, 1e-7) + 0.07 * h.strandRandom);
#else
    float solid = vCover.x;
#endif
    // 다발 단면의 법선: 뿌리 쪽은 두피를 따르고 아래로 갈수록 둥글게.
    vec3 n = h.outward * 0.55 + vOffset * (1.1 * view.shade.z * smoothstep(0.05, 0.45, h.along));
    n -= h.tangent * dot(n, h.tangent);
    h.normal = n / max(length(n), 1e-4);
#if HAIR_CUT
    float kept = strandCut(h);
    if (pc.target.w > 0.5) { solid *= kept; }
    else if (kept < 0.5) { discard; }
#endif
    outColor = vec4(encode(strandColor(h)), pc.target.w > 0.5 ? solid : 1.0);
}
