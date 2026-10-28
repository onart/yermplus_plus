#ifndef YR_GFX_VULKAN_H_
#define YR_GFX_VULKAN_H_

// 저수준 접근(Vulkan): 엔진이 쓰고 있는 Vulkan 객체를 꺼내 주어, 엔진의 길과 함께 원시 Vulkan 명령을 이어 쓰게 합니다.
// 엔진은 이 헤더를 include 하지 않습니다. 쓰는 쪽이 백엔드에 맞는 저수준 헤더를 골라 include 합니다(정의는 yr_gfx_vulkan.cpp).
//
// 소유: 꺼낸 것은 전부 엔진 소유이고 빌려 줄 뿐입니다. 놓거나 지우지 않습니다. 엔진 핸들이 살아 있는 동안만 유효하고,
//       디바이스를 다시 만들면(switchDevice·free) 이전에 꺼낸 값은 모두 무효입니다.
// 지금 사본: 링 사본이 있는 버퍼(갱신 가능 Mesh·UniformBuffer·StorageBuffer)는 지금 사본을, 세트는 지금 묶일 변형(사본 조합)을 줍니다.
//       update 로 사본이 바뀌면 다시 꺼냅니다.
// 상태: 엔진은 기록 중 묶은 파이프라인·세트·정점 버퍼를 기억해 같은 것을 다시 묶지 않습니다. 원시 명령으로 그 상태를 바꿨으면
//       엔진 원시 함수(bindPipeline·draw 등)를 다시 부르기 전에 forgetState(pass) 를 부릅니다. 부르지 않으면 결과는 정해지지 않습니다.
//       뷰포트·가위·push 상수는 엔진이 기억하지 않으므로(늘 다시 넣음) 잊기와 상관없지만, 바꿨으면 엔진 그리기 전에 다시 정합니다.
// 레이아웃: 엔진 이미지를 원시 배리어로 다른 레이아웃으로 옮겼으면 같은 기록 안에서 받았을 때의 레이아웃(getLayout)으로 돌려놓습니다.
//       렌더 패스 안(PassRecorder::record)에서는 첨부 레이아웃 전이를 할 수 없으니 컴퓨트 노드(ComputeRecorder::record)에서 합니다.
// 수명: 원시 명령에 쓴 엔진 리소스는 엔진이 사용 번호를 모릅니다. 그 기록이 든 제출이 끝날 때까지(lastCompleted 로 확인) 핸들을 놓지 않습니다.
//       사용자가 엔진 디바이스로 만든 객체도 같은 번호로 놓을 때를 정합니다.
// 유효 범위·스레드:
//   - 그래픽스 쪽(인자 없는 함수)은 tick 스레드에서만 부릅니다. 디바이스가 없으면 VK_NULL_HANDLE·0 입니다.
//   - 명령 버퍼와 화면 패스의 지금 스왑체인 이미지·뷰·프레임버퍼는 그 패스를 든 노드가 record 를 부르는 동안에만 유효합니다.
//     밖에서 부르면 알리고 VK_NULL_HANDLE 입니다. 병렬 기록 노드는 자기 스레드의 명령 버퍼를 받습니다.
//   - 그 밖의 패스 쪽(렌더 패스·오프스크린 프레임버퍼·타깃 이미지·뷰·레이아웃)과 리소스 쪽은 핸들이 살아 있으면 언제든 됩니다(tick 또는 그 노드의 기록 콜백).
//     병렬 기록 콜백 안에서는 yr_gfx_resource.h 머리의 스레드 절처럼 읽기만 하고, 원시 명령으로 리소스 내용을 바꾸는 것은 사용자 책임입니다.
// 실패: 빈 핸들·지난 디바이스의 핸들·범위 밖 번호는 알리고(YR_DEBUG_ALERT) VK_NULL_HANDLE(레이아웃은 VK_IMAGE_LAYOUT_UNDEFINED)입니다.

#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"

