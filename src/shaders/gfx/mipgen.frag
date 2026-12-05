#version 450
#extension GL_EXT_samplerless_texture_functions : require
// 밉 생성 그리기 길(spec-38 GB② — D3D12·WebGPU): 원본은 윗 밉 하나·층 하나의 2D 배열 뷰(층 1 — 2D·큐브·배열 모두 같은 뷰 꼴),
// 결과 밉의 픽셀마다 2×2 박스. 홀수 크기는 가장자리 텍셀을 다시 씁니다(밉 m+1 = max(1, n >> 1) 이라 마지막 행·열이 남음).
// sRGB 는 뷰가 풀고 타깃이 다시 감습니다(선형 평균). 정점은 msaa_resolve.vert(전체 화면 삼각형), 픽셀은 gl_FragCoord 로 고르므로
// 행 순서·클립 규약과 무관합니다.
layout(set = 0, binding = 0) uniform texture2DArray src;
layout(location = 0) out vec4 outColor;

void main() {
    const ivec2 last = textureSize(src, 0).xy - 1;
    const ivec2 p = ivec2(gl_FragCoord.xy) * 2;
    outColor = 0.25 * (texelFetch(src, ivec3(min(p, last), 0), 0) + texelFetch(src, ivec3(min(p + ivec2(1, 0), last), 0), 0)
        + texelFetch(src, ivec3(min(p + ivec2(0, 1), last), 0), 0) + texelFetch(src, ivec3(min(p + ivec2(1, 1), last), 0), 0));
}
