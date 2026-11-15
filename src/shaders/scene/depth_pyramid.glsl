// 깊이 피라미드(DepthPyramid, yr_depth_pyramid.h, spec-09c RT4c)를 읽는 계약. 읽는 셰이더는 꼴마다 판을 하나씩 굽습니다:
//   YR_DEPTH_PYRAMID_ATLAS 정의  ATLAS 꼴(GLES3·WebGL2): 아틀라스 하나, 수준 0 은 (0, 0), 수준 k ≥ 1 은 x = 원본 너비, y = 수준 1 ~ k − 1
//                                높이의 합(DepthPyramid::levelRect 와 같은 셈).
//   정의 없음                    MIPS 꼴: 밉 텍스처, 수준 = 밉.
// yrDepthPyramidLoad(텍스처, 샘플러, 텍셀, 수준, 원본 크기) → 그 수준 텍셀의 가장 먼 깊이(역 Z 저장 깊이, 먼 면 0). 텍셀은 그 수준 크기 안이어야
// 합니다(밖은 정해지지 않음 — 아틀라스는 옆 수준을 읽음). 샘플러는 점 샘플러(texelFetch 라 걸러지지 않음). 텍스처·샘플러를 함수 인자로
// 넘기지 않으려고 매크로입니다.
#ifndef YR_DEPTH_PYRAMID_GLSL_
#define YR_DEPTH_PYRAMID_GLSL_

#ifdef YR_DEPTH_PYRAMID_ATLAS
ivec2 yrDepthPyramidTexel(ivec2 texel, int level, ivec2 baseSize) {
    if (level == 0) { return texel; }
    ivec2 s = max(baseSize >> 1, ivec2(1));
    int y = 0;
    for (int i = 1; i < level; ++i) {
        y += s.y;
        s = max(s >> 1, ivec2(1));
    }
    return texel + ivec2(baseSize.x, y);
}
#define yrDepthPyramidLoad(tex, smp, texel, level, baseSize) texelFetch(sampler2D(tex, smp), yrDepthPyramidTexel(texel, level, baseSize), 0).r
#else
#define yrDepthPyramidLoad(tex, smp, texel, level, baseSize) texelFetch(sampler2D(tex, smp), texel, level).r
#endif

#endif
