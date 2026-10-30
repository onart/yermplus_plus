#ifndef YR_GFX_GLES_LOWLEVEL_H_
#define YR_GFX_GLES_LOWLEVEL_H_

// 저수준 접근(GLES 3.0·WebGL 2): 엔진이 쓰고 있는 GL 객체 이름을 꺼내 주어, 엔진의 길과 함께 원시 GL 호출을 이어 쓰게 합니다.
// 엔진은 이 헤더를 include 하지 않습니다. 쓰는 쪽이 백엔드에 맞는 저수준 헤더를 골라 include 합니다(정의는 yr_gfx_gles_common.cpp).
// 내부용 yr_gfx_gles_common.h(GLPlatform)와 따로 둔 공개용 헤더입니다.
//
// 소유: 꺼낸 이름은 전부 엔진 소유입니다. 지우지 않습니다. 엔진 핸들이 살아 있는 동안만 유효하고, free 뒤에는 무효입니다.
//       컨텍스트는 꺼내지 않습니다 — 엔진 호출이 도는 동안 메인 창 컨텍스트가 지금 스레드에 붙어 있습니다.
// 즉시형: 명령 버퍼가 없고 원시 호출은 그 컨텍스트에 바로 들어갑니다. 엔진은 완료를 추적하지 않으므로 제출·완료 번호를 묻는 함수가 없습니다.
//       컴퓨트가 없는 백엔드라 컴퓨트 노드 쪽 함수도 없습니다.
// 상태: 엔진은 묶기 기억을 둡니다. 원시 호출로 그 상태를 바꿨으면 엔진 원시 함수를 다시 부르기 전에 잊기를 부릅니다.
//       부르지 않으면 결과는 정해지지 않습니다.
//   - 패스 쪽 forgetState(pass): 패스가 묶은 파이프라인 기억. 패스의 FBO(GL_DRAW_FRAMEBUFFER, 화면 패스는 0)도 다시 묶습니다.
//   - 그래픽스 쪽 forgetState(): 컨텍스트 전체의 고정 상태(다음 bindPipeline 이 전부 넣음), UBO 지점·텍스처 유닛·샘플러 묶음. 지금 프로그램·VAO·
//     그리기 FBO·활성 유닛은 GL 에서 읽어 다시 맞춥니다. 엔진이 init 때 한 번만 묶는 push UBO(SHADER_GL_PUSH_BINDING)도 다시 묶습니다.
//   엔진 VAO(getVertexArray)의 정점 속성·버퍼는 엔진이 기억하므로 바꾸지 않습니다(원시 그리기는 사용자 VAO 로).
//   뷰포트·가위는 엔진이 기억하지 않지만, 바꿨으면 엔진 그리기 전에 다시 정합니다. 오프스크린 패스는 y 를 뒤집어 그리고(Z_MINUS1_Y_FLIPPED)
//   그 패스의 앞면 설정을 반대로 넣습니다 — 원시 그리기도 RenderPass::clipConvention() 을 따릅니다.
// 바인딩 자리: GLES·WebGL 은 셰이더에 바인딩을 굽지 못해 파이프라인마다 링크 뒤 UBO 지점·텍스처 유닛을 매깁니다(getUniformPoint·getTextureUnit).
//       push 는 UBO 지점 SHADER_GL_PUSH_BINDING 입니다.
// 유효 범위·스레드: 모든 함수는 tick 스레드에서 부릅니다. 패스 쪽 잊기는 record 안에서만이고, 밖에서 부르면 알리고 무시합니다.
// 실패: 빈 핸들·지난 디바이스의 핸들·범위 밖 번호는 알리고(YR_DEBUG_ALERT) 0(자리 번호는 -1)입니다.

#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"

#include <GLES3/gl3.h>

namespace yr {

    class GfxLowLevel {
    public:
        GfxLowLevel() = delete;
        ~GfxLowLevel() = delete;

        // ---- 그래픽스 쪽 ----------------------------------------------------------------------------
        /// 그래픽스 쪽 잊기(위 머리 주석).
        static void forgetState();

        // ---- 패스 쪽 ----------------------------------------------------------------------------------
        /// 패스의 FBO. 화면 패스는 기본 프레임버퍼라 0 입니다.
        static GLuint getFramebuffer(const RenderPass& pass);
        /// 색 타깃 i·깊이 타깃의 텍스처 이름. 화면 패스는 기본 프레임버퍼라 없음(알리고 0).
        static GLuint getColorTexture(const RenderPass& pass, uint32_t i);
        static GLuint getDepthTexture(const RenderPass& pass);
        /// 패스 쪽 잊기(record 안에서만, 위 머리 주석). bindSet 으로 정해 둔 세트는 남습니다. 파이프라인은 다시 bindPipeline 해야 그릴 수 있습니다.
        static void forgetState(RenderPass& pass);

        // ---- 리소스 ----------------------------------------------------------------------------------
        /// 버퍼 이름. 메시의 인덱스는 따로 된 버퍼입니다(WebGL 은 한 버퍼를 정점·인덱스로 함께 쓸 수 없음). 인덱스가 없으면 0.
        static GLuint getBuffer(const Mesh& mesh);
        static GLuint getIndexBuffer(const Mesh& mesh);
        static GLuint getBuffer(const UniformBuffer& buffer);
        static GLuint getTexture(const Texture& texture);
        static GLuint getSampler(const Sampler& sampler);
        static GLuint getProgram(const Pipeline& pipeline);
        static GLuint getVertexArray(const Pipeline& pipeline);
        /// 세트 set 의 UBO 칸 index(정적이면 정적 UBO 목록, dynamic 이면 동적 UBO 목록 안)의 UBO 지점. 셰이더가 쓰지 않으면 -1.
        static GLint getUniformPoint(const Pipeline& pipeline, uint32_t set, bool dynamic, uint32_t index);
        /// 세트 set 의 텍스처 칸 textureIndex 가 묶이는 텍스처 유닛(결합 샘플러 쌍의 유닛). 쓰이지 않으면 -1.
        static GLint getTextureUnit(const Pipeline& pipeline, uint32_t set, uint32_t textureIndex);
    };
}

#endif
