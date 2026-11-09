// 프로브 GI 추적기 계약과 프레임 칸(spec-09b RT3b·Q3, yr_probe_gi.h 머리말 "추적"). ProbeGI 의 컴퓨트 셰이더(probe_place·select·trace·
// shade)와 윗단의 추적기(ProbeTracer::EXTERNAL)가 씁니다.
//   광선  YrProbeRay 슬롯마다 R 개(슬롯 s 의 광선 r = 칸 s × R + r). tMax < 0 이면 쓰지 않는 칸(추적하지 않음).
//   맞음  YrProbeHit 같은 칸. 맞으면 거리 t·인스턴스(인스턴스 저장 버퍼 칸 번호 = 가속 구조 사용자 번호)·삼각형(BLAS 안 번호)·무게중심
//         (b, c 의 몫 — 맞은 점 = (1 − u − v) a + u b + v c), 빗나가면 instance = YR_PROBE_MISS.
//   프레임 ProbeFrame(세트 2 바인딩 0, 정적 UBO — ProbeGI 가 프레임마다 씀).
#ifndef YR_PROBE_TRACER_GLSL_
#define YR_PROBE_TRACER_GLSL_

#define YR_PROBE_MISS 0xFFFFFFFFu
#define YR_PROBE_FOCUS_MAX 8
#define YR_PROBE_RAY_MAX 256
#define YR_PROBE_FOCUS_AABB 0
#define YR_PROBE_FOCUS_SPHERE 1
#define YR_PROBE_FOCUS_SEGMENT 2   // RAY·CAPSULE(선분 + 반지름)

struct YrProbeRay {
    vec3 origin;
    float tMin;
    vec3 dir;           // 정규화
    float tMax;
};

struct YrProbeHit {
    float t;
    uint instance;
    uint primitive;
    uint reserved;
    vec2 bary;
    vec2 reserved2;
};

// 고르기 버퍼(probe_select.comp 가 씀): 0 = 돌아가며 고르기 커서(다음 프레임으로 이어짐), 1 = 이번 슬롯 수, 4.. = 슬롯마다 프로브 번호.
#define YR_PROBE_SELECT_CURSOR 0
#define YR_PROBE_SELECT_COUNT 1
#define YR_PROBE_SELECT_LIST 4

#ifdef YR_PROBE_FRAME_UBO
layout(set = 2, binding = 0, std140) uniform ProbeFrame {
    uvec4 counts;       // 프로브 수, 이번 슬롯 상한(기본 + 덧), 프로브당 광선 R, 프레임 번호
    uvec4 flags;        // 끊김, 방향광 그림자, 적응 히스테리시스, 요청 수
    uvec4 source;       // 입력 너비, 높이, 부호화(0 팔면체, 1 G 버퍼), 기본 슬롯 수(시분할 예산)
    vec4 knobs;         // 히스테리시스, 재투영 깊이 문턱(평면 거리 / 카메라 거리), 재투영 법선 문턱(cos), 적응 문턱
    vec4 extra;         // 광선 원점 밀기(월드), 빗나감 거리, 0, 0
    vec4 focus[YR_PROBE_FOCUS_MAX * 3];   // 요청마다 (a, 모양) · (b, 반지름) · (히스테리시스 또는 −1, 0, 0, 0)
    vec4 directions[YR_PROBE_RAY_MAX];    // 이번 프레임 광선 방향(정규화, CPU 가 셈 — 백엔드 사이 같은 값): 구면 피보나치 R 점 × 프레임 회전
} frame;

// 월드 점 p 를 덮는 첫 요청 번호, 없으면 −1.
int yrProbeFocus(vec3 p) {
    for (int i = 0; i < YR_PROBE_FOCUS_MAX; ++i) {
        if (uint(i) >= frame.flags.w) { break; }
        vec4 a = frame.focus[i * 3], b = frame.focus[i * 3 + 1];
        int shape = int(a.w + 0.5);
        bool inside;
        if (shape == YR_PROBE_FOCUS_AABB) {
            inside = all(greaterThanEqual(p, a.xyz)) && all(lessThanEqual(p, b.xyz));
        }
        else if (shape == YR_PROBE_FOCUS_SPHERE) {
            inside = distance(p, a.xyz) <= b.w;
        }
        else {
            vec3 d = b.xyz - a.xyz;
            float t = clamp(dot(p - a.xyz, d) / max(dot(d, d), 1e-12), 0.0, 1.0);
            inside = distance(p, a.xyz + t * d) <= b.w;
        }
        if (inside) { return i; }
    }
    return -1;
}

#endif

#endif
