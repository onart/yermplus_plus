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

// 부피 단어 버퍼(probe_volume_select.comp 가 씀, RT3c): 0 = 절두체 안 칸의 돌아가며 커서, 1 = 바깥 띠 칸의 커서, 2 = 이번 슬롯 수,
// 4.. = 칸마다 상태(0 = 새로 — 아직 추적하지 않음, 1 = 추적함), 4 + 모든 칸.. = 슬롯마다 칸 번호. 칸 번호 = 계단 × n³ + (z × n + y) × n + x
// (텍스처 자리, n = 계단 한 변 칸 수).
#define YR_PROBE_VOLUME_CURSOR_IN 0
#define YR_PROBE_VOLUME_CURSOR_OUT 1
#define YR_PROBE_VOLUME_COUNT 2
#define YR_PROBE_VOLUME_STATE 4

#ifdef YR_PROBE_FRAME_UBO
layout(set = 2, binding = 0, std140) uniform ProbeFrame {
    uvec4 counts;       // 프로브 수, 이번 슬롯 상한(기본 + 덧), 프로브당 광선 R, 프레임 번호
    uvec4 flags;        // 끊김, 그림자 광선(비트 0 방향광·비트 1 점·스폿), 적응 히스테리시스, 요청 수
    uvec4 source;       // 입력 너비, 높이, 부호화(0 팔면체, 1 G 버퍼), 기본 슬롯 수(시분할 예산)
    vec4 knobs;         // 히스테리시스, 재투영 깊이 문턱(평면 거리 / 카메라 거리), 재투영 법선 문턱(cos), 적응 문턱
    vec4 extra;         // 광선 원점 밀기(월드), 빗나감 거리, 0, 0
    vec4 focus[YR_PROBE_FOCUS_MAX * 3];   // 요청마다 (a, 모양) · (b, 반지름) · (히스테리시스 또는 −1, 0, 0, 0)
    vec4 directions[YR_PROBE_RAY_MAX];    // 이번 프레임 광선 방향(정규화, CPU 가 셈 — 백엔드 사이 같은 값): 구면 피보나치 R 점 × 프레임 회전
    // ---- 부피(RT3c) ----
    uvec4 volume;       // 모든 칸 수, 이번 부피 슬롯 상한(기본 + 덧, 0 = 부피 안 함), 칸당 광선 Rv, 계단 한 변 칸 수 n
    uvec4 volumeSource; // 부피 기본 슬롯 수, 바깥 띠 빈도(1/256 단위), 계단 수, 모든 칸을 새로(1)
    uvec4 volumeRays;   // 부피 광선의 첫 칸(= 표면 슬롯 상한 × R), 0, 0, 0
    vec4 volumeKnobs;   // 부피 히스테리시스, 0, 0, 0
    vec4 frustum[4];    // 넓힌 절두체의 옆 평면 넷(xyz 단위 법선, 안쪽이 양수)
    ivec4 centerCells[4];     // 계단마다 이번 첫 칸 lo = 가운데 − n/2(칸 단위 xyz)
    ivec4 ringBase[4];        // 계단마다 lo mod n(0 이상 — CPU 가 셈, GLSL 의 음수 % 는 정해지지 않음)
    ivec4 previousCells[4];   // 그 앞 실행의 lo
    ivec4 previousRing[4];    // 그 앞 실행의 lo mod n
    vec4 levelSize;     // 계단마다 칸 크기
    vec4 ambientSky;    // 새 칸의 첫 값(반구 환경광, 마지막 계단·굵은 계단 밖)
    vec4 ambientGround;
    vec4 volumeDirections[YR_PROBE_RAY_MAX];  // 부피 광선 방향: 구면 피보나치 Rv 점 × 프레임 회전(표면과 같은 회전)
} frame;

// 텍스처 자리 t(0 ~ n − 1)에 든 월드 칸(칸 단위). 계단은 첫 칸 lo 부터 [lo, lo + n) 칸이고 고리 주소 k mod n(base = lo mod n).
ivec3 yrProbeVolumeCell(ivec3 t, ivec3 lo, ivec3 base, int n) {
    return lo + (t - base + n) % n;
}

// 칸 번호 → 계단·텍스처 자리.
void yrProbeVolumeSplit(uint id, out int level, out ivec3 t) {
    uint n = frame.volume.w;
    uint per = n * n * n;
    level = int(id / per);
    uint r = id % per;
    t = ivec3(int(r % n), int((r / n) % n), int(r / (n * n)));
}

// 칸 번호 → 칸 가운데 월드 자리.
vec3 yrProbeVolumeCenter(uint id) {
    int level;
    ivec3 t;
    yrProbeVolumeSplit(id, level, t);
    ivec3 k = yrProbeVolumeCell(t, frame.centerCells[level].xyz, frame.ringBase[level].xyz, int(frame.volume.w));
    return (vec3(k) + 0.5) * frame.levelSize[level];
}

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
