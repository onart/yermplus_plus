#ifndef YR_GFX_GL_H_
#define YR_GFX_GL_H_

// 저수준 접근(GL 4.6): 엔진이 쓰고 있는 GL 객체 이름을 꺼내 주어, 엔진의 길과 함께 원시 GL 호출을 이어 쓰게 합니다.
// 엔진은 이 헤더를 include 하지 않습니다. 쓰는 쪽이 백엔드에 맞는 저수준 헤더를 골라 include 합니다(정의는 yr_gfx_gl.cpp).
// 함수 포인터는 엔진이 읽어 둔 glad 의 것을 씁니다(이 헤더가 glad.h 를 include).
//
// 소유: 꺼낸 이름은 전부 엔진 소유입니다. 지우지 않습니다. 엔진 핸들이 살아 있는 동안만 유효하고, free 뒤에는 무효입니다.
//       컨텍스트는 꺼내지 않습니다 — 엔진 호출이 도는 동안 메인 창 컨텍스트가 지금 스레드에 붙어 있습니다.
// 즉시형: 명령 버퍼가 없고 원시 호출은 그 컨텍스트에 바로 들어갑니다. 엔진은 완료를 추적하지 않으므로(지우는 즉시 glDelete* — 드라이버가
//       미룸) 제출·완료 번호를 묻는 함수가 없습니다. 메모리 배리어(glMemoryBarrier)는 원시로 쓴 저장 리소스를 엔진이 읽기 전에 직접 칩니다.
// 상태: 엔진은 묶기 기억을 둡니다. 원시 호출로 그 상태를 바꿨으면 엔진 원시 함수를 다시 부르기 전에 잊기를 부릅니다.
//       부르지 않으면 결과는 정해지지 않습니다.
//   - 패스 쪽 forgetState(pass): 패스가 묶은 파이프라인 기억. 패스의 FBO(GL_DRAW_FRAMEBUFFER)도 다시 묶습니다 — 엔진은 패스를 열 때 한 번만 묶습니다.
//   - 그래픽스 쪽 forgetState(): 컨텍스트 전체의 고정 상태(블렌드·깊이·스텐실·컬링 등 — 다음 bindPipeline 이 전부 넣음), 지금 프로그램·VAO,
//     UBO 지점·텍스처 유닛·샘플러·저장 버퍼 지점·이미지 유닛 묶음. 엔진이 init 때 한 번만 묶는 push UBO(SHADER_GL_PUSH_BINDING)도 다시 묶습니다.
//   엔진 VAO(getVertexArray)의 정점 속성·버퍼는 엔진이 기억하므로 바꾸지 않습니다(원시 그리기는 엔진 VAO 를 그대로 쓰거나 사용자 VAO 로).
//   뷰포트·가위는 엔진이 기억하지 않으므로(늘 다시 넣음) 잊기와 상관없지만, 바꿨으면 엔진 그리기 전에 다시 정합니다.
// 바인딩 자리: UBO 지점과 텍스처 유닛은 굽기 규칙(yr_shader_format.h 머리)대로 셰이더에 박혀 있고, push 는 UBO 지점 SHADER_GL_PUSH_BINDING 입니다.
//       저장 버퍼 지점·이미지 유닛은 파이프라인마다 링크 뒤 매깁니다(getStoragePoint·getImageUnit).
// 유효 범위·스레드: 모든 함수는 tick 스레드에서 부릅니다(GL 은 병렬 기록이 없어 기록 콜백도 tick). 패스 쪽 잊기는 record 안에서만이고,
//       밖에서 부르면 알리고 무시합니다.
// 실패: 빈 핸들·지난 디바이스의 핸들·범위 밖 번호는 알리고(YR_DEBUG_ALERT) 0(자리 번호는 -1)입니다.

#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"

#include "../../../externals/glad/glad.h"

namespace yr {

    class GfxLowLevel {
    public:
        GfxLowLevel() = delete;
        ~GfxLowLevel() = delete;

