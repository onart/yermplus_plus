#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 다발 번호(HairLines): rg = 번호 16 비트, b = 덮개의 뒤인가(0.5) + 선을 긋는 자리인가(0.25 — 다발이 아직 모이지 않은 뿌리에는 긋지 않음), a = 머리카락이 있음.
layout(location = 0) in vec3 vId;
layout(location = 0) out vec4 outId;

void main() {
    float id = floor(clamp(vId.x, 0.0, 1.0) * 65535.0 + 0.5), high = floor(id / 256.0);
    outId = vec4(high / 255.0, (id - high * 256.0) / 255.0, (vId.y > 1e-4 ? 0.5 : 0.0) + (vId.z > 0.12 ? 0.25 : 0.0), 1.0);
}
