// 광선 기법 공용 조각(spec-09a RT1): 픽셀 → 광선, 깊이 → 월드, 월드 → 깊이. 역 Z·클립 규약 넷·화면 회전을 세트 1 칸의 값으로 다룹니다.
// 넣기 전에 세트 1 블록 `view` 를 SceneViewData 의 invViewProj·pixelToNdc 까지 선언해 두어야 합니다(light_layout.glsl 이 선언함).
//   픽셀    조각 셰이더의 gl_FragCoord.xy(회전 뒤 물리 타깃 픽셀, 픽셀 중심은 .5). 뷰포트가 타깃 전체라고 봅니다.
//   깊이    깊이 버퍼에 저장되는 값(gl_FragCoord.z·깊이 텍스처 값, 0~1, 역 Z 라 near 1·far 0).
//   규약    STANDARD·Y_FLIPPED 는 NDC z = 깊이, Z_MINUS1 계열은 2·깊이 − 1(pixelToNdc.z). y 방향은 pixelToNdc.y 의 부호.
#ifndef YR_VIEW_RAY_GLSL_
#define YR_VIEW_RAY_GLSL_

// 픽셀과 저장 깊이 → 월드 점.
vec3 yrDepthToWorld(vec2 fragCoord, float depth) {
    vec4 k = view.pixelToNdc;
    vec3 ndc = vec3(fragCoord.x * k.x - 1.0, fragCoord.y * k.y - sign(k.y), depth * k.z + (1.0 - k.z));
    vec4 p = view.invViewProj * vec4(ndc, 1.0);
    return p.xyz / p.w;
}

// 월드 점 → 저장 깊이(이 보기의 viewProj). 카메라 뒤(w ≤ 0)는 0 보다 작은 값이 나올 수 있습니다.
float yrWorldToDepth(vec3 world) {
    vec4 c = view.viewProj * vec4(world, 1.0);
    return (c.z / c.w - (1.0 - view.pixelToNdc.z)) / view.pixelToNdc.z;
}

// 픽셀 → 월드 광선. origin 은 near 면의 점, dir 은 정규화한 방향(원근은 카메라에서 퍼지고 직교는 평행).
// 역 Z 라 near 면은 깊이 1, 무한 원근의 far 는 깊이 0 이 무한이므로 둘째 점은 깊이 0.5 로 잡습니다.
void yrPixelRay(vec2 fragCoord, out vec3 origin, out vec3 dir) {
    origin = yrDepthToWorld(fragCoord, 1.0);
    vec3 farther = yrDepthToWorld(fragCoord, 0.5);
    dir = normalize(farther - origin);
}

#endif
