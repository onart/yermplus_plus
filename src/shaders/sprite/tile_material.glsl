// 빌트인 타일맵(scene/yr_tile_map.h)의 세트 2 선언. tile.vert·tile.frag 가 같이 씁니다(블록 꼴은 TileMaterial::Block 과 std140 으로 같음).
#include "yr_shader.glsl"
#if defined(YR_MASK) || defined(YR_LIT)
#include "mask.glsl"
#endif
#ifdef YR_LIT
#include "lit2d_fields.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform TileMaterial {
    vec4 color;
    vec4 grid;      // 칸 크기 xy, 원점 xy(지역)
    vec4 atlas;     // 첫 타일 왼쪽 위 uv xy, 한 칸 건너는 uv zw
    vec4 atlas2;    // 타일 uv 크기 xy, 열 수 z
    uvec4 anim[64]; // 애니 표 번호 s 의 지금 번호 = anim[s >> 2][s & 3]
#if defined(YR_MASK) || defined(YR_LIT)
    YR_MASK_FIELDS   // LIT 판은 마스크를 안 써도 칸을 둠
#endif
#ifdef YR_LIT
    YR_LIT2D_FIELDS
#endif
} material;
#ifdef YR_LIT
layout(set = 2, binding = 1) uniform texture2D tileTextures[4];   // 색, 법선, 높이, 스페큘러 아틀라스(같은 배치)
layout(set = 2, binding = 2) uniform sampler tileSampler;
#define colorTexture tileTextures[0]
#define colorSampler tileSampler
#elif defined(YR_MASK)
layout(set = 2, binding = 1) uniform texture2D tileTextures[2];   // 색, 마스크(타입당 바인딩 하나 — 배열)
layout(set = 2, binding = 2) uniform sampler tileSampler;          // 둘이 나눔(GL 은 샘플러 배열을 결합 샘플러로 못 옮김 — yr_mask2d.h "샘플러")
#define colorTexture tileTextures[0]
#define colorSampler tileSampler
#else
layout(set = 2, binding = 1) uniform texture2D colorTexture;
layout(set = 2, binding = 2) uniform sampler colorSampler;
#endif
