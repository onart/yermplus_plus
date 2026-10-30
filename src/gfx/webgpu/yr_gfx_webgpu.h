#ifndef YR_GFX_WEBGPU_H_
#define YR_GFX_WEBGPU_H_

// 저수준 접근(WebGPU): 엔진이 쓰고 있는 WebGPU 객체를 꺼내 주어, 엔진의 길과 함께 원시 WebGPU 호출을 이어 쓰게 합니다.
// 엔진은 이 헤더를 include 하지 않습니다. 쓰는 쪽이 백엔드에 맞는 저수준 헤더를 골라 include 합니다(정의는 yr_gfx_webgpu.cpp).
//
// 소유: 꺼낸 것은 전부 엔진 소유이고 AddRef 하지 않은 빌린 핸들입니다. Release·Destroy 하지 않습니다. 엔진 핸들이 살아 있는 동안만 유효하고,
//       디바이스를 다시 받으면(소실 뒤·free) 이전에 꺼낸 값은 모두 무효입니다.
// 지금 사본: 링 사본이 있는 버퍼(갱신 가능 Mesh·UniformBuffer·StorageBuffer)는 지금 사본을, 세트는 지금 묶일 변형(사본 조합의 바인드 그룹)을 줍니다.
//       update 로 사본이 바뀌면 다시 꺼냅니다.
// 수명: 엔진은 완료를 추적하지 않습니다(놓으면 Release — destroy 는 제출한 일을 기다려 줌). 그래서 제출·완료 번호를 묻는 함수가 없습니다.
// 인코더: 노드는 명령 인코더를 열고 그 위에 렌더(컴퓨트) 패스 인코더를 엽니다. 패스 인코더가 열린 동안 명령 인코더에는 기록할 수 없으므로
//       (사양) 명령 인코더는 꺼내지 않고 패스 인코더만 줍니다. 복사처럼 패스 밖 명령이 필요하면 사용자 명령 인코더를 만들어 queue 에 따로 냅니다
//       (그래프 실행 밖, tick).
// 상태: 엔진은 패스 인코더에 묶은 파이프라인·바인드 그룹(push 의 그룹 3 포함)·정점·인덱스 버퍼를 기억해 같은 것을 다시 묶지 않습니다.
//       원시 호출로 그 상태를 바꿨으면 엔진 원시 함수를 다시 부르기 전에 forgetState(pass) 를 부릅니다. 부르지 않으면 결과는 정해지지 않습니다.
//       뷰포트·가위·스텐실 기준·블렌드 상수는 엔진이 기억하지 않거나 파이프라인을 묶을 때 넣으므로 잊기와 상관없지만, 바꿨으면 다시 정합니다.
// 바인딩 자리: 그룹 번호 = 세트 번호, 그룹 안 바인딩은 타이트 팩 순서(정적 UBO, 동적 UBO, 정적 저장 버퍼, 동적 저장 버퍼, 텍스처, 샘플러,
//       저장 텍스처 중 쓰는 것에 0, 1, …). push 가 있는 파이프라인은 그룹 SHADER_WGSL_PUSH_GROUP(3)이 push 이고(동적 오프셋 하나), 원시로 그 자리를
//       쓰려면 사용자 버퍼로 같은 레이아웃(getBindGroupLayout(pipeline, 3))의 그룹을 만듭니다. 선언하지 않은 그룹 자리에는 빈 그룹이 묶여 있어야 합니다.
// 유효 범위·스레드: 모든 함수는 tick 스레드에서 부릅니다(병렬 기록이 없어 기록 콜백도 tick). 패스 인코더와 화면 패스의 지금 표면 텍스처·보기는
//       record 안에서만이고, 밖에서 부르면 알리고 nullptr 입니다.
// 실패: 빈 핸들·지난 디바이스의 핸들·범위 밖 번호는 알리고(YR_DEBUG_ALERT) nullptr 입니다.

#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"

#include <webgpu/webgpu.h>

namespace yr {

    class GfxLowLevel {
    public:
        GfxLowLevel() = delete;
        ~GfxLowLevel() = delete;

