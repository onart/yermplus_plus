#version 450
// 툴 겹그리기의 선·면(아이콘·기즈모, spec-17 T3 — yr_tool_overlay.h). push: mvp, 색(뷰포트 색 타깃 RGBA8 그대로), 자르기 면
// clip(물체 공간 평면 n·p + d, 음수 쪽을 버림 — 회전 고리의 뒤쪽 반. 자르지 않으면 (0, 0, 0, 1)), params(xy = 패스 픽셀 크기, z = 선 두께 픽셀).
// 정점: 위치·다른 끝·옆. 선은 마디를 세모 둘로 편 것이라 화면에서 마디 방향의 수직으로 옆 × 두께/2 픽셀 벌립니다(면은 옆 0).
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 color;
    vec4 clip;
    vec4 params;
} push;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inOther;
layout(location = 2) in float inSide;
layout(location = 0) out vec3 outLocal;

void main() {
    outLocal = inPosition;
    vec4 c = push.mvp * vec4(inPosition, 1.0);
    if (inSide != 0.0) {
        vec4 o = push.mvp * vec4(inOther, 1.0);
        // 픽셀 공간의 방향(뒤쪽 w 는 아주 작은 양수로 — 겹그리기는 카메라 앞만)
        vec2 a = c.xy / max(c.w, 1e-5) * push.params.xy;
        vec2 b = o.xy / max(o.w, 1e-5) * push.params.xy;
        vec2 d = b - a;
        float len = length(d);
        vec2 n = len > 1e-6 ? vec2(-d.y, d.x) / len : vec2(0.0, 1.0);
        // 픽셀 → NDC(2 / 크기), 클립 공간이라 w 를 곱함
        c.xy += n * inSide * push.params.z * 0.5 * 2.0 / push.params.xy * c.w;
    }
    gl_Position = c;
}
