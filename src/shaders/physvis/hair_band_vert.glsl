// 머리끈(HAIR_PASS 는 hair_strand_vert.glsl 과 같음): 인스턴스 = 묶음, 둘레 32 × 단면 8 칸의 고리(삼각형 띠, hair_head.vert 와 같은 꼴). 자리는 시뮬이 낸 묶음 자리, 방향·굵기는 정지 자세의 것.
#include "hair_data.glsl"
#include "hair_view.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Source { uvec4 source[]; };
layout(set = 2, binding = 0, std430) readonly buffer Points { vec4 result[]; };

#if HAIR_PASS == 0
layout(location = 0) out vec3 vNormal;
layout(location = 1) flat out uint vHead;
#elif HAIR_PASS == 1
layout(location = 0) out vec4 vLine;
#else
layout(location = 0) out vec3 vId;
#endif

void main() {
    viewIndex = pc.draw.x + uint(gl_InstanceIndex) / pc.draw.y;
    uint tie = uint(gl_InstanceIndex) % pc.draw.y, v = uint(gl_VertexIndex), at = clamp(v % 68u, 1u, 66u) - 1u;
    bool behind = (view.cells.w >> (tie * 4u) & 15u & view.limitBits.z) != 0u;
#if HAIR_PASS == 0
    vHead = viewIndex;
    vNormal = vec3(0.0);
#elif HAIR_PASS == 1
    vLine = vec4(view.line.xyz, 0.0);
    if (view.line.w <= 0.0) { gl_Position = nowhere(); return; }
#else
    vId = vec3(float(tie + 1u) / 16.0, behind ? 1.0 : 0.0, 1.0);
#endif
    if (view.flags.z == 0u || tie >= view.counts.w) { gl_Position = nowhere(); return; }
    // 나눠 그리기: 묶음의 정지 자세 자리로 앞뒤를 봄.
    if ((pc.draw.w == 1u && !behind) || (pc.draw.w == 2u && behind)) { gl_Position = nowhere(); return; }
    float a = float(at / 2u) * 6.2831853 / 32.0;
    float b = float(v / 68u + 1u - at % 2u) * 6.2831853 / 8.0;
    vec4 axis = uintBitsToFloat(source[tieCell(view.counts, view.cells, tie) + 1u]);
    vec3 x = normalize(cross(axis.xyz, abs(axis.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0))), y = cross(axis.xyz, x);
    vec3 ring = x * cos(a) + y * sin(a);
    vec3 normal = ring * cos(b) + axis.xyz * sin(b);
#if HAIR_PASS == 0
    vNormal = normal;
#endif
    vec3 p = result[tiePointCell(view.counts, view.cells, tie)].xyz + ring * axis.w + normal * vec3(0.03 + axis.w * 0.12);
#if HAIR_PASS == 1
    p += normal * (2.0 * dot(p - view.eye.xyz, view.forward.xyz) * view.forward.w / max(pc.target.z, 1.0) * view.line.w);
#endif
    gl_Position = project(p);
    // 모자 안의 머리끈은 보이지 않음(고리가 모자보다 굵어 삐져나옴).
    if ((view.limitBits.x & LIMIT_KEEPS) != 0u) {
        vec3 inHat = limitSpace(view.limits[0], result[tiePointCell(view.counts, view.cells, tie)].xyz);
        if (inHat.y > view.limits[0].center.w && length(inHat) < 1.0) { gl_Position = nowhere(); return; }
    }
    // 가닥이 뿌리 고도 보정으로 눈 쪽에 당겨지는 만큼(hair_strand.vert) 머리끈도 당겨, 묶은 머리에 파묻히지 않게.
    vec3 outward = normalize(p / (view.headRadii.xyz * view.headRadii.xyz));
    float z = gl_Position.w, shift = view.order.x * 1.2 * max(dot(outward, normalize(view.eye.xyz - p)), 0.0);
    shift = limitShift(p, normalize(view.eye.xyz - p), shift);
#if HAIR_PASS == 1
    shift -= view.lineDepth.x;
#endif
    gl_Position.z = view.up.w * z / max(z - shift, view.up.w);
}
