#version 450
// texupdate 블록(spec-38 GB③): 부분 갱신한 텍스처들을 텍셀 1:1 로 찍습니다(가장 가까운 점, 큐브는 면 f 의 텍셀 가운데 방향).
//   y 0~31   x 0    plain   2D RGBA8 32x32 밉 0          x 32   plain 밉 1(16x16)
//            x 48   arr     2D 배열 16x16 층 1           x 64   arr 층 2
//            x 80   cube    면 3                          x 96   cube 면 2
//            x 112  vol     3D 8x8x4 밉 0 z 2             x 120  vol 밉 0 z 1
//            x 128  vol     밉 1(4x4x2) z 1               x 132  vol 밉 1 z 0
//            x 136  bgra    BGRA8 8x8
//            x 144  bc      BC4(없으면 R8) 12x12 밉 0 — (r, 0, 0, 1)    x 156  bc 밉 1(6x6)
//   y 32~47  x 0    target  renderTarget 16x16            x 16   snapA        x 32   snapB
//            x 48   stream  32x16                         x 80   gm 밉 0 16x16
//            x 96   gm 밉 1(8x8), x 104 밉 2(4x4), x 108 밉 3(2x2), x 110 밉 4(1x1)
//   그 밖    0
layout(set = 0, binding = 0) uniform texture2D plain;
layout(set = 0, binding = 1) uniform texture2DArray arr;
layout(set = 0, binding = 2) uniform textureCube cube;
layout(set = 0, binding = 3) uniform texture3D vol;
layout(set = 0, binding = 4) uniform texture2D bgra;
layout(set = 0, binding = 5) uniform texture2D bc;
layout(set = 0, binding = 6) uniform texture2D target;
layout(set = 0, binding = 7) uniform texture2D snapA;
layout(set = 0, binding = 8) uniform texture2D snapB;
layout(set = 0, binding = 9) uniform texture2D stream;
layout(set = 0, binding = 10) uniform texture2D gm;
layout(set = 0, binding = 11) uniform sampler samp;

layout(location = 0) out vec4 outColor;

bool tile(ivec2 p, int ox, int oy, int w, int h, out ivec2 q) {
    q = p - ivec2(ox, oy);
    return q.x >= 0 && q.y >= 0 && q.x < w && q.y < h;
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
    ivec2 q;
    outColor = vec4(0.0);
    if (tile(p, 0, 0, 32, 32, q)) outColor = texelFetch(sampler2D(plain, samp), q, 0);
    else if (tile(p, 32, 0, 16, 16, q)) outColor = texelFetch(sampler2D(plain, samp), q, 1);
    else if (tile(p, 48, 0, 16, 16, q)) outColor = texelFetch(sampler2DArray(arr, samp), ivec3(q, 1), 0);
    else if (tile(p, 64, 0, 16, 16, q)) outColor = texelFetch(sampler2DArray(arr, samp), ivec3(q, 2), 0);
    else if (tile(p, 80, 0, 16, 16, q)) outColor = textureLod(samplerCube(cube, samp), faceDir(3, (vec2(q) + 0.5) / 16.0), 0.0);
    else if (tile(p, 96, 0, 16, 16, q)) outColor = textureLod(samplerCube(cube, samp), faceDir(2, (vec2(q) + 0.5) / 16.0), 0.0);
    else if (tile(p, 112, 0, 8, 8, q)) outColor = texelFetch(sampler3D(vol, samp), ivec3(q, 2), 0);
    else if (tile(p, 120, 0, 8, 8, q)) outColor = texelFetch(sampler3D(vol, samp), ivec3(q, 1), 0);
    else if (tile(p, 128, 0, 4, 4, q)) outColor = texelFetch(sampler3D(vol, samp), ivec3(q, 1), 1);
    else if (tile(p, 132, 0, 4, 4, q)) outColor = texelFetch(sampler3D(vol, samp), ivec3(q, 0), 1);
    else if (tile(p, 136, 0, 8, 8, q)) outColor = texelFetch(sampler2D(bgra, samp), q, 0);
    else if (tile(p, 144, 0, 12, 12, q)) outColor = vec4(texelFetch(sampler2D(bc, samp), q, 0).r, 0.0, 0.0, 1.0);
    else if (tile(p, 156, 0, 6, 6, q)) outColor = vec4(texelFetch(sampler2D(bc, samp), q, 1).r, 0.0, 0.0, 1.0);
    else if (tile(p, 0, 32, 16, 16, q)) outColor = texelFetch(sampler2D(target, samp), q, 0);
    else if (tile(p, 16, 32, 16, 16, q)) outColor = texelFetch(sampler2D(snapA, samp), q, 0);
    else if (tile(p, 32, 32, 16, 16, q)) outColor = texelFetch(sampler2D(snapB, samp), q, 0);
    else if (tile(p, 48, 32, 32, 16, q)) outColor = texelFetch(sampler2D(stream, samp), q, 0);
    else if (tile(p, 80, 32, 16, 16, q)) outColor = texelFetch(sampler2D(gm, samp), q, 0);
    else if (tile(p, 96, 32, 8, 8, q)) outColor = texelFetch(sampler2D(gm, samp), q, 1);
    else if (tile(p, 104, 32, 4, 4, q)) outColor = texelFetch(sampler2D(gm, samp), q, 2);
    else if (tile(p, 108, 32, 2, 2, q)) outColor = texelFetch(sampler2D(gm, samp), q, 3);
    else if (tile(p, 110, 32, 1, 1, q)) outColor = texelFetch(sampler2D(gm, samp), q, 4);
}
