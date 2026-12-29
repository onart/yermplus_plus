// 가닥 띠(HairBatch): HAIR_PASS 0 = 색, 1 = 외곽선이 될 굵힌 띠, 2 = 다발 번호(HairLines). 인스턴스 = 가닥, 정점 = 그리는 마디마다 양옆 둘인 삼각형 띠(pc.draw.z = 몇 마디마다 하나를 그리는가). 정점 버퍼 없이 컴퓨트가 쓴 점을 바로 읽습니다.
#include "hair_data.glsl"
#include "hair_view.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Points { vec4 result[]; };
readonly YR_DYNAMIC_SSBO(0, 1, Source) { uvec4 source[]; };

#if HAIR_PASS == 0
layout(location = 0) out vec3 vPosition;
layout(location = 1) out vec3 vTangent;
layout(location = 2) out vec3 vOffset;      // 다발 한가운데에서 벗어난 만큼 / 다발 굵기(띠 안에서도 바뀜)
layout(location = 3) out vec4 vVary;        // 뿌리 0 ~ 끝 1, 합침 m, 다발 난수, 가닥 난수
layout(location = 4) out vec4 vCover;       // 띠가 픽셀을 덮는 만큼, 뿌리 고도 0 ~ 1, 마디가 덮개의 뒤인가 0·1(HAIR_SIDE), 띠의 가로 -1 ~ 1

layout(location = 5) flat out uint vHead;
#elif HAIR_PASS == 1
layout(location = 0) out vec4 vLine;        // 선의 색, w = 마디가 덮개의 뒤인가 0·1(hair_shell.glsl)
#else
layout(location = 0) out vec3 vId;          // 다발의 번호 0 ~ 1, 마디가 덮개의 뒤인가 0·1, 뿌리 0 ~ 끝 1(hair_id.frag)
#endif

