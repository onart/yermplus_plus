// SSR 1 단계 걷기 본문(ScreenSpaceReflection, yr_screen_reflection.h 머리말 "걷기"). ssr_trace.frag(MIPS)·ssr_trace_atlas.frag(ATLAS —
// YR_DEPTH_PYRAMID_ATLAS)가 넣습니다. 반 해상도 RGBA16_FLOAT 에 rgb = 믿음을 곱한 반사색, a = 믿음.
// push.params: x = 가장자리 폭(비율), z = 두께(월드), w = (걸음 − 1) | G 버퍼 꼴 256 | 모션 GB 512 | 수준 수 << 10(5 비트) | 문턱 올림 × 511 << 15.
#include "ssr_layout.glsl"
#include "depth_pyramid.glsl"

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D pyramidTexture;   // NEAREST 피라미드(R32F) — texelFetch 만
layout(set = 0, binding = 1) uniform texture2D surfaceTexture;
layout(set = 0, binding = 2) uniform texture2D motionTexture;
layout(set = 0, binding = 3) uniform texture2D historyTexture;   // 지난 프레임 HDR
layout(set = 0, binding = 4) uniform sampler pointSampler;
layout(set = 0, binding = 5) uniform sampler linearSampler;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 size = textureSize(sampler2D(surfaceTexture, pointSampler), 0);
    ivec2 pt = ivec2(gl_FragCoord.xy);
    ivec2 lp = min(pt * 2 + 1, size - 1);
    outColor = vec4(0.0);
    float d = texelFetch(sampler2D(pyramidTexture, pointSampler), lp, 0).r;   // 수준 0 은 두 꼴 모두 (0, 0) 자리
    if (d <= 0.0) { return; }
    uint code = uint(push.params.w + 0.5);
    uint steps = (code & 255u) + 1u;
    bool gbuffer = (code & 256u) != 0u;
    bool motionGB = (code & 512u) != 0u;
    int levels = int((code >> 10u) & 31u);
    float cutoff = float(code >> 15u) / 511.0;
    vec4 s = yrSsrSurface(texelFetch(sampler2D(surfaceTexture, pointSampler), lp, 0), gbuffer);
    if (s.w >= cutoff) { return; }
    vec3 n = s.xyz;
    vec2 center = vec2(lp) + 0.5;
    vec3 P = yrDepthToWorld(center, d);
    vec3 I = P - yrDepthToWorld(center, 1.0);
    float il = length(I);
    if (!(il > 1e-6)) { return; }
    I /= il;
    if (dot(I, n) >= 0.0) { return; }   // 뒷면
    vec3 R = reflect(I, n);
    // 한 픽셀 폭만큼 법선 쪽으로 띄움(자기 면을 픽셀 가운데 깊이와 견줄 때의 반 픽셀 차를 넘음)
    float pixelWorld = length(yrDepthToWorld(center + vec2(1.0, 0.0), d) - P);
    vec3 P0 = P + n * pixelWorld;
    vec4 c0 = view.viewProj * vec4(P0, 1.0);
    vec4 cr = view.viewProj * vec4(R, 0.0);
    if (!(c0.w > 0.0)) { return; }
    float L = 1000.0 * max(c0.w, 1.0);
    if (cr.w < 0.0) { L = min(L, 0.9 * c0.w / -cr.w); }   // 카메라 쪽: w 가 처음의 0.1 배가 되기 전에 끊음
    vec3 S0 = yrSsrClipToScreen(c0);
    vec3 D = yrSsrClipToScreen(c0 + cr * L) - S0;
    float len = length(D.xy);
    if (!(len >= 1.0)) { return; }
    if (S0.x < 0.0 || S0.y < 0.0 || S0.x >= float(size.x) || S0.y >= float(size.y)) { return; }
    // 선분을 화면·깊이 0~1 안으로
    float sEnd = 1.0;
    if (D.x > 0.0) { sEnd = min(sEnd, (float(size.x) - S0.x) / D.x); } else if (D.x < 0.0) { sEnd = min(sEnd, -S0.x / D.x); }
    if (D.y > 0.0) { sEnd = min(sEnd, (float(size.y) - S0.y) / D.y); } else if (D.y < 0.0) { sEnd = min(sEnd, -S0.y / D.y); }
    if (D.z > 0.0) { sEnd = min(sEnd, (1.0 - S0.z) / D.z); } else if (D.z < 0.0) { sEnd = min(sEnd, -S0.z / D.z); }
    float nudge = 0.01 / len;
    float thickness = push.params.z;
    // 처음 픽셀(띄운 점의 픽셀)은 건너뜀
    float sx0 = D.x > 0.0 ? (floor(S0.x) + 1.0 - S0.x) / D.x : (D.x < 0.0 ? (floor(S0.x) - S0.x) / D.x : 1e30);
    float sy0 = D.y > 0.0 ? (floor(S0.y) + 1.0 - S0.y) / D.y : (D.y < 0.0 ? (floor(S0.y) - S0.y) / D.y : 1e30);
    float t = min(sx0, sy0) + nudge;
    int level = 0;
    bool hit = false;
    ivec2 hitPixel = ivec2(0);
    for (uint i = 0u; i < steps && t < sEnd; ++i) {
        vec3 pos = S0 + D * t;
        ivec2 ls = max(size >> level, ivec2(1));
        ivec2 cell = min(ivec2(floor(pos.xy)) >> level, ls - 1);
        int cs = 1 << level;
        vec2 lo = vec2(cell * cs);
        vec2 hi = vec2(cell.x == ls.x - 1 ? size.x : (cell.x + 1) * cs, cell.y == ls.y - 1 ? size.y : (cell.y + 1) * cs);
        float sx = D.x > 0.0 ? (hi.x - S0.x) / D.x : (D.x < 0.0 ? (lo.x - S0.x) / D.x : 1e30);
        float sy = D.y > 0.0 ? (hi.y - S0.y) / D.y : (D.y < 0.0 ? (lo.y - S0.y) / D.y : 1e30);
        float tExit = min(min(sx, sy), sEnd);
        float zIn = S0.z + D.z * t, zOut = S0.z + D.z * tExit;
        float nearest = yrDepthPyramidLoad(pyramidTexture, pointSampler, cell, level, size);
        if (min(zIn, zOut) > nearest) {   // 칸의 모든 면보다 앞: 칸을 나가며 한 수준 올림
            t = tExit + nudge;
            level = min(level + 1, levels - 1);
            continue;
        }
        if (level > 0) {   // 칸 안에서 면과 만날 수 있음: 한 수준 내림
            --level;
            continue;
        }
        // 수준 0: 건넘이거나 두께 안이고, 그 면이 광선을 마주하면 맞음
        bool candidate = zIn >= nearest;
        if (!candidate) {
            vec3 rayWorld = yrDepthToWorld(pos.xy, zIn);
            vec3 surfaceWorld = yrDepthToWorld(vec2(cell) + 0.5, nearest);
            float gap = (view.view * vec4(rayWorld, 1.0)).z - (view.view * vec4(surfaceWorld, 1.0)).z;
            candidate = gap <= thickness;
        }
        if (candidate && nearest > 0.0) {
            vec3 hn = yrSsrSurface(texelFetch(sampler2D(surfaceTexture, pointSampler), cell, 0), gbuffer).xyz;
            if (dot(R, hn) < 0.0) {
                hit = true;
                hitPixel = cell;
                break;
            }
        }
        t = tExit + nudge;
    }
    if (!hit) { return; }
    vec4 mm = texelFetch(sampler2D(motionTexture, pointSampler), hitPixel, 0);
    vec2 prev = vec2(hitPixel) + 0.5 + (motionGB ? mm.yz : mm.xy);
    vec2 uv = prev / vec2(size);
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) { return; }
    float edge = min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y));
    float confidence = clamp(edge / push.params.x, 0.0, 1.0);
    vec3 color = textureLod(sampler2D(historyTexture, linearSampler), uv, 0.0).rgb;
    outColor = vec4(color * confidence, confidence);
}
