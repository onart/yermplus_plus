// 깊이 셰이더 resolve(spec-04q G9b) 공통 몸통. 포함하는 쪽이 YR_RESOLVE_PICK(a, b) 를 정합니다(표본 0 이면 정하지 않음).
// 역 Z 라 가장 가까움 = 최대, 가장 멂 = 최소. 표본 수는 텍스처에서 읽습니다(파이프라인 하나가 2·4·8 을 다 받음).
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2DMS body;

void main() {
    ivec2 c = ivec2(gl_FragCoord.xy);
    float d = texelFetch(body, c, 0).r;
#ifdef YR_RESOLVE_PICK
    int n = textureSamples(body);
    for(int i = 1; i < n; ++i) d = YR_RESOLVE_PICK(d, texelFetch(body, c, i).r);
#endif
    gl_FragDepth = d;
}
