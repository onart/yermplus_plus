#version 450
// 접촉 그림자 패스(ContactShadow, yr_contact_shadow.h 머리말 "걷기"). 전체 해상도 RGBA8_UNORM 에 채널마다 빛 하나의 가시성(0·1)을 씁니다. 채널은
// 빛 블록 spot.w 윗비트(칸 수 + 8 × (채널 + 1), yr_scene.h 머리말 "접촉") — 채널을 받지 않은 마스크 채널은 1.
#include "contact_shadow_layout.glsl"

layout(push_constant) uniform Push {
    vec4 params;   // 정점 셰이더와 서명을 맞춤(모두 0 — 쓰지 않음)
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 1) uniform texture2D depthTexture;    // 역 Z — texelFetch 만
#pragma yr_depth_load(0, 1)
layout(set = 0, binding = 2) uniform texture2D normalTexture;
layout(set = 0, binding = 3) uniform sampler pointSampler;
layout(location = 0) out vec4 outVisibility;

void main() {
    ivec2 size = textureSize(sampler2D(depthTexture, pointSampler), 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 visibility = vec4(1.0);
    float depth = texelFetch(sampler2D(depthTexture, pointSampler), p, 0).r;
    if (depth <= 0.0) {   // 먼 면: 그린 것 없음
        outVisibility = visibility;
        return;
    }
    float len = contactParams.values.x;
    float thickness = contactParams.values.y;
    float offset = contactParams.values.z;
    uint steps = contactParams.flags.x;
    vec3 P = yrDepthToWorld(vec2(p) + 0.5, depth);
    vec4 e = texelFetch(sampler2D(normalTexture, pointSampler), p, 0);
    vec3 n;
    if (contactParams.flags.y == 0u) {   // 팔면체 [-1, 1]²(lit_depth_normal.frag)
        n = vec3(e.xy, 1.0 - abs(e.x) - abs(e.y));
        if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0); }
        n = normalize(n);
    }
    else {
        n = yrGBufferDecodeNormal(e.rgb);
    }
    vec4 k = view.pixelToNdc;
    uint count = min(view.counts.x, uint(YR_CONTACT_LIGHT_MAX));
    for (uint i = 0u; i < count; ++i) {
        int channel = (int(view.lights[i].spot.w + 0.5) >> 3) - 1;
        if (channel < 0 || channel > 3) { continue; }
        vec3 l;
        float walk = len;
        if (int(view.lights[i].directionType.w + 0.5) == YR_CONTACT_LIGHT_DIRECTIONAL) {
            l = -view.lights[i].directionType.xyz;
        }
        else {
            vec3 toLight = view.lights[i].positionRange.xyz - P;
            float reach = length(toLight);
            l = toLight / max(reach, 1e-6);
            walk = min(len, reach);
        }
        if (dot(n, l) <= 0.0) { continue; }   // 뒷면: 그림자 맵·n · l 이 이미 0
        vec3 S = P + n * offset;
        float v = 1.0;
        for (uint j = 1u; j <= steps; ++j) {
            vec3 Q = S + l * (walk * float(j) / float(steps));
            vec4 c = view.viewProj * vec4(Q, 1.0);
            if (!(c.w > 0.0)) { break; }   // 카메라 뒤
            vec2 ndc = c.xy / c.w;
            vec2 pixel = vec2((ndc.x + 1.0) / k.x, (ndc.y + sign(k.y)) / k.y);   // yrDepthToWorld 의 거꾸로(view_ray.glsl "규약")
            if (pixel.x < 0.0 || pixel.y < 0.0 || pixel.x >= float(size.x) || pixel.y >= float(size.y)) { break; }   // 화면 밖: 열림
            ivec2 q = ivec2(pixel);
            if (q.x == p.x && q.y == p.y) { continue; }   // 제 픽셀
            float sceneDepth = texelFetch(sampler2D(depthTexture, pointSampler), q, 0).r;
            if (sceneDepth <= 0.0) { continue; }           // 먼 면
            float zScene = (view.view * vec4(yrDepthToWorld(vec2(q) + 0.5, sceneDepth), 1.0)).z;
            float zSample = (view.view * vec4(Q, 1.0)).z;
            float gap = zSample - zScene;
            if (gap > 0.0 && gap < thickness) {   // 면 뒤로 두께 안: 가림
                v = 0.0;
                break;
            }
        }
        if (channel == 0) { visibility.r = v; }
        else if (channel == 1) { visibility.g = v; }
        else if (channel == 2) { visibility.b = v; }
        else { visibility.a = v; }
    }
    outVisibility = visibility;
}
