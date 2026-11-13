#version 450
// 툴 선택 윤곽(spec-17 T3 P6): 정점 버퍼 없는 전체 화면 삼각형(정점 셋). 조각 셰이더가 픽셀 좌표(gl_FragCoord)로 읽습니다.
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
