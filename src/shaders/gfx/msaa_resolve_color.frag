#version 450
#extension GL_EXT_samplerless_texture_functions : require
// 색 ColorResolve::SAMPLE_ZERO(spec-04q G9b): MSAA 본체의 같은 픽셀 표본 0 을 그대로 씁니다(데이터 타깃 — 평균하지 않음).
layout(set = 0, binding = 0) uniform texture2DMS body;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texelFetch(body, ivec2(gl_FragCoord.xy), 0);
}
