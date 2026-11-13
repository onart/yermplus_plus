#version 450
// 툴 선택 윤곽 조각 셰이더: 가림 타깃(mask — 고른 것만 그린 R8, 1 = 고른 것)의 바깥 가장자리 push.params.x 픽셀에 색을 칠합니다.
// 가장자리를 만든 가림 픽셀이 모두 장에 가려졌으면(장 깊이가 가림 깊이보다 앞 — 역 Z 라 큼) 엷게(push.params.y 배 알파).
// 세 텍스처는 뷰포트와 같은 크기이고 행 차례도 같아(오프스크린 패스) 같은 픽셀 좌표로 읽습니다.
layout(push_constant) uniform Push {
    vec4 color;
    vec4 params;
} push;

layout(set = 0, binding = 0) uniform texture2D mask;
layout(set = 0, binding = 1) uniform texture2D maskDepth;
layout(set = 0, binding = 2) uniform texture2D sceneDepth;
layout(set = 0, binding = 3) uniform sampler pointSampler;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 size = textureSize(sampler2D(mask, pointSampler), 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (texelFetch(sampler2D(mask, pointSampler), p, 0).r > 0.5) { discard; }
    int r = int(push.params.x + 0.5);
    bool found = false;
    bool visible = false;
    for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
            ivec2 q = clamp(p + ivec2(dx, dy), ivec2(0), size - 1);
            if (texelFetch(sampler2D(mask, pointSampler), q, 0).r > 0.5) {
                found = true;
                float own = texelFetch(sampler2D(maskDepth, pointSampler), q, 0).r;
                float scene = texelFetch(sampler2D(sceneDepth, pointSampler), q, 0).r;
                if (scene <= own * 1.0005 + 1e-7) { visible = true; }
            }
        }
    }
    if (!found) { discard; }
    outColor = vec4(push.color.rgb, push.color.a * (visible ? 1.0 : push.params.y));
}
