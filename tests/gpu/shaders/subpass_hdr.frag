#version 450
// subpass 블록의 HDR 장면: 픽셀마다 다른 값(정수 해시) × 6 이라 1 을 넘습니다(RGBA16F 에 씀).
layout(location = 0) out vec4 hdr;

void main() {
    uint x = uint(gl_FragCoord.x), y = uint(gl_FragCoord.y);
    uint r = (x * 7u + y * 13u) & 255u;
    uint g = (x ^ (y * 3u)) & 255u;
    uint b = ((x >> 2u) * 29u + (y >> 1u) * 5u) & 255u;
    hdr = vec4(vec3(float(r), float(g), float(b)) / 255.0 * 6.0, 1.0);
}
