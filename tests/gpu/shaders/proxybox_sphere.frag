#version 450
// proxybox 블록의 절차적 항목(SceneGeometryKind::PROCEDURAL_AABB): 윗단이 준 대리 상자를 래스터하고, 픽셀 광선(yrPixelRay)이 지역 원점의
// 구(반지름 instance.user.w, 월드 배율 1)와 만나는 점의 깊이를 씁니다(yrWorldToDepth). 실제 표면은 상자 앞면보다 멀어 역 Z 에서 깊이 값이
// 작아지므로 보수적 깊이 depth_less 입니다(spec-09a RT0 결정 3·4: HLSL 은 SV_Position 에 noperspective centroid, ESSL·WGSL 은 표시를 지움).
// 만나지 않으면 버립니다. 색은 instance.user.rgb.
#include "light_layout.glsl"
#include "view_ray.glsl"

layout(depth_less) out float gl_FragDepth;
layout(location = 0) in vec3 inWorld;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 o, dir;
    yrPixelRay(gl_FragCoord.xy, o, dir);
    vec3 center = instance.model[3].xyz;
    float r = instance.user.w;
    vec3 oc = o - center;
    float b = dot(oc, dir);
    float c = dot(oc, oc) - r * r;
    float h = b * b - c;
    if (h < 0.0) { discard; }
    float t = -b - sqrt(h);
    if (t < 0.0) { discard; }
    float d = yrWorldToDepth(o + dir * t);
    gl_FragDepth = min(d, gl_FragCoord.z);
    outColor = vec4(instance.user.rgb, 1.0);
}
