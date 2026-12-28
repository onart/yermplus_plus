#version 450
#extension GL_EXT_samplerless_texture_functions : require
// devicerevive 블록(spec-62 4단계): 16x16 텍스처 다섯을 x 0~79 에 나란히 그대로 찍습니다. 나머지 칸은 버립니다(스텐실 칸은 devicerevive_stencil.frag).
layout(set = 0, binding = 0) uniform texture2D resolved;
layout(set = 0, binding = 1) uniform texture2D shared0;
layout(set = 0, binding = 2) uniform texture2D target;
layout(set = 0, binding = 3) uniform texture2D chain;
layout(set = 0, binding = 4) uniform texture2D snapshot;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int cell = p.x / 16;
    ivec2 at = ivec2(p.x - cell * 16, p.y);
    if (cell == 0) { outColor = texelFetch(resolved, at, 0); }
    else if (cell == 1) { outColor = texelFetch(shared0, at, 0); }
    else if (cell == 2) { outColor = texelFetch(target, at, 0); }
    else if (cell == 3) { outColor = texelFetch(chain, at, 0); }
    else if (cell == 4) { outColor = texelFetch(snapshot, at, 0); }
    else { discard; }
}
