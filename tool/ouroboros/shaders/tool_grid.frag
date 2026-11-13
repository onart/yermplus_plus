#version 450
// 툴 격자 조각 셰이더: 작은 칸(place.w)과 큰 칸(× 10) 선, x 축(z = 0) 빨강·z 축(x = 0) 파랑, 카메라에서 멀어지면 흐림.
// 장 깊이(세트 0 의 sceneDepth — 주 패스의 깊이 타깃, 역 Z)보다 뒤인 조각은 버립니다(겹그리기 패스에는 깊이 타깃이 없음).
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 place;
    vec4 camera;
    vec4 color;
} push;

layout(set = 0, binding = 0) uniform texture2D sceneDepth;
layout(set = 0, binding = 1) uniform sampler pointSampler;

layout(location = 0) in vec3 inWorld;
layout(location = 0) out vec4 outColor;

float gridLines(vec2 p, float cell) {
    vec2 g = p / cell;
    vec2 d = max(fwidth(g), vec2(1e-6));
    vec2 a = abs(fract(g - 0.5) - 0.5) / d;
    return 1.0 - min(min(a.x, a.y), 1.0);
}

void main() {
    float scene = texelFetch(sampler2D(sceneDepth, pointSampler), ivec2(gl_FragCoord.xy), 0).r;
    // 장이 격자보다 앞이면 버림. 격자 평면 위의 바닥(같은 깊이)에서는 격자가 보이도록 상대 0.1% 의 여유를 둡니다(같은 깊이 견줌은
    // 백엔드마다 반올림이 달라 깜빡임).
    if (scene > gl_FragCoord.z * 1.001 + 1e-7) { discard; }
    float cell = push.place.w;
    float minor = gridLines(inWorld.xz, cell);
    float major = gridLines(inWorld.xz, cell * 10.0);
    float dist = length(inWorld - push.camera.xyz);
    float fade = 1.0 - smoothstep(push.camera.w * 0.4, push.camera.w, dist);
    vec3 c = push.color.rgb;
    float a = max(minor * 0.45, major * 0.9);
    vec2 w = max(fwidth(inWorld.xz), vec2(1e-6));
    if (abs(inWorld.z) < w.y) {
        c = vec3(0.86, 0.26, 0.24);
        a = 1.0;
    }
    if (abs(inWorld.x) < w.x) {
        c = vec3(0.27, 0.45, 0.90);
        a = 1.0;
    }
    a *= push.color.a * fade;
    if (a <= 0.002) { discard; }
    outColor = vec4(c, a);
}
