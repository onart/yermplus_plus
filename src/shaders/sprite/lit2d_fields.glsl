// 2D 빌트인 LIT 판의 머티리얼 블록 칸(lit2d.glsl — 정점·조각 둘 다 블록을 선언하는 tile_material.glsl 도 넣음).
#ifndef YR_LIT2D_FIELDS_GLSL_
#define YR_LIT2D_FIELDS_GLSL_
#define YR_LIT2D_FIELDS \
    vec4 litHeight;     /* 바닥 높이, 높이 텍스처 배율, 높이 텍스처 있음(1·0), 법선 텍스처 있음(1·0) */ \
    vec4 litSpecular;   /* 거칠기, 세기, 0, 0 (텍스처가 있으면 그 r·g 를 곱함) */
#endif
