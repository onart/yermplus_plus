#version 450
// 실험장 중간 버퍼 보기(spec-27 축 7): 화면 전체 삼각형 하나(널 메시, 정점 3 개). 조각 셰이더는 gl_FragCoord 만 봅니다.
void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