void main() {
    viewIndex = pc.draw.x + uint(gl_InstanceIndex) / pc.draw.y;
#if HAIR_PASS == 0
    vHead = viewIndex;
#elif HAIR_PASS == 1
    vLine = vec4(0.0);
    if (view.line.w <= 0.0) { gl_Position = nowhere(); return; }
#else
    vId = vec3(0.0);
#endif
    float behind = 0.0;
    uint strand = uint(gl_InstanceIndex) % pc.draw.y * view.flags.w, v = uint(gl_VertexIndex);
    if (view.flags.y == 0u || strand >= view.counts.y) { gl_Position = nowhere(); return; }
    uint k = v / 2u * pc.draw.z;
    float u = v % 2u == 0u ? 1.0 : -1.0;
    uint at = pointCell(view.counts, view.cells, strand, 0u);
    vec4 root = uintBitsToFloat(source[strandCell(view.counts, view.cells, strand)]);
    vec3 p = result[at + k * 2u].xyz, o = result[at + k * 2u + 1u].xyz;
    vec3 a = result[at + (k > 0u ? k - 1u : 0u) * 2u].xyz, b = result[at + min(k + 1u, SEGMENTS) * 2u].xyz;
    vec3 t = normalize(b - a + vec3(0.0, -1e-6, 0.0));
    uvec2 rest = source[strandCell(view.counts, view.cells, strand) + 2u].zw;
    uint clump = rest.x;
    vec4 state = result[stateCell(view.counts, view.cells, clump, k)];
    float s = float(k) / float(SEGMENTS);
    float width = mix(view.headRadii.w, state.w, state.z) * clamp((1.0 - s) * 6.0, 0.12, 1.0);
    // 두피 끝에 난 가닥은 뿌리에서 가늘게 — 뭉툭한 띠의 끝이 살 위에 줄지어 보이지 않게.
    width *= 1.0 - 0.9 * min(float(rest.y & 0xFFu) / 128.0, 1.0) * max(1.0 - s * 5.0, 0.0);
    vec3 toEye = view.eye.xyz - p;
    vec3 side = cross(t, toEye);
    side /= max(length(side), 1e-6);
    // 한 픽셀보다 가는 띠는 한 픽셀 폭으로 그리고 그만큼 덜 덮음.
    float pixel = dot(-toEye, view.forward.xyz) * view.forward.w / max(pc.target.z, 1.0);
    float drawn = max(width, pixel * 0.6);
#if HAIR_PASS == 1
    // 굵힌 띠: 양옆과 끝으로 선 굵기만큼 더(pixel 은 픽셀의 반). 뿌리에서는 가늘게 — 가지런히 난 뿌리마다 선이 서지 않게.
    float line = pixel * 2.0 * view.line.w * smoothstep(0.03, 0.2, s);
    drawn += line;
    if (k == SEGMENTS) { p += t * line; }
#endif
    vec3 middle = p;
    if (pc.draw.w != 0u) {
        // 나눠 그리기: 마디 사이 한 칸은 두 끝 중 하나라도 뒤면 뒤 — 그림 밖으로 나온 몫은 그림이 덮지 않으므로 거기서 끊기지 않음.
        // 이쪽이 아닌 칸은 조각에서 버리고, 양옆이 모두 이쪽이 아닌 마디는 폭을 없애 조각도 내지 않음.
        uint covers = view.limitBits.z, step = pc.draw.z;
        bool here = (uint(result[at + k * 2u + 1u].w) & covers) != 0u;
        bool before = here || (uint(result[at + (k >= step ? k - step : 0u) * 2u + 1u].w) & covers) != 0u;
        bool after = here || (uint(result[at + min(k + step, SEGMENTS) * 2u + 1u].w) & covers) != 0u;
        if (pc.draw.w == 1u ? !before && !after : pc.draw.w == 2u && before && after) { drawn = 0.0; }
        behind = here ? 1.0 : 0.0;
    }
    p += side * (drawn * u);
    // 모자 안의 띠는 폭도 모자를 벗어나지 않게.
    if ((view.limitBits.x & LIMIT_KEEPS) != 0u && length(limitSpace(view.limits[0], middle)) < 0.98) { p = pullIn(view.limits[0], p); }
    gl_Position = project(p);
    // 앞뒤 순서: 머리카락끼리는 부딪치지 않으므로 겹치는 자리의 깊이를 뿌리 고도로 보정합니다. 가닥이 그 자리에서 내려앉아 있으면 위 뿌리가
    // 머리 바깥쪽(정면에서 앞), 위로 날리면 위 뿌리가 안쪽(뒤)입니다. 바깥쪽이 눈에서 먼 자리(머리 너머)는 부호가 저절로 뒤집히고, 앞면에서는
    // 늘 눈 쪽으로만 밀어 두피 뒤로 숨지 않습니다. 그려지는 자리는 그대로이고 깊이만 바뀝니다.
    // 합친 마디는 다발 뿌리의 고도를 씀(덩어리가 통째로 앞이나 뒤). 고도가 비슷한 가닥끼리는 가닥 난수가 정해, 마디마다 앞뒤가 바뀌지 않게.
    float rootY = mix(root.y, uintBitsToFloat(source[clumpCell(view.cells, clump)].y), state.z);
    float height = clamp(rootY / view.headRadii.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 outward = normalize(p / (view.headRadii.xyz * view.headRadii.xyz));
    float lying = clamp(-t.y * 1.5, -1.0, 1.0);
    float layer = 0.5 + 0.5 * lying * (height * 2.0 - 1.0) + 0.2 * root.w;
    float z = gl_Position.w, shift = view.order.x * layer * dot(outward, normalize(toEye));
    shift = limitShift(p, normalize(toEye), shift);
#if HAIR_PASS == 1
    shift -= view.lineDepth.x;
#endif
    gl_Position.z = view.up.w * z / max(z - shift, view.up.w);
#if HAIR_PASS == 1
    vLine = vec4(view.line.xyz, behind);
#elif HAIR_PASS == 2
    vId = vec3(uintBitsToFloat(source[clumpCell(view.cells, clump)].w), behind, s);
#else
    vPosition = p;
    vTangent = t;
    vOffset = (o + side * (width * u)) / state.x;
    vVary = vec4(s, state.z, uintBitsToFloat(source[clumpCell(view.cells, clump)].w), root.w);
    vCover = vec4(width / max(drawn, 1e-6), height, behind, u);
#endif
}
