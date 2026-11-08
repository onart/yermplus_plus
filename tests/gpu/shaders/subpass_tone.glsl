// subpass 블록의 톤 매핑(사슬·보통 경로가 같은 식).
vec4 subpassTone(vec4 hdr) {
    return vec4(hdr.rgb / (vec3(1.0) + hdr.rgb), 1.0);
}