#include "../../../externals/vulkan/vulkan.h"
#ifndef VMA_VULKAN_VERSION
#   define VMA_VULKAN_VERSION 1000000   // yr_gfx_vulkan.cpp 와 같은 값(VMA 선언이 이 값으로 갈림)
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(push, 0)
#elif defined(__clang__)
#   pragma clang diagnostic push
#   pragma clang diagnostic ignored "-Weverything"
#endif
#include "../../../externals/vulkan/vk_mem_alloc.h"
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(pop)
#elif defined(__clang__)
#   pragma clang diagnostic pop
#endif

namespace yr {

    class GfxLowLevel {
    public:
        GfxLowLevel() = delete;
        ~GfxLowLevel() = delete;

        // ---- 그래픽스 쪽(tick) ---------------------------------------------------------------------
        static VkInstance getInstance();
        static VkPhysicalDevice getPhysicalDevice();
        static VkDevice getDevice();
        static VmaAllocator getAllocator();
        /// 그래픽스 큐. 노드의 그리기·컴퓨트·present 와(전송 큐가 없으면) 업로드가 여기 냅니다. 엔진 밖에서 내면 노드의 제출 순서와
        /// 번호(lastSubmitted)를 거치지 않으니, 내야 하면 그래프 실행 밖(tick)에서 내고 펜스로 직접 기다립니다.
        static VkQueue getGraphicsQueue();
        static uint32_t getGraphicsQueueFamily();
        /// 전송 전용 큐(업로드). 그런 계열이 없으면 VK_NULL_HANDLE, 계열은 VK_QUEUE_FAMILY_IGNORED.
        static VkQueue getTransferQueue();
        static uint32_t getTransferQueueFamily();
        /// 파이프라인을 만들 때 엔진이 넘기는 캐시(지금은 VK_NULL_HANDLE 일 수 있음).
        static VkPipelineCache getPipelineCache();
        /// 그래픽스 큐에 마지막으로 낸 제출 번호와, GPU 가 끝낸 번호(이 번호 이하 제출은 전부 끝남). 둘 다 단조 증가합니다.
        /// 기록 콜백 안에서 지금 기록이 들 제출의 번호는 lastSubmitted() 보다 큽니다(아직 내지 않음).
        static uint64_t lastSubmitted();
        static uint64_t lastCompleted();
        /// 그래픽스 쪽 잊기. Vulkan 은 패스 밖에 기억하는 상태가 없어 아무것도 하지 않습니다(다른 백엔드와 꼴을 맞춤).
        static void forgetState();

        // ---- 패스 쪽 ----------------------------------------------------------------------------------
        /// 지금 기록 중인 명령 버퍼(record 안에서만). 렌더 패스 인스턴스 안이며 서브패스 0 입니다.
        static VkCommandBuffer getCommandBuffer(const RenderPass& pass);
        /// 컴퓨트 노드의 명령 버퍼(record 안에서만). 렌더 패스 밖입니다.
        static VkCommandBuffer getCommandBuffer(const ComputePass& pass);
        /// 이 패스의 렌더 패스 객체. 원시 파이프라인을 이 패스와 호환되게 만들 때 씁니다.
        static VkRenderPass getRenderPass(const RenderPass& pass);
        /// 프레임버퍼. 화면 패스는 지금 스왑체인 이미지의 것이라 record 안에서만 됩니다.
        static VkFramebuffer getFramebuffer(const RenderPass& pass);
        /// 색 타깃 i 의 이미지·뷰. 화면 패스의 0 은 지금 스왑체인 이미지라 record 안에서만 됩니다.
        static VkImage getColorImage(const RenderPass& pass, uint32_t i);
        static VkImageView getColorView(const RenderPass& pass, uint32_t i);
        /// 깊이 타깃의 이미지와 첨부용 뷰(D24S8 이면 깊이 + 스텐실. 텍스처로 읽는 뷰는 getImageView(pass.depthTarget())).
        static VkImage getDepthImage(const RenderPass& pass);
        static VkImageView getDepthView(const RenderPass& pass);
        /// 색 타깃 i·깊이 타깃의 지금 레이아웃. record 안에서는 첨부 레이아웃이고, 노드 사이는 sampledAfter 면 셰이더 읽기, 아니면
        /// 첨부 레이아웃(아직 한 번도 그리지 않았으면 UNDEFINED)입니다. 화면 패스의 0 은 record 안에서만 됩니다.
        static VkImageLayout getLayout(const RenderPass& pass, uint32_t i);
        static VkImageLayout getDepthLayout(const RenderPass& pass);
        /// 패스 쪽 잊기(record 안에서만): 이 패스가 명령 버퍼에 묶었다고 기억하는 파이프라인·세트·정점·인덱스 버퍼를 모름으로 돌립니다.
        /// bindSet 으로 정해 둔 세트는 남습니다(다음 그리기 직전에 다시 묶음). 파이프라인은 다시 bindPipeline 해야 그릴 수 있습니다.
        static void forgetState(RenderPass& pass);
        static void forgetState(ComputePass& pass);

