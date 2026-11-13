#version 450
#extension GL_EXT_samplerless_texture_functions : require
// storagearray 블록(spec-04r G10a)의 찍는 패스: 컴퓨트가 쓴 저장 텍스처를 다른 노드에서 텍스처 통째(모든 밉·층)로 읽어 칸에 옮깁니다.
//   위 192 행  2D 배열: 열 = 밉 0~3(64 픽셀씩), 행 = 층 0~2(64 픽셀씩), 칸 안 픽셀 q 는 그 밉의 텍셀 q >> 밉.
//   아래 64 행 밉 사슬: 열 = 밉 0~6(64 픽셀씩), r 만.
layout(set = 0, binding = 0) uniform texture2DArray layers;
layout(set = 0, binding = 1) uniform texture2D chain;
layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int m = p.x / 64;
    color = vec4(0.0);
    if (p.y < 192) {
        if (m < 4) { color = texelFetch(layers, ivec3((p % 64) >> m, p.y / 64), m); }
    }
    else if (p.y < 256 && m < 7) {
        color = vec4(texelFetch(chain, ivec2(p.x % 64, p.y - 192) >> m, m).r, 0.0, 0.0, 1.0);
    }
}
