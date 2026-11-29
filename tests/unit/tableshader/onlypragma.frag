#version 450
#pragma yr_texture_table
// 거절: 표시만 있고 표 선언이 없음
layout(location = 0) out vec4 color;
void main() { color = vec4(1.0); }
