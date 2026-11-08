#version 450
// viewray 블록의 래스터 절반(spec-09a RT1 §3-7): 이 패스의 실제 클립 규약에서 FragCoord·저장 깊이로 복원한 월드(yrDepthToWorld)와
// 보간한 월드, 보간한 월드의 저장 깊이(yrWorldToDepth)와 FragCoord.z, 픽셀 광선(yrPixelRay)과 보간한 월드의 거리, 지난 viewProj 를 견줍니다.
// 출력(RGBA8): 성분마다 0.5 × 오차 / 허용치(1 로 자름) — 127 이하면 허용치 안. A = 1 − 0.375 × min(0.5 × 지난 행렬 오차 / 허용치, 1)
// (0.625~1 이라 배경 A = 0 과 겹치지 않음, 허용치에서 207).
// instance.user.xyz = 이번 보기 갱신에서 카메라가 옮긴 양 δ(평행 이동만): prevViewProj · w = viewProj · (w + δ) 여야 합니다.
#include "light_layout.glsl"
#include "view_ray.glsl"

layout(location = 0) in vec3 inWorld;
layout(location = 0) out vec4 outColor;

void main() {
    float dist = length(inWorld - view.cameraPosition.xyz);
    float tolWorld = 2e-4 * dist;
    vec3 w = yrDepthToWorld(gl_FragCoord.xy, gl_FragCoord.z);
    float eWorld = length(w - inWorld) / tolWorld;
    float d = yrWorldToDepth(inWorld);
    float eDepth = abs(d - gl_FragCoord.z) / (1e-6 + 2e-4 * gl_FragCoord.z);
    vec3 o, dir;
    yrPixelRay(gl_FragCoord.xy, o, dir);
    vec3 q = inWorld - o;
    float eRay = length(q - dir * dot(q, dir)) / tolWorld;
    vec4 cp = view.prevViewProj * vec4(inWorld, 1.0);
    vec4 ce = view.viewProj * vec4(inWorld + instance.user.xyz, 1.0);
    float ePrev = length(cp.xyz / cp.w - ce.xyz / ce.w) / 1e-4;
    outColor = vec4(clamp(0.5 * eWorld, 0.0, 1.0), clamp(0.5 * eDepth, 0.0, 1.0), clamp(0.5 * eRay, 0.0, 1.0),
                    1.0 - 0.375 * clamp(0.5 * ePrev, 0.0, 1.0));
}