        // ---- 리소스 ----------------------------------------------------------------------------------
        /// 버퍼(지금 사본)와 그 VMA 할당. 메시는 정점 영역 뒤에 인덱스 영역이 같은 버퍼에 있습니다(getIndexOffset).
        static VkBuffer getBuffer(const Mesh& mesh);
        static VkBuffer getBuffer(const UniformBuffer& buffer);
        static VkBuffer getBuffer(const StorageBuffer& buffer);
        static VmaAllocation getAllocation(const Mesh& mesh);
        static VmaAllocation getAllocation(const UniformBuffer& buffer);
        static VmaAllocation getAllocation(const StorageBuffer& buffer);
        /// 메시 버퍼 안 인덱스 영역의 시작 바이트. 인덱스가 없으면 0.
        static VkDeviceSize getIndexOffset(const Mesh& mesh);
        static VkImage getImage(const Texture& texture);
        /// 텍스처 전체(모든 밉·층)의 뷰.
        static VkImageView getImageView(const Texture& texture);
        static VmaAllocation getAllocation(const Texture& texture);
        /// 텍스처의 레이아웃. 일반 텍스처는 늘 SHADER_READ_ONLY_OPTIMAL, 저장 텍스처는 늘 GENERAL 입니다.
        /// 패스 타깃(colorTarget·depthTarget 으로 꺼낸 것)은 패스가 레이아웃을 따라가므로 알리고 UNDEFINED — getLayout(pass, i) 를 씁니다.
        static VkImageLayout getLayout(const Texture& texture);
        static VkSampler getSampler(const Sampler& sampler);
        /// 파이프라인 레이아웃의 push 범위는 [0, push 크기)이고 단계 플래그는 VK_SHADER_STAGE_ALL_GRAPHICS(컴퓨트는 VK_SHADER_STAGE_COMPUTE_BIT)라,
        /// 원시 vkCmdPushConstants 도 그 플래그로 넣습니다. 세트 레이아웃도 같은 단계 플래그입니다.
        static VkPipeline getPipeline(const Pipeline& pipeline);
        static VkPipelineLayout getPipelineLayout(const Pipeline& pipeline);
        static VkPipeline getPipeline(const ComputePipeline& pipeline);
        static VkPipelineLayout getPipelineLayout(const ComputePipeline& pipeline);
        /// 지금 묶일 변형의 디스크립터 세트(갱신 가능 버퍼의 지금 사본 조합). 그 변형이 아직 없으면 만듭니다. 동적 UBO·동적 저장 버퍼의
        /// 오프셋은 바이트(칸 번호 × 칸 간격)이고 순서는 RenderPass::bindSet 과 같습니다.
        static VkDescriptorSet getDescriptorSet(const ShaderResourceSet& set);
        static VkDescriptorSetLayout getDescriptorSetLayout(const ShaderResourceSet& set);
    };
}

#endif
