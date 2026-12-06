// 선 입력 조화 채우기 GPU 판(LineFill, yr_line_fill_gpu.h, SI-H2)의 공통 배치.
//   선분 칸(64 B, CPU 가 프레임마다 올림): ends = (ax, ay, bx, by) 고운(수준 0) 픽셀 좌표, arc = (선 처음부터 이 선분 처음까지 길이, 선분 길이,
//   선 전체 길이, 닫힘 1 / 열림 0) — 길이는 모두 고운 픽셀, va·vb = 양 끝 값(vec4).
//   잘림 열쇠(수준마다 [가로 변 앞 쪽][가로 변 뒤 쪽][세로 변 앞 쪽][세로 변 뒤 쪽], 가로 변 (W − 1)·H 개, 세로 변 W·(H − 1) 개):
//   (거리 θ 를 16 비트로 반올림 << 16) | 선분 번호 — atomicMin 으로 가장 가까운 잘림(같으면 번호가 작은 선분), 없음 = YR_LINE_FILL_EMPTY.
//   계수(픽셀마다 vec4 둘): [2i] = (오른쪽 변 결합, 아래 변 결합, 대각, 0), [2i + 1] = 우변(채널 넷). 해 u 는 픽셀마다 vec4.
//   수준 l 의 좌표 = 고운 좌표 / 2^l(픽셀 중심 (x + 0.5, y + 0.5) 이 그대로 맞음).
#define YR_LINE_FILL_EMPTY 0xFFFFFFFFu

struct YrLineSegment {
    vec4 ends;
    vec4 arc;
    vec4 va;
    vec4 vb;
};
