#version 450
#extension GL_EXT_samplerless_texture_functions : require
// 스텐실 읽기(spec-38 GB④ — D3D11): 깊이 리소스의 스텐실 면 보기(X24_TYPELESS_G8_UINT — 스텐실은 G 성분)를 R8_UINT 타깃의 같은 자리로
// 옮깁니다. 원본은 (층, 밉) 하나의 2D 배열 뷰(층 1 — 패스의 깊이·텍스처 타깃 모두 같은 뷰 꼴, mipgen.frag 와 같음). 정점은
// msaa_resolve.vert(전체 화면 삼각형), 픽셀은 gl_FragCoord 로 고르므로 행 순서·클립 규약과 무관합니다.
layout(set = 0, binding = 0) uniform utexture2DArray src;
layout(location = 0) out uint outStencil;

void main() {
    outStencil = texelFetch(src, ivec3(ivec2(gl_FragCoord.xy), 0), 0).g;
}
