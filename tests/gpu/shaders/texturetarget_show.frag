#version 450
// texturetarget 블록(spec-38 GB①): 텍스처 타깃으로 그린 셋을 샘플링해 찍습니다(가장 가까운 점, 텍셀 가운데 — 칸 크기 = 그 밉 크기).
//   y 0~31   x 0~191   색 큐브 밉 0, 면 f = x / 32 (32x32 칸)
//   y 32~47  x 0~95    색 큐브 밉 1, 면 f = x / 16 (16x16 칸)
//            x 96~159  2D 배열 층 l = (x - 96) / 16 (16x16)
//            x 160~255 깊이 큐브 면 f = (x - 160) / 16 (16x16): 기대 깊이 e = (40 f + 2 u + (v + 0.5) / 32) / 255 (texturetarget_depth.frag)
//                      둘레 ε = 0.25 / 32 / 255 로 비교 두 번(LESS_EQUAL: 기준 ≤ 깊이 → 1) → (e - ε 비교, e + ε 비교, 0, 1) = 맞으면 (1, 0, 0, 1)
//   그 밖     0
// 깊이는 비교 샘플러로 읽습니다(WebGPU 는 깊이를 비교로만 읽음 — 모든 백엔드 같은 길). 큐브 비교는 명시 밉 판이 없어(GLSL·GLSL ES)
// 미분이 드는 texture 를 쓰므로 균일한 흐름(main 맨 위)에서 늘 부릅니다 — 깊이 큐브는 밉 1 이라 미분 값과 무관.
// 큐브 방향은 ktx2_cube.frag 와 같은 면 선택 표의 역(면 f 의 텍셀 (u, v) 가 그 면 그림의 (u, v)).
// 깊이는 세트 1(비교 샘플러가 있는 세트의 텍스처는 깊이로만 읽힘 — 셰이더 도구의 WebGPU 종류 규칙).
layout(set = 0, binding = 0) uniform textureCube colorCube;
layout(set = 0, binding = 1) uniform texture2DArray layers;
layout(set = 0, binding = 2) uniform sampler colorSamp;
layout(set = 0, binding = 3) uniform sampler layerSamp;
layout(set = 1, binding = 0) uniform textureCube depthCube;
layout(set = 1, binding = 1) uniform samplerShadow depthSamp;

layout(location = 0) out vec4 outColor;

vec3 faceDir(int face, vec2 uv) {
    float s = uv.x * 2.0 - 1.0, t = uv.y * 2.0 - 1.0;
    if (face == 0) return vec3(1.0, -t, -s);
    if (face == 1) return vec3(-1.0, -t, s);
    if (face == 2) return vec3(s, 1.0, t);
    if (face == 3) return vec3(s, -1.0, -t);
    if (face == 4) return vec3(s, -t, 1.0);
    return vec3(-s, -t, -1.0);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    // 깊이 칸(밖이면 면 0 의 아무 자리 — 결과는 버림)
    int df = clamp((p.x - 160) / 16, 0, 5);
    ivec2 duv = ivec2(clamp(p.x - 160 - df * 16, 0, 15), clamp(p.y - 32, 0, 15));
    vec3 ddir = faceDir(df, (vec2(duv) + 0.5) / 16.0);
    float e = (40.0 * float(df) + 2.0 * float(duv.x) + (float(duv.y) + 0.5) / 32.0) / 255.0;
    const float EPS = 0.25 / 32.0 / 255.0;
    float below = texture(samplerCubeShadow(depthCube, depthSamp), vec4(ddir, e - EPS));
    float above = texture(samplerCubeShadow(depthCube, depthSamp), vec4(ddir, e + EPS));

    outColor = vec4(0.0);
    if (p.y < 32 && p.x < 192) {
        int f = p.x / 32;
        vec2 uv = (vec2(p.x - f * 32, p.y) + 0.5) / 32.0;
        outColor = textureLod(samplerCube(colorCube, colorSamp), faceDir(f, uv), 0.0);
    }
    else if (p.y >= 32 && p.y < 48 && p.x < 96) {
        int f = p.x / 16;
        vec2 uv = (vec2(p.x - f * 16, p.y - 32) + 0.5) / 16.0;
        outColor = textureLod(samplerCube(colorCube, colorSamp), faceDir(f, uv), 1.0);
    }
    else if (p.y >= 32 && p.y < 48 && p.x < 160) {
        int l = (p.x - 96) / 16;
        vec2 uv = (vec2(p.x - 96 - l * 16, p.y - 32) + 0.5) / 16.0;
        outColor = textureLod(sampler2DArray(layers, layerSamp), vec3(uv, float(l)), 0.0);
    }
    else if (p.y >= 32 && p.y < 48 && p.x < 256) {
        outColor = vec4(below, above, 0.0, 1.0);
    }
}
