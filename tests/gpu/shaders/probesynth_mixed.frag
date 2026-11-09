#version 450
// probesynth 블록(tests/gpu/block_probesynth.cpp)의 gfx 검사: 한 세트에 2D(RG16F)·3D·큐브 텍스처 변수 셋과 샘플러 변수 둘(선형·가장 가까움)을
// 둡니다(yr_shader_format.h "바인딩 모델" — 텍스처·샘플러는 세트에 변수 여럿). 정점은 ktx2.vert(사각형 안 uv, 위 행 0).
// push.x = 종류: 0 3D 선형(z = push.y), 1 2D 가장 가까움(RG → RG, B 0), 2 큐브 가장 가까움(면 = push.y, ktx2_cube.frag 의 방향),
// 3 3D 칸 읽기(z 칸 = push.y, 한 변 칸 수 = push.z — 컴퓨트가 쓴 저장 3D 를 같은 자리로 읽음).
layout(set = 0, binding = 0) uniform texture2D flat2d;
layout(set = 0, binding = 1) uniform texture3D volume;
layout(set = 0, binding = 2) uniform textureCube cube;
layout(set = 0, binding = 3) uniform sampler linearSampler;
layout(set = 0, binding = 4) uniform sampler nearestSampler;
layout(push_constant) uniform Push {
    vec4 select;   // x 종류, y z 또는 면, z 3D 한 변 칸 수
} push;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    int kind = int(push.select.x + 0.5);
    // 미분이 균일해야 하므로(WGSL 검사) 표본은 분기 밖에서 모두 읽고 고릅니다.
    vec4 a = texture(sampler3D(volume, linearSampler), vec3(uv, push.select.y));
    vec4 b = texture(sampler2D(flat2d, nearestSampler), uv);
    float s = uv.x * 2.0 - 1.0, t = uv.y * 2.0 - 1.0;
    int face = int(push.select.y + 0.5);
    vec3 d;
    if (face == 0) d = vec3(1.0, -t, -s);
    else if (face == 1) d = vec3(-1.0, -t, s);
    else if (face == 2) d = vec3(s, 1.0, t);
    else if (face == 3) d = vec3(s, -1.0, -t);
    else if (face == 4) d = vec3(s, -t, 1.0);
    else d = vec3(-s, -t, -1.0);
    vec4 c = texture(samplerCube(cube, nearestSampler), d);
    // 3: 칸을 바로 읽음(texelFetch — GL 은 한 텍스처를 샘플러 둘과 짝짓지 못함). 사각형 한 변 = 텍스처 한 변(push.z 칸).
    ivec3 texel = ivec3(min(ivec2(uv * push.select.z), ivec2(int(push.select.z) - 1)), int(push.select.y));
    vec4 e = texelFetch(sampler3D(volume, linearSampler), texel, 0);
    if (kind == 0) outColor = a;
    else if (kind == 1) outColor = vec4(b.rg, 0.0, 1.0);
    else if (kind == 2) outColor = c;
    else outColor = e;
}
