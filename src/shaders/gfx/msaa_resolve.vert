#version 450
// 셰이더 resolve(spec-04q G9b) 정점 셰이더: 정점 버퍼 없는 전체 화면 삼각형(정점 셋). 조각은 gl_FragCoord 로 같은 픽셀을 읽으므로
// 타깃의 행 순서·클립 규약과 무관합니다.
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
