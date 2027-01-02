// 헤어 2/3: 가닥 점. 묶음 하나 = 가닥 하나. 식은 hair_build.glsl 의 strandPoint.
#include "hair_compute.glsl"

void main() {
    loadHead();
    uint strand = gl_WorkGroupID.x * run.z, k = gl_LocalInvocationID.x;
    if (strand >= counts.y || k >= POINTS) { return; }
    vec4 point, offset;
    strandPoint(strand, k, point, offset);
    result[pointCell(counts, cells, gl_WorkGroupID.x, k)] = point;
    result[pointCell(counts, cells, gl_WorkGroupID.x, k) + 1u] = offset;
}
