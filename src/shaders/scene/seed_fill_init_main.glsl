// 산재 시드 보간(SeedFill, spec-47 SI) 시드 심기 본문: 픽셀마다 목록 첫 칸 = 자기 번호(시드면) 또는 빈 칸, 나머지 빈 칸.
// 시드 판정: YR_SEED_FILL_MASK_BUFFER 를 정의하면 따로 준 마스크 버퍼(세트 2, 픽셀당 float — 정적 저장 버퍼는 세트마다 하나), 아니면 픽셀 값의 info.w 번째 성분 > 문턱.
// push.info: x = 너비, y = 높이, z = cap(목록 칸 수), w = 마스크 성분 번호. push.param.x = 문턱.
layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0, std430) readonly buffer Pixels { vec4 values[]; } pixels;
#ifdef YR_SEED_FILL_MASK_BUFFER
layout(set = 2, binding = 0, std430) readonly buffer Mask { float values[]; } mask;
#endif
layout(set = 1, binding = 0, std430) writeonly buffer ListOut { uint ids[]; } listOut;
layout(push_constant) uniform Push { ivec4 info; vec4 param; } pc;

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= pc.info.x || p.y >= pc.info.y) { return; }
    uint own = uint(p.y * pc.info.x + p.x);
#ifdef YR_SEED_FILL_MASK_BUFFER
    float m = mask.values[own];
#else
    float m = pixels.values[own][pc.info.w];
#endif
    uint base = own * uint(pc.info.z);
    listOut.ids[base] = m > pc.param.x ? own : 0xFFFFFFFFu;
    for (int j = 1; j < pc.info.z; ++j) { listOut.ids[base + uint(j)] = 0xFFFFFFFFu; }
}
