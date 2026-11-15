#version 450
// depthpyramid 블록(spec-09c RT4c)의 원본 깊이(100x60): 깊이만 그리는 패스가 픽셀마다 (k + 1) / 2048, k = ((99 − x) + (59 − y)) × 8 +
// (7x + 13y) mod 7 을 씁니다. 오른쪽·아래로 갈수록 한 칸에 8 씩 줄고 잡음은 0~6 이라 어느 칸이든 최소가 그 칸의 오른쪽 아래 끝에 옵니다 —
// 홀수 축의 마지막 텍셀이 2x + 2 를 빠뜨리면 값이 달라짐. k + 1 ≤ 1271 이라 float32·반정밀도로 정확합니다.
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int k = ((99 - p.x) + (59 - p.y)) * 8 + (p.x * 7 + p.y * 13) % 7;
    gl_FragDepth = float(k + 1) / 2048.0;
}
