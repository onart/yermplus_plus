#version 450
// UI 렌더러(src/ui/yr_ui_renderer.h) 정점 셰이더. 인스턴스 하나가 사각형 하나(yr_ui_draw_list.h 의 인스턴스 꼴)이고 널 메시의 정점 넷이
// 귀퉁이입니다. 사각형은 평행사변형으로 받습니다: 귀퉁이 c(0~1) 의 화면 점 = 원점 + c.x × x 축 + c.y × y 축(픽셀, 회전·배율을 CPU 가 곱해 둠).
// 클립 좌표도 같은 꼴(클립 사각형을 0~1 로 편 좌표)이라 아핀이고, 조각 셰이더가 0~1 밖을 버립니다.
// 돌린 글자는 CPU 가 원점·축을 바꿔 넣어(귀퉁이 (0,0) 이 uv (u0, v0)) 셰이더는 늘 uv = mix(uv0, uv1, c) 입니다.
// 샘플링 묶기: uv 사각형을 안쪽으로 inset(보통 텍셀 반)만큼 줄인 상자로 clamp 합니다(늘인 9-slice 조각·아틀라스 구획이 LINEAR 로
// 이웃 텍셀을 섞지 않게, 1:1 로 그린 픽셀은 텍셀 가운데라 그대로). inset 이 범위의 반보다 크면 가운데 한 점입니다.
// 둥근 사각형(종류 3): inUV 가 모서리 반경(왼쪽 위, 오른쪽 위, 오른쪽 아래, 왼쪽 아래), inParams 가 (3, 테두리 두께, 반너비, 반높이)입니다(픽셀).
//   uv 로 가운데 기준 지역 좌표를, 묶기 상자로 반경을 넘깁니다. 경계의 안티에일리어싱이 잘리지 않게 사각형을 네 변마다 한 픽셀 넓힙니다.
//   반경이 짧은 변의 반보다 크면 네 반경을 같은 비율로 줄입니다.
// push: 픽셀 → 클립 공간의 아핀(행 둘, 타깃 크기·클립 규약의 y 방향·화면 회전을 CPU 가 넣음).
layout(push_constant) uniform Push {
    vec4 row0;
    vec4 row1;
} push;

layout(location = 0) in vec4 inPos0;     // 화면 원점 (x, y), x 축 (x, y)
layout(location = 1) in vec4 inPos1;     // y 축 (x, y), 클립 원점 (x, y)
layout(location = 2) in vec4 inClip;     // 클립 x 축 (x, y), 클립 y 축 (x, y)
layout(location = 3) in vec4 inUV;       // (u0, v0, u1, v1): 왼쪽 위, 오른쪽 아래
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inParams;   // x: 종류(−1 색 × 미리 곱한 알파 텍스처, 0 색 × 텍스처, 1 비트맵 덮임, 2 SDF, 3 둥근 사각형), y: SDF 경계 값, zw: 샘플링 묶기 inset(u, v)

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec2 outClip;
layout(location = 3) out vec4 outParams;
layout(location = 4) out vec4 outUVBox;  // 샘플링 묶기 상자(최소 u, v, 최대 u, v)

void main() {
    vec2 c = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    bool rounded = inParams.x > 2.5;
    if (rounded) { c += (c * 2.0 - 1.0) / max(vec2(length(inPos0.zw), length(inPos1.xy)), vec2(1e-6)); }
    vec2 p = inPos0.xy + c.x * inPos0.zw + c.y * inPos1.xy;
    outClip = inPos1.zw + c.x * inClip.xy + c.y * inClip.zw;
    outUV = mix(inUV.xy, inUV.zw, c);
    vec2 lo = min(inUV.xy, inUV.zw), hi = max(inUV.xy, inUV.zw), mid = (lo + hi) * 0.5;
    outUVBox = vec4(min(lo + inParams.zw, mid), max(hi - inParams.zw, mid));
    if (rounded) {
        float most = max(max(inUV.x, inUV.y), max(inUV.z, inUV.w));
        outUV = (c * 2.0 - 1.0) * inParams.zw;
        outUVBox = inUV * min(1.0, min(inParams.z, inParams.w) / max(most, 1e-6));
    }
    outColor = inColor;
    outParams = inParams;
    gl_Position = vec4(dot(push.row0.xy, p) + push.row0.z, dot(push.row1.xy, p) + push.row1.z, 0.0, 1.0);
}
