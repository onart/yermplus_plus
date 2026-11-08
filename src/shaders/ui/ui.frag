#version 450
// UI 렌더러 조각 셰이더: 종류(색 × 텍스처 / 비트맵 덮임 / SDF)를 인스턴스마다 고르고, 클립 좌표가 0~1 밖이면 버립니다.
// 샘플링 uv 는 정점 셰이더가 준 상자로 묶습니다(ui.vert 머리말).
// 클립 경계는 화면 픽셀 한 폭으로 넘깁니다(fwidth). 픽셀에 맞춘 축 정렬 클립이면 픽셀 중심이 경계에서 반 픽셀이라 덮임이 0 이나 1 입니다.
// 클립이 없는 항목은 클립 좌표가 늘 (0.5, 0.5) 라 기울기가 0 이고 덮임 1 입니다.
// 글자 계산은 sprite/glyph_bitmap.frag·glyph_sdf.frag 와 같습니다(SDF 는 경계 값에서 화면 픽셀 한 폭).
layout(set = 0, binding = 0) uniform texture2D uiTexture;
layout(set = 0, binding = 1) uniform sampler uiSampler;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;
layout(location = 2) in vec2 clip;
layout(location = 3) in vec2 params;
layout(location = 4) in vec4 uvBox;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 t = texture(sampler2D(uiTexture, uiSampler), clamp(uv, uvBox.xy, uvBox.zw));
    // 기울기는 갈래 밖에서(갈래 안의 fwidth 는 정의되지 않음).
    float w = max(fwidth(t.r), 1e-5);
    vec2 cw = max(fwidth(clip), vec2(1e-6));
    vec2 cc = clamp(min(clip, 1.0 - clip) / cw + 0.5, 0.0, 1.0);
    vec4 c;
    if (params.x < 0.5) {
        c = t * color;
    }
    else {
        float coverage = params.x < 1.5 ? t.r : clamp((t.r - params.y) / w + 0.5, 0.0, 1.0);
        c = vec4(color.rgb, color.a * coverage);
    }
    outColor = vec4(c.rgb, c.a * cc.x * cc.y);
}
