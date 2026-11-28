#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// dispatchindirect 블록(spec-34 IBa)의 판 보이기: 칸 64 × 64 판을 왼쪽 위 256 × 256 픽셀(칸 하나 4 × 4)에. 표시 m 이 있으면 (m × 12 / 255, 0, 1),
// 없으면 검정. 바이트로 정확한 값(m × 12 ≤ 255).
layout(set = 0, binding = 0, std430) readonly buffer Marks { uint v[]; } marks;

layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) / 4;
    color = vec4(0.0, 0.0, 0.0, 1.0);
    if (p.x < 64 && p.y < 64) {
        uint m = marks.v[p.y * 64 + p.x];
        if (m != 0u) { color = vec4(float(m * 12u) / 255.0, 0.0, 1.0, 1.0); }
    }
}
