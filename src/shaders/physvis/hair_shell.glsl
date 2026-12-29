// 외곽선이 될 굵힌 띠의 색(HairOutline::SHELL).
#include "hair_view.glsl"

layout(location = 0) in vec4 vLine;
layout(location = 0) out vec4 outColor;

void main() {
#if HAIR_SIDE
    if (pc.draw.w == 1u ? vLine.w <= 1e-4 : vLine.w > 1e-4) { discard; }
#endif
    outColor = vec4(encode(vLine.xyz), 1.0);
}