        // ---- 그래픽스 쪽 ----------------------------------------------------------------------------
        static WGPUInstance getInstance();
        static WGPUAdapter getAdapter();
        /// 디바이스와 큐. 디바이스는 비동기로 받아 준비 전에는 nullptr 입니다.
        static WGPUDevice getDevice();
        static WGPUQueue getQueue();
        /// 그래픽스 쪽 잊기. WebGPU 는 묶기 기억이 패스 인코더마다라 아무것도 하지 않습니다(다른 백엔드와 꼴을 맞춤).
        static void forgetState();

        // ---- 패스 쪽 ----------------------------------------------------------------------------------
        /// 지금 기록 중인 렌더 패스 인코더(record 안에서만).
        static WGPURenderPassEncoder getRenderPassEncoder(const RenderPass& pass);
        /// 컴퓨트 노드의 컴퓨트 패스 인코더(record 안에서만).
        static WGPUComputePassEncoder getComputePassEncoder(const ComputePass& pass);
        /// 색 타깃 i 의 텍스처와 첨부 보기. 화면 패스의 0 은 지금 표면 텍스처라 record 안에서만 됩니다.
        static WGPUTexture getColorTexture(const RenderPass& pass, uint32_t i);
        static WGPUTextureView getColorView(const RenderPass& pass, uint32_t i);
        /// 깊이 타깃의 텍스처와 첨부 보기(깊이·스텐실 전부. 셰이더로 읽는 보기는 getTextureView(pass.depthTarget())).
        static WGPUTexture getDepthTexture(const RenderPass& pass);
        static WGPUTextureView getDepthView(const RenderPass& pass);
        /// 패스 쪽 잊기(record 안에서만, 위 머리 주석). bindSet 으로 정해 둔 세트는 남습니다. 파이프라인은 다시 bindPipeline 해야 그릴 수 있습니다.
        static void forgetState(RenderPass& pass);
        static void forgetState(ComputePass& pass);

        // ---- 리소스 ----------------------------------------------------------------------------------
        /// 버퍼(지금 사본). 메시는 정점 영역 뒤에 인덱스 영역이 같은 버퍼에 있습니다(getIndexOffset).
        static WGPUBuffer getBuffer(const Mesh& mesh);
        static WGPUBuffer getBuffer(const UniformBuffer& buffer);
        static WGPUBuffer getBuffer(const StorageBuffer& buffer);
        /// 메시 버퍼 안 인덱스 영역의 시작 바이트. 인덱스가 없으면 0.
        static uint64_t getIndexOffset(const Mesh& mesh);
        static WGPUTexture getTexture(const Texture& texture);
        /// 셰이더가 읽는 보기(sampledAfter 가 아닌 타깃은 없음, 깊이·스텐실이면 깊이만). 없으면 nullptr.
        static WGPUTextureView getTextureView(const Texture& texture);
        static WGPUSampler getSampler(const Sampler& sampler);
        static WGPURenderPipeline getRenderPipeline(const Pipeline& pipeline);
        static WGPUComputePipeline getComputePipeline(const ComputePipeline& pipeline);
        static WGPUPipelineLayout getPipelineLayout(const Pipeline& pipeline);
        static WGPUPipelineLayout getPipelineLayout(const ComputePipeline& pipeline);
        /// 파이프라인 레이아웃의 그룹 group 자리 레이아웃(선언하지 않은 자리는 빈 레이아웃, push 가 있으면 3 은 push 레이아웃). 범위 밖이면 nullptr.
        static WGPUBindGroupLayout getBindGroupLayout(const Pipeline& pipeline, uint32_t group);
        static WGPUBindGroupLayout getBindGroupLayout(const ComputePipeline& pipeline, uint32_t group);
        /// 지금 묶일 변형의 바인드 그룹(갱신 가능 버퍼의 지금 사본 조합). 그 변형이 아직 없으면 만듭니다. 동적 오프셋은 바이트(칸 번호 × 칸 간격)이고
        /// 순서는 동적 UBO 다음 동적 저장 버퍼입니다.
        static WGPUBindGroup getBindGroup(const ShaderResourceSet& set);
        static WGPUBindGroupLayout getBindGroupLayout(const ShaderResourceSet& set);
    };
}

#endif