        // ---- 그래픽스 쪽 ----------------------------------------------------------------------------
        /// 그래픽스 쪽 잊기(위 머리 주석).
        static void forgetState();

        // ---- 패스 쪽 ----------------------------------------------------------------------------------
        /// 패스의 FBO. 화면 패스도 FBO 에 그린 뒤 기본 프레임버퍼로 위아래를 뒤집어 옮깁니다(yr_gfx.h).
        static GLuint getFramebuffer(const RenderPass& pass);
        /// 색 타깃 i·깊이 타깃의 텍스처 이름(GL_TEXTURE_2D).
        static GLuint getColorTexture(const RenderPass& pass, uint32_t i);
        static GLuint getDepthTexture(const RenderPass& pass);
        /// 패스 쪽 잊기(record 안에서만, 위 머리 주석). bindSet 으로 정해 둔 세트는 남습니다. 파이프라인은 다시 bindPipeline 해야 그릴 수 있습니다.
        static void forgetState(RenderPass& pass);
        /// 컴퓨트 노드 쪽 잊기(record 안에서만): 묶은 컴퓨트 프로그램 기억을 모름으로 돌립니다(프로그램 자체는 그래픽스 쪽 기억이라 forgetState() 도).
        static void forgetState(ComputePass& pass);

        // ---- 리소스 ----------------------------------------------------------------------------------
        /// 버퍼 이름. 메시는 인덱스 영역(맨 앞, getIndexOffset 은 늘 0) 뒤에 정점 영역이 같은 버퍼에 있습니다(getVertexOffset — 간접 인덱스
        /// 그리기가 firstIndex 를 버퍼 바이트 0 부터 세기 때문, spec-34 IBa). 갱신 가능 버퍼도 이름은 하나입니다(SubData 갱신).
        static GLuint getBuffer(const Mesh& mesh);
        static GLuint getBuffer(const UniformBuffer& buffer);
        static GLuint getBuffer(const StorageBuffer& buffer);
        /// 메시 버퍼 안 인덱스 영역의 시작 바이트. 인덱스가 없으면 0.
        static uint32_t getIndexOffset(const Mesh& mesh);
        /// 메시 버퍼 안 정점 영역의 시작 바이트(인덱스가 있으면 인덱스 뒤 4 바이트 정렬, 없으면 0).
        static uint32_t getVertexOffset(const Mesh& mesh);
        static GLuint getTexture(const Texture& texture);
        static GLuint getSampler(const Sampler& sampler);
        static GLuint getProgram(const Pipeline& pipeline);
        static GLuint getVertexArray(const Pipeline& pipeline);
        static GLuint getProgram(const ComputePipeline& pipeline);
        /// 세트 set 의 UBO 칸 index(정적이면 정적 UBO 목록, dynamic 이면 동적 UBO 목록 안)의 UBO 지점. 선언하지 않았으면 -1.
        static GLint getUniformPoint(const Pipeline& pipeline, uint32_t set, bool dynamic, uint32_t index);
        /// 세트 set 의 텍스처 칸 textureIndex 가 묶이는 텍스처 유닛(결합 샘플러 쌍이면 그 쌍의 유닛). 쓰이지 않으면 -1.
        static GLint getTextureUnit(const Pipeline& pipeline, uint32_t set, uint32_t textureIndex);
        static GLint getTextureUnit(const ComputePipeline& pipeline, uint32_t set, uint32_t textureIndex);
        /// 세트 set 의 저장 버퍼(dynamic 이면 동적 목록) 첫 지점과 저장 텍스처 첫 이미지 유닛. 칸 k 는 첫 자리 + k. 선언하지 않았으면 -1.
        static GLint getStoragePoint(const Pipeline& pipeline, uint32_t set, bool dynamic);
        static GLint getStoragePoint(const ComputePipeline& pipeline, uint32_t set, bool dynamic);
        static GLint getImageUnit(const ComputePipeline& pipeline, uint32_t set);
    };
}

#endif
