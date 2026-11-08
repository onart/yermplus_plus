#version 450
// ktx2 블록: 큐브의 한 면(push 의 x = 면 0~5: +X -X +Y -Y +Z -Z). uv 를 그 면의 (s, t) 로 보고 방향을 만듭니다
// (큐브 면 선택 표의 역: 면 f 의 텍셀 (u, v) 가 그 면 그림의 (u, v)).
layout(set = 0, binding = 0) uniform textureCube tex;
layout(set = 0, binding = 1) uniform sampler samp;
layout(push_constant) uniform Push {
    vec4 select;   // x = 면
} push;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    float s = uv.x * 2.0 - 1.0, t = uv.y * 2.0 - 1.0;
    int face = int(push.select.x + 0.5);
    vec3 d;
    if (face == 0) d = vec3(1.0, -t, -s);
    else if (face == 1) d = vec3(-1.0, -t, s);
    else if (face == 2) d = vec3(s, 1.0, t);
    else if (face == 3) d = vec3(s, -1.0, -t);
    else if (face == 4) d = vec3(s, -t, 1.0);
    else d = vec3(-s, -t, -1.0);
    outColor = texture(samplerCube(tex, samp), d);
}
