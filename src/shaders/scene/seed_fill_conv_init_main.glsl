// 산재 시드 보간(SeedFill, spec-47 SI) D(NORMALIZED_CONV) 바탕 채우기: 피라미드 수준 0 의 값 = 시드면 픽셀 값, 아니면 0,
// 정보 = (가중 m, 시드 수 m, 0, 0) — m 은 시드 1 / 아니면 0. 시드 판정은 seed_fill_init_main.glsl 과 같음.
//   마스크 = 픽셀 값의 info.w 번째 성분 > 문턱: 세트 0 = 픽셀, 세트 1 = 피라미드 값, 세트 2 = 피라미드 정보 — 값·정보를 함께 씀.
//   YR_SEED_FILL_MASK_BUFFER(따로 준 마스크): 세트 0 = 마스크, 세트 1 = 피라미드 정보 — 정보만 쓰고, 값은 뒤 seed_fill_conv_values.comp 가
//   정보를 보고 씀(WebGPU 는 push 상수가 그룹 3 이라 세트 0 ~ 2 만 — 픽셀·마스크·값·정보 넷을 한 셰이더에 못 둠).
// push.info: x = 너비, y = 높이, w = 마스크 성분. push.param.x = 문턱.
layout(local_size_x = 8, local_size_y = 8) in;

#ifdef YR_SEED_FILL_MASK_BUFFER
layout(set = 0, binding = 0, std430) readonly buffer Mask { float values[]; } mask;
layout(set = 1, binding = 0, std430) writeonly buffer PyrInfo { vec4 values[]; } pyrInfo;
#else
layout(set = 0, binding = 0, std430) readonly buffer Pixels { vec4 values[]; } pixels;
layout(set = 1, binding = 0, std430) writeonly buffer PyrValues { vec4 values[]; } pyrValues;
layout(set = 2, binding = 0, std430) writeonly buffer PyrInfo { vec4 values[]; } pyrInfo;
#endif
layout(push_constant) uniform Push { ivec4 info; vec4 param; } pc;

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= pc.info.x || p.y >= pc.info.y) { return; }
    uint own = uint(p.y * pc.info.x + p.x);
#ifdef YR_SEED_FILL_MASK_BUFFER
    bool seed = mask.values[own] > pc.param.x;
#else
    bool seed = pixels.values[own][pc.info.w] > pc.param.x;
    pyrValues.values[own] = seed ? pixels.values[own] : vec4(0.0);
#endif
    pyrInfo.values[own] = seed ? vec4(1.0, 1.0, 0.0, 0.0) : vec4(0.0);
}
