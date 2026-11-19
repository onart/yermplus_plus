// 깊이 피라미드(DepthPyramid, yr_depth_pyramid.h, spec-09c RT4c) MIPS 꼴의 수준 k ≥ 1 본문: 같은 텍스처의 밉 k − 1(세트 0)을 저장 자리로 읽어
// (imageLoad) 밉 k(세트 1)에 모읍니다 — YR_DEPTH_PYRAMID_NEAREST 를 정의하면 가장 가까운 깊이(역 Z 라 최대, depth_pyramid_reduce_nearest.comp),
// 아니면 가장 먼 깊이(최소, depth_pyramid_reduce.comp). 텍셀 p 는 앞 밉의 2p ~ 2p + 1, 앞 밉의 축이 홀수면 마지막 열·행 텍셀이 2p + 2 까지 더
// 모읍니다(depth_pyramid_reduce_fragment.glsl 과 같은 규칙 — 두 꼴이 같은 값). 두 자리 모두 읽고 쓰기 r32f(D3D12 상태가 텍스처 통째).
// push.info: xy = 밉 k 크기, zw = 밉 k − 1 크기.
#ifdef YR_DEPTH_PYRAMID_NEAREST
#define YR_DEPTH_PYRAMID_REDUCE max
#else
#define YR_DEPTH_PYRAMID_REDUCE min
#endif

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0, r32f) uniform image2D source;
layout(set = 1, binding = 0, r32f) uniform image2D destination;
layout(push_constant) uniform Push { ivec4 info; } pc;

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= pc.info.x || p.y >= pc.info.y) { return; }
    ivec2 last = pc.info.zw - 1;
    ivec2 base = p * 2;
    int ex = (p.x == pc.info.x - 1 && (pc.info.z & 1) == 1) ? 2 : 1;
    int ey = (p.y == pc.info.y - 1 && (pc.info.w & 1) == 1) ? 2 : 1;
    float m = imageLoad(source, min(base, last)).r;
    for (int dy = 0; dy <= ey; ++dy) {
        for (int dx = 0; dx <= ex; ++dx) {
            m = YR_DEPTH_PYRAMID_REDUCE(m, imageLoad(source, min(base + ivec2(dx, dy), last)).r);
        }
    }
    imageStore(destination, p, vec4(m, 0.0, 0.0, 0.0));
}
