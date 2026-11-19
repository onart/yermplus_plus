#version 450
// ssr 블록의 history 무늬: 픽셀 번호((x + 0.5) / 256, (y + 0.5) / 144, 0.25, 1) — FragCoord 행. 쌍선형으로 읽어도 자리가 그대로 나옵니다(선형).
layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(gl_FragCoord.x / 256.0, gl_FragCoord.y / 144.0, 0.25, 1.0);
}
