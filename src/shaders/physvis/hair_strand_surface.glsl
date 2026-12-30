// 가닥의 색을 정하는 조각 셰이더의 틀(HairMaterial). 이것을 include 하고 strandColor 하나만 쓰면 됩니다. 엔진의 음영(hair_strand_plain·_toon·_debug.glsl)도 같은 꼴입니다.
//
//   #version 450
//   #pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
//   #define HAIR_SIDE 0                    // HairMaterialOptions::strandSide 로 줄 것은 1(같은 함수를 include 하는 파일을 따로)
//   #include "hair_strand_surface.glsl"
//   vec3 strandColor(HairStrand h) { return view.hairColor.xyz * mix(0.4, 1.0, h.along); }
//
// 돌려주는 값은 화면(sRGB) 색입니다 — 타깃에 맞추는 것, 덮개의 앞뒤, MSAA 의 덮인 만큼은 틀이 합니다.
// 머리마다의 값은 view 의 칸들(hair_view.glsl: hairColor, light, custom0 …)에서 읽습니다. 텍스처·버퍼는 세트 2 에 선언하고
// HairMaterialOptions::set 으로 줍니다(세트 0·1·3 과 push 는 엔진의 것). 안 쓰는 갈래도 폰에서는 비싸므로 음영마다 셰이더를 따로 두십시오.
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
};

vec3 strandColor(HairStrand h);

void main() {
    loadView(vHead);
#if HAIR_SIDE
    // 앞뒤 가운데 이번에 그리는 쪽만. discard 가 있기만 해도 폰의 깊이 거르기가 꺼지므로 셰이더를 따로 둠.
    if (pc.draw.w == 1u ? vCover.z <= 1e-4 : vCover.z > 1e-4) { discard; }
#endif
    HairStrand h;
    h.position = vPosition;
    h.along = vVary.x;
    h.across = vCover.w;
    h.merge = vVary.y;
    h.clumpRandom = vVary.z;
    h.strandRandom = vVary.w;
    h.rootHeight = vCover.y;
    h.toLight = view.light.xyz;
    h.toEye = normalize(view.eye.xyz - vPosition);
    h.tangent = normalize(vTangent);
    h.outward = normalize(vPosition / (view.headRadii.xyz * view.headRadii.xyz));
    // 다발 단면의 법선: 뿌리 쪽은 두피를 따르고 아래로 갈수록 둥글게.
    vec3 n = h.outward * 0.55 + vOffset * (1.1 * view.shade.z * smoothstep(0.05, 0.45, h.along));
    n -= h.tangent * dot(n, h.tangent);
    h.normal = n / max(length(n), 1e-4);
    outColor = vec4(encode(strandColor(h)), pc.target.w > 0.5 ? vCover.x : 1.0);
}
