#version 450
// mipgen 블록(spec-38 GB②): 밉 생성으로 채운 텍스처 다섯의 밉 1 ~ 끝을 텍셀 1:1 로 찍습니다(가장 가까운 점·명시 밉·텍셀 가운데).
// 띠 하나 = 한 텍스처(층·면)의 밉 1, 2, … 를 원점에서 왼쪽부터 이어 붙임(밉 m 크기 = max(밉 0 크기 >> m, 1)).
//   y 0~15   x 0     plain  2D RGBA8 32x32 밉 6
//            x 32    odd    2D RGBA8 13x7 밉 4(홀수 크기)
//            x 48/64 srgb   2D 배열 RGBA8_SRGB 16x16 층 0/1 밉 5(선형 값을 씀)
//            x 80/96 drawn  2D 배열 RGBA8 16x16 층 0/1 밉 5(밉 0 에 그린 뒤 TransferPass::generateMips)
//   y 16~31  x 16 f  cube   큐브 RGBA8 16x16 면 f 밉 5
//   그 밖    0
// 큐브 방향은 texturetarget_show.frag 와 같은 면 표(면 f 의 텍셀 (u, v)).
layout(set = 0, binding = 0) uniform texture2D plain;
layout(set = 0, binding = 1) uniform texture2D odd;
layout(set = 0, binding = 2) uniform texture2DArray srgb;
layout(set = 0, binding = 3) uniform texture2DArray drawn;
layout(set = 0, binding = 4) uniform textureCube cube;
layout(set = 0, binding = 5) uniform sampler samp;

layout(location = 0) out vec4 outColor;

/// p 가 원점 o 의 띠(밉 0 크기 size0, 밉 수 mips) 안이면 그 밉(1 ~)과 밉 안 텍셀 t, 크기 s. 아니면 0.
int stripMip(ivec2 p, ivec2 o, ivec2 size0, int mips, out ivec2 t, out ivec2 s) {
    int x = o.x;
    t = ivec2(0);
    s = ivec2(1);
    for (int m = 1; m < mips; ++m) {
        ivec2 sm = max(size0 >> m, ivec2(1));
        ivec2 q = p - ivec2(x, o.y);
        if (q.x >= 0 && q.y >= 0 && q.x < sm.x && q.y < sm.y) {
            t = q;
            s = sm;
            return m;
        }
        x += sm.x;
    }
    return 0;
}

vec3 faceDir(int face, vec2 uv) {
    float s = uv.x * 2.0 - 1.0, t = uv.y * 2.0 - 1.0;
    if (face == 0) return vec3(1.0, -t, -s);
    if (face == 1) return vec3(-1.0, -t, s);
    if (face == 2) return vec3(s, 1.0, t);
    if (face == 3) return vec3(s, -1.0, -t);
    if (face == 4) return vec3(s, -t, 1.0);
    return vec3(-s, -t, -1.0);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 t, s;
    int m;
    outColor = vec4(0.0);
    if (p.y < 16) {
        m = stripMip(p, ivec2(0, 0), ivec2(32), 6, t, s);
        if (m > 0) { outColor = textureLod(sampler2D(plain, samp), (vec2(t) + 0.5) / vec2(s), float(m)); return; }
        m = stripMip(p, ivec2(32, 0), ivec2(13, 7), 4, t, s);
        if (m > 0) { outColor = textureLod(sampler2D(odd, samp), (vec2(t) + 0.5) / vec2(s), float(m)); return; }
        for (int l = 0; l < 2; ++l) {
            m = stripMip(p, ivec2(48 + 16 * l, 0), ivec2(16), 5, t, s);
            if (m > 0) { outColor = textureLod(sampler2DArray(srgb, samp), vec3((vec2(t) + 0.5) / vec2(s), float(l)), float(m)); return; }
            m = stripMip(p, ivec2(80 + 16 * l, 0), ivec2(16), 5, t, s);
            if (m > 0) { outColor = textureLod(sampler2DArray(drawn, samp), vec3((vec2(t) + 0.5) / vec2(s), float(l)), float(m)); return; }
        }
    }
    else if (p.y < 32) {
        for (int f = 0; f < 6; ++f) {
            m = stripMip(p, ivec2(16 * f, 16), ivec2(16), 5, t, s);
            if (m > 0) { outColor = textureLod(samplerCube(cube, samp), faceDir(f, (vec2(t) + 0.5) / vec2(s)), float(m)); return; }
        }
    }
}
