#version 450
#pragma yr_texture_table
// texturetable 블록(spec-34 IBc): 자원 표(세트 1)의 칸 slot 을 고정 샘플러(세트 0)로 읽습니다. 칸 번호는 그리기 안 인스턴스마다 갈려
// nonuniformEXT 를 붙입니다(쓰는 쪽이 붙임 — 도구는 짐작하지 않음).
layout(set = 0, binding = 0) uniform sampler samp;
YR_TEXTURE_TABLE(1, 0, table);

layout(location = 0) flat in uint inSlot;
layout(location = 1) in vec2 inUv;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(table[nonuniformEXT(inSlot)], samp), inUv);
}
