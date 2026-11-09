// 세트 1 프로브 판(spec-09b RT3a, yr_probe_gi.h 머리말 "읽는 계약")의 프로브 쪽 선언. light_layout.glsl 이 YR_PROBE_GI 일 때 넣습니다
// (보기 UBO 는 바인딩 1, 그림자 아틀라스·비교 샘플러는 아래 뒤 자리로 밀림). 프로브 보간·섞기는 probe_sample.glsl.
//   0  정적 UBO   ProbeParams(ProbeGI 가 프레임마다 씀: 타일 격자·아틀라스·클립맵 원점·섞기 손잡이)
//   1  동적 UBO   보기(light_layout.glsl)
//   2  정적 저장 버퍼(읽기만)  표면 프로브 기록(타일마다 하나: 월드 위치·법선, 무효면 w < 0)
//   3  texture2D  그림자 아틀라스 / 4 texture2D 표면 irradiance 아틀라스 / 5 texture3D 클립맵[YR_PROBE_LEVEL_MAX × 3]
//   6  samplerShadow 그림자 비교 / 7 sampler 프로브 선형(REPEAT — 클립맵은 칸 단위로 도는 고리 주소)
#ifndef YR_PROBE_LAYOUT_GLSL_
#define YR_PROBE_LAYOUT_GLSL_

#define YR_PROBE_LEVEL_MAX 4

layout(set = 1, binding = 0, std140) uniform ProbeParams {
    uvec4 grid;             // 타일 열·행 수, 타일 픽셀 크기, 방향 N(팔면체 변)
    vec4 atlas;             // 1/아틀라스 너비, 1/아틀라스 높이, 프로브 한 칸의 텍셀 수(N + 2), 0
    vec4 blend;             // 섞기 문턱(가중치 합), 깊이 문턱(뷰 깊이 대비 평면 거리), 법선 지수, 클립맵 계단 수
    vec4 clipmap[YR_PROBE_LEVEL_MAX];   // 계단마다 가운데(월드 xyz), 칸 크기
    vec4 clipmapInfo;       // 계단 한 변 칸 수, 1/칸 수, 0, 0
} probeParams;

struct YrProbeRecord {
    vec4 positionValid;     // 월드 위치, w < 0 이면 무효
    vec4 normal;            // 월드 법선(정규화), w = 엔진 상태(0 = 아직 추적하지 않음, 1 = 추적함 — RT3b, 읽는 쪽은 보지 않음)
};

#ifdef YR_PROBE_COMPUTE
// 컴퓨트 판(light_layout.glsl 머리 "프로브 컴퓨트 판"): 기록·그림자 아틀라스·표면 아틀라스 없이 부피만 읽습니다(yrProbeVolumeValue).
layout(set = 1, binding = 2) uniform texture3D probeClipmap[YR_PROBE_LEVEL_MAX * 3];
layout(set = 1, binding = 3) uniform sampler probeSampler;
#else
layout(set = 1, binding = 2, std430) readonly buffer ProbeRecords {
    YrProbeRecord records[];
} probeRecords;

layout(set = 1, binding = 3) uniform texture2D shadowAtlas;
layout(set = 1, binding = 4) uniform texture2D probeIrradiance;
layout(set = 1, binding = 5) uniform texture3D probeClipmap[YR_PROBE_LEVEL_MAX * 3];
layout(set = 1, binding = 6) uniform samplerShadow shadowSampler;
layout(set = 1, binding = 7) uniform sampler probeSampler;
#endif

#endif
