// 깊이 피라미드(DepthPyramid, yr_depth_pyramid.h, spec-09c RT4c) ATLAS 꼴(GLES3·WebGL2)의 수준 k ≥ 1 본문: 앞 수준(수준 1 이면 원본 깊이, 아니면
// 앞 수준 타깃)을 읽어 이 수준 타깃(R32F, 이 수준 크기)에 모읍니다 — YR_DEPTH_PYRAMID_NEAREST 면 가장 가까운 깊이(역 Z 라 최대), 아니면 가장
// 먼 깊이(최소). 규칙은 depth_pyramid_reduce_compute.glsl 과 같음.
// 정점은 tonemap.vert(전체 화면 삼각형). push 는 정점 셰이더와 같은 블록이어야 해서(GLES 는 push 를 유니폼 블록으로 흉내 내 두 단계의 꼴이 같아야
// 링크됨) params 하나이고 모두 0(뒤집기·회전 없음). 앞 수준 크기는 textureSize, 이 수준 크기는 그 반(축마다 max(1, 앞 >> 1))입니다.
#ifdef YR_DEPTH_PYRAMID_NEAREST
#define YR_DEPTH_PYRAMID_REDUCE max
#else
#define YR_DEPTH_PYRAMID_REDUCE min
#endif

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D sourceDepth;
#pragma yr_depth_load(0, 0)
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) out vec4 outDepth;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 previous = textureSize(sampler2D(sourceDepth, pointSampler), 0);
    ivec2 size = max(previous >> 1, ivec2(1));
    ivec2 last = previous - 1;
    ivec2 base = p * 2;
    int ex = (p.x == size.x - 1 && (previous.x & 1) == 1) ? 2 : 1;
    int ey = (p.y == size.y - 1 && (previous.y & 1) == 1) ? 2 : 1;
    float m = texelFetch(sampler2D(sourceDepth, pointSampler), min(base, last), 0).r;
    for (int dy = 0; dy <= ey; ++dy) {
        for (int dx = 0; dx <= ex; ++dx) {
            m = YR_DEPTH_PYRAMID_REDUCE(m, texelFetch(sampler2D(sourceDepth, pointSampler), min(base + ivec2(dx, dy), last), 0).r);
        }
    }
    outDepth = vec4(m, 0.0, 0.0, 0.0);
}
