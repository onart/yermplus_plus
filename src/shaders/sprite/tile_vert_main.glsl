// 빌트인 타일맵 정점 셰이더(scene/yr_tile_map.h). 인스턴스 하나가 칸 하나(u16 넷: 칸 x·y, 번호, 뒤집기 | 애니 표 번호 + 1 << 8)이고
// 널 메시의 정점 넷(TRIANGLE_STRIP)이 칸의 귀퉁이입니다. 지역 점 = 원점 + (칸 + 귀퉁이) × 칸 크기 — 이웃 칸이 같은 식이라 변이 비트로 같음.
// 뒤집기: 그림에 D → X → Y 차례 = 읽는 점에 X, Y, 그다음 D(맞바꿈). TileSet::cellUv 와 같은 식.
#include "view2d_layout.glsl"
#include "tile_material.glsl"

layout(location = 0) in uvec4 inCell;

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
#ifdef YR_MASK
layout(location = 2) out vec2 outWorld;   // 월드 점(마스크)
#endif

void main() {
    vec2 c = yrQuadCorner();
    uint tile = inCell.z;
    uint flags = inCell.w & 255u;
    uint slot = inCell.w >> 8;
    if (slot != 0u) {
        uint s = slot - 1u;
        tile = material.anim[s >> 2][s & 3u];
    }
    vec2 t = c;
    if ((flags & 1u) != 0u) { t.x = 1.0 - t.x; }
    if ((flags & 2u) != 0u) { t.y = 1.0 - t.y; }
    if ((flags & 4u) != 0u) { t = t.yx; }
    uint i = tile - 1u;
    uint cols = uint(material.atlas2.z + 0.5);
    uint row = i / cols;
    uint col = i - row * cols;
    vec2 uv0 = material.atlas.xy + vec2(float(col), float(row)) * material.atlas.zw;

    vec2 local = material.grid.zw + (vec2(inCell.xy) + c) * material.grid.xy;
    vec3 clip = view.viewProj * (instance.model * vec3(local, 1.0));
#ifdef YR_MASK
    outWorld = (instance.model * vec3(local, 1.0)).xy;
#endif
    outUV = uv0 + t * material.atlas2.xy;
    outColor = vec4(1.0);
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
