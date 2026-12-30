#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_log.h"
#include "../../core/yr_frame_stats.h"
#include "../../core/yr_gpu_capture.h"
#include "../../core/yr_gpu_profile.h"
#include "../yr_gfx_node_data.h"
#include "../yr_gfx_recipe.h"
#include "../../core/yr_published.h"
#include "../../core/yr_record_pool.h"
#include "../../platform/yr_gui_internal.h"
#include "../../shaders/yr_shader_blob.h"

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#endif
#include "../../../externals/vulkan/vulkan.h"   // glfw3.h 보다 먼저 와야 GLFW 가 Vulkan 함수를 선언합니다
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
#   define GLFW_INCLUDE_NONE
#   include "../../../externals/glfw/include/GLFW/glfw3.h"
#endif
#if defined(YR_PLATFORM_ANDROID)
#   include <android/native_window.h>
#endif

// VMA 구현은 이 번역 단위 하나에서 켭니다. 1.2 까지의 길을 컴파일하고(VULKAN_API_CAP), 판은 만들 때 장치 판을 줍니다. 함수는 동적으로
// 얻습니다(vkGetInstanceProcAddr·vkGetDeviceProcAddr) — 정적이면 1.1·1.2 함수를 링크해야 하는데 android-28 의 libvulkan 에는 1.2 가 없음.
#define VMA_VULKAN_VERSION 1002000
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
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
#include "yr_gfx_vulkan.h"   // 저수준 접근(GfxLowLevel). VMA 구현 뒤에 둠(헤더의 VMA include 는 선언만 다시 봄)
// 셰이더 resolve 빌트인(spec-04q G9b, src/shaders/gfx)
#include "gfx/msaa_resolve_vert_yrsh.h"
#include "gfx/msaa_resolve_color_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_nearest_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_sample0_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_farthest_frag_yrsh.h"
#include "gfx/mipgen_frag_yrsh.h"

#include "../../core/yr_algorithm.h"
#include <cmath>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "../../core/yr_unique_ptr.h"
#include <mutex>
#include "../../core/yr_array.h"
#include "../../core/yr_texture_table_slots.h"

static_assert(VK_HEADER_VERSION >= 204, "externals/vulkan 헤더가 예상보다 오래되었습니다.");

namespace yr {
    const char* backendName() noexcept { return "vulkan"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::SPIRV)); }

    // ---- 디바이스 (설계 03 U5/U8) ------------------------------------------------------------
    //
    // 플랫폼 공용입니다. 플랫폼 분기는 인스턴스 확장 목록(instanceExtensions)과 표면 생성(createSurface)뿐.
    //
    // GPU 는 구 vulkan_2 의 기준으로 고릅니다: 타입(discrete > virtual > integrated)이 먼저, 그다음 기능
    // (ASTC/BC/ETC2/테셀레이션/지오메트리) 비트. 같으면 열거 순. 그래픽스 큐와 VK_KHR_swapchain 이 없으면
    // 후보에서 빠집니다.
    //
    // **present 는 그래픽스 큐 계열로 합니다.** 그 계열이 표면을 지원하는지는 표면을 만들 때
    // (PresentGraph::createSwapchain) 검사하고, 메인 창에서 지원하지 않으면 D3D11 처럼 그 GPU 를 후보에서
    // 빼고 디바이스를 다시 만듭니다(switchDevice). 구 vulkan_2 는 present 지원을 실제로 검사하지 않았습니다.
    namespace {
        const char* const VALIDATION_LAYER = "VK_LAYER_KHRONOS_validation";
        const char* const DEVICE_EXTENSIONS[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        /// 인스턴스·장치 API 판의 상한(spec-09a Q1). 인스턴스·장치는 로더·장치가 내는 판과 이것 중 작은 쪽으로 만듭니다. 1.0 장치는 그대로
        /// 돌고 RAY_QUERY 만 거짓입니다. 올릴 때는 이 상수와 VMA_VULKAN_VERSION 을 함께 올립니다(1.4 는 헤더도, spec-09a 「상한 비교」).
        constexpr uint32_t VULKAN_API_CAP = VK_API_VERSION_1_2;
        /// RAY_QUERY 에 필요한 장치 확장(1.2 코어 밖). buffer_device_address·descriptor_indexing·spirv_1_4 는 1.2 코어입니다.
        const char* const RAY_QUERY_EXTENSIONS[] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME };
        /// 자원 표(spec-34 IBc) 칸 상한과, 표 세트 레이아웃의 가변 개수 상한을 정할 때 다른 세트 몫으로 남기는 샘플 이미지 수.
        constexpr uint32_t TABLE_SLOT_CAP = 16384;
        constexpr uint32_t TABLE_OTHER_SETS = 128;

        // ---- 큐 제출 번호 (spec-04b §6) ------------------------------------------------------
        //
        // 큐마다 제출할 때 번호를 하나씩 올리고, 그 제출의 펜스와 짝지어 제출 순서대로 둡니다. 같은 큐에서 펜스가 신호되면
        // 그보다 앞선 제출도 전부 끝난 것입니다(사양 Fences 절: 펜스 신호의 첫 범위는 제출 순서상 앞선 명령 전부).
        // 그래서 큐는 "끝난 번호" 하나(completed)만 들고, 리소스는 큐마다 "마지막으로 쓴 번호"를 듭니다.
        // 해제·업로드 완료·링 사본 재사용이 모두 이 비교 하나입니다. 프레임 수로 완료를 추정하지 않습니다.

        /// 아직 제출하지 않은 묶음 안의 업로드. 제출할 때 진짜 번호로 바뀝니다.
        constexpr uint64_t UNSUBMITTED = UINT64_MAX;

        struct VulkanObject;

        /// GPU 를 이만큼 기다리면 로그를 남깁니다(5초). 그래도 계속 기다립니다.
        constexpr uint64_t SLOW_WAIT_NS = 5'000'000'000ull;

        struct QueueTimeline {
            struct Pending {
                uint64_t serial;
                VkFence fence;
                bool ownedFence;       // 이 큐가 만든 펜스면 끝난 뒤 리셋해 다시 씀. 노드의 슬롯 펜스는 노드가 관리
                Array<VkCommandBuffer> cmds;    // 이 큐의 풀에서 빌린 명령 버퍼(업로드·획득). 끝나면 돌려받음
                Array<VkSemaphore> semaphores;  // 이 제출이 기다린 세마포어(TQ → GQ). 끝나면 다시 씀
                Array<VulkanObject*> release;   // 이 제출이 끝나면 놓을 것
            };
            VkQueue queue{};
            uint32_t family = 0;
            VkCommandPool pool{};      // 업로드 명령 버퍼
            uint64_t submitted = 0;    // 마지막으로 낸 번호
            uint64_t reserved = 0;     // 마지막으로 예약한 번호(그래픽스 큐만, ≥ submitted). 노드는 execute 때 예약하고 묶음으로 낼 때
                                       // submitted 가 따라옴. 예약했지만 내기 전인 번호는 submitted 보다 커서 아래 판정이 "제출 전"으로 다룸
            uint64_t completed = 0;    // 이 번호까지 끝남(단조 증가)
            Array<Pending> pending;   // 제출 순서(= 번호 순서)
            Array<VkFence> freeFences;
            Array<VkCommandBuffer> freeCmds;
            Array<VkSemaphore> freeSemaphores;  // 이 큐가 기다렸다가 끝난 세마포어
            Array<VulkanObject*> nextRelease;   // 아직 제출하지 않은 번호를 기다리는 것(기록 중인 그리기, 열린 묶음)
            Array<VulkanObject*> finished;      // 칸이 끝나 나온 것. VulkanContext::releaseFinished 가 다시 판정

            /// 앞에서 count 개를 끝난 것으로 거둡니다. 이 큐의 펜스는 리셋해 돌려받고, 매달린 것은 finished 로 옮깁니다.
            void retireFront(VkDevice device, size_t count) {
                if(count == 0) return;
                for(size_t i = 0; i < count; ++i) {
                    Pending& p = pending[i];
                    if(p.ownedFence) {
                        vkResetFences(device, 1, &p.fence);
                        freeFences.pushBack(p.fence);
                    }
                    freeCmds.insert(freeCmds.end(), p.cmds.begin(), p.cmds.end());
                    freeSemaphores.insert(freeSemaphores.end(), p.semaphores.begin(), p.semaphores.end());
                    finished.insert(finished.end(), p.release.begin(), p.release.end());
                }
                if(pending[count - 1].serial > completed) completed = pending[count - 1].serial;
                pending.erase(pending.begin(), pending.begin() + static_cast<ptrdiff_t>(count));
            }

            /// serial 까지 끝났다고 알게 됐을 때(노드가 자기 펜스를 기다린 뒤 등).
            void markCompleted(VkDevice device, uint64_t serial) {
                size_t n = 0;
                while(n < pending.size() && pending[n].serial <= serial) ++n;
                retireFront(device, n);
                if(serial > completed) completed = serial;
            }

            /// 막지 않고 끝난 것을 거둡니다. 최신 쪽부터 보고, 신호된 것이 있으면 그보다 앞은 보지 않습니다.
            void poll(VkDevice device) {
                for(size_t i = pending.size(); i > 0; --i) {
                    const VkResult r = vkGetFenceStatus(device, pending[i - 1].fence);
                    if(r == VK_SUCCESS) {
                        retireFront(device, i);
                        return;
                    }
                    if(r == VK_ERROR_DEVICE_LOST) {
                        detail::reportDeviceLost("vkGetFenceStatus", r);
                        return;
                    }
                }
            }

            /// serial 이 끝났는가. 모르면 한 번 거둔 뒤 다시 봅니다.
            bool isDone(VkDevice device, uint64_t serial) {
                if(serial <= completed) return true;
                if(serial == UNSUBMITTED || serial > submitted) return false;
                poll(device);
                return serial <= completed;
            }

            /// serial 이 끝날 때까지 CPU 가 기다립니다. 그 번호 이상인 가장 이른 펜스 하나만 기다립니다.
            /// 아직 제출하지 않은 번호면 기다릴 수 없어 false.
            bool waitFor(VkDevice device, uint64_t serial) {
                if(serial <= completed) return true;
                for(const Pending& p : pending) {
                    if(p.serial < serial) continue;
                    VkResult r = vkWaitForFences(device, 1, &p.fence, VK_TRUE, SLOW_WAIT_NS);
                    if(r == VK_TIMEOUT) {   // 알리기만 하고 계속 기다림(spec-62)
                        LOGWARN("Waiting for the GPU for more than 5 seconds, submission", p.serial);
                        r = vkWaitForFences(device, 1, &p.fence, VK_TRUE, UINT64_MAX);
                    }
                    if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkWaitForFences", r);
                    if(r != VK_SUCCESS) return false;
                    markCompleted(device, p.serial);
                    return true;
                }
                return false;
            }

            /// o 가 serial 을 기다려야 하면 그 번호 이상인 가장 이른 칸에 매달고 true. 이미 끝났으면 false.
            /// 제출 전인 번호면 nextRelease 에 두고, 다음 제출 때 다시 판정합니다.
            bool attachRelease(VulkanObject* o, uint64_t serial) {
                if(serial <= completed) return false;
                if(serial > submitted) {
                    nextRelease.pushBack(o);
                    return true;
                }
                for(Pending& p : pending) {
                    if(p.serial >= serial) {
                        p.release.pushBack(o);
                        return true;
                    }
                }
                return false;   // completed < serial <= submitted 이면 마지막 칸(번호 submitted)이 늘 있음
            }

            /// 제출한 직후: 제출 전 번호를 기다리던 것을 다시 판정하도록 넘깁니다.
            void onSubmitted() {
                finished.insert(finished.end(), nextRelease.begin(), nextRelease.end());
                nextRelease.clear();
            }

            /// 디바이스 유휴 뒤: 제출한 것은 전부 끝났습니다.
            void markAllCompleted(VkDevice device) { markCompleted(device, submitted); }

            /// 이 큐가 만든 것을 놓습니다. 디바이스가 쉬고 있어야 합니다.
            void destroy(VkDevice device) {
                for(const Pending& p : pending) {
                    if(p.ownedFence) vkDestroyFence(device, p.fence, nullptr);
                    for(VkSemaphore sm : p.semaphores) vkDestroySemaphore(device, sm, nullptr);
                }
                for(VkFence f : freeFences) vkDestroyFence(device, f, nullptr);
                for(VkSemaphore sm : freeSemaphores) vkDestroySemaphore(device, sm, nullptr);
                if(pool) vkDestroyCommandPool(device, pool, nullptr);   // 명령 버퍼도 함께
                *this = QueueTimeline{};
            }
        };

        // ---- 리소스 객체 공통 -------------------------------------------------------------------

        struct VulkanObject : detail::GfxObject {
            /// 지연 해제가 끝났을 때 GPU 쪽까지 놓고 객체를 지웁니다.
            void (*destroy)(VulkanObject*, VmaAllocator) = nullptr;
            /// 핸들이 살아 있는데 디바이스를 놓을 때 GPU 쪽만 놓습니다. 객체는 남고, 핸들은 빈 껍데기가 됩니다.
            void (*releaseGpu)(VulkanObject*, VmaAllocator) = nullptr;
            VulkanObject* livePrev = nullptr;   // LiveList
            VulkanObject* liveNext = nullptr;
            uint32_t generation = 0;        // 만든 디바이스 세대
            uint64_t graphicsUse = 0;       // 그래픽스 큐에서 마지막으로 쓴 번호(기록할 때 노드의 예상 번호를 찍음)
            uint64_t uploadSerial = 0;      // 업로드가 그래픽스 큐에서 쓸 수 있게 된 번호(TQ 면 획득 제출의 번호). 올린 게 없으면 0
            UniquePtr<detail::GfxRecipe> recipe;   // 잃은 뒤 다시 만들 재료(spec-62, DeviceLostPolicy::RECREATE 일 때만)

            VulkanObject() = default;
            /// 파생의 옮기기가 내용만 옮기게 합니다(detail::moveIntoLost): 참조 수·목록 고리·세대·이름은 객체의 신원이라 그대로 둡니다.
            VulkanObject& operator=(VulkanObject&&) noexcept { return *this; }
        };

#if YR_GPU_PROFILE
        /// 디버그 이름(spec-29 GT ③a): 원래 핸들 하나에 name(비었거나 모듈이 없으면 아무것도 안 함). 핸들은 64 비트 값으로.
        template<class H> void nameVk(const char* name, GpuDebugObjectType type, H handle) {
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            if(gp && gp->objectName && handle && name && name[0]) gp->objectName(type, (uint64_t)handle, name);
        }
#endif

        /// 밉 사슬 채우기 한 건(spec-38 GB② — TextureCreationOptions::generateMips·TransferPass::generateMips): 층 [firstLayer, +layerCount) 의
        /// 밉 0 에서 밉 1 ~ 끝을 차례로 선형 blit(윗 밉 → 아랫 밉). blit 은 그래픽스 큐 능력이라 그래픽스 큐 명령 버퍼에만 기록합니다.
        /// 시작과 끝 모두 그 층의 모든 밉이 layout(셰이더 읽기, 저장 텍스처는 GENERAL)입니다.
        /// framebuffers 가 있으면 blit 대신 그리기 길(선형 blit 이 안 되는 포맷이나 YR_VK_MIPGEN_DRAW): 밉 m 의 층마다 렌더 패스 하나에서
        /// mipgen.frag 가 윗 밉을 읽어 2×2 박스(D3D12·WebGPU 와 같은 셰이더). 배열은 텍스처의 것(번호 = 층 × 밉 수 + 밉, 밉 0 칸은 비어 있음).
        struct MipChain {
            VkImage image{};
            uint32_t width = 0, height = 0, mipLevels = 1;
            uint32_t firstLayer = 0, layerCount = 1;
            VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            const VkFramebuffer* framebuffers = nullptr;   // 그리기 길: (층, 밉 ≥ 1) 마다 그 밉 하나·층 하나를 첨부로
            const VkDescriptorSet* sets = nullptr;         // 그리기 길: (층, 밉 ≥ 1) 마다 윗 밉(층 하나)을 읽는 세트
            VkRenderPass pass{};                           // 그리기 길: ResolveKit 의 MIPGEN(디바이스 수명)
            VkPipeline pipeline{};
            VkPipelineLayout pipelineLayout{};

            void recordDraw(VkCommandBuffer cmd) const {
                VkImageMemoryBarrier b[2]{};
                for(VkImageMemoryBarrier& x : b) {
                    x.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                    x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    x.image = image;
                }
                const VkAccessFlags shaderAccess = VK_ACCESS_SHADER_READ_BIT | (layout == VK_IMAGE_LAYOUT_GENERAL ? VK_ACCESS_SHADER_WRITE_BIT : 0);
                // 밉 0 은 레이아웃 그대로 앞선 쓰기 뒤 조각 셰이더 읽기로, 밉 1 ~ 는 색 첨부로(앞이 무엇이었는지 모르므로 모든 단계 — blit 길과 같음)
                b[0].oldLayout = b[0].newLayout = layout;
                b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                b[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, firstLayer, layerCount };
                b[1].oldLayout = layout;
                b[1].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                b[1].srcAccessMask = b[0].srcAccessMask;
                b[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                b[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 1, mipLevels - 1, firstLayer, layerCount };
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
                for(uint32_t m = 1; m < mipLevels; ++m) {
                    const uint32_t w = yr::max(1u, width >> m), h = yr::max(1u, height >> m);
                    const VkViewport vp{ 0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f };
                    const VkRect2D area{ { 0, 0 }, { w, h } };
                    for(uint32_t l = firstLayer; l < firstLayer + layerCount; ++l) {
                        VkRenderPassBeginInfo bi{};
                        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
                        bi.renderPass = pass;
                        bi.framebuffer = framebuffers[l * mipLevels + m];
                        bi.renderArea = area;
                        vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                        vkCmdSetViewport(cmd, 0, 1, &vp);
                        vkCmdSetScissor(cmd, 0, 1, &area);
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &sets[l * mipLevels + m], 0, nullptr);
                        vkCmdDraw(cmd, 3, 1, 0, 0);
                        vkCmdEndRenderPass(cmd);
                    }
                    // 방금 그린 밉 → layout: 다음 밉의 원본(조각 셰이더)이자 뒤 노드의 셰이더 읽기(저장 텍스처는 쓰기도)
                    b[1].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    b[1].newLayout = layout;
                    b[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                    b[1].dstAccessMask = shaderAccess;
                    b[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, firstLayer, layerCount };
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0, 0, nullptr, 0, nullptr, 1, &b[1]);
                }
            }

            void record(VkCommandBuffer cmd) const {
                if(framebuffers) {
                    recordDraw(cmd);
                    return;
                }
                VkImageMemoryBarrier b[2]{};
                for(VkImageMemoryBarrier& x : b) {
                    x.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                    x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    x.image = image;
                }
                // 밉 0 → TRANSFER_SRC, 밉 1 ~ → TRANSFER_DST. 앞선 쓰기(업로드 복사·밉 0 에 그리기·저장 쓰기)와 읽기(셰이더가 밉 1 ~ 를 읽음 — 읽기
                // 뒤 쓰기) 모두의 뒤에 둡니다. 앞이 무엇이었는지 모르므로 모든 단계.
                b[0].oldLayout = b[1].oldLayout = layout;
                b[0].srcAccessMask = b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                b[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                b[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, firstLayer, layerCount };
                b[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 1, mipLevels - 1, firstLayer, layerCount };
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
                for(uint32_t m = 1; m < mipLevels; ++m) {
                    VkImageBlit r{};
                    r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, firstLayer, layerCount };
                    r.srcOffsets[1] = { int32_t(yr::max(1u, width >> (m - 1))), int32_t(yr::max(1u, height >> (m - 1))), 1 };
                    r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, firstLayer, layerCount };
                    r.dstOffsets[1] = { int32_t(yr::max(1u, width >> m)), int32_t(yr::max(1u, height >> m)), 1 };
                    vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_LINEAR);
                    if(m + 1 == mipLevels) break;
                    // 방금 쓴 밉을 다음 blit 의 원본으로(쓰기 뒤 읽기)
                    b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    b[0].subresourceRange.baseMipLevel = m;
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, b);
                }
                // 끝: 밉 0 ~ 끝-1 은 TRANSFER_SRC, 끝은 TRANSFER_DST → layout. 뒤 노드의 셰이더 읽기(저장 텍스처는 쓰기도)에
                const VkAccessFlags shaderAccess = VK_ACCESS_SHADER_READ_BIT | (layout == VK_IMAGE_LAYOUT_GENERAL ? VK_ACCESS_SHADER_WRITE_BIT : 0);
                b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                b[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels - 1, firstLayer, layerCount };
                b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mipLevels - 1, 1, firstLayer, layerCount };
                b[0].newLayout = b[1].newLayout = layout;
                b[0].dstAccessMask = b[1].dstAccessMask = shaderAccess;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, 2, b);
            }
        };

        /// 업로드 명령 버퍼와 거기 모은 것. 묶음이 없으면 생성 하나마다 열고 바로 제출합니다.
        struct UploadRecorder {
            VkCommandBuffer cmd{};                       // 열려 있는 명령 버퍼. 없으면 VK_NULL_HANDLE
            Array<VkBufferMemoryBarrier> releases; // TQ 일 때 끝에 칠 해제 배리어
            Array<VkBufferMemoryBarrier> acquireBuffers;   // TQ 일 때 그래픽스 큐에서 칠 짝 획득 배리어
            Array<VkImageMemoryBarrier> acquireImages;
            Array<MipChain> mipChains;             // 올린 뒤 그래픽스 큐에서 채울 밉 사슬(generateMips — TQ 면 획득 뒤, 아니면 업로드 끝)
            Array<VulkanObject*> stamps;           // 제출할 때 uploadSerial 을 찍을 것(스테이징 포함)
            uint32_t depth = 0;                          // beginUploadBatch 중첩 깊이
        };

        /// 핸들이 살아 있는 리소스(침입형 양방향 목록). 디바이스를 놓을 때 남은 것의 GPU 쪽을 강제로 놓는 데 씁니다.
        struct LiveList {
            VulkanObject* head = nullptr;
            uint32_t count = 0;

            void link(VulkanObject* o) {
                o->livePrev = nullptr;
                o->liveNext = head;
                if(head) head->livePrev = o;
                head = o;
                ++count;
            }
            void unlink(VulkanObject* o) {
                if(o->livePrev) o->livePrev->liveNext = o->liveNext;
                else head = o->liveNext;
                if(o->liveNext) o->liveNext->livePrev = o->livePrev;
                o->livePrev = o->liveNext = nullptr;
                --count;
            }
            /// o 의 것을 모두 가져옵니다(o 는 빔).
            void take(LiveList& o) {
                if(!o.head) return;
                VulkanObject* tail = o.head;
                while(tail->liveNext) tail = tail->liveNext;
                tail->liveNext = head;
                if(head) head->livePrev = tail;
                head = o.head;
                count += o.count;
                o = LiveList{};
            }
            /// 잃은 목록 from 의 o 를 지금 디바이스(generation)의 것으로 되돌립니다. GPU 쪽은 이미 다시 만든 뒤여야 합니다.
            void revive(VulkanObject* o, LiveList& from, uint32_t generation) {
                from.unlink(o);
                link(o);
                o->generation = generation;
                o->staleLogged = false;
#if YR_GPU_PROFILE
                if(!o->debugName.empty()) detail::gfxDebugNameChanged(o);
#endif
            }
        };
        /// 디바이스를 놓아 GPU 쪽이 비었는데 핸들이 살아 있는 것(spec-62). 디바이스를 다시 만들면 여기서 되살리므로 컨텍스트보다 오래 삽니다.
        LiveList lost;

        /// ShaderResourceType(나열 순서가 ABI) → Vulkan 디스크립터 타입.
        constexpr VkDescriptorType DESCRIPTOR_TYPES[] = {
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,           // STATIC_UBO
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,   // DYNAMIC_UBO
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,   // COMBINED_SAMPLER
            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,         // INPUT_ATTACHMENT
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,           // STATIC_STORAGE
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,   // DYNAMIC_STORAGE
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,            // SAMPLED_TEXTURE
            VK_DESCRIPTOR_TYPE_SAMPLER,                  // SAMPLER
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,            // STORAGE_TEXTURE
            VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,   // ACCELERATION_STRUCTURE(장치가 RAY_QUERY 일 때만 세트에 옴)
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,            // TEXTURE_TABLE(가변 개수 배열 — 표가 자기 풀에서 세트를 잡음, spec-34 IBc)
        };
        static_assert(std::size(DESCRIPTOR_TYPES) == SHADER_RESOURCE_TYPE_COUNT, "ShaderResourceType 를 고치면 이 표도 고칩니다");

        /// 세트 하나의 Vulkan 레이아웃. 바인딩 번호는 셰이더 컨테이너의 레이아웃 기술자에서 타이트 팩 규칙으로 다시 계산합니다
        /// (ShaderResourceType 순서대로 개수가 0 이 아닌 타입에만 0, 1, 2, …, 텍스처·샘플러 변수가 여럿이면 변수마다 — yr_shader_format.h
        /// "바인딩 모델"). 굽는 도구가 같은 규칙으로 검증했으므로 어긋날 수 없습니다. 세트를 만들 때(G2g) 이 객체의 bindings 를 읽습니다.
        static constexpr uint32_t SET_BINDING_MAX = SHADER_RESOURCE_TYPE_COUNT + 2 * (SHADER_SPLIT_ELEMENT_MAX - 1);
        struct SetLayoutEntry {
            struct Binding {
                ShaderResourceType resource;
                uint32_t binding;
                uint32_t count;              // 디스크립터 배열 크기
                VkDescriptorType type;
                uint32_t first;              // 그 타입 목록(세트의 textures 등)에서 이 바인딩의 첫 원소
            };
            uint16_t count[SHADER_RESOURCE_TYPE_COUNT]{};   // 열쇠: 타입별 개수
            uint32_t textureSplits = 0, samplerSplits = 0;  // 열쇠: 텍스처·샘플러 변수 나눔(바인딩이 갈림)
            uint32_t readonlyStorage = 0;                   // 열쇠: 읽기 전용 저장 버퍼 표시(Vulkan 은 같은 타입이지만 단계 간 일치 검사에 씀)
            uint8_t storageTextureFormat = 0;               // 열쇠: 저장 텍스처 포맷·접근(Vulkan 레이아웃에는 없지만, 포맷이 다른 세트를
            uint8_t storageTextureAccess = 0;               //       다른 표 항목으로 두어 바인딩 때 레이아웃 비교로 거름)
            uint8_t storageArray = 0;                       // 열쇠: 저장 텍스처가 image2DArray(spec-04r G10, 같은 까닭)
            uint8_t sampleType = 0;                         // 열쇠: 샘플 텍스처의 샘플 타입(ShaderBaseType, spec-04r G10c)
            VkShaderStageFlags stages = 0;                  // 열쇠: ALL_GRAPHICS 또는 COMPUTE
            VkDescriptorSetLayout layout{};
            Binding bindings[SET_BINDING_MAX]{};
            uint32_t bindingCount = 0;
        };

        /// 세트 레이아웃·파이프라인 레이아웃 표. 같은 기술자는 하나만 만들고 디바이스 수명 동안 둡니다(종류가 적어 참조를 세지 않음).
        /// 바인딩·push 범위의 단계 플래그는 실제로 쓰는 단계가 아니라 ALL_GRAPHICS(컴퓨트는 COMPUTE)라, 개수가 같은 세트는
        /// 어느 파이프라인에나 호환됩니다(세트를 셰이더 하나의 기술자로 만들어 다른 파이프라인에 묶을 수 있음).
        struct LayoutCache {
            struct PipelineLayoutEntry {
                const SetLayoutEntry* sets[SHADER_SET_COUNT]{};   // 앞에서부터 setCount 개. 선언하지 않은 세트는 빈 레이아웃
                uint32_t setCount = 0;
                uint32_t pushSize = 0;
                VkShaderStageFlags stages = 0;
                VkPipelineLayout layout{};
            };
            Array<UniquePtr<SetLayoutEntry>> sets;
            Array<UniquePtr<PipelineLayoutEntry>> pipelines;
            uint32_t tableSlots = 0;   // 자원 표 세트 레이아웃의 가변 개수 상한(VulkanContext::tableSlots)

            /// 기술자 하나의 세트 레이아웃(없으면 만듦). 실패하면 *out 을 건드리지 않습니다.
            VkResult acquireSet(VkDevice device, const ShaderSetLayout& desc, VkShaderStageFlags stages, const SetLayoutEntry** out) {
                // 자원 표(spec-34 IBc): 세트를 통째로 차지하는 가변 개수 SAMPLED_IMAGE 배열 하나(VARIABLE_DESCRIPTOR_COUNT, 상한 tableSlots).
                // 그래픽스·컴퓨트가 같은 표 세트를 묶도록 단계는 늘 ALL_GRAPHICS | COMPUTE 이고, 표 레이아웃은 장치에 하나입니다.
                constexpr uint32_t TABLE = static_cast<uint32_t>(ShaderResourceType::TEXTURE_TABLE);
                if(desc.count[TABLE]) {
                    const VkShaderStageFlags all = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;
                    for(const auto& e : sets) {
                        if(e->count[TABLE]) {
                            *out = e.get();
                            return VK_SUCCESS;
                        }
                    }
                    if(tableSlots == 0) return VK_ERROR_FEATURE_NOT_PRESENT;   // 모듈 생성이 걸렀으므로 닿지 않음
                    auto e = makeUnique<SetLayoutEntry>();
                    e->count[TABLE] = 1;
                    e->stages = all;
                    e->bindings[0] = { ShaderResourceType::TEXTURE_TABLE, 0, tableSlots, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 0 };
                    e->bindingCount = 1;
                    VkDescriptorSetLayoutBinding vb{};
                    vb.binding = 0;
                    vb.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                    vb.descriptorCount = tableSlots;
                    vb.stageFlags = all;
                    const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
                    VkDescriptorSetLayoutBindingFlagsCreateInfo fi{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO };
                    fi.bindingCount = 1;
                    fi.pBindingFlags = &flags;
                    VkDescriptorSetLayoutCreateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
                    info.pNext = &fi;
                    info.bindingCount = 1;
                    info.pBindings = &vb;
                    const VkResult r = vkCreateDescriptorSetLayout(device, &info, nullptr, &e->layout);
                    if(r != VK_SUCCESS) return r;
                    *out = e.get();
                    sets.pushBack(std::move(e));
                    return VK_SUCCESS;
                }
                for(const auto& e : sets) {
                    if(e->stages == stages && e->readonlyStorage == desc.readonlyStorage
                        && e->storageTextureFormat == desc.storageTextureFormat && e->storageTextureAccess == desc.storageTextureAccess && e->storageArray == desc.storageArray && e->sampleType == desc.sampleType
                        && e->textureSplits == desc.textureSplits && e->samplerSplits == desc.samplerSplits
                        && std::memcmp(e->count, desc.count, sizeof(e->count)) == 0) {
                        *out = e.get();
                        return VK_SUCCESS;
                    }
                }
                auto e = makeUnique<SetLayoutEntry>();
                std::memcpy(e->count, desc.count, sizeof(e->count));
                e->readonlyStorage = desc.readonlyStorage;
                e->storageTextureFormat = desc.storageTextureFormat;
                e->storageTextureAccess = desc.storageTextureAccess;
                e->storageArray = desc.storageArray;
                e->sampleType = desc.sampleType;
                e->textureSplits = desc.textureSplits;
                e->samplerSplits = desc.samplerSplits;
                e->stages = stages;
                VkDescriptorSetLayoutBinding vb[SET_BINDING_MAX]{};
                for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    if(desc.count[t] == 0) continue;
                    const ShaderResourceType type = static_cast<ShaderResourceType>(t);
                    const uint32_t splits = type == ShaderResourceType::SAMPLED_TEXTURE ? desc.textureSplits
                        : type == ShaderResourceType::SAMPLER ? desc.samplerSplits : 0u;
                    // 변수마다 바인딩 하나: 원소 [first, 다음 나눔 또는 끝)
                    for(uint32_t first = 0; first < desc.count[t];) {
                        uint32_t end = first + 1;
                        while(end < desc.count[t] && !(end < SHADER_SPLIT_ELEMENT_MAX && ((splits >> end) & 1u))) ++end;
                        const uint32_t b = e->bindingCount++;
                        e->bindings[b] = { type, b, end - first, DESCRIPTOR_TYPES[t], first };
                        vb[b].binding = b;
                        vb[b].descriptorType = DESCRIPTOR_TYPES[t];
                        vb[b].descriptorCount = end - first;
                        // 입력 첨부는 조각 단계에서만 보일 수 있습니다(VUID-VkDescriptorSetLayoutBinding-descriptorType-01510)
                        vb[b].stageFlags = type == ShaderResourceType::INPUT_ATTACHMENT ? VkShaderStageFlags(VK_SHADER_STAGE_FRAGMENT_BIT) : stages;
                        first = end;
                    }
                }
                VkDescriptorSetLayoutCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
                info.bindingCount = e->bindingCount;
                info.pBindings = vb;
                const VkResult r = vkCreateDescriptorSetLayout(device, &info, nullptr, &e->layout);
                if(r != VK_SUCCESS) return r;
                *out = e.get();
                sets.pushBack(std::move(e));
                return VK_SUCCESS;
            }

            /// 세트 레이아웃들(앞에서부터 setCount 개)과 push 크기의 파이프라인 레이아웃(없으면 만듦). 실패하면 *out 을 건드리지 않습니다.
            VkResult acquirePipeline(VkDevice device, const SetLayoutEntry* const* setLayouts, uint32_t setCount, uint32_t pushSize,
                VkShaderStageFlags stages, const PipelineLayoutEntry** out) {
                for(const auto& e : pipelines) {
                    if(e->setCount == setCount && e->pushSize == pushSize && e->stages == stages
                        && yr::equal(setLayouts, setLayouts + setCount, e->sets)) {
                        *out = e.get();
                        return VK_SUCCESS;
                    }
                }
                auto e = makeUnique<PipelineLayoutEntry>();
                VkDescriptorSetLayout vl[SHADER_SET_COUNT]{};
                for(uint32_t i = 0; i < setCount; ++i) {
                    e->sets[i] = setLayouts[i];
                    vl[i] = setLayouts[i]->layout;
                }
                e->setCount = setCount;
                e->pushSize = pushSize;
                e->stages = stages;
                VkPushConstantRange range{ stages, 0, pushSize };
                VkPipelineLayoutCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                info.setLayoutCount = setCount;
                info.pSetLayouts = vl;
                info.pushConstantRangeCount = pushSize ? 1 : 0;
                info.pPushConstantRanges = &range;
                const VkResult r = vkCreatePipelineLayout(device, &info, nullptr, &e->layout);
                if(r != VK_SUCCESS) return r;
                *out = e.get();
                pipelines.pushBack(std::move(e));
                return VK_SUCCESS;
            }

            void destroy(VkDevice device) {
                for(const auto& e : pipelines) vkDestroyPipelineLayout(device, e->layout, nullptr);
                for(const auto& e : sets) vkDestroyDescriptorSetLayout(device, e->layout, nullptr);
                pipelines.clear();
                sets.clear();
            }
        };

        /// 사슬 배치(detail::ChainLayout)의 VkRenderPass 생성 정보. 파이프라인용 호환 패스(RenderPassCache)와 실제 사슬(RenderPassChain)이
        /// 같은 구조여야 호환이라(서브패스·참조·의존성까지 같아야 함 — 불러오기·저장·레이아웃만 달라도 됨) 이 한 곳에서 짓습니다.
        /// 첨부 순서: 있는 색 첨부(번호 순) 다음 깊이. 서브패스 k 의 색 참조는 칸 a = 사슬 첨부 a(빈 칸 UNUSED, location 과 같음), 입력 참조 j 는
        /// inputMask 의 j 번째 비트(셰이더의 배열 칸 j, 깊이 입력이면 마지막 칸이 깊이 첨부 — DEPTH_STENCIL_READ_ONLY, 깊이 참조 없음).
        /// 쓰지 않는 서브패스 사이(처음·마지막 참조 사이)의 첨부는 보존합니다.
        /// 의존성: 앞 서브패스 i → 뒤 서브패스 k 마다 하나(첨부 쓰기 → 입력 읽기·첨부 읽기·쓰기, 같은 픽셀이라 BY_REGION).
        /// 처음·마지막 레이아웃은 첨부 레이아웃이고(사슬 밖 넘김은 노드의 배리어), 불러오기·저장은 DONT_CARE 로 두니 실제 사슬이 덮어씁니다.
        /// only 를 주면 엮지 않는 판(YR_CHAIN_UNMERGED — 시험용): 서브패스 only 하나만, 그 서브패스가 참조하는 첨부만 담습니다(att 칸은 사슬
        /// 첨부 번호 순으로 당김 — attIndex 가 바뀜, 색 참조 칸은 그대로 location). 보존 없음, 의존성은 앞 패스 → 0 하나(VK_SUBPASS_EXTERNAL).
        /// 표본 > 1(spec-04q G9c): 첨부는 그 표본 수이고, resolveMask 의 색 첨부 a 마다 단일 표본 resolve 첨부를 뒤(깊이 다음, 번호 순)에 두어
        /// a 를 마지막으로 쓰는 서브패스의 pResolveAttachments 로 겁니다(엮지 않는 판은 only 가 그 서브패스일 때만 담음 — resolveIndex).
        /// 안에 자기 배열을 가리키는 포인터가 있어 복사하지 않습니다.
        VkFormat toVkFormat(TextureFormat format);   // 텍스처 절
        struct ChainPassDescription {
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            static constexpr uint32_t MAX_COLOR = TargetLayout::MAX_COLOR_TARGETS;
            static constexpr uint32_t MAX_ATT = MAX_COLOR * 2 + 1;   // 색 본체·깊이·resolve
            VkAttachmentDescription att[MAX_ATT]{};
            uint32_t attCount = 0;
            uint32_t attIndex[MAX_COLOR]{};      // 사슬 색 첨부 a → att 칸(없는 첨부는 VK_ATTACHMENT_UNUSED)
            uint32_t depthIndex = VK_ATTACHMENT_UNUSED;
            uint32_t resolveIndex[MAX_COLOR]{};  // 표본 > 1: 색 첨부 a 의 resolve 첨부 칸(없으면 VK_ATTACHMENT_UNUSED)
            VkAttachmentReference colorRefs[MAX_SUB][MAX_COLOR]{};
            VkAttachmentReference resolveRefs[MAX_SUB][MAX_COLOR]{};
            VkAttachmentReference inputRefs[MAX_SUB][MAX_COLOR + 1]{};
            VkAttachmentReference depthRefs[MAX_SUB]{};
            uint32_t preserve[MAX_SUB][MAX_COLOR + 1]{};
            VkSubpassDescription subs[MAX_SUB]{};
            VkSubpassDependency deps[MAX_SUB * (MAX_SUB - 1) / 2]{};
            VkRenderPassCreateInfo info{};

            ChainPassDescription(const ChainPassDescription&) = delete;
            ChainPassDescription& operator=(const ChainPassDescription&) = delete;

            explicit ChainPassDescription(const detail::ChainLayout& l, uint32_t only = UINT32_MAX) {
                const bool single = only != UINT32_MAX;
                const uint32_t referenced = single ? l.subpasses[only].colorMask | l.subpasses[only].inputMask : ~0u;
                const VkSampleCountFlagBits samples = static_cast<VkSampleCountFlagBits>(l.samples);
                for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                    attIndex[a] = VK_ATTACHMENT_UNUSED;
                    resolveIndex[a] = VK_ATTACHMENT_UNUSED;
                    if(l.color[a] == TextureFormat::NONE || !((referenced >> a) & 1u)) continue;
                    attIndex[a] = attCount;
                    VkAttachmentDescription& d = att[attCount++];
                    d.format = toVkFormat(l.color[a]);
                    d.samples = samples;
                    d.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    d.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    d.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    d.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    d.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    d.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                }
                if(l.depth != TextureFormat::NONE && (!single || l.subpasses[only].depth != SubpassDepth::NONE)) {
                    depthIndex = attCount;
                    VkAttachmentDescription& d = att[attCount++];
                    d.format = toVkFormat(l.depth);
                    d.samples = samples;
                    d.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    d.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    d.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    d.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    d.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                    d.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                }
                // 첨부마다 처음·마지막으로 참조하는 서브패스(보존 범위)
                uint32_t first[MAX_COLOR + 1], last[MAX_COLOR + 1];
                for(uint32_t i = 0; i <= MAX_COLOR; ++i) { first[i] = UINT32_MAX; last[i] = 0; }
                for(uint32_t k = 0; k < l.subpassCount; ++k) {
                    const detail::ChainLayout::Subpass& s = l.subpasses[k];
                    for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                        if(!(((s.colorMask | s.inputMask) >> a) & 1u)) continue;
                        first[a] = yr::min(first[a], k);
                        last[a] = yr::max(last[a], k);
                    }
                    if(s.depth != SubpassDepth::NONE) {
                        first[MAX_COLOR] = yr::min(first[MAX_COLOR], k);
                        last[MAX_COLOR] = yr::max(last[MAX_COLOR], k);
                    }
                }
                // resolve 첨부(표본 > 1): 색 첨부 a 를 마지막으로 쓰는 서브패스에서
                uint32_t lastWrite[MAX_COLOR];
                for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                    lastWrite[a] = UINT32_MAX;
                    for(uint32_t k = 0; k < l.subpassCount; ++k) if((l.subpasses[k].colorMask >> a) & 1u) lastWrite[a] = k;
                }
                for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                    if(!((l.resolveMask >> a) & 1u) || lastWrite[a] == UINT32_MAX || (single && only != lastWrite[a])) continue;
                    resolveIndex[a] = attCount;
                    VkAttachmentDescription& d = att[attCount++];
                    d.format = toVkFormat(l.color[a]);
                    d.samples = VK_SAMPLE_COUNT_1_BIT;
                    d.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    d.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    d.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    d.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    d.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    d.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                }
                uint32_t depCount = 0;
                const uint32_t k0 = single ? only : 0, k1 = single ? only + 1 : l.subpassCount;
                for(uint32_t k = k0; k < k1; ++k) {
                    const detail::ChainLayout::Subpass& s = l.subpasses[k];
                    const uint32_t q = k - k0;   // 이 설명 안의 서브패스 칸
                    uint32_t colorCount = 0, inputCount = 0, preserveCount = 0;
                    for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                        if((s.colorMask >> a) & 1u) {
                            for(; colorCount < a; ++colorCount) colorRefs[q][colorCount] = { VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED };
                            colorRefs[q][colorCount++] = { attIndex[a], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                        }
                        if((s.inputMask >> a) & 1u) inputRefs[q][inputCount++] = { attIndex[a], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                        if(!(((s.colorMask | s.inputMask) >> a) & 1u) && attIndex[a] != VK_ATTACHMENT_UNUSED && !single && first[a] < k && k < last[a]) {
                            preserve[q][preserveCount++] = attIndex[a];
                        }
                    }
                    if(s.depth == SubpassDepth::NONE && depthIndex != VK_ATTACHMENT_UNUSED && !single && first[MAX_COLOR] < k && k < last[MAX_COLOR]) {
                        preserve[q][preserveCount++] = depthIndex;
                    }
                    if(s.depth == SubpassDepth::INPUT) inputRefs[q][inputCount++] = { depthIndex, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
                    const bool depthAttached = s.depth == SubpassDepth::READ_WRITE || s.depth == SubpassDepth::READ_ONLY;
                    depthRefs[q] = { depthIndex, s.depth == SubpassDepth::READ_ONLY ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                                                    : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
                    VkSubpassDescription& d = subs[q];
                    d.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                    d.colorAttachmentCount = colorCount;
                    d.pColorAttachments = colorRefs[q];
                    bool resolves = false;   // 이 서브패스가 마지막으로 쓰는 resolve 첨부가 있음(칸 = 색 참조 칸)
                    for(uint32_t a = 0; a < colorCount; ++a) {
                        const bool here = ((s.colorMask >> a) & 1u) && resolveIndex[a] != VK_ATTACHMENT_UNUSED && lastWrite[a] == k;
                        resolveRefs[q][a] = here ? VkAttachmentReference{ resolveIndex[a], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }
                                                 : VkAttachmentReference{ VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED };
                        resolves = resolves || here;
                    }
                    d.pResolveAttachments = resolves ? resolveRefs[q] : nullptr;
                    d.inputAttachmentCount = inputCount;
                    d.pInputAttachments = inputRefs[q];
                    d.pDepthStencilAttachment = depthAttached ? &depthRefs[q] : nullptr;
                    d.preserveAttachmentCount = preserveCount;
                    d.pPreserveAttachments = preserve[q];
                    for(uint32_t i = single ? k : 0; i < k + (single ? 1u : 0u); ++i) {
                        VkSubpassDependency& e = deps[depCount++];
                        e.srcSubpass = single ? VK_SUBPASS_EXTERNAL : i;   // 엮지 않는 판: 앞 서브패스의 패스 → 이 패스
                        e.dstSubpass = q;
                        // 조각 셰이더 단계: 앞 서브패스가 입력으로 읽은 첨부를 뒤에서 쓰는 읽기 뒤 쓰기(WAR — 실행 의존만, 접근 마스크 없음)
                        e.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                            | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
                        e.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                            | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
                        e.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                        e.dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                            | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                        e.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
                    }
                }
                info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
                info.attachmentCount = attCount;
                info.pAttachments = att;
                info.subpassCount = k1 - k0;
                info.pSubpasses = subs;
                info.dependencyCount = depCount;
                info.pDependencies = deps;
            }
        };

        /// TargetLayout → 호환 렌더 패스. Vulkan 1.0 은 파이프라인을 만들 때 렌더 패스가 필요하고, 호환은 첨부의 포맷·표본 수와
        /// 서브패스 구조만 봅니다(불러오기·저장·레이아웃은 무관). 그래서 그 값만으로 만든 패스를 표에 두고 파이프라인 생성에 씁니다.
        /// 실제로 그리는 패스(G3)는 같은 배치로 자기 패스를 만들면 이 파이프라인과 호환됩니다.
        struct RenderPassCache {
            struct Entry {
                TargetLayout key;
                VkRenderPass pass{};
            };
            Array<Entry> entries;

            /// 포맷은 검사가 끝난 것이어야 합니다(색은 앞에서부터, 깊이는 깊이 포맷). 실패하면 *out 을 건드리지 않습니다.
            VkResult acquire(VkDevice device, const TargetLayout& key, const VkFormat* colorFormats, uint32_t colorCount, VkFormat depthFormat, VkRenderPass* out) {
                for(const Entry& e : entries) {
                    if(e.key == key) {
                        *out = e.pass;
                        return VK_SUCCESS;
                    }
                }
                VkAttachmentDescription att[TargetLayout::MAX_COLOR_TARGETS + 1]{};
                VkAttachmentReference colorRefs[TargetLayout::MAX_COLOR_TARGETS]{};
                VkAttachmentReference depthRef{};
                for(uint32_t i = 0; i < colorCount + (depthFormat ? 1 : 0); ++i) {
                    const bool depth = i == colorCount;
                    att[i].format = depth ? depthFormat : colorFormats[i];
                    att[i].samples = static_cast<VkSampleCountFlagBits>(key.samples);
                    att[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    att[i].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    att[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    att[i].finalLayout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    if(depth) depthRef = { i, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
                    else colorRefs[i] = { i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                }
                VkSubpassDescription sub{};
                sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                sub.colorAttachmentCount = colorCount;
                sub.pColorAttachments = colorRefs;
                sub.pDepthStencilAttachment = depthFormat ? &depthRef : nullptr;
                VkRenderPassCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
                info.attachmentCount = colorCount + (depthFormat ? 1 : 0);
                info.pAttachments = att;
                info.subpassCount = 1;
                info.pSubpasses = &sub;
                VkRenderPass pass{};
                const VkResult r = vkCreateRenderPass(device, &info, nullptr, &pass);
                if(r != VK_SUCCESS) return r;
                entries.pushBack({ key, pass });
                *out = pass;
                return VK_SUCCESS;
            }

            /// 사슬 배치 번호 id 의 호환 패스(서브패스 전부). 표의 열쇠는 chain 만 채운 TargetLayout 입니다.
            /// only 를 주면 엮지 않는 판(서브패스 only 하나의 패스, 열쇠의 subpass = only).
            VkResult acquireChain(VkDevice device, uint32_t id, const detail::ChainLayout& layout, uint32_t only, VkRenderPass* out) {
                TargetLayout key;
                key.color[0] = TextureFormat::NONE;
                key.chain = id;
                key.subpass = only == UINT32_MAX ? 0 : only;
                for(const Entry& e : entries) {
                    if(e.key == key) {
                        *out = e.pass;
                        return VK_SUCCESS;
                    }
                }
                const ChainPassDescription d(layout, only);
                VkRenderPass pass{};
                const VkResult r = vkCreateRenderPass(device, &d.info, nullptr, &pass);
                if(r != VK_SUCCESS) return r;
                entries.pushBack({ key, pass });
                *out = pass;
                return VK_SUCCESS;
            }

            void destroy(VkDevice device) {
                for(const Entry& e : entries) vkDestroyRenderPass(device, e.pass, nullptr);
                entries.clear();
            }
        };

        /// 디스크립터 풀 블록들. 블록은 세트 SETS_PER_BLOCK 개분이고 FREE 비트라 세트를 하나씩 돌려받습니다.
        /// Vulkan 1.0 은 풀이 모자랄 때 어떤 오류가 나는지 정해 두지 않았으므로(OUT_OF_POOL_MEMORY 는 1.1), 블록마다 남은 세트 수와
        /// 타입별 디스크립터 수를 직접 세어 넘치게 할당하지 않습니다. 세트 하나가 블록 기본 크기보다 크면 그 크기의 블록을 따로 만듭니다.
        struct DescriptorPools {
            static constexpr uint32_t SETS_PER_BLOCK = 256;
            struct Block {
                VkDescriptorPool pool{};
                uint32_t sets = 0;                                // 남은 세트 수
                uint32_t count[SHADER_RESOURCE_TYPE_COUNT]{};     // 남은 타입별 디스크립터 수
            };
            Array<UniquePtr<Block>> blocks;

            /// layout 의 세트 하나. 실패하면 *set·*block 을 건드리지 않습니다.
            VkResult allocate(VkDevice device, const SetLayoutEntry& layout, VkDescriptorSet* set, Block** block) {
                for(const auto& b : blocks) {
                    bool fits = b->sets > 0;
                    for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) fits = fits && b->count[t] >= layout.count[t];
                    if(!fits) continue;
                    if(allocateFrom(device, *b, layout, set) == VK_SUCCESS) {   // 조각나 실패하면 다음 블록
                        *block = b.get();
                        return VK_SUCCESS;
                    }
                }
                // 새 블록: 타입마다 세트당 넉넉한 기본값(UBO 2·동적 UBO 1·저장 버퍼 1·동적 저장 버퍼 1·텍스처 4·샘플러 2·저장 텍스처 1
                // → × 세트 수), 이 세트가 더 크면 그만큼. 가속 구조는 그 확장을 켠 장치에서만 풀에 둘 수 있어 기본값이 0 이고, 그 타입을 쓰는
                // 세트가 처음 올 때 세트 16 개분을 둡니다(세트 1 광선 판 — 씬·조합마다 하나라 적음).
                constexpr uint32_t PER_SET[SHADER_RESOURCE_TYPE_COUNT] = { 2, 1, 0, 0, 1, 1, 4, 2, 1, 0, 0 };   // 표는 자기 풀(TableState)
                constexpr uint32_t ACCEL = static_cast<uint32_t>(ShaderResourceType::ACCELERATION_STRUCTURE);
                auto b = makeUnique<Block>();
                b->sets = SETS_PER_BLOCK;
                VkDescriptorPoolSize sizes[SHADER_RESOURCE_TYPE_COUNT]{};
                uint32_t sizeCount = 0;
                for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    b->count[t] = yr::max<uint32_t>(PER_SET[t] * SETS_PER_BLOCK, t == ACCEL ? layout.count[t] * 16u : layout.count[t]);
                    if(b->count[t] == 0) continue;
                    sizes[sizeCount++] = { DESCRIPTOR_TYPES[t], b->count[t] };
                }
                VkDescriptorPoolCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
                info.maxSets = b->sets;
                info.poolSizeCount = sizeCount;
                info.pPoolSizes = sizes;
                VkResult r = vkCreateDescriptorPool(device, &info, nullptr, &b->pool);
                if(r != VK_SUCCESS) return r;
                r = allocateFrom(device, *b, layout, set);
                if(r != VK_SUCCESS) {
                    vkDestroyDescriptorPool(device, b->pool, nullptr);
                    return r;
                }
                *block = b.get();
                blocks.pushBack(std::move(b));
                return VK_SUCCESS;
            }

            VkResult allocateFrom(VkDevice device, Block& b, const SetLayoutEntry& layout, VkDescriptorSet* set) {
                VkDescriptorSetAllocateInfo ai{};
                ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                ai.descriptorPool = b.pool;
                ai.descriptorSetCount = 1;
                ai.pSetLayouts = &layout.layout;
                const VkResult r = vkAllocateDescriptorSets(device, &ai, set);
                if(r != VK_SUCCESS) return r;
                --b.sets;
                for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) b.count[t] -= layout.count[t];
                return VK_SUCCESS;
            }

            void free(VkDevice device, Block& b, const SetLayoutEntry& layout, VkDescriptorSet set) {
                vkFreeDescriptorSets(device, b.pool, 1, &set);
                ++b.sets;
                for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) b.count[t] += layout.count[t];
            }

            void destroy(VkDevice device) {
                for(const auto& b : blocks) vkDestroyDescriptorPool(device, b->pool, nullptr);
                blocks.clear();
            }
        };

        struct PassData;   // 노드 상태(아래 패스 노드 절)
        struct ChainObject;   // 렌더 패스 사슬(아래 사슬 절)

        /// MSAA resolve(spec-04q G9b)의 장치 공용 객체. 고정 기능 깊이 resolve(1.2 depthStencilResolve)의 함수·모드와, 셰이더 resolve 의
        /// 본체 하나를 읽는 세트 레이아웃·파이프라인 레이아웃·셰이더 모듈, (결과 포맷, 종류)마다 결과 하나짜리 렌더 패스와 파이프라인.
        /// 셰이더 쪽은 처음 쓸 때 만들고 디바이스와 함께 놓습니다. MIPGEN 은 밉 생성 그리기 길(spec-38 GB② — 선형 blit 이 안 되는 포맷이나
        /// YR_VK_MIPGEN_DRAW, mipgen.frag 가 윗 밉 하나·층 하나를 읽음)이 같은 세트 꼴(텍스처 하나)이라 함께 둡니다.
        struct ResolveKit {
            enum Kind : uint32_t { COLOR_SAMPLE_ZERO, DEPTH_NEAREST, DEPTH_SAMPLE_ZERO, DEPTH_FARTHEST, MIPGEN, KIND_COUNT };
            struct Entry {
                VkFormat format;
                uint32_t kind;
                VkRenderPass pass;
                VkPipeline pipeline;
            };
            PFN_vkCreateRenderPass2 createRenderPass2 = nullptr;   // 1.2 이고 깊이 resolve 가 표본 0·최소·최대를 다 하면(아니면 셰이더)
            VkResolveModeFlags stencilModes = 0;                  // D24S8 의 스텐실 resolve 모드(supportedStencilResolveModes)
            bool independentResolveNone = false;                  // 스텐실을 resolve 하지 않고(NONE) 깊이만
            bool independentResolve = false;                      // 깊이·스텐실 모드가 달라도 됨
            VkDescriptorSetLayout setLayout{};
            VkPipelineLayout layout{};
            VkShaderModule vert{};
            VkShaderModule frag[KIND_COUNT]{};
            Array<Entry> entries;

            /// (포맷, 종류)의 렌더 패스·파이프라인. 없으면 만들고, 실패하면 nullptr(*r 에 결과).
            const Entry* get(VkDevice dev, VkFormat format, uint32_t kind, VkResult* r) {
                for(const Entry& e : entries) if(e.format == format && e.kind == kind) return &e;
                *r = VK_SUCCESS;
                if(!setLayout) {
                    VkDescriptorSetLayoutBinding b{};
                    b.binding = 0;
                    b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                    b.descriptorCount = 1;
                    b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
                    VkDescriptorSetLayoutCreateInfo li{};
                    li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
                    li.bindingCount = 1;
                    li.pBindings = &b;
                    *r = vkCreateDescriptorSetLayout(dev, &li, nullptr, &setLayout);
                    if(*r != VK_SUCCESS) { setLayout = VK_NULL_HANDLE; return nullptr; }
                }
                if(!layout) {
                    VkPipelineLayoutCreateInfo pi{};
                    pi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                    pi.setLayoutCount = 1;
                    pi.pSetLayouts = &setLayout;
                    *r = vkCreatePipelineLayout(dev, &pi, nullptr, &layout);
                    if(*r != VK_SUCCESS) { layout = VK_NULL_HANDLE; return nullptr; }
                }
                // 셰이더 모듈: 구운 컨테이너의 SPIR-V(바이트 정렬 보장이 없어 단어로 옮김)
                const unsigned char* const blobData[KIND_COUNT + 1] = { msaa_resolve_color_frag_yrsh, msaa_resolve_depth_nearest_frag_yrsh,
                    msaa_resolve_depth_sample0_frag_yrsh, msaa_resolve_depth_farthest_frag_yrsh, mipgen_frag_yrsh, msaa_resolve_vert_yrsh };
                const size_t blobSize[KIND_COUNT + 1] = { msaa_resolve_color_frag_yrsh_size, msaa_resolve_depth_nearest_frag_yrsh_size,
                    msaa_resolve_depth_sample0_frag_yrsh_size, msaa_resolve_depth_farthest_frag_yrsh_size, mipgen_frag_yrsh_size,
                    msaa_resolve_vert_yrsh_size };
                for(uint32_t k : { kind, uint32_t(KIND_COUNT) }) {
                    VkShaderModule& m = k == KIND_COUNT ? vert : frag[k];
                    if(m) continue;
                    ShaderBlob blob;
                    size_t size = 0;
                    const void* code = ShaderBlob::open(blobData[k], blobSize[k], &blob) == ShaderBlob::Result::OK ? blob.code(ShaderTarget::SPIRV, &size) : nullptr;
                    if(!code || size % 4) { *r = VK_ERROR_INITIALIZATION_FAILED; return nullptr; }
                    Array<uint32_t> words(size / 4);
                    std::memcpy(words.data(), code, size);
                    VkShaderModuleCreateInfo mi{};
                    mi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                    mi.codeSize = size;
                    mi.pCode = words.data();
                    *r = vkCreateShaderModule(dev, &mi, nullptr, &m);
                    if(*r != VK_SUCCESS) { m = VK_NULL_HANDLE; return nullptr; }
                }
                // 결과 하나짜리 렌더 패스(내용은 다 덮으니 불러오기 상관없음, 처음·마지막 레이아웃은 첨부 레이아웃 — 넘김은 패스 밖 배리어)
                const bool depth = kind != COLOR_SAMPLE_ZERO && kind != MIPGEN;
                const VkImageLayout attLayout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                VkAttachmentDescription att{};
                att.format = format;
                att.samples = VK_SAMPLE_COUNT_1_BIT;
                att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                att.initialLayout = attLayout;
                att.finalLayout = attLayout;
                const VkAttachmentReference ref{ 0, attLayout };
                VkSubpassDescription sub{};
                sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                sub.colorAttachmentCount = depth ? 0 : 1;
                sub.pColorAttachments = depth ? nullptr : &ref;
                sub.pDepthStencilAttachment = depth ? &ref : nullptr;
                VkRenderPassCreateInfo rpi{};
                rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
                rpi.attachmentCount = 1;
                rpi.pAttachments = &att;
                rpi.subpassCount = 1;
                rpi.pSubpasses = &sub;
                Entry e{ format, kind, VK_NULL_HANDLE, VK_NULL_HANDLE };
                *r = vkCreateRenderPass(dev, &rpi, nullptr, &e.pass);
                if(*r != VK_SUCCESS) return nullptr;
                // 파이프라인: 정점 입력 없음, 전체 화면 삼각형, 깊이는 늘 통과·쓰기(gl_FragDepth), 색은 섞지 않고 다 씀
                VkPipelineShaderStageCreateInfo stages[2]{};
                stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                stages[0].module = vert;
                stages[0].pName = "main";
                stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[1].module = frag[kind];
                stages[1].pName = "main";
                VkPipelineVertexInputStateCreateInfo vin{};
                vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
                VkPipelineInputAssemblyStateCreateInfo ia{};
                ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
                ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                VkPipelineViewportStateCreateInfo vp{};
                vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
                vp.viewportCount = 1;
                vp.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo rs{};
                rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
                rs.polygonMode = VK_POLYGON_MODE_FILL;
                rs.cullMode = VK_CULL_MODE_NONE;
                rs.lineWidth = 1.0f;
                VkPipelineMultisampleStateCreateInfo ms{};
                ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
                ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineDepthStencilStateCreateInfo ds{};
                ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
                ds.depthTestEnable = depth ? VK_TRUE : VK_FALSE;
                ds.depthWriteEnable = depth ? VK_TRUE : VK_FALSE;
                ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
                VkPipelineColorBlendAttachmentState cba{};
                cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                VkPipelineColorBlendStateCreateInfo cb{};
                cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
                cb.attachmentCount = depth ? 0 : 1;
                cb.pAttachments = &cba;
                const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
                VkPipelineDynamicStateCreateInfo dy{};
                dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
                dy.dynamicStateCount = 2;
                dy.pDynamicStates = dyn;
                VkGraphicsPipelineCreateInfo gi{};
                gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                gi.stageCount = 2;
                gi.pStages = stages;
                gi.pVertexInputState = &vin;
                gi.pInputAssemblyState = &ia;
                gi.pViewportState = &vp;
                gi.pRasterizationState = &rs;
                gi.pMultisampleState = &ms;
                gi.pDepthStencilState = &ds;
                gi.pColorBlendState = &cb;
                gi.pDynamicState = &dy;
                gi.layout = layout;
                gi.renderPass = e.pass;
                *r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gi, nullptr, &e.pipeline);
                if(*r != VK_SUCCESS) {
                    vkDestroyRenderPass(dev, e.pass, nullptr);
                    return nullptr;
                }
                entries.pushBack(e);
                return &entries.back();
            }

            void destroy(VkDevice dev) {
                for(const Entry& e : entries) {
                    vkDestroyPipeline(dev, e.pipeline, nullptr);
                    vkDestroyRenderPass(dev, e.pass, nullptr);
                }
                for(VkShaderModule m : frag) vkDestroyShaderModule(dev, m, nullptr);
                vkDestroyShaderModule(dev, vert, nullptr);
                vkDestroyPipelineLayout(dev, layout, nullptr);
                vkDestroyDescriptorSetLayout(dev, setLayout, nullptr);
                *this = ResolveKit{};
            }
        };

        struct VulkanContext {
            VkInstance instance{};
#if YR_GPU_PROFILE
            // GPU 측정(spec-29 GT ②a·③a): 모듈이 원한 것(인스턴스를 만들 때 한 번 물음), 장치에 켠 통계 기능, 인스턴스에 켠 debug utils
            GpuProfileVulkanWants profileWants{};
            bool profileStats = false;
            bool profileDebugUtils = false;
#endif
            VkDebugUtilsMessengerEXT messenger{};   // 디버그 빌드에서 검증 레이어가 있을 때만
            VkPhysicalDevice gpu{};                 // switchDevice 가 후보를 다 쓰면 VK_NULL_HANDLE
            VkDevice device{};
            uint32_t graphicsFamily = 0;            // present 도 이 계열로 합니다
            VkQueue graphicsQueue{};
            Array<VkPhysicalDevice> excluded; // 디바이스를 만들 수 없었거나 메인 창에 present 할 수 없었던 GPU
            uint32_t generation = 0;                // 디바이스를 만들 때마다 +1

            // ---- 리소스 (디바이스와 함께 만들고 함께 놓음) ----
            VkPhysicalDeviceLimits limits{};
            GfxLimits gfxLimits{};                  // Graphics::limits(spec-19). 생성·기록 검사도 이 칸을 봅니다(createResourceObjects 가 채움)
            VmaAllocator vma{};
            bool lazyMemory = false;                // LAZILY_ALLOCATED 메모리 형이 있음(버리는 첨부를 지연 할당으로)
            bool noLazyTargets = false;             // 측정용 YR_VK_NO_LAZY=1: 버리는 첨부(MSAA 본체 포함)도 지연 할당 없이 보통 메모리로
            bool chainUnmerged = false;             // 시험용 YR_CHAIN_UNMERGED=1: 사슬을 서브패스마다 따로 렌더 패스로(merged() 거짓)
            QueueTimeline gq;                       // 그래픽스 큐. 노드와(TQ 가 없으면) 업로드가 제출
            QueueTimeline tq;                       // 전송 전용 패밀리가 있을 때만(hasTransferQueue)
            bool hasTransferQueue = false;
            UploadRecorder upload;
            LiveList live;                          // 핸들이 살아 있는 리소스
            Array<VulkanObject*> samplers;    // 살아 있는 샘플러(SamplerObject). 같은 옵션이면 다시 씀
            struct {                                // 디바이스를 만들 때 켠 선택 기능
                bool anisotropy = false;            // samplerAnisotropy
                bool geometryShader = false;
                bool tessellationShader = false;
                bool independentBlend = false;      // 색 타깃마다 다른 블렌드
                bool dualSrcBlend = false;          // SRC1 블렌드 인자
                bool depthBiasClamp = false;        // 깊이 바이어스 clamp(없으면 clamp 를 무시)
                bool sampleRateShading = false;     // 표본 단위 셰이딩(사슬 MSAA 의 표본마다 도는 입력 셰이더 — spec-04q G9c)
                bool compute = false;               // 그래픽스 큐 계열이 컴퓨트도 함(COMPUTE·STORAGE_BUFFER·STORAGE_TEXTURE)
                bool multiDrawIndirect = false;     // 간접 그리기 여럿을 명령 하나로(spec-34 IBb, YR_INDIRECT_FALLBACK=1 이면 끔)
                bool drawIndirectCount = false;     // 1.2 drawIndirectCount(개수 버퍼, YR_INDIRECT_FALLBACK=1 이면 끔)
                bool drawIndirectFirstInstance = false;   // 간접 인자의 firstInstance ≠ 0
                bool textureTable = false;          // 자원 표(spec-34 IBc): 1.2 runtimeDescriptorArray·shaderSampledImageArrayNonUniformIndexing·
                                                    // descriptorBindingVariableDescriptorCount
            } features;
            uint32_t tableSlots = 0;                // 자원 표 칸 상한(GfxLimits::maxTextureTableSlots, 표 세트 레이아웃의 가변 개수 상한)
            /// 자원 표 풀을 레이아웃 상한(tableSlots) 크기로 잡아야 하는 장치: 가변 개수 세트를 잡을 때 실제 개수가 아니라 레이아웃 상한만큼 풀에서
            /// 떼는 드라이버(Adreno 740, 2026-11-29 S23 — 사양은 실제 개수). 첫 표의 사본 잡기가 OUT_OF_POOL_MEMORY 면 켜고 그 뒤 표는 처음부터
            bool tablePoolAtLimit = false;
            PFN_vkCmdDrawIndirectCount cmdDrawIndirectCount = nullptr;            // features.drawIndirectCount 일 때(1.2 코어)
            PFN_vkCmdDrawIndexedIndirectCount cmdDrawIndexedIndirectCount = nullptr;
            uint32_t instanceApi = VK_API_VERSION_1_0;   // 인스턴스를 만든 판(로더 판과 VULKAN_API_CAP 중 작은 쪽)
            uint32_t deviceApi = VK_API_VERSION_1_0;     // 장치를 쓰는 판(장치 판·instanceApi 중 작은 쪽)
            /// ray query(spec-09a RT2). 켜졌으면 확장·기능을 켠 장치이고 아래 함수가 있습니다. 꺼졌으면 reason 이 원인(GfxReason).
            struct {
                bool enabled = false;
                GfxReason reason = GfxReason::API_VERSION;
                VkDeviceSize scratchAlignment = 1;          // minAccelerationStructureScratchOffsetAlignment
                uint64_t maxInstances = 0;                  // maxInstanceCount(GfxLimits::maxAccelInstances)
                uint64_t maxPrimitives = 0;                 // maxPrimitiveCount(GfxLimits::maxAccelPrimitives)
                // SNORM16X4 위치의 BLAS 를 float3 사본으로 빌드(R1, 2026-11-13): Adreno 740 은 그 형식에 AS_VERTEX_BUFFER 비트를 알리고 빌드도
                // 되지만 광선이 안 맞음. Qualcomm 이면 켬, 시험용 YR_VK_SNORM_POSITION_COPY=1 이면 어디서나 켬.
                bool snormPositionCopy = false;
                PFN_vkGetBufferDeviceAddress getBufferDeviceAddress = nullptr;
                PFN_vkCreateAccelerationStructureKHR createAccelerationStructure = nullptr;
                PFN_vkDestroyAccelerationStructureKHR destroyAccelerationStructure = nullptr;
                PFN_vkGetAccelerationStructureBuildSizesKHR getBuildSizes = nullptr;
                PFN_vkGetAccelerationStructureDeviceAddressKHR getAccelerationStructureAddress = nullptr;
                PFN_vkCmdBuildAccelerationStructuresKHR cmdBuild = nullptr;
                uint64_t batch = 1;                         // 빌드 묶음 번호(ComputePass::build 가 모으고 flushBuilds 가 올림)
            } rq;
            LayoutCache layouts;                    // 세트·파이프라인 레이아웃 표(디바이스 수명)
            RenderPassCache renderPasses;           // 파이프라인용 호환 렌더 패스 표(디바이스 수명)
            ResolveKit resolve;                     // MSAA resolve(spec-04q G9b, 디바이스 수명)
            bool mipGenDraw = false;                // 시험용 YR_VK_MIPGEN_DRAW=1: 밉 생성이 늘 그리기 길(spec-38 GB② — 선형 blit 이 되는 포맷도)
            DescriptorPools descriptorPools;        // 세트를 나눠 주는 풀 블록들
            VkPipelineCache pipelineCache{};        // 자리만(파이프라인 캐시 기능은 나중에 여기로 붙임)

            QueueTimeline& uploadQueue() { return hasTransferQueue ? tq : gq; }

            /// 직렬 노드가 tick 에서 기록하는 동안(패스를 연 뒤 제출 전)은 그래픽스 큐에 따로 제출하지 않고, 그 노드의 제출에 앞 배치로
            /// 싣습니다. 그래서 기록 중에 찍는 번호가 그 노드의 예약 번호(recordingSerial)와 같습니다. 병렬 노드의 기록 콜백에서는 생성·업로드가
            /// 금지라 여기 닿지 않습니다(tick 에서 기록하는 직렬 노드는 한 번에 하나).
            struct RideBatch {
                VkCommandBuffer cmd;   // gq 풀의 것
                VkSemaphore wait;      // TQ 획득이면 기다릴 세마포어, 아니면 VK_NULL_HANDLE
            };
            bool recording = false;
            uint64_t recordingSerial = 0;   // recording 인 직렬 노드의 예약 번호
            Array<RideBatch> rides;

            /// 기록을 마쳤지만(또는 작업 스레드가 기록 중이지만) 아직 내지 않은 노드. 도는 순서(= 예약 번호 순)대로 쌓이고,
            /// submitPending 이 앞의 기록을 기다린 뒤 한 번의 vkQueueSubmit 으로 냅니다(묶음에 큐 펜스 하나, 끝 번호).
            struct PendingNode {
                VkCommandBuffer cmd;
                uint64_t serial;
                Array<RideBatch> rides;   // 직렬 노드의 기록 중 업로드(이 노드 앞에 냄)
                VkSemaphore wait = VK_NULL_HANDLE;           // 화면 노드: acquire 세마포어
                VkPipelineStageFlags waitStage = 0;
                VkSemaphore signal = VK_NULL_HANDLE;         // 화면 노드: 이미지별 rendered 세마포어
            };
            Array<PendingNode> pendingNodes;
            UniquePtr<RecordPool> pool;           // GraphicsConfig::recordThreads > 0 이면(supports(PARALLEL_RECORDING))
            Array<PassData*> activeJobs;          // 풀에 던졌고 아직 거두지 않은(사용 번호를 찍지 않은) 병렬 노드
            std::mutex variantMutex;                    // 세트 변형 생성·해제(디스크립터 풀)를 작업 스레드와 tick 이 함께 씀(pool 이 있을 때만 잠금)
            /// 서브패스를 일부만 기록하고 아직 엮어 내지 않은 사슬(spec-06f S7a). 한 번에 하나이고, 다른 노드가 돌거나 프레임이 끝나면
            /// 알리고 남은 서브패스를 빈 채로 닫아 냅니다. 닫을 때까지 참조를 쥡니다.
            ChainObject* openChain = nullptr;
            RenderPassChain openChainRef;

            // ---- 읽기(spec-04n G8): 요청마다 원본을 중간 버퍼(CPU 가 읽는 메모리)로 옮기는 그래픽스 큐 제출 하나 ----
            struct ReadbackStaging {
                VkBuffer buffer{};
                VmaAllocation alloc{};
                uint8_t* mapped = nullptr;
                VkDeviceSize capacity = 0;
            };
            struct PendingReadback {
                uint64_t ticket = 0;
                ReadbackCallback callback = nullptr;
                void* user = nullptr;
                uint64_t serial = 0;           // 옮기는 제출의 번호. 끝나면 콜백
                ReadbackStaging staging;       // lost 면 비어 있음
                bool lost = false;             // 디바이스를 놓았거나 제출이 실패함 → DEVICE_LOST 로 콜백
                bool depth24 = false;          // D24 정수(32비트 칸의 아래 24비트) → float32 로 풀어 줌
                ReadbackResult meta;           // data 를 뺀 결과(크기·포맷)
            };
            Array<ReadbackStaging> freeStaging;   // 다시 쓸 중간 버퍼(링). 크기가 맞는 것을 골라 씀
            Array<PendingReadback> readbacks;     // 요청 순서

            /// 마지막 참조가 놓인 것(스테이징 포함). GPU 사용이 다 끝났으면 바로 놓고, 아니면 아직 남은 큐의 제출 칸에
            /// 매답니다. 해제 목록을 훑지 않습니다 — 칸이 끝나면 그 칸에 매달린 것만 놓입니다(spec-04b §6.1).
            void releaseWhenDone(VulkanObject* o) {
                if(gq.attachRelease(o, yr::max(o->graphicsUse, o->uploadSerial))) return;
                o->destroy(o, vma);
            }

            /// 끝난 칸에서 나온 것을 다시 판정합니다(다른 큐를 아직 기다리면 그쪽 칸으로).
            void releaseFinished() {
                for(QueueTimeline* q : { &gq, &tq }) {
                    while(!q->finished.empty()) {
                        Array<VulkanObject*> v;
                        v.swap(q->finished);
                        for(VulkanObject* o : v) releaseWhenDone(o);
                    }
                }
            }

            void destroyDevice() {
                if(device) {
                    vkDeviceWaitIdle(device);
                    if(upload.depth || upload.cmd) {
                        LOGWITH("Upload batch still open at device destruction; its transfers are dropped");
                    }
                    // 작업 스레드의 기록은 끝내되 내지 않습니다(유휴를 기다린 뒤라 남은 것은 버림).
                    if(pool) pool->wait();
                    for(const PendingNode& pn : pendingNodes) {
                        for(const RideBatch& rb : pn.rides) if(rb.wait) vkDestroySemaphore(device, rb.wait, nullptr);
                    }
                    pendingNodes.clear();
                    activeJobs.clear();
                    for(VulkanObject* o : upload.stamps) o->uploadSerial = 0;   // 실행되지 않음 → 기다릴 것 없음
                    upload = UploadRecorder{};
                    for(const RideBatch& rb : rides) if(rb.wait) vkDestroySemaphore(device, rb.wait, nullptr);
                    rides.clear();
                    recording = false;
                    // 유휴이므로 제출한 것은 모두 끝났고, 제출하지 못한 기록이 쓰던 것도 이제 놓아도 됩니다.
                    gq.markAllCompleted(device);
                    tq.markAllCompleted(device);
                    detail::GfxNodeData::releaseAll();      // 노드가 쥔 것(스왑체인·명령 풀·세마포어)과 화면 패스 핸들(spec-62)
                    detail::gpuProfileDeviceDestroying();   // 측정 모듈의 질의 풀을 장치보다 먼저(spec-29 GT)
                    gq.onSubmitted();
                    tq.onSubmitted();
                    releaseFinished();
                    for(QueueTimeline* q : { &gq, &tq }) {
                        while(!q->nextRelease.empty()) {   // 지우는 중에 딸린 것(텍스처의 기본 샘플러)이 놓일 수 있음
                            Array<VulkanObject*> v;
                            v.swap(q->nextRelease);
                            for(VulkanObject* o : v) o->destroy(o, vma);
                        }
                    }
                    // 핸들이 아직 살아 있는 것(종료 순서상 Updator::finalize 가 뒤라 Updatee 가 쥔 것 등)은 GPU 쪽만 놓습니다.
                    // 핸들은 빈 껍데기가 되고, 놓일 때 CPU 쪽만 지웁니다(세대가 달라 isCurrent 가 거짓).
                    if(live.count) {
                        LOGWITH("Releasing GPU memory of", live.count, "graphics resources whose handles are still alive");
                        for(VulkanObject* o = live.head; o; o = o->liveNext) o->releaseGpu(o, vma);
                        lost.take(live);
                    }
                    samplers.clear();
                    // 읽기 중간 버퍼: 기다리던 읽기는 결과 없이 DEVICE_LOST 로 콜백합니다(다음 펌프 또는 Graphics::free).
                    for(ReadbackStaging& s : freeStaging) vmaDestroyBuffer(vma, s.buffer, s.alloc);
                    freeStaging.clear();
                    for(PendingReadback& p : readbacks) {
                        if(p.staging.buffer) vmaDestroyBuffer(vma, p.staging.buffer, p.staging.alloc);
                        p.staging = ReadbackStaging{};
                        p.lost = true;
                    }
                    descriptorPools.destroy(device);   // 강제 정리한 세트는 풀과 함께 사라짐
                    layouts.destroy(device);
                    renderPasses.destroy(device);
                    resolve.destroy(device);
                    gq.destroy(device);
                    tq.destroy(device);
                    if(vma) vmaDestroyAllocator(vma);
                    vkDestroyDevice(device, nullptr);
                }
                vma = VK_NULL_HANDLE;
                hasTransferQueue = false;
                features = {};
                rq = {};
                tablePoolAtLimit = false;
                deviceApi = VK_API_VERSION_1_0;
                device = VK_NULL_HANDLE;
                graphicsQueue = VK_NULL_HANDLE;
                gpu = VK_NULL_HANDLE;
            }
            ~VulkanContext() {
                destroyDevice();
                if(messenger) {
                    auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
                    if(destroy) destroy(instance, messenger, nullptr);
                }
                if(instance) vkDestroyInstance(instance, nullptr);
            }
        };
        VulkanContext* ctx{};

        /// 진행 중인 병렬 기록을 기다리고(tick 도 남은 일을 집음), 그 노드들이 쓴 리소스에 예약 번호를 찍습니다(spec-04j §1-7).
        /// tick 에서 리소스 상태를 바꾸는 호출(update, 마지막 해제)과 제출 앞에서 부릅니다. 정의는 패스 노드 절.
        void waitRecording();
        /// 쌓인 노드를 도는 순서대로 한 번에 냅니다(waitRecording 먼저). 쌓인 것이 없으면 VK_SUCCESS. 정의는 패스 노드 절.
        VkResult submitPending();

        bool hasLayer(const char* name) {
            uint32_t n = 0;
            vkEnumerateInstanceLayerProperties(&n, nullptr);
            Array<VkLayerProperties> v(n);
            vkEnumerateInstanceLayerProperties(&n, v.data());
            for(auto& l : v) if(std::strcmp(l.layerName, name) == 0) return true;
            return false;
        }

        bool hasInstanceExtension(const char* name) {
            uint32_t n = 0;
            vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
            Array<VkExtensionProperties> v(n);
            vkEnumerateInstanceExtensionProperties(nullptr, &n, v.data());
            for(auto& e : v) if(std::strcmp(e.extensionName, name) == 0) return true;
            return false;
        }

        bool hasDeviceExtension(VkPhysicalDevice gpu, const char* name) {
            uint32_t n = 0;
            vkEnumerateDeviceExtensionProperties(gpu, nullptr, &n, nullptr);
            Array<VkExtensionProperties> v(n);
            vkEnumerateDeviceExtensionProperties(gpu, nullptr, &n, v.data());
            for(auto& e : v) if(std::strcmp(e.extensionName, name) == 0) return true;
            return false;
        }

        // ---- 플랫폼 분기 1: 인스턴스 확장 ------------------------------------------------
        Array<const char*> instanceExtensions() {
            Array<const char*> ext;
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            uint32_t n = 0;
            const char** names = glfwGetRequiredInstanceExtensions(&n);
            if(!names) LOGWITH("glfwGetRequiredInstanceExtensions returned nothing. Is Vulkan available?");
            for(uint32_t i = 0; i < n; ++i) ext.pushBack(names[i]);
#elif defined(YR_PLATFORM_ANDROID)
            ext.pushBack(VK_KHR_SURFACE_EXTENSION_NAME);
            ext.pushBack(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#else
#   error "Vulkan 백엔드가 지원하지 않는 플랫폼입니다."
#endif
            return ext;
        }

        // ---- 플랫폼 분기 2: 표면 생성 ---------------------------------------------------
        /// 창에 지금 표면을 붙일 대상이 있는가. android 는 TERM_WINDOW ~ INIT_WINDOW 사이에 없습니다.
        bool hasSurface(const detail::NativeHandle& h) {
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            return h.glfwWindow != nullptr;
#elif defined(YR_PLATFORM_ANDROID)
            return h.window != nullptr;
#endif
        }

        VkResult createSurface(const detail::NativeHandle& h, VkSurfaceKHR* surface) {
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            if(!h.glfwWindow) return VK_ERROR_SURFACE_LOST_KHR;
            return glfwCreateWindowSurface(ctx->instance, static_cast<GLFWwindow*>(h.glfwWindow), nullptr, surface);
#elif defined(YR_PLATFORM_ANDROID)
            if(!h.window) return VK_ERROR_SURFACE_LOST_KHR;   // TERM_WINDOW ~ INIT_WINDOW
            VkAndroidSurfaceCreateInfoKHR info{};
            info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            info.window = static_cast<ANativeWindow*>(h.window);
            return vkCreateAndroidSurfaceKHR(ctx->instance, &info, nullptr, surface);
#endif
        }

#ifndef NDEBUG
        VKAPI_ATTR VkBool32 VKAPI_CALL onDebugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
            VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
            // 오류는 엔진이 막지 못한 잘못된 사용이므로 알립니다(WebGPU 의 onUncapturedError 와 같음 — 시험이 알림 수로 셈). 경고는 로그만.
            if(severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) YR_GFX_VALIDATION_ERROR("Vulkan error:", data->pMessage);
            else LOGWITH("Vulkan warning:", data->pMessage);
            return VK_FALSE;
        }
#endif

        bool createInstance() {
            VkApplicationInfo app{};
            app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            app.pApplicationName = "YERM";
            app.pEngineName = "YERM";
            app.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
            app.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
            // 로더 판(1.0 로더에는 vkEnumerateInstanceVersion 이 없음)과 상한 중 작은 쪽. 1.0 로더에 더 높은 판을 주면 생성이 실패합니다.
            uint32_t loaderApi = VK_API_VERSION_1_0;
            auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
            if(enumerateVersion && enumerateVersion(&loaderApi) != VK_SUCCESS) loaderApi = VK_API_VERSION_1_0;
            ctx->instanceApi = yr::min(VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(loaderApi), VK_API_VERSION_MINOR(loaderApi), 0), VULKAN_API_CAP);
            app.apiVersion = ctx->instanceApi;

            Array<const char*> ext = instanceExtensions();
            Array<const char*> layers;
#ifndef NDEBUG
            // 검증 레이어(Vulkan SDK)가 없는 PC 에서는 없이 갑니다.
            const bool debug = hasLayer(VALIDATION_LAYER) && hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            if(debug) {
                layers.pushBack(VALIDATION_LAYER);
                ext.pushBack(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }
            else {
                LOGWITH("Vulkan validation layer unavailable, continuing without it");
            }
            VkDebugUtilsMessengerCreateInfoEXT dbg{};
            dbg.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
            dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            dbg.pfnUserCallback = onDebugMessage;
#endif
            VkInstanceCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            info.pApplicationInfo = &app;
            info.enabledExtensionCount = static_cast<uint32_t>(ext.size());
            info.ppEnabledExtensionNames = ext.data();
            info.enabledLayerCount = static_cast<uint32_t>(layers.size());
            info.ppEnabledLayerNames = layers.data();
#ifndef NDEBUG
            if(debug) info.pNext = &dbg;   // 인스턴스 생성·파괴 중 메시지도 받음
#endif
#if YR_GPU_PROFILE
            {   // GPU 측정 모듈이 원하는 것(그래픽스 초기화 전에 올라 있음 — spec-29 GT): 디버그 이름·패스 표시(③a)는 VK_EXT_debug_utils(검증 층과 따로)
                const GpuProfileHooks* gp = detail::gpuProfileHooks();
                ctx->profileWants = GpuProfileVulkanWants{};
                if(gp && gp->vulkanWants) gp->vulkanWants(&ctx->profileWants);
                bool enabled = false;
                for(const char* e : ext) enabled = enabled || std::strcmp(e, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0;
                if(ctx->profileWants.debugUtils && !enabled && hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
                    ext.pushBack(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                    enabled = true;
                }
                ctx->profileDebugUtils = ctx->profileWants.debugUtils && enabled;
                info.enabledExtensionCount = static_cast<uint32_t>(ext.size());
                info.ppEnabledExtensionNames = ext.data();
            }
#endif
            const VkResult r = vkCreateInstance(&info, nullptr, &ctx->instance);
            if(r != VK_SUCCESS) {
                LOGWITH("vkCreateInstance failed:", static_cast<int>(r));
                ctx->instance = VK_NULL_HANDLE;
                return false;
            }
#ifndef NDEBUG
            if(debug) {
                auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                    vkGetInstanceProcAddr(ctx->instance, "vkCreateDebugUtilsMessengerEXT"));
                if(create) create(ctx->instance, &dbg, nullptr, &ctx->messenger);
            }
#endif
            return true;
        }

        /// 구 vulkan_2 의 assessPhysicalDevice 와 같은 점수.
        uint64_t assess(VkPhysicalDevice gpu) {
            VkPhysicalDeviceProperties props;
            VkPhysicalDeviceFeatures features;
            vkGetPhysicalDeviceProperties(gpu, &props);
            vkGetPhysicalDeviceFeatures(gpu, &features);
            uint64_t score = 0;
            switch(props.deviceType) {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   score |= 1ULL << 63; break;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    score |= 1ULL << 62; break;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score |= 1ULL << 61; break;
                default: break;   // CPU, OTHER
            }
            if(features.textureCompressionASTC_LDR) score |= 1ULL << 54;
            if(features.textureCompressionBC)       score |= 1ULL << 53;
            if(features.textureCompressionETC2)     score |= 1ULL << 52;
            if(features.tessellationShader)         score |= 1ULL << 51;
            if(features.geometryShader)             score |= 1ULL << 50;
            return score;
        }

        /// 그래픽스 큐 계열. 없으면 false.
        bool findGraphicsFamily(VkPhysicalDevice gpu, uint32_t* family) {
            uint32_t n = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
            Array<VkQueueFamilyProperties> v(n);
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, v.data());
            for(uint32_t i = 0; i < n; ++i) {
                if(v[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { *family = i; return true; }
            }
            return false;
        }

        /// 전송 전용 큐 계열(전송은 되고 그래픽스·컴퓨트는 안 됨). 없으면 false.
        bool findTransferFamily(VkPhysicalDevice gpu, uint32_t* family) {
            uint32_t n = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
            Array<VkQueueFamilyProperties> v(n);
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, v.data());
            for(uint32_t i = 0; i < n; ++i) {
                const VkQueueFlags f = v[i].queueFlags;
                if((f & VK_QUEUE_TRANSFER_BIT) && !(f & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) && v[i].queueCount > 0) {
                    *family = i;
                    return true;
                }
            }
            return false;
        }

        /// 디바이스가 생긴 뒤의 리소스 준비: 한도, VMA, 큐별 업로드 명령 풀.
        VkResult createResourceObjects(uint32_t transferFamily) {
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(ctx->gpu, &props);
            ctx->limits = props.limits;

            VmaVulkanFunctions vf{};
            vf.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
            vf.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
            VmaAllocatorCreateInfo ai{};
            ai.physicalDevice = ctx->gpu;
            ai.device = ctx->device;
            ai.instance = ctx->instance;
            ai.vulkanApiVersion = ctx->deviceApi;
            ai.pVulkanFunctions = &vf;
            if(ctx->rq.enabled) ai.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;   // 가속 구조 입력·결과·스크래치의 장치 주소
            VkResult r = vmaCreateAllocator(&ai, &ctx->vma);
            if(r != VK_SUCCESS) {
                ctx->vma = VK_NULL_HANDLE;
                return r;
            }
            if(ctx->rq.enabled) {
                auto load = [](const char* name) { return vkGetDeviceProcAddr(ctx->device, name); };
                ctx->rq.getBufferDeviceAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddress>(load("vkGetBufferDeviceAddress"));
                ctx->rq.createAccelerationStructure = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(load("vkCreateAccelerationStructureKHR"));
                ctx->rq.destroyAccelerationStructure = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(load("vkDestroyAccelerationStructureKHR"));
                ctx->rq.getBuildSizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(load("vkGetAccelerationStructureBuildSizesKHR"));
                ctx->rq.getAccelerationStructureAddress =
                    reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(load("vkGetAccelerationStructureDeviceAddressKHR"));
                ctx->rq.cmdBuild = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(load("vkCmdBuildAccelerationStructuresKHR"));
                if(!ctx->rq.getBufferDeviceAddress || !ctx->rq.createAccelerationStructure || !ctx->rq.destroyAccelerationStructure
                    || !ctx->rq.getBuildSizes || !ctx->rq.getAccelerationStructureAddress || !ctx->rq.cmdBuild) {
                    LOGWITH("Vulkan ray query functions are missing although the extensions are enabled; RAY_QUERY is off");
                    ctx->rq.enabled = false;
                    ctx->rq.reason = GfxReason::DEVICE_EXTENSION;
                }
            }
            VkPhysicalDeviceMemoryProperties mp;
            vkGetPhysicalDeviceMemoryProperties(ctx->gpu, &mp);

            // ---- 장치 한도 표(spec-19 GfxLimits). 생성·기록 검사가 이 칸을 봅니다 ----
            {
                const VkPhysicalDeviceLimits& l = props.limits;
                GfxLimits& g = ctx->gfxLimits;
                g = GfxLimits{};
                if(ctx->features.compute) {
                    g.maxStorageBufferBinding = l.maxStorageBufferRange;
                    // 버퍼 하나 전체: 1.1 의 maxMemoryAllocationSize(할당 하나의 상한), 없으면 가장 큰 장치 로컬 힙
                    uint64_t total = 0;
                    auto getProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(vkGetInstanceProcAddr(ctx->instance, "vkGetPhysicalDeviceProperties2"));
                    if(ctx->deviceApi >= VK_API_VERSION_1_1 && getProperties2) {
                        VkPhysicalDeviceMaintenance3Properties m3{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES };
                        VkPhysicalDeviceProperties2 props2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
                        props2.pNext = &m3;
                        getProperties2(ctx->gpu, &props2);
                        total = m3.maxMemoryAllocationSize;
                    }
                    if(total == 0) {
                        for(uint32_t h = 0; h < mp.memoryHeapCount; ++h) {
                            if(mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) total = yr::max<uint64_t>(total, mp.memoryHeaps[h].size);
                        }
                    }
                    g.maxStorageBufferTotal = total;
                    g.maxStorageBufferBinding = yr::min<uint64_t>(g.maxStorageBufferBinding, total);   // 바인딩은 버퍼 하나보다 클 수 없음
                    g.minStorageBufferOffsetAlignment = static_cast<uint32_t>(l.minStorageBufferOffsetAlignment);
                    for(uint32_t a = 0; a < 3; ++a) {
                        g.maxDispatchGroups[a] = l.maxComputeWorkGroupCount[a];
                        g.maxWorkgroupSize[a] = l.maxComputeWorkGroupSize[a];
                    }
                    g.maxWorkgroupInvocations = l.maxComputeWorkGroupInvocations;
                    g.maxWorkgroupSharedBytes = l.maxComputeSharedMemorySize;
                }
                g.maxUniformBufferBinding = l.maxUniformBufferRange;
                g.minUniformBufferOffsetAlignment = static_cast<uint32_t>(l.minUniformBufferOffsetAlignment);
                g.maxTexture2D = l.maxImageDimension2D;
                g.maxTexture3D = l.maxImageDimension3D;
                g.maxTextureCube = l.maxImageDimensionCube;
                g.maxTextureArrayLayers = l.maxImageArrayLayers;
                g.maxTargetWidth = l.maxFramebufferWidth;
                g.maxTargetHeight = l.maxFramebufferHeight;
                g.colorSampleCounts = l.framebufferColorSampleCounts & 0xFu;   // 비트 s = 표본 s(VK_SAMPLE_COUNT_s_BIT 와 같은 값), 1·2·4·8 만
                g.depthSampleCounts = l.framebufferDepthSampleCounts & 0xFu;
                g.maxAnisotropy = ctx->features.anisotropy ? yr::max(1u, static_cast<uint32_t>(l.maxSamplerAnisotropy)) : 1u;
                g.maxVertexAttributes = l.maxVertexInputAttributes;
                g.maxVertexStride = l.maxVertexInputBindingStride;
                g.maxDrawIndirectCount = ctx->features.multiDrawIndirect ? l.maxDrawIndirectCount : UINT32_MAX;   // 하나씩이면 상한 없음
                // 자원 표 칸(spec-34 IBc): 표 세트 레이아웃의 가변 개수 상한이 파이프라인 레이아웃 한도에 통째로 들므로, 단계당·세트당 샘플 이미지
                // 한도에서 다른 세트 몫(TABLE_OTHER_SETS)을 빼고 TABLE_SLOT_CAP 으로 자릅니다(update-after-bind 를 안 써 보통 한도).
                ctx->tableSlots = 0;
                if(ctx->features.textureTable) {
                    uint32_t room = yr::min(l.maxPerStageDescriptorSampledImages, l.maxDescriptorSetSampledImages);
                    // 세트 하나의 디스크립터 전체 한도(1.1 maxPerSetDescriptors — Adreno 740 은 샘플 이미지 한도보다 작아 큰 표 레이아웃을 만들지 못함,
                    // 2026-11-29 S23 BACKEND_ERROR)
                    auto getProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(vkGetInstanceProcAddr(ctx->instance, "vkGetPhysicalDeviceProperties2"));
                    if(getProperties2) {
                        VkPhysicalDeviceMaintenance3Properties m3{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES };
                        VkPhysicalDeviceProperties2 p2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
                        p2.pNext = &m3;
                        getProperties2(ctx->gpu, &p2);
                        if(m3.maxPerSetDescriptors) room = yr::min(room, m3.maxPerSetDescriptors);
                    }
                    uint32_t slots = room > TABLE_OTHER_SETS ? yr::min(TABLE_SLOT_CAP, room - TABLE_OTHER_SETS) : 0u;
                    // 장치에 표 레이아웃(가변 개수 SAMPLED_IMAGE, ALL_GRAPHICS | COMPUTE)이 되는지 묻고, 안 되면 되는 개수까지 반씩 줄임
                    auto layoutSupport = reinterpret_cast<PFN_vkGetDescriptorSetLayoutSupport>(vkGetDeviceProcAddr(ctx->device, "vkGetDescriptorSetLayoutSupport"));
                    while(slots && layoutSupport) {
                        VkDescriptorSetLayoutBinding vb{};
                        vb.binding = 0;
                        vb.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                        vb.descriptorCount = slots;
                        vb.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;
                        const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
                        VkDescriptorSetLayoutBindingFlagsCreateInfo fi{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO };
                        fi.bindingCount = 1;
                        fi.pBindingFlags = &flags;
                        VkDescriptorSetLayoutCreateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
                        info.pNext = &fi;
                        info.bindingCount = 1;
                        info.pBindings = &vb;
                        VkDescriptorSetVariableDescriptorCountLayoutSupport vs{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_LAYOUT_SUPPORT };
                        VkDescriptorSetLayoutSupport support{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT };
                        support.pNext = &vs;
                        layoutSupport(ctx->device, &info, &support);
                        if(support.supported) {
                            if(vs.maxVariableDescriptorCount && vs.maxVariableDescriptorCount < slots) slots = vs.maxVariableDescriptorCount;
                            break;
                        }
                        slots /= 2;
                    }
                    ctx->tableSlots = slots;
                    if(ctx->tableSlots == 0) ctx->features.textureTable = false;
                    LOGWITH("texture table slots", ctx->tableSlots, "(sampled image limits", l.maxPerStageDescriptorSampledImages, l.maxDescriptorSetSampledImages,
                        "per-set", room, ")");
                }
                ctx->layouts.tableSlots = ctx->tableSlots;
                g.maxTextureTableSlots = ctx->tableSlots;
                if(ctx->rq.enabled) {
                    g.maxAccelInstances = static_cast<uint32_t>(yr::min<uint64_t>(ctx->rq.maxInstances, UINT32_MAX));
                    g.maxAccelPrimitives = ctx->rq.maxPrimitives;
                }
            }
            ctx->lazyMemory = false;
            for(uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
                if(mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) ctx->lazyMemory = true;
            }
            {
#if defined(_MSC_VER)
                char* e = nullptr;
                size_t len = 0;
                ctx->chainUnmerged = _dupenv_s(&e, &len, "YR_CHAIN_UNMERGED") == 0 && e && e[0] == '1';
                std::free(e);
#else
                const char* e = std::getenv("YR_CHAIN_UNMERGED");
                ctx->chainUnmerged = e && e[0] == '1';
#endif
                if(ctx->chainUnmerged) LOGWITH("YR_CHAIN_UNMERGED: render pass chains run unmerged (one render pass per subpass)");
            }
            {
#if defined(_MSC_VER)
                char* e = nullptr;
                size_t len = 0;
                ctx->noLazyTargets = _dupenv_s(&e, &len, "YR_VK_NO_LAZY") == 0 && e && e[0] == '1';
                std::free(e);
#else
                const char* e = std::getenv("YR_VK_NO_LAZY");
                ctx->noLazyTargets = e && e[0] == '1';
#endif
                if(ctx->noLazyTargets) LOGWITH("YR_VK_NO_LAZY: discarded attachments use ordinary device memory");
            }

            ctx->gq.queue = ctx->graphicsQueue;
            ctx->gq.family = ctx->graphicsFamily;
            if(ctx->hasTransferQueue) {
                ctx->tq.family = transferFamily;
                vkGetDeviceQueue(ctx->device, transferFamily, 0, &ctx->tq.queue);
            }
            for(QueueTimeline* q : { &ctx->gq, &ctx->tq }) {
                if(!q->queue) continue;
                VkCommandPoolCreateInfo pi{};
                pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
                pi.queueFamilyIndex = q->family;
                r = vkCreateCommandPool(ctx->device, &pi, nullptr, &q->pool);
                if(r != VK_SUCCESS) {
                    q->pool = VK_NULL_HANDLE;
                    return r;
                }
            }
            return VK_SUCCESS;
        }

        bool isExcluded(VkPhysicalDevice gpu) {
            for(VkPhysicalDevice e : ctx->excluded) if(e == gpu) return true;
            return false;
        }

        /// 남은 후보 중 점수가 가장 높은 GPU(같으면 열거 순). 없으면 VK_NULL_HANDLE.
        VkPhysicalDevice pickGpu(uint32_t* family) {
            uint32_t n = 0;
            vkEnumeratePhysicalDevices(ctx->instance, &n, nullptr);
            Array<VkPhysicalDevice> gpus(n);
            vkEnumeratePhysicalDevices(ctx->instance, &n, gpus.data());
            VkPhysicalDevice best{};
            uint64_t bestScore = 0;
            for(VkPhysicalDevice gpu : gpus) {
                uint32_t f = 0;
                if(isExcluded(gpu) || !findGraphicsFamily(gpu, &f)) continue;
                bool ok = true;
                for(const char* e : DEVICE_EXTENSIONS) ok = ok && hasDeviceExtension(gpu, e);
                if(!ok) continue;
                const uint64_t score = assess(gpu);
                if(!best || score > bestScore) {
                    best = gpu;
                    bestScore = score;
                    *family = f;
                }
            }
            return best;
        }

        /// 남은 후보로 디바이스를 만듭니다. 만들 수 없는 GPU 는 후보에서 빼고 다음으로 넘어갑니다.
        bool createDevice() {
            for(;;) {
                uint32_t family = 0;
                VkPhysicalDevice gpu = pickGpu(&family);
                if(!gpu) {
                    LOGWITH("No usable GPU for Vulkan");
                    return false;
                }
                VkPhysicalDeviceProperties props;
                vkGetPhysicalDeviceProperties(gpu, &props);

                // 그래픽스 큐 하나, 전송 전용 계열이 있으면 전송 큐 하나(spec-04b §6.5).
                const float priority = 1.0f;
                VkDeviceQueueCreateInfo q[2]{};
                q[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                q[0].queueFamilyIndex = family;
                q[0].queueCount = 1;
                q[0].pQueuePriorities = &priority;
                uint32_t transferFamily = 0;
                const bool hasTransfer = findTransferFamily(gpu, &transferFamily);
                q[1] = q[0];
                q[1].queueFamilyIndex = transferFamily;

                // 구 vulkan_2 와 같이, 있으면 켜는 기능들
                VkPhysicalDeviceFeatures available;
                vkGetPhysicalDeviceFeatures(gpu, &available);
                VkPhysicalDeviceFeatures wanted{};
                wanted.textureCompressionASTC_LDR = available.textureCompressionASTC_LDR;
                wanted.textureCompressionBC = available.textureCompressionBC;
                wanted.textureCompressionETC2 = available.textureCompressionETC2;
                wanted.tessellationShader = available.tessellationShader;
                wanted.geometryShader = available.geometryShader;
                wanted.samplerAnisotropy = available.samplerAnisotropy;
                wanted.independentBlend = available.independentBlend;
                wanted.dualSrcBlend = available.dualSrcBlend;
                wanted.depthBiasClamp = available.depthBiasClamp;
                wanted.sampleRateShading = available.sampleRateShading;
                wanted.shaderStorageImageExtendedFormats = available.shaderStorageImageExtendedFormats;   // r8·rg8·rg32ui 저장 이미지(spec-04r G10c)
                wanted.multiDrawIndirect = available.multiDrawIndirect;                 // 간접 그리기(spec-34 IBb)
                wanted.drawIndirectFirstInstance = available.drawIndirectFirstInstance;
#if YR_GPU_PROFILE
                {   // GPU 측정 모듈이 원하는 기능(그래픽스 초기화 전에 올라 있음 — spec-29 GT): 장치가 되는 것만 켬
                    const GpuProfileVulkanWants& want = ctx->profileWants;   // 인스턴스를 만들 때 물은 것
                    wanted.pipelineStatisticsQuery = want.pipelineStatisticsQuery && available.pipelineStatisticsQuery;
                    ctx->profileStats = wanted.pipelineStatisticsQuery == VK_TRUE;
                }
#endif

                // ---- ray query(spec-09a RT2): 판 1.2 이상 + 확장 셋 + 기능 비트(Features2 사슬로 묻고 켬) + 컴퓨트 큐(빌드 명령) ----
                const uint32_t deviceApi = yr::min(VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion), 0),
                    ctx->instanceApi);
                uint32_t familyCount = 0;
                vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
                Array<VkQueueFamilyProperties> families(familyCount);
                vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
                const bool computeFamily = (families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
                Array<const char*> extensions(DEVICE_EXTENSIONS, std::size(DEVICE_EXTENSIONS));
                VkPhysicalDeviceFeatures2 features2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                VkPhysicalDeviceVulkan12Features vk12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
                VkPhysicalDeviceRayQueryFeaturesKHR rqFeatures{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
                GfxReason rqReason = GfxReason::NONE;
                VkDeviceSize scratchAlignment = 1;
                uint64_t asMaxInstances = 0, asMaxPrimitives = 0;
                if(deviceApi < VK_API_VERSION_1_2) rqReason = GfxReason::API_VERSION;
                else {
                    for(const char* e : RAY_QUERY_EXTENSIONS) if(!hasDeviceExtension(gpu, e)) rqReason = GfxReason::DEVICE_EXTENSION;
                }
                auto getFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(vkGetInstanceProcAddr(ctx->instance, "vkGetPhysicalDeviceFeatures2"));
                auto getProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(vkGetInstanceProcAddr(ctx->instance, "vkGetPhysicalDeviceProperties2"));
                if(rqReason == GfxReason::NONE && (!getFeatures2 || !getProperties2)) rqReason = GfxReason::API_VERSION;
                // 개수 버퍼 간접 그리기(spec-34 IBb): 1.2 기능 비트 drawIndirectCount
                bool countAvailable = false;
                bool tableAvailable = false;   // 자원 표(spec-34 IBc): 1.2 기능 비트 셋
                if(deviceApi >= VK_API_VERSION_1_2 && getFeatures2) {
                    VkPhysicalDeviceVulkan12Features q12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                    VkPhysicalDeviceFeatures2 qf{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                    qf.pNext = &q12;
                    getFeatures2(gpu, &qf);
                    countAvailable = q12.drawIndirectCount == VK_TRUE;
                    tableAvailable = q12.runtimeDescriptorArray == VK_TRUE && q12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE
                        && q12.descriptorBindingVariableDescriptorCount == VK_TRUE;
                }
                if(rqReason == GfxReason::NONE) {
                    features2.pNext = &vk12;
                    vk12.pNext = &asFeatures;
                    asFeatures.pNext = &rqFeatures;
                    getFeatures2(gpu, &features2);
                    if(!vk12.bufferDeviceAddress || !asFeatures.accelerationStructure || !rqFeatures.rayQuery || !computeFamily) {
                        rqReason = GfxReason::DEVICE_FEATURE;
                    }
                    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
                    VkPhysicalDeviceProperties2 props2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
                    props2.pNext = &asProps;
                    getProperties2(gpu, &props2);
                    scratchAlignment = yr::max<VkDeviceSize>(1, asProps.minAccelerationStructureScratchOffsetAlignment);
                    asMaxInstances = asProps.maxInstanceCount;
                    asMaxPrimitives = asProps.maxPrimitiveCount;
                }
                if(rqReason == GfxReason::NONE) {
                    // 켤 것만 남깁니다(물은 값에는 쓰지 않는 기능도 켜져 있음). 나머지 기능은 Features2 의 features 로.
                    VkPhysicalDeviceVulkan12Features want12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                    want12.bufferDeviceAddress = VK_TRUE;
                    want12.drawIndirectCount = countAvailable ? VK_TRUE : VK_FALSE;
                    want12.runtimeDescriptorArray = tableAvailable ? VK_TRUE : VK_FALSE;
                    want12.shaderSampledImageArrayNonUniformIndexing = tableAvailable ? VK_TRUE : VK_FALSE;
                    want12.descriptorBindingVariableDescriptorCount = tableAvailable ? VK_TRUE : VK_FALSE;
                    vk12 = want12;
                    VkPhysicalDeviceAccelerationStructureFeaturesKHR wantAs{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
                    wantAs.accelerationStructure = VK_TRUE;
                    asFeatures = wantAs;
                    VkPhysicalDeviceRayQueryFeaturesKHR wantRq{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
                    wantRq.rayQuery = VK_TRUE;
                    rqFeatures = wantRq;
                    features2.pNext = &vk12;
                    vk12.pNext = &asFeatures;
                    asFeatures.pNext = &rqFeatures;
                    features2.features = wanted;
                    for(const char* e : RAY_QUERY_EXTENSIONS) extensions.pushBack(e);
                }

                if(rqReason != GfxReason::NONE && (countAvailable || tableAvailable)) {   // ray query 없이 1.2 기능만: 사슬은 vk12 하나
                    VkPhysicalDeviceVulkan12Features want12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                    want12.drawIndirectCount = countAvailable ? VK_TRUE : VK_FALSE;
                    want12.runtimeDescriptorArray = tableAvailable ? VK_TRUE : VK_FALSE;
                    want12.shaderSampledImageArrayNonUniformIndexing = tableAvailable ? VK_TRUE : VK_FALSE;
                    want12.descriptorBindingVariableDescriptorCount = tableAvailable ? VK_TRUE : VK_FALSE;
                    vk12 = want12;
                    features2.pNext = &vk12;
                    features2.features = wanted;
                }
                const bool chained = rqReason == GfxReason::NONE || countAvailable || tableAvailable;

                VkDeviceCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
                info.queueCreateInfoCount = hasTransfer ? 2 : 1;
                info.pQueueCreateInfos = q;
                info.pEnabledFeatures = chained ? nullptr : &wanted;   // 사슬이면 features2.features 로
                info.pNext = chained ? &features2 : nullptr;
                info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
                info.ppEnabledExtensionNames = extensions.data();

                const VkResult r = vkCreateDevice(gpu, &info, nullptr, &ctx->device);
                if(r != VK_SUCCESS) {
                    LOGWITH("vkCreateDevice failed on", props.deviceName, static_cast<int>(r));
                    ctx->device = VK_NULL_HANDLE;
                    ctx->excluded.pushBack(gpu);
                    continue;
                }
                ctx->gpu = gpu;
                ctx->graphicsFamily = family;
                ctx->deviceApi = deviceApi;
                ctx->rq.enabled = rqReason == GfxReason::NONE;
                ctx->rq.reason = rqReason;
                ctx->rq.scratchAlignment = scratchAlignment;
                ctx->rq.maxInstances = asMaxInstances;
                ctx->rq.maxPrimitives = asMaxPrimitives;
                {
                    constexpr uint32_t VENDOR_QUALCOMM = 0x5143;
#if defined(_MSC_VER)
                    char* e = nullptr;
                    size_t len = 0;
                    const bool forced = _dupenv_s(&e, &len, "YR_VK_SNORM_POSITION_COPY") == 0 && e && e[0] == '1';
                    std::free(e);
#else
                    const char* e = std::getenv("YR_VK_SNORM_POSITION_COPY");
                    const bool forced = e && e[0] == '1';
#endif
                    ctx->rq.snormPositionCopy = ctx->rq.enabled && (props.vendorID == VENDOR_QUALCOMM || forced);
                    if(ctx->rq.snormPositionCopy) LOGWITH("ray query: SNORM16X4 mesh positions get a float3 copy for acceleration structures");
                }
                // 고정 기능 깊이 resolve(spec-04q G9b): 1.2 의 depthStencilResolve 가 표본 0·최소·최대를 다 하면 vkCreateRenderPass2 로.
                // 하나라도 없으면 셰이더 resolve 입니다(모드마다 길이 갈리지 않게). 시험용 YR_VK_SHADER_RESOLVE=1 이면 늘 셰이더.
                bool shaderResolveOnly = false;
                {
#if defined(_MSC_VER)
                    char* e = nullptr;
                    size_t len = 0;
                    shaderResolveOnly = _dupenv_s(&e, &len, "YR_VK_SHADER_RESOLVE") == 0 && e && e[0] == '1';
                    std::free(e);
#else
                    const char* e = std::getenv("YR_VK_SHADER_RESOLVE");
                    shaderResolveOnly = e && e[0] == '1';
#endif
                    if(shaderResolveOnly) LOGWITH("YR_VK_SHADER_RESOLVE: depth resolve always uses the shader path");
                }
                {   // 밉 생성 그리기 길 강제(spec-38 GB②, 시험용 — 데스크톱은 엔진의 float 포맷이 거의 다 선형 blit 이 됨)
#if defined(_MSC_VER)
                    char* e = nullptr;
                    size_t len = 0;
                    ctx->mipGenDraw = _dupenv_s(&e, &len, "YR_VK_MIPGEN_DRAW") == 0 && e && e[0] == '1';
                    std::free(e);
#else
                    const char* e = std::getenv("YR_VK_MIPGEN_DRAW");
                    ctx->mipGenDraw = e && e[0] == '1';
#endif
                    if(ctx->mipGenDraw) LOGWITH("YR_VK_MIPGEN_DRAW: mip generation always draws");
                }
                if(deviceApi >= VK_API_VERSION_1_2 && getProperties2 && !shaderResolveOnly) {
                    VkPhysicalDeviceDepthStencilResolveProperties dsr{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES };
                    VkPhysicalDeviceProperties2 props2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
                    props2.pNext = &dsr;
                    getProperties2(gpu, &props2);
                    constexpr VkResolveModeFlags NEED = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT | VK_RESOLVE_MODE_MIN_BIT | VK_RESOLVE_MODE_MAX_BIT;
                    if((dsr.supportedDepthResolveModes & NEED) == NEED) {
                        ctx->resolve.createRenderPass2 = reinterpret_cast<PFN_vkCreateRenderPass2>(vkGetDeviceProcAddr(ctx->device, "vkCreateRenderPass2"));
                        ctx->resolve.stencilModes = dsr.supportedStencilResolveModes;
                        ctx->resolve.independentResolveNone = dsr.independentResolveNone == VK_TRUE;
                        ctx->resolve.independentResolve = dsr.independentResolve == VK_TRUE;
                    }
                }
                vkGetDeviceQueue(ctx->device, family, 0, &ctx->graphicsQueue);
                ctx->hasTransferQueue = hasTransfer;
                ctx->features.anisotropy = available.samplerAnisotropy == VK_TRUE;
                ctx->features.geometryShader = available.geometryShader == VK_TRUE;
                ctx->features.tessellationShader = available.tessellationShader == VK_TRUE;
                ctx->features.independentBlend = available.independentBlend == VK_TRUE;
                ctx->features.dualSrcBlend = available.dualSrcBlend == VK_TRUE;
                ctx->features.depthBiasClamp = available.depthBiasClamp == VK_TRUE;
                ctx->features.sampleRateShading = available.sampleRateShading == VK_TRUE;
                // 컴퓨트 노드도 그래픽스 큐에 냅니다(비동기 컴퓨트 큐는 범위 밖). 그 계열이 컴퓨트를 못 하면 컴퓨트 없음.
                // 사양은 그래픽스 계열이 있으면 그래픽스 + 컴퓨트 계열이 하나는 있다고만 하므로 고른 계열을 직접 봅니다.
                ctx->features.compute = computeFamily;
                {   // 간접 그리기(spec-34 IBb). 시험용 YR_INDIRECT_FALLBACK=1 이면 다중·개수를 끄고 하나씩·최대 수 폴백으로
#if defined(_MSC_VER)
                    char* e = nullptr;
                    size_t len = 0;
                    const bool fallback = _dupenv_s(&e, &len, "YR_INDIRECT_FALLBACK") == 0 && e && e[0] == '1';
                    std::free(e);
#else
                    const char* e = std::getenv("YR_INDIRECT_FALLBACK");
                    const bool fallback = e && e[0] == '1';
#endif
                    if(fallback) LOGWITH("YR_INDIRECT_FALLBACK: multi-draw and count-buffer indirect draws use the fallback");
                    ctx->features.multiDrawIndirect = available.multiDrawIndirect == VK_TRUE && !fallback;
                    ctx->features.drawIndirectFirstInstance = available.drawIndirectFirstInstance == VK_TRUE;
                    ctx->cmdDrawIndirectCount = nullptr;
                    ctx->cmdDrawIndexedIndirectCount = nullptr;
                    if(countAvailable && !fallback) {
                        ctx->cmdDrawIndirectCount = reinterpret_cast<PFN_vkCmdDrawIndirectCount>(vkGetDeviceProcAddr(ctx->device, "vkCmdDrawIndirectCount"));
                        ctx->cmdDrawIndexedIndirectCount = reinterpret_cast<PFN_vkCmdDrawIndexedIndirectCount>(vkGetDeviceProcAddr(ctx->device, "vkCmdDrawIndexedIndirectCount"));
                    }
                    ctx->features.drawIndirectCount = ctx->cmdDrawIndirectCount && ctx->cmdDrawIndexedIndirectCount;
                }
                ctx->features.textureTable = tableAvailable;
                ++ctx->generation;
                const VkResult rr = createResourceObjects(transferFamily);
                if(rr != VK_SUCCESS) {
                    LOGWITH("Failed to prepare Vulkan resource objects on", props.deviceName, static_cast<int>(rr));
                    ctx->destroyDevice();
                    ctx->excluded.pushBack(gpu);
                    continue;
                }
                if(hasTransfer) {
                    LOGWITH("Vulkan", props.deviceName, "type", static_cast<int>(props.deviceType), "queue family", family, "transfer family", transferFamily);
                }
                else {
                    LOGWITH("Vulkan", props.deviceName, "type", static_cast<int>(props.deviceType), "queue family", family, "(no transfer-only family)");
                }
                LOGWITH("Vulkan API", VK_API_VERSION_MAJOR(ctx->deviceApi), ".", VK_API_VERSION_MINOR(ctx->deviceApi), "(instance",
                    VK_API_VERSION_MAJOR(ctx->instanceApi), ".", VK_API_VERSION_MINOR(ctx->instanceApi), "), ray query",
                    ctx->rq.enabled ? "on" : "off", "reason", static_cast<uint32_t>(ctx->rq.reason));
#if YR_GPU_PROFILE
                {   // GPU 측정 모듈에 원래 핸들(spec-29 GT). 시각 질의 가능 여부는 그래픽스 큐 패밀리의 timestampValidBits
                    VkPhysicalDeviceProperties props{};
                    vkGetPhysicalDeviceProperties(ctx->gpu, &props);
                    uint32_t familyCount = 0;
                    vkGetPhysicalDeviceQueueFamilyProperties(ctx->gpu, &familyCount, nullptr);
                    Array<VkQueueFamilyProperties> families(familyCount);
                    vkGetPhysicalDeviceQueueFamilyProperties(ctx->gpu, &familyCount, families.data());
                    GpuProfileHost host;
                    host.vkGetInstanceProcAddr = reinterpret_cast<void*>(&vkGetInstanceProcAddr);
                    host.vkInstance = ctx->instance;
                    host.vkPhysicalDevice = ctx->gpu;
                    host.vkDevice = ctx->device;
                    host.vkTimestampPeriod = props.limits.timestampPeriod;
                    host.vkTimestampValidBits = ctx->graphicsFamily < familyCount ? families[ctx->graphicsFamily].timestampValidBits : 0;
                    host.vkPipelineStatistics = ctx->profileStats ? 1u : 0u;
                    host.vkDebugUtils = ctx->profileDebugUtils ? 1u : 0u;
                    detail::gpuProfileDeviceCreated(host);
                }
#endif
                return true;
            }
        }

        /// 지금 GPU 를 후보에서 빼고 다음 GPU 로 디바이스를 다시 만듭니다.
        bool switchDevice() {
            ctx->excluded.pushBack(ctx->gpu);
            ctx->destroyDevice();
            if(!createDevice()) return false;
            detail::clearDeviceLost();   // 옛 디바이스 것
            return true;
        }
        /// 끝난 제출을 거두고, 그 칸에 매달려 있던 것을 놓습니다(다른 큐를 아직 기다리면 그쪽 칸으로).
        /// 제출할 때와 생성할 때 부릅니다.
        void collectRetired() {
            ctx->gq.poll(ctx->device);
            if(ctx->hasTransferQueue) ctx->tq.poll(ctx->device);
            ctx->releaseFinished();
        }

        /// 디바이스 유휴를 기다리고, 그동안 제출한 것을 전부 끝난 것으로 둡니다.
        void deviceWaitIdle() {
            const VkResult r = vkDeviceWaitIdle(ctx->device);
            if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkDeviceWaitIdle", r);
            ctx->gq.markAllCompleted(ctx->device);
            ctx->tq.markAllCompleted(ctx->device);
        }

    }

#if YR_GPU_CAPTURE
    namespace {   // 아래 읽기 절(spec-65 FC2)
        void captureReadNow();
        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]);
    }
#endif

    bool Graphics::init(const GraphicsConfig& config) {
        if(ctx) return true;
        // 아래 도우미들이 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다.
        // 실패하면 ctx 만 비우고 돌아가고(owner 가 정리), 다 성공하면 owner 가 소유를 놓습니다.
        auto owner = makeUnique<VulkanContext>();
        ctx = owner.get();
        if(!createInstance() || !createDevice()) {
            ctx = nullptr;
            return false;
        }
        // 병렬 기록: 노드마다 명령 풀이 따로라(한 노드는 한 번에 한 스레드만 기록) 풀을 스레드별로 나눌 필요가 없습니다.
        if(config.recordThreads) ctx->pool = makeUnique<RecordPool>(config.recordThreads);
        owner.release();
        YR_CAPTURE(detail::gpuCaptureReadNow = captureReadNow; detail::gpuCaptureMeshSize = captureMeshSize;)
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        // 엮어 내지 못한 사슬은 버립니다(기록한 보조 명령 버퍼는 노드의 명령 풀과 함께 놓임).
        ctx->openChain = nullptr;
        ctx->openChainRef = RenderPassChain{};
        // 기다리던 읽기는 꼭 한 번 콜백합니다: 유휴를 기다려 끝난 것은 결과와 함께, 나머지(디바이스를 이미 놓은 것)는 DEVICE_LOST 로.
        if(ctx->device) deviceWaitIdle();
        detail::pollReadbacks();
        detail::flushReadbackFailures();
        delete ctx;   // 노드가 쥔 것·측정 모듈의 질의 풀도 여기서(destroyDevice)
        ctx = nullptr;
    }

    void Graphics::waitDeviceIdle() {
        if(ctx && ctx->device) deviceWaitIdle();
    }

    // ---- 디바이스 잃음(spec-62) ----

    void detail::reclaimGraphicsDevice() {
        if(!ctx || !ctx->device) return;
        ctx->openChain = nullptr;   // 엮어 내지 못한 사슬은 버림
        ctx->openChainRef = RenderPassChain{};
        waitRecording();
        ctx->destroyDevice();   // 인스턴스와 창 표면은 디바이스에 딸리지 않아 남음
    }

    detail::DeviceRecreate detail::recreateGraphicsDevice() {
        if(!ctx || ctx->device) return DeviceRecreate::FAILED;
        const size_t excluded = ctx->excluded.size();
        if(createDevice()) return DeviceRecreate::DONE;
        ctx->excluded.resize(excluded);   // 지금 못 만든 GPU 도 다음에 다시 해 보게
        return DeviceRecreate::FAILED;
    }

#ifndef NDEBUG
    // Vulkan 에는 디바이스를 일부러 잃게 하는 호출이 없어 잃은 것으로 보고만 합니다(그 뒤의 길은 같음).
    bool detail::simulateDeviceLost() {
        if(!ctx || !ctx->device) return false;
        detail::reportDeviceLost("simulated", VK_ERROR_DEVICE_LOST);
        return true;
    }
#endif

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    // data 는 PresentGraph(PresentData)·PassGraph(PassData)가 씁니다. 다른 GfxGraph 는 nullptr 로 둡니다.
    namespace {
        constexpr uint32_t SLOTS = Graphics::FRAMES_IN_FLIGHT;

        /// 화면 노드의 프레임 슬롯. 그 슬롯의 제출 번호가 끝나면 명령 버퍼와 acquire 세마포어를 다시 씁니다(설계 03 §2.3).
        /// 펜스는 노드마다 두지 않습니다(묶음 제출 — submitPending, PassData 주석).
        struct Slot {
            VkCommandBuffer cmd{};
            VkSemaphore acquired{};   // acquire 가 신호, 이 슬롯의 제출이 대기
            uint64_t serial = 0;      // 이 슬롯의 마지막 예약 번호(그래픽스 큐)
        };

        /// 노드별 백엔드 상태의 공통 기반(PresentData·PassData). 디바이스를 놓을 때 목록으로 훑습니다(yr_gfx_node_data.h).
        using NodeData = detail::GfxNodeData;

        struct PresentData : NodeData {
            VkSurfaceKHR surface{};
            uint32_t surfaceGeneration = 0;   // 표면을 만든 창 표면 세대(NativeHandle). 다르면 다시 만듦

            // ---- 디바이스에 딸린 것. deviceGeneration 이 ctx->generation 과 같을 때만 유효 ----
            uint32_t deviceGeneration = 0;
            VkCommandPool pool{};
            Slot slots[SLOTS]{};
            uint32_t slot = 0;

            VkSwapchainKHR swapchain{};
            Array<VkImage> images;
            Array<VkSemaphore> rendered;   // 이미지마다 하나. 제출이 신호, present 가 대기.
                                                 // 그 이미지가 다시 acquire 되면 다시 씀(설계 03 §2.3)
            Array<VkImageLayout> imageLayouts;   // 이미지마다 지금 레이아웃(처음 UNDEFINED, 표시한 뒤 PRESENT_SRC)
            Array<VkImageView> views;            // 이미지마다 첨부용 뷰와 화면 패스의 프레임버퍼. 스왑체인과 함께 놓음
            Array<VkFramebuffer> framebuffers;
            uint32_t swapchainSerial = 0;              // 스왑체인을 만들 때마다 +1. 화면 패스가 따라 다시 만듦
            uint32_t builtWidth = 0, builtHeight = 0;   // 스왑체인을 만들 때의 프레임버퍼 크기
            VkExtent2D extent{};                        // 스왑체인 이미지 크기. 90/270 도 회전이면 화면과 가로세로가 바뀜
            VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
                                                        // preTransform. 그리는 쪽이 이만큼 돌려서 그려야 함(프리로테이션)
            VkFormat format = VK_FORMAT_UNDEFINED;      // 스왑체인 이미지 포맷
            TextureFormat colorFormat = TextureFormat::NONE;   // 그 엔진 포맷. 열거형에 없는 포맷이면 NONE(맞는 파이프라인이 없음)
            bool vsync = true;        // 창 설정(WindowGfx). present 노드가 자기 차례마다 읽어 둠
            bool builtVsync = true;   // 지금 스왑체인을 만들 때의 vsync. 다르면 다시 만듦(설계 03 §2.4)
            bool outdated = false;   // SUBOPTIMAL 등으로 다음 프레임에 다시 만들 것

            // ---- 화면 패스(G3c). 렌더 패스·깊이 타깃을 든 RenderPassObject 의 핸들. 프레임버퍼는 위 이미지별 목록 ----
            RenderPass screen;
            uint32_t screenSwapchainSerial = 0;   // screen 을 만들 때의 swapchainSerial·구성 판(PresentGraph::passOptionsVersion)
            uint32_t screenOptionsVersion = 0;
            /// 구성의 표본 수를 스왑체인 포맷·깊이 포맷이 못 함(spec-04q G9a): 표본 수를 내리지 않고, 지우기·표시만 하며 기록 콜백을 부르지 않음.
            bool screenUnsupported = false;

            bool deviceObjectsValid() const {
                return ctx && ctx->device && pool && deviceGeneration == ctx->generation;
            }

            /// 이미지별 프레임버퍼·뷰를 놓습니다. 디바이스가 쉬고 있어야 합니다.
            void destroyFramebuffers() {
                if(deviceObjectsValid()) {
                    for(VkFramebuffer fb : framebuffers) vkDestroyFramebuffer(ctx->device, fb, nullptr);
                    for(VkImageView v : views) vkDestroyImageView(ctx->device, v, nullptr);
                }
                framebuffers.clear();
                views.clear();
            }

            /// 이미지별 프레임버퍼·뷰·세마포어와 스왑체인을 놓습니다. 디바이스가 쉬고 있어야 합니다.
            void destroySwapchain() {
                destroyFramebuffers();
                if(deviceObjectsValid()) {
                    for(VkSemaphore sm : rendered) vkDestroySemaphore(ctx->device, sm, nullptr);
                    if(swapchain) vkDestroySwapchainKHR(ctx->device, swapchain, nullptr);
                }
                rendered.clear();
                images.clear();
                imageLayouts.clear();
                swapchain = VK_NULL_HANDLE;
            }

            /// 디바이스에 딸린 것을 전부 놓습니다. 디바이스가 이미 바뀌었으면(switchDevice) 옛 디바이스와
            /// 함께 사라졌으므로 핸들만 비웁니다.
            void releaseDeviceObjects() override { destroyDeviceObjects(); }
            void destroyDeviceObjects() {
                if(deviceObjectsValid()) {
                    deviceWaitIdle();
                    destroySwapchain();
                    for(Slot& sl : slots) {
                        if(sl.acquired) vkDestroySemaphore(ctx->device, sl.acquired, nullptr);
                    }
                    vkDestroyCommandPool(ctx->device, pool, nullptr);   // 명령 버퍼도 함께
                }
                rendered.clear();
                images.clear();
                imageLayouts.clear();
                views.clear();
                framebuffers.clear();
                swapchain = VK_NULL_HANDLE;
                screen = RenderPass{};   // 지연 해제(디바이스가 바뀌었으면 GPU 쪽은 이미 놓였고 객체만 지움)
                for(Slot& sl : slots) sl = Slot{};
                pool = VK_NULL_HANDLE;
                slot = 0;
                outdated = false;
            }

            void destroySurface() {
                // 인스턴스가 먼저 사라졌으면(Graphics::free 뒤 파괴) 표면도 이미 무효입니다.
                if(surface && ctx && ctx->instance) vkDestroySurfaceKHR(ctx->instance, surface, nullptr);
                surface = VK_NULL_HANDLE;
            }

            ~PresentData() override {
                destroyDeviceObjects();   // 스왑체인이 표면보다 먼저
                destroySurface();
            }
        };

        /// 지금 디바이스의 present 큐(= 그래픽스 큐 계열)가 이 표면에 present 할 수 있는가.
        bool canPresent(VkSurfaceKHR surface) {
            VkBool32 ok = VK_FALSE;
            return vkGetPhysicalDeviceSurfaceSupportKHR(ctx->gpu, ctx->graphicsFamily, surface, &ok) == VK_SUCCESS && ok;
        }

        /// 표면을 (다시) 만듭니다. 이미 지금 창 표면 세대의 것이면 그대로.
        /// 다시 만들 때는 옛 표면에 묶인 스왑체인부터 놓습니다.
        /// 창에 표면이 없으면(android TERM_WINDOW 뒤) 옛 표면과 스왑체인을 놓고 false.
        /// TERM_WINDOW 콜백 안에서 정리하지 않고 여기로 미루는 이유는 yr_gui_mobile.cpp 의 surfaceLostCallback 참고.
        bool ensureSurface(PresentData& p, const detail::NativeHandle& h) {
            const bool present = hasSurface(h);
            if(present && p.surface && p.surfaceGeneration == h.surfaceGeneration) return true;
            if(p.swapchain && p.deviceObjectsValid()) {
                deviceWaitIdle();
                p.destroySwapchain();
            }
            p.destroySurface();
            if(!present) return false;
            const VkResult r = createSurface(h, &p.surface);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to create Vulkan surface:", static_cast<int>(r));
                p.surface = VK_NULL_HANDLE;
                return false;
            }
            p.surfaceGeneration = h.surfaceGeneration;
            return true;
        }

        /// 명령 풀, 슬롯별 명령 버퍼·펜스·세마포어. 지금 디바이스 것이면 그대로.
        bool ensureDeviceObjects(PresentData& p) {
            if(p.deviceObjectsValid()) return true;
            p.destroyDeviceObjects();   // 옛 디바이스 것이면 핸들만 비움

            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            if(vkCreateCommandPool(ctx->device, &pi, nullptr, &p.pool) != VK_SUCCESS) {
                p.pool = VK_NULL_HANDLE;
                return false;
            }
            p.deviceGeneration = ctx->generation;

            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = p.pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = SLOTS;
            bool ok = vkAllocateCommandBuffers(ctx->device, &ai, cmds) == VK_SUCCESS;

            VkSemaphoreCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            for(uint32_t i = 0; ok && i < SLOTS; ++i) {
                p.slots[i].cmd = cmds[i];
                ok = vkCreateSemaphore(ctx->device, &si, nullptr, &p.slots[i].acquired) == VK_SUCCESS;
            }
            if(!ok) {
                LOGWITH("Failed to create per-frame Vulkan objects");
                p.destroyDeviceObjects();
                return false;
            }
            return true;
        }

        /// vsync 켬 = FIFO. 끔 = IMMEDIATE → MAILBOX → FIFO(설계 03 §2.4, tearing 허용 쪽). FIFO 만 스펙 보장.
        VkPresentModeKHR choosePresentMode(VkSurfaceKHR surface, bool vsync) {
            if(vsync) return VK_PRESENT_MODE_FIFO_KHR;
            uint32_t n = 0;
            vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->gpu, surface, &n, nullptr);
            Array<VkPresentModeKHR> v(n);
            vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->gpu, surface, &n, v.data());
            for(VkPresentModeKHR want : { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR }) {
                for(VkPresentModeKHR m : v) if(m == want) return m;
            }
            return VK_PRESENT_MODE_FIFO_KHR;
        }

        VkSurfaceFormatKHR chooseFormat(VkSurfaceKHR surface) {
            uint32_t n = 0;
            vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->gpu, surface, &n, nullptr);
            Array<VkSurfaceFormatKHR> v(n);
            vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->gpu, surface, &n, v.data());
            if(v.empty() || (v.size() == 1 && v[0].format == VK_FORMAT_UNDEFINED)) {
                return { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
            }
            for(VkFormat want : { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM }) {
                for(auto& f : v) {
                    if(f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) return f;
                }
            }
            return v[0];
        }

        /// 스왑체인을 (다시) 만듭니다. 옛 것이 있으면 oldSwapchain 으로 넘기고 놓습니다.
        /// 다시 만들 때는 호출자가 디바이스 유휴를 기다린 뒤 부릅니다.
        /// 표면 크기가 0(최소화)이면 VK_NOT_READY.
        VkResult buildSwapchain(PresentData& p, uint32_t width, uint32_t height) {
            VkSurfaceCapabilitiesKHR caps{};
            VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx->gpu, p.surface, &caps);
            if(r != VK_SUCCESS) return r;

            // 프리로테이션: 표면의 지금 회전을 그대로 preTransform 으로 줍니다. IDENTITY 로 두면 합성기가 대신
            // 돌리는데, android 10 이상은 그때 present 마다 SUBOPTIMAL 을 돌려줘 재생성이 끝나지 않습니다.
            // 이미지는 회전 전(기기 기본 방향) 기준 크기라, 90/270 도면 창 크기의 가로세로를 바꿔 씁니다.
            // android 의 currentExtent 는 직전 스왑체인 버퍼 크기를 따라가 회전 중엔 어느 방향일지 정해져 있지 않으므로
            // 쓰지 않습니다(실측: 돌린 직후 2208x1840, 돌린 채 표면을 새로 붙이면 1840x2208). 스펙이 요구하는 것은
            // min~max 범위뿐이고, 데스크톱은 min = max = currentExtent 라 결과가 같습니다.
            VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;
            if(!(caps.supportedTransforms & transform)) transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            const bool swapAxes = (transform & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR
                | VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR)) != 0;

            const uint32_t w = swapAxes ? height : width, h = swapAxes ? width : height;
            VkExtent2D extent;
            extent.width = w < caps.minImageExtent.width ? caps.minImageExtent.width
                : (w > caps.maxImageExtent.width ? caps.maxImageExtent.width : w);
            extent.height = h < caps.minImageExtent.height ? caps.minImageExtent.height
                : (h > caps.maxImageExtent.height ? caps.maxImageExtent.height : h);
            if(extent.width == 0 || extent.height == 0) return VK_NOT_READY;

            uint32_t count = caps.minImageCount > 3 ? caps.minImageCount : 3;
            if(caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;

            const VkSurfaceFormatKHR format = chooseFormat(p.surface);

            VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            if(!(caps.supportedCompositeAlpha & alpha)) {
                for(uint32_t b = 1; b; b <<= 1) {
                    if(caps.supportedCompositeAlpha & b) { alpha = static_cast<VkCompositeAlphaFlagBitsKHR>(b); break; }
                }
            }

            VkSwapchainCreateInfoKHR info{};
            info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
            info.surface = p.surface;
            info.minImageCount = count;
            info.imageFormat = format.format;
            info.imageColorSpace = format.colorSpace;
            info.imageExtent = extent;
            info.imageArrayLayers = 1;
            info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;   // 화면 패스의 색 타깃으로만 씀(지우기도 패스가 함)
            info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;   // present 도 그래픽스 계열
            info.preTransform = transform;
            info.compositeAlpha = alpha;
            info.presentMode = choosePresentMode(p.surface, p.vsync);
            info.clipped = VK_TRUE;
            info.oldSwapchain = p.swapchain;

            VkSwapchainKHR created{};
            r = vkCreateSwapchainKHR(ctx->device, &info, nullptr, &created);
            if(r != VK_SUCCESS) {
                LOGWITH("vkCreateSwapchainKHR failed:", static_cast<int>(r));
                return r;
            }
            p.destroySwapchain();   // 옛 스왑체인(oldSwapchain 으로 넘겨 은퇴)과 이미지별 세마포어
            p.swapchain = created;

            uint32_t n = 0;
            vkGetSwapchainImagesKHR(ctx->device, created, &n, nullptr);
            p.images.resize(n);
            vkGetSwapchainImagesKHR(ctx->device, created, &n, p.images.data());
            VkSemaphoreCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            p.rendered.assign(n, VK_NULL_HANDLE);
            for(VkSemaphore& sm : p.rendered) {
                if(vkCreateSemaphore(ctx->device, &si, nullptr, &sm) != VK_SUCCESS) {
                    LOGWITH("Failed to create present semaphores");
                    p.destroySwapchain();
                    return VK_ERROR_OUT_OF_HOST_MEMORY;
                }
            }
            p.imageLayouts.assign(n, VK_IMAGE_LAYOUT_UNDEFINED);
            p.builtWidth = width;
            p.builtHeight = height;
            p.extent = extent;
            p.transform = transform;
            p.format = format.format;
            switch(format.format) {   // 파이프라인의 타깃 배치로 쓸 엔진 포맷
                case VK_FORMAT_B8G8R8A8_UNORM: p.colorFormat = TextureFormat::BGRA8_UNORM; break;
                case VK_FORMAT_B8G8R8A8_SRGB: p.colorFormat = TextureFormat::BGRA8_SRGB; break;
                case VK_FORMAT_R8G8B8A8_UNORM: p.colorFormat = TextureFormat::RGBA8_UNORM; break;
                case VK_FORMAT_R8G8B8A8_SRGB: p.colorFormat = TextureFormat::RGBA8_SRGB; break;
                default:
                    LOGWITH("Swapchain format has no engine TextureFormat; no pipeline can draw to the screen:", static_cast<int>(format.format));
                    p.colorFormat = TextureFormat::NONE;
                    break;
            }
            p.builtVsync = p.vsync;
            p.outdated = false;
            ++p.swapchainSerial;
            return VK_SUCCESS;
        }

        /// 디바이스 유휴를 기다린 뒤 스왑체인을 다시 만듭니다.
        VkResult rebuildSwapchain(PresentData& p, uint32_t width, uint32_t height) {
            deviceWaitIdle();
            return buildSwapchain(p, width, height);
        }

        /// 창의 프레임버퍼 크기. 최소화 등으로 0 이면 false.
        bool framebufferSize(const detail::NativeHandle& h, uint32_t* width, uint32_t* height) {
            if(h.width <= 0 || h.height <= 0) return false;
            *width = static_cast<uint32_t>(h.width);
            *height = static_cast<uint32_t>(h.height);
            return true;
        }
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<NodeData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // =====================================================================
    // 리소스 (spec-04b G2b: 버퍼·업로드·지연 해제)
    // =====================================================================
    //
    // 업로드는 업로드 큐(전송 전용 계열이 있으면 TQ, 없으면 그래픽스 큐)에 스테이징 → 복사를 제출하고 CPU 는 기다리지
    // 않습니다. TQ 면 복사 뒤에 큐 소유권 해제 배리어를 치고, 바로 이어 그 TQ 제출이 신호하는 세마포어를 기다리는 그래픽스 큐
    // 제출에서 짝 획득 배리어를 칩니다(노드는 할 일 없음). 그래픽스 큐로 올렸으면 복사 뒤 메모리 배리어(전송 쓰기 → 정점·
    // 인덱스·유니폼·셰이더 읽기)로 끝입니다. 같은 큐의 뒤 제출은 그 배리어의 두 번째 범위에 들기 때문입니다.
    // 어느 쪽이든 리소스의 업로드 번호는 그래픽스 큐 번호입니다. 노드가 기록 중이면 그래픽스 큐 쪽 제출은 그 노드의 제출에 실립니다.
    //
    // 갱신 가능한 버퍼는 CPU 가 쓰는 메모리의 링 사본입니다. 사본마다 그래픽스 큐 번호(graphicsUse)를 들고, 갱신할 때
    // 그 번호가 끝난 사본에 씁니다. G3 의 기록은 사본과 객체 둘 다의 graphicsUse 를 찍어야 합니다.

    namespace {
        GfxResult toResult(VkResult r) {
            switch(r) {
                case VK_ERROR_OUT_OF_HOST_MEMORY: return GfxResult::OUT_OF_HOST_MEMORY;
                case VK_ERROR_OUT_OF_DEVICE_MEMORY: return GfxResult::OUT_OF_DEVICE_MEMORY;
                case VK_ERROR_DEVICE_LOST: return GfxResult::DEVICE_LOST;
                default: return GfxResult::BACKEND_ERROR;
            }
        }

        void failVk(VkResult r) {
            if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("resource creation", r);
            detail::setGfxResult(toResult(r), static_cast<int64_t>(r));
        }

        /// 생성 함수 머리. 병렬 기록 콜백에서 부르면(금지) 디버그에서 알리고 실패합니다.
        bool deviceReady() {
            YR_GFX_TICK_ONLY(false);
            if(ctx && ctx->device) return true;
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return false;
        }

        /// 객체가 지금 디바이스의 것인가. 디바이스를 다시 만들었거나 free 뒤면 GPU 쪽은 이미 사라졌습니다.
        bool isCurrent(const VulkanObject* o) { return ctx && ctx->device && o->generation == ctx->generation; }

        VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return a ? (v + a - 1) / a * a : v; }

        struct BufferCopy {
            VkBuffer buffer{};
            VmaAllocation alloc{};
            uint8_t* mapped{};          // 갱신 가능 버퍼만(계속 매핑)
            uint64_t graphicsUse = 0;   // 이 사본을 그래픽스 큐에서 마지막으로 쓴 번호(G3 이 찍음)
            uint32_t vertexCount = 0;   // 메시: 이 사본의 그리기 개수
            uint32_t indexCount = 0;
        };

        /// Mesh·UniformBuffer 공용. 고정이면 copies[0] 하나(GPU 전용 메모리, 업로드로 채움),
        /// 갱신 가능이면 링 사본(CPU 가 쓰는 메모리)이고 current 가 지금 사본입니다.
        struct BufferObject : VulkanObject {
            bool fixed = true;
            VkBufferUsageFlags usage = 0;
            VkDeviceSize size = 0;          // 사본 하나의 바이트 수
            BufferCopy copies[Graphics::MAX_RING_COPIES]{};
            uint32_t copyCount = 0;
            uint32_t current = 0;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0;
            uint32_t indexSize = 0, indexCapacity = 0;
            VkDeviceSize indexOffset = 0;   // 인덱스 영역 시작(4 바이트 정렬)
            uint32_t positionOffset = 0;    // 가속 구조가 읽는 위치(MeshCreationOptions, 생성은 보지 않음 — createBottomLevel 이 검사)
            MeshPositionFormat positionFormat = MeshPositionFormat::FLOAT3;
            BufferCopy accelPositions{};    // rq.snormPositionCopy 일 때 SNORM16X4 고정 메시의 BLAS 전용 float3 위치(빽빽, 12 바이트 간격)
            // 유니폼 버퍼·저장 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            bool dynamic = false;
            bool writable = false;          // 저장 버퍼: 셰이더가 쓰는 자리에 묶을 수 있음
            bool indirect = false;          // 저장 버퍼: 간접 인자로 읽을 수 있음(INDIRECT_BUFFER 용도, spec-34 IBa)
            bool zeroed = false;            // 고정인데 처음 내용 없이 0 으로 만듦(GPU 가 채움) — 잃은 뒤 다시 0 으로 되살림(spec-62)
            /// 갱신 가능 버퍼(메시 포함)의 최신 내용. 사본을 바꿀 때 통째로 옮깁니다. 고정 유니폼 버퍼도 detail::keepsForRestore 면 있습니다.
            /// 있으면 디바이스를 잃은 뒤 되살아납니다(spec-62).
            Array<uint8_t> shadow;
        };

        /// vma 가 없으면(디바이스가 이미 사라짐) CPU 쪽만 지웁니다.
        void destroyBuffer(VulkanObject* o, VmaAllocator vma) {
            auto b = static_cast<BufferObject*>(o);
            if(vma) {
                for(uint32_t i = 0; i < b->copyCount; ++i) vmaDestroyBuffer(vma, b->copies[i].buffer, b->copies[i].alloc);
                if(b->accelPositions.buffer) vmaDestroyBuffer(vma, b->accelPositions.buffer, b->accelPositions.alloc);
            }
            delete b;
        }

        /// 디바이스를 놓을 때 핸들이 살아 있으면 GPU 쪽만 놓습니다. 객체는 핸들이 놓일 때 destroyBuffer(vma 없이)가 지웁니다.
        void releaseBufferGpu(VulkanObject* o, VmaAllocator vma) {
            auto b = static_cast<BufferObject*>(o);
            for(uint32_t i = 0; i < b->copyCount; ++i) vmaDestroyBuffer(vma, b->copies[i].buffer, b->copies[i].alloc);
            b->copyCount = 0;
            if(b->accelPositions.buffer) vmaDestroyBuffer(vma, b->accelPositions.buffer, b->accelPositions.alloc);
            b->accelPositions = {};
        }

        struct StagingObject : VulkanObject {
            VkBuffer buffer{};
            VmaAllocation alloc{};
        };

        void destroyStaging(VulkanObject* o, VmaAllocator vma) {
            auto s = static_cast<StagingObject*>(o);
            if(vma) vmaDestroyBuffer(vma, s->buffer, s->alloc);
            delete s;
        }

        /// hostWrite 면 CPU 가 차례로 쓰는 메모리(계속 매핑, *mapped), 아니면 GPU 전용 메모리.
        VkResult createVkBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostWrite, VkBuffer* buffer, VmaAllocation* alloc, uint8_t** mapped) {
            VkBufferCreateInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bi.size = size;
            bi.usage = usage;
            bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;   // TQ 로 올리면 소유권 이전(해제·획득 배리어 쌍)
            VmaAllocationCreateInfo ai{};
            ai.usage = hostWrite ? VMA_MEMORY_USAGE_AUTO : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            if(hostWrite) ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VmaAllocationInfo info{};
            const VkResult r = vmaCreateBuffer(ctx->vma, &bi, &ai, buffer, alloc, &info);
            if(r == VK_SUCCESS && mapped) *mapped = static_cast<uint8_t*>(info.pMappedData);
            return r;
        }

        /// 마지막 참조가 놓인 객체를 해제 목록에 넣습니다.
        void disposeObject(VulkanObject* o) {
            YR_GFX_TICK_ONLY();
            if(!isCurrent(o)) {   // 디바이스와 함께 GPU 쪽은 이미 사라짐
                lost.unlink(o);
                o->destroy(o, VK_NULL_HANDLE);
                return;
            }
            waitRecording();   // 병렬 기록이 이것을 쓰는 중일 수 있고, 그 기록이 쓴 번호를 찍은 뒤에 판정해야 함
            ctx->live.unlink(o);
            ctx->releaseWhenDone(o);   // 거두기는 다음 제출·생성 때. 놓을 때마다 훑지 않습니다
        }

        // ---- 업로드 ------------------------------------------------------------------------------

        struct UploadRegion {
            const void* data;
            VkDeviceSize offset;   // 대상 버퍼(= 스테이징)의 바이트 위치
            VkDeviceSize size;
        };

        /// 업로드 명령 버퍼를 엽니다(이미 열려 있으면 그대로).
        VkResult openUploadCmd() {
            UploadRecorder& u = ctx->upload;
            if(u.cmd) return VK_SUCCESS;
            QueueTimeline& q = ctx->uploadQueue();
            VkCommandBuffer cmd{};
            if(!q.freeCmds.empty()) {
                cmd = q.freeCmds.back();
                q.freeCmds.popBack();
            }
            else {
                VkCommandBufferAllocateInfo ai{};
                ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                ai.commandPool = q.pool;
                ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                ai.commandBufferCount = 1;
                const VkResult r = vkAllocateCommandBuffers(ctx->device, &ai, &cmd);
                if(r != VK_SUCCESS) return r;
            }
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            const VkResult r = vkBeginCommandBuffer(cmd, &bi);   // 풀이 RESET 비트라 다시 쓸 때 암묵 리셋
            if(r != VK_SUCCESS) {
                q.freeCmds.pushBack(cmd);
                return r;
            }
            u.cmd = cmd;
            return VK_SUCCESS;
        }

        /// regions 를 스테이징에 담아 dst 의 buffer 로 복사하는 명령을 기록합니다. 스테이징의 배치는 대상과 같습니다.
        /// 실패하면 아무것도 기록하지 않습니다. dst 와 스테이징은 제출 때 번호가 찍힙니다.
        VkResult recordUpload(BufferObject* dst, VkBuffer buffer, const UploadRegion* regions, size_t count) {
            VkDeviceSize total = 0;
            for(size_t i = 0; i < count; ++i) total = yr::max(total, regions[i].offset + regions[i].size);
            if(total == 0) return VK_SUCCESS;

            auto staging = makeUnique<StagingObject>();
            uint8_t* mapped = nullptr;
            VkResult r = createVkBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, &staging->buffer, &staging->alloc, &mapped);
            if(r != VK_SUCCESS) return r;
            r = openUploadCmd();
            if(r != VK_SUCCESS) {
                vmaDestroyBuffer(ctx->vma, staging->buffer, staging->alloc);
                return r;
            }

            Array<VkBufferCopy> copies(count);
            for(size_t i = 0; i < count; ++i) {
                std::memcpy(mapped + regions[i].offset, regions[i].data, static_cast<size_t>(regions[i].size));
                copies[i] = { regions[i].offset, regions[i].offset, regions[i].size };
            }
            vmaFlushAllocation(ctx->vma, staging->alloc, 0, VK_WHOLE_SIZE);   // 일관 메모리면 아무것도 안 함

            UploadRecorder& u = ctx->upload;
            vkCmdCopyBuffer(u.cmd, staging->buffer, buffer, static_cast<uint32_t>(copies.size()), copies.data());
            if(ctx->hasTransferQueue) {
                VkBufferMemoryBarrier b{};
                b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.dstAccessMask = 0;   // 해제 쪽에서는 무시됨
                b.srcQueueFamilyIndex = ctx->tq.family;
                b.dstQueueFamilyIndex = ctx->gq.family;
                b.buffer = buffer;
                b.offset = 0;
                b.size = VK_WHOLE_SIZE;
                u.releases.pushBack(b);
                b.srcAccessMask = 0;   // 획득 쪽에서는 무시됨
                b.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT
                    | VK_ACCESS_SHADER_WRITE_BIT    // 쓰는 저장 버퍼(컴퓨트가 덮어씀)
                    | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;   // 간접 인자 저장 버퍼(처음 내용)
                u.acquireBuffers.pushBack(b);
            }

            staging->destroy = destroyStaging;
            staging->generation = ctx->generation;
            for(VulkanObject* o : { static_cast<VulkanObject*>(dst), static_cast<VulkanObject*>(staging.get()) }) {
                o->uploadSerial = UNSUBMITTED;
                u.stamps.pushBack(o);
            }
            ctx->releaseWhenDone(staging.release());   // 제출 전이라 업로드 큐의 nextRelease 로. 제출해 끝나면 해제
            return VK_SUCCESS;
        }

        /// 열린 업로드 명령 버퍼를 닫아 제출하고, 모은 것에 그래픽스 큐 번호를 찍습니다. 열린 것이 없으면 VK_SUCCESS.
        /// TQ 면 TQ 제출(세마포어 신호) 뒤 짝 획득을 그래픽스 큐에 냅니다. 노드가 기록 중이면 그래픽스 큐 쪽은 그 노드의 제출에 싣고
        /// 예상 번호를 찍습니다. 실패하면 기록한 전송은 실행되지 않으므로 번호 0(기다릴 것 없음)을 찍습니다.
        VkResult submitUploads() {
            UploadRecorder& u = ctx->upload;
            if(!u.cmd) return VK_SUCCESS;
            // 노드 밖의 제출이면 먼저 돈 노드 중 아직 내지 않은 것을 먼저 내 도는 순서를 지킵니다(그래프 실행 밖이면 쌓인 것이 없음).
            // 실패해도 그 노드들은 실행되지 않은 것으로 정리되므로(submitPending) 업로드는 이어 냅니다.
            if(!ctx->recording) submitPending();
            QueueTimeline& g = ctx->gq;
            if(ctx->hasTransferQueue) {
                vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                    0, nullptr, static_cast<uint32_t>(u.releases.size()), u.releases.data(), 0, nullptr);
            }
            else {
                for(const MipChain& m : u.mipChains) m.record(u.cmd);   // 업로드가 그래픽스 큐(이미지는 이미 셰이더 읽기 레이아웃)
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT
                    | VK_ACCESS_SHADER_WRITE_BIT    // 쓰는 저장 버퍼·저장 텍스처(컴퓨트가 덮어씀 — 쓰기 뒤 쓰기)
                    | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;   // 간접 인자 저장 버퍼(처음 내용)
                vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
                        | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                    1, &mb, 0, nullptr, 0, nullptr);
            }
            VkResult r = vkEndCommandBuffer(u.cmd);

            // 그래픽스 큐에서 실행할 명령 버퍼(TQ 면 획득, 아니면 업로드 자체)와 기다릴 세마포어
            VkCommandBuffer graphicsCmd = ctx->hasTransferQueue ? VK_NULL_HANDLE : u.cmd;
            VkSemaphore wait{};
            if(r == VK_SUCCESS && ctx->hasTransferQueue) {
                QueueTimeline& t = ctx->tq;
                VkFence fence{};
                if(!t.freeFences.empty()) {
                    fence = t.freeFences.back();
                    t.freeFences.popBack();
                }
                else {
                    VkFenceCreateInfo fi{};
                    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                    r = vkCreateFence(ctx->device, &fi, nullptr, &fence);
                }
                if(r == VK_SUCCESS) {
                    if(!g.freeSemaphores.empty()) {
                        wait = g.freeSemaphores.back();
                        g.freeSemaphores.popBack();
                    }
                    else {
                        VkSemaphoreCreateInfo si{};
                        si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
                        r = vkCreateSemaphore(ctx->device, &si, nullptr, &wait);
                    }
                }
                if(r == VK_SUCCESS) {
                    VkSubmitInfo si{};
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.commandBufferCount = 1;
                    si.pCommandBuffers = &u.cmd;
                    si.signalSemaphoreCount = 1;
                    si.pSignalSemaphores = &wait;
                    r = vkQueueSubmit(t.queue, 1, &si, fence);
                    if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkQueueSubmit", r);
                }
                if(r == VK_SUCCESS) {
                    t.pending.pushBack({ ++t.submitted, fence, true, { u.cmd }, {}, {} });
                }
                else {
                    if(fence) t.freeFences.pushBack(fence);
                    if(wait) g.freeSemaphores.pushBack(wait);
                    wait = VK_NULL_HANDLE;
                    t.freeCmds.pushBack(u.cmd);
                }

                // 짝 획득: 세마포어 대기(모든 단계) 뒤 TQ 의 해제와 같은 배리어를 그래픽스 큐 쪽에서
                if(r == VK_SUCCESS) {
                    if(!g.freeCmds.empty()) {
                        graphicsCmd = g.freeCmds.back();
                        g.freeCmds.popBack();
                    }
                    else {
                        VkCommandBufferAllocateInfo ai{};
                        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                        ai.commandPool = g.pool;
                        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                        ai.commandBufferCount = 1;
                        r = vkAllocateCommandBuffers(ctx->device, &ai, &graphicsCmd);
                    }
                }
                if(r == VK_SUCCESS) {
                    VkCommandBufferBeginInfo bi{};
                    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    r = vkBeginCommandBuffer(graphicsCmd, &bi);
                    if(r == VK_SUCCESS) {
                        vkCmdPipelineBarrier(graphicsCmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
                                | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                            static_cast<uint32_t>(u.acquireBuffers.size()), u.acquireBuffers.data(),
                            static_cast<uint32_t>(u.acquireImages.size()), u.acquireImages.data());
                        for(const MipChain& m : u.mipChains) m.record(graphicsCmd);   // 획득으로 셰이더 읽기 레이아웃이 된 뒤
                        r = vkEndCommandBuffer(graphicsCmd);
                    }
                    if(r != VK_SUCCESS) g.freeCmds.pushBack(graphicsCmd);
                }
                // TQ 는 이미 제출됐는데 획득을 못 내면 세마포어가 신호된 채 남으므로 버리지 않고 기다려 정리합니다.
                if(r != VK_SUCCESS && wait) {
                    vkQueueWaitIdle(t.queue);
                    vkDestroySemaphore(ctx->device, wait, nullptr);
                    wait = VK_NULL_HANDLE;
                }
            }

            uint64_t serial = 0;
            if(r == VK_SUCCESS && ctx->recording) {
                ctx->rides.pushBack({ graphicsCmd, wait });   // 기록 중인 직렬 노드의 제출에 실음
                serial = ctx->recordingSerial;
            }
            else if(r == VK_SUCCESS) {
                VkFence fence{};
                if(!g.freeFences.empty()) {
                    fence = g.freeFences.back();
                    g.freeFences.popBack();
                }
                else {
                    VkFenceCreateInfo fi{};
                    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                    r = vkCreateFence(ctx->device, &fi, nullptr, &fence);
                }
                if(r == VK_SUCCESS) {
                    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                    VkSubmitInfo si{};
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.waitSemaphoreCount = wait ? 1 : 0;
                    si.pWaitSemaphores = &wait;
                    si.pWaitDstStageMask = &waitStage;
                    si.commandBufferCount = 1;
                    si.pCommandBuffers = &graphicsCmd;
                    r = vkQueueSubmit(g.queue, 1, &si, fence);
                    if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkQueueSubmit", r);
                }
                if(r == VK_SUCCESS) {
                    serial = ++g.reserved;   // 쌓인 노드를 다 냈으므로 reserved == submitted 였음
                    g.submitted = serial;
                    g.pending.pushBack({ serial, fence, true, { graphicsCmd }, {}, {} });
                    if(wait) g.pending.back().semaphores.pushBack(wait);
                    g.onSubmitted();
                }
                else {
                    if(fence) g.freeFences.pushBack(fence);
                    g.freeCmds.pushBack(graphicsCmd);
                    if(wait) {   // TQ 는 신호하므로 다 끝난 뒤 버림
                        vkQueueWaitIdle(ctx->tq.queue);
                        vkDestroySemaphore(ctx->device, wait, nullptr);
                    }
                }
            }
            else if(!ctx->hasTransferQueue) {
                g.freeCmds.pushBack(u.cmd);   // 닫기에 실패한 그래픽스 큐 업로드
            }
            for(VulkanObject* o : u.stamps) o->uploadSerial = serial;
            u.stamps.clear();
            u.releases.clear();
            u.acquireBuffers.clear();
            u.acquireImages.clear();
            u.mipChains.clear();
            u.cmd = VK_NULL_HANDLE;
            g.onSubmitted();   // 실패했어도 번호 0 으로 다시 판정하면 바로 놓임(기록 중이면 아직 nextRelease 에 남음)
            collectRetired();
            return r;
        }

        /// 생성 하나의 업로드를 마칩니다. 묶음 밖이면 바로 제출합니다.
        VkResult finishCreationUpload() {
            return ctx->upload.depth ? VK_SUCCESS : submitUploads();
        }

        // ---- 링 사본 ------------------------------------------------------------------------------

        /// GPU 가 다 읽은 사본을 고릅니다(지금 사본이 그렇다면 그대로). 모두 쓰이는 중이면 상한까지 늘리고, 그다음엔
        /// 가장 먼저 끝날 사본을 기다립니다. 고른 사본이 지금 사본과 다르면 *switched = true.
        /// 아직 제출하지 않은 기록이 쓰는 사본뿐이라 기다릴 수 없으면 false.
        bool acquireWritableCopy(BufferObject* b, uint32_t* out, bool* switched) {
            QueueTimeline& g = ctx->gq;
            if(g.isDone(ctx->device, b->copies[b->current].graphicsUse)) {
                *out = b->current;
                *switched = false;
                return true;
            }
            for(uint32_t i = 0; i < b->copyCount; ++i) {
                if(i != b->current && g.isDone(ctx->device, b->copies[i].graphicsUse)) {
                    *out = i;
                    *switched = true;
                    return true;
                }
            }
            if(b->copyCount < Graphics::MAX_RING_COPIES) {
                BufferCopy& c = b->copies[b->copyCount];
                if(createVkBuffer(b->size, b->usage, true, &c.buffer, &c.alloc, &c.mapped) == VK_SUCCESS) {
#if YR_GPU_PROFILE
                    nameVk(b->debugName.cStr(), GpuDebugObjectType::BUFFER, c.buffer);   // 늘어난 링 사본에도 이름(③a)
#endif
                    *out = b->copyCount++;
                    *switched = true;
                    return true;
                }
                c = BufferCopy{};   // 늘리지 못하면 기다립니다
            }
            uint32_t oldest = 0;
            for(uint32_t i = 1; i < b->copyCount; ++i) {
                if(b->copies[i].graphicsUse < b->copies[oldest].graphicsUse) oldest = i;
            }
            if(!g.waitFor(ctx->device, b->copies[oldest].graphicsUse)) {
                YR_DEBUG_ALERT("every ring copy is used by command buffers not yet submitted");
                return false;
            }
            *out = oldest;
            *switched = oldest != b->current;
            return true;
        }

        void writeCopy(BufferCopy& c, VkDeviceSize offset, const void* data, VkDeviceSize size) {
            if(size == 0) return;
            std::memcpy(c.mapped + offset, data, static_cast<size_t>(size));
            vmaFlushAllocation(ctx->vma, c.alloc, offset, size);
        }

        bool bufferUploaded(const BufferObject* b) {
            if(!b->fixed) return true;
            if(!isCurrent(b)) return false;
            return ctx->gq.isDone(ctx->device, b->uploadSerial);
        }

        /// 빈 핸들이면 알리고, 잃은 디바이스의 핸들이면 한 번 남기고(결과 DEVICE_LOST) nullptr.
        BufferObject* liveBuffer(detail::GfxObject* o) {
            auto b = static_cast<BufferObject*>(o);
            if(!b || !isCurrent(b)) {
                if(b) {
                    detail::logStaleHandle(b, "Buffer");
                    if(detail::onGfxTickThread()) detail::setGfxResult(GfxResult::DEVICE_LOST);   // 그리기는 기록 스레드에서도 부름
                }
                else YR_DEBUG_ALERT("buffer handle is empty");
                return nullptr;
            }
            return b;
        }

        /// 만든 객체를 핸들에 넘길 준비. 실패한 객체는 이 함수를 거치지 않고 destroyBuffer 로 지웁니다.
        BufferObject* adopt(UniquePtr<BufferObject> b) {
            b->destroy = destroyBuffer;
            b->releaseGpu = releaseBufferGpu;
            b->generation = ctx->generation;
            ctx->live.link(b.get());
            detail::setGfxResult(GfxResult::OK);
            return b.release();
        }
    }

    void Graphics::beginUploadBatch() {
        YR_GFX_TICK_ONLY();
        if(!ctx || !ctx->device) return;
        ++ctx->upload.depth;
    }

    void Graphics::endUploadBatch() {
        YR_GFX_TICK_ONLY();
        if(!ctx || !ctx->device || ctx->upload.depth == 0) return;
        if(--ctx->upload.depth) return;
        const VkResult r = submitUploads();
        if(r == VK_SUCCESS) detail::setGfxResult(GfxResult::OK);
        else failVk(r);
    }

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        const bool indexed = o.indices || ((!o.fixed || o.gpuWritable) && o.indexCount > 0);   // gpuWritable 은 컴퓨트가 인덱스를 써도 됨
        if(o.vertexStride == 0 || o.vertexCount == 0 || (o.fixed && !o.vertices && !o.gpuWritable)
            || (o.indices && o.indexCount == 0)
            || (indexed && o.indexSize != 2 && o.indexSize != 4)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.gpuWritable && !ctx->features.compute) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }
        if(o.gpuWritable && !o.fixed) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::WRITABLE_UPDATE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->vertexStride = o.vertexStride;
        b->vertexCapacity = o.vertexCount;
        b->indexSize = indexed ? o.indexSize : 0;
        b->indexCapacity = indexed ? o.indexCount : 0;
        const VkDeviceSize vertexBytes = VkDeviceSize(o.vertexStride) * o.vertexCount;
        b->indexOffset = alignUp(vertexBytes, 4);
        b->size = indexed ? b->indexOffset + VkDeviceSize(b->indexSize) * b->indexCapacity : vertexBytes;
        b->usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
            | (indexed ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : 0) | (o.fixed ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0);
        if(o.gpuWritable) {
            // 컴퓨트가 쓰는 메시(spec-58 AN4): 같은 버퍼가 쓰는 저장 칸 하나(Graphics::meshStorage). 크기는 4 의 배수로 올림.
            b->size = alignUp(b->size, 4);
            if(b->size > ctx->gfxLimits.maxStorageBufferBinding) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
                return {};
            }
            b->usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            b->writable = true;
            b->elementSize = b->elementStride = uint32_t(b->size);
            b->elementCount = 1;
        }
        // ray query 장치의 고정 메시는 BLAS 입력이 될 수 있게(장치 주소). 메시 쪽에서는 알 수 없으므로 모두 켭니다.
        if(o.fixed && ctx->rq.enabled) {
            b->usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        }
        b->positionOffset = o.positionOffset;
        b->positionFormat = o.positionFormat;

        BufferCopy& c = b->copies[0];
        VkResult r = createVkBuffer(b->size, b->usage, !o.fixed, &c.buffer, &c.alloc, &c.mapped);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        b->copyCount = 1;
        c.vertexCount = o.vertices || o.gpuWritable ? o.vertexCount : 0;
        c.indexCount = o.indices || (o.gpuWritable && indexed) ? o.indexCount : 0;   // gpuWritable 은 컴퓨트가 쓰니 가득으로 셈

        if(o.fixed) {
            // gpuWritable 이고 vertices 가 없으면 정점 자리는 0(컴퓨트가 채우기 전에 그려도 정해진 값)
            // (인덱스도 없으면 버퍼 전체를 0 — 인덱스 자리도 정해진 값)
            b->zeroed = !o.vertices && !o.indices;
            Array<uint8_t> zeros;
            if(!o.vertices) zeros.assign(size_t(o.indices ? vertexBytes : b->size), 0);
            UploadRegion regions[2] = { { o.vertices ? o.vertices : zeros.data(), 0, o.vertices || o.indices ? vertexBytes : b->size },
                                        { o.indices, b->indexOffset, VkDeviceSize(b->indexSize) * o.indexCount } };
            r = recordUpload(b.get(), c.buffer, regions, o.indices ? 2 : 1);
            // R1: SNORM16X4 위치를 float3 로 풀어 BLAS 전용 버퍼에(createBottomLevel 이 이것을 FLOAT3 로 읽음). w 는 버림. 값은 SNORM 정의 max(c / 32767, −1).
            // 오프셋·간격이 맞지 않으면 만들지 않음(createBottomLevel 이 원래 검사로 거절).
            if(r == VK_SUCCESS && !o.gpuWritable && ctx->rq.snormPositionCopy && o.positionFormat == MeshPositionFormat::SNORM16X4
                && o.positionOffset + 8 <= o.vertexStride && o.positionOffset % 2 == 0 && o.vertexStride % 2 == 0) {
                Array<float> positions(size_t(o.vertexCount) * 3);
                const uint8_t* src = static_cast<const uint8_t*>(o.vertices) + o.positionOffset;
                for(uint32_t v = 0; v < o.vertexCount; ++v) {
                    int16_t s[3];
                    std::memcpy(s, src + size_t(v) * o.vertexStride, sizeof(s));
                    for(int k = 0; k < 3; ++k) { positions[size_t(v) * 3 + k] = yr::max(float(s[k]) / 32767.0f, -1.0f); }
                }
                const VkDeviceSize bytes = VkDeviceSize(positions.size()) * sizeof(float);
                r = createVkBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
                    | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, false, &b->accelPositions.buffer, &b->accelPositions.alloc, nullptr);
                if(r == VK_SUCCESS) {
                    const UploadRegion region{ positions.data(), 0, bytes };
                    r = recordUpload(b.get(), b->accelPositions.buffer, &region, 1);
                }
            }
            if(r == VK_SUCCESS) r = finishCreationUpload();
            if(r != VK_SUCCESS) {
                destroyBuffer(b.release(), ctx->vma);   // 기록하지 못했거나 실행되지 않음(번호 0)
                failVk(r);
                return {};
            }
        }
        else {
            b->shadow.assign(static_cast<size_t>(b->size), 0);   // updateRange 가 사본을 바꿀 때 옮길 내용
            if(o.vertices) std::memcpy(b->shadow.data(), o.vertices, static_cast<size_t>(vertexBytes));
            if(o.indices) std::memcpy(b->shadow.data() + b->indexOffset, o.indices, size_t(b->indexSize) * o.indexCount);
            if(o.vertices) writeCopy(c, 0, o.vertices, vertexBytes);
            if(o.indices) writeCopy(c, b->indexOffset, o.indices, VkDeviceSize(b->indexSize) * o.indexCount);
        }
        Mesh created(adopt(std::move(b)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Mesh::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    bool Mesh::update(const void* vertices, uint32_t vertexCount, const void* indices, uint32_t indexCount) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("vertexCount", vertexCount).uintArg("indexCount", indexCount);)
        waitRecording();   // 진행 중인 병렬 기록은 이 갱신 전의 값을 봄(사본 고르기도 그 기록이 쓴 번호를 본 뒤)
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        if(vertexCount) std::memcpy(b->shadow.data(), vertices, size_t(b->vertexStride) * vertexCount);
        if(indexCount) std::memcpy(b->shadow.data() + b->indexOffset, indices, size_t(b->indexSize) * indexCount);
        BufferCopy& c = b->copies[ci];
        writeCopy(c, 0, vertices, VkDeviceSize(b->vertexStride) * vertexCount);
        writeCopy(c, b->indexOffset, indices, VkDeviceSize(b->indexSize) * indexCount);
        c.vertexCount = vertexCount;
        c.indexCount = indexCount;
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount, const void* indices, uint32_t firstIndex, uint32_t indexCount) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("firstVertex", firstVertex).uintArg("vertexCount", vertexCount).uintArg("firstIndex", firstIndex).uintArg("indexCount", indexCount);)
        waitRecording();   // Mesh::update 와 같음
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        const uint32_t drawVertices = b->copies[b->current].vertexCount, drawIndices = b->copies[b->current].indexCount;
        if((vertexCount && (vertexCount > drawVertices || firstVertex > drawVertices - vertexCount))
            || (indexCount && (indexCount > drawIndices || firstIndex > drawIndices - indexCount))) return false;
        if(!vertexCount && !indexCount) return true;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const VkDeviceSize vertexAt = VkDeviceSize(b->vertexStride) * firstVertex, vertexBytes = VkDeviceSize(b->vertexStride) * vertexCount;
        const VkDeviceSize indexAt = b->indexOffset + VkDeviceSize(b->indexSize) * firstIndex, indexBytes = VkDeviceSize(b->indexSize) * indexCount;
        if(vertexCount) std::memcpy(b->shadow.data() + vertexAt, vertices, static_cast<size_t>(vertexBytes));
        if(indexCount) std::memcpy(b->shadow.data() + indexAt, indices, static_cast<size_t>(indexBytes));
        BufferCopy& c = b->copies[ci];
        if(switched) {   // 다른 사본은 낡았을 수 있어 통째로, 그리기 개수도 지금 사본의 것
            writeCopy(c, 0, b->shadow.data(), b->size);
            c.vertexCount = drawVertices;
            c.indexCount = drawIndices;
        }
        else {
            writeCopy(c, vertexAt, vertices, vertexBytes);
            writeCopy(c, indexAt, indices, indexBytes);
        }
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    MeshByteLayout Mesh::byteLayout() const {
        MeshByteLayout l;
        const BufferObject* b = liveBuffer(get());
        if(!b) return l;
        l.vertexStride = b->vertexStride;
        l.vertexCount = b->vertexCapacity;
        l.indexOffset = b->indexSize ? static_cast<uint32_t>(b->indexOffset) : 0;
        l.indexSize = b->indexSize;
        l.indexCount = b->indexCapacity;
        l.positionOffset = b->positionOffset;
        l.positionFormat = b->positionFormat;
        l.size = static_cast<uint32_t>(alignUp(b->size, 4));
        return l;
    }

    // ---- 유니폼 버퍼 --------------------------------------------------------------------------

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        if(o.size == 0 || o.count == 0 || (!o.dynamic && o.count != 1) || (o.fixed && !o.initialData)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.size > ctx->gfxLimits.maxUniformBufferBinding) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->elementSize = o.size;
        b->elementStride = static_cast<uint32_t>(o.dynamic ? alignUp(o.size, ctx->gfxLimits.minUniformBufferOffsetAlignment) : o.size);
        b->elementCount = o.count;
        b->size = VkDeviceSize(b->elementStride) * o.count;
        b->usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | (o.fixed ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0);

        // initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride.
        Array<UploadRegion> regions;
        if(o.initialData) {
            regions.reserve(o.count);
            for(uint32_t i = 0; i < o.count; ++i) {
                regions.pushBack({ static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, VkDeviceSize(b->elementStride) * i, o.size });
            }
        }

        BufferCopy& c = b->copies[0];
        VkResult r = createVkBuffer(b->size, b->usage, !o.fixed, &c.buffer, &c.alloc, &c.mapped);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        b->copyCount = 1;

        if(!o.fixed || detail::keepsForRestore()) {
            b->shadow.assign(static_cast<size_t>(b->size), 0);
            for(const UploadRegion& g : regions) std::memcpy(b->shadow.data() + g.offset, g.data, static_cast<size_t>(g.size));
        }
        if(o.fixed) {
            r = recordUpload(b.get(), c.buffer, regions.data(), regions.size());
            if(r == VK_SUCCESS) r = finishCreationUpload();
            if(r != VK_SUCCESS) {
                destroyBuffer(b.release(), ctx->vma);
                failVk(r);
                return {};
            }
        }
        else { writeCopy(c, 0, b->shadow.data(), b->size); }
        UniformBuffer created(adopt(std::move(b)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void UniformBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    bool UniformBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        waitRecording();   // 진행 중인 병렬 기록은 이 갱신 전의 값을 봄(사본 고르기도 그 기록이 쓴 번호를 본 뒤)
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * index + offset;
        std::memcpy(b->shadow.data() + at, data, size);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, data, size);
        b->current = ci;
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool UniformBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        waitRecording();   // update 와 같음(검사·기다림·사본 고르기는 묶음에 한 번)
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * first;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) std::memcpy(b->shadow.data() + at + size_t(b->elementStride) * i, src + size_t(srcStride) * i, b->elementSize);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, b->shadow.data() + at, VkDeviceSize(b->elementStride) * (count - 1) + b->elementSize);   // 칸 사이 틈은 그림자 그대로
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool UniformBuffer::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    // ---- 저장 버퍼 ----------------------------------------------------------------------------
    // UBO 와 같은 꼴(고정이면 GPU 전용 메모리 + 업로드, 갱신 가능이면 링 사본)이고, 칸 간격은 저장 버퍼 오프셋 정렬입니다.
    // 정점·인덱스 입력과 복사 원본 용도도 미리 켜 둡니다(나중에 GPU 가 만든 메시·읽어 오기를 더할 때 버퍼를 바꾸지 않도록).

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        if(o.size == 0 || o.size % 4 || o.count == 0 || (!o.dynamic && o.count != 1)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!ctx->features.compute) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }
        if(o.writable && !o.fixed) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::WRITABLE_UPDATE);
            return {};
        }
        if(o.size > ctx->gfxLimits.maxStorageBufferBinding) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->writable = o.writable;
        b->indirect = o.indirect;
        b->elementSize = o.size;
        b->elementStride = static_cast<uint32_t>(o.dynamic ? alignUp(o.size, ctx->gfxLimits.minStorageBufferOffsetAlignment) : o.size);
        b->elementCount = o.count;
        b->size = VkDeviceSize(b->elementStride) * o.count;
        if(b->size > ctx->gfxLimits.maxStorageBufferTotal) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
            return {};
        }
        b->usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
            | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | (o.fixed ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0)
            | (o.indirect ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0);

        // 처음 내용: initialData 는 칸 사이 틈 없이 size × count 바이트. 없으면 0(고정이면 0 을 올림).
        b->zeroed = !o.initialData && o.fixed;
        Array<uint8_t> zeros;
        if(!o.initialData && o.fixed) zeros.assign(size_t(o.size) * o.count, 0);
        const uint8_t* init = o.initialData ? static_cast<const uint8_t*>(o.initialData) : zeros.empty() ? nullptr : zeros.data();
        Array<UploadRegion> regions;
        if(init) {
            regions.reserve(o.count);
            for(uint32_t i = 0; i < o.count; ++i) {
                regions.pushBack({ init + size_t(o.size) * i, VkDeviceSize(b->elementStride) * i, o.size });
            }
        }

        BufferCopy& c = b->copies[0];
        VkResult r = createVkBuffer(b->size, b->usage, !o.fixed, &c.buffer, &c.alloc, &c.mapped);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        b->copyCount = 1;

        if(o.fixed) {
            r = recordUpload(b.get(), c.buffer, regions.data(), regions.size());
            if(r == VK_SUCCESS) r = finishCreationUpload();
            if(r != VK_SUCCESS) {
                destroyBuffer(b.release(), ctx->vma);
                failVk(r);
                return {};
            }
        }
        else {
            b->shadow.assign(static_cast<size_t>(b->size), 0);
            for(const UploadRegion& g : regions) std::memcpy(b->shadow.data() + g.offset, g.data, static_cast<size_t>(g.size));
            writeCopy(c, 0, b->shadow.data(), b->size);
        }
        StorageBuffer created(adopt(std::move(b)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void StorageBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    StorageBuffer Graphics::meshStorage(const Mesh& mesh) {
        YR_GFX_TICK_ONLY({});
        auto b = mesh ? static_cast<BufferObject*>(mesh.get()) : nullptr;
        if(!b || !isCurrent(b) || !b->writable) {   // 메시의 writable 은 gpuWritable 일 때만 섬
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        ++b->refs;   // 같은 객체를 두 핸들이 함께 듦(놓기는 마지막 핸들이 disposeObject)
        detail::setGfxResult(GfxResult::OK);
        return StorageBuffer(b);
    }

    bool StorageBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        waitRecording();   // 진행 중인 병렬 기록은 이 갱신 전의 값을 봄(사본 고르기도 그 기록이 쓴 번호를 본 뒤)
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * index + offset;
        std::memcpy(b->shadow.data() + at, data, size);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, data, size);
        b->current = ci;
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool StorageBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        waitRecording();   // UniformBuffer::updateRange 와 같음
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * first;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) std::memcpy(b->shadow.data() + at + size_t(b->elementStride) * i, src + size_t(srcStride) * i, b->elementSize);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, b->shadow.data() + at, VkDeviceSize(b->elementStride) * (count - 1) + b->elementSize);
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool StorageBuffer::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    // =====================================================================
    // 텍스처·샘플러 (spec-04b G2d)
    // =====================================================================

    namespace {
        /// 엔진 포맷 → Vulkan 포맷. 열거형 밖이면 VK_FORMAT_UNDEFINED.
        VkFormat toVkFormat(TextureFormat format) {
            switch(format) {
                case TextureFormat::NONE: return VK_FORMAT_UNDEFINED;
                case TextureFormat::RGBA8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
                case TextureFormat::RGBA8_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
                case TextureFormat::BGRA8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
                case TextureFormat::BGRA8_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
                case TextureFormat::R8_UNORM: return VK_FORMAT_R8_UNORM;
                case TextureFormat::RG8_UNORM: return VK_FORMAT_R8G8_UNORM;
                case TextureFormat::RGBA16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
                case TextureFormat::RG16_FLOAT: return VK_FORMAT_R16G16_SFLOAT;
                case TextureFormat::R32_UINT: return VK_FORMAT_R32_UINT;
                case TextureFormat::R32_SINT: return VK_FORMAT_R32_SINT;
                case TextureFormat::RG32_UINT: return VK_FORMAT_R32G32_UINT;
                case TextureFormat::RGBA32_UINT: return VK_FORMAT_R32G32B32A32_UINT;
                case TextureFormat::R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
                case TextureFormat::D24_UNORM_S8_UINT: return VK_FORMAT_D24_UNORM_S8_UINT;
                case TextureFormat::D32_FLOAT: return VK_FORMAT_D32_SFLOAT;
                case TextureFormat::BC4_UNORM: return VK_FORMAT_BC4_UNORM_BLOCK;
                case TextureFormat::BC7_UNORM: return VK_FORMAT_BC7_UNORM_BLOCK;
                case TextureFormat::BC7_SRGB: return VK_FORMAT_BC7_SRGB_BLOCK;
                case TextureFormat::EAC_R11_UNORM: return VK_FORMAT_EAC_R11_UNORM_BLOCK;
                case TextureFormat::ETC2_RGBA8_UNORM: return VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
                case TextureFormat::ETC2_RGBA8_SRGB: return VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
                case TextureFormat::ASTC_4X4_UNORM: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
                case TextureFormat::ASTC_4X4_SRGB: return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
            }
            YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
            return VK_FORMAT_UNDEFINED;
        }

        /// 이미지 레이아웃 전이 배리어(규칙 6). 큐 계열 이전이면 srcFamily·dstFamily 를 주고, 아니면 둘 다 IGNORED.
        VkImageMemoryBarrier layoutTransitionBarrier(VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
            VkAccessFlags srcAccess, VkAccessFlags dstAccess, uint32_t mipLevels, uint32_t layers,
            uint32_t srcFamily = VK_QUEUE_FAMILY_IGNORED, uint32_t dstFamily = VK_QUEUE_FAMILY_IGNORED) {
            VkImageMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.srcAccessMask = srcAccess;
            b.dstAccessMask = dstAccess;
            b.oldLayout = oldLayout;
            b.newLayout = newLayout;
            b.srcQueueFamilyIndex = srcFamily;
            b.dstQueueFamilyIndex = dstFamily;
            b.image = image;
            b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, layers };
            return b;
        }

        struct SamplerObject : VulkanObject {
            VkSampler sampler{};
            SamplerCreationOptions options;   // 같은 옵션이면 이 객체를 다시 씀
        };

        void destroySampler(VulkanObject* o, VmaAllocator vma) {
            auto s = static_cast<SamplerObject*>(o);
            if(vma) vkDestroySampler(ctx->device, s->sampler, nullptr);
            delete s;
        }

        void releaseSamplerGpu(VulkanObject* o, VmaAllocator) {
            auto s = static_cast<SamplerObject*>(o);
            vkDestroySampler(ctx->device, s->sampler, nullptr);
            s->sampler = VK_NULL_HANDLE;
        }

        /// 텍스처. TQ 로 올렸으면 이미지의 TRANSFER_DST → SHADER_READ_ONLY 전이를 해제 배리어에 싣고, 이어지는 그래픽스 큐의
        /// 획득 제출이 같은 전이의 획득 배리어를 칩니다(submitUploads).
        /// 저장 텍스처는 올린 뒤 늘 GENERAL 이라(컴퓨트가 쓰고 다른 노드가 샘플링해도 전이가 없음), 노드 사이는 메모리 배리어뿐입니다.
        struct TextureObject : VulkanObject {
            VkImage image{};
            VmaAllocation alloc{};
            VkImageView view{};
            VkFormat format = VK_FORMAT_UNDEFINED;
            TextureFormat engineFormat = TextureFormat::NONE;   // 저장 텍스처 자리의 포맷 한정자와 대조
            uint32_t width = 0, height = 0, mipLevels = 1, layers = 1;
            uint32_t depth = 1;       // TEXTURE_3D 의 z 칸 수(그 밖 1)
            bool storage = false;
            bool target = false;      // 패스 타깃(레이아웃은 아래 layout 이 따라감 — 타깃 공유로 패스 여럿이 같은 이미지를 쓸 수 있음)
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;   // 패스 타깃: 기록 순서대로 따라가는 지금 레이아웃
            // 패스 타깃을 잃은 뒤 제자리에 다시 만들 재료(spec-62): 이미지의 용도 그대로(지연 할당·캡처 용도 포함)와 표본 수. 0 이면 되살리지 않음
            VkImageUsageFlags imageUsage = 0;
            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
            /// 되살린 렌더 타깃: 아직 아무것도 그리지 않은 하위 자원(층 × 밉 수 + 밉)이 1. 처음 쓰는 패스가 LOAD 면 지움 값으로 시작합니다.
            /// 되살린 적이 없으면 비어 있음.
            Array<uint8_t> noContent;
            VkImageUsageFlags usage = 0;   // 패스 타깃: 만든 용도(공유하는 패스의 sampledAfter·copySource 검사)
            bool copyable = false;    // 패스 타깃: 복사 원본 용도가 있음 — copySource 이거나 캡처 준비(usage 에는 옵션이 청한 것만 적음, spec-65 FC2)
            bool keptSamples = false; // MSAA 본체를 keepSamples 로 만듦(지연 할당 아님 — LOAD·공유 가능)
            bool shared = false;      // 다른 패스가 shareFrom 으로 빌렸음(이 이미지를 쓰는 노드는 직렬로 기록 — 레이아웃 추적이 기록 순서를 따름)
            VkImageLayout shaderLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;   // 세트에 쓸 레이아웃(저장 텍스처는 GENERAL)
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠
            bool arrayType = false;   // TEXTURE_2D_ARRAY 로 만듦(저장 자리의 image2DArray 대조, spec-04r G10)
            bool volume = false;      // TEXTURE_3D 로 만듦(자원 표는 2D 만 받음, spec-34 IBc)
            bool renderTarget = false;   // TextureCreationOptions::renderTarget(spec-38 GB①) — 패스가 (layer, mip) 하나를 첨부로 씀
            bool generateMips = false;   // TextureCreationOptions::generateMips(spec-38 GB②) — TransferPass::generateMips 를 받음
            bool updatable = false;      // TextureCreationOptions::updatable(spec-38 GB③) — Texture::updateRegion 을 받음
            bool stencilSampledAfter = false;   // TextureCreationOptions::stencilSampledAfter(spec-38 GB④) — Texture::stencil() 을 받음
            /// 스텐실 보기(spec-38 GB④): 이미지를 갖지 않고(image 는 owner 의 것을 비추기만) owner 의 이미지에 스텐실 면 뷰(view) 하나만 둡니다. owner 의 참조를 쥐어 원래
            /// 텍스처가 함께 삽니다. 세트에는 정수(UINT) 텍스처로 들어갑니다. 레이아웃은 owner 와 같습니다(shaderLayout).
            bool stencilOnly = false;
            Texture owner;
            /// 이 텍스처의 스텐실 보기(Texture::stencil 이 처음에 만들고 다시 돌려줌). 참조를 쥐지 않습니다(보기가 이것을 쥐므로 고리) —
            /// 보기의 마지막 참조가 놓일 때 Texture::disposeValue 가 비웁니다.
            TextureObject* stencilView = nullptr;
            Array<VkImageView> mipViews;   // 저장 텍스처의 밉마다 뷰(밉 하나·층 통째, 밉이 2 이상일 때만 — 1 이면 view)
            /// 밉 생성 그리기 길(spec-38 GB② — 선형 blit 이 안 되는 포맷이나 YR_VK_MIPGEN_DRAW, generateMips 이고 밉 2 이상): (층, 밉)마다 층 1 개짜리
            /// 2D 배열 뷰(윗 밉으로 읽히고 그 밉의 첨부도 됨), 밉 ≥ 1 마다 프레임버퍼와 윗 밉을 읽는 세트(번호 = 층 × 밉 수 + 밉, 밉 0 칸은 비어 있음).
            /// 비어 있으면 blit 길입니다. 렌더 패스·파이프라인은 ResolveKit 의 MIPGEN(디바이스 수명).
            Array<VkImageView> mipGenViews;
            Array<VkFramebuffer> mipGenFramebuffers;
            Array<VkDescriptorSet> mipGenSets;
            VkDescriptorPool mipGenPool{};
            VkRenderPass mipGenPass{};
            VkPipeline mipGenPipeline{};
        };

        /// 밉 생성 그리기 길의 뷰·프레임버퍼·세트 풀을 놓습니다(세트는 풀과 함께).
        void destroyMipGenObjects(TextureObject* t) {
            for(VkFramebuffer f : t->mipGenFramebuffers) vkDestroyFramebuffer(ctx->device, f, nullptr);
            for(VkImageView v : t->mipGenViews) vkDestroyImageView(ctx->device, v, nullptr);
            vkDestroyDescriptorPool(ctx->device, t->mipGenPool, nullptr);
            t->mipGenFramebuffers.clear();
            t->mipGenViews.clear();
            t->mipGenSets.clear();
            t->mipGenPool = VK_NULL_HANDLE;
        }

        void destroyTexture(VulkanObject* o, VmaAllocator vma) {
            auto t = static_cast<TextureObject*>(o);
            if(vma) {
                destroyMipGenObjects(t);
                for(VkImageView v : t->mipViews) vkDestroyImageView(ctx->device, v, nullptr);
                vkDestroyImageView(ctx->device, t->view, nullptr);
                vmaDestroyImage(vma, t->image, t->alloc);
            }
            delete t;   // defaultSampler 의 참조(스텐실 보기는 owner 의 참조)도 여기서 놓임
        }

        void releaseTextureGpu(VulkanObject* o, VmaAllocator vma) {
            auto t = static_cast<TextureObject*>(o);
            destroyMipGenObjects(t);
            for(VkImageView v : t->mipViews) vkDestroyImageView(ctx->device, v, nullptr);
            t->mipViews.clear();
            vkDestroyImageView(ctx->device, t->view, nullptr);
            vmaDestroyImage(vma, t->image, t->alloc);
            t->view = VK_NULL_HANDLE;
            t->image = VK_NULL_HANDLE;
            t->alloc = VK_NULL_HANDLE;
        }

        void destroyStencilView(VulkanObject* o, VmaAllocator vma) {
            auto t = static_cast<TextureObject*>(o);
            if(vma) vkDestroyImageView(ctx->device, t->view, nullptr);
            delete t;   // owner·defaultSampler 의 참조도 여기서 놓임
        }

        void releaseStencilViewGpu(VulkanObject* o, VmaAllocator) {
            auto t = static_cast<TextureObject*>(o);
            vkDestroyImageView(ctx->device, t->view, nullptr);
            t->view = VK_NULL_HANDLE;
        }

        /// 밉 생성(spec-38 GB②)을 그리기 길로 하는가: 시험용 YR_VK_MIPGEN_DRAW 이거나 포맷이 선형 blit(BLIT_SRC·DST + 선형 필터)을 못 함.
        bool mipGenByDraw(VkFormat format) {
            if(ctx->mipGenDraw) return true;
            const VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            VkFormatProperties fp;
            vkGetPhysicalDeviceFormatProperties(ctx->gpu, format, &fp);
            return (fp.optimalTilingFeatures & blit) != blit;
        }

        /// 밉 생성 그리기 길의 객체(TextureObject::mipGenViews 등)를 만듭니다. 이미지는 COLOR_ATTACHMENT 용도로 만들었어야 합니다.
        VkResult createMipGenObjects(TextureObject* t) {
            VkResult r = VK_SUCCESS;
            const ResolveKit::Entry* e = ctx->resolve.get(ctx->device, t->format, ResolveKit::MIPGEN, &r);
            if(!e) return r;
            t->mipGenPass = e->pass;
            t->mipGenPipeline = e->pipeline;
            const uint32_t mips = t->mipLevels, count = t->layers * mips, sets = t->layers * (mips - 1);
            t->mipGenViews.resize(count);
            t->mipGenFramebuffers.resize(count);
            t->mipGenSets.resize(count);
            for(uint32_t i = 0; i < count; ++i) {
                t->mipGenViews[i] = VK_NULL_HANDLE;
                t->mipGenFramebuffers[i] = VK_NULL_HANDLE;
                t->mipGenSets[i] = VK_NULL_HANDLE;
            }
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = t->image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;   // mipgen.frag 의 texture2DArray(층 1) — 2D·큐브·배열 모두 같은 뷰 꼴
            vi.format = t->format;
            for(uint32_t l = 0; l < t->layers && r == VK_SUCCESS; ++l) {
                for(uint32_t m = 0; m < mips && r == VK_SUCCESS; ++m) {
                    vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, l, 1 };
                    r = vkCreateImageView(ctx->device, &vi, nullptr, &t->mipGenViews[l * mips + m]);
                    if(r != VK_SUCCESS || m == 0) continue;
                    VkFramebufferCreateInfo fi{};
                    fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                    fi.renderPass = e->pass;
                    fi.attachmentCount = 1;
                    fi.pAttachments = &t->mipGenViews[l * mips + m];
                    fi.width = yr::max(1u, t->width >> m);
                    fi.height = yr::max(1u, t->height >> m);
                    fi.layers = 1;
                    r = vkCreateFramebuffer(ctx->device, &fi, nullptr, &t->mipGenFramebuffers[l * mips + m]);
                }
            }
            if(r != VK_SUCCESS) return r;
            const VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets };
            VkDescriptorPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pi.maxSets = sets;
            pi.poolSizeCount = 1;
            pi.pPoolSizes = &ps;
            r = vkCreateDescriptorPool(ctx->device, &pi, nullptr, &t->mipGenPool);
            for(uint32_t l = 0; l < t->layers && r == VK_SUCCESS; ++l) {
                for(uint32_t m = 1; m < mips && r == VK_SUCCESS; ++m) {
                    VkDescriptorSetAllocateInfo ai{};
                    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                    ai.descriptorPool = t->mipGenPool;
                    ai.descriptorSetCount = 1;
                    ai.pSetLayouts = &ctx->resolve.setLayout;
                    VkDescriptorSet& set = t->mipGenSets[l * mips + m];
                    r = vkAllocateDescriptorSets(ctx->device, &ai, &set);
                    if(r != VK_SUCCESS) break;
                    const VkDescriptorImageInfo ii{ VK_NULL_HANDLE, t->mipGenViews[l * mips + m - 1], t->shaderLayout };
                    VkWriteDescriptorSet w{};
                    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    w.dstSet = set;
                    w.descriptorCount = 1;
                    w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                    w.pImageInfo = &ii;
                    vkUpdateDescriptorSets(ctx->device, 1, &w, 0, nullptr);
                }
            }
            return r;
        }

        /// t 의 층 [firstLayer, +layerCount) 밉 사슬(그리기 길이면 그 객체를 붙임).
        MipChain mipChainOf(const TextureObject* t, uint32_t firstLayer, uint32_t layerCount) {
            MipChain c{ t->image, t->width, t->height, t->mipLevels, firstLayer, layerCount, t->shaderLayout };
            if(!t->mipGenFramebuffers.empty()) {
                c.framebuffers = t->mipGenFramebuffers.data();
                c.sets = t->mipGenSets.data();
                c.pass = t->mipGenPass;
                c.pipeline = t->mipGenPipeline;
                c.pipelineLayout = ctx->resolve.layout;
            }
            return c;
        }

        /// owner(D24S8, 표본 1 — 패스의 깊이 타깃이나 stencilSampledAfter 텍스처)의 스텐실 보기(spec-38 GB④). 모든 층·밉의 STENCIL 면 뷰
        /// 하나이고, 뷰 종류는 owner 가 2D 면 2D, 2D 배열·큐브면 2D 배열(큐브는 면 6 층 — 정수 텍스처는 HLSL·WGSL 에서 큐브로 읽을
        /// 길이 없어 모든 백엔드가 같은 꼴). 기본 샘플러는 가장 가까운 점(정수). 참조 하나를 든 객체를 돌려주고
        /// (부르는 쪽이 Texture 로 감쌈), 실패하면 nullptr(결과는 남김).
        TextureObject* createStencilView(const Texture& owner) {
            auto ot = static_cast<const TextureObject*>(owner.get());
            auto t = makeUnique<TextureObject>();
            t->image = ot->image;   // 저수준 접근(GfxLowLevel::getImage)용 — 놓지 않음(destroyStencilView 는 뷰만)
            t->target = ot->target;
            t->format = ot->format;
            t->engineFormat = ot->engineFormat;
            t->width = ot->width;
            t->height = ot->height;
            t->mipLevels = ot->mipLevels;
            t->layers = ot->layers;
            t->arrayType = ot->arrayType || ot->layers > 1;   // 큐브도 2D 배열
            t->shaderLayout = ot->shaderLayout;
            t->uploadSerial = ot->uploadSerial;
            t->stencilOnly = true;
            t->owner = owner;
            t->destroy = destroyStencilView;
            SamplerCreationOptions so{};
            so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
            t->defaultSampler = Graphics::createSampler(so);
            if(!t->defaultSampler) return nullptr;   // 결과는 createSampler 가 남김
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = ot->image;
            vi.viewType = t->arrayType ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
            vi.format = ot->format;
            vi.subresourceRange = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, ot->mipLevels, 0, ot->layers };
            const VkResult r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
            if(r != VK_SUCCESS) {
                destroyStencilView(t.release(), ctx->vma);
                failVk(r);
                return nullptr;
            }
            t->releaseGpu = releaseStencilViewGpu;
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            detail::setGfxResult(GfxResult::OK);
            return t.release();
        }
    }

    // ---- 샘플러 --------------------------------------------------------------------------------

    Sampler Graphics::createSampler(const SamplerCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        if(o.maxAnisotropy == 0 || !(o.minLod <= o.maxLod)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 같은 옵션이면 있는 것을 돌려줍니다(샘플러 한도 대비). 만드는 쪽이 카운터를 올려서 넘깁니다.
        for(VulkanObject* v : ctx->samplers) {
            auto s = static_cast<SamplerObject*>(v);
            if(s->options == o) {
                ++s->refs;
                detail::setGfxResult(GfxResult::OK);
                Sampler created(s);
                YR_CAPTURE(cap.resourceArg("resource", created).sent();)
                return created;
            }
        }

        // 열거형 → Vulkan 값 표. 칸 수는 열거형의 마지막 값으로 맞춥니다.
        constexpr VkFilter FILTERS[] = { VK_FILTER_NEAREST, VK_FILTER_LINEAR };
        constexpr VkSamplerMipmapMode MIPMAP_MODES[] = { VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_MIPMAP_MODE_LINEAR };
        constexpr VkSamplerAddressMode ADDRESS_MODES[] = {
            VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
        constexpr VkCompareOp COMPARE_OPS[] = {
            VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL,
            VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
        static_assert(std::size(FILTERS) == static_cast<size_t>(Filter::LINEAR) + 1, "Filter");
        static_assert(std::size(MIPMAP_MODES) == static_cast<size_t>(Filter::LINEAR) + 1, "Filter");
        static_assert(std::size(ADDRESS_MODES) == static_cast<size_t>(AddressMode::CLAMP_TO_EDGE) + 1, "AddressMode");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        if(static_cast<size_t>(o.magFilter) >= std::size(FILTERS) || static_cast<size_t>(o.minFilter) >= std::size(FILTERS)
            || static_cast<size_t>(o.mipFilter) >= std::size(MIPMAP_MODES)
            || static_cast<size_t>(o.addressU) >= std::size(ADDRESS_MODES) || static_cast<size_t>(o.addressV) >= std::size(ADDRESS_MODES)
            || static_cast<size_t>(o.addressW) >= std::size(ADDRESS_MODES)
            || (o.compare && static_cast<size_t>(o.compareOp) >= std::size(COMPARE_OPS))) {
            YR_DEBUG_ALERT("enum value out of range in SamplerCreationOptions");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = FILTERS[static_cast<size_t>(o.magFilter)];
        info.minFilter = FILTERS[static_cast<size_t>(o.minFilter)];
        info.mipmapMode = MIPMAP_MODES[static_cast<size_t>(o.mipFilter)];
        info.addressModeU = ADDRESS_MODES[static_cast<size_t>(o.addressU)];
        info.addressModeV = ADDRESS_MODES[static_cast<size_t>(o.addressV)];
        info.addressModeW = ADDRESS_MODES[static_cast<size_t>(o.addressW)];
        // 이방성은 장치 기능이 있을 때만, 상한으로 줄여서. 없으면 끈 채로 만듭니다.
        if(o.maxAnisotropy > 1 && ctx->features.anisotropy) {
            info.anisotropyEnable = VK_TRUE;
            info.maxAnisotropy = yr::min(static_cast<float>(o.maxAnisotropy), static_cast<float>(ctx->gfxLimits.maxAnisotropy));
        }
        info.compareEnable = o.compare ? VK_TRUE : VK_FALSE;
        info.compareOp = o.compare ? COMPARE_OPS[static_cast<size_t>(o.compareOp)] : VK_COMPARE_OP_ALWAYS;
        info.minLod = o.minLod;
        info.maxLod = o.maxLod;
        info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;   // 경계 색 자르기는 두지 않으므로 쓰이지 않음

        auto s = makeUnique<SamplerObject>();
        s->options = o;
        const VkResult r = vkCreateSampler(ctx->device, &info, nullptr, &s->sampler);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        s->destroy = destroySampler;
        s->releaseGpu = releaseSamplerGpu;
        s->generation = ctx->generation;
        ctx->live.link(s.get());
        ctx->samplers.pushBack(s.get());
        detail::setGfxResult(GfxResult::OK);
        Sampler created(s.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Sampler::disposeValue() {
        YR_GFX_TICK_ONLY();
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        auto s = static_cast<VulkanObject*>(get());
        if(isCurrent(s)) {   // 합치기 표에서 빼야 같은 옵션으로 다시 만들 때 놓이는 중인 것을 돌려주지 않음
            auto& v = ctx->samplers;
            v.erase(yr::find(v.begin(), v.end(), s));
        }
        disposeObject(s);
    }

    // ---- 텍스처 --------------------------------------------------------------------------------

    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        const VkFormat format = toVkFormat(o.format);
        const uint32_t blockBytes = formatBytes(o.format);   // 비압축은 텍셀 하나
        const uint32_t blockW = formatBlockWidth(o.format), blockH = formatBlockHeight(o.format);
        const bool cube = o.type == TextureType::CUBE;
        const bool array = o.type == TextureType::TEXTURE_2D_ARRAY;
        const bool volume = o.type == TextureType::TEXTURE_3D;
        if(o.type != TextureType::TEXTURE_2D && !cube && !array && !volume) {
            YR_DEBUG_ALERT("unknown TextureType", static_cast<uint32_t>(o.type));
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        uint32_t maxMips = 1;
        for(uint32_t d = yr::max({ o.width, o.height, volume ? o.depth : 1u }); d > 1; d >>= 1) ++maxMips;
        if(format == VK_FORMAT_UNDEFINED || o.width == 0 || o.height == 0 || (!o.data && !o.storage && !o.renderTarget && !o.updatable)
            || o.mipLevels == 0 || o.mipLevels > maxMips || (cube && o.width != o.height)
            || (array ? o.arrayLayers == 0 : o.arrayLayers != 1) || (volume ? o.depth == 0 : o.depth != 1)
            || o.width % blockW != 0 || o.height % blockH != 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 깊이 텍스처는 패스 타깃(renderTarget, spec-38 GB①)으로만 생깁니다. 데이터에서 올리는 길은 두지 않습니다.
        const bool depthFormat = isDepthFormat(o.format);
        const uint32_t maxDim = cube ? ctx->gfxLimits.maxTextureCube : volume ? ctx->gfxLimits.maxTexture3D : ctx->gfxLimits.maxTexture2D;
        if(depthFormat && (!o.renderTarget || o.updatable)) {   // 부분 갱신(spec-38 GB③)도 데이터에서 올리는 길이라 색 포맷만
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEPTH_TEXTURE);
            return {};
        }
        if(o.renderTarget && (o.storage || (depthFormat && o.data))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
            return {};
        }
        if(o.renderTarget && volume) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_TARGET);
            return {};
        }
        // 스텐실 읽기(spec-38 GB④): renderTarget 인 D24S8 만. Vulkan 은 기능이 늘 있음(STENCIL 면 뷰)
        if(o.stencilSampledAfter && (!o.renderTarget || o.format != TextureFormat::D24_UNORM_S8_UINT)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 밉 생성(spec-38 GB②): 2D·큐브·2D 배열, 선형 blit 이 되는 포맷만(못 하는 포맷의 그리기 길은 아직 없음 — 남은 것)
        if(o.generateMips && (volume || !supportsFormat(o.format, FormatUsage::GENERATE_MIPS))) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MIP_GENERATION);
            return {};
        }
        // 밉 생성 그리기 길(선형 blit 을 못 하는 포맷이나 YR_VK_MIPGEN_DRAW)이면 밉마다 색 첨부가 됨
        const bool mipDraw = o.generateMips && o.mipLevels > 1 && mipGenByDraw(format);
        if(o.renderTarget && !supportsFormat(o.format, depthFormat ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, depthFormat ? GfxReason::FORMAT_DEPTH_TARGET : GfxReason::FORMAT_COLOR_TARGET);
            return {};
        }
        if(volume && isCompressedFormat(o.format)) {   // 3D 압축은 장치마다 달라 받지 않음(yr_gfx_resource.h TEXTURE_3D)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(o.width > maxDim || o.height > maxDim || (volume && o.depth > maxDim) || (array && o.arrayLayers > ctx->gfxLimits.maxTextureArrayLayers)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_SIZE);
            return {};
        }
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(ctx->gpu, format, &fp);
        if(!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(o.storage && (cube || (volume && !ctx->features.compute))) {   // 2D 배열·밉은 spec-04r G10
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_TEXTURE_TYPE);
            return {};
        }
        if(o.storage && !supportsFormat(o.format, FormatUsage::STORAGE)) {   // 컴퓨트가 없어도 여기서 걸림
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_STORAGE);
            return {};
        }

        auto t = makeUnique<TextureObject>();
        t->format = format;
        t->engineFormat = o.format;
        t->width = o.width;
        t->height = o.height;
        t->depth = volume ? o.depth : 1;
        t->mipLevels = o.mipLevels;
        t->layers = cube ? 6 : array ? o.arrayLayers : 1;
        t->storage = o.storage;
        t->arrayType = array;
        t->volume = volume;
        t->renderTarget = o.renderTarget;
        t->generateMips = o.generateMips;
        t->updatable = o.updatable;
        t->stencilSampledAfter = o.stencilSampledAfter;
        t->shaderLayout = o.storage ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        // 정수 포맷(spec-04r G10c)은 거를 수 없어 기본 샘플러가 가장 가까운 점이고, 거르는 기본 샘플러를 주면 MISMATCH 입니다
        // (GL 계열은 거르는 샘플러가 붙으면 정수 텍스처가 불완전해 texelFetch 가 0 을 읽음).
        SamplerCreationOptions intSampler{};
        if(formatBaseType(o.format) != ShaderBaseType::FLOAT) {
            intSampler.magFilter = intSampler.minFilter = intSampler.mipFilter = Filter::NEAREST;
            if(o.defaultSampler) {
                const SamplerCreationOptions& so = static_cast<const SamplerObject*>(o.defaultSampler.get())->options;
                if(so.magFilter != Filter::NEAREST || so.minFilter != Filter::NEAREST || so.mipFilter != Filter::NEAREST || so.maxAnisotropy > 1 || so.compare) {
                    LOGWITH("Texture: an integer format texture got a filtering default sampler");
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SAMPLE_TYPE);
                    return {};
                }
            }
        }
        t->defaultSampler = o.defaultSampler ? o.defaultSampler : Graphics::createSampler(intSampler);
        if(!t->defaultSampler) return {};   // 결과는 createSampler 가 남김
        t->destroy = destroyTexture;

        // 이미지(GPU 전용 메모리)와 뷰. 실패하면 만든 것까지 destroyTexture 가 놓습니다(빈 핸들은 무시됨).
        VkImageCreateInfo ii{};
        ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ii.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        ii.imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        ii.format = format;
        ii.extent = { o.width, o.height, t->depth };
        ii.mipLevels = o.mipLevels;
        ii.arrayLayers = t->layers;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
            | (o.storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0)
            | (o.renderTarget ? (depthFormat ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) : 0)
            | (mipDraw ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0);
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;   // TQ 로 올리면 소유권 이전(해제·획득 배리어 쌍)
        ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkResult r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
        if(r == VK_SUCCESS) {
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = t->image;
            vi.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
            vi.format = format;
            // 깊이 포맷(renderTarget)은 깊이 면만(셰이더가 읽는 꼴). 첨부용 두 면 뷰는 그 패스가 (layer, mip) 마다 만듦
            vi.subresourceRange = { depthFormat ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT),
                0, o.mipLevels, 0, t->layers };
            r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
            // 저장 자리는 밉 하나의 뷰여야 함(VkDescriptorImageInfo 의 STORAGE_IMAGE): 밉마다 하나, 층은 통째(spec-04r G10)
            for(uint32_t m = 0; r == VK_SUCCESS && o.storage && o.mipLevels > 1 && m < o.mipLevels; ++m) {
                vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, t->layers };
                VkImageView mv = VK_NULL_HANDLE;
                r = vkCreateImageView(ctx->device, &vi, nullptr, &mv);
                if(r == VK_SUCCESS) t->mipViews.pushBack(mv);
            }
            if(r == VK_SUCCESS && mipDraw) r = createMipGenObjects(t.get());
        }
        if(r != VK_SUCCESS) {
            destroyTexture(t.release(), ctx->vma);
            failVk(r);
            return {};
        }

        // 데이터 없는 패스 타깃 텍스처(spec-38 GB①): 올릴 것 없이 모든 밉·층을 셰이더 읽기 레이아웃으로(내용은 정해지지 않음). 패스가
        // (layer, mip) 하나를 첨부로 넘겼다가 끝에 되돌리므로 패스 밖에서는 늘 이 레이아웃입니다. 업로드 명령 버퍼로 그래픽스 큐에서
        // 넘깁니다(TQ 가 있으면 그 짝 획득 제출에 — createRenderPass 의 sampledAfter 타깃과 같은 꼴).
        if(o.renderTarget && !o.data) {
            VkImageMemoryBarrier init = layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                0, VK_ACCESS_SHADER_READ_BIT, o.mipLevels, t->layers);
            if(depthFormat) {
                init.subresourceRange.aspectMask = hasStencil(o.format) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
            }
            r = openUploadCmd();
            if(r == VK_SUCCESS) {
                UploadRecorder& u = ctx->upload;
                if(ctx->hasTransferQueue) u.acquireImages.pushBack(init);
                else vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &init);
                t->uploadSerial = UNSUBMITTED;
                u.stamps.pushBack(t.get());
                r = finishCreationUpload();
            }
            if(r != VK_SUCCESS) {
                destroyTexture(t.release(), ctx->vma);
                failVk(r);
                return {};
            }
            if(detail::keepsForRestore()) t->recipe = makeUnique<detail::BlankTextureRecipe>(o);
            t->releaseGpu = releaseTextureGpu;
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            detail::setGfxResult(GfxResult::OK);
            Texture created(t.release());
            YR_CAPTURE(cap.resourceArg("resource", created).sent();)
            return created;
        }

        // 스테이징 배치: 원본은 면마다 밉 0, 1, … 를 틈 없이 이어 붙였고, 스테이징은 칸마다 시작을 4 와 블록 크기의
        // 배수로 맞춥니다(전송 전용 큐의 bufferOffset 은 4 의 배수, 압축 포맷은 블록 바이트의 배수 — vkCmdCopyBufferToImage 의 VUID).
        // 압축 포맷의 imageExtent 는 텍셀 크기 그대로입니다(블록 배수가 아니어도 밉의 끝까지면 됨). 데이터는 블록 행 단위로 붙어 있습니다.
        // 밉 생성(generateMips)이면 원본·복사 모두 층마다 밉 0 만이고, 나머지 밉은 올린 뒤 그래픽스 큐가 blit 으로 채웁니다(u.mipChains).
        const VkDeviceSize regionAlign = yr::max<VkDeviceSize>(4, blockBytes);
        const uint32_t dataMips = o.generateMips ? 1 : o.mipLevels;
        Array<VkBufferImageCopy> regions;
        Array<size_t> regionBytes;
        regions.reserve(size_t(t->layers) * dataMips);
        regionBytes.reserve(size_t(t->layers) * dataMips);
        VkDeviceSize stagingSize = 0;
        for(uint32_t layer = 0; layer < t->layers; ++layer) {
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip), d = yr::max(1u, t->depth >> mip);
                VkBufferImageCopy c{};
                c.bufferOffset = alignUp(stagingSize, regionAlign);
                c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1 };
                c.imageExtent = { w, h, d };
                regions.pushBack(c);
                const size_t bytes = size_t((w + blockW - 1) / blockW) * ((h + blockH - 1) / blockH) * blockBytes * d;
                regionBytes.pushBack(bytes);
                stagingSize = c.bufferOffset + bytes;
            }
        }
        auto staging = makeUnique<StagingObject>();
        uint8_t* mapped = nullptr;
        r = createVkBuffer(stagingSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, &staging->buffer, &staging->alloc, &mapped);
        if(r == VK_SUCCESS) {
            r = openUploadCmd();
            if(r != VK_SUCCESS) vmaDestroyBuffer(ctx->vma, staging->buffer, staging->alloc);
        }
        if(r != VK_SUCCESS) {
            destroyTexture(t.release(), ctx->vma);
            failVk(r);
            return {};
        }
        const uint8_t* src = static_cast<const uint8_t*>(o.data);   // 저장 텍스처는 없을 수 있음(0 으로 시작)
        for(size_t i = 0; i < regions.size(); ++i) {
            const VkBufferImageCopy& c = regions[i];
            const size_t bytes = regionBytes[i];
            if(src) std::memcpy(mapped + c.bufferOffset, src, bytes);
            else std::memset(mapped + c.bufferOffset, 0, bytes);
            if(src) src += bytes;
        }
        vmaFlushAllocation(ctx->vma, staging->alloc, 0, VK_WHOLE_SIZE);   // 일관 메모리면 아무것도 안 함

        // UNDEFINED → TRANSFER_DST(내용은 버림), 복사, TRANSFER_DST → SHADER_READ_ONLY(저장 텍스처는 GENERAL).
        // TQ 면 마지막 전이를 해제 배리어로 싣고(목적 단계·접근은 획득 쪽이 정함), 그래픽스 큐면 셰이더 읽기까지 바로 엽니다.
        // 저장 텍스처는 컴퓨트가 덮어쓰므로 셰이더 쓰기까지 엽니다(쓰기 뒤 쓰기).
        UploadRecorder& u = ctx->upload;
        const VkAccessFlags shaderAccess = VK_ACCESS_SHADER_READ_BIT | (o.storage ? VK_ACCESS_SHADER_WRITE_BIT : 0);
        const VkImageMemoryBarrier toDst = layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            0, VK_ACCESS_TRANSFER_WRITE_BIT, o.mipLevels, t->layers);
        vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toDst);
        vkCmdCopyBufferToImage(u.cmd, staging->buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            static_cast<uint32_t>(regions.size()), regions.data());
        if(ctx->hasTransferQueue) {
            const VkImageMemoryBarrier release = layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                t->shaderLayout, VK_ACCESS_TRANSFER_WRITE_BIT, 0, o.mipLevels, t->layers,
                ctx->tq.family, ctx->gq.family);
            vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &release);
            u.acquireImages.pushBack(layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                t->shaderLayout, 0, shaderAccess, o.mipLevels, t->layers, ctx->tq.family, ctx->gq.family));
        }
        else {
            const VkImageMemoryBarrier toRead = layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                t->shaderLayout, VK_ACCESS_TRANSFER_WRITE_BIT, shaderAccess, o.mipLevels, t->layers);
            vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &toRead);
        }
        if(o.generateMips && o.mipLevels > 1) u.mipChains.pushBack(mipChainOf(t.get(), 0, t->layers));

        staging->destroy = destroyStaging;
        staging->generation = ctx->generation;
        for(VulkanObject* v : { static_cast<VulkanObject*>(t.get()), static_cast<VulkanObject*>(staging.get()) }) {
            v->uploadSerial = UNSUBMITTED;
            u.stamps.pushBack(v);
        }
        ctx->releaseWhenDone(staging.release());   // 제출 전이라 업로드 큐의 nextRelease 로. 제출해 끝나면 해제

        r = finishCreationUpload();
        if(r != VK_SUCCESS) {   // 실행되지 않음(번호 0)
            destroyTexture(t.release(), ctx->vma);
            failVk(r);
            return {};
        }
        if(detail::keepsForRestore()) {
            if(!o.data) t->recipe = makeUnique<detail::BlankTextureRecipe>(o);
            else if(detail::SmallTextureRecipe::fits(o)) t->recipe = makeUnique<detail::SmallTextureRecipe>(o);
        }
        t->releaseGpu = releaseTextureGpu;
        t->generation = ctx->generation;
        ctx->live.link(t.get());
        detail::setGfxResult(GfxResult::OK);
        Texture created(t.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Texture::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        auto t = static_cast<TextureObject*>(get());
        if(t->stencilOnly) {   // 원래 텍스처가 이 보기를 다시 돌려주지 않게(spec-38 GB④)
            auto o = static_cast<TextureObject*>(t->owner.get());
            if(o->stencilView == t) o->stencilView = nullptr;
        }
        disposeObject(t);
    }

    Texture Texture::stencil() const {
        YR_GFX_TICK_ONLY({});
        auto t = static_cast<TextureObject*>(get());
        if(!t || !isCurrent(t)) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return {};
        }
        if(!t->stencilSampledAfter) return {};
        if(t->stencilView) {
            ++t->stencilView->refs;
            return Texture(t->stencilView);
        }
        t->stencilView = createStencilView(*this);
        return t->stencilView ? Texture(t->stencilView) : Texture{};
    }

    uint32_t Texture::width() const {
        auto t = static_cast<const TextureObject*>(get());
        if(!t) { YR_DEBUG_ALERT("empty Texture handle"); return 0; }
        return t->width;
    }

    uint32_t Texture::height() const {
        auto t = static_cast<const TextureObject*>(get());
        if(!t) { YR_DEBUG_ALERT("empty Texture handle"); return 0; }
        return t->height;
    }

    bool Texture::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        auto t = static_cast<const TextureObject*>(get());
        if(!t || !isCurrent(t)) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return false;
        }
        return ctx->gq.isDone(ctx->device, t->uploadSerial);
    }

    // 부분 갱신(spec-38 GB③): 스테이징에 사각형을 빈틈 없이 담고, 그래픽스 큐 명령 하나에 (밉, 층) 하나의 전이 → 복사 → 되돌림을 기록해
    // 읽기(Graphics::readback)와 같은 자리로 냅니다 — 직렬 노드 기록 중이면 그 노드 앞(rides), 아니면 쌓인 노드를 먼저 낸 뒤 바로.
    // 그래픽스 큐 순서라 이미 낸 일이 이전 내용을 다 읽은 뒤에 덮고, 이후 일은 새 내용을 봅니다(전송 큐는 쓰지 않음 — 읽는 중인 이미지와 겹침).
    bool Texture::updateRegion(const void* data, uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_REGION); cap.resourceArg("resource", *this).uintArg("layer", layer).uintArg("mip", mip).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        auto t = static_cast<TextureObject*>(const_cast<detail::GfxObject*>(get()));
        if(!t || !isCurrent(t)) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return false;
        }
        uint32_t rowSize = 0, rows = 0;
        if(!t->updatable || !data
            || !detail::checkTextureRegion(t->engineFormat, t->width, t->height, t->depth, t->layers, t->mipLevels, t->volume,
                layer, mip, x, y, width, height, rowBytes, &rowSize, &rows)) {
            return false;
        }
        waitRecording();   // 진행 중인 병렬 기록은 이 갱신 전의 내용을 봄(그 노드들이 먼저 나감)
        if(!t->noContent.empty() && !t->volume) t->noContent[size_t(layer) * t->mipLevels + mip] = 0;
        // 묶음으로 열린 생성 업로드가 있으면 먼저 냄(이 텍스처를 만든 업로드가 그 안이면 갱신이 그 뒤여야 함)
        VkResult r = ctx->upload.cmd ? submitUploads() : VK_SUCCESS;
        auto staging = makeUnique<StagingObject>();
        uint8_t* mapped = nullptr;
        const VkDeviceSize size = VkDeviceSize(rowSize) * rows;
        if(r == VK_SUCCESS) r = createVkBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, &staging->buffer, &staging->alloc, &mapped);
        if(r != VK_SUCCESS) {
            failVk(r);
            return false;
        }
        const uint8_t* src = static_cast<const uint8_t*>(data);
        const size_t stride = rowBytes ? rowBytes : rowSize;
        for(uint32_t row = 0; row < rows; ++row) std::memcpy(mapped + size_t(row) * rowSize, src + stride * row, rowSize);
        vmaFlushAllocation(ctx->vma, staging->alloc, 0, VK_WHOLE_SIZE);   // 일관 메모리면 아무것도 안 함
        staging->destroy = destroyStaging;
        staging->generation = ctx->generation;

        QueueTimeline& g = ctx->gq;
        VkCommandBuffer cmd{};
        if(!g.freeCmds.empty()) {
            cmd = g.freeCmds.back();
            g.freeCmds.popBack();
        }
        else {
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = g.pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = 1;
            r = vkAllocateCommandBuffers(ctx->device, &ai, &cmd);
        }
        if(r == VK_SUCCESS) {
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            r = vkBeginCommandBuffer(cmd, &bi);
            if(r != VK_SUCCESS) {
                g.freeCmds.pushBack(cmd);
                cmd = VK_NULL_HANDLE;
            }
        }
        if(r == VK_SUCCESS) {
            // 하위 자원 하나: 앞선 모든 쓰기·읽기(셰이더·복사·blit·저장 쓰기) 뒤 → TRANSFER_DST, 복사, → 셰이더가 읽는 레이아웃(저장 텍스처는 GENERAL)
            const uint32_t arrayLayer = t->volume ? 0 : layer;
            VkImageMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.oldLayout = t->shaderLayout;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = t->image;
            b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, arrayLayer, 1 };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            VkBufferImageCopy c{};
            c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, arrayLayer, 1 };
            c.imageOffset = { int32_t(x), int32_t(y), t->volume ? int32_t(layer) : 0 };
            c.imageExtent = { width, height, 1 };
            vkCmdCopyBufferToImage(cmd, staging->buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | (t->storage ? VK_ACCESS_SHADER_WRITE_BIT : 0);
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout = t->shaderLayout;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            r = vkEndCommandBuffer(cmd);
            if(r != VK_SUCCESS) g.freeCmds.pushBack(cmd);
        }
        uint64_t serial = 0;
        if(r == VK_SUCCESS && ctx->recording) {
            ctx->rides.pushBack({ cmd, VK_NULL_HANDLE });   // 기록 중인 직렬 노드의 제출 앞에 실음
            serial = ctx->recordingSerial;
        }
        else if(r == VK_SUCCESS) {
            r = submitPending();   // 먼저 돈 노드를 먼저 냄
            VkFence fence{};
            if(r == VK_SUCCESS && !g.freeFences.empty()) {
                fence = g.freeFences.back();
                g.freeFences.popBack();
            }
            else if(r == VK_SUCCESS) {
                VkFenceCreateInfo fi{};
                fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                r = vkCreateFence(ctx->device, &fi, nullptr, &fence);
            }
            if(r == VK_SUCCESS) {
                VkSubmitInfo si{};
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.commandBufferCount = 1;
                si.pCommandBuffers = &cmd;
                r = vkQueueSubmit(g.queue, 1, &si, fence);
                if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkQueueSubmit", r);
            }
            if(r == VK_SUCCESS) {
                serial = ++g.reserved;   // 쌓인 노드를 다 냈으므로 reserved == submitted 였음
                g.submitted = serial;
                g.pending.pushBack({ serial, fence, true, { cmd }, {}, {} });
                g.onSubmitted();
            }
            else {
                if(fence) g.freeFences.pushBack(fence);
                g.freeCmds.pushBack(cmd);
            }
        }
        if(r != VK_SUCCESS) {   // 실행되지 않음: 스테이징은 바로 놓음
            vmaDestroyBuffer(ctx->vma, staging->buffer, staging->alloc);
            failVk(r);
            return false;
        }
        staging->uploadSerial = serial;
        t->graphicsUse = yr::max(t->graphicsUse, serial);   // 놓을 때 이 복사가 끝나기를 기다림
        ctx->releaseWhenDone(staging.release());
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples) {
        if(!ctx || !ctx->device) return false;
        const VkFormat vf = toVkFormat(format);
        if(vf == VK_FORMAT_UNDEFINED) return false;
        // 표본 수 1 밖은 타깃 둘만(다중 표본 텍스처를 샘플링·저장하는 길은 없음). 그 포맷의 이미지 표본 수와 프레임버퍼 한도를 함께 봅니다.
        if(samples != 1) {
            if(samples != 2 && samples != 4 && samples != 8) return false;
            if(usage != FormatUsage::COLOR_TARGET && usage != FormatUsage::DEPTH_TARGET) return false;
            if(formatBaseType(format) != ShaderBaseType::FLOAT) return false;   // 정수 MSAA 는 없음(resolve 가 평균, spec-04r G10c)
            const bool color = usage == FormatUsage::COLOR_TARGET;
            const VkSampleCountFlags limit = color ? ctx->gfxLimits.colorSampleCounts : ctx->gfxLimits.depthSampleCounts;
            if(!(limit & samples)) return false;
            VkImageFormatProperties ip{};
            if(vkGetPhysicalDeviceImageFormatProperties(ctx->gpu, vf, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                color ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, 0, &ip) != VK_SUCCESS) return false;
            if(!(ip.sampleCounts & samples)) return false;
        }
        VkFormatFeatureFlags need = 0;
        switch(usage) {
            case FormatUsage::SAMPLED: need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT; break;
            case FormatUsage::COLOR_TARGET: need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT; break;
            case FormatUsage::DEPTH_TARGET: need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT; break;
            // 포맷 한정자를 셰이더에 쓰므로(yr_shader_format.h) 쓰기만·읽고 쓰기 모두 STORAGE_IMAGE 하나로 됩니다.
            // 저장 텍스처도 늘 샘플링할 수 있게 만드므로 SAMPLED 도 봅니다.
            case FormatUsage::STORAGE:
            case FormatUsage::STORAGE_READ_WRITE:
                // 셰이더 이미지 포맷(ShaderImageFormat)에 있는 것만. 장치가 되더라도 나머지(BGRA8·D32 등)는 엔진 셰이더로 묶을 수 없어 저수준 몫(G6)
                if(format != TextureFormat::RGBA8_UNORM && format != TextureFormat::R8_UNORM && format != TextureFormat::RG8_UNORM
                    && format != TextureFormat::RGBA16_FLOAT && format != TextureFormat::R32_FLOAT && format != TextureFormat::R32_UINT
                    && format != TextureFormat::R32_SINT && format != TextureFormat::RG32_UINT) return false;
                if(!ctx->features.compute) return false;
                need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
                break;
            // 밉 생성(spec-38 GB②)은 선형 blit(MipChain), 그게 안 되면(또는 YR_VK_MIPGEN_DRAW) 그리기 길 — 샘플링 + 색 첨부면 됨(mipgen.frag 는
            // texelFetch 라 거르지 않음). 압축·정수·깊이는 늘 거짓(박스 평균이 뜻이 없음)
            case FormatUsage::GENERATE_MIPS:
                if(isCompressedFormat(format) || isDepthFormat(format) || formatBaseType(format) != ShaderBaseType::FLOAT) return false;
                need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
                    | (mipGenByDraw(vf) ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT : VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT
                        | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
                break;
        }
        if(need == 0) {
            YR_DEBUG_ALERT("unknown FormatUsage", static_cast<uint32_t>(usage));
            return false;
        }
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(ctx->gpu, vf, &fp);
        return (fp.optimalTilingFeatures & need) == need;
    }

    // =====================================================================
    // 셰이더 모듈·레이아웃 (spec-04b G2e)
    // =====================================================================

    namespace {
        /// 셰이더 한 단계. 컨테이너에서 쓸 것(SPIR-V 로 만든 모듈, 레이아웃 기술자, push 크기, 정점 입력)을 복사해 듭니다.
        struct ShaderModuleObject : VulkanObject {
            VkShaderModule module{};
            ShaderStage stage = ShaderStage::VERTEX;
            uint32_t pushSize = 0;
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            Array<ShaderVertexInput> vertexInputs;
            uint32_t inputAttachmentMask = 0;   // YR_INPUT_ATTACHMENTS 의 마스크(조각 셰이더, 없으면 0)
            bool inputMultisample = false;        // #pragma yr_input_multisample 판(spec-04q G9c — 표본 > 1 사슬 전용)
        };

        void destroyShaderModule(VulkanObject* o, VmaAllocator vma) {
            auto m = static_cast<ShaderModuleObject*>(o);
            if(vma) vkDestroyShaderModule(ctx->device, m->module, nullptr);
            delete m;
        }

        void releaseShaderModuleGpu(VulkanObject* o, VmaAllocator) {
            auto m = static_cast<ShaderModuleObject*>(o);
            vkDestroyShaderModule(ctx->device, m->module, nullptr);
            m->module = VK_NULL_HANDLE;
        }

        /// 파이프라인의 단계들이 선언한 세트를 합쳐 파이프라인 레이아웃을 얻습니다(G2f 가 씀).
        /// 한 세트를 여러 단계가 선언하면 단계마다 같은 레이아웃(타입별 개수·읽기 전용 표시)이어야 하고, 쓰지 않는 단계는 선언하지
        /// 않아도 됩니다. push 크기는 단계 중 큰 쪽입니다. 바인딩 단계 플래그가 ALL_GRAPHICS 라, 장치 한도는 모든 세트의 합을
        /// 단계당 한도와 세트 레이아웃 합 한도에 대어 봅니다.
        struct StageLayoutMerger {
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            bool declared[SHADER_SET_COUNT]{};
            uint32_t pushSize = 0;

            /// 단계 하나를 더합니다. 이미 다른 단계가 선언한 세트와 다르면 MISMATCH.
            GfxResult add(const ShaderModuleObject& m) {
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    const ShaderSetLayout& l = m.sets[s];
                    bool any = false;
                    for(uint16_t c : l.count) any |= c != 0;
                    if(!any) continue;
                    if(!declared[s]) {
                        sets[s] = l;
                        declared[s] = true;
                    }
                    else if(std::memcmp(sets[s].count, l.count, sizeof(l.count)) != 0 || sets[s].readonlyStorage != l.readonlyStorage
                        || sets[s].storageTextureFormat != l.storageTextureFormat || sets[s].storageTextureAccess != l.storageTextureAccess || sets[s].storageArray != l.storageArray || sets[s].sampleType != l.sampleType
                    || sets[s].textureSplits != l.textureSplits || sets[s].samplerSplits != l.samplerSplits) {
                        return GfxResult::MISMATCH;
                    }
                }
                pushSize = yr::max(pushSize, m.pushSize);
                return GfxResult::OK;
            }

            /// 합친 결과의 파이프라인 레이아웃. 한도를 넘으면 UNSUPPORTED, Vulkan 실패면 *vr 에 그 값.
            GfxResult acquire(VkShaderStageFlags stages, const LayoutCache::PipelineLayoutEntry** out, VkResult* vr) const {
                *vr = VK_SUCCESS;
                const VkPhysicalDeviceLimits& lim = ctx->limits;
                uint32_t total[SHADER_RESOURCE_TYPE_COUNT]{};
                uint32_t setCount = 0;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    setCount = s + 1;
                    for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) total[t] += sets[s].count[t];
                }
                auto n = [&](ShaderResourceType t) { return total[static_cast<uint32_t>(t)]; };
                const uint32_t ubo = n(ShaderResourceType::STATIC_UBO) + n(ShaderResourceType::DYNAMIC_UBO);
                const uint32_t ssbo = n(ShaderResourceType::STATIC_STORAGE) + n(ShaderResourceType::DYNAMIC_STORAGE);
                const uint32_t images = n(ShaderResourceType::SAMPLED_TEXTURE) + n(ShaderResourceType::COMBINED_SAMPLER);
                const uint32_t samplers = n(ShaderResourceType::SAMPLER) + n(ShaderResourceType::COMBINED_SAMPLER);
                const uint32_t inputs = n(ShaderResourceType::INPUT_ATTACHMENT);
                const uint32_t storageImages = n(ShaderResourceType::STORAGE_TEXTURE);
                if(ubo > lim.maxPerStageDescriptorUniformBuffers || ubo > lim.maxDescriptorSetUniformBuffers
                    || storageImages > lim.maxPerStageDescriptorStorageImages || storageImages > lim.maxDescriptorSetStorageImages
                    || n(ShaderResourceType::DYNAMIC_UBO) > lim.maxDescriptorSetUniformBuffersDynamic
                    || ssbo > lim.maxPerStageDescriptorStorageBuffers || ssbo > lim.maxDescriptorSetStorageBuffers
                    || n(ShaderResourceType::DYNAMIC_STORAGE) > lim.maxDescriptorSetStorageBuffersDynamic
                    || images > lim.maxPerStageDescriptorSampledImages || images > lim.maxDescriptorSetSampledImages
                    || samplers > lim.maxPerStageDescriptorSamplers || samplers > lim.maxDescriptorSetSamplers
                    || inputs > lim.maxPerStageDescriptorInputAttachments || inputs > lim.maxDescriptorSetInputAttachments
                    || ubo + ssbo + images + inputs + storageImages > lim.maxPerStageResources
                    || pushSize > lim.maxPushConstantsSize) {
                    return GfxResult::UNSUPPORTED;
                }

                const SetLayoutEntry* layouts[SHADER_SET_COUNT]{};
                for(uint32_t s = 0; s < setCount; ++s) {   // 선언하지 않은 앞 세트는 빈 레이아웃(sets[s] 가 0 으로 남아 있음)
                    *vr = ctx->layouts.acquireSet(ctx->device, sets[s], stages, &layouts[s]);
                    if(*vr != VK_SUCCESS) return toResult(*vr);
                }
                *vr = ctx->layouts.acquirePipeline(ctx->device, layouts, setCount, pushSize, stages, out);
                return *vr == VK_SUCCESS ? GfxResult::OK : toResult(*vr);
            }
        };
    }

    ShaderModule Graphics::createShaderModule(const ShaderModuleCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        ShaderBlob blob;
        const ShaderBlob::Result br = o.data ? ShaderBlob::open(o.data, o.size, &blob) : ShaderBlob::Result::TRUNCATED;
        if(br != ShaderBlob::Result::OK) {
            // 백엔드 고유 값 자리에 어느 검사에서 걸렸는지(ShaderBlob::Result)를 둡니다. ORDER_MISMATCH·BAD_VERSION 은 다시 구울 것.
            detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(br));
            return {};
        }
        const ShaderStage stage = blob.stage();
        if((stage == ShaderStage::GEOMETRY && !ctx->features.geometryShader)
            || ((stage == ShaderStage::TESS_CONTROL || stage == ShaderStage::TESS_EVALUATION) && !ctx->features.tessellationShader)
            || (stage == ShaderStage::COMPUTE && !ctx->features.compute)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::SHADER_STAGE);
            return {};
        }
        // ray query 셰이더(SPIR-V 1.4)는 ray query 장치에서만(아니면 그 원인)
        if(blob.rayQuery() && !ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        // 자원 표 셰이더(#pragma yr_texture_table, spec-34 IBc)는 표 장치에서만
        bool usesTable = false;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) usesTable = usesTable || blob.setLayout(s)->count[uint32_t(ShaderResourceType::TEXTURE_TABLE)];
        if(usesTable && !ctx->features.textureTable) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEVICE_FEATURE);
            return {};
        }
        size_t codeSize = 0;
        const void* code = blob.code(ShaderTarget::SPIRV, &codeSize);
        if(!code) {
            // 벗긴 컨테이너(spec-26 — Release·내보내기 판)면 그 원인, 아니면 원래 이 대상으로 굽지 못한 셰이더
            if(blob.stripped(ShaderTarget::SPIRV)) {
                LOGWITH("Shader blob stripped from this container (Release/export build): spirv");
                detail::setGfxResult(GfxResult::NO_SHADER_BLOB, GfxReason::BLOB_STRIPPED);
            }
            else { detail::setGfxResult(GfxResult::NO_SHADER_BLOB); }
            return {};
        }
        if(codeSize % 4 != 0) {
            detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(ShaderBlob::Result::CORRUPT));
            return {};
        }

        // 바이트가 4 바이트 정렬이라는 보장이 없으므로(임베드 배열·asset 버퍼) 단어 배열로 옮겨 넘깁니다.
        Array<uint32_t> words(codeSize / 4);
        std::memcpy(words.data(), code, codeSize);
        auto m = makeUnique<ShaderModuleObject>();
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = codeSize;
        info.pCode = words.data();
        const VkResult r = vkCreateShaderModule(ctx->device, &info, nullptr, &m->module);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        m->stage = stage;
        m->pushSize = blob.pushConstantSize();
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) m->sets[s] = *blob.setLayout(s);
        uint32_t inputCount = 0;
        const ShaderVertexInput* inputs = blob.vertexInputs(&inputCount);
        m->vertexInputs.assign(inputs, inputCount);
        m->inputAttachmentMask = blob.inputAttachmentMask();
        m->inputMultisample = blob.inputMultisample();

        if(detail::keepsForRestore()) m->recipe = makeUnique<detail::ShaderRecipe>(o);
        m->destroy = destroyShaderModule;
        m->releaseGpu = releaseShaderModuleGpu;
        m->generation = ctx->generation;
        ctx->live.link(m.get());
        detail::setGfxResult(GfxResult::OK);
        ShaderModule created(m.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    // 파이프라인은 모듈을 쥐지 않으므로(만든 뒤 VkShaderModule 은 필요 없음) 쓰인 번호 없이 곧바로 놓입니다.
    void ShaderModule::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    ShaderStage ShaderModule::stage() const {
        auto m = static_cast<const ShaderModuleObject*>(get());
        if(!m) {
            YR_DEBUG_ALERT("empty ShaderModule handle");
            return ShaderStage::VERTEX;
        }
        return m->stage;
    }

    // =====================================================================
    // 그래픽스 파이프라인 (spec-04b G2f)
    // =====================================================================

    namespace {
        struct PipelineObject : VulkanObject {
            VkPipeline pipeline{};
            const LayoutCache::PipelineLayoutEntry* layout = nullptr;   // 세트 바인딩·push 에 씀(G3)
            TargetLayout targets;                                       // 패스와 맞는지 볼 때 씀(G3)
            uint32_t vertexStride = 0, instanceStride = 0;              // 정점·인스턴스 흐름의 간격. 흐름이 없으면 0(그리기 때 메시와 대조)
        };

        void destroyPipeline(VulkanObject* o, VmaAllocator vma) {
            auto p = static_cast<PipelineObject*>(o);
            if(vma) vkDestroyPipeline(ctx->device, p->pipeline, nullptr);
            delete p;
        }

        void releasePipelineGpu(VulkanObject* o, VmaAllocator) {
            auto p = static_cast<PipelineObject*>(o);
            vkDestroyPipeline(ctx->device, p->pipeline, nullptr);
            p->pipeline = VK_NULL_HANDLE;
        }
    }

    Pipeline Graphics::createPipeline(const PipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};

        // ---- 셰이더: 정점 필수, 프래그먼트는 생략 가능(깊이만 그리기) ----
        const auto vs = o.vertexShader ? static_cast<const ShaderModuleObject*>(o.vertexShader->get()) : nullptr;
        const auto fs = o.fragmentShader ? static_cast<const ShaderModuleObject*>(o.fragmentShader->get()) : nullptr;
        if(!vs || !isCurrent(vs) || vs->stage != ShaderStage::VERTEX
            || (o.fragmentShader && (!fs || !isCurrent(fs) || fs->stage != ShaderStage::FRAGMENT))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 타깃 배치: 색은 앞에서부터 빈칸 없이(사슬 서브패스는 칸 = 첨부 번호라 빈칸 허용), 깊이는 깊이 포맷. MSAA 는 아직 ----
        const TargetLayout& tl = o.targets;
        const detail::ChainLayout* chain = tl.chain ? detail::ChainLayout::find(tl.chain) : nullptr;
        if((tl.chain == 0 && tl.subpass != 0) || (tl.chain != 0 && (!chain || tl != chain->targetLayout(tl.chain, tl.subpass)))) {
            LOGWITH("Pipeline target layout does not match a subpass of a render pass chain (chain", tl.chain, ", subpass", tl.subpass, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SUBPASS);
            return {};
        }
        if(chain && chain->subpasses[tl.subpass].depth == SubpassDepth::READ_ONLY && o.depthStencil.depthWrite) {
            LOGWITH("Pipeline writes depth in a subpass that uses depth read-only (subpass", tl.subpass, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SUBPASS);
            return {};
        }
        // 입력 첨부: 조각 셰이더의 마스크가 그 서브패스의 inputMask 와 같아야 배열 칸이 맞습니다(사슬이 아니면 입력 첨부를 쓸 수 없음).
        if(fs && fs->inputAttachmentMask && (!chain || fs->inputAttachmentMask != chain->subpasses[tl.subpass].inputMask)) {
            LOGWITH("Fragment shader input attachments (mask", fs->inputAttachmentMask, ") do not match the subpass inputs (mask",
                chain ? chain->subpasses[tl.subpass].inputMask : 0u, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 다중 표본 입력 판(spec-04q G9c): 입력을 읽는 서브패스는 사슬 표본 수 > 1 이면 #pragma yr_input_multisample 판, 1 이면 보통 판
        if(fs && fs->inputAttachmentMask && chain && fs->inputMultisample != (chain->samples > 1)) {
            LOGWITH("Fragment shader input multisample variant (", fs->inputMultisample, ") does not match the chain samples (", chain->samples, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 표본 수: 1·2·4·8 만, 사슬 서브패스는 1 만(G9c). 포맷마다의 지원은 아래 포맷 검사에서(그 수를 어느 포맷으로도 못 하면 MULTISAMPLE)
        if(tl.samples != 1 && tl.samples != 2 && tl.samples != 4 && tl.samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        VkFormat colorFormats[TargetLayout::MAX_COLOR_TARGETS]{};
        uint32_t colorCount = 0;   // 마지막 색 칸 + 1(사슬 서브패스는 빈칸 포함 — 서브패스의 색 참조 수와 같음)
        bool gap = false;
        for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            const TextureFormat f = tl.color[i];
            if(f == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if((gap && !chain) || isDepthFormat(f) || toVkFormat(f) == VK_FORMAT_UNDEFINED) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET, tl.samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & tl.samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
            colorFormats[i] = toVkFormat(f);
            colorCount = i + 1;
        }
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        if(tl.depthStencil != TextureFormat::NONE) {
            if(!isDepthFormat(tl.depthStencil)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(tl.depthStencil, FormatUsage::DEPTH_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_DEPTH_TARGET);
                return {};
            }
            if(!supportsFormat(tl.depthStencil, FormatUsage::DEPTH_TARGET, tl.samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.depthSampleCounts & tl.samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
            depthFormat = toVkFormat(tl.depthStencil);
        }

        // ---- 정점 입력: 흐름 0 = 정점(바인딩 0), 흐름 1 = 인스턴스(바인딩 1) ----
        // [VertexType][성분 수 - 1][정규화]. 8·16비트 3성분(D3D·WebGPU 에 없음)과 정규화 32비트 정수는 없음(UNDEFINED).
        constexpr VkFormat VERTEX_FORMATS[7][4][2] = {
            { { VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_SFLOAT }, { VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32_SFLOAT },
              { VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT }, { VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT } },   // F32
            { { VK_FORMAT_R8_SINT, VK_FORMAT_R8_SNORM }, { VK_FORMAT_R8G8_SINT, VK_FORMAT_R8G8_SNORM },
              { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R8G8B8A8_SINT, VK_FORMAT_R8G8B8A8_SNORM } },   // I8
            { { VK_FORMAT_R16_SINT, VK_FORMAT_R16_SNORM }, { VK_FORMAT_R16G16_SINT, VK_FORMAT_R16G16_SNORM },
              { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R16G16B16A16_SNORM } },   // I16
            { { VK_FORMAT_R32_SINT, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R32G32_SINT, VK_FORMAT_UNDEFINED },
              { VK_FORMAT_R32G32B32_SINT, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R32G32B32A32_SINT, VK_FORMAT_UNDEFINED } },   // I32
            { { VK_FORMAT_R8_UINT, VK_FORMAT_R8_UNORM }, { VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8_UNORM },
              { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_UNORM } },   // U8
            { { VK_FORMAT_R16_UINT, VK_FORMAT_R16_UNORM }, { VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16_UNORM },
              { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R16G16B16A16_UINT, VK_FORMAT_R16G16B16A16_UNORM } },   // U16
            { { VK_FORMAT_R32_UINT, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R32G32_UINT, VK_FORMAT_UNDEFINED },
              { VK_FORMAT_R32G32B32_UINT, VK_FORMAT_UNDEFINED }, { VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_UNDEFINED } },   // U32
        };
        constexpr uint32_t COMPONENT_BYTES[7] = { 4, 1, 2, 4, 1, 2, 4 };
        static_assert(std::size(VERTEX_FORMATS) == static_cast<size_t>(VertexType::U32) + 1, "VertexType");

        const uint32_t maxAttrs = ctx->gfxLimits.maxVertexAttributes;
        Array<const VertexAttribute*> byLocation(maxAttrs, nullptr);   // 셰이더 입력 대조용
        VkVertexInputAttributeDescription attrs[64]{};
        VkVertexInputBindingDescription bindings[2]{};
        uint32_t attrCount = 0, bindingCount = 0;
        for(uint32_t stream = 0; stream < 2; ++stream) {
            const VertexAttribute* list = stream == 0 ? o.vertexAttributes : o.instanceAttributes;
            const uint32_t count = stream == 0 ? o.vertexAttributeCount : o.instanceAttributeCount;
            const uint32_t stride = stream == 0 ? o.vertexStride : o.instanceStride;
            if(count == 0) continue;
            if(!list || stride == 0) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(stride > ctx->gfxLimits.maxVertexStride || attrCount + count > maxAttrs || attrCount + count > std::size(attrs)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                return {};
            }
            bindings[bindingCount++] = { stream, stride, stream == 0 ? VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE };
            for(uint32_t i = 0; i < count; ++i) {
                const VertexAttribute& a = list[i];
                const uint32_t type = static_cast<uint32_t>(a.type);
                if(type >= std::size(VERTEX_FORMATS) || a.components < 1 || a.components > 4 || a.location >= maxAttrs
                    || byLocation[a.location] || a.offset + a.components * COMPONENT_BYTES[type] > stride) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                const VkFormat vf = VERTEX_FORMATS[type][a.components - 1][a.normalized ? 1 : 0];
                VkFormatProperties fp{};
                if(vf != VK_FORMAT_UNDEFINED) vkGetPhysicalDeviceFormatProperties(ctx->gpu, vf, &fp);
                if(!(fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_FORMAT);
                    return {};
                }
                byLocation[a.location] = &a;
                attrs[attrCount++] = { a.location, stream, vf, a.offset };
            }
        }
        // 셰이더가 읽는 입력마다 같은 location 의 속성이 있어야 하고 성분 수가 셰이더가 읽는 수 이상이고(남는 성분은 API 가 버림 — 양자화 법선 I16×4 를 vec3 로 읽기 등) 기본 타입이 맞아야 합니다. 남는 속성은 둡니다.
        for(const ShaderVertexInput& in : vs->vertexInputs) {
            const VertexAttribute* a = in.location < maxAttrs ? byLocation[in.location] : nullptr;
            if(!a) {
                LOGWITH("Pipeline vertex input mismatch: no attribute for shader input location", uint32_t(in.location));
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_MISSING);
                return {};
            }
            if(a->components < in.components) {
                LOGWITH("Pipeline vertex input mismatch at location", uint32_t(in.location), ": attribute has", a->components,
                    "components, shader reads", uint32_t(in.components));
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_COMPONENTS);
                return {};
            }
            const bool signedInt = a->type == VertexType::I8 || a->type == VertexType::I16 || a->type == VertexType::I32;
            const bool unsignedInt = a->type == VertexType::U8 || a->type == VertexType::U16 || a->type == VertexType::U32;
            bool ok = false;
            if(in.baseType == static_cast<uint8_t>(ShaderBaseType::FLOAT)) ok = a->type == VertexType::F32 || a->normalized;
            else if(in.baseType == static_cast<uint8_t>(ShaderBaseType::INT)) ok = signedInt && !a->normalized;
            else if(in.baseType == static_cast<uint8_t>(ShaderBaseType::UINT)) ok = unsignedInt && !a->normalized;
            if(!ok) {
                LOGWITH("Pipeline vertex input mismatch at location", uint32_t(in.location),
                    ": attribute type/normalization does not match shader base type", uint32_t(in.baseType), "(0 float, 1 int, 2 uint)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_TYPE);
                return {};
            }
        }

        // ---- 고정 상태: 열거형 → Vulkan 값 표(칸 수는 열거형의 마지막 값으로 맞춤) ----
        constexpr VkPrimitiveTopology TOPOLOGIES[] = { VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
            VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP };
        constexpr VkCullModeFlags CULL_MODES[] = { VK_CULL_MODE_NONE, VK_CULL_MODE_BACK_BIT, VK_CULL_MODE_FRONT_BIT, VK_CULL_MODE_FRONT_AND_BACK };
        constexpr VkCompareOp COMPARE_OPS[] = { VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL,
            VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
        constexpr VkStencilOp STENCIL_OPS[] = { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP,
            VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP };
        constexpr VkBlendOp BLEND_OPS[] = { VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX };
        constexpr VkBlendFactor BLEND_FACTORS[] = { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR,
            VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
            VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_CONSTANT_COLOR,
            VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR, VK_BLEND_FACTOR_CONSTANT_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA,
            VK_BLEND_FACTOR_SRC_ALPHA_SATURATE, VK_BLEND_FACTOR_SRC1_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR, VK_BLEND_FACTOR_SRC1_ALPHA,
            VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA };
        static_assert(std::size(TOPOLOGIES) == static_cast<size_t>(Topology::TRIANGLE_STRIP) + 1, "Topology");
        static_assert(std::size(CULL_MODES) == static_cast<size_t>(Culling::ALL) + 1, "Culling");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        static_assert(std::size(STENCIL_OPS) == static_cast<size_t>(StencilOp::MINUS1_WRAP) + 1, "StencilOp");
        static_assert(std::size(BLEND_OPS) == static_cast<size_t>(BlendOperator::MAXIMUM) + 1, "BlendOperator");
        static_assert(std::size(BLEND_FACTORS) == static_cast<size_t>(BlendFactor::ONE_MINUS_SRC1_ALPHA) + 1, "BlendFactor");

        const DepthStencilTesting& ds = o.depthStencil;
        bool enumsValid = static_cast<size_t>(o.topology) < std::size(TOPOLOGIES) && static_cast<size_t>(o.cullMode) < std::size(CULL_MODES)
            && static_cast<size_t>(ds.comparison) < std::size(COMPARE_OPS)
            && (o.frontFace == FrontFace::CLOCKWISE || o.frontFace == FrontFace::COUNTER_CLOCKWISE);
        for(const DepthStencilTesting::StencilWorks* w : { &ds.stencilFront, &ds.stencilBack }) {
            enumsValid = enumsValid && static_cast<size_t>(w->onFail) < std::size(STENCIL_OPS) && static_cast<size_t>(w->onDepthFail) < std::size(STENCIL_OPS)
                && static_cast<size_t>(w->onPass) < std::size(STENCIL_OPS) && static_cast<size_t>(w->compare) < std::size(COMPARE_OPS);
        }
        for(uint32_t i = 0; i < colorCount; ++i) {
            const AlphaBlend& b = o.alphaBlend[i];
            enumsValid = enumsValid && static_cast<size_t>(b.colorOp) < std::size(BLEND_OPS) && static_cast<size_t>(b.alphaOp) < std::size(BLEND_OPS)
                && static_cast<size_t>(b.srcColorFactor) < std::size(BLEND_FACTORS) && static_cast<size_t>(b.dstColorFactor) < std::size(BLEND_FACTORS)
                && static_cast<size_t>(b.srcAlphaFactor) < std::size(BLEND_FACTORS) && static_cast<size_t>(b.dstAlphaFactor) < std::size(BLEND_FACTORS);
        }
        if(!enumsValid) {
            YR_DEBUG_ALERT("enum value out of range in PipelineCreationOptions");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!std::isfinite(ds.depthBiasConstant) || !std::isfinite(ds.depthBiasSlope) || !std::isfinite(ds.depthBiasClamp)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 점 그리기는 준고급(GfxFeature::POINT_LIST)이고 아직 어느 백엔드에도 없습니다(gl_PointSize 요구 — yr_gfx_resource.h).
        if(o.topology == Topology::POINT_LIST) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::POINT_LIST);
            return {};
        }

        // 블렌드: 덮어쓰기면 끔. 색 타깃마다 블렌드·쓰기 마스크가 다르면 independentBlend, SRC1 인자면 dualSrcBlend(+ 장치의 색 타깃 수 한도)가 필요합니다.
        VkPipelineColorBlendAttachmentState blends[TargetLayout::MAX_COLOR_TARGETS]{};
        bool dualSource = false, independent = false;
        uint32_t firstColor = UINT32_MAX;   // 사슬 서브패스의 빈칸(UNUSED 참조)은 블렌드 상태를 보지 않으므로 건너뜀
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(tl.color[i] == TextureFormat::NONE) continue;
            if(firstColor == UINT32_MAX) firstColor = i;
            const AlphaBlend& b = o.alphaBlend[i];
            if(b != AlphaBlend::overwrite() && formatBaseType(tl.color[i]) != ShaderBaseType::FLOAT) {   // 정수 타깃은 블렌딩 없음(spec-04r G10c)
                LOGWITH("Pipeline: color target", i, "has an integer format; blending must be off");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::INTEGER_BLEND);
                return {};
            }
            if(o.colorWriteMask[i] & ~COLOR_WRITE_ALL) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            for(BlendFactor f : { b.srcColorFactor, b.dstColorFactor, b.srcAlphaFactor, b.dstAlphaFactor }) {
                dualSource |= f == BlendFactor::SRC1_COLOR || f == BlendFactor::ONE_MINUS_SRC1_COLOR
                    || f == BlendFactor::SRC1_ALPHA || f == BlendFactor::ONE_MINUS_SRC1_ALPHA;
            }
            independent |= i > firstColor && (b != o.alphaBlend[firstColor] || o.colorWriteMask[i] != o.colorWriteMask[firstColor]);
            blends[i].blendEnable = b != AlphaBlend::overwrite() ? VK_TRUE : VK_FALSE;
            blends[i].srcColorBlendFactor = BLEND_FACTORS[static_cast<size_t>(b.srcColorFactor)];
            blends[i].dstColorBlendFactor = BLEND_FACTORS[static_cast<size_t>(b.dstColorFactor)];
            blends[i].colorBlendOp = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            blends[i].srcAlphaBlendFactor = BLEND_FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            blends[i].dstAlphaBlendFactor = BLEND_FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            blends[i].alphaBlendOp = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
            blends[i].colorWriteMask = VkColorComponentFlags(o.colorWriteMask[i]);   // COLOR_WRITE_* 와 비트가 같음
        }
        if(independent && !ctx->features.independentBlend) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::INDEPENDENT_BLEND);
            return {};
        }
        if(dualSource && (!ctx->features.dualSrcBlend || colorCount > ctx->limits.maxFragmentDualSrcAttachments)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DUAL_SOURCE_BLEND);
            return {};
        }

        // ---- 저장 리소스: 그래픽스 단계는 읽기만(정점·조각 셰이더의 쓰기는 범위 밖 — 노드 사이 넘김이 컴퓨트 노드에만 있음) ----
        for(const ShaderModuleObject* m : { vs, fs }) {
            if(!m) continue;
            for(const ShaderSetLayout& l : m->sets) {
                const bool writes = (l.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] && !(l.readonlyStorage & 1u))
                    || (l.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)] && !(l.readonlyStorage & 2u))
                    || (l.count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)]
                        && l.storageTextureAccess != static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY));
                if(writes) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::GRAPHICS_STORAGE_WRITE);
                    return {};
                }
            }
        }

        // ---- 레이아웃(단계 병합·한도)과 호환 렌더 패스 ----
        StageLayoutMerger merger;
        if(merger.add(*vs) != GfxResult::OK || (fs && merger.add(*fs) != GfxResult::OK)) {
            LOGWITH("Pipeline layout mismatch: a descriptor set is declared differently between the vertex and fragment shaders");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STAGE_SET_LAYOUT);
            return {};
        }
        const LayoutCache::PipelineLayoutEntry* layout = nullptr;
        VkResult r = VK_SUCCESS;
        const GfxResult lr = merger.acquire(VK_SHADER_STAGE_ALL_GRAPHICS, &layout, &r);
        if(lr == GfxResult::UNSUPPORTED) {   // acquire 의 UNSUPPORTED 는 한도 초과뿐
            detail::setGfxResult(lr, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        if(lr != GfxResult::OK) {
            detail::setGfxResult(lr, static_cast<int64_t>(r));
            return {};
        }
        VkRenderPass renderPass{};
        r = chain ? ctx->renderPasses.acquireChain(ctx->device, tl.chain, *chain, ctx->chainUnmerged ? tl.subpass : UINT32_MAX, &renderPass)
                  : ctx->renderPasses.acquire(ctx->device, tl, colorFormats, colorCount, depthFormat, &renderPass);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }

        // ---- 생성 ----
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs->module;
        stages[0].pName = "main";
        if(fs) {
            stages[1] = stages[0];
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].module = fs->module;
        }

        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount = bindingCount;
        vertexInput.pVertexBindingDescriptions = bindings;
        vertexInput.vertexAttributeDescriptionCount = attrCount;
        vertexInput.pVertexAttributeDescriptions = attrs;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = TOPOLOGIES[static_cast<size_t>(o.topology)];

        VkPipelineViewportStateCreateInfo viewport{};   // 뷰포트·가위는 동적 상태(패스에서 정함)
        viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;

        // 감김은 그대로 넣습니다. 투영의 y 뒤집기와 y 가 아래인 프레임버퍼에서의 판정이 상쇄되기 때문입니다(yr_gfx_resource.h 머리 주석).
        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = CULL_MODES[static_cast<size_t>(o.cullMode)];
        raster.frontFace = o.frontFace == FrontFace::CLOCKWISE ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;
        if(ds.depthBiasConstant != 0.0f || ds.depthBiasSlope != 0.0f) {
            raster.depthBiasEnable = VK_TRUE;
            raster.depthBiasConstantFactor = ds.depthBiasConstant;
            raster.depthBiasSlopeFactor = ds.depthBiasSlope;
            raster.depthBiasClamp = ctx->features.depthBiasClamp ? ds.depthBiasClamp : 0.0f;   // 기능이 없으면 0 이어야 함
        }

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(tl.samples);
        multisample.alphaToCoverageEnable = o.alphaToCoverage && tl.samples > 1 ? VK_TRUE : VK_FALSE;   // 표본 1 에서는 무시(spec-04q Q5)

        // 깊이 타깃이 없는 배치에서는 Vulkan 이 이 상태를 무시합니다(거부하지 않음).
        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = ds.depthTest ? VK_TRUE : VK_FALSE;
        depthStencil.depthWriteEnable = ds.depthWrite ? VK_TRUE : VK_FALSE;
        depthStencil.depthCompareOp = COMPARE_OPS[static_cast<size_t>(ds.comparison)];
        depthStencil.stencilTestEnable = ds.stencilTest ? VK_TRUE : VK_FALSE;
        VkStencilOpState* sides[2] = { &depthStencil.front, &depthStencil.back };
        const DepthStencilTesting::StencilWorks* works[2] = { &ds.stencilFront, &ds.stencilBack };
        for(int i = 0; i < 2; ++i) {
            sides[i]->failOp = STENCIL_OPS[static_cast<size_t>(works[i]->onFail)];
            sides[i]->passOp = STENCIL_OPS[static_cast<size_t>(works[i]->onPass)];
            sides[i]->depthFailOp = STENCIL_OPS[static_cast<size_t>(works[i]->onDepthFail)];
            sides[i]->compareOp = COMPARE_OPS[static_cast<size_t>(works[i]->compare)];
            sides[i]->compareMask = works[i]->compareMask;
            sides[i]->writeMask = works[i]->writeMask;
            sides[i]->reference = works[i]->reference;
        }

        VkPipelineColorBlendStateCreateInfo colorBlend{};
        colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.attachmentCount = colorCount;
        colorBlend.pAttachments = blends;
        for(int i = 0; i < 4; ++i) colorBlend.blendConstants[i] = o.blendConstant[i];

        const VkDynamicState dynamics[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamics;

        VkGraphicsPipelineCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.stageCount = fs ? 2 : 1;
        info.pStages = stages;
        info.pVertexInputState = &vertexInput;
        info.pInputAssemblyState = &inputAssembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depthStencil;
        info.pColorBlendState = &colorBlend;
        info.pDynamicState = &dynamic;
        info.layout = layout->layout;
        info.renderPass = renderPass;
        info.subpass = ctx->chainUnmerged ? 0 : tl.subpass;   // 엮지 않는 판은 서브패스마다 한 서브패스짜리 패스

        auto p = makeUnique<PipelineObject>();
        r = vkCreateGraphicsPipelines(ctx->device, ctx->pipelineCache, 1, &info, nullptr, &p->pipeline);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        p->layout = layout;
        p->targets = tl;
        p->vertexStride = o.vertexAttributeCount ? o.vertexStride : 0;
        p->instanceStride = o.instanceAttributeCount ? o.instanceStride : 0;
        if(detail::keepsForRestore()) p->recipe = makeUnique<detail::PipelineRecipe>(o);
        p->destroy = destroyPipeline;
        p->releaseGpu = releasePipelineGpu;
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        Pipeline created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Pipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    // =====================================================================
    // 컴퓨트 파이프라인 (spec-04j G5b)
    // =====================================================================
    //
    // 레이아웃은 그래픽스와 같은 표(LayoutCache)에서 얻되 단계 플래그가 COMPUTE 라, 컴퓨트 셰이더로 만든 세트만 맞습니다.

    namespace {
        struct ComputePipelineObject : VulkanObject {
            VkPipeline pipeline{};
            const LayoutCache::PipelineLayoutEntry* layout = nullptr;   // 세트 바인딩·push 에 씀
        };

        void destroyComputePipeline(VulkanObject* o, VmaAllocator vma) {
            auto p = static_cast<ComputePipelineObject*>(o);
            if(vma) vkDestroyPipeline(ctx->device, p->pipeline, nullptr);
            delete p;
        }

        void releaseComputePipelineGpu(VulkanObject* o, VmaAllocator) {
            auto p = static_cast<ComputePipelineObject*>(o);
            vkDestroyPipeline(ctx->device, p->pipeline, nullptr);
            p->pipeline = VK_NULL_HANDLE;
        }
    }

    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        if(!ctx->features.compute) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::SHADER_STAGE);
            return {};
        }
        const auto cs = o.computeShader ? static_cast<const ShaderModuleObject*>(o.computeShader->get()) : nullptr;
        if(!cs || !isCurrent(cs) || cs->stage != ShaderStage::COMPUTE) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        StageLayoutMerger merger;
        merger.add(*cs);   // 단계 하나라 어긋날 일이 없음
        const LayoutCache::PipelineLayoutEntry* layout = nullptr;
        VkResult r = VK_SUCCESS;
        const GfxResult lr = merger.acquire(VK_SHADER_STAGE_COMPUTE_BIT, &layout, &r);
        if(lr == GfxResult::UNSUPPORTED) {   // acquire 의 UNSUPPORTED 는 한도 초과뿐
            detail::setGfxResult(lr, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        if(lr != GfxResult::OK) {
            detail::setGfxResult(lr, static_cast<int64_t>(r));
            return {};
        }

        VkComputePipelineCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = cs->module;
        info.stage.pName = "main";
        info.layout = layout->layout;

        auto p = makeUnique<ComputePipelineObject>();
        r = vkCreateComputePipelines(ctx->device, ctx->pipelineCache, 1, &info, nullptr, &p->pipeline);
        if(r != VK_SUCCESS) {
            failVk(r);
            return {};
        }
        p->layout = layout;
        if(detail::keepsForRestore()) p->recipe = makeUnique<detail::ComputePipelineRecipe>(o);
        p->destroy = destroyComputePipeline;
        p->releaseGpu = releaseComputePipelineGpu;
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        ComputePipeline created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ComputePipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    // =====================================================================
    // 가속 구조 (spec-09a RT2)
    // =====================================================================
    //
    // 결과 버퍼(ACCELERATION_STRUCTURE_STORAGE + 장치 주소) 하나에 VkAccelerationStructureKHR 하나입니다. 생성은 빌드 크기만 물어 만들고,
    // 빌드는 컴퓨트 노드의 ComputePass::build 가 노드 명령 버퍼에 장치 빌드로 기록합니다(직접 인자만 — indirectBuild·hostCommands 없음).
    //   BLAS  입력은 고정 메시 버퍼의 위치·인덱스(장치 주소). 한 번 빌드하면 다시 빌드하지 않습니다. 크기 질의는 그 삼각형 수로.
    //   TLAS  인스턴스 버퍼는 CPU 가 쓰는 메모리의 링 사본이고(갱신 가능 버퍼와 같은 사본 규칙), update 는 그림자(shadow)만 바꿉니다.
    //         빌드할 때 바뀌었으면 쓸 수 있는 사본에 그림자를 통째로 옮겨 그 사본으로 다시 빌드합니다(크기 질의는 용량으로). 인스턴스가
    //         가리키는 BLAS 의 참조는 그림자 쪽(refs)과 지금 GPU 구조 쪽(builtRefs)이 쥐고, 다시 빌드할 때 지난 builtRefs 를 그 빌드 노드의
    //         번호에 매달아 놓습니다(지난 구조를 훑던 그리기는 모두 그 앞 번호로 냄).
    // 배리어: 노드의 첫 빌드 앞에 전역 배리어 하나(앞선 모든 쓰기 → 빌드 입력 읽기, 앞선 훑기 → 다시 빌드), 노드 끝에 빌드 쓰기 → 뒤의 셰이더
    // 읽기(ComputeGraph::execute). 빌드끼리(BLAS → TLAS)는 콜백의 memoryBarrier 가 칩니다. 빌드는 모았다가 memoryBarrier·dispatch·기록 끝에서
    // 명령 하나로 냅니다(스크래치는 그 묶음 하나로 잡고 칸마다 장치 정렬).

    namespace {
        struct AccelObject : VulkanObject {
            AccelerationStructureKind kind = AccelerationStructureKind::BOTTOM_LEVEL;
            VkBuffer buffer{};
            VmaAllocation alloc{};
            VkAccelerationStructureKHR handle{};
            VkDeviceAddress address = 0;
            VkDeviceSize size = 0;              // 결과 버퍼
            VkDeviceSize buildScratch = 0;      // 빌드 스크래치
            bool built = false;                 // 빌드를 기록함
            uint64_t builtBatch = 0;            // 그 빌드의 묶음 번호(같은 묶음의 TLAS 가 읽으면 memoryBarrier 가 빠진 것)
            // 갱신 허용 BLAS(spec-58 AN4): refit 이 묶음에 넣을 때 updateMode(갱신 — 아니면 처음부터)
            bool allowUpdate = false;
            bool updateMode = false;
            VkDeviceSize updateScratch = 0;
            bool rebuild = false;               // 되살린 BLAS(spec-62): 잃기 전에 빌드했으므로, 이것을 든 TLAS 의 빌드가 먼저 다시 빌드함
            bool relink = false;                // 되살린 TLAS: 인스턴스가 가리키는 BLAS 의 주소를 다시 읽어야 함
            // BLAS
            BottomLevelCreationOptions options;
            Mesh mesh;
            VkDeviceAddress vertexAddress = 0;  // 범위의 첫 정점 위치
            VkDeviceAddress indexAddress = 0;   // 범위의 첫 인덱스(인덱스 없는 메시는 0)
            VkFormat vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            VkDeviceSize vertexStride = 0;
            uint32_t maxVertex = 0;
            VkIndexType indexType = VK_INDEX_TYPE_NONE_KHR;
            uint32_t primitiveCount = 0;
            // TLAS
            uint32_t capacity = 0;
            bool fastTrace = false;
            bool dirty = false;                 // 그림자가 지난 빌드 뒤에 바뀜
            Array<VkAccelerationStructureInstanceKHR> shadow;   // 지금 인스턴스(개수 = shadow.size())
            CowArray<AccelerationStructure> refs;               // shadow[i] 의 BLAS(쓰기는 바뀐 칸만 edit())
            CowArray<AccelerationStructure> builtRefs;          // 지금 GPU 구조가 가리키는 BLAS(빌드 때 refs 를 공유, spec-25 CW)
            BufferCopy copies[Graphics::MAX_RING_COPIES]{};           // 인스턴스 버퍼 링 사본(CPU 가 쓰는 메모리, 용량 × 64B)
            uint32_t copyCount = 0;
        };

        void destroyAccel(VulkanObject* o, VmaAllocator vma) {
            auto a = static_cast<AccelObject*>(o);
            if(vma) {
                if(a->handle) ctx->rq.destroyAccelerationStructure(ctx->device, a->handle, nullptr);
                if(a->buffer) vmaDestroyBuffer(vma, a->buffer, a->alloc);
                for(uint32_t i = 0; i < a->copyCount; ++i) vmaDestroyBuffer(vma, a->copies[i].buffer, a->copies[i].alloc);
            }
            delete a;   // 메시·BLAS 참조도 여기서 놓임
        }

        void releaseAccelGpu(VulkanObject* o, VmaAllocator vma) {
            auto a = static_cast<AccelObject*>(o);
            if(a->handle) ctx->rq.destroyAccelerationStructure(ctx->device, a->handle, nullptr);
            if(a->buffer) vmaDestroyBuffer(vma, a->buffer, a->alloc);
            for(uint32_t i = 0; i < a->copyCount; ++i) vmaDestroyBuffer(vma, a->copies[i].buffer, a->copies[i].alloc);
            a->handle = VK_NULL_HANDLE;
            a->buffer = VK_NULL_HANDLE;
            a->copyCount = 0;
        }

        /// 다시 빌드한 TLAS 가 더는 가리키지 않는 BLAS 참조 묶음. 그 빌드 노드의 번호가 끝나면 놓입니다.
        struct AccelRefsObject : VulkanObject {
            CowArray<AccelerationStructure> refs;
        };

        void destroyAccelRefs(VulkanObject* o, VmaAllocator) { delete static_cast<AccelRefsObject*>(o); }

        /// 빈 핸들이면 알리고, 잃은 디바이스의 것이면 한 번 남기고(결과 DEVICE_LOST) nullptr.
        AccelObject* liveAccel(detail::GfxObject* o) {
            auto a = static_cast<AccelObject*>(o);
            if(!a || !isCurrent(a)) {
                if(a) {
                    detail::logStaleHandle(a, "AccelerationStructure");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT("acceleration structure handle is empty");
                return nullptr;
            }
            return a;
        }
    }

    AccelerationStructure Graphics::createBottomLevel(const Mesh& mesh, const BottomLevelCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "bottomLevel").resourceArg("mesh", mesh);)
        if(!deviceReady()) return {};
        if(!ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        collectRetired();
        const auto m = static_cast<const BufferObject*>(mesh.get());
        if(!m || !isCurrent(m) || m->vertexStride == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!m->fixed) {   // 모양이 바뀌는 메시의 다시 빌드·refit 은 아직 없음
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return {};
        }
        // 위치 형식(spec-09a 보충 1): 오프셋 + 형식 크기 ≤ 정점 간격, 주소·간격은 성분 크기의 배수
        constexpr VkFormat FORMATS[] = { VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16_SNORM };
        constexpr uint32_t BYTES[] = { 12, 8, 8, 4 };
        constexpr uint32_t COMPONENT[] = { 4, 4, 2, 2 };
        const uint32_t f = static_cast<uint32_t>(m->positionFormat);
        if(f >= std::size(FORMATS) || m->positionOffset + BYTES[f] > m->vertexStride || m->positionOffset % COMPONENT[f] || m->vertexStride % COMPONENT[f]) {
            LOGWITH("createBottomLevel: position offset", m->positionOffset, "/ format", f, "does not fit the vertex stride", m->vertexStride);
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const bool positionCopy = m->accelPositions.buffer != VK_NULL_HANDLE;   // R1: float3 사본을 읽음
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(ctx->gpu, positionCopy ? VK_FORMAT_R32G32B32_SFLOAT : FORMATS[f], &fp);
        if(!(fp.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_FORMAT);
            return {};
        }
        const bool indexed = m->indexSize != 0;
        const uint32_t total = indexed ? m->copies[0].indexCount : m->copies[0].vertexCount;
        const uint32_t count = o.count ? o.count : (o.first <= total ? total - o.first : 0);
        if(o.first > total || count > total - o.first || count == 0 || count % 3) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(count / 3 > ctx->gfxLimits.maxAccelPrimitives) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::ACCEL_SIZE);
            return {};
        }

        auto a = makeUnique<AccelObject>();
        a->kind = AccelerationStructureKind::BOTTOM_LEVEL;
        VkBufferDeviceAddressInfo bai{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
        bai.buffer = m->copies[0].buffer;
        const VkDeviceAddress base = ctx->rq.getBufferDeviceAddress(ctx->device, &bai);
        if(positionCopy) {
            VkBufferDeviceAddressInfo pai{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
            pai.buffer = m->accelPositions.buffer;
            a->vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            a->vertexStride = 12;
            a->vertexAddress = ctx->rq.getBufferDeviceAddress(ctx->device, &pai) + (indexed ? 0 : VkDeviceSize(o.first) * 12);
        }
        else {
            a->vertexFormat = FORMATS[f];
            a->vertexStride = m->vertexStride;
            a->vertexAddress = base + m->positionOffset + (indexed ? 0 : VkDeviceSize(o.first) * m->vertexStride);
        }
        a->indexAddress = indexed ? base + m->indexOffset + VkDeviceSize(o.first) * m->indexSize : 0;
        a->indexType = indexed ? (m->indexSize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32) : VK_INDEX_TYPE_NONE_KHR;
        a->maxVertex = indexed ? m->copies[0].vertexCount - 1 : count - 1;
        a->primitiveCount = count / 3;
        a->options = o;
        a->mesh = mesh;

        VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        g.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        g.geometry.triangles.vertexFormat = a->vertexFormat;
        g.geometry.triangles.vertexData.deviceAddress = a->vertexAddress;
        g.geometry.triangles.vertexStride = a->vertexStride;
        g.geometry.triangles.maxVertex = a->maxVertex;
        g.geometry.triangles.indexType = a->indexType;
        g.geometry.triangles.indexData.deviceAddress = a->indexAddress;
        VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = o.allowUpdate ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR
                                   : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = 1;
        info.pGeometries = &g;
        a->allowUpdate = o.allowUpdate;
        VkAccelerationStructureBuildSizesInfoKHR sizes{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
        ctx->rq.getBuildSizes(ctx->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &a->primitiveCount, &sizes);

        VkBufferCreateInfo bi{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bi.size = sizes.accelerationStructureSize;
        bi.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkResult r = vmaCreateBuffer(ctx->vma, &bi, &ai, &a->buffer, &a->alloc, nullptr);
        if(r == VK_SUCCESS) {
            VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
            ci.buffer = a->buffer;
            ci.size = sizes.accelerationStructureSize;
            ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
            r = ctx->rq.createAccelerationStructure(ctx->device, &ci, nullptr, &a->handle);
        }
        if(r != VK_SUCCESS) {
            destroyAccel(a.release(), ctx->vma);
            failVk(r);
            return {};
        }
        VkAccelerationStructureDeviceAddressInfoKHR adi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
        adi.accelerationStructure = a->handle;
        a->address = ctx->rq.getAccelerationStructureAddress(ctx->device, &adi);
        a->size = sizes.accelerationStructureSize;
        a->buildScratch = sizes.buildScratchSize;
        a->updateScratch = sizes.updateScratchSize;
        a->destroy = destroyAccel;
        a->releaseGpu = releaseAccelGpu;
        a->generation = ctx->generation;
        ctx->live.link(a.get());
        detail::setGfxResult(GfxResult::OK);
        AccelerationStructure created(a.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    AccelerationStructure Graphics::createTopLevel(uint32_t capacity, const TopLevelCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "topLevel").uintArg("capacity", capacity);)
        if(!deviceReady()) return {};
        if(!ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        collectRetired();
        if(capacity == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(capacity > ctx->gfxLimits.maxAccelInstances) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::ACCEL_SIZE);
            return {};
        }
        auto a = makeUnique<AccelObject>();
        a->kind = AccelerationStructureKind::TOP_LEVEL;
        a->capacity = capacity;
        a->fastTrace = o.preferFastTrace;

        VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
        g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        g.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        g.geometry.instances.arrayOfPointers = VK_FALSE;
        VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        info.flags = a->fastTrace ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = 1;
        info.pGeometries = &g;
        VkAccelerationStructureBuildSizesInfoKHR sizes{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
        ctx->rq.getBuildSizes(ctx->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &capacity, &sizes);

        VkBufferCreateInfo bi{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bi.size = sizes.accelerationStructureSize;
        bi.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkResult r = vmaCreateBuffer(ctx->vma, &bi, &ai, &a->buffer, &a->alloc, nullptr);
        if(r == VK_SUCCESS) {
            VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
            ci.buffer = a->buffer;
            ci.size = sizes.accelerationStructureSize;
            ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
            r = ctx->rq.createAccelerationStructure(ctx->device, &ci, nullptr, &a->handle);
        }
        if(r != VK_SUCCESS) {
            destroyAccel(a.release(), ctx->vma);
            failVk(r);
            return {};
        }
        VkAccelerationStructureDeviceAddressInfoKHR adi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
        adi.accelerationStructure = a->handle;
        a->address = ctx->rq.getAccelerationStructureAddress(ctx->device, &adi);
        a->size = sizes.accelerationStructureSize;
        a->buildScratch = sizes.buildScratchSize;
        a->dirty = true;   // 인스턴스 0 개로도 한 번은 빌드해야 셰이더가 읽을 수 있음
        a->destroy = destroyAccel;
        a->releaseGpu = releaseAccelGpu;
        a->generation = ctx->generation;
        ctx->live.link(a.get());
        detail::setGfxResult(GfxResult::OK);
        AccelerationStructure created(a.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void AccelerationStructure::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    AccelerationStructureKind AccelerationStructure::kind() const {
        auto a = static_cast<const AccelObject*>(get());
        if(!a) {
            YR_DEBUG_ALERT("empty AccelerationStructure handle");
            return AccelerationStructureKind::BOTTOM_LEVEL;
        }
        return a->kind;
    }

    bool AccelerationStructure::update(const AccelerationInstance* instances, uint32_t count) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("count", count);)
        AccelObject* a = liveAccel(get());
        if(!a || a->kind != AccelerationStructureKind::TOP_LEVEL || count > a->capacity || (count && !instances)) return false;
        for(uint32_t i = 0; i < count; ++i) {
            const auto b = instances[i].bottomLevel ? static_cast<const AccelObject*>(instances[i].bottomLevel->get()) : nullptr;
            if(!b || !isCurrent(b) || b->kind != AccelerationStructureKind::BOTTOM_LEVEL || instances[i].customIndex >= (1u << 24)) {
                YR_DEBUG_ALERT("AccelerationStructure::update: instance", i, "has no live bottom level or a custom index over 24 bits");
                return false;
            }
        }
        a->shadow.resize(count);
        if(a->refs.size() != count) a->refs.edit()->resize(count);   // 공유 중이면(지난 빌드) 바뀔 때만 떼어 냄
        for(uint32_t i = 0; i < count; ++i) {
            const AccelerationInstance& s = instances[i];
            VkAccelerationStructureInstanceKHR& v = a->shadow[i];
            std::memcpy(&v.transform, s.transform, sizeof(v.transform));
            v.instanceCustomIndex = s.customIndex;
            v.mask = s.mask;
            v.instanceShaderBindingTableRecordOffset = 0;
            v.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
            v.accelerationStructureReference = static_cast<const AccelObject*>(s.bottomLevel->get())->address;
            if(a->refs[i].get() != s.bottomLevel->get()) (*a->refs.edit())[i] = *s.bottomLevel;
        }
        a->dirty = true;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool AccelerationStructure::updateRange(const AccelerationInstance* instances, uint32_t first, uint32_t count) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        AccelObject* a = liveAccel(get());
        if(!a || a->kind != AccelerationStructureKind::TOP_LEVEL || first > a->shadow.size() || count > a->shadow.size() - first
            || (count && !instances)) return false;
        for(uint32_t i = 0; i < count; ++i) {
            const auto b = instances[i].bottomLevel ? static_cast<const AccelObject*>(instances[i].bottomLevel->get()) : nullptr;
            if(!b || !isCurrent(b) || b->kind != AccelerationStructureKind::BOTTOM_LEVEL || instances[i].customIndex >= (1u << 24)) {
                YR_DEBUG_ALERT("AccelerationStructure::updateRange: instance", first + i, "has no live bottom level or a custom index over 24 bits");
                return false;
            }
        }
        for(uint32_t i = 0; i < count; ++i) {
            const AccelerationInstance& s = instances[i];
            VkAccelerationStructureInstanceKHR& v = a->shadow[first + i];
            std::memcpy(&v.transform, s.transform, sizeof(v.transform));
            v.instanceCustomIndex = s.customIndex;
            v.mask = s.mask;
            v.instanceShaderBindingTableRecordOffset = 0;
            v.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
            v.accelerationStructureReference = static_cast<const AccelObject*>(s.bottomLevel->get())->address;
            if(a->refs[first + i].get() != s.bottomLevel->get()) (*a->refs.edit())[first + i] = *s.bottomLevel;
        }
        if(count) a->dirty = true;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    uint32_t AccelerationStructure::capacity() const {
        auto a = static_cast<const AccelObject*>(get());
        return a && a->kind == AccelerationStructureKind::TOP_LEVEL ? a->capacity : 0;
    }

    uint32_t AccelerationStructure::instanceCount() const {
        auto a = static_cast<const AccelObject*>(get());
        return a && a->kind == AccelerationStructureKind::TOP_LEVEL ? static_cast<uint32_t>(a->shadow.size()) : 0;
    }

    uint64_t AccelerationStructure::memorySize() const {
        auto a = static_cast<const AccelObject*>(get());
        return a ? a->size : 0;
    }

    bool AccelerationStructure::isBuilt() const {
        auto a = static_cast<const AccelObject*>(get());
        return a && isCurrent(a) && a->built;
    }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04b G2g)
    // =====================================================================

    namespace {
        /// 불변 세트. 묶은 리소스의 참조를 쥐고, 세트가 놓일 때(그 세트를 쓴 제출이 끝난 뒤) 함께 놓습니다. 그래서 세트로 쓴
        /// 리소스는 세트의 graphicsUse 만 찍으면 수명이 맞습니다.
        ///
        /// 갱신 가능한 버퍼는 링 사본마다 VkBuffer 가 달라, 사본 조합마다 VkDescriptorSet 변형을 그때그때 만들어 둡니다(바인딩 때
        /// current() 로 고름 — G3). 조합 수는 3^(갱신 가능 버퍼 수) 이하이고 변형은 세트와 함께 놓입니다. G3 은 바인딩한 변형이 가리키는
        /// 사본의 graphicsUse 도 찍어야 합니다(링 사본 재사용 판정).
        /// 렌더 패스 사슬(spec-06f S7a, 정의는 아래 사슬 절 — 세트가 첨부를 꺼내므로 여기 둠). 첨부 이미지는 텍스처 객체(Texture 핸들)이고,
        /// 서브패스마다 원시 함수의 기록 상태를 든 RenderPassObject(passes[k], 자기 VkRenderPass 없음)를 둡니다.
        /// 엮어 내는 주 명령 버퍼는 사슬 전용 풀의 것입니다(닫기는 늘 tick — 어느 노드가 닫든 같은 풀).
        struct ChainObject : VulkanObject {
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            static constexpr uint32_t MAX_COLOR = TargetLayout::MAX_COLOR_TARGETS;
            RenderPassChainCreationOptions options;
            detail::ChainLayout layout;
            uint32_t layoutId = 0;
            Texture colors[MAX_COLOR];                // 첨부(표본 > 1 이면 다중 표본 본체 — 입력·서브패스가 씀)
            Texture results[MAX_COLOR];               // 표본 > 1: resolve 한 단일 표본 결과(layout.resolveMask, colorTarget 이 돌려줌)
            VkImageLayout resultLayout[MAX_COLOR]{};
            Texture depth;
            VkImageAspectFlags depthAspects = 0;
            VkImageView depthAttachmentView{};        // D24S8 첨부용 두 면 뷰(텍스처의 뷰는 깊이만)
            VkRenderPass pass{};
            VkFramebuffer framebuffer{};
            VkRenderPass restartPass{};               // 되살린 사슬(spec-62)의 첫 실행용: LOAD 를 지우기로 바꾼 pass(LOAD 첨부가 없으면 비어 있음)
            bool restart = false;
            // 엮지 않는 판(ctx->chainUnmerged)이면 pass·framebuffer 대신 서브패스마다 패스·프레임버퍼와 그 지우기 값(설명의 att 순서)
            VkRenderPass subPasses[MAX_SUB]{};
            VkFramebuffer subFramebuffers[MAX_SUB]{};
            VkClearValue subClears[MAX_SUB][MAX_COLOR * 2 + 1]{};
            uint32_t subClearCount[MAX_SUB]{};
            RenderPass passes[MAX_SUB];
            VkImageLayout colorLayout[MAX_COLOR]{};   // 사슬 밖에서의 지금 레이아웃(시작·끝 배리어)
            VkImageLayout depthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VkCommandPool pool{};
            struct ChainSlot {
                VkCommandBuffer cmd{};
                uint64_t serial = 0;
            } slots[SLOTS];
            uint32_t slot = 0;
            // ---- 한 번의 실행(서브패스 0 노드 ~ 닫기) ----
            uint32_t next = 0;                         // 다음에 돌 서브패스 번호(0 이면 열려 있지 않음)
            VkCommandBuffer recorded[MAX_SUB]{};       // 서브패스마다 기록한 보조 명령 버퍼(없으면 빈 서브패스)
#if YR_GPU_PROFILE
            uint32_t profileNode[MAX_SUB]{};           // 서브패스마다 GPU 측정 자리(노드가 tick 에서 잡음 — 닫을 때 렌더 패스 앞에서 비움, 자국은 보조 명령 버퍼 안)
#endif
            uint64_t* recordedSlot[MAX_SUB]{};         // 그 버퍼를 기록한 노드 슬롯의 번호 칸(닫을 때 제출 번호를 찍음)
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;               // 내용을 담는 마지막 서브패스의 캡처 노드(닫을 때 남은 첨부를 여기에 적음)
            uint32_t captureEpoch = 0;                 // 그 노드가 속한 캡처(gpuCaptureEpoch) — 닫기 전에 캡처가 끝났으면 노드가 없음
#endif
            Array<uint64_t*> used[MAX_SUB];      // 서브패스 기록이 쓴 리소스의 graphicsUse(닫을 때 제출 번호로 찍음)

            /// 기록한 서브패스를 렌더 패스 하나로 엮어 제출 목록에 넣습니다(남은 서브패스는 빈 채로). 열려 있지 않으면 아무것도 안 함.
            void close();
        };

        /// 자원 표(spec-34 IBc)의 백엔드 상태. 표는 SetObject 이고(묶기·그리기 검사·피드백 검사·번호 찍기를 세트 길 그대로 탐) 이것을 table 로 듭니다.
        /// 칸 텍스처는 SetObject::textures(칸 수만큼, 빈 칸은 empty)이고, 디스크립터는 링 사본(VkDescriptorSet, 자기 풀)입니다. 칸을 바꾸면
        /// GPU 가 다 읽은 사본에 바뀐 칸만 씁니다(칸마다 바뀐 판 번호 slotVersion, 사본마다 써 둔 판 version — 갱신 가능 버퍼의 링 사본과 같은 규칙,
        /// update-after-bind 를 쓰지 않음). 사본의 마지막 사용은 표의 graphicsUse 로 셉니다(지금 사본을 떠날 때 lastUse 에 옮김).
        struct TableState {
            struct Copy {
                VkDescriptorSet set{};
                uint64_t lastUse = 0;   // 지금 사본이 아닐 때만 뜻이 있음(떠날 때의 표 graphicsUse)
                uint64_t version = 0;   // 이 사본에 쓴 판
            };
            VkDescriptorPool pool{};
            Copy copies[Graphics::MAX_RING_COPIES]{};
            uint32_t copyCount = 0;
            uint32_t current = 0;
            Array<uint64_t> slotVersion;   // 칸마다 마지막으로 바뀐 판
            uint64_t version = 1;
            Texture empty;                 // 빈 칸이 읽는 1×1 검정 불투명(표마다 하나)
            detail::TextureTableSlots slots;
        };

        struct SetObject : VulkanObject {
            struct Variant {
                uint64_t key;                        // 갱신 가능 버퍼마다 지금 사본 번호 2비트
                VkDescriptorSet set;
                DescriptorPools::Block* block;
            };
            const SetLayoutEntry* layout = nullptr;
            ShaderSetLayout desc{};                       // layout 을 다시 얻을 재료(LayoutCache 는 디바이스와 함께 사라짐, spec-62)
            VkShaderStageFlags stages = 0;
            Array<UniformBuffer> uniformBuffers;          // STATIC_UBO 자리
            Array<UniformBuffer> dynamicUniformBuffers;   // DYNAMIC_UBO 자리
            Array<Texture> textures;                      // SAMPLED_TEXTURE 자리
            Array<Sampler> samplers;                      // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            Array<StorageBuffer> storageBuffers;          // STATIC_STORAGE 자리
            Array<StorageBuffer> dynamicStorageBuffers;   // DYNAMIC_STORAGE 자리
            Array<Texture> storageTextures;               // STORAGE_TEXTURE 자리
            Array<uint32_t> storageMips;                  // 위와 나란한 밉(storageTextureMips, spec-04r G10)
            Array<Texture> inputAttachments;              // INPUT_ATTACHMENT 자리(사슬 첨부, 서브패스 안 레이아웃 SHADER_READ_ONLY)
            Array<AccelerationStructure> accels;          // ACCELERATION_STRUCTURE 자리(TLAS)
            Array<AccelObject*> accelObjects;             // 위와 같은 것(묶을 때 번호를 찍음)
            bool inputDepth = false;                            // inputAttachments 의 마지막이 깊이 첨부(레이아웃 DEPTH_STENCIL_READ_ONLY)
            /// 변형 목록 한 판. 늘 때마다 새 판을 만들어 게시하고(쓰기 시 복사), 지난 판은 읽던 스레드가 아직 볼 수 있으므로
            /// Published 가 들고 있다가 세트가 놓일 때 함께 지웁니다(판 수 = 변형 수 ≤ 3^(갱신 가능 버퍼 수)).
            struct VariantList {
                Array<Variant> items;
            };
            bool writesStorage = false;                         // 셰이더가 쓰는 저장 자리가 있음(컴퓨트 노드가 끝에서 넘김)
            Array<const BufferObject*> updatable;         // 갱신 가능 버퍼(변형 열쇠의 순서)
            Published<VariantList> variants;      // 지금 판. 읽기는 잠그지 않음, 게시는 variantMutex 아래(기록 풀이 있을 때)
            UniquePtr<TableState> table;                        // 자원 표(TextureTable, spec-34 IBc)면 있음 — 변형 대신 표의 지금 사본

            /// 지금 사본 조합의 세트. 없으면 만들어 씁니다. 실패하면 *out 을 건드리지 않습니다.
            /// 병렬 기록 노드의 작업 스레드도 부릅니다. 찾기는 내보낸 판을 잠금 없이 읽고(그리기마다 불려 잠그면 스레드끼리 다툼 —
            /// G5 측정), 없어서 만들 때만 기록 풀이 있으면 디스크립터 풀·판 교체를 잠급니다.
            VkResult current(VkDescriptorSet* out) {
                if(table) {   // 자원 표: 칸을 바꿀 때(tick) 이미 지금 사본에 썼음
                    *out = table->copies[table->current].set;
                    return VK_SUCCESS;
                }
                uint64_t key = 0;
                for(size_t k = 0; k < updatable.size(); ++k) key |= uint64_t(updatable[k]->current) << (2 * k);
                const VariantList* list = variants.load();
                if(list) {
                    for(const Variant& v : list->items) {
                        if(v.key == key) {
                            *out = v.set;
                            return VK_SUCCESS;
                        }
                    }
                }

                std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);
                if(ctx->pool) lock.lock();
                const VariantList* head = variants.load();   // 잠그는 동안 다른 스레드가 같은 변형을 만들었을 수 있음
                if(head != list) {
                    for(const Variant& v : head->items) {
                        if(v.key == key) {
                            *out = v.set;
                            return VK_SUCCESS;
                        }
                    }
                }

                Variant v{ key, VK_NULL_HANDLE, nullptr };
                const VkResult r = ctx->descriptorPools.allocate(ctx->device, *layout, &v.set, &v.block);
                if(r != VK_SUCCESS) return r;
#if YR_GPU_PROFILE
                nameVk(debugName.cStr(), GpuDebugObjectType::SET, v.set);   // 새 변형에도 이름(③a — 이름은 tick 에서만 바뀜)
#endif

                // 바인딩마다 쓸 정보. 포인터가 움직이지 않게 개수만큼 먼저 잡습니다.
                Array<VkDescriptorBufferInfo> buffers(uniformBuffers.size() + dynamicUniformBuffers.size()
                    + storageBuffers.size() + dynamicStorageBuffers.size());
                Array<VkDescriptorImageInfo> images(textures.size() + samplers.size() + storageTextures.size() + inputAttachments.size());
                Array<VkAccelerationStructureKHR> accelHandles;
                for(const AccelObject* a : accelObjects) accelHandles.pushBack(a->handle);
                VkWriteDescriptorSetAccelerationStructureKHR accelWrite{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
                accelWrite.accelerationStructureCount = static_cast<uint32_t>(accelHandles.size());
                accelWrite.pAccelerationStructures = accelHandles.data();
                VkWriteDescriptorSet writes[SET_BINDING_MAX]{};
                uint32_t writeCount = 0;
                size_t nb = 0, ni = 0;
                for(uint32_t i = 0; i < layout->bindingCount; ++i) {
                    const SetLayoutEntry::Binding& bd = layout->bindings[i];
                    VkWriteDescriptorSet& w = writes[writeCount++];
                    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    w.dstSet = v.set;
                    w.dstBinding = bd.binding;
                    w.descriptorCount = bd.count;
                    w.descriptorType = bd.type;
                    if(bd.resource == ShaderResourceType::STATIC_UBO || bd.resource == ShaderResourceType::DYNAMIC_UBO) {
                        // 동적 UBO 는 칸 하나 범위로 쓰고, 칸은 바인딩 때 동적 오프셋으로 고릅니다.
                        const auto& list = bd.resource == ShaderResourceType::STATIC_UBO ? uniformBuffers : dynamicUniformBuffers;
                        w.pBufferInfo = &buffers[nb];
                        for(const UniformBuffer& u : list) {
                            auto b = static_cast<const BufferObject*>(u.get());
                            buffers[nb++] = { b->copies[b->fixed ? 0 : b->current].buffer, 0, b->elementSize };
                        }
                    }
                    else if(bd.resource == ShaderResourceType::STATIC_STORAGE || bd.resource == ShaderResourceType::DYNAMIC_STORAGE) {
                        // 동적 자리는 UBO 와 같이 칸 하나 범위
                        const auto& list = bd.resource == ShaderResourceType::STATIC_STORAGE ? storageBuffers : dynamicStorageBuffers;
                        w.pBufferInfo = &buffers[nb];
                        for(const StorageBuffer& u : list) {
                            auto b = static_cast<const BufferObject*>(u.get());
                            buffers[nb++] = { b->copies[b->fixed ? 0 : b->current].buffer, 0, b->elementSize };
                        }
                    }
                    else if(bd.resource == ShaderResourceType::SAMPLED_TEXTURE || bd.resource == ShaderResourceType::STORAGE_TEXTURE) {
                        // 저장 텍스처는 늘 GENERAL 이라, 샘플링 자리에 넣어도 그 레이아웃입니다(shaderLayout).
                        const auto& list = bd.resource == ShaderResourceType::SAMPLED_TEXTURE ? textures : storageTextures;
                        w.pImageInfo = &images[ni];
                        const bool storageSlot = bd.resource == ShaderResourceType::STORAGE_TEXTURE;
                        for(uint32_t k = bd.first; k < bd.first + bd.count; ++k) {   // 변수가 여럿이면 그 바인딩의 원소만
                            auto to = static_cast<const TextureObject*>(list[k].get());
                            const VkImageView view = storageSlot && !to->mipViews.empty() ? to->mipViews[storageMips[k]] : to->view;   // 저장 자리는 밉 하나
                            images[ni++] = { VK_NULL_HANDLE, view, to->shaderLayout };
                        }
                    }
                    else if(bd.resource == ShaderResourceType::SAMPLER) {
                        w.pImageInfo = &images[ni];
                        for(uint32_t k = bd.first; k < bd.first + bd.count; ++k) {
                            images[ni++] = { static_cast<const SamplerObject*>(samplers[k].get())->sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
                        }
                    }
                    else if(bd.resource == ShaderResourceType::INPUT_ATTACHMENT) {
                        w.pImageInfo = &images[ni];
                        for(size_t i = 0; i < inputAttachments.size(); ++i) {
                            const bool depthInput = inputDepth && i + 1 == inputAttachments.size();
                            images[ni++] = { VK_NULL_HANDLE, static_cast<const TextureObject*>(inputAttachments[i].get())->view,
                                             depthInput ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                        }
                    }
                    else if(bd.resource == ShaderResourceType::ACCELERATION_STRUCTURE) {
                        w.pNext = &accelWrite;
                    }
                    else {   // 생성에서 걸렀으므로 닿지 않음(결합 샘플러)
                        YR_DEBUG_ALERT("unsupported resource type in set", static_cast<uint32_t>(bd.resource));
                        --writeCount;
                    }
                }
                vkUpdateDescriptorSets(ctx->device, writeCount, writes, 0, nullptr);
                auto next = makeUnique<VariantList>();
                if(head) next->items = head->items.clone();
                next->items.pushBack(v);
                variants.publish(std::move(next));
                *out = v.set;
                return VK_SUCCESS;
            }
        };

        void destroySet(VulkanObject* o, VmaAllocator vma) {
            auto s = static_cast<SetObject*>(o);
            if(s->table) {   // 자원 표: 사본은 자기 풀과 함께
                if(vma && s->table->pool) vkDestroyDescriptorPool(ctx->device, s->table->pool, nullptr);
                delete s;   // 칸 텍스처·빈 칸 텍스처의 참조도 여기서 놓임
                return;
            }
            if(vma) {
                std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);   // 작업 스레드가 같은 풀에서 변형을 만들 수 있음
                if(ctx->pool) lock.lock();
                if(const SetObject::VariantList* list = s->variants.load()) {
                    for(const SetObject::Variant& v : list->items) ctx->descriptorPools.free(ctx->device, *v.block, *s->layout, v.set);
                }
            }
            delete s;   // 묶은 리소스의 참조도 여기서 놓임
        }

        void releaseSetGpu(VulkanObject* o, VmaAllocator) {
            auto s = static_cast<SetObject*>(o);
            if(s->table) {   // 자원 표의 풀은 표가 들고 있어 여기서 놓음(사본 세트도 함께)
                if(s->table->pool) vkDestroyDescriptorPool(ctx->device, s->table->pool, nullptr);
                s->table->pool = VK_NULL_HANDLE;
                for(TableState::Copy& c : s->table->copies) c = TableState::Copy{};
                s->table->copyCount = 0;
                return;
            }
            s->variants.reset();   // 풀이 곧 통째로 놓임
        }

        /// 자원 표 사본 하나에 바뀐 칸(slotVersion > 사본의 판)만 씁니다(spec-34 IBc).
        void writeTableCopy(SetObject* s, TableState::Copy& c) {
            TableState& t = *s->table;
            Array<VkDescriptorImageInfo> images;
            Array<uint32_t> at;
            for(uint32_t i = 0; i < t.slotVersion.size(); ++i) {
                if(t.slotVersion[i] <= c.version) continue;
                auto to = static_cast<const TextureObject*>(s->textures[i].get());
                images.pushBack({ VK_NULL_HANDLE, to->view, to->shaderLayout });
                at.pushBack(i);
            }
            Array<VkWriteDescriptorSet> writes(images.size());
            for(size_t k = 0; k < images.size(); ++k) {
                VkWriteDescriptorSet& w = writes[k];
                w = VkWriteDescriptorSet{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                w.dstSet = c.set;
                w.dstBinding = 0;
                w.dstArrayElement = at[k];
                w.descriptorCount = 1;
                w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                w.pImageInfo = &images[k];
            }
            if(!writes.empty()) vkUpdateDescriptorSets(ctx->device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
            c.version = t.version;
        }

        /// 자원 표 사본 하나를 풀에서 잡습니다(가변 개수 = 칸 수).
        VkResult allocateTableCopy(SetObject* s, TableState::Copy* c) {
            const uint32_t count = static_cast<uint32_t>(s->textures.size());
            VkDescriptorSetVariableDescriptorCountAllocateInfo vi{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO };
            vi.descriptorSetCount = 1;
            vi.pDescriptorCounts = &count;
            VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            ai.pNext = &vi;
            ai.descriptorPool = s->table->pool;
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &s->layout->layout;
            const VkResult r = vkAllocateDescriptorSets(ctx->device, &ai, &c->set);
#if YR_GPU_PROFILE
            if(r == VK_SUCCESS) nameVk(s->debugName.cStr(), GpuDebugObjectType::SET, c->set);
#endif
            c->version = 0;
            c->lastUse = 0;
            return r;
        }

        /// 칸을 바꾼 뒤(tick): 지금 사본이 GPU 에 쓰이는 중이면 다 읽은 사본(없으면 늘리고, 상한이면 가장 먼저 끝날 것을 기다림)으로 옮기고,
        /// 그 사본에 바뀐 칸을 씁니다. 아직 제출하지 않은 기록만 쓰는 사본뿐이라 기다릴 수 없으면 false(이번 바꿈은 다음 바꿈 때 함께 씀).
        bool refreshTable(SetObject* s) {
            TableState& t = *s->table;
            QueueTimeline& g = ctx->gq;
            if(t.copyCount == 0) return false;   // 디바이스를 놓은 뒤
            if(!g.isDone(ctx->device, s->graphicsUse)) {
                t.copies[t.current].lastUse = s->graphicsUse;
                uint32_t next = UINT32_MAX;
                for(uint32_t i = 0; i < t.copyCount && next == UINT32_MAX; ++i) {
                    if(i != t.current && g.isDone(ctx->device, t.copies[i].lastUse)) next = i;
                }
                if(next == UINT32_MAX && t.copyCount < Graphics::MAX_RING_COPIES) {
                    if(allocateTableCopy(s, &t.copies[t.copyCount]) == VK_SUCCESS) next = t.copyCount++;
                    else t.copies[t.copyCount] = TableState::Copy{};
                }
                if(next == UINT32_MAX) {
                    uint32_t oldest = UINT32_MAX;   // 지금 사본 밖에서 가장 먼저 끝날 것
                    for(uint32_t i = 0; i < t.copyCount; ++i) {
                        if(i != t.current && (oldest == UINT32_MAX || t.copies[i].lastUse < t.copies[oldest].lastUse)) oldest = i;
                    }
                    if(oldest == UINT32_MAX || !g.waitFor(ctx->device, t.copies[oldest].lastUse)) {
                        YR_DEBUG_ALERT("TextureTable: every copy is used by command buffers not yet submitted; the change shows after the next change");
                        return false;
                    }
                    next = oldest;
                }
                t.current = next;
            }
            writeTableCopy(s, t.copies[t.current]);
            return true;
        }

        /// 표에 넣을 수 있는 텍스처인가(지금 디바이스의 샘플링할 수 있는 float 2D). 아니면 알리고 nullptr.
        TextureObject* tableTexture(const Texture& texture, const char* what) {
            auto to = static_cast<TextureObject*>(texture.get());
            if(!to || !isCurrent(to)) {
                if(to) {
                    detail::logStaleHandle(to, "Texture");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT(what, ": empty Texture handle");
                return nullptr;
            }
            if(to->arrayType || to->volume || to->layers != 1 || to->stencilOnly || formatBaseType(to->engineFormat) != ShaderBaseType::FLOAT) {
                YR_DEBUG_ALERT(what, ": a texture table takes float 2D textures (not array, cube, 3D, integer formats or stencil views)");
                return nullptr;
            }
            return to;
        }

        /// 칸 slot 의 텍스처를 바꿉니다(tick, 검사 뒤). 옛 텍스처는 그때까지 표를 쓴 제출이 끝난 뒤 놓이게 번호를 옮겨 둡니다.
        void setTableSlot(SetObject* s, uint32_t slot, const Texture& texture) {
            auto old = static_cast<TextureObject*>(s->textures[slot].get());
            if(old) old->graphicsUse = yr::max(old->graphicsUse, s->graphicsUse);
            s->textures[slot] = texture;
            s->table->slotVersion[slot] = ++s->table->version;
            refreshTable(s);
        }

        /// 표를 바꾸기 전에(tick): 병렬 기록이 찍을 번호를 거두고, 끝난 제출이 쓰던 비운 칸을 돌려받습니다.
        SetObject* tableForChange(detail::GfxObject* o, const char* what) {
            YR_GFX_TICK_ONLY(nullptr);
            auto s = static_cast<SetObject*>(o);
            if(!s || !isCurrent(s) || !s->table) {
                if(s && !isCurrent(s)) {
                    detail::logStaleHandle(s, "TextureTable");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT(what, ": empty TextureTable handle");
                return nullptr;
            }
            waitRecording();
            ctx->gq.poll(ctx->device);
            s->table->slots.reclaim(ctx->gq.completed);
            return s;
        }
    }

    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};

        // ---- 레이아웃: 기술자 직접(그래픽스 단계) 또는 셰이더의 세트 번호(컴퓨트 셰이더면 컴퓨트 단계) ----
        ShaderSetLayout desc{};
        VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS;
        if(o.layout) {
            desc = *o.layout;
        }
        else {
            const auto m = o.shader ? static_cast<const ShaderModuleObject*>(o.shader->get()) : nullptr;
            if(!m || !isCurrent(m) || o.set >= SHADER_SET_COUNT) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            desc = m->sets[o.set];
            if(m->stage == ShaderStage::COMPUTE) stages = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        auto count = [&](ShaderResourceType t) { return uint32_t(desc.count[static_cast<uint32_t>(t)]); };
        // 입력 첨부: 사슬의 서브패스 입력 수와 개수가 같아야 함(배열 칸 j = inputMask 의 j 번째 비트)
        const auto chain = o.inputChain ? static_cast<const ChainObject*>(o.inputChain->get()) : nullptr;
        if(o.inputChain && (!chain || !isCurrent(chain) || o.inputSubpass >= chain->layout.subpassCount)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        uint32_t inputMask = chain ? chain->layout.subpasses[o.inputSubpass].inputMask : 0;
        uint32_t inputCount = 0;
        for(uint32_t a = 0; a <= TargetLayout::MAX_COLOR_TARGETS; ++a) inputCount += (inputMask >> a) & 1u;   // 깊이 입력(마지막 칸)까지
        if(count(ShaderResourceType::INPUT_ATTACHMENT) != (chain ? inputCount : 0) || (chain && inputCount == 0)) {
            LOGWITH("Shader resource set mismatch: input attachment slots", count(ShaderResourceType::INPUT_ATTACHMENT), "/ subpass inputs", inputCount,
                chain ? "" : "(no inputChain given)");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 채울 배열이 없는 타입(결합 샘플러 — 준고급), 장치에 없는 저장 리소스(컴퓨트가 없는 그래픽스 계열)
        if(count(ShaderResourceType::COMBINED_SAMPLER)
            || (!ctx->features.compute && (count(ShaderResourceType::STATIC_STORAGE) || count(ShaderResourceType::DYNAMIC_STORAGE)
                || count(ShaderResourceType::STORAGE_TEXTURE)))) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }
        // 가속 구조 자리는 ray query 장치에서만(아니면 그 원인)
        if(count(ShaderResourceType::ACCELERATION_STRUCTURE) && !ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        // 자원 표 자리(spec-34 IBc)는 세트가 아니라 TextureTable 로 채웁니다(Graphics::createTextureTable + bindTable)
        if(count(ShaderResourceType::TEXTURE_TABLE)) {
            LOGWITH("createShaderResourceSet: set", o.set, "is a texture table (YR_TEXTURE_TABLE) — use Graphics::createTextureTable and bindTable");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 개수: 레이아웃의 타입별 개수와 같아야 함. 샘플러를 생략하면 텍스처마다 기본 샘플러(개수가 같을 때만) ----
        const bool defaultSamplers = o.samplerCount == 0 && count(ShaderResourceType::SAMPLER) > 0;
        if(o.uniformBufferCount != count(ShaderResourceType::STATIC_UBO) || o.dynamicUniformBufferCount != count(ShaderResourceType::DYNAMIC_UBO)
            || o.textureCount != count(ShaderResourceType::SAMPLED_TEXTURE)
            || (defaultSamplers ? count(ShaderResourceType::SAMPLER) != o.textureCount : o.samplerCount != count(ShaderResourceType::SAMPLER))
            || o.storageBufferCount != count(ShaderResourceType::STATIC_STORAGE)
            || o.dynamicStorageBufferCount != count(ShaderResourceType::DYNAMIC_STORAGE)
            || o.storageTextureCount != count(ShaderResourceType::STORAGE_TEXTURE)
            || o.accelerationStructureCount != count(ShaderResourceType::ACCELERATION_STRUCTURE)) {
            LOGWITH("Shader resource set mismatch: resource counts differ from the set layout (UBO", o.uniformBufferCount, "/",
                count(ShaderResourceType::STATIC_UBO), ", dynamic UBO", o.dynamicUniformBufferCount, "/", count(ShaderResourceType::DYNAMIC_UBO),
                ", texture", o.textureCount, "/", count(ShaderResourceType::SAMPLED_TEXTURE), ", sampler", o.samplerCount, "/",
                count(ShaderResourceType::SAMPLER), ", storage buffer", o.storageBufferCount, "/", count(ShaderResourceType::STATIC_STORAGE),
                ", dynamic storage buffer", o.dynamicStorageBufferCount, "/", count(ShaderResourceType::DYNAMIC_STORAGE),
                ", storage texture", o.storageTextureCount, "/", count(ShaderResourceType::STORAGE_TEXTURE), ", acceleration structure",
                o.accelerationStructureCount, "/", count(ShaderResourceType::ACCELERATION_STRUCTURE), ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SET_RESOURCE_COUNT);
            return {};
        }
        if((o.uniformBufferCount && !o.uniformBuffers) || (o.dynamicUniformBufferCount && !o.dynamicUniformBuffers)
            || (o.textureCount && !o.textures) || (o.samplerCount && !o.samplers)
            || (o.storageBufferCount && !o.storageBuffers) || (o.dynamicStorageBufferCount && !o.dynamicStorageBuffers)
            || (o.storageTextureCount && !o.storageTextures) || (o.accelerationStructureCount && !o.accelerationStructures)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto s = makeUnique<SetObject>();
        // 가속 구조: 지금 디바이스의 TLAS
        for(uint32_t i = 0; i < o.accelerationStructureCount; ++i) {
            const auto a = o.accelerationStructures[i] ? static_cast<AccelObject*>(o.accelerationStructures[i]->get()) : nullptr;
            if(!a || !isCurrent(a) || a->kind != AccelerationStructureKind::TOP_LEVEL) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->accels.pushBack(*o.accelerationStructures[i]);
            s->accelObjects.pushBack(a);
        }
        // ---- 리소스: 비어 있지 않고 지금 디바이스의 것. 정적 자리는 dynamic = false, 동적 자리는 dynamic = true 버퍼 ----
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const UniformBuffer* const* list = dynamicSlot ? o.dynamicUniformBuffers : o.uniformBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicUniformBufferCount : o.uniformBufferCount;
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !isCurrent(b)) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "UBO slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::UBO_DYNAMIC_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicUniformBuffers : s->uniformBuffers).pushBack(*list[i]);
                if(!b->fixed) s->updatable.pushBack(b);
            }
        }
        for(uint32_t i = 0; i < o.textureCount; ++i) {
            const auto t = o.textures[i] ? static_cast<const TextureObject*>(o.textures[i]->get()) : nullptr;
            if(!t || !isCurrent(t)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            // 샘플 타입(spec-04r G10c). 스텐실 보기(spec-38 GB④)는 정수(UINT)
            const ShaderBaseType baseType = t->stencilOnly ? ShaderBaseType::UINT : formatBaseType(t->engineFormat);
            if(static_cast<uint8_t>(baseType) != desc.sampleType) {
                LOGWITH("Shader resource set mismatch: texture slot", i, "has format", static_cast<uint32_t>(t->engineFormat), t->stencilOnly ? "(stencil view)" : "",
                    "but the shader's sample type is", uint32_t(desc.sampleType), "(0 float, 1 int, 2 uint)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SAMPLE_TYPE);
                return {};
            }
            s->textures.pushBack(*o.textures[i]);
            if(defaultSamplers) s->samplers.pushBack(t->defaultSampler);
        }
        for(uint32_t i = 0; i < o.samplerCount; ++i) {
            const auto sm = o.samplers[i] ? static_cast<const SamplerObject*>(o.samplers[i]->get()) : nullptr;
            if(!sm || !isCurrent(sm)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->samplers.pushBack(*o.samplers[i]);
        }
        // 저장 버퍼: 정적·동적 자리는 dynamic 표시와, 셰이더가 쓰는(readonly 가 아닌) 자리는 writable 버퍼와 맞아야 함
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const StorageBuffer* const* list = dynamicSlot ? o.dynamicStorageBuffers : o.storageBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicStorageBufferCount : o.storageBufferCount;
            const bool slotWrites = !(desc.readonlyStorage & (dynamicSlot ? 2u : 1u));
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !isCurrent(b)) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "storage buffer slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_DYNAMIC_FLAG);
                    return {};
                }
                if(slotWrites && !b->writable) {
                    LOGWITH("Shader resource set mismatch: the shader writes storage buffer slot", i, "but the buffer was created with writable = false");
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_WRITABLE_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicStorageBuffers : s->storageBuffers).pushBack(*list[i]);
                if(!b->fixed) s->updatable.pushBack(b);
                s->writesStorage = s->writesStorage || slotWrites;
            }
        }
        // 저장 텍스처: storage 로 만든 것이고 포맷이 셰이더의 포맷 한정자와 같아야 함(ShaderImageFormat 순서의 엔진 포맷)
        constexpr TextureFormat IMAGE_FORMATS[] = { TextureFormat::NONE, TextureFormat::RGBA8_UNORM, TextureFormat::R8_UNORM,
            TextureFormat::RG8_UNORM, TextureFormat::RGBA16_FLOAT, TextureFormat::R32_FLOAT, TextureFormat::R32_UINT, TextureFormat::R32_SINT,
            TextureFormat::RG32_UINT };
        static_assert(std::size(IMAGE_FORMATS) == static_cast<size_t>(ShaderImageFormat::RG32_UINT) + 1, "ShaderImageFormat");
        const TextureFormat imageFormat = desc.storageTextureFormat < std::size(IMAGE_FORMATS) ? IMAGE_FORMATS[desc.storageTextureFormat] : TextureFormat::NONE;
        const bool readWrite = desc.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_WRITE);
        for(uint32_t i = 0; i < o.storageTextureCount; ++i) {
            const auto t = o.storageTextures[i] ? static_cast<const TextureObject*>(o.storageTextures[i]->get()) : nullptr;
            if(!t || !isCurrent(t)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!t->storage) {
                LOGWITH("Shader resource set mismatch: storage texture slot", i, "got a texture created with storage = false");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_TEXTURE_FLAG);
                return {};
            }
            if(t->engineFormat != imageFormat) {
                LOGWITH("Shader resource set mismatch: storage texture slot", i, "has format", static_cast<uint32_t>(t->engineFormat),
                    "but the shader's format qualifier is", static_cast<uint32_t>(imageFormat), "(TextureFormat values)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_TEXTURE_FORMAT);
                return {};
            }
            if(t->arrayType != (desc.storageArray != 0)) {   // image2DArray ↔ 2D 배열(spec-04r G10)
                LOGWITH("Shader resource set mismatch: storage texture slot", i, t->arrayType ? "is a 2D array" : "is not a 2D array",
                    "but the shader declares", desc.storageArray ? "image2DArray" : "a non-array image");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_TEXTURE_TYPE);
                return {};
            }
            const uint32_t mip = o.storageTextureMips ? o.storageTextureMips[i] : 0u;
            if(mip >= t->mipLevels) {
                LOGWITH("Shader resource set: storage texture slot", i, "mip", mip, "is out of range (mip levels", t->mipLevels, ")");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(readWrite && !supportsFormat(t->engineFormat, FormatUsage::STORAGE_READ_WRITE)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_STORAGE);
                return {};
            }
            s->storageTextures.pushBack(*o.storageTextures[i]);
            s->storageMips.pushBack(mip);
        }
        s->writesStorage = s->writesStorage
            || (o.storageTextureCount && desc.storageTextureAccess != static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY));
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
            if((inputMask >> a) & 1u) s->inputAttachments.pushBack(chain->colors[a]);
        }
        s->inputDepth = (inputMask & detail::CHAIN_INPUT_DEPTH_BIT) != 0;
        if(s->inputDepth) s->inputAttachments.pushBack(chain->depth);
        if(s->updatable.size() > 32) {   // 변형 열쇠 64비트 = 버퍼마다 2비트
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UPDATABLE_BUFFER_COUNT);
            return {};
        }

        s->desc = desc;
        s->stages = stages;
        VkResult r = ctx->layouts.acquireSet(ctx->device, desc, stages, &s->layout);
        VkDescriptorSet first{};
        if(r == VK_SUCCESS) r = s->current(&first);   // 지금 조합의 변형을 미리 만들어 실패를 여기서 알림
        if(r != VK_SUCCESS) {
            destroySet(s.release(), ctx->vma);
            failVk(r);
            return {};
        }
        s->destroy = destroySet;
        s->releaseGpu = releaseSetGpu;
        s->generation = ctx->generation;
        ctx->live.link(s.get());
        detail::setGfxResult(GfxResult::OK);
        ShaderResourceSet created(s.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ShaderResourceSet::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    // ---- 자원 표(spec-34 IBc) ------------------------------------------------------------------

    TextureTable Graphics::createTextureTable(const TextureTableCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        if(!ctx->features.textureTable) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEVICE_FEATURE);
            return {};
        }
        if(o.slotCount == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.slotCount > ctx->tableSlots) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        auto s = makeUnique<SetObject>();
        s->table = makeUnique<TableState>();
        TableState& t = *s->table;
        ShaderSetLayout desc{};
        desc.count[uint32_t(ShaderResourceType::TEXTURE_TABLE)] = 1;
        VkResult r = ctx->layouts.acquireSet(ctx->device, desc, VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT, &s->layout);
        if(r != VK_SUCCESS) {
            LOGWITH("createTextureTable: table set layout failed", static_cast<int>(r), "slots", ctx->tableSlots);
            failVk(r);
            return {};
        }
        // 빈 칸이 읽는 1×1 검정 불투명(엔진 기본 텍스처 — partially bound 에 기대지 않음)
        const uint8_t black[4] = { 0, 0, 0, 255 };
        TextureCreationOptions eo;
        eo.width = 1;
        eo.height = 1;
        eo.data = black;
        t.empty = createTexture(eo);
        if(!t.empty) return {};   // createTexture 가 결과를 남김
        s->textures.assign(o.slotCount, t.empty);
        t.slotVersion.assign(o.slotCount, 1);
        t.slots.init(o.slotCount);
        // 풀: 사본마다 칸 수만큼(사양 — 가변 개수 세트는 실제 개수를 뗌). 레이아웃 상한만큼 떼는 드라이버면 상한 크기로(tablePoolAtLimit)
        for(uint32_t attempt = 0; attempt < 2; ++attempt) {
            const uint32_t perSet = ctx->tablePoolAtLimit ? ctx->tableSlots : o.slotCount;
            VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, perSet * Graphics::MAX_RING_COPIES };
            VkDescriptorPoolCreateInfo pi{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
            pi.maxSets = Graphics::MAX_RING_COPIES;
            pi.poolSizeCount = 1;
            pi.pPoolSizes = &size;
            r = vkCreateDescriptorPool(ctx->device, &pi, nullptr, &t.pool);
            if(r == VK_SUCCESS) r = allocateTableCopy(s.get(), &t.copies[0]);
            if(r != VK_ERROR_OUT_OF_POOL_MEMORY || ctx->tablePoolAtLimit) break;
            vkDestroyDescriptorPool(ctx->device, t.pool, nullptr);
            t.pool = VK_NULL_HANDLE;
            ctx->tablePoolAtLimit = true;
            LOGWITH("texture table: the driver takes the layout's upper bound from the pool for a variable-count set; table pools hold", ctx->tableSlots,
                "descriptors per copy from now on");
        }
        if(r != VK_SUCCESS) {
            LOGWITH("createTextureTable: descriptor pool or set failed", static_cast<int>(r), "slots", o.slotCount);
            if(t.pool) vkDestroyDescriptorPool(ctx->device, t.pool, nullptr);
            failVk(r);
            return {};
        }
        t.copyCount = 1;
        writeTableCopy(s.get(), t.copies[0]);
        s->destroy = destroySet;
        s->releaseGpu = releaseSetGpu;
        s->generation = ctx->generation;
        ctx->live.link(s.get());
        detail::setGfxResult(GfxResult::OK);
        TextureTable created(s.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void TextureTable::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    uint32_t TextureTable::slotCount() const {
        auto s = static_cast<const SetObject*>(get());
        return s && s->table ? static_cast<uint32_t>(s->textures.size()) : 0u;
    }

    uint32_t TextureTable::add(const Texture& texture) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::TABLE_ADD); cap.resourceArg("table", *this).resourceArg("texture", texture);)
        SetObject* s = tableForChange(get(), "TextureTable::add");
        if(!s || !tableTexture(texture, "TextureTable::add")) return NO_SLOT;
        const uint32_t slot = s->table->slots.acquire();
        if(slot == detail::TextureTableSlots::NONE) {
            YR_DEBUG_ALERT("TextureTable::add: no free slot (", s->table->slots.pendingCount(), "slots are waiting for the GPU)");
            return NO_SLOT;
        }
        setTableSlot(s, slot, texture);
        YR_CAPTURE(cap.uintArg("slot", slot).sent();)
        return slot;
    }

    void TextureTable::replace(uint32_t slot, const Texture& texture) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::TABLE_REPLACE); cap.resourceArg("table", *this).uintArg("slot", slot).resourceArg("texture", texture);)
        SetObject* s = tableForChange(get(), "TextureTable::replace");
        if(!s || !tableTexture(texture, "TextureTable::replace")) return;
        if(!s->table->slots.used(slot)) {
            YR_DEBUG_ALERT("TextureTable::replace: slot", slot, "is not in use (add it first)");
            return;
        }
        setTableSlot(s, slot, texture);
        YR_CAPTURE(cap.sent();)
    }

    void TextureTable::remove(uint32_t slot) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::TABLE_REMOVE); cap.resourceArg("table", *this).uintArg("slot", slot);)
        SetObject* s = tableForChange(get(), "TextureTable::remove");
        if(!s) return;
        if(!s->table->slots.release(slot, s->graphicsUse)) {
            YR_DEBUG_ALERT("TextureTable::remove: slot", slot, "is not in use");
            return;
        }
        setTableSlot(s, slot, s->table->empty);
        YR_CAPTURE(cap.sent();)
    }

    // 준고급 기능은 인터페이스가 생길 때 채웁니다.
    bool Graphics::isDeviceReady() { return ctx && ctx->device && !detail::deviceLostPending(); }

    const GfxLimits& Graphics::limits() {
        static const GfxLimits NONE{};
        if(!ctx || !ctx->device) return NONE;
        return ctx->gfxLimits;
    }

    bool Graphics::supports(GfxFeature feature) {
        if(!ctx || !ctx->device) return false;
        switch(feature) {
            case GfxFeature::SUBPASS: return true;
            case GfxFeature::GEOMETRY_SHADER: return false;
            case GfxFeature::TESSELLATION: return false;
            case GfxFeature::COMPUTE: return ctx->features.compute;
            case GfxFeature::COMBINED_SAMPLER: return false;
            case GfxFeature::STORAGE_BUFFER: return ctx->features.compute;
            case GfxFeature::LAYERED_RENDERING: return false;
            case GfxFeature::CUBE_ARRAY: return false;
            case GfxFeature::POINT_LIST: return false;
            case GfxFeature::STORAGE_TEXTURE: return ctx->features.compute;
            case GfxFeature::PARALLEL_RECORDING: return ctx->pool != nullptr;
            case GfxFeature::RAY_QUERY: return ctx->rq.enabled;
            // 고정 기능이 없어도 셰이더 resolve 가 있음(표본 수마다의 다중 표본 읽기는 패스를 만들 때 봄 — RESOLVE_MODE)
            case GfxFeature::DEPTH_RESOLVE_MODES: return true;
            case GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO: return true;
            case GfxFeature::STORAGE_TEXTURE_3D: return ctx->features.compute;
            case GfxFeature::CHAIN_MULTISAMPLE: return ctx->features.sampleRateShading;
            case GfxFeature::MULTI_DRAW_INDIRECT: return ctx->features.multiDrawIndirect;
            case GfxFeature::DRAW_INDIRECT_COUNT: return ctx->features.drawIndirectCount;
            case GfxFeature::INDIRECT_FIRST_INSTANCE: return ctx->features.drawIndirectFirstInstance;
            case GfxFeature::TEXTURE_TABLE: return ctx->features.textureTable;
            case GfxFeature::STENCIL_SAMPLING: return true;   // STENCIL 면 뷰(spec-38 GB④)
        }
        YR_DEBUG_ALERT("unknown GfxFeature", static_cast<uint32_t>(feature));
        return false;
    }

    // =====================================================================
    // 패스·패스 노드 (spec-04c G3b)
    // =====================================================================
    //
    // 렌더 패스는 서브패스 의존성 없이 만들고(파이프라인용 호환 패스 표와 같은 꼴 — 호환은 의존성도 같아야 함), 동기화는
    // 패스를 든 노드가 패스 밖 배리어로 직접 합니다.
    //   시작 전: 타깃마다 이전 사용(앞선 첨부 쓰기, 셰이더 읽기, 복사 읽기)을 기다리며 첨부 레이아웃으로 넘김.
    //            불러오기가 LOAD 가 아니면 이전 레이아웃을 UNDEFINED 로 주어 내용을 버림.
    //   끝난 뒤: sampledAfter 인 타깃을 셰이더 읽기 레이아웃으로 넘기고 첨부 쓰기를 셰이더 읽기에 보이게 함.
    // 같은 그래픽스 큐라 뒤 제출은 이 배리어의 두 번째 범위에 들므로, 받는 노드는 할 일이 없습니다(선행 연결은 순서만 정함).
    //
    // 기록 중에는 쓴 리소스에 이 노드의 예약 번호를 찍습니다(직렬은 바로, 병렬은 모았다가 waitRecording 이). 직렬 노드가 기록하는 동안
    // 그래픽스 큐로 가는 다른 제출(업로드·TQ 획득)은 ctx->rides 로 모였다가 이 노드의 앞 배치로 실리므로 번호가 어긋나지 않습니다.
    // 제출은 노드 제출 절(submitPending)의 묶음 하나입니다.

    namespace {
        /// 오프스크린 패스. 타깃 이미지는 텍스처 객체로 만들어 Texture 핸들로 쥡니다(sampledAfter 면 colorTarget 이 그대로 돌려줌).
        struct RenderPassObject : VulkanObject {
            RenderPassCreationOptions options;
            TargetLayout layout;                       // 이 패스에서 쓸 수 있는 파이프라인의 배치
            uint32_t colorCount = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            // 표본 수 > 1(spec-04q G9a·G9b): 타깃마다 MSAA 본체(첨부)와 단일 표본 결과. colors·depth 는 결과(깊이는 store STORE·sampledAfter·
            // copySource 가 있을 때만)이고 msaaColors·msaaDepth 가 본체입니다. 표본 1 이면 colors·depth 가 첨부 그대로이고 본체는 비어 있습니다.
            // 첨부 순서: 색 첨부(본체 또는 이미지, 0~c-1) · 고정 기능 색 결과(평균) · 깊이 첨부 · 고정 기능 깊이 결과(depthStencilResolve).
            // 타깃 공유(shareFrom)면 빌린 이미지의 참조를 함께 쥡니다. 레이아웃은 이미지(TextureObject::layout)가 따라갑니다.
            Texture msaaColors[TargetLayout::MAX_COLOR_TARGETS];
            Texture msaaDepth;
            Texture stencil;                           // stencilSampledAfter(spec-38 GB④): depth 의 스텐실 보기(텍스처 타깃이면 그 텍스처의 stencil())
            VkImageAspectFlags depthAspects = 0;       // 배리어·첨부용(D24S8 이면 깊이 + 스텐실)
            VkImageView depthAttachmentView{};         // D24S8 을 셰이더로 읽으면 텍스처의 뷰는 깊이만이라 첨부용 뷰를 따로 둠(깊이 첨부)
            VkImageView depthResultView{};             // D24S8 깊이 결과의 두 면 뷰(resolve 첨부·셰이더 resolve 프레임버퍼)
            /// 텍스처 타깃(spec-38 GB①): 칸(색 번호, 깊이는 DEPTH_TARGET)이 사용자 텍스처의 (layer, mip) 하나. colors·depth 는 그 텍스처이고,
            /// 색 첨부 뷰는 textureViews(그 하위 자원 하나), 깊이 첨부 뷰는 depthAttachmentView(두 면이면 두 면). 패스 밖에서 그 하위 자원은
            /// 늘 SHADER_READ_ONLY 라 텍스처의 layout 은 따라가지 않습니다.
            bool textureTarget[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            VkImageView textureViews[TargetLayout::MAX_COLOR_TARGETS]{};
            VkRenderPass pass{};
            VkFramebuffer framebuffer{};
            uint32_t depthAttachmentIndex = 0;         // 렌더 패스의 깊이 첨부 번호(지울 값 칸)
            uint32_t attachmentCount = 0;
            bool screen = false;                       // 화면 패스(PresentGraph) — 공유할 수 없음
            /// 셰이더 resolve(spec-04q G9b — 색 SAMPLE_ZERO, 고정 기능이 없는 깊이 모드): 렌더 패스 뒤에 대상마다 결과를 첨부로 한 작은 패스에
            /// 전체 화면 삼각형 하나(ResolveKit). target 은 색 번호, 깊이는 DEPTH_TARGET.
            static constexpr uint32_t DEPTH_TARGET = TargetLayout::MAX_COLOR_TARGETS;
            struct ShaderResolve {
                uint32_t target = 0;
                uint32_t kind = 0;                     // ResolveKit::Kind
                VkRenderPass pass{};                   // ResolveKit 의 것(디바이스 수명 — 기록 스레드가 표를 찾지 않게 옮겨 둠)
                VkPipeline pipeline{};
                VkFramebuffer framebuffer{};
                VkDescriptorSet set{};
            } shaderResolves[TargetLayout::MAX_COLOR_TARGETS + 1];
            uint32_t shaderResolveCount = 0;
            VkDescriptorPool resolvePool{};            // 셰이더 resolve 세트(본체 읽기)
            /// 깊이 첨부 텍스처(표본 > 1 이면 본체).
            Texture& depthAttachment() { return msaaDepth ? msaaDepth : depth; }
            const Texture& depthAttachment() const { return msaaDepth ? msaaDepth : depth; }
            /// 타깃 가운데 다른 패스와 함께 쓰는 이미지가 있는가(병렬 기록 안 함).
            bool sharesImages() const {
                for(bool t : textureTarget) if(t) return true;   // 텍스처 타깃: 다른 패스가 같은 텍스처의 다른 하위 자원을 쓸 수 있음
                for(uint32_t i = 0; i < colorCount; ++i) {
                    if(colors[i] && static_cast<const TextureObject*>(colors[i].get())->shared) return true;
                    if(msaaColors[i] && static_cast<const TextureObject*>(msaaColors[i].get())->shared) return true;
                }
                return (depth && static_cast<const TextureObject*>(depth.get())->shared)
                    || (msaaDepth && static_cast<const TextureObject*>(msaaDepth.get())->shared);
            }
            uint32_t rotation = 0;                     // rotationQuarters. 화면 패스만 0 이 아닐 수 있음
            // 화면 패스(PresentGraph)는 색 타깃이 스왑체인 이미지라 colors 가 비고, 프레임버퍼는 이미지마다 PresentData 가 듭니다
            // (framebuffer 는 비어 있음). options 의 크기는 논리 크기, 타깃·깊이 이미지는 extent 크기입니다.
            VkExtent2D extent{};                       // 타깃 이미지 크기(렌더 영역·기본 뷰포트)
            // 사슬 서브패스의 패스(RenderPassChain::pass(k))면 그 사슬과 번호. VkRenderPass·프레임버퍼는 사슬이 들고(pass 가 비어 있음),
            // 기록은 사슬 렌더 패스를 상속한 보조 명령 버퍼입니다. colors 는 사슬 첨부(칸 = 첨부 번호, colorCount 는 MAX)입니다.
            ChainObject* chain = nullptr;
            uint32_t subpass = 0;
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            static constexpr uint32_t MAX_DYNAMIC_OFFSETS = 32;   // 세트 하나의 동적 UBO + 동적 저장 버퍼 수 상한(장치 한도는 보통 8~16)
            /// bindSet 이 정한 것. 그리기 직전에 지금 파이프라인이 선언한 자리만 묶습니다(파이프라인보다 먼저 정해도 됨).
            struct WantedSet {
                SetObject* set = nullptr;
                uint32_t offsetCount = 0;
                uint32_t offsets[MAX_DYNAMIC_OFFSETS]{};   // 바이트(칸 번호 × 칸 간격)
            };
            /// 명령 버퍼에 실제로 묶인 것. layout 과 지금 파이프라인 레이아웃이 그 자리까지 호환이면 유효합니다.
            struct BoundSet {
                VkDescriptorSet set{};
                const LayoutCache::PipelineLayoutEntry* layout = nullptr;
                uint32_t offsetCount = 0;
                uint32_t offsets[MAX_DYNAMIC_OFFSETS]{};
            };
            VkCommandBuffer cmd{};
            uint64_t serial = 0;                       // 이 기록이 들어갈 제출의 예약 번호
            VkImage screenImage{};                     // 화면 패스: 지금 스왑체인 이미지·뷰·프레임버퍼(저수준 접근이 읽음)
            VkImageView screenView{};
            VkFramebuffer screenFramebuffer{};
            const PipelineObject* pipeline = nullptr;
            WantedSet wanted[SHADER_SET_COUNT];
            BoundSet bound[SHADER_SET_COUNT];
            VkBuffer boundVertex{}, boundInstance{}, boundIndex{};   // 같은 버퍼(사본)면 다시 묶지 않음
            /// 병렬 노드가 작업 스레드에서 기록하는 중이면 그 노드의 "쓴 것 목록"(아니면 nullptr). 여러 스레드가 같은 리소스를 쓸 수 있어
            /// 번호를 바로 찍지 않고 모았다가 tick 이 거둘 때 찍습니다(waitRecording). 이 패스의 타깃은 이 노드만 쓰므로 바로 찍습니다.
            Array<uint64_t*>* used = nullptr;
            bool parallelBusy = false;                 // 병렬 노드가 이 패스를 기록 중(거두기 전). 같은 패스를 든 둘째 병렬 노드는 직렬로

            /// 리소스의 graphicsUse 에 이 기록의 번호를 찍습니다(병렬이면 목록에 모음).
            void markUsed(uint64_t& graphicsUse) {
                if(used) used->pushBack(&graphicsUse);
                else graphicsUse = serial;
            }

            /// 노드가 패스를 연 뒤 record 를 부르기 전에. 패스에 이 제출의 번호를 찍고 기록 상태를 비웁니다.
            void beginRecording(VkCommandBuffer c, uint64_t s) {
                cmd = c;
                serial = s;
#if YR_GPU_PROFILE
                profileDepth = 0;
#endif
                graphicsUse = s;
                pipeline = nullptr;
                for(WantedSet& w : wanted) w = WantedSet{};
                for(BoundSet& b : bound) b = BoundSet{};
                boundVertex = boundInstance = boundIndex = VK_NULL_HANDLE;
            }

            /// record 가 끝난 뒤. 밖에서 원시 함수를 부르면 알리도록 명령 버퍼를 비우고, 세트 참조를 남기지 않습니다.
            void endRecording() {
                cmd = VK_NULL_HANDLE;
                pipeline = nullptr;
                for(WantedSet& w : wanted) w = WantedSet{};
                YR_CAPTURE(captureNode = nullptr;)
            }
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 기록의 목록 자리. 안 잡으면 nullptr — 노드가 기록 전에 넣고 끝에 비움
#endif
#if YR_GPU_PROFILE
            // ---- GPU 측정(spec-29 GT): 노드가 기록 전에 잡은 자리와 열린 구간 ----
            static constexpr uint32_t MAX_PROFILE_DEPTH = 8;
            uint32_t profileNode = GPU_PROFILE_NONE;
            const char* profileLabel = "";              // 서브패스 보조 명령 버퍼의 패스 표시 이름(③a — SubpassGraph 가 넣음)
            uint32_t profileScopes[MAX_PROFILE_DEPTH]{};
            uint32_t profileDepth = 0;
#endif
        };

        /// 되살리는 중인 패스·사슬(spec-62, reviveResourceSets). 있으면 createRenderPass·createRenderPassChain 이 타깃 이미지를 새로 만들지 않고
        /// 그것의 텍스처(이미 제자리에서 살아났음)를 씁니다. tick 스레드 전용.
        const RenderPassObject* revivingPass = nullptr;
        const ChainObject* revivingChain = nullptr;

        void destroyRenderPassObject(VulkanObject* o, VmaAllocator vma) {
            auto p = static_cast<RenderPassObject*>(o);
            if(vma) {
                vkDestroyFramebuffer(ctx->device, p->framebuffer, nullptr);
                vkDestroyRenderPass(ctx->device, p->pass, nullptr);
                vkDestroyImageView(ctx->device, p->depthAttachmentView, nullptr);
                vkDestroyImageView(ctx->device, p->depthResultView, nullptr);
                for(VkImageView v : p->textureViews) vkDestroyImageView(ctx->device, v, nullptr);
                for(uint32_t i = 0; i < p->shaderResolveCount; ++i) vkDestroyFramebuffer(ctx->device, p->shaderResolves[i].framebuffer, nullptr);
                vkDestroyDescriptorPool(ctx->device, p->resolvePool, nullptr);   // 세트도 함께
            }
            delete p;   // 타깃 텍스처의 참조도 여기서 놓임
        }

        void releaseRenderPassGpu(VulkanObject* o, VmaAllocator) {
            auto p = static_cast<RenderPassObject*>(o);
            vkDestroyFramebuffer(ctx->device, p->framebuffer, nullptr);
            vkDestroyRenderPass(ctx->device, p->pass, nullptr);
            vkDestroyImageView(ctx->device, p->depthAttachmentView, nullptr);
            vkDestroyImageView(ctx->device, p->depthResultView, nullptr);
            for(VkImageView& v : p->textureViews) {
                vkDestroyImageView(ctx->device, v, nullptr);
                v = VK_NULL_HANDLE;
            }
            for(uint32_t i = 0; i < p->shaderResolveCount; ++i) {
                vkDestroyFramebuffer(ctx->device, p->shaderResolves[i].framebuffer, nullptr);
                p->shaderResolves[i].framebuffer = VK_NULL_HANDLE;
            }
            vkDestroyDescriptorPool(ctx->device, p->resolvePool, nullptr);
            p->framebuffer = VK_NULL_HANDLE;
            p->pass = VK_NULL_HANDLE;
            p->depthAttachmentView = VK_NULL_HANDLE;
            p->depthResultView = VK_NULL_HANDLE;
            p->resolvePool = VK_NULL_HANDLE;
        }

        /// 패스 노드(컴퓨트 노드의 기반)의 백엔드 상태: 노드 전용 명령 풀과 프레임 슬롯(명령 버퍼·마지막 예약 번호), 그리고 기록 일감.
        /// 명령 풀이 노드마다 따로라, 한 노드를 한 번에 한 스레드만 기록하는 한 잠금 없이 작업 스레드가 씁니다(Vulkan 의 풀 외부 동기화).
        /// 슬롯은 펜스가 아니라 그 슬롯의 제출 번호가 끝나기를 기다려 다시 씁니다 — 노드 여럿을 한 번에 내므로(submitPending) 노드마다
        /// 펜스가 없고, 같은 큐의 펜스 신호가 앞선 제출을 다 덮기 때문입니다(QueueTimeline::waitFor).
        struct PassData : NodeData {
            uint32_t deviceGeneration = 0;
            VkCommandPool pool{};
            struct Slot {
                VkCommandBuffer cmd{};
                uint64_t serial = 0;   // 이 슬롯의 마지막 예약 번호
            } slots[SLOTS];
            uint32_t slot = 0;

            // ---- 기록 일감: execute 가 tick 에서 채우고, 기록 몸통(작업 스레드 또는 tick)이 읽음 ----
            VkCommandBuffer cmd{};          // 지금 기록하는 슬롯의 명령 버퍼(기록 중에만, 컴퓨트 원시 함수가 기록 중인지 봄)
            uint64_t serial = 0;            // 그 예약 번호
            RenderPass passRef;             // 패스 노드: 기록 동안 패스를 살려 둠(tick 이 복사해 넘기고, 거둘 때 놓음)
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;    // 프레임 캡처(spec-65 FC): 이 실행의 목록 자리(컴퓨트·복사 패스의 원시 함수가 봄). 안 잡으면 nullptr
#endif
            const char* profileName = "";   // GPU 측정 이름(노드의 debugName — 기록 동안 노드가 살아 있음, spec-29 GT)
            PassRecorder* recorder = nullptr;
            Array<uint64_t*> used;    // 병렬 기록이 쓴 리소스의 graphicsUse(waitRecording 이 serial 로 찍음)
            Array<detail::PassCopyRequest> copies;   // 패스 노드: 이번 기록 끝의 일회성 복사(tick 이 옮겨 넣고, 거둘 때 놓음)
            bool parallelJob = false;       // 풀에 던졌고 아직 거두지 않음

            bool valid() const { return ctx && ctx->device && pool && deviceGeneration == ctx->generation; }

            void destroy() {
                if(valid()) {
                    if(!ctx->pendingNodes.empty()) submitPending();   // 이 노드의 기록이 아직 쌓여 있을 수 있음
                    uint64_t last = 0;
                    for(Slot& sl : slots) last = yr::max(last, sl.serial);
                    ctx->gq.waitFor(ctx->device, last);
                    vkDestroyCommandPool(ctx->device, pool, nullptr);   // 명령 버퍼도 함께
                }
                pool = VK_NULL_HANDLE;
                for(Slot& sl : slots) sl = Slot{};
                slot = 0;
            }

            void releaseDeviceObjects() override {
                // 버린 기록이 쥐던 것(spec-62). 사용 번호는 디바이스와 함께 뜻을 잃음
                used.clear();
                copies.clear();
                parallelJob = false;
                cmd = VK_NULL_HANDLE;
                passRef = RenderPass{};
                destroy();
            }

            ~PassData() override { destroy(); }
        };
    }

    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();

        // ---- 검사: 크기, 색 칸은 앞에서부터 빈칸 없이, 포맷과 용도 지원, 타깃 하나 이상 ----
        if(o.width == 0 || o.height == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.width > ctx->gfxLimits.maxTargetWidth || o.height > ctx->gfxLimits.maxTargetHeight) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TARGET_SIZE);
            return {};
        }
        uint32_t colorCount = 0;
        bool gap = false;
        for(const RenderPassCreationOptions::ColorTarget& c : o.color) {
            if(c.format == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if(gap || isDepthFormat(c.format) || toVkFormat(c.format) == VK_FORMAT_UNDEFINED
                || static_cast<uint32_t>(c.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(c.store) > static_cast<uint32_t>(StoreOp::DISCARD)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(c.sampledAfter && !supportsFormat(c.format, FormatUsage::SAMPLED)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
                return {};
            }
            ++colorCount;
        }
        const RenderPassCreationOptions::DepthTarget& dt = o.depth;
        const bool hasDepth = dt.format != TextureFormat::NONE;
        if(hasDepth && (!isDepthFormat(dt.format) || static_cast<uint32_t>(dt.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
            || static_cast<uint32_t>(dt.store) > static_cast<uint32_t>(StoreOp::DISCARD))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(hasDepth && !supportsFormat(dt.format, FormatUsage::DEPTH_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_DEPTH_TARGET);
            return {};
        }
        if(hasDepth && dt.sampledAfter && !supportsFormat(dt.format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(dt.stencilSampledAfter && dt.format != TextureFormat::D24_UNORM_S8_UINT) {   // 스텐실 읽기(spec-38 GB④)는 D24S8 만
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(colorCount == 0 && !hasDepth) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // ---- 표본 수(spec-04q G9a): 1·2·4·8. 포맷마다 그 표본 수의 타깃이 되는가 ----
        const uint32_t samples = o.sampleCount;
        if(samples != 1 && samples != 2 && samples != 4 && samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const bool msaa = samples > 1;
        if(msaa && dt.stencilSampledAfter) {   // 스텐실은 resolve 하지 않으므로 읽을 단일 표본 면이 없음(spec-38 GB④)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
            return {};
        }
        if(msaa) {
            for(uint32_t i = 0; i < colorCount; ++i) {
                if(!supportsFormat(o.color[i].format, FormatUsage::COLOR_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                    return {};
                }
            }
            if(hasDepth && !supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.depthSampleCounts & samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
        }
        constexpr uint32_t DEPTH_T = RenderPassObject::DEPTH_TARGET;   // 타깃 칸: 색 번호, 깊이는 이것
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(static_cast<uint32_t>(o.color[i].resolve) > static_cast<uint32_t>(ColorResolve::SAMPLE_ZERO)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
        }
        if(hasDepth && static_cast<uint32_t>(dt.resolve) > static_cast<uint32_t>(DepthResolve::FARTHEST)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 텍스처 타깃(spec-38 GB①): renderTarget 텍스처의 (layer, mip) 하나. 포맷은 칸과 같고, 크기는 그 밉, 표본 1, 함께 못 쓰는 표시 없음 ----
        bool texTarget[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            const Texture& tex = isDepth ? dt.texture : o.color[t].texture;
            if(!tex) continue;
            if(isDepth ? !hasDepth : t >= colorCount) {   // 빈 칸에 준 텍스처
                LOGWITH("A texture was given to an empty target slot", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                return {};
            }
            auto ti = static_cast<const TextureObject*>(tex.get());
            const uint32_t layer = isDepth ? dt.layer : o.color[t].layer;
            const uint32_t mip = isDepth ? dt.mip : o.color[t].mip;
            const bool exclusive = isDepth ? dt.copySource || dt.keepSamples || dt.shareFrom
                : o.color[t].copySource || o.color[t].keepSamples || o.color[t].shareFrom;
            if(!isCurrent(ti) || !ti->renderTarget || ti->engineFormat != (isDepth ? dt.format : o.color[t].format)
                || layer >= ti->layers || mip >= ti->mipLevels || exclusive || msaa || (isDepth && dt.stencilSampledAfter && !ti->stencilSampledAfter)) {
                LOGWITH("Texture target", t, "does not match: a current renderTarget texture of the slot's format, layer and mip in range, one sample,"
                    " no copySource, keepSamples or shareFrom (and made with stencilSampledAfter for a stencilSampledAfter depth target)");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                return {};
            }
            if(yr::max(1u, ti->width >> mip) != o.width || yr::max(1u, ti->height >> mip) != o.height) {
                LOGWITH("Texture target", t, "mip", mip, "is not the pass size");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TARGET_SIZE);
                return {};
            }
            texTarget[t] = true;
        }

        // ---- 타깃 공유(spec-04q G9b): 원본 패스의 그리는 면(표본 1 이면 이미지, MSAA 면 keepSamples 로 만든 본체)을 빌림 ----
        Texture borrowed[TargetLayout::MAX_COLOR_TARGETS + 1];
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const RenderPass& from = isDepth ? dt.shareFrom : o.color[t].shareFrom;
            if(!from) continue;
            auto src = static_cast<const RenderPassObject*>(from.get());
            const uint32_t k = isDepth ? 0 : o.color[t].shareIndex;
            bool ok = isCurrent(src) && !src->screen && !src->chain && src->extent.width == o.width && src->extent.height == o.height
                && src->layout.samples == samples
                && (isDepth ? src->layout.depthStencil == dt.format : k < src->colorCount && src->layout.color[k] == o.color[t].format);
            const Texture* image = !ok ? nullptr : msaa ? (isDepth ? &src->msaaDepth : &src->msaaColors[k]) : (isDepth ? &src->depth : &src->colors[k]);
            auto ti = image && *image ? static_cast<const TextureObject*>(image->get()) : nullptr;
            ok = ti != nullptr;
            if(ok && msaa) ok = ti->keptSamples;
            if(ok && !msaa) {
                const bool sampled = isDepth ? dt.sampledAfter : o.color[t].sampledAfter;
                const bool copy = isDepth ? dt.copySource : o.color[t].copySource;
                ok = (!sampled || (ti->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) && (!copy || (ti->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
                // 스텐실 읽기(spec-38 GB④): 원본도 그 표시로 만들었어야 함(스텐실 저장·셰이더 읽기 용도)
                if(isDepth && dt.stencilSampledAfter) ok = ok && src->options.depth.stencilSampledAfter;
            }
            if(!ok) {
                LOGWITH("shareFrom does not match: the source must be a current off-screen pass of the same size, sample count and format,"
                    " with keepSamples for a multisampled body and the same usage for a single-sample image; target", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                return {};
            }
            borrowed[t] = *image;
        }
        const RenderPassObject* const revived = revivingPass;
        for(uint32_t t = 0; revived && t <= DEPTH_T; ++t) {   // 되살리는 패스: 그리는 면은 모두 있던 것(공유한 원본이 이미 놓였어도 됨)
            const bool isDepth = t == DEPTH_T;
            if((isDepth ? !hasDepth : t >= colorCount) || texTarget[t]) continue;
            borrowed[t] = isDepth ? revived->depthAttachment() : msaa ? revived->msaaColors[t] : revived->colors[t];
        }

        // ---- MSAA 의 LOAD·resolve 모드(spec-04q G9b) ----
        //   LOAD 는 본체가 남아 있을 때만: 자기 본체는 keepSamples, 빌린 본체는 위에서 본 원본의 keepSamples.
        //   색 SAMPLE_ZERO 와 고정 기능이 없는 깊이 모드는 셰이더 resolve(본체를 그 표본 수로 셰이더가 읽음).
        //   고정 기능 깊이 resolve: depthStencilResolve(1.2)가 있고, D24S8 이면 스텐실 쪽 모드를 맞출 수 있을 때(스텐실은 resolve 하지 않거나 표본 0).
        const bool depthResult = msaa && hasDepth && (dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource);
        bool shaderColor[TargetLayout::MAX_COLOR_TARGETS]{};
        bool shaderDepth = false;
        bool fixedDepth = false;
        VkResolveModeFlagBits stencilResolve = VK_RESOLVE_MODE_NONE;
        if(msaa) {
            bool misuse = hasDepth && dt.load == LoadOp::LOAD && !dt.keepSamples && !borrowed[DEPTH_T];
            for(uint32_t i = 0; i < colorCount; ++i) misuse = misuse || (o.color[i].load == LoadOp::LOAD && !o.color[i].keepSamples && !borrowed[i]);
            if(misuse) {
                LOGWITH("A multisampled target takes LOAD only when its body is kept (keepSamples, or shareFrom of a kept body)");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                return {};
            }
            for(uint32_t i = 0; i < colorCount; ++i) shaderColor[i] = o.color[i].resolve == ColorResolve::SAMPLE_ZERO;
            if(depthResult && ctx->resolve.createRenderPass2) {
                if(!hasStencil(dt.format)) fixedDepth = true;
                else if(ctx->resolve.independentResolveNone) fixedDepth = true;
                else if((ctx->resolve.stencilModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) && (ctx->resolve.independentResolve || dt.resolve == DepthResolve::SAMPLE_ZERO)) {
                    fixedDepth = true;
                    stencilResolve = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
                }
            }
            shaderDepth = depthResult && !fixedDepth;
            bool unreadable = shaderDepth && !(ctx->limits.sampledImageDepthSampleCounts & samples);
            for(uint32_t i = 0; i < colorCount; ++i) unreadable = unreadable || (shaderColor[i] && !(ctx->limits.sampledImageColorSampleCounts & samples));
            // 빌린 본체는 원본이 셰이더 읽기 용도로 만들었어야 함(keepSamples 본체는 읽을 수 있는 표본 수면 그 용도)
            if(shaderDepth && borrowed[DEPTH_T]) unreadable = unreadable || !(static_cast<const TextureObject*>(borrowed[DEPTH_T].get())->usage & VK_IMAGE_USAGE_SAMPLED_BIT);
            for(uint32_t i = 0; i < colorCount; ++i) {
                if(shaderColor[i] && borrowed[i]) unreadable = unreadable || !(static_cast<const TextureObject*>(borrowed[i].get())->usage & VK_IMAGE_USAGE_SAMPLED_BIT);
            }
            if(unreadable) {
                LOGWITH("The device cannot read", samples, "samples in a shader for the shader resolve");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE);
                return {};
            }
        }

        auto p = makeUnique<RenderPassObject>();
        p->options = o;
        for(RenderPassCreationOptions::ColorTarget& c : p->options.color) c.shareFrom = RenderPass{};   // 원본은 만들 때만 읽음
        p->options.depth.shareFrom = RenderPass{};
        p->extent = { o.width, o.height };
        p->colorCount = colorCount;
        p->layout.color[0] = TextureFormat::NONE;
        for(uint32_t i = 0; i < colorCount; ++i) p->layout.color[i] = o.color[i].format;
        p->layout.depthStencil = dt.format;
        p->layout.samples = samples;
        p->depthAspects = hasStencil(dt.format) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
        p->destroy = destroyRenderPassObject;

        // ---- 타깃 이미지: 텍스처 객체로(빌린 것은 참조만). 타깃마다 그리는 면(표본 1 이면 이미지, MSAA 면 본체)과 MSAA 결과 ----
        //   용도: 결과·이미지는 sampledAfter·copySource. 본체는 셰이더 resolve 가 읽거나 keepSamples(빌린 패스가 셰이더 resolve 할 수 있음)면
        //   셰이더 읽기. 패스 밖에서 내용을 쓰지 않는 것(버리고, 읽지도 복사하지도 않음 — keepSamples 없는 본체가 늘 이 경우)은 지연 할당 후보.
        VkResult r = VK_SUCCESS;
        for(uint32_t t = 0; t <= DEPTH_T && r == VK_SUCCESS; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            for(uint32_t role = 0; role < 2 && r == VK_SUCCESS; ++role) {   // 0 = 그리는 면, 1 = MSAA 결과
                if(role == 1 && (!msaa || (isDepth && !depthResult))) continue;
                const bool body = msaa && role == 0;
                Texture& slot = isDepth ? (body ? p->msaaDepth : p->depth) : (body ? p->msaaColors[t] : p->colors[t]);
                if(role == 0 && borrowed[t]) {
                    slot = borrowed[t];
                    continue;
                }
                if(texTarget[t]) {   // 텍스처 타깃(표본 1 이라 role 0 만): 사용자 텍스처의 참조를 쥠
                    slot = isDepth ? dt.texture : o.color[t].texture;
                    p->textureTarget[t] = true;
                    continue;
                }
                if(revived) {   // MSAA 결과
                    slot = isDepth ? revived->depth : revived->colors[t];
                    continue;
                }
                const TextureFormat format = isDepth ? dt.format : o.color[t].format;
                const bool sampled = !body && (isDepth ? dt.sampledAfter : o.color[t].sampledAfter);
                const bool stencilRead = !body && isDepth && dt.stencilSampledAfter;   // 스텐실 보기(spec-38 GB④)가 읽음
                const bool copySource = !body && (isDepth ? dt.copySource : o.color[t].copySource);
                const bool keep = body && (isDepth ? dt.keepSamples : o.color[t].keepSamples);
                const bool msRead = body && ((isDepth ? shaderDepth : shaderColor[t])
                    || (keep && ((isDepth ? ctx->limits.sampledImageDepthSampleCounts : ctx->limits.sampledImageColorSampleCounts) & samples)));
                const bool discard = body ? !keep : (isDepth ? dt.store : o.color[t].store) == StoreOp::DISCARD;
                auto tex = makeUnique<TextureObject>();
                tex->format = toVkFormat(format);
                tex->engineFormat = format;
                tex->width = o.width;
                tex->height = o.height;
                tex->target = true;
                tex->keptSamples = keep;
                tex->destroy = destroyTexture;
                VkImageCreateInfo ii{};
                ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ii.imageType = VK_IMAGE_TYPE_2D;
                ii.format = tex->format;
                ii.extent = { o.width, o.height, 1 };
                ii.mipLevels = 1;
                ii.arrayLayers = 1;
                ii.samples = role == 0 ? static_cast<VkSampleCountFlagBits>(samples) : VK_SAMPLE_COUNT_1_BIT;
                ii.tiling = VK_IMAGE_TILING_OPTIMAL;
                ii.usage = (isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
                    | (sampled || stencilRead || msRead ? VK_IMAGE_USAGE_SAMPLED_BIT : 0) | (copySource ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
                VkImageUsageFlags captureUsage = 0;
                YR_CAPTURE(if(!body && !discard && !copySource && detail::gpuCapturePrepared()) captureUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;)
                ii.usage |= captureUsage;
                tex->copyable = copySource || captureUsage;
                ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                VmaAllocationCreateInfo ai{};
                ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;   // 렌더 타깃은 전용 할당이 유리한 장치가 많음
                // 지연 할당 메모리(타일 메모리에만 있고 실제 메모리를 잡지 않을 수 있음). 그 메모리 형이 없거나 이 이미지에 맞지 않으면 보통 할당.
                r = VK_ERROR_FEATURE_NOT_PRESENT;
                if(ctx->lazyMemory && !ctx->noLazyTargets && discard && !sampled && !stencilRead && !copySource && !msRead) {
                    ii.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
                    ai.usage = VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED;
                    r = vmaCreateImage(ctx->vma, &ii, &ai, &tex->image, &tex->alloc, nullptr);
                    if(r != VK_SUCCESS) ii.usage &= ~VkImageUsageFlags(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
                }
                if(r != VK_SUCCESS) {
                    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                    r = vmaCreateImage(ctx->vma, &ii, &ai, &tex->image, &tex->alloc, nullptr);
                }
                tex->usage = ii.usage & ~captureUsage;
                tex->imageUsage = ii.usage;
                tex->samples = ii.samples;
                // 텍스처의 뷰: 색은 그대로, 깊이는 깊이 면만(셰이더로 읽을 수 있는 꼴). D24S8 첨부용 두 면 뷰는 아래에서 따로.
                VkImageViewCreateInfo vi{};
                vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image = tex->image;
                vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vi.format = tex->format;
                vi.subresourceRange = { isDepth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1 };
                if(r == VK_SUCCESS) r = vkCreateImageView(ctx->device, &vi, nullptr, &tex->view);
                if(r == VK_SUCCESS && sampled) {
                    tex->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    if(!tex->defaultSampler) r = VK_ERROR_OUT_OF_HOST_MEMORY;
                }
                if(r != VK_SUCCESS) {
                    destroyTexture(tex.release(), ctx->vma);
                    break;
                }
                tex->releaseGpu = releaseTextureGpu;
                tex->generation = ctx->generation;
                ctx->live.link(tex.get());
                slot = Texture(tex.release());
            }
        }
        // 텍스처 타깃의 첨부 뷰(spec-38 GB①): 그 (layer, mip) 하나짜리 2D 뷰. 깊이는 깊이 첨부 뷰(두 면이면 두 면)
        for(uint32_t t = 0; t <= DEPTH_T && r == VK_SUCCESS; ++t) {
            if(!texTarget[t]) continue;
            const bool isDepth = t == DEPTH_T;
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = static_cast<const TextureObject*>((isDepth ? p->depth : p->colors[t]).get())->image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = toVkFormat(isDepth ? dt.format : o.color[t].format);
            vi.subresourceRange = { isDepth ? p->depthAspects : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT),
                isDepth ? dt.mip : o.color[t].mip, 1, isDepth ? dt.layer : o.color[t].layer, 1 };
            r = vkCreateImageView(ctx->device, &vi, nullptr, isDepth ? &p->depthAttachmentView : &p->textureViews[t]);
        }
        // D24S8 첨부(깊이 첨부·고정 기능 resolve 결과·셰이더 resolve 결과)는 두 면짜리 뷰. 빌린 이미지도 이 패스가 뷰를 따로 만듦
        if(r == VK_SUCCESS && hasDepth && p->depthAspects != VK_IMAGE_ASPECT_DEPTH_BIT && !texTarget[DEPTH_T]) {
            for(uint32_t k = 0; k < 2 && r == VK_SUCCESS; ++k) {
                const Texture& tx = k == 0 ? p->depthAttachment() : p->depth;
                if(k == 1 && !depthResult) continue;
                VkImageViewCreateInfo vi{};
                vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image = static_cast<const TextureObject*>(tx.get())->image;
                vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vi.format = toVkFormat(dt.format);
                vi.subresourceRange = { p->depthAspects, 0, 1, 0, 1 };
                r = vkCreateImageView(ctx->device, &vi, nullptr, k == 0 ? &p->depthAttachmentView : &p->depthResultView);
            }
        }

        // 스텐실 보기(spec-38 GB④): 텍스처 타깃이면 그 텍스처의 것(층·밉 통째), 아니면 깊이 이미지(빌린 것 포함)의 것
        if(r == VK_SUCCESS && dt.stencilSampledAfter) {
            if(revived) p->stencil = revived->stencil;
            else if(texTarget[DEPTH_T]) p->stencil = dt.texture.stencil();
            else if(TextureObject* sv = createStencilView(p->depth)) p->stencil = Texture(sv);
            if(!p->stencil) r = VK_ERROR_OUT_OF_HOST_MEMORY;
        }

        // ---- 렌더 패스(의존성 없음, 처음·마지막 레이아웃은 첨부 레이아웃 — 넘김은 패스 밖 배리어)와 프레임버퍼 ----
        // 첨부 순서: 색 첨부(본체·이미지 0~c-1) · 고정 기능 색 결과(평균 resolve 첨부) · 깊이 첨부 · 고정 기능 깊이 결과.
        // MSAA 색 결과의 resolve 참조는 셰이더 resolve 면 UNUSED. 서브패스 하나짜리라 resolve 참조는 파이프라인용 호환 패스(RenderPassCache)와의
        // 호환에서 보지 않습니다(사양의 서브패스 하나 예외 — 깊이 resolve 포함).
        constexpr VkAttachmentLoadOp LOAD_OPS[] = { VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_DONT_CARE };
        constexpr VkAttachmentStoreOp STORE_OPS[] = { VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_DONT_CARE };
        static_assert(std::size(LOAD_OPS) == static_cast<size_t>(LoadOp::DONT_CARE) + 1, "LoadOp");
        static_assert(std::size(STORE_OPS) == static_cast<size_t>(StoreOp::DISCARD) + 1, "StoreOp");
        VkAttachmentDescription att[TargetLayout::MAX_COLOR_TARGETS * 2 + 2]{};
        VkImageView attachments[TargetLayout::MAX_COLOR_TARGETS * 2 + 2]{};
        VkAttachmentReference colorRefs[TargetLayout::MAX_COLOR_TARGETS]{};
        VkAttachmentReference resolveRefs[TargetLayout::MAX_COLOR_TARGETS]{};
        VkAttachmentReference depthRef{}, depthResolveRef{};
        uint32_t n = 0;
        if(r == VK_SUCCESS) {
            for(uint32_t k = 0; k < 2; ++k) {   // 0 = 색 첨부, 1 = 고정 기능 색 결과(MSAA 평균)
                for(uint32_t i = 0; i < colorCount; ++i) {
                    const bool result = k == 1;
                    if(result && !msaa) continue;
                    if(result && shaderColor[i]) {
                        resolveRefs[i] = { VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED };
                        continue;
                    }
                    const RenderPassCreationOptions::ColorTarget& c = o.color[i];
                    VkAttachmentDescription& a = att[n];
                    a.format = toVkFormat(c.format);
                    a.samples = result ? VK_SAMPLE_COUNT_1_BIT : static_cast<VkSampleCountFlagBits>(samples);
                    a.loadOp = result ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : LOAD_OPS[static_cast<size_t>(c.load)];
                    // MSAA 본체: 남기거나(keepSamples) 셰이더 resolve 가 패스 뒤에 읽으면 저장
                    a.storeOp = msaa && !result ? (c.keepSamples || shaderColor[i] ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE)
                        : STORE_OPS[static_cast<size_t>(c.store)];
                    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    attachments[n] = p->textureViews[i] ? p->textureViews[i]
                        : static_cast<const TextureObject*>((msaa && !result ? p->msaaColors[i] : p->colors[i]).get())->view;
                    (result ? resolveRefs[i] : colorRefs[i]) = { n, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                    ++n;
                }
            }
            if(hasDepth) {
                // MSAA 본체는 이 패스의 keepSamples(빌린 본체도 패스마다 따로 — 마지막으로 쓰는 패스는 버려도 됨)나 셰이더 resolve 면 저장
                const VkAttachmentStoreOp store = msaa ? (dt.keepSamples || shaderDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE)
                    : STORE_OPS[static_cast<size_t>(dt.store)];
                const bool stencil = hasStencil(dt.format);
                for(uint32_t k = 0; k < (fixedDepth ? 2u : 1u); ++k) {
                    VkAttachmentDescription& a = att[n];
                    a.format = toVkFormat(dt.format);
                    a.samples = k == 0 ? static_cast<VkSampleCountFlagBits>(samples) : VK_SAMPLE_COUNT_1_BIT;
                    a.loadOp = k == 0 ? LOAD_OPS[static_cast<size_t>(dt.load)] : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    a.storeOp = k == 0 ? store : VK_ATTACHMENT_STORE_OP_STORE;
                    a.stencilLoadOp = stencil ? a.loadOp : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    // 스텐실 읽기(spec-38 GB④)면 스텐실은 늘 저장(깊이 store 가 DISCARD 여도)
                    a.stencilStoreOp = stencil && k == 0 ? (dt.stencilSampledAfter ? VK_ATTACHMENT_STORE_OP_STORE : store) : VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                    const Texture& tx = k == 0 ? p->depthAttachment() : p->depth;
                    const VkImageView twoAspects = k == 0 ? p->depthAttachmentView : p->depthResultView;
                    attachments[n] = twoAspects ? twoAspects : static_cast<const TextureObject*>(tx.get())->view;
                    (k == 0 ? depthRef : depthResolveRef) = { n, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
                    if(k == 0) p->depthAttachmentIndex = n;
                    ++n;
                }
            }
            p->attachmentCount = n;
            VkSubpassDescription sub{};
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount = colorCount;
            sub.pColorAttachments = colorRefs;
            sub.pResolveAttachments = msaa && colorCount ? resolveRefs : nullptr;
            sub.pDepthStencilAttachment = hasDepth ? &depthRef : nullptr;
            if(!fixedDepth) {
                VkRenderPassCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
                info.attachmentCount = n;
                info.pAttachments = att;
                info.subpassCount = 1;
                info.pSubpasses = &sub;
                r = vkCreateRenderPass(ctx->device, &info, nullptr, &p->pass);
            }
            else {
                // 고정 기능 깊이 resolve: 같은 기술을 renderpass2 꼴로 옮기고 서브패스에 깊이 resolve 를 붙임
                VkAttachmentDescription2 att2[TargetLayout::MAX_COLOR_TARGETS * 2 + 2]{};
                for(uint32_t a = 0; a < n; ++a) {
                    att2[a].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
                    att2[a].format = att[a].format;
                    att2[a].samples = att[a].samples;
                    att2[a].loadOp = att[a].loadOp;
                    att2[a].storeOp = att[a].storeOp;
                    att2[a].stencilLoadOp = att[a].stencilLoadOp;
                    att2[a].stencilStoreOp = att[a].stencilStoreOp;
                    att2[a].initialLayout = att[a].initialLayout;
                    att2[a].finalLayout = att[a].finalLayout;
                }
                VkAttachmentReference2 color2[TargetLayout::MAX_COLOR_TARGETS]{}, resolve2[TargetLayout::MAX_COLOR_TARGETS]{}, depth2{}, depthResolve2{};
                for(uint32_t i = 0; i < colorCount; ++i) {
                    color2[i] = { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, colorRefs[i].attachment, colorRefs[i].layout, VK_IMAGE_ASPECT_COLOR_BIT };
                    resolve2[i] = { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, resolveRefs[i].attachment, resolveRefs[i].layout, VK_IMAGE_ASPECT_COLOR_BIT };
                }
                depth2 = { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, depthRef.attachment, depthRef.layout, p->depthAspects };
                depthResolve2 = { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, depthResolveRef.attachment, depthResolveRef.layout, p->depthAspects };
                // 역 Z: 가장 가까움 = 최대, 가장 멂 = 최소
                VkSubpassDescriptionDepthStencilResolve dsr{ VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE };
                dsr.depthResolveMode = dt.resolve == DepthResolve::NEAREST ? VK_RESOLVE_MODE_MAX_BIT
                    : dt.resolve == DepthResolve::FARTHEST ? VK_RESOLVE_MODE_MIN_BIT : VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
                dsr.stencilResolveMode = stencilResolve;
                dsr.pDepthStencilResolveAttachment = &depthResolve2;
                VkSubpassDescription2 sub2{ VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2 };
                sub2.pNext = &dsr;
                sub2.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                sub2.colorAttachmentCount = colorCount;
                sub2.pColorAttachments = color2;
                sub2.pResolveAttachments = colorCount ? resolve2 : nullptr;
                sub2.pDepthStencilAttachment = &depth2;
                VkRenderPassCreateInfo2 info2{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2 };
                info2.attachmentCount = n;
                info2.pAttachments = att2;
                info2.subpassCount = 1;
                info2.pSubpasses = &sub2;
                r = ctx->resolve.createRenderPass2(ctx->device, &info2, nullptr, &p->pass);
            }
        }
        if(r == VK_SUCCESS) {
            VkFramebufferCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fi.renderPass = p->pass;
            fi.attachmentCount = n;
            fi.pAttachments = attachments;
            fi.width = o.width;
            fi.height = o.height;
            fi.layers = 1;
            r = vkCreateFramebuffer(ctx->device, &fi, nullptr, &p->framebuffer);
        }
        // ---- 셰이더 resolve(spec-04q G9b): 대상마다 (결과 포맷, 종류) 파이프라인, 결과 하나짜리 프레임버퍼, 본체를 읽는 세트 ----
        if(r == VK_SUCCESS && msaa) {
            for(uint32_t t = 0; t <= DEPTH_T; ++t) {
                const bool isDepth = t == DEPTH_T;
                if(isDepth ? !shaderDepth : t >= colorCount || !shaderColor[t]) continue;
                RenderPassObject::ShaderResolve& sr = p->shaderResolves[p->shaderResolveCount++];
                sr.target = t;
                sr.kind = !isDepth ? ResolveKit::COLOR_SAMPLE_ZERO : dt.resolve == DepthResolve::NEAREST ? ResolveKit::DEPTH_NEAREST
                    : dt.resolve == DepthResolve::FARTHEST ? ResolveKit::DEPTH_FARTHEST : ResolveKit::DEPTH_SAMPLE_ZERO;
            }
        }
        if(r == VK_SUCCESS && p->shaderResolveCount) {
            VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, p->shaderResolveCount };
            VkDescriptorPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pi.maxSets = p->shaderResolveCount;
            pi.poolSizeCount = 1;
            pi.pPoolSizes = &ps;
            r = vkCreateDescriptorPool(ctx->device, &pi, nullptr, &p->resolvePool);
            for(uint32_t i = 0; i < p->shaderResolveCount && r == VK_SUCCESS; ++i) {
                RenderPassObject::ShaderResolve& sr = p->shaderResolves[i];
                const bool isDepth = sr.target == DEPTH_T;
                const auto result = static_cast<const TextureObject*>((isDepth ? p->depth : p->colors[sr.target]).get());
                const auto body = static_cast<const TextureObject*>((isDepth ? p->msaaDepth : p->msaaColors[sr.target]).get());
                const ResolveKit::Entry* e = ctx->resolve.get(ctx->device, result->format, sr.kind, &r);
                if(!e) break;
                sr.pass = e->pass;
                sr.pipeline = e->pipeline;
                const VkImageView view = isDepth && p->depthResultView ? p->depthResultView : result->view;
                VkFramebufferCreateInfo fi{};
                fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                fi.renderPass = e->pass;
                fi.attachmentCount = 1;
                fi.pAttachments = &view;
                fi.width = o.width;
                fi.height = o.height;
                fi.layers = 1;
                r = vkCreateFramebuffer(ctx->device, &fi, nullptr, &sr.framebuffer);
                VkDescriptorSetAllocateInfo ai{};
                ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                ai.descriptorPool = p->resolvePool;
                ai.descriptorSetCount = 1;
                ai.pSetLayouts = &ctx->resolve.setLayout;
                if(r == VK_SUCCESS) r = vkAllocateDescriptorSets(ctx->device, &ai, &sr.set);
                if(r != VK_SUCCESS) break;
                const VkDescriptorImageInfo ii{ VK_NULL_HANDLE, body->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                VkWriteDescriptorSet w{};
                w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet = sr.set;
                w.descriptorCount = 1;
                w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                w.pImageInfo = &ii;
                vkUpdateDescriptorSets(ctx->device, 1, &w, 0, nullptr);
            }
        }
        // ---- sampledAfter 타깃(자기 이미지·결과)은 처음부터 셰이더 읽기 레이아웃으로(내용은 정해지지 않음). 노드가 아직 돌지 않았거나 선행
        //      연결이 빠져도 읽는 쪽의 레이아웃이 맞습니다. 빌린 이미지는 원본이 이미 했습니다. 업로드 명령 버퍼(묶음 안이면 묶음 끝)로 그래픽스
        //      큐에서 넘깁니다 — TQ 가 있으면 그 짝 획득 제출에 싣습니다(아무 큐도 쓴 적 없는 이미지라 계열 이전은 없음).
        //      되살린 텍스처는 reviveGraphicsObjects 가 이미 넘겼습니다 ----
        if(r == VK_SUCCESS && !revived) {
            VkImageMemoryBarrier inits[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            TextureObject* targets[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            uint32_t count = 0;
            for(uint32_t t = 0; t <= DEPTH_T; ++t) {
                const bool isDepth = t == DEPTH_T;
                if(isDepth ? !hasDepth || !(dt.sampledAfter || dt.stencilSampledAfter) : t >= colorCount || !o.color[t].sampledAfter) continue;
                if(!msaa && borrowed[t]) continue;
                if(texTarget[t]) continue;   // 텍스처 타깃은 만들 때부터 셰이더 읽기(createTexture)
                targets[count] =static_cast<TextureObject*>((isDepth ? p->depth : p->colors[t]).get());
                inits[count] = layoutTransitionBarrier(targets[count]->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    0, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                if(isDepth) inits[count].subresourceRange.aspectMask = p->depthAspects;
                targets[count]->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                ++count;
            }
            if(count) r = openUploadCmd();
            if(count && r == VK_SUCCESS) {
                UploadRecorder& u = ctx->upload;
                if(ctx->hasTransferQueue) u.acquireImages.insert(u.acquireImages.end(), inits, inits + count);
                else vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, count, inits);
                for(uint32_t i = 0; i < count; ++i) {
                    targets[i]->uploadSerial = UNSUBMITTED;
                    u.stamps.pushBack(targets[i]);
                }
                r = finishCreationUpload();
            }
        }
        if(r == VK_SUCCESS && !revived) {   // 되살린 텍스처는 표시가 그대로 남아 있음
            for(const Texture& b : borrowed) if(b) static_cast<TextureObject*>(const_cast<Texture&>(b).get())->shared = true;
        }
        if(r != VK_SUCCESS) {
            destroyRenderPassObject(p.release(), ctx->vma);
            failVk(r);
            return {};
        }
        p->releaseGpu = releaseRenderPassGpu;
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        RenderPass created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void RenderPass::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    uint32_t RenderPass::width() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return 0; }
        return p->options.width;
    }

    uint32_t RenderPass::height() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return 0; }
        return p->options.height;
    }

    TargetLayout RenderPass::targetLayout() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return TargetLayout{}; }
        return p->layout;
    }

    uint32_t RenderPass::rotationQuarters() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return 0; }
        return p->rotation;
    }

    // 화면·오프스크린 패스 모두 빌드된 백엔드의 규약입니다.
    ClipConvention RenderPass::clipConvention() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPass handle"); }
        return NATIVE_CLIP_CONVENTION;
    }

    Texture RenderPass::colorTarget(uint32_t i) const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || i >= p->colorCount || !(p->options.color[i].sampledAfter || p->options.color[i].texture)) return {};   // 텍스처 타깃(spec-38 GB①)은 늘
        return p->colors[i];
    }

    Texture RenderPass::depthTarget() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || !(p->options.depth.sampledAfter || p->options.depth.texture)) return {};
        return p->depth;
    }

    Texture RenderPass::stencilTarget() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || p->chain) return {};
        return p->stencil;   // stencilSampledAfter 가 아니면 빈 핸들
    }

    // ---- 원시 함수 ----
    // 세트는 bindSet 이 정해 두기만 하고 그리기 직전에 묶습니다. 지금 파이프라인이 선언한 자리만 묶으므로 파이프라인보다 먼저
    // 정해도 되고(씬이 공급 처음에 세트 0 을 넣는 경우), 갱신 가능 UBO 의 변형(사본 조합)도 그리기 때의 사본으로 고릅니다.
    // 상태 생략: 같은 파이프라인, 같은 VkDescriptorSet·동적 오프셋이 호환 레이아웃으로 묶여 있는 세트, 같은 정점·인스턴스·인덱스
    // 버퍼(사본)는 다시 묶지 않습니다. 파이프라인 레이아웃이 바뀌면 그 자리까지 호환(같은 push 크기·앞 세트 레이아웃들)이 아닌
    // 세트를 다시 묶고, 어떤 자리를 다시 묶으면 다른 레이아웃으로 묶였던 뒤 자리도 다시 묶습니다(사양의 "disturbed"를 넉넉히 따름).
    // 리소스에는 쓴 순간 이 제출의 번호를 찍습니다(세트는 묶은 리소스를 쥐므로 세트와 그 갱신 사본만).

    // 뷰포트·가위는 논리(회전 전) 좌표의 사각형으로 받고, 화면 패스가 프리로테이션 중이면 타깃 이미지 좌표로 돌려 넣습니다.
    // 이미지는 논리 화면을 시계 방향으로 rotation × 90° 돌린 것이라(W×H 논리, 홀수면 이미지는 H×W), 점 (px, py) 는
    //   1: (H − py, px)   2: (W − px, H − py)   3: (py, W − px)
    // 로 갑니다. 클립 공간에 같은 회전을 곱한 그림(rotationQuarters)과 짝이 맞습니다.

    void RenderPass::setViewport(float x, float y, float width, float height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_VIEWPORT); cap.realArg("x", x).realArg("y", y).realArg("width", width).realArg("height", height);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::setViewport outside recording"); return; }
        const float w = float(p->options.width), h = float(p->options.height);
        VkViewport vp{ x, y, width, height, 0.0f, 1.0f };
        switch(p->rotation) {
            case 1: vp = { h - (y + height), x, height, width, 0.0f, 1.0f }; break;
            case 2: vp = { w - (x + width), h - (y + height), width, height, 0.0f, 1.0f }; break;
            case 3: vp = { y, w - (x + width), height, width, 0.0f, 1.0f }; break;
            default: break;
        }
        vkCmdSetViewport(p->cmd, 0, 1, &vp);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_SCISSOR); cap.intArg("x", x).intArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::setScissor outside recording"); return; }
        const int32_t w = int32_t(p->options.width), h = int32_t(p->options.height);
        VkRect2D sc{ { x, y }, { width, height } };
        switch(p->rotation) {
            case 1: sc = { { h - (y + int32_t(height)), x }, { height, width } }; break;
            case 2: sc = { { w - (x + int32_t(width)), h - (y + int32_t(height)) }, { width, height } }; break;
            case 3: sc = { { y, w - (x + int32_t(width)) }, { height, width } }; break;
            default: break;
        }
        // Vulkan 은 가위 오프셋이 음수면 안 되므로 잘라 냄(논리 사각형이 화면 밖으로 나간 부분)
        if(sc.offset.x < 0) { sc.extent.width = uint32_t(yr::max<int64_t>(0, int64_t(sc.extent.width) + sc.offset.x)); sc.offset.x = 0; }
        if(sc.offset.y < 0) { sc.extent.height = uint32_t(yr::max<int64_t>(0, int64_t(sc.extent.height) + sc.offset.y)); sc.offset.y = 0; }
        vkCmdSetScissor(p->cmd, 0, 1, &sc);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::bindPipeline(const Pipeline& pipeline) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::bindPipeline outside recording"); return; }
        auto po = static_cast<const PipelineObject*>(pipeline.get());
        if(!po || !isCurrent(po)) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(po, "Pipeline");
            YR_DEBUG_ALERT("empty or stale Pipeline handle");
            p->pipeline = nullptr;
            return;
        }
        if(po->targets != p->layout) {   // 타깃 배치가 다른 파이프라인: 알리고 이후 그리기를 건너뜀
            YR_DEBUG_ALERT("pipeline target layout does not match the pass");
            p->pipeline = nullptr;
            return;
        }
        if(p->pipeline == po) {   // 같은 파이프라인은 생략
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;
        }
        vkCmdBindPipeline(p->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, po->pipeline);
        p->markUsed(const_cast<PipelineObject*>(po)->graphicsUse);
        p->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

#if YR_GPU_CAPTURE
    namespace {
        /// 묶은 세트의 내용(spec-65 FC2): 유니폼 칸의 바이트는 지금, 고른 텍스처·저장 버퍼는 노드 끝에 뜨게 적어 둠.
        void captureSet(detail::GpuCaptureCommand& cap, const SetObject* s, const uint32_t* dynamicIndices) {
            if(!cap.wantsContents()) return;
            for(const Texture& t : s->textures) cap.touch(t);
            for(const Texture& t : s->storageTextures) cap.touch(t);
            for(const StorageBuffer& b : s->storageBuffers) cap.touch(b);
            for(const StorageBuffer& b : s->dynamicStorageBuffers) cap.touch(b);
            const uint32_t fixedCount = static_cast<uint32_t>(s->uniformBuffers.size());
            for(uint32_t i = 0; i < fixedCount + s->dynamicUniformBuffers.size(); ++i) {
                const UniformBuffer& h = i < fixedCount ? s->uniformBuffers[i] : s->dynamicUniformBuffers[i - fixedCount];
                auto b = static_cast<const BufferObject*>(h.get());
                GpuCaptureResource r;
                detail::gpuCaptureDescribe(h, &r);
                GpuCaptureContent c;
                c.kind = GpuCaptureContentKind::UNIFORM;
                c.resource = &r;
                c.slot = i;
                c.element = i < fixedCount ? 0 : dynamicIndices[i - fixedCount];
                c.size = b->elementSize;
                const size_t at = size_t(b->elementStride) * c.element;
                if(b->shadow.size() < at + b->elementSize) c.missing = "a fixed buffer keeps no CPU copy";
                detail::gpuCaptureContentAdd(cap.at(), c, c.missing ? nullptr : b->shadow.data() + at);
            }
        }
    }
#endif

    void RenderPass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("RenderPass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !isCurrent(s)) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s, "ShaderResourceSet");
            YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle");
            p->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        // 동적 UBO·동적 저장 버퍼마다 칸 번호 하나(바인딩 순 = 동적 UBO 먼저, 각각 세트를 만들 때의 순서 — Vulkan 의 동적 오프셋 순서와 같음).
        // 칸 범위를 넘으면 알리고 이 바인딩을 버림(직전 것 유지)
        const uint32_t nu = static_cast<uint32_t>(s->dynamicUniformBuffers.size());
        const uint32_t n = nu + static_cast<uint32_t>(s->dynamicStorageBuffers.size());
        if(dynamicIndexCount != n || (n && !dynamicIndices)) {
            YR_DEBUG_ALERT("RenderPass::bindSet needs", n, "dynamic indices, got", dynamicIndexCount);
            return;
        }
        if(n > RenderPassObject::MAX_DYNAMIC_OFFSETS) { YR_DEBUG_ALERT("too many dynamic buffers in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.offsetCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(i < nu ? s->dynamicUniformBuffers[i].get() : s->dynamicStorageBuffers[i - nu].get());
            if(dynamicIndices[i] >= b->elementCount) {
                YR_DEBUG_ALERT("dynamic index", dynamicIndices[i], "out of range for a buffer of", b->elementCount, "elements");
                return;
            }
            w.offsets[i] = dynamicIndices[i] * b->elementStride;
        }
        p->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, dynamicIndices); cap.sent();)
    }

    // 자원 표(spec-34 IBc): 표는 SetObject 라 그리기의 세트 길(레이아웃 대조·지금 사본·피드백 검사·번호 찍기)을 그대로 탐.
    void RenderPass::bindTable(uint32_t slot, const TextureTable& table) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_TABLE); cap.uintArg("slot", slot).resourceArg("table", table);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::bindTable outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("RenderPass::bindTable slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(table.get());
        if(!s || !isCurrent(s) || !s->table) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s && !isCurrent(s) ? s : nullptr, "TextureTable");
            YR_DEBUG_ALERT("empty or stale TextureTable handle");
            p->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        RenderPassObject::WantedSet w;
        w.set = s;
        p->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, nullptr); cap.sent();)
    }

    void RenderPass::push(const void* data, uint32_t size, uint32_t offset) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::PUSH); cap.uintArg("offset", offset).bytesArg("data", data, size);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::push outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::push without a (matching) pipeline"); return; }
        const LayoutCache::PipelineLayoutEntry* l = p->pipeline->layout;
        // Vulkan 은 오프셋·크기가 4 의 배수여야 합니다
        if(!data || size == 0 || offset % 4 || size % 4 || offset > l->pushSize || size > l->pushSize - offset) {
            YR_DEBUG_ALERT("RenderPass::push range", offset, "+", size, "does not fit the pipeline's push size", l->pushSize, "(or not 4-byte aligned)");
            return;
        }
        vkCmdPushConstants(p->cmd, l->layout, l->stages, offset, size, data);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::draw(const Mesh* mesh, uint32_t first, uint32_t count, const Mesh* instances, uint32_t firstInstance, uint32_t instanceCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.uintArg("first", first).uintArg("count", count).uintArg("firstInstance", firstInstance).uintArg("instanceCount", instanceCount);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::draw outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::draw without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
        BufferObject* m = nullptr;
        BufferObject* inst = nullptr;
        if(mesh && !(m = liveBuffer(mesh->get()))) return;
        if(instances && !(inst = liveBuffer(instances->get()))) return;
        if((m && m->vertexStride == 0) || (inst && inst->vertexStride == 0)) { YR_DEBUG_ALERT("RenderPass::draw got a buffer that is not a mesh"); return; }
        if(po->vertexStride && !m) { YR_DEBUG_ALERT("the pipeline reads vertices but the mesh is null"); return; }
        if(m && po->vertexStride && m->vertexStride != po->vertexStride) {
            YR_DEBUG_ALERT("mesh vertex stride", m->vertexStride, "differs from the pipeline's", po->vertexStride);
            return;
        }
        if(po->instanceStride && !inst) { YR_DEBUG_ALERT("the pipeline reads instance data but the instance mesh is null"); return; }
        if(inst && !po->instanceStride) { YR_DEBUG_ALERT("instance mesh given but the pipeline has no instance stream — is this a mistake?"); return; }
        if(inst && (inst->indexSize || inst->vertexStride != po->instanceStride)) {
            YR_DEBUG_ALERT("instance mesh must have no indices and the pipeline's instance stride", po->instanceStride);
            return;
        }

        // ---- 범위: count 0 은 메시 전체(first 부터), 인스턴스 메시가 있으면 instanceCount 0 은 그 전체 ----
        BufferCopy* mc = m ? &m->copies[m->fixed ? 0 : m->current] : nullptr;
        BufferCopy* ic = inst ? &inst->copies[inst->fixed ? 0 : inst->current] : nullptr;
        const bool indexed = m && m->indexSize;
        if(!m && count == 0) { YR_DEBUG_ALERT("RenderPass::draw with a null mesh and count 0 — is this a mistake?"); return; }
        if(m) {
            const uint32_t avail = indexed ? mc->indexCount : mc->vertexCount;
            if(count == 0) count = avail > first ? avail - first : 0;
            if(first > avail || count > avail - first) {
                YR_DEBUG_ALERT("draw range", first, "+", count, "exceeds the mesh's", avail, indexed ? "indices" : "vertices");
                return;
            }
        }
        if(inst) {
            const uint32_t avail = ic->vertexCount;
            if(instanceCount == 0) instanceCount = avail > firstInstance ? avail - firstInstance : 0;
            if(firstInstance > avail || instanceCount > avail - firstInstance) {
                YR_DEBUG_ALERT("instance range", firstInstance, "+", instanceCount, "exceeds the instance mesh's", avail);
                return;
            }
        }
        else if(instanceCount == 0) { YR_DEBUG_ALERT("RenderPass::draw with instanceCount 0 and no instance mesh — is this a mistake?"); return; }
        if(count == 0 || instanceCount == 0) return;   // 비어 있는 갱신 가능 메시: 그릴 것 없음

        // ---- 세트: 파이프라인이 선언한 자리마다(빈 레이아웃 자리는 선언 안 한 것) 정해 둔 세트를 묶음 ----
        const LayoutCache::PipelineLayoutEntry* l = po->layout;
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->sets[s]->bindingCount == 0) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout"); return; }
            VkDescriptorSet vs{};
            const VkResult r = w.set->current(&vs);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<int>(r));
                return;
            }
            RenderPassObject::BoundSet& b = p->bound[s];
            // 묶인 것이 그 자리까지 호환인 레이아웃(같은 객체이거나, push 크기·단계와 0~s 세트 레이아웃이 같음)으로 묶였는가
            bool compatible = b.layout == l;
            if(!compatible && b.layout && b.layout->pushSize == l->pushSize && b.layout->stages == l->stages && s < b.layout->setCount) {
                compatible = yr::equal(l->sets, l->sets + s + 1, b.layout->sets);
            }
            if(!compatible || b.set != vs || b.offsetCount != w.offsetCount
                || std::memcmp(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount) != 0) {
                // 이 패스의 타깃을 읽는 세트(피드백 루프)는 레이아웃이 맞지 않으므로 알리고 건너뜀. 묶을 때만 보면 됨(생략은 이미 본 것)
                for(const Texture& t : w.set->textures) {
                    bool own = p->depth && t.get() == p->depth.get();
                    for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = t.get() == p->colors[i].get();
                    if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                }
                vkCmdBindDescriptorSets(p->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, l->layout, s, 1, &vs, w.offsetCount, w.offsets);
                b.set = vs;
                b.layout = l;
                b.offsetCount = w.offsetCount;
                std::memcpy(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount);
                for(uint32_t k = s + 1; k < SHADER_SET_COUNT; ++k) {
                    if(p->bound[k].layout != l) p->bound[k].layout = nullptr;
                }
                // 앞 자리(k < s)도: Vulkan 은 레이아웃 l 로 s 를 묶을 때 l 과 k 까지 호환이 아닌 레이아웃으로 묶였던 앞 자리를 흐트러뜨림(disturbed).
                // 우리 기록만 남으면 다음에 같은 세트를 생략해 버리므로(세트 0 을 쓰는 그리기 → 세트 0 이 빈 그리기 → 다시 앞의 것) 지움.
                for(uint32_t k = 0; k < s; ++k) {
                    const LayoutCache::PipelineLayoutEntry* bl = p->bound[k].layout;
                    if(!bl || bl == l) continue;
                    const bool same = bl->pushSize == l->pushSize && bl->stages == l->stages && k < bl->setCount && yr::equal(l->sets, l->sets + k + 1, bl->sets);
                    if(!same) p->bound[k].layout = nullptr;
                }
            }
            p->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) p->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* a : w.set->accelObjects) p->markUsed(a->graphicsUse);
        }

        // ---- 버퍼: 같은 사본이면 생략. 쓴 버퍼와 사본에 번호를 찍음 ----
        const VkDeviceSize zero = 0;
        if(m) {
            if(mc->buffer != p->boundVertex) {
                vkCmdBindVertexBuffers(p->cmd, 0, 1, &mc->buffer, &zero);
                p->boundVertex = mc->buffer;
            }
            if(indexed && mc->buffer != p->boundIndex) {
                vkCmdBindIndexBuffer(p->cmd, mc->buffer, m->indexOffset, m->indexSize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
                p->boundIndex = mc->buffer;
            }
            p->markUsed(m->graphicsUse);
            p->markUsed(mc->graphicsUse);
        }
        if(inst) {
            if(ic->buffer != p->boundInstance) {
                vkCmdBindVertexBuffers(p->cmd, 1, 1, &ic->buffer, &zero);
                p->boundInstance = ic->buffer;
            }
            p->markUsed(inst->graphicsUse);
            p->markUsed(ic->graphicsUse);
        }
        YR_CAPTURE(if(!cap.uintArg("count", count).uintArg("instanceCount", instanceCount).drawn()) return;)
        if(indexed) vkCmdDrawIndexed(p->cmd, count, instanceCount, first, 0, firstInstance);
        else vkCmdDraw(p->cmd, count, instanceCount, first, firstInstance);
    }

    void RenderPass::drawIndirect(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, uint32_t drawCount, uint32_t stride, const Mesh* instances) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).uintArg("drawCount", drawCount).uintArg("stride", stride);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::drawIndirect outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirect without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;

        // ---- 메시: draw 와 같은 대조 ----
        BufferObject* m = nullptr;
        BufferObject* inst = nullptr;
        if(mesh && !(m = liveBuffer(mesh->get()))) return;
        if(instances && !(inst = liveBuffer(instances->get()))) return;
        if((m && m->vertexStride == 0) || (inst && inst->vertexStride == 0)) { YR_DEBUG_ALERT("RenderPass::drawIndirect got a buffer that is not a mesh"); return; }
        if(po->vertexStride && !m) { YR_DEBUG_ALERT("the pipeline reads vertices but the mesh is null"); return; }
        if(m && po->vertexStride && m->vertexStride != po->vertexStride) {
            YR_DEBUG_ALERT("mesh vertex stride", m->vertexStride, "differs from the pipeline's", po->vertexStride);
            return;
        }
        if(po->instanceStride && !inst) { YR_DEBUG_ALERT("the pipeline reads instance data but the instance mesh is null"); return; }
        if(inst && !po->instanceStride) { YR_DEBUG_ALERT("instance mesh given but the pipeline has no instance stream — is this a mistake?"); return; }
        if(inst && (inst->indexSize || inst->vertexStride != po->instanceStride)) {
            YR_DEBUG_ALERT("instance mesh must have no indices and the pipeline's instance stride", po->instanceStride);
            return;
        }

        // ---- 인자: 간접 용도 저장 버퍼, 4 바이트 정렬, 읽을 범위가 버퍼 안(값은 보지 않음) ----
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirect: args is not an indirect storage buffer"); return; }
        const bool indexed = m && m->indexSize;
        const uint32_t argSize = indexed ? uint32_t(sizeof(DrawIndexedIndirectArgs)) : uint32_t(sizeof(DrawIndirectArgs));
        if(stride == 0) stride = argSize;
        if(drawCount == 0) return;
        if(drawCount > ctx->gfxLimits.maxDrawIndirectCount) {
            YR_DEBUG_ALERT("RenderPass::drawIndirect: drawCount", drawCount, "exceeds the device limit", ctx->gfxLimits.maxDrawIndirectCount);
            return;
        }
        if(offset % 4 || stride % 4 || stride < argSize || offset > a->size || a->size - offset < VkDeviceSize(stride) * (drawCount - 1) + argSize) {
            YR_DEBUG_ALERT("RenderPass::drawIndirect: args range", offset, "+", drawCount, "x", stride, "does not fit the buffer of", uint64_t(a->size),
                "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: draw 와 같음 ----
        const LayoutCache::PipelineLayoutEntry* l = po->layout;
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->sets[s]->bindingCount == 0) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout"); return; }
            VkDescriptorSet vs{};
            const VkResult r = w.set->current(&vs);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<int>(r));
                return;
            }
            RenderPassObject::BoundSet& b = p->bound[s];
            bool compatible = b.layout == l;
            if(!compatible && b.layout && b.layout->pushSize == l->pushSize && b.layout->stages == l->stages && s < b.layout->setCount) {
                compatible = yr::equal(l->sets, l->sets + s + 1, b.layout->sets);
            }
            if(!compatible || b.set != vs || b.offsetCount != w.offsetCount
                || std::memcmp(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount) != 0) {
                for(const Texture& t : w.set->textures) {
                    bool own = p->depth && t.get() == p->depth.get();
                    for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = t.get() == p->colors[i].get();
                    if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                }
                vkCmdBindDescriptorSets(p->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, l->layout, s, 1, &vs, w.offsetCount, w.offsets);
                b.set = vs;
                b.layout = l;
                b.offsetCount = w.offsetCount;
                std::memcpy(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount);
                for(uint32_t k = s + 1; k < SHADER_SET_COUNT; ++k) {
                    if(p->bound[k].layout != l) p->bound[k].layout = nullptr;
                }
            }
            p->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) p->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* ao : w.set->accelObjects) p->markUsed(ao->graphicsUse);
        }

        // ---- 버퍼: draw 와 같음 + 인자 버퍼(갱신 가능이면 지금 사본) ----
        const VkDeviceSize zero = 0;
        if(m) {
            BufferCopy* mc = &m->copies[m->fixed ? 0 : m->current];
            if(mc->buffer != p->boundVertex) {
                vkCmdBindVertexBuffers(p->cmd, 0, 1, &mc->buffer, &zero);
                p->boundVertex = mc->buffer;
            }
            if(indexed && mc->buffer != p->boundIndex) {
                vkCmdBindIndexBuffer(p->cmd, mc->buffer, m->indexOffset, m->indexSize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
                p->boundIndex = mc->buffer;
            }
            p->markUsed(m->graphicsUse);
            p->markUsed(mc->graphicsUse);
        }
        if(inst) {
            BufferCopy* ic = &inst->copies[inst->fixed ? 0 : inst->current];
            if(ic->buffer != p->boundInstance) {
                vkCmdBindVertexBuffers(p->cmd, 1, 1, &ic->buffer, &zero);
                p->boundInstance = ic->buffer;
            }
            p->markUsed(inst->graphicsUse);
            p->markUsed(ic->graphicsUse);
        }
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        p->markUsed(a->graphicsUse);
        p->markUsed(ac.graphicsUse);
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); if(!cap.drawn()) return;)
        // 다중이 없으면 하나씩(결과 같음)
        if(ctx->features.multiDrawIndirect) {
            if(indexed) vkCmdDrawIndexedIndirect(p->cmd, ac.buffer, offset, drawCount, stride);
            else vkCmdDrawIndirect(p->cmd, ac.buffer, offset, drawCount, stride);
        }
        else {
            for(uint32_t i = 0; i < drawCount; ++i) {
                const VkDeviceSize at = offset + VkDeviceSize(stride) * i;
                if(indexed) vkCmdDrawIndexedIndirect(p->cmd, ac.buffer, at, 1, stride);
                else vkCmdDrawIndirect(p->cmd, ac.buffer, at, 1, stride);
            }
        }
    }

    // 개수 버퍼 간접 그리기(spec-34 IBb): drawIndirect 와 같은 기록 + vkCmdDraw(Indexed)IndirectCount. 1.2 drawIndirectCount 가 없으면
    // count 를 보지 않고 maxDrawCount 개(다중 또는 하나씩) — 안 쓴 칸 0 은 쓰는 쪽 규약.
    void RenderPass::drawIndirectCount(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, const StorageBuffer& count, uint32_t countOffset,
                                       uint32_t maxDrawCount, uint32_t stride, const Mesh* instances) {
        const uint32_t drawCount = maxDrawCount;
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT_COUNT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).resourceArg("count", count).uintArg("countOffset", countOffset).uintArg("maxDrawCount", maxDrawCount).uintArg("stride", stride);)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;

        // ---- 메시: draw 와 같은 대조 ----
        BufferObject* m = nullptr;
        BufferObject* inst = nullptr;
        if(mesh && !(m = liveBuffer(mesh->get()))) return;
        if(instances && !(inst = liveBuffer(instances->get()))) return;
        if((m && m->vertexStride == 0) || (inst && inst->vertexStride == 0)) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount got a buffer that is not a mesh"); return; }
        if(po->vertexStride && !m) { YR_DEBUG_ALERT("the pipeline reads vertices but the mesh is null"); return; }
        if(m && po->vertexStride && m->vertexStride != po->vertexStride) {
            YR_DEBUG_ALERT("mesh vertex stride", m->vertexStride, "differs from the pipeline's", po->vertexStride);
            return;
        }
        if(po->instanceStride && !inst) { YR_DEBUG_ALERT("the pipeline reads instance data but the instance mesh is null"); return; }
        if(inst && !po->instanceStride) { YR_DEBUG_ALERT("instance mesh given but the pipeline has no instance stream — is this a mistake?"); return; }
        if(inst && (inst->indexSize || inst->vertexStride != po->instanceStride)) {
            YR_DEBUG_ALERT("instance mesh must have no indices and the pipeline's instance stride", po->instanceStride);
            return;
        }

        // ---- 인자: 간접 용도 저장 버퍼, 4 바이트 정렬, 읽을 범위가 버퍼 안(값은 보지 않음) ----
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount: args is not an indirect storage buffer"); return; }
        const bool indexed = m && m->indexSize;
        const uint32_t argSize = indexed ? uint32_t(sizeof(DrawIndexedIndirectArgs)) : uint32_t(sizeof(DrawIndirectArgs));
        if(stride == 0) stride = argSize;
        if(drawCount == 0) return;
        if(drawCount > ctx->gfxLimits.maxDrawIndirectCount) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: drawCount", drawCount, "exceeds the device limit", ctx->gfxLimits.maxDrawIndirectCount);
            return;
        }
        if(offset % 4 || stride % 4 || stride < argSize || offset > a->size || a->size - offset < VkDeviceSize(stride) * (drawCount - 1) + argSize) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: args range", offset, "+", drawCount, "x", stride, "does not fit the buffer of", uint64_t(a->size),
                "bytes (or not 4-byte aligned)");
            return;
        }
        BufferObject* cb = liveBuffer(count.get());
        if(!cb) return;
        if(!cb->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count is not an indirect storage buffer"); return; }
        if(countOffset % 4 || countOffset > cb->size || cb->size - countOffset < 4) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count offset", countOffset, "does not fit the buffer of", uint64_t(cb->size), "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: draw 와 같음 ----
        const LayoutCache::PipelineLayoutEntry* l = po->layout;
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->sets[s]->bindingCount == 0) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout"); return; }
            VkDescriptorSet vs{};
            const VkResult r = w.set->current(&vs);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<int>(r));
                return;
            }
            RenderPassObject::BoundSet& b = p->bound[s];
            bool compatible = b.layout == l;
            if(!compatible && b.layout && b.layout->pushSize == l->pushSize && b.layout->stages == l->stages && s < b.layout->setCount) {
                compatible = yr::equal(l->sets, l->sets + s + 1, b.layout->sets);
            }
            if(!compatible || b.set != vs || b.offsetCount != w.offsetCount
                || std::memcmp(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount) != 0) {
                for(const Texture& t : w.set->textures) {
                    bool own = p->depth && t.get() == p->depth.get();
                    for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = t.get() == p->colors[i].get();
                    if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                }
                vkCmdBindDescriptorSets(p->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, l->layout, s, 1, &vs, w.offsetCount, w.offsets);
                b.set = vs;
                b.layout = l;
                b.offsetCount = w.offsetCount;
                std::memcpy(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount);
                for(uint32_t k = s + 1; k < SHADER_SET_COUNT; ++k) {
                    if(p->bound[k].layout != l) p->bound[k].layout = nullptr;
                }
            }
            p->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) p->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* ao : w.set->accelObjects) p->markUsed(ao->graphicsUse);
        }

        // ---- 버퍼: draw 와 같음 + 인자 버퍼(갱신 가능이면 지금 사본) ----
        const VkDeviceSize zero = 0;
        if(m) {
            BufferCopy* mc = &m->copies[m->fixed ? 0 : m->current];
            if(mc->buffer != p->boundVertex) {
                vkCmdBindVertexBuffers(p->cmd, 0, 1, &mc->buffer, &zero);
                p->boundVertex = mc->buffer;
            }
            if(indexed && mc->buffer != p->boundIndex) {
                vkCmdBindIndexBuffer(p->cmd, mc->buffer, m->indexOffset, m->indexSize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
                p->boundIndex = mc->buffer;
            }
            p->markUsed(m->graphicsUse);
            p->markUsed(mc->graphicsUse);
        }
        if(inst) {
            BufferCopy* ic = &inst->copies[inst->fixed ? 0 : inst->current];
            if(ic->buffer != p->boundInstance) {
                vkCmdBindVertexBuffers(p->cmd, 1, 1, &ic->buffer, &zero);
                p->boundInstance = ic->buffer;
            }
            p->markUsed(inst->graphicsUse);
            p->markUsed(ic->graphicsUse);
        }
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        p->markUsed(a->graphicsUse);
        p->markUsed(ac.graphicsUse);
        BufferCopy& cc = cb->copies[cb->fixed ? 0 : cb->current];
        p->markUsed(cb->graphicsUse);
        p->markUsed(cc.graphicsUse);
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); cap.indirect(count, countOffset, 4); if(!cap.drawn()) return;)
        if(ctx->features.drawIndirectCount) {
            if(indexed) ctx->cmdDrawIndexedIndirectCount(p->cmd, ac.buffer, offset, cc.buffer, countOffset, maxDrawCount, stride);
            else ctx->cmdDrawIndirectCount(p->cmd, ac.buffer, offset, cc.buffer, countOffset, maxDrawCount, stride);
        }
        else if(ctx->features.multiDrawIndirect) {   // 개수가 없으면 늘 최대 수
            if(indexed) vkCmdDrawIndexedIndirect(p->cmd, ac.buffer, offset, drawCount, stride);
            else vkCmdDrawIndirect(p->cmd, ac.buffer, offset, drawCount, stride);
        }
        else {
            for(uint32_t i = 0; i < drawCount; ++i) {
                const VkDeviceSize at = offset + VkDeviceSize(stride) * i;
                if(indexed) vkCmdDrawIndexedIndirect(p->cmd, ac.buffer, at, 1, stride);
                else vkCmdDrawIndirect(p->cmd, ac.buffer, at, 1, stride);
            }
        }
    }

#if YR_GPU_PROFILE
    void RenderPass::beginGpuScope(const char* name) {
        auto rp = static_cast<RenderPassObject*>(get());
        if(!rp || !rp->cmd) return;
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t scope = gp && gp->scopeBegin && rp->profileNode != GPU_PROFILE_NONE ? gp->scopeBegin(rp->cmd, rp->profileNode, name) : GPU_PROFILE_NONE;
        if(rp->profileDepth < RenderPassObject::MAX_PROFILE_DEPTH) rp->profileScopes[rp->profileDepth] = scope;
        ++rp->profileDepth;   // 넘친 구간도 세어 짝을 맞춤(자국은 없음)
    }

    void RenderPass::endGpuScope() {
        auto rp = static_cast<RenderPassObject*>(get());
        if(!rp || !rp->cmd || rp->profileDepth == 0) return;
        --rp->profileDepth;
        if(rp->profileDepth >= RenderPassObject::MAX_PROFILE_DEPTH) return;
        const uint32_t scope = rp->profileScopes[rp->profileDepth];
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        if(gp && gp->scopeEnd && scope != GPU_PROFILE_NONE) gp->scopeEnd(rp->cmd, rp->profileNode, scope);
    }
#endif

    void RenderPass::record(const DrawItem& item) {
        auto p = static_cast<RenderPassObject*>(get());
        if(!p || !p->cmd) { YR_DEBUG_ALERT("RenderPass::record outside recording"); return; }
        if(item.hook) {
            item.hook(*this, item.hookUser);
            return;
        }
        if(!item.pipeline) { YR_DEBUG_ALERT("DrawItem without a pipeline — is this a mistake?"); return; }
        // 동적 칸 번호는 주어진 세트들의 것을 세트 번호 순으로 이어 붙인 것. 개수가 맞지 않으면 알리고 이 요소를 건너뜀
        uint32_t need = 0;
        for(const ShaderResourceSet* set : item.sets) {
            if(!set) continue;
            auto s = static_cast<const SetObject*>(set->get());
            if(!s || !isCurrent(s)) {
                detail::logStaleHandle(s, "ShaderResourceSet");
                YR_DEBUG_ALERT("DrawItem has an empty or stale set");
                return;
            }
            need += static_cast<uint32_t>(s->dynamicUniformBuffers.size() + s->dynamicStorageBuffers.size());
        }
        if(need != item.dynamicIndexCount || (need && !item.dynamicIndices)) {
            YR_DEBUG_ALERT("DrawItem needs", need, "dynamic indices, got", item.dynamicIndexCount);
            return;
        }
        bindPipeline(*item.pipeline);
        if(!p->pipeline) return;   // bindPipeline 이 알림
        uint32_t used = 0;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!item.sets[s]) continue;
            auto so = static_cast<const SetObject*>(item.sets[s]->get());
            const uint32_t n = static_cast<uint32_t>(so->dynamicUniformBuffers.size() + so->dynamicStorageBuffers.size());
            bindSet(s, *item.sets[s], n ? item.dynamicIndices + used : nullptr, n);
            used += n;
        }
        if(item.push) push(item.push, item.pushSize, 0);
        draw(item.mesh, item.first, item.count, item.instances, item.firstInstance, item.instanceCount);
    }

    // =====================================================================
    // 복사·읽기 (spec-04n G8a)
    // =====================================================================
    //
    // 받는 쪽(CopyTarget)
    //   BUFFER : GPU 전용 메모리의 버퍼(전송 받기·보내기). 텍셀은 행 패딩 없이 꽉 채웁니다(bufferRowLength 0). D24S8 의 깊이 면은
    //            32비트 칸의 아래 24비트(위 8비트는 정해지지 않음), D32F 는 float 그대로입니다(사양 Copying Data Between Buffers and Images).
    //   TEXTURE: 원본과 같은 포맷의 샘플링 이미지(깊이면 깊이 이미지, 뷰는 깊이 면). 복사 사이에는 늘 SHADER_READ_ONLY 입니다.
    //   AUTO   : Vulkan 은 색·깊이 모두 버퍼로 직접 복사되므로 늘 BUFFER 입니다.
    // 복사 기록(TransferRecording)
    //   시작에 전역 배리어 하나(앞선 첨부·셰이더·전송 쓰기 → 전송 단계). 복사마다 앞 배리어로 원본을 TRANSFER_SRC·받는 쪽을 TRANSFER_DST 로
    //   넘기고(앞 복사의 쓰기 → 이 복사도 함께), 뒤 배리어로 되돌립니다. 뒤 배리어의 둘째 범위가 정점 입력·셰이더·첨부·전송이라 뒤 노드의
    //   읽기(받은 것)와 쓰기(원본을 덮어씀)가 모두 이 복사 뒤에 옵니다 — 컴퓨트 노드의 시작 배리어는 전송 단계를 기다리지 않으므로 여기서 맞춥니다.
    //   원본의 레이아웃은 되돌리므로 타깃의 레이아웃 추적(TextureObject::layout)이 바뀌지 않습니다(UNDEFINED 였으면 TRANSFER_SRC 로 남김).
    // 읽기
    //   요청 때 원본 → 중간 버퍼(CPU 가 읽는 메모리, 링으로 다시 씀) 복사를 그래픽스 큐에 바로 냅니다. 직렬 노드가 기록 중이면 그 제출 앞에
    //   싣습니다. 그 번호가 끝나면 펌프(detail::pollReadbacks)가 콜백을 부릅니다.

    namespace {
        struct CopyTargetObject : VulkanObject {
            enum class Source : uint32_t { COLOR, DEPTH, TEXTURE, BUFFER };
            Source source = Source::COLOR;
            CopyTargetKind kind = CopyTargetKind::BUFFER;
            TextureFormat format = TextureFormat::NONE;
            uint32_t width = 0, height = 0;
            uint32_t mip = 0;                 // 저장 텍스처 원본의 밉(createCopyTarget, spec-04r G10b)
            VkDeviceSize size = 0;            // BUFFER 의 바이트 수
            VkImageAspectFlags aspects = 0;   // TEXTURE 의 배리어 면(D24S8 이면 깊이 + 스텐실)
            VkBuffer buffer{};
            VmaAllocation alloc{};
            Texture texture;

            /// 필드를 채운 뒤 GPU 쪽을 만듭니다. TEXTURE 는 처음부터 SHADER_READ_ONLY 로 넘기고(createRenderPass 의 sampledAfter 와 같은 꼴),
            /// 만든 텍스처 객체를 *made 로 돌려줍니다(핸들은 Graphics 가 씌움 — 생성자가 friend 전용).
            VkResult allocate(TextureObject** made) {
                if(kind == CopyTargetKind::BUFFER) {
                    return createVkBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, &buffer, &alloc, nullptr);
                }
                const bool depth = isDepthFormat(format);
                aspects = depth ? (hasStencil(format) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT))
                    : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT);
                auto t = makeUnique<TextureObject>();
                t->format = toVkFormat(format);
                t->engineFormat = format;
                t->width = width;
                t->height = height;
                t->destroy = destroyTexture;
                VkImageCreateInfo ii{};
                ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ii.imageType = VK_IMAGE_TYPE_2D;
                ii.format = t->format;
                ii.extent = { width, height, 1 };
                ii.mipLevels = 1;
                ii.arrayLayers = 1;
                ii.samples = VK_SAMPLE_COUNT_1_BIT;
                ii.tiling = VK_IMAGE_TILING_OPTIMAL;
                ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                VmaAllocationCreateInfo ai{};
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                VkResult r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
                if(r == VK_SUCCESS) {
                    VkImageViewCreateInfo vi{};
                    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                    vi.image = t->image;
                    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                    vi.format = t->format;
                    vi.subresourceRange = { depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1 };
                    r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
                }
                if(r == VK_SUCCESS) {
                    t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    if(!t->defaultSampler) r = VK_ERROR_OUT_OF_HOST_MEMORY;
                }
                if(r == VK_SUCCESS) r = openUploadCmd();
                if(r != VK_SUCCESS) {
                    destroyTexture(t.release(), ctx->vma);
                    return r;
                }
                VkImageMemoryBarrier init = layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    0, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                init.subresourceRange.aspectMask = aspects;
                UploadRecorder& u = ctx->upload;
                if(ctx->hasTransferQueue) u.acquireImages.pushBack(init);   // 아무 큐도 쓴 적 없는 이미지라 계열 이전은 없음
                else vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                    | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &init);
                t->uploadSerial = UNSUBMITTED;
                u.stamps.pushBack(t.get());
                r = finishCreationUpload();
                if(r != VK_SUCCESS) {   // 실행되지 않음(번호 0)
                    destroyTexture(t.release(), ctx->vma);
                    return r;
                }
                t->releaseGpu = releaseTextureGpu;
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                *made = t.release();
                return VK_SUCCESS;
            }
        };

        void destroyCopyTarget(VulkanObject* o, VmaAllocator vma) {
            auto c = static_cast<CopyTargetObject*>(o);
            if(vma && c->buffer) vmaDestroyBuffer(vma, c->buffer, c->alloc);
            delete c;   // 텍스처의 참조도 여기서 놓임
        }

        void releaseCopyTargetGpu(VulkanObject* o, VmaAllocator vma) {
            auto c = static_cast<CopyTargetObject*>(o);
            if(c->buffer) vmaDestroyBuffer(vma, c->buffer, c->alloc);
            c->buffer = VK_NULL_HANDLE;
            c->alloc = VK_NULL_HANDLE;
        }

        /// 빈 핸들·옛 디바이스의 핸들이면 nullptr.
        CopyTargetObject* liveCopyTarget(detail::GfxObject* o) {
            auto c = static_cast<CopyTargetObject*>(o);
            return c && isCurrent(c) ? c : nullptr;
        }

        /// 뒤 배리어의 둘째 범위: 받은 것을 읽거나 원본을 덮어쓸 수 있는 모든 단계(정점 입력·셰이더·첨부·전송).
        constexpr VkPipelineStageFlags AFTER_COPY_STAGES = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
            | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        constexpr VkAccessFlags AFTER_COPY_ACCESS = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT
            | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
            | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;

        /// 복사를 기록하는 동안의 상태. 복사 노드·패스 노드의 일회성 복사·읽기가 함께 씁니다. 검사에 걸리면 알리고 false(기록 안 함).
        struct TransferRecording {
            VkCommandBuffer cmd{};
            uint64_t serial = 0;
            Array<uint64_t*>* used = nullptr;   // 병렬 패스 노드의 기록이면 모았다가 waitRecording 이 찍음(RenderPassObject::markUsed 와 같음)

            void markUsed(uint64_t& graphicsUse) {
                if(used) used->pushBack(&graphicsUse);
                else graphicsUse = serial;
            }

            /// 앞선 쓰기(첨부·셰이더·전송)를 전송 단계가 보게 합니다. 복사들 앞에 한 번.
            void begin() {
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT
                    | VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                        | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }

            /// 이미지의 (x, y) 부터 width × height 를 dstBuffer(꽉 채움) 또는 dstTexture 로 옮깁니다.
            /// *layout 은 원본의 지금 레이아웃이고, GENERAL(저장 텍스처)이면 넘기지 않습니다. 원본의 밉·층·z 조각은 mip·layer·z(저장 텍스처
            /// 원본만 0 이 아님 — 그 텍스처는 GENERAL 이라 레이아웃 배리어가 없음, spec-04r G10b).
            void copyImage(VkImage image, VkImageAspectFlags barrierAspects, VkImageAspectFlags copyAspect, VkImageLayout* layout,
                uint32_t x, uint32_t y, uint32_t width, uint32_t height, VkBuffer dstBuffer, TextureObject* dstTexture, VkImageAspectFlags dstAspects,
                uint32_t mip = 0, uint32_t layer = 0, uint32_t z = 0) {
                const VkImageLayout old = *layout;
                const bool general = old == VK_IMAGE_LAYOUT_GENERAL;
                const VkImageLayout srcLayout = general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                const VkImageLayout after = general ? VK_IMAGE_LAYOUT_GENERAL : old == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : old;

                // 앞: 원본 → TRANSFER_SRC, 받는 텍스처 → TRANSFER_DST, 앞 복사의 쓰기 → 이 복사(같은 받는 쪽을 다시 쓰는 경우)
                VkImageMemoryBarrier barriers[2]{};
                uint32_t n = 0;
                if(!general) {
                    barriers[n] = layoutTransitionBarrier(image, old, srcLayout, 0, VK_ACCESS_TRANSFER_READ_BIT, 1, 1);
                    barriers[n++].subresourceRange.aspectMask = barrierAspects;
                }
                if(dstTexture) {
                    barriers[n] = layoutTransitionBarrier(dstTexture->image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        0, VK_ACCESS_TRANSFER_WRITE_BIT, 1, 1);
                    barriers[n++].subresourceRange.aspectMask = dstAspects;
                }
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, n, barriers);

                if(dstTexture) {
                    VkImageCopy c{};
                    c.srcSubresource = { copyAspect, mip, layer, 1 };
                    c.srcOffset = { int32_t(x), int32_t(y), int32_t(z) };
                    c.dstSubresource = { copyAspect, 0, 0, 1 };
                    c.extent = { width, height, 1 };
                    vkCmdCopyImage(cmd, image, srcLayout, dstTexture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
                }
                else {
                    VkBufferImageCopy c{};
                    c.imageSubresource = { copyAspect, mip, layer, 1 };
                    c.imageOffset = { int32_t(x), int32_t(y), int32_t(z) };
                    c.imageExtent = { width, height, 1 };
                    vkCmdCopyImageToBuffer(cmd, image, srcLayout, dstBuffer, 1, &c);
                }

                // 뒤: 원본을 되돌리고, 받은 텍스처를 셰이더 읽기로, 받은 쓰기를 뒤의 읽기·쓰기에(AFTER_COPY_*)
                n = 0;
                if(!general) {
                    barriers[n] = layoutTransitionBarrier(image, srcLayout, after, 0, AFTER_COPY_ACCESS, 1, 1);
                    barriers[n++].subresourceRange.aspectMask = barrierAspects;
                }
                if(dstTexture) {
                    barriers[n] = layoutTransitionBarrier(dstTexture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT, AFTER_COPY_ACCESS, 1, 1);
                    barriers[n++].subresourceRange.aspectMask = dstAspects;
                }
                mb.dstAccessMask = AFTER_COPY_ACCESS;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, AFTER_COPY_STAGES, 0, 1, &mb, 0, nullptr, n, barriers);
                *layout = after;
            }

            /// 버퍼 [offset, offset + size) → dst 의 0 부터.
            void copyBuffer(VkBuffer src, VkDeviceSize offset, VkBuffer dst, VkDeviceSize size) {
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
                const VkBufferCopy c{ offset, 0, size };
                vkCmdCopyBuffer(cmd, src, dst, 1, &c);
                mb.dstAccessMask = AFTER_COPY_ACCESS;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, AFTER_COPY_STAGES, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }

            /// 받는 쪽으로의 복사 하나. 받는 쪽의 출처·포맷·크기가 맞는지는 부르는 쪽이 봤습니다.
            void copyImageToTarget(VkImage image, VkImageAspectFlags barrierAspects, VkImageAspectFlags copyAspect, VkImageLayout* layout,
                uint32_t x, uint32_t y, CopyTargetObject* c, uint32_t mip = 0, uint32_t layer = 0, uint32_t z = 0) {
                auto t = static_cast<TextureObject*>(c->texture.get());
                copyImage(image, barrierAspects, copyAspect, layout, x, y, c->width, c->height, c->buffer, t, c->aspects, mip, layer, z);
                markUsed(c->graphicsUse);
                if(t) markUsed(t->graphicsUse);
            }

            /// 패스 색 타깃 i → 받는 쪽.
            bool copyColor(RenderPassObject* rp, uint32_t i, CopyTargetObject* c, uint32_t x, uint32_t y) {
                if(!rp || !isCurrent(rp)) { YR_DEBUG_ALERT("copyColor: empty or stale RenderPass handle"); return false; }
                if(i >= rp->colorCount || !rp->colors[i]) { YR_DEBUG_ALERT("copyColor: the pass has no off-screen color target", i); return false; }
                if(!rp->options.color[i].copySource) { YR_DEBUG_ALERT("copyColor: color target", i, "was not created with copySource"); return false; }
                if(!c) { YR_DEBUG_ALERT("copyColor: empty or stale CopyTarget handle"); return false; }
                if(c->source != CopyTargetObject::Source::COLOR || c->format != rp->options.color[i].format) {
                    YR_DEBUG_ALERT("copyColor: the CopyTarget was not made for a color target of this format"); return false;
                }
                if(x > rp->extent.width || c->width > rp->extent.width - x || y > rp->extent.height || c->height > rp->extent.height - y) {
                    YR_DEBUG_ALERT("copyColor: rectangle", x, y, c->width, c->height, "exceeds the target", rp->extent.width, rp->extent.height); return false;
                }
                auto t = static_cast<TextureObject*>(rp->colors[i].get());
                copyImageToTarget(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &t->layout, x, y, c);
                markUsed(t->graphicsUse);
                markUsed(rp->graphicsUse);
                return true;
            }

            /// 패스 깊이 타깃 → 받는 쪽(깊이 면만).
            bool copyDepth(RenderPassObject* rp, CopyTargetObject* c, uint32_t x, uint32_t y) {
                if(!rp || !isCurrent(rp)) { YR_DEBUG_ALERT("copyDepth: empty or stale RenderPass handle"); return false; }
                if(!rp->depth) { YR_DEBUG_ALERT("copyDepth: the pass has no depth target"); return false; }
                if(!rp->options.depth.copySource) { YR_DEBUG_ALERT("copyDepth: the depth target was not created with copySource"); return false; }
                if(!c) { YR_DEBUG_ALERT("copyDepth: empty or stale CopyTarget handle"); return false; }
                if(c->source != CopyTargetObject::Source::DEPTH || c->format != rp->options.depth.format) {
                    YR_DEBUG_ALERT("copyDepth: the CopyTarget was not made for a depth target of this format"); return false;
                }
                if(x > rp->extent.width || c->width > rp->extent.width - x || y > rp->extent.height || c->height > rp->extent.height - y) {
                    YR_DEBUG_ALERT("copyDepth: rectangle", x, y, c->width, c->height, "exceeds the target", rp->extent.width, rp->extent.height); return false;
                }
                auto t = static_cast<TextureObject*>(rp->depth.get());
                copyImageToTarget(t->image, rp->depthAspects, VK_IMAGE_ASPECT_DEPTH_BIT, &t->layout, x, y, c);
                markUsed(t->graphicsUse);
                markUsed(rp->graphicsUse);
                return true;
            }
        };

        // ---- 읽기 요청 하나(Graphics::readback 세 갈래가 함께 씀) ----
        struct ReadbackRequest {
            VkCommandBuffer cmd{};
            VulkanContext::ReadbackStaging staging;
            TransferRecording rec;

            /// need 바이트가 드는 중간 버퍼를 고르고(없으면 만듦) 그래픽스 큐 명령 버퍼를 엽니다. 실패하면 아무것도 남기지 않습니다.
            VkResult open(VkDeviceSize need) {
                Array<VulkanContext::ReadbackStaging>& pool = ctx->freeStaging;
                size_t best = pool.size();
                for(size_t i = 0; i < pool.size(); ++i) {
                    if(pool[i].capacity >= need && (best == pool.size() || pool[i].capacity < pool[best].capacity)) best = i;
                }
                if(best < pool.size()) {
                    staging = pool[best];
                    pool.erase(pool.begin() + static_cast<ptrdiff_t>(best));
                }
                else {
                    VkBufferCreateInfo bi{};
                    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                    bi.size = alignUp(yr::max<VkDeviceSize>(need, 4), 4096);
                    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                    VmaAllocationCreateInfo ai{};
                    ai.usage = VMA_MEMORY_USAGE_AUTO;
                    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;   // CPU 가 읽음(캐시되는 메모리 선호)
                    VmaAllocationInfo info{};
                    const VkResult r = vmaCreateBuffer(ctx->vma, &bi, &ai, &staging.buffer, &staging.alloc, &info);
                    if(r != VK_SUCCESS) return r;
                    staging.mapped = static_cast<uint8_t*>(info.pMappedData);
                    staging.capacity = bi.size;
                }
                QueueTimeline& g = ctx->gq;
                VkResult r = VK_SUCCESS;
                if(!g.freeCmds.empty()) {
                    cmd = g.freeCmds.back();
                    g.freeCmds.popBack();
                }
                else {
                    VkCommandBufferAllocateInfo ai{};
                    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                    ai.commandPool = g.pool;
                    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                    ai.commandBufferCount = 1;
                    r = vkAllocateCommandBuffers(ctx->device, &ai, &cmd);
                }
                if(r == VK_SUCCESS) {
                    VkCommandBufferBeginInfo bi{};
                    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    r = vkBeginCommandBuffer(cmd, &bi);
                    if(r != VK_SUCCESS) g.freeCmds.pushBack(cmd);
                }
                if(r != VK_SUCCESS) {
                    cmd = VK_NULL_HANDLE;
                    ctx->freeStaging.pushBack(staging);
                    return r;
                }
                // 번호는 낼 때 정해지므로, 원본에 찍을 번호는 기록 중인 직렬 노드면 그 번호, 아니면 다음에 낼 번호(쌓인 노드를 먼저 냄)
                rec.cmd = cmd;
                rec.serial = ctx->recording ? ctx->recordingSerial : g.reserved + 1;
                rec.begin();
                return VK_SUCCESS;
            }

            /// 중간 버퍼를 CPU 가 읽게 넘기고 닫아 냅니다. 성공하면 기다리는 읽기로 쌓고 표를 돌려줍니다.
            /// 실패하면 중간 버퍼를 돌려놓고 실패 콜백을 예약합니다.
            ReadbackTicket submit(ReadbackCallback callback, void* user, const ReadbackResult& meta, bool depth24) {
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
                VkResult r = vkEndCommandBuffer(cmd);
                QueueTimeline& g = ctx->gq;
                uint64_t serial = 0;
                if(r == VK_SUCCESS && ctx->recording) {
                    ctx->rides.pushBack({ cmd, VK_NULL_HANDLE });   // 기록 중인 직렬 노드의 제출 앞에 실음
                    serial = ctx->recordingSerial;
                }
                else if(r == VK_SUCCESS) {
                    r = submitPending();   // 먼저 돈 노드를 먼저 냄(그래프 실행 밖이면 쌓인 것이 없음)
                    VkFence fence{};
                    if(r == VK_SUCCESS && !g.freeFences.empty()) {
                        fence = g.freeFences.back();
                        g.freeFences.popBack();
                    }
                    else if(r == VK_SUCCESS) {
                        VkFenceCreateInfo fi{};
                        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                        r = vkCreateFence(ctx->device, &fi, nullptr, &fence);
                    }
                    if(r == VK_SUCCESS) {
                        VkSubmitInfo si{};
                        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                        si.commandBufferCount = 1;
                        si.pCommandBuffers = &cmd;
                        r = vkQueueSubmit(g.queue, 1, &si, fence);
                        if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkQueueSubmit", r);
                    }
                    if(r == VK_SUCCESS) {
                        serial = ++g.reserved;   // 쌓인 노드를 다 냈으므로 reserved == submitted 였음(open 이 찍은 번호와 같음)
                        g.submitted = serial;
                        g.pending.pushBack({ serial, fence, true, { cmd }, {}, {} });
                        g.onSubmitted();
                    }
                    else {
                        if(fence) g.freeFences.pushBack(fence);
                        g.freeCmds.pushBack(cmd);
                    }
                }
                else {
                    g.freeCmds.pushBack(cmd);
                }
                cmd = VK_NULL_HANDLE;
                if(r != VK_SUCCESS) {
                    ctx->freeStaging.pushBack(staging);
                    failVk(r);
                    return detail::failReadback(callback, user, toResult(r));
                }
                VulkanContext::PendingReadback p;
                p.ticket = detail::issueReadbackTicket();
                p.callback = callback;
                p.user = user;
                p.serial = serial;
                p.staging = staging;
                p.depth24 = depth24;
                p.meta = meta;
                ctx->readbacks.pushBack(p);
                detail::setGfxResult(GfxResult::OK);
                return { p.ticket };
            }
        };
    }

#if YR_GPU_CAPTURE
    // ---- 프레임 캡처의 내용(spec-65 FC2) ----
    // 노드의 명령 버퍼 끝에(렌더 패스 밖) 복사를 덧붙이고, 받은 중간 버퍼는 읽기 펌프(ctx->readbacks)가 그 제출이 끝난 뒤 넘깁니다. 내용을 담는
    // 동안은 모든 노드가 직렬이라 tick 에서만 부릅니다. 원본의 레이아웃은 되돌립니다.

    namespace {
        struct ContentCopier {
            TransferRecording rec;
            Array<uint32_t> ids;     // 건 읽기(captureReadNow 가 제출에 실패하면 거둠)

            /// 자리를 잡고 받을 버퍼를 만듭니다. 담을 것이 없으면(까닭만·상한) VK_NULL_HANDLE.
            VkBuffer add(GpuCaptureToken at, const GpuCaptureContent& c, bool depth24) {
                const uint32_t id = detail::gpuCaptureContentAdd(at, c);
                if(!id) return VK_NULL_HANDLE;
                VulkanContext::PendingReadback p;
                VkBufferCreateInfo bi{};
                bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bi.size = alignUp(yr::max<VkDeviceSize>(c.size, 4), 4096);
                bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                VmaAllocationCreateInfo ai{};
                ai.usage = VMA_MEMORY_USAGE_AUTO;
                ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
                VmaAllocationInfo info{};
                if(vmaCreateBuffer(ctx->vma, &bi, &ai, &p.staging.buffer, &p.staging.alloc, &info) != VK_SUCCESS) {
                    ReadbackResult failed;
                    failed.result = GfxResult::OUT_OF_DEVICE_MEMORY;
                    detail::gpuCaptureArrived(failed, reinterpret_cast<void*>(uintptr_t(id)));
                    return VK_NULL_HANDLE;
                }
                p.staging.mapped = static_cast<uint8_t*>(info.pMappedData);
                p.staging.capacity = bi.size;
                p.ticket = detail::issueReadbackTicket();
                p.callback = detail::gpuCaptureArrived;
                p.user = reinterpret_cast<void*>(uintptr_t(id));
                p.serial = rec.serial;
                p.depth24 = depth24;
                p.meta.size = static_cast<size_t>(c.size);
                p.meta.width = c.width;
                p.meta.height = c.height;
                if(ids.empty()) rec.begin();
                ids.pushBack(id);
                ctx->readbacks.pushBack(p);
                return p.staging.buffer;
            }

            /// 텍스처의 밉·층(3D 는 z 조각) 하나. layout 은 그 하위 자원의 지금 레이아웃.
            void image(GpuCaptureToken at, GpuCaptureContent c, TextureObject* t, VkImageLayout layout, uint32_t mip, uint32_t layer) {
                const bool depth = isDepthFormat(t->engineFormat);
                c.mip = mip;
                c.layer = layer;
                c.width = yr::max(t->width >> mip, 1u);
                c.height = yr::max(t->height >> mip, 1u);
                c.format = detail::gpuCaptureFormatName(depth ? TextureFormat::D32_FLOAT : t->engineFormat);
                if(!c.missing) {
                    if(isCompressedFormat(t->engineFormat)) c.missing = "a compressed format";
                    else if(t->stencilOnly) c.missing = "a stencil view";
                    else if(t->keptSamples) c.missing = "a multisampled image";
                    else if(t->target && !t->copyable) c.missing = "created before GpuCapture::prepare, or its contents are discarded";
                    else if(layout == VK_IMAGE_LAYOUT_UNDEFINED) c.missing = "never written";
                }
                if(!c.missing) c.size = uint64_t(c.width) * c.height * (depth ? 4 : formatBytes(t->engineFormat));
                const VkBuffer dst = add(at, c, t->engineFormat == TextureFormat::D24_UNORM_S8_UINT);
                if(!dst) return;
                const VkImageAspectFlags aspects = !depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                    : hasStencil(t->engineFormat) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT);
                const bool general = layout == VK_IMAGE_LAYOUT_GENERAL;
                const VkImageLayout from = general ? layout : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                VkImageMemoryBarrier b = layoutTransitionBarrier(t->image, layout, from, 0, VK_ACCESS_TRANSFER_READ_BIT, 1, 1);
                b.subresourceRange = { aspects, mip, 1, t->volume ? 0 : layer, 1 };
                if(!general) vkCmdPipelineBarrier(rec.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
                VkBufferImageCopy r{};
                r.imageSubresource = { depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), mip,
                    t->volume ? 0 : layer, 1 };
                r.imageOffset = { 0, 0, t->volume ? int32_t(layer) : 0 };
                r.imageExtent = { c.width, c.height, 1 };
                vkCmdCopyImageToBuffer(rec.cmd, t->image, from, dst, 1, &r);
                b.oldLayout = from;
                b.newLayout = layout;
                b.srcAccessMask = 0;
                b.dstAccessMask = AFTER_COPY_ACCESS;
                vkCmdPipelineBarrier(rec.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, AFTER_COPY_STAGES, 0, 0, nullptr, 0, nullptr, general ? 0 : 1, &b);
                rec.markUsed(t->graphicsUse);
            }

            void buffer(GpuCaptureToken at, GpuCaptureContent c, BufferObject* b, uint64_t offset, uint64_t size) {
                c.offset = offset;
                c.size = size;
                const VkBuffer dst = size ? add(at, c, false) : VK_NULL_HANDLE;
                if(!dst) return;
                BufferCopy& src = b->copies[b->fixed ? 0 : b->current];
                const VkBufferCopy r{ offset, 0, size };
                vkCmdCopyBuffer(rec.cmd, src.buffer, dst, 1, &r);
                rec.markUsed(b->graphicsUse);
                rec.markUsed(src.graphicsUse);
            }

            /// 노드가 쓴 고른 자원과 간접 인자(gpuCaptureTouched)를 뜨고 비웁니다.
            void touched() {
                Array<detail::GpuCaptureTouch> list;
                list.swap(detail::gpuCaptureTouched());
                for(const detail::GpuCaptureTouch& q : list) {
                    GpuCaptureResource d;
                    GpuCaptureContent c;
                    c.resource = &d;
                    if(q.texture) {
                        auto t = static_cast<TextureObject*>(q.texture.get());
                        detail::gpuCaptureDescribe(q.texture, &d);
                        c.kind = GpuCaptureContentKind::TEXTURE;
                        if(!isCurrent(t)) c.missing = "the device was lost";
                        for(uint32_t m = 0; m < t->mipLevels; ++m) {
                            const uint32_t n = t->volume ? yr::max(t->depth >> m, 1u) : t->layers;
                            for(uint32_t l = 0; l < n; ++l) image(q.at, c, t, t->target ? t->layout : t->shaderLayout, m, l);
                        }
                        continue;
                    }
                    if(q.mesh) detail::gpuCaptureDescribe(q.mesh, &d);
                    else detail::gpuCaptureDescribe(q.buffer, &d);
                    auto b = static_cast<BufferObject*>(q.mesh ? q.mesh.get() : q.buffer.get());
                    if(!isCurrent(b)) c.missing = "the device was lost";
                    if(q.mesh) {
                        c.kind = GpuCaptureContentKind::VERTICES;
                        buffer(q.at, c, b, 0, uint64_t(b->vertexStride) * b->vertexCapacity);
                        c.kind = GpuCaptureContentKind::INDICES;
                        c.format = b->indexSize == 2 ? "R16_UINT" : "R32_UINT";
                        buffer(q.at, c, b, b->indexOffset, uint64_t(b->indexSize) * b->indexCapacity);
                    }
                    else {
                        c.kind = q.indirect ? GpuCaptureContentKind::INDIRECT : GpuCaptureContentKind::BUFFER;
                        buffer(q.at, c, b, q.offset, q.indirect ? q.size : b->size);
                    }
                }
            }

            /// 패스 노드의 타깃. missing 이 이미 있으면(화면) 까닭만.
            void targets(void* node, RenderPassObject* rp) {
                const RenderPassCreationOptions& o = rp->options;
                for(uint32_t i = 0; i <= rp->colorCount; ++i) {
                    const bool isDepth = i == rp->colorCount;
                    if((isDepth ? o.depth.format : o.color[i].format) == TextureFormat::NONE) continue;
                    const Texture& h = isDepth ? rp->depth : rp->colors[i];
                    GpuCaptureResource d;
                    GpuCaptureContent c;
                    c.kind = isDepth ? GpuCaptureContentKind::DEPTH : GpuCaptureContentKind::COLOR;
                    c.slot = isDepth ? 0 : i;
                    if((isDepth ? o.depth.store : o.color[i].store) == StoreOp::DISCARD) c.missing = "discarded at the end of the pass";
                    if(!h) {
                        c.missing = isDepth ? "a multisampled depth without a result" : "the screen image";
                        detail::gpuCaptureContentAdd({ node, GPU_CAPTURE_NODE_LEVEL }, c);
                        continue;
                    }
                    detail::gpuCaptureDescribe(h, &d);
                    c.resource = &d;
                    auto t = static_cast<TextureObject*>(h.get());
                    const bool texture = rp->textureTarget[isDepth ? RenderPassObject::DEPTH_TARGET : i];
                    image({ node, GPU_CAPTURE_NODE_LEVEL }, c, t, texture ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : t->layout,
                        !texture ? 0 : isDepth ? o.depth.mip : o.color[i].mip, !texture ? 0 : isDepth ? o.depth.layer : o.color[i].layer);
                }
            }

            /// 사슬이 끝난 뒤 남은 첨부(표본 > 1 이면 결과).
            void chainTargets(void* node, ChainObject* chain) {
                const RenderPassChainCreationOptions& o = chain->options;
                for(uint32_t i = 0; i <= ChainObject::MAX_COLOR; ++i) {
                    const bool isDepth = i == ChainObject::MAX_COLOR;
                    if((isDepth ? chain->layout.depth : chain->layout.color[i]) == TextureFormat::NONE) continue;
                    const Texture& h = isDepth ? chain->depth : chain->results[i] ? chain->results[i] : chain->colors[i];
                    GpuCaptureResource d;
                    detail::gpuCaptureDescribe(h, &d);
                    GpuCaptureContent c;
                    c.kind = isDepth ? GpuCaptureContentKind::DEPTH : GpuCaptureContentKind::COLOR;
                    c.slot = isDepth ? 0 : i;
                    c.resource = &d;
                    const bool kept = isDepth ? o.depth.store == StoreOp::STORE || o.depth.sampledAfter
                        : chain->results[i] || o.color[i].store == StoreOp::STORE || o.color[i].sampledAfter;
                    if(!kept || (chain->layout.samples > 1 && (isDepth || !chain->results[i]))) c.missing = "discarded at the end of the chain";
                    auto t = static_cast<TextureObject*>(h.get());
                    image({ node, GPU_CAPTURE_NODE_LEVEL }, c, t, t->layout, 0, 0);
                }
            }

            /// 받은 것을 CPU 가 읽게 넘김. 마지막에 한 번.
            void finish() {
                if(ids.empty()) return;
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(rec.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }
        };

        /// 노드 끝. rp·chain 은 있는 쪽 하나(컴퓨트·복사 노드는 둘 다 없음).
        void captureNodeContents(VkCommandBuffer cmd, uint64_t serial, void* node, RenderPassObject* rp, ChainObject* chain) {
            ContentCopier c;
            c.rec.cmd = cmd;
            c.rec.serial = serial;
            if(rp) c.targets(node, rp);
            if(chain) c.chainTargets(node, chain);
            c.touched();
            c.finish();
        }

        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]) {
            auto b = static_cast<const BufferObject*>(mesh.get());
            const uint32_t size[4] = { b->vertexCapacity, b->vertexStride, b->indexCapacity, b->indexSize };
            std::memcpy(out, size, sizeof(out));
        }

        /// GpuCapture::captureResource: 노드 밖에서 자기 명령 버퍼로.
        void captureReadNow() {
            if(!ctx || !ctx->device) return;
            collectRetired();
            ReadbackRequest q;
            const VkResult r = q.open(4);
            if(r != VK_SUCCESS) {
                failVk(r);
                GpuCaptureContent failed;
                failed.missing = "the readback failed";
                for(const detail::GpuCaptureTouch& t : detail::gpuCaptureTouched()) detail::gpuCaptureContentAdd(t.at, failed);
                detail::gpuCaptureTouched().clear();
                return;
            }
            const size_t first = ctx->readbacks.size();
            ContentCopier c;
            c.rec.cmd = q.cmd;
            c.rec.serial = q.rec.serial;
            c.touched();
            c.finish();
            ReadbackResult meta;
            meta.size = 4;
            const size_t count = ctx->readbacks.size() - first;
            q.submit([](const ReadbackResult&, void*) {}, nullptr, meta, false);
            // 제출이 실패했으면 submit 이 기다리는 읽기를 더하지 않음: 건 것을 잃은 것으로
            if(ctx->readbacks.size() == first + count) {
                for(size_t i = first; i < first + count; ++i) ctx->readbacks[i].lost = true;
            }
        }
    }
#endif

    // ---- 받는 쪽 만들기 ----

    CopyTarget Graphics::createColorCopyTarget(const RenderPass& pass, uint32_t colorIndex, CopyTargetKind kind, uint32_t width, uint32_t height) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("pass", pass).uintArg("color", colorIndex).uintArg("width", width).uintArg("height", height);)
        if(!deviceReady()) return {};
        collectRetired();
        auto rp = static_cast<const RenderPassObject*>(pass.get());
        if(!rp || !isCurrent(rp) || colorIndex >= TargetLayout::MAX_COLOR_TARGETS || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(colorIndex >= rp->colorCount || !rp->colors[colorIndex] || !rp->options.color[colorIndex].copySource) {   // 화면 패스는 colors 가 빔
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }
        const TextureFormat format = rp->options.color[colorIndex].format;
        if(width == 0) width = rp->extent.width;
        if(height == 0) height = rp->extent.height;
        if(width > rp->extent.width || height > rp->extent.height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(kind == CopyTargetKind::TEXTURE && !supportsFormat(format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::COLOR;
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 직접 복사가 되므로 버퍼
        c->format = format;
        c->width = width;
        c->height = height;
        c->size = VkDeviceSize(width) * height * formatBytes(format);
        c->destroy = destroyCopyTarget;
        TextureObject* made = nullptr;
        const VkResult r = c->allocate(&made);
        if(r != VK_SUCCESS) {
            destroyCopyTarget(c.release(), ctx->vma);
            failVk(r);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->releaseGpu = releaseCopyTargetGpu;
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createDepthCopyTarget(const RenderPass& pass, CopyTargetKind kind, uint32_t width, uint32_t height) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("pass", pass).uintArg("width", width).uintArg("height", height);)
        if(!deviceReady()) return {};
        collectRetired();
        auto rp = static_cast<const RenderPassObject*>(pass.get());
        if(!rp || !isCurrent(rp) || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!rp->depth || !rp->options.depth.copySource) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }
        const TextureFormat format = rp->options.depth.format;
        if(width == 0) width = rp->extent.width;
        if(height == 0) height = rp->extent.height;
        if(width > rp->extent.width || height > rp->extent.height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(kind == CopyTargetKind::TEXTURE && !supportsFormat(format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::DEPTH;
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 깊이 면도 버퍼로 직접 복사됨
        c->format = format;
        c->width = width;
        c->height = height;
        c->size = VkDeviceSize(width) * height * 4;   // D32F 는 float, D24S8 의 깊이 면은 32비트 칸
        c->destroy = destroyCopyTarget;
        TextureObject* made = nullptr;
        const VkResult r = c->allocate(&made);
        if(r != VK_SUCCESS) {
            destroyCopyTarget(c.release(), ctx->vma);
            failVk(r);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->releaseGpu = releaseCopyTargetGpu;
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createCopyTarget(const Texture& texture, CopyTargetKind kind, uint32_t width, uint32_t height, uint32_t mip) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("texture", texture).uintArg("width", width).uintArg("height", height).uintArg("mip", mip);)
        if(!deviceReady()) return {};
        collectRetired();
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !isCurrent(t) || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!t->storage) {   // 저장 텍스처만(3D 는 z 조각 하나씩, spec-04r G10b)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }
        if(mip >= t->mipLevels) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const uint32_t mw = yr::max(1u, t->width >> mip), mh = yr::max(1u, t->height >> mip);
        if(width == 0) width = mw;
        if(height == 0) height = mh;
        if(width > mw || height > mh) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::TEXTURE;
        c->mip = mip;
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 직접 복사가 되므로 버퍼
        c->format = t->engineFormat;
        c->width = width;
        c->height = height;
        c->size = VkDeviceSize(width) * height * formatBytes(t->engineFormat);
        c->destroy = destroyCopyTarget;
        TextureObject* made = nullptr;
        const VkResult r = c->allocate(&made);
        if(r != VK_SUCCESS) {
            destroyCopyTarget(c.release(), ctx->vma);
            failVk(r);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->releaseGpu = releaseCopyTargetGpu;
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createCopyTarget(const StorageBuffer& buffer, uint64_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("buffer", buffer).uintArg("size", size);)
        if(!deviceReady()) return {};
        collectRetired();
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !isCurrent(b) || size % 4 || size > b->size) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::BUFFER;
        c->kind = CopyTargetKind::BUFFER;
        c->size = size ? size : b->size;
        c->destroy = destroyCopyTarget;
        TextureObject* made = nullptr;
        const VkResult r = c->allocate(&made);
        if(r != VK_SUCCESS) {
            destroyCopyTarget(c.release(), ctx->vma);
            failVk(r);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->releaseGpu = releaseCopyTargetGpu;
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void CopyTarget::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    CopyTargetKind CopyTarget::kind() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return CopyTargetKind::BUFFER; }
        return c->kind;
    }

    TextureFormat CopyTarget::format() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return TextureFormat::NONE; }
        return c->format;
    }

    uint32_t CopyTarget::width() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return c->width;
    }

    uint32_t CopyTarget::height() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return c->height;
    }

    uint64_t CopyTarget::size() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return c->source == CopyTargetObject::Source::BUFFER ? c->size : 0;
    }

    Texture CopyTarget::texture() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return {}; }
        return c->texture;
    }

    // ---- 읽기 ----

    ReadbackTicket Graphics::readback(const CopyTarget& target, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", target);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        collectRetired();
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!c) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        const bool buffer = c->source == CopyTargetObject::Source::BUFFER;
        const bool depth = c->source == CopyTargetObject::Source::DEPTH;
        ReadbackResult meta;
        meta.format = buffer ? TextureFormat::NONE : depth ? TextureFormat::D32_FLOAT : c->format;
        meta.width = c->width;
        meta.height = c->height;
        meta.rowBytes = buffer ? 0 : c->width * formatBytes(meta.format);
        meta.size = buffer ? static_cast<size_t>(c->size) : size_t(meta.rowBytes) * c->height;
        ReadbackRequest q;
        VkResult r = q.open(c->size);   // 텍스처 원본도 꽉 찬 텍셀 바이트 수(깊이는 텍셀당 4)
        if(r != VK_SUCCESS) {
            failVk(r);
            return detail::failReadback(callback, user, toResult(r));
        }
        if(c->kind == CopyTargetKind::BUFFER) {
            q.rec.copyBuffer(c->buffer, 0, q.staging.buffer, c->size);
        }
        else {
            auto t = static_cast<TextureObject*>(c->texture.get());
            VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;   // 복사 사이에는 늘 이 레이아웃
            q.rec.copyImage(t->image, c->aspects, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, &layout,
                0, 0, c->width, c->height, q.staging.buffer, nullptr, 0);
            q.rec.markUsed(t->graphicsUse);
        }
        q.rec.markUsed(c->graphicsUse);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, depth && c->format == TextureFormat::D24_UNORM_S8_UINT);
    }

    ReadbackTicket Graphics::readback(const Texture& texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
        ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", texture).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        collectRetired();
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !isCurrent(t)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(!t->storage || t->depth != 1) {   // 3D 는 직접 원본이 아님(TransferPass::copy 의 z 조각으로, spec-04r G10b)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return detail::failReadback(callback, user, GfxResult::UNSUPPORTED);
        }
        if(x >= t->width || y >= t->height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(width == 0) width = t->width - x;
        if(height == 0) height = t->height - y;
        if(width > t->width - x || height > t->height - y) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        ReadbackResult meta;
        meta.format = t->engineFormat;
        meta.width = width;
        meta.height = height;
        meta.rowBytes = width * formatBytes(t->engineFormat);
        meta.size = size_t(meta.rowBytes) * height;

        ReadbackRequest q;
        VkResult r = q.open(meta.size);
        if(r != VK_SUCCESS) {
            failVk(r);
            return detail::failReadback(callback, user, toResult(r));
        }
        VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;   // 저장 텍스처는 늘 GENERAL
        q.rec.copyImage(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &layout, x, y, width, height, q.staging.buffer, nullptr, 0);
        q.rec.markUsed(t->graphicsUse);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false);
    }

    ReadbackTicket Graphics::readback(const StorageBuffer& buffer, uint64_t offset, uint64_t size, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", buffer).uintArg("offset", offset).uintArg("size", size);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        collectRetired();
        auto b = static_cast<BufferObject*>(buffer.get());
        if(!b || !isCurrent(b) || offset % 4 || size % 4 || offset >= b->size || size > b->size - offset) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(size == 0) size = b->size - offset;
        ReadbackResult meta;
        meta.size = static_cast<size_t>(size);

        ReadbackRequest q;
        VkResult r = q.open(size);
        if(r != VK_SUCCESS) {
            failVk(r);
            return detail::failReadback(callback, user, toResult(r));
        }
        BufferCopy& src = b->copies[b->current];   // 갱신 가능 버퍼는 지금 사본(마지막 update 의 내용)
        q.rec.copyBuffer(src.buffer, offset, q.staging.buffer, size);
        q.rec.markUsed(src.graphicsUse);
        q.rec.markUsed(b->graphicsUse);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false);
    }

    void detail::pollReadbacks() {
        if(!ctx) return;
        if(ctx->device) collectRetired();
        // 끝난 것(또는 잃은 것)을 요청 순서대로 떼어 낸 뒤 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다(다음 펌프에서).
        Array<VulkanContext::PendingReadback> done;
        Array<VulkanContext::PendingReadback>& v = ctx->readbacks;
        for(size_t i = 0; i < v.size();) {
            if(v[i].lost || (ctx->device && ctx->gq.isDone(ctx->device, v[i].serial))) {
                done.pushBack(v[i]);
                v.erase(v.begin() + static_cast<ptrdiff_t>(i));
            }
            else ++i;
        }
        const bool deviceLost = detail::deviceLostPending();   // 끝난 것으로 보여도 내용을 믿을 수 없음(spec-62)
        Array<float> unpacked;
        for(VulkanContext::PendingReadback& p : done) {
            ReadbackResult res = p.meta;
            if(p.lost || deviceLost) {
                res = ReadbackResult{};
                res.result = GfxResult::DEVICE_LOST;
            }
            else {
                vmaInvalidateAllocation(ctx->vma, p.staging.alloc, 0, VK_WHOLE_SIZE);   // 일관 메모리면 아무것도 안 함
                res.data = p.staging.mapped;
                if(p.depth24) {   // 32비트 칸의 아래 24비트 정수 → [0, 1] float
                    const size_t n = size_t(res.width) * res.height;
                    unpacked.resize(n);
                    for(size_t k = 0; k < n; ++k) {
                        uint32_t bits;
                        std::memcpy(&bits, p.staging.mapped + k * 4, 4);
                        unpacked[k] = float(bits & 0xFFFFFFu) / 16777215.0f;
                    }
                    res.data = unpacked.data();
                }
            }
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
            if(p.staging.buffer && ctx && ctx->device) {
                // 링: 넷까지 두고 나머지는 놓음
                if(ctx->freeStaging.size() < 4) ctx->freeStaging.pushBack(p.staging);
                else vmaDestroyBuffer(ctx->vma, p.staging.buffer, p.staging.alloc);
            }
        }
    }

    // ---- 노드 제출(spec-04j G5c 조인 꼴) ----
    // 노드는 execute 때 제출 번호를 예약하고(gq.reserved), 기록을 마치면(병렬이면 풀에 던지면) pendingNodes 에 쌓습니다. 직렬 노드·화면
    // 노드·프레임 끝(flushGraphicsFrame)은 submitPending 으로 앞의 병렬 기록을 기다린 뒤 쌓인 것을 도는 순서대로 한 번에 냅니다. 그래서
    // 제출 순서와 번호는 직렬로만 돌 때와 같습니다(병렬 노드가 없으면 노드마다 곧바로 내는 지금과 같음).

    namespace {
        void waitRecording() {
            if(ctx->activeJobs.empty()) return;
            ctx->pool->wait();   // tick 도 남은 기록을 집어 함
            Array<PassData*> jobs;
            jobs.swap(ctx->activeJobs);   // 아래에서 패스를 놓다가 다시 불려도 할 일이 없게
            for(PassData* d : jobs) {
                // 번호는 도는 순서로 커지지만, 그사이 tick 의 직렬 노드가 더 큰 번호를 바로 찍었을 수 있어 큰 쪽을 남깁니다.
                for(uint64_t* g : d->used) *g = yr::max(*g, d->serial);
                d->used.clear();
                d->parallelJob = false;
                if(auto rp = static_cast<RenderPassObject*>(d->passRef.get())) {
                    rp->used = nullptr;
                    rp->parallelBusy = false;
                }
                d->passRef = RenderPass{};
                d->copies.clear();   // 받는 쪽 핸들은 tick 에서 놓음
            }
        }

        VkResult submitPending() {
            Array<VulkanContext::PendingNode>& nodes = ctx->pendingNodes;
            if(nodes.empty()) return VK_SUCCESS;
            waitRecording();
            QueueTimeline& g = ctx->gq;

            // 노드마다 기록 중 업로드(rides)를 앞 배치로, 노드를 그다음 배치로. 펜스는 묶음에 하나(끝 번호).
            size_t count = 0;
            for(const VulkanContext::PendingNode& n : nodes) count += n.rides.size() + 1;
            Array<VkSubmitInfo> infos(count);
            const VkPipelineStageFlags rideWaitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            size_t k = 0;
            for(const VulkanContext::PendingNode& n : nodes) {
                for(const VulkanContext::RideBatch& rb : n.rides) {
                    VkSubmitInfo& si = infos[k++];
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.waitSemaphoreCount = rb.wait ? 1 : 0;
                    si.pWaitSemaphores = &rb.wait;
                    si.pWaitDstStageMask = &rideWaitStage;
                    si.commandBufferCount = 1;
                    si.pCommandBuffers = &rb.cmd;
                }
                VkSubmitInfo& si = infos[k++];
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.waitSemaphoreCount = n.wait ? 1 : 0;
                si.pWaitSemaphores = &n.wait;
                si.pWaitDstStageMask = &n.waitStage;
                si.commandBufferCount = 1;
                si.pCommandBuffers = &n.cmd;
                si.signalSemaphoreCount = n.signal ? 1 : 0;
                si.pSignalSemaphores = &n.signal;
            }
            VkResult r = VK_SUCCESS;
            VkFence fence{};
            if(!g.freeFences.empty()) {
                fence = g.freeFences.back();
                g.freeFences.popBack();
            }
            else {
                VkFenceCreateInfo fi{};
                fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                r = vkCreateFence(ctx->device, &fi, nullptr, &fence);
            }
            if(r == VK_SUCCESS) r = vkQueueSubmit(g.queue, static_cast<uint32_t>(infos.size()), infos.data(), fence);
            if(r == VK_ERROR_DEVICE_LOST) detail::reportDeviceLost("vkQueueSubmit", r);
            const uint64_t last = nodes.back().serial;
            if(r == VK_SUCCESS) {
                g.pending.pushBack({ last, fence, true, {}, {}, {} });
                for(const VulkanContext::PendingNode& n : nodes) {
                    for(const VulkanContext::RideBatch& rb : n.rides) {
                        g.pending.back().cmds.pushBack(rb.cmd);
                        if(rb.wait) g.pending.back().semaphores.pushBack(rb.wait);
                    }
                }
                g.submitted = last;
            }
            else {
                // 아무것도 실행되지 않음: 예약 번호를 끝난 것으로 만들어 리소스가 묶이지 않게 하고, 실린 것을 거둠.
                // 화면 노드의 acquire 세마포어는 신호된 채라 화면 노드가 결과를 보고 다시 만듭니다.
                LOGWITH("Graphics queue submission failed:", static_cast<int>(r));
                vkDeviceWaitIdle(ctx->device);   // TQ 가 신호하는 세마포어까지 끝나게
                for(const VulkanContext::PendingNode& n : nodes) {
                    for(const VulkanContext::RideBatch& rb : n.rides) {
                        g.freeCmds.pushBack(rb.cmd);
                        if(rb.wait) vkDestroySemaphore(ctx->device, rb.wait, nullptr);
                    }
                }
                if(fence) g.freeFences.pushBack(fence);   // 신호되지 않은 채라 그대로 다시 씀
                g.submitted = last;
                g.markAllCompleted(ctx->device);
            }
            nodes.clear();
            g.onSubmitted();
            collectRetired();
            return r;
        }

    }

    void detail::flushGraphicsFrame() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {
            LOGWITH("the frame ended while a render pass chain ran only part of its subpasses; closing the chain");
            ctx->openChain->close();
        }
        submitPending();
    }

    // ---- 패스 노드 ----

    void PassGraph::execute() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a pass node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        auto rp = static_cast<RenderPassObject*>(pass.get());
        if(!rp || !isCurrent(rp)) return;
        if(rp->chain) {
            YR_DEBUG_ALERT("PassGraph holds a subpass pass of a render pass chain (use SubpassGraph)");
            return;
        }

        // 노드 상태(명령 풀·슬롯). 디바이스를 다시 만들었으면 새로.
        auto d = data ? static_cast<PassData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new PassData;
            data = static_cast<NodeData*>(d);
        }
        if(d->parallelJob) waitRecording();   // 같은 프레임에 다시 돌면 앞 기록을 거둔 뒤에 일감을 다시 씀
        if(!d->valid()) {
            d->destroy();
            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            if(vkCreateCommandPool(ctx->device, &pi, nullptr, &d->pool) != VK_SUCCESS) {
                d->pool = VK_NULL_HANDLE;
                return;
            }
            d->deviceGeneration = ctx->generation;
            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = d->pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = SLOTS;
            if(vkAllocateCommandBuffers(ctx->device, &ai, cmds) != VK_SUCCESS) {
                LOGWITH("Failed to create per-frame objects of a pass node");
                d->destroy();
                return;
            }
            for(uint32_t i = 0; i < SLOTS; ++i) d->slots[i].cmd = cmds[i];
        }

        // 1. 이 슬롯의 앞선 제출이 끝나기를 기다림(명령 버퍼를 다시 씀). 아직 내지 않았으면 먼저 냄(같은 프레임에 여러 번 돈 경우)
        PassData::Slot& sl = d->slots[d->slot];
        if(sl.serial > ctx->gq.submitted) submitPending();
        if(!ctx->gq.waitFor(ctx->device, sl.serial)) return;

        // 2. 제출 번호 예약과 기록 일감. 같은 패스를 든 병렬 노드가 아직 기록 중이면(같은 타깃) 알리고 그것을 거둔 뒤 직렬로.
        const uint64_t serial = ++ctx->gq.reserved;
        sl.serial = serial;
        d->slot = (d->slot + 1) % SLOTS;
        d->cmd = sl.cmd;
        d->serial = serial;
        d->recorder = recorder;
        d->passRef = pass;
        d->profileName = debugName();
        d->copies.swap(copyRequests);   // 일회성 복사는 이 실행이 소비(핸들은 거둘 때 tick 에서 놓음)
        copyRequests.clear();
        // 다른 패스와 함께 쓰는 이미지(타깃 공유)가 있으면 직렬: 레이아웃 추적이 기록 순서를 따르므로(spec-04q G9b)
        bool parallel = isParallel() && ctx->pool && !rp->sharesImages();
        YR_CAPTURE(parallel = parallel && !detail::gpuCaptureContents();)   // 내용을 담는 동안은 직렬(복사가 tick 의 상태를 씀)
        if(parallel && rp->parallelBusy) {
            LOGWITH("Two parallel pass nodes hold the same render pass; recording the second one serially");
            waitRecording();
            d->passRef = pass;   // waitRecording 이 놓았을 수 있음(같은 노드가 두 번 돈 경우)
            parallel = false;
        }

#if YR_GPU_CAPTURE
        d->captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PASS, debugName(), parallel);
        detail::gpuCaptureTargets(d->captureNode, pass, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = d->captureNode;
#endif

        // 3. 기록 몸통: 명령 버퍼 열기 → 시작 배리어 → 패스 → record → 끝 배리어 → 닫기.
        //    병렬이면 작업 스레드(또는 기다리는 tick)가, 아니면 지금 tick 이 부릅니다. 쓰는 것은 d 와 그 패스(이 노드 것)뿐입니다.
        void (*body)(void*) = [](void* user) {
            auto d = static_cast<PassData*>(user);
            auto rp = static_cast<RenderPassObject*>(d->passRef.get());
            const VkCommandBuffer cmd = d->cmd;
            const uint64_t serial = d->serial;
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(cmd, &bi);
#if YR_GPU_PROFILE
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            rp->profileNode = gp && gp->open ? gp->open(cmd, GpuProfileKind::PASS, d->profileName) : GPU_PROFILE_NONE;
            if(rp->profileNode != GPU_PROFILE_NONE) gp->stamp(cmd, rp->profileNode, false);
            detail::gpuProfileLabelBegin(cmd, d->profileName, GpuProfileKind::PASS);
#endif

            // 시작 배리어: 이전 사용을 기다리며 첨부 레이아웃으로(LOAD 가 아니면 내용을 버림). 레이아웃은 이미지가 따라감(타깃 공유).
            // 첨부마다: 색 첨부(본체·이미지), 고정 기능 결과(평균 색·깊이 resolve — 다 덮으니 버림), 깊이 첨부. 셰이더 resolve 결과는 패스 뒤에.
            const RenderPassCreationOptions& o = rp->options;
            const bool hasDepth = o.depth.format != TextureFormat::NONE;
            const bool msaa = o.sampleCount > 1;
            bool shaderResolved[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            for(uint32_t i = 0; i < rp->shaderResolveCount; ++i) shaderResolved[rp->shaderResolves[i].target] = true;
            VkImageMemoryBarrier barriers[TargetLayout::MAX_COLOR_TARGETS * 2 + 2]{};
            uint32_t barrierCount = 0;
            for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) {
                const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
                if(isDepth ? !hasDepth : t >= rp->colorCount) continue;
                for(uint32_t k = 0; k < 2; ++k) {   // 0 = 첨부, 1 = 고정 기능 결과
                    if(k == 1 && (!msaa || shaderResolved[t])) continue;
                    Texture& tx = isDepth ? (k == 0 ? rp->depthAttachment() : rp->depth) : (k == 0 && msaa ? rp->msaaColors[t] : rp->colors[t]);
                    if(!tx) continue;   // 결과가 없는 MSAA 깊이
                    auto ti = static_cast<TextureObject*>(tx.get());
                    const LoadOp load = isDepth ? o.depth.load : o.color[t].load;
                    const VkImageLayout to = isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    // 텍스처 타깃(spec-38 GB①)은 그 (layer, mip) 하나만, 패스 밖에서 늘 SHADER_READ_ONLY 라 이전 레이아웃이 그것
                    const bool texTarget = rp->textureTarget[t];
                    const VkImageLayout before = texTarget ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : ti->layout;
                    VkImageMemoryBarrier& b = barriers[barrierCount++];
                    b = layoutTransitionBarrier(ti->image, k == 0 && load == LoadOp::LOAD ? before : VK_IMAGE_LAYOUT_UNDEFINED, to,
                        isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                        isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                            : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 1, 1);
                    if(isDepth) b.subresourceRange.aspectMask = rp->depthAspects;
                    if(texTarget) {
                        b.subresourceRange.baseMipLevel = isDepth ? o.depth.mip : o.color[t].mip;
                        b.subresourceRange.baseArrayLayer = isDepth ? o.depth.layer : o.color[t].layer;
                    }
                    else ti->layout = to;
                }
            }
            // 첫 범위: 앞선 첨부 쓰기와 셰이더·복사 읽기(읽기는 접근 마스크 없이 실행 순서만). 둘째 범위: 첨부 단계(깊이 resolve 쓰기는 색 출력 단계).
            vkCmdPipelineBarrier(cmd,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                    | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                0, 0, nullptr, 0, nullptr, barrierCount, barriers);

            // 패스 시작(지울 값 — 칸은 첨부 번호: 색 첨부 0~c-1, 깊이는 depthAttachmentIndex), 뷰포트·가위는 타깃 전체
            VkClearValue clears[TargetLayout::MAX_COLOR_TARGETS * 2 + 2]{};
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                if(formatBaseType(o.color[i].format) != ShaderBaseType::FLOAT) {   // 정수 타깃(spec-04r G10c): 비트 그대로
                    for(int k = 0; k < 4; ++k) clears[i].color.uint32[k] = o.color[i].clearUint[k];
                }
                else for(int k = 0; k < 4; ++k) clears[i].color.float32[k] = o.color[i].clear[k];
            }
            if(hasDepth) clears[rp->depthAttachmentIndex].depthStencil = { o.depth.clearDepth, o.depth.clearStencil };
            VkRenderPassBeginInfo rbi{};
            rbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rbi.renderPass = rp->pass;
            rbi.framebuffer = rp->framebuffer;
            rbi.renderArea = { { 0, 0 }, { o.width, o.height } };
            rbi.clearValueCount = rp->attachmentCount;
            rbi.pClearValues = clears;
            vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
            const VkViewport vp{ 0.0f, 0.0f, float(o.width), float(o.height), 0.0f, 1.0f };
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &rbi.renderArea);
            // 디바이스를 되살린 뒤(spec-62) 아직 그리지 않은 타깃을 이어 그리면(LOAD) 내용이 없으므로 지움 값으로 시작
            VkClearAttachment restarts[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            uint32_t restartCount = 0;
            for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) {
                const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
                if(isDepth ? !hasDepth : t >= rp->colorCount) continue;
                auto ti = static_cast<TextureObject*>((isDepth ? rp->depthAttachment() : msaa ? rp->msaaColors[t] : rp->colors[t]).get());
                if(ti->noContent.empty()) continue;
                const size_t at = !rp->textureTarget[t] ? 0 : isDepth ? size_t(o.depth.layer) * ti->mipLevels + o.depth.mip
                    : size_t(o.color[t].layer) * ti->mipLevels + o.color[t].mip;
                if(!ti->noContent[at]) continue;
                ti->noContent[at] = 0;
                if((isDepth ? o.depth.load : o.color[t].load) != LoadOp::LOAD) continue;
                restarts[restartCount++] = { isDepth ? rp->depthAspects : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), t,
                    clears[isDepth ? rp->depthAttachmentIndex : t] };
            }
            if(restartCount) {
                const VkClearRect all{ rbi.renderArea, 0, 1 };
                vkCmdClearAttachments(cmd, restartCount, restarts, 1, &all);
            }

            // 기록 콜백. 패스와 타깃(본체·결과)에 이 제출의 번호를 찍음
            rp->beginRecording(cmd, serial);
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                static_cast<TextureObject*>(rp->colors[i].get())->graphicsUse = serial;
                if(msaa) static_cast<TextureObject*>(rp->msaaColors[i].get())->graphicsUse = serial;
            }
            if(rp->depth) static_cast<TextureObject*>(rp->depth.get())->graphicsUse = serial;
            if(rp->msaaDepth) static_cast<TextureObject*>(rp->msaaDepth.get())->graphicsUse = serial;
            if(d->recorder) d->recorder->record(d->passRef);
            rp->endRecording();
            vkCmdEndRenderPass(cmd);

            // 셰이더 resolve(spec-04q G9b): 본체 → 셰이더 읽기, 결과 → 첨부(다 덮으니 버림). 대상마다 결과 하나짜리 패스에 전체 화면 삼각형 하나
            if(rp->shaderResolveCount) {
                barrierCount = 0;
                for(uint32_t i = 0; i < rp->shaderResolveCount; ++i) {
                    const RenderPassObject::ShaderResolve& sr = rp->shaderResolves[i];
                    const bool isDepth = sr.target == RenderPassObject::DEPTH_TARGET;
                    auto body = static_cast<TextureObject*>((isDepth ? rp->msaaDepth : rp->msaaColors[sr.target]).get());
                    auto result = static_cast<TextureObject*>((isDepth ? rp->depth : rp->colors[sr.target]).get());
                    const VkImageLayout to = isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    VkImageMemoryBarrier& bb = barriers[barrierCount++];
                    bb = layoutTransitionBarrier(body->image, body->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                    VkImageMemoryBarrier& rb = barriers[barrierCount++];
                    rb = layoutTransitionBarrier(result->image, VK_IMAGE_LAYOUT_UNDEFINED, to, 0,
                        isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 1, 1);
                    if(isDepth) bb.subresourceRange.aspectMask = rb.subresourceRange.aspectMask = rp->depthAspects;
                    body->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    result->layout = to;
                }
                // 첫 범위: 본체의 첨부 쓰기와 결과의 앞선 읽기(셰이더·복사)
                vkCmdPipelineBarrier(cmd,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                        | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                        | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    0, 0, nullptr, 0, nullptr, barrierCount, barriers);
                for(uint32_t i = 0; i < rp->shaderResolveCount; ++i) {
                    const RenderPassObject::ShaderResolve& sr = rp->shaderResolves[i];
                    VkRenderPassBeginInfo ri{};
                    ri.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
                    ri.renderPass = sr.pass;
                    ri.framebuffer = sr.framebuffer;
                    ri.renderArea = rbi.renderArea;
                    vkCmdBeginRenderPass(cmd, &ri, VK_SUBPASS_CONTENTS_INLINE);
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sr.pipeline);
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->resolve.layout, 0, 1, &sr.set, 0, nullptr);
                    vkCmdSetViewport(cmd, 0, 1, &vp);
                    vkCmdSetScissor(cmd, 0, 1, &rbi.renderArea);
                    vkCmdDraw(cmd, 3, 1, 0, 0);
                    vkCmdEndRenderPass(cmd);
                }
            }

            // sampledAfter 타깃(이미지·결과)과 텍스처 타깃(spec-38 GB① — 늘, 그 하위 자원만)을 셰이더 읽기 레이아웃으로.
            // 깊이 결과의 고정 기능 resolve 쓰기는 색 출력 단계·색 첨부 쓰기
            barrierCount = 0;
            VkPipelineStageFlags endSrc = 0;
            for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) {
                const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
                const bool texTarget = rp->textureTarget[t];
                if(isDepth ? !hasDepth || !(o.depth.sampledAfter || o.depth.stencilSampledAfter || texTarget)
                    : t >= rp->colorCount || !(o.color[t].sampledAfter || texTarget)) continue;
                auto ti = static_cast<TextureObject*>((isDepth ? rp->depth : rp->colors[t]).get());
                VkImageMemoryBarrier& b = barriers[barrierCount++];
                b = layoutTransitionBarrier(ti->image,
                    texTarget ? (isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) : ti->layout,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_ACCESS_SHADER_READ_BIT, 1, 1);
                if(isDepth) b.subresourceRange.aspectMask = rp->depthAspects;
                if(texTarget) {
                    b.subresourceRange.baseMipLevel = isDepth ? o.depth.mip : o.color[t].mip;
                    b.subresourceRange.baseArrayLayer = isDepth ? o.depth.layer : o.color[t].layer;
                }
                else ti->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                endSrc |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                if(isDepth) endSrc |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            }
            if(barrierCount) {
                vkCmdPipelineBarrier(cmd, endSrc, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, barrierCount, barriers);
            }

            // 일회성 복사(copyColorAfter·copyDepthAfter): 복사 노드와 같은 기록(앞 전역 배리어, 복사마다 앞뒤 배리어)
            if(!d->copies.empty()) {
                TransferRecording rec;
                rec.cmd = cmd;
                rec.serial = serial;
                rec.used = rp->used;
                rec.begin();
                for(const detail::PassCopyRequest& q : d->copies) {
                    auto c = static_cast<CopyTargetObject*>(q.target.get());
                    if(c && !isCurrent(c)) c = nullptr;
                    const bool isDepth = q.colorIndex == detail::PassCopyRequest::DEPTH;
                    YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, isDepth ? GpuCaptureOp::COPY_DEPTH : GpuCaptureOp::COPY_COLOR);
                               cap.resourceArg("pass", d->passRef); if(!isDepth) cap.uintArg("color", q.colorIndex);
                               cap.resourceArg("target", q.target).uintArg("x", q.x).uintArg("y", q.y);)
                    [[maybe_unused]] const bool copied = isDepth ? rec.copyDepth(rp, c, q.x, q.y) : rec.copyColor(rp, q.colorIndex, c, q.x, q.y);
                    YR_CAPTURE(if(copied) cap.sent();)
                }
            }
            YR_CAPTURE(if(detail::gpuCaptureWants(d->captureNode)) captureNodeContents(cmd, serial, d->captureNode, rp, nullptr);)
#if YR_GPU_PROFILE
            detail::gpuProfileLabelEnd(cmd);
            if(rp->profileNode != GPU_PROFILE_NONE) gp->stamp(cmd, rp->profileNode, true);
            rp->profileNode = GPU_PROFILE_NONE;
#endif
            vkEndCommandBuffer(cmd);
            YR_CAPTURE(detail::gpuCaptureNodeClose(d->captureNode); d->captureNode = nullptr;)
        };

        if(parallel) {
            // 작업 스레드로. 쓴 리소스는 목록에 모으고(rp->used), 제출은 뒤에 도는 노드나 프레임 끝이 함께 냄
            d->parallelJob = true;
            rp->used = &d->used;
            rp->parallelBusy = true;
            ctx->activeJobs.pushBack(d);
            ctx->pendingNodes.pushBack({ d->cmd, serial, {} });
            ctx->pool->push(body, d);
            return;
        }

        // 직렬: tick 에서 기록하고(기록 중 업로드는 이 노드에 실림), 앞의 병렬 노드와 함께 바로 냄
        rp->used = nullptr;
        ctx->recording = true;
        ctx->recordingSerial = serial;
        body(d);
        ctx->recording = false;
        d->cmd = VK_NULL_HANDLE;
        d->passRef = RenderPass{};
        d->copies.clear();
        ctx->pendingNodes.pushBack({ sl.cmd, serial, std::move(ctx->rides) });
        ctx->rides.clear();
        submitPending();
    }

    // =====================================================================
    // 렌더 패스 사슬·서브패스 노드 (spec-06f S7a)
    // =====================================================================
    //
    // 사슬 하나 = VkRenderPass 하나(서브패스 = 사슬의 서브패스, 구조는 ChainPassDescription). 서브패스 노드는 자기 명령 풀의 보조 명령 버퍼에
    // (사슬 렌더 패스, 번호)를 상속해 기록하고(병렬 표시면 작업 스레드), 제출 번호는 아직 정하지 않습니다 — 쓴 리소스는 사슬이 서브패스마다
    // 목록으로 모읍니다. 마지막 서브패스 노드(또는 순서가 어긋나 닫을 때)가 사슬 전용 풀의 주 명령 버퍼에
    //   시작 배리어 → vkCmdBeginRenderPass(SECONDARY) → 서브패스마다 vkCmdExecuteCommands·vkCmdNextSubpass → 끝 → sampledAfter 배리어
    // 를 엮고, 그때 번호를 예약해 모은 리소스·첨부·노드 슬롯에 찍은 뒤 다른 노드처럼 냅니다(submitPending). 번호를 닫을 때 잡으므로 사이에
    // 다른 노드가 돌면 그 노드가 먼저 사슬을 닫아(그 노드의 execute 처음) 제출 순서와 번호 순서가 어긋나지 않습니다.
    // 사슬 밖 동기화는 패스 노드와 같습니다(시작 전 첨부 레이아웃으로, 끝에 sampledAfter 를 셰이더 읽기로). 사슬 안은 서브패스 의존성입니다.

    namespace {
        void destroyChainObject(VulkanObject* o, VmaAllocator vma) {
            auto c = static_cast<ChainObject*>(o);
            if(vma) {
                vkDestroyFramebuffer(ctx->device, c->framebuffer, nullptr);
                vkDestroyRenderPass(ctx->device, c->pass, nullptr);
                vkDestroyRenderPass(ctx->device, c->restartPass, nullptr);
                for(uint32_t k = 0; k < ChainObject::MAX_SUB; ++k) {
                    vkDestroyFramebuffer(ctx->device, c->subFramebuffers[k], nullptr);
                    vkDestroyRenderPass(ctx->device, c->subPasses[k], nullptr);
                }
                vkDestroyImageView(ctx->device, c->depthAttachmentView, nullptr);
                vkDestroyCommandPool(ctx->device, c->pool, nullptr);   // 주 명령 버퍼도 함께
            }
            delete c;   // 첨부 텍스처·서브패스 패스의 참조도 여기서 놓임
        }

        void releaseChainGpu(VulkanObject* o, VmaAllocator) {
            auto c = static_cast<ChainObject*>(o);
            vkDestroyFramebuffer(ctx->device, c->framebuffer, nullptr);
            vkDestroyRenderPass(ctx->device, c->pass, nullptr);
            vkDestroyRenderPass(ctx->device, c->restartPass, nullptr);
            for(uint32_t k = 0; k < ChainObject::MAX_SUB; ++k) {
                vkDestroyFramebuffer(ctx->device, c->subFramebuffers[k], nullptr);
                vkDestroyRenderPass(ctx->device, c->subPasses[k], nullptr);
                c->subFramebuffers[k] = VK_NULL_HANDLE;
                c->subPasses[k] = VK_NULL_HANDLE;
            }
            vkDestroyImageView(ctx->device, c->depthAttachmentView, nullptr);
            vkDestroyCommandPool(ctx->device, c->pool, nullptr);
            c->framebuffer = VK_NULL_HANDLE;
            c->pass = VK_NULL_HANDLE;
            c->restartPass = VK_NULL_HANDLE;
            c->restart = false;
            c->depthAttachmentView = VK_NULL_HANDLE;
            c->pool = VK_NULL_HANDLE;
            for(ChainObject::ChainSlot& sl : c->slots) sl = ChainObject::ChainSlot{};
            c->next = 0;
        }

        void ChainObject::close() {
            if(next == 0) return;
            RenderPassChain keep;   // 닫는 동안 살려 둠(마지막 참조가 열린 사슬 표시였을 수 있음)
            if(ctx->openChain == this) {
                keep = std::move(ctx->openChainRef);
                ctx->openChainRef = RenderPassChain{};
                ctx->openChain = nullptr;
            }
            waitRecording();   // 병렬로 기록한 보조 명령 버퍼가 다 닫혀야 엮을 수 있음
            const uint32_t ran = next;
            next = 0;
            auto clear = [&]() {
                for(uint32_t k = 0; k < MAX_SUB; ++k) {
                    recorded[k] = VK_NULL_HANDLE;
                    recordedSlot[k] = nullptr;
                    used[k].clear();
                }
            };
            if(!isCurrent(this) || !pool) {
                clear();
                return;
            }

            // 1. 이 사슬 슬롯의 앞선 제출이 끝나기를 기다림(주 명령 버퍼를 다시 씀)
            ChainSlot& sl = slots[slot];
            if(sl.serial > ctx->gq.submitted) submitPending();
            if(!ctx->gq.waitFor(ctx->device, sl.serial)) {
                clear();
                return;
            }
            const uint64_t serial = ++ctx->gq.reserved;
            sl.serial = serial;
            slot = (slot + 1) % SLOTS;
            const VkCommandBuffer cmd = sl.cmd;
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(cmd, &bi);
#if YR_GPU_PROFILE
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            if(gp && gp->reset) {   // 서브패스 노드가 잡은 측정 자리를 렌더 패스 밖에서 비움(1차 명령 버퍼는 보조 명령 버퍼를 내는 서브패스 안에서
                                    // vkCmdExecuteCommands 밖의 명령을 못 씀 — 앞뒤 자국·통계는 보조 명령 버퍼가 씀)
                for(uint32_t k = 0; k < ran && k < MAX_SUB; ++k) {
                    if(recorded[k] && profileNode[k] != GPU_PROFILE_NONE) gp->reset(cmd, profileNode[k]);
                }
            }
#endif

            // 2. 시작 배리어: 첨부마다 이전 사용을 기다리며 첨부 레이아웃으로(LOAD 가 아니면 내용을 버림). 첨부 순서는 ChainPassDescription 과 같음
            const bool hasDepth = layout.depth != TextureFormat::NONE;
            VkImageMemoryBarrier barriers[MAX_COLOR * 2 + 1]{};
            VkClearValue clears[MAX_COLOR * 2 + 1]{};
            uint32_t n = 0;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                if(layout.color[a] == TextureFormat::NONE) continue;
                const RenderPassCreationOptions::ColorTarget& o = options.color[a];
                for(int i = 0; i < 4; ++i) clears[n].color.float32[i] = o.clear[i];
                barriers[n++] = layoutTransitionBarrier(static_cast<TextureObject*>(colors[a].get())->image,
                    o.load == LoadOp::LOAD ? colorLayout[a] : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                        | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, 1, 1);
                colorLayout[a] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            if(hasDepth) {
                clears[n].depthStencil = { options.depth.clearDepth, options.depth.clearStencil };
                VkImageMemoryBarrier& b = barriers[n++];
                b = layoutTransitionBarrier(static_cast<TextureObject*>(depth.get())->image,
                    options.depth.load == LoadOp::LOAD ? depthLayout : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 1, 1);
                b.subresourceRange.aspectMask = depthAspects;
                depthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            }
            // resolve 결과(표본 > 1, ChainPassDescription 의 뒤 칸 — 번호 순): 다 덮으므로 내용을 버리고 첨부 레이아웃으로
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                if(!results[a]) continue;
                barriers[n++] = layoutTransitionBarrier(static_cast<TextureObject*>(results[a].get())->image, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 1, 1);
                resultLayout[a] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            vkCmdPipelineBarrier(cmd,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                    | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                    | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, n, barriers);

            // 3. 렌더 패스: 서브패스마다 기록한 보조 명령 버퍼(없으면 빈 서브패스 — 지우기·보존은 그대로)
            VkRenderPassBeginInfo rbi{};
            rbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rbi.renderPass = pass;
            rbi.framebuffer = framebuffer;
            rbi.renderArea = { { 0, 0 }, { options.width, options.height } };
            rbi.clearValueCount = n;
            rbi.pClearValues = clears;
            if(ctx->chainUnmerged) {   // 엮지 않는 판: 서브패스마다 자기 렌더 패스(사이 의존은 패스의 EXTERNAL → 0)
                for(uint32_t k = 0; k < layout.subpassCount; ++k) {
                    rbi.renderPass = subPasses[k];
                    rbi.framebuffer = subFramebuffers[k];
                    rbi.clearValueCount = subClearCount[k];
                    rbi.pClearValues = subClears[k];
                    vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
                    if(k < ran && recorded[k]) vkCmdExecuteCommands(cmd, 1, &recorded[k]);
                    vkCmdEndRenderPass(cmd);
                }
            }
            else {
                if(restart) rbi.renderPass = restartPass;
                restart = false;
                vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
                for(uint32_t k = 0; k < layout.subpassCount; ++k) {
                    if(k) vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
                    if(k < ran && recorded[k]) vkCmdExecuteCommands(cmd, 1, &recorded[k]);
                }
                vkCmdEndRenderPass(cmd);
            }

            // 4. 끝: sampledAfter 첨부를 셰이더 읽기 레이아웃으로
            n = 0;
            VkPipelineStageFlags endSrc = 0;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                if(layout.color[a] == TextureFormat::NONE || !options.color[a].sampledAfter) continue;
                const bool resolved = static_cast<bool>(results[a]);   // 표본 > 1 이면 결과를 읽음
                barriers[n++] = layoutTransitionBarrier(static_cast<TextureObject*>((resolved ? results[a] : colors[a]).get())->image,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                (resolved ? resultLayout[a] : colorLayout[a]) = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                endSrc |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            }
            if(hasDepth && options.depth.sampledAfter) {
                VkImageMemoryBarrier& b = barriers[n++];
                b = layoutTransitionBarrier(static_cast<TextureObject*>(depth.get())->image,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                b.subresourceRange.aspectMask = depthAspects;
                depthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                endSrc |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            }
            if(n) {
                vkCmdPipelineBarrier(cmd, endSrc, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, n, barriers);
            }
#if YR_GPU_CAPTURE
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {   // 사슬 밖에서 이 텍스처를 뜰 때(captureResource·고른 자원) 보는 레이아웃
                if(colors[a]) static_cast<TextureObject*>(colors[a].get())->layout = colorLayout[a];
                if(results[a]) static_cast<TextureObject*>(results[a].get())->layout = resultLayout[a];
            }
            if(depth) static_cast<TextureObject*>(depth.get())->layout = depthLayout;
            if(captureNode && captureEpoch == detail::gpuCaptureEpoch()) captureNodeContents(cmd, serial, captureNode, nullptr, this);
            captureNode = nullptr;
#endif
            vkEndCommandBuffer(cmd);

            // 5. 번호 찍기: 서브패스 기록이 쓴 것, 첨부, 서브패스 패스, 사슬, 보조 명령 버퍼를 기록한 노드 슬롯
            for(uint32_t k = 0; k < MAX_SUB; ++k) {
                for(uint64_t* g : used[k]) *g = yr::max(*g, serial);
                if(recordedSlot[k]) *recordedSlot[k] = serial;
            }
            for(const Texture& t : colors) {
                if(t) static_cast<TextureObject*>(t.get())->graphicsUse = serial;
            }
            for(const Texture& t : results) {
                if(t) static_cast<TextureObject*>(t.get())->graphicsUse = serial;
            }
            if(depth) static_cast<TextureObject*>(depth.get())->graphicsUse = serial;
            for(uint32_t k = 0; k < layout.subpassCount; ++k) static_cast<RenderPassObject*>(passes[k].get())->graphicsUse = serial;
            graphicsUse = serial;
            clear();
            ctx->pendingNodes.pushBack({ cmd, serial, {} });
            submitPending();
        }
    }

    RenderPassChain Graphics::createRenderPassChain(const RenderPassChainCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();

        // ---- 검사: 구성(공용), 크기 한도, 포맷과 용도. 사슬 첨부는 텍스처 타깃(spec-38 GB①)이 될 수 없음 ----
        bool textureGiven = static_cast<bool>(o.depth.texture);
        for(const RenderPassCreationOptions::ColorTarget& c : o.color) textureGiven = textureGiven || c.texture;
        if(textureGiven) {
            LOGWITH("A render pass chain attachment cannot be a texture target");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
            return {};
        }
        detail::ChainLayout layout;
        if(!detail::ChainLayout::build(o, &layout)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.width > ctx->gfxLimits.maxTargetWidth || o.height > ctx->gfxLimits.maxTargetHeight) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TARGET_SIZE);
            return {};
        }
        uint32_t inputs = 0;   // 어느 서브패스든 입력으로 읽는 색 첨부
        for(uint32_t k = 0; k < layout.subpassCount; ++k) inputs |= layout.subpasses[k].inputMask;
        // 사슬 MSAA(spec-04q G9c): 표본 단위 셰이딩이 있어야 함. 결과는 색 평균 resolve 만, 본체를 남기거나 이어 쓰기(LOAD)·깊이 결과는 아직 없음
        const uint32_t samples = layout.samples;
        if(samples > 1) {
            if(!ctx->features.sampleRateShading) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::CHAIN_MULTISAMPLE);
                return {};
            }
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                const RenderPassCreationOptions::ColorTarget& c = o.color[a];
                if(c.format == TextureFormat::NONE) continue;
                if(((layout.resolveMask >> a) & 1u) && c.resolve != ColorResolve::AVERAGE) {
                    LOGWITH("Render pass chain: a multisampled chain resolves colors by AVERAGE only (attachment", a, ")");
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE);
                    return {};
                }
                if(c.keepSamples || c.load == LoadOp::LOAD) {
                    LOGWITH("Render pass chain: a multisampled chain keeps no sample bodies (keepSamples/LOAD, attachment", a, ")");
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                    return {};
                }
                if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_MULTISAMPLE);
                    return {};
                }
            }
            const RenderPassCreationOptions::DepthTarget& d = o.depth;
            if(d.format != TextureFormat::NONE) {
                if(d.store == StoreOp::STORE || d.sampledAfter || d.copySource || d.keepSamples || d.load == LoadOp::LOAD) {
                    LOGWITH("Render pass chain: a multisampled chain has no depth result (store/sampledAfter/copySource/keepSamples/LOAD)");
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                    return {};
                }
                if(!supportsFormat(d.format, FormatUsage::DEPTH_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_MULTISAMPLE);
                    return {};
                }
            }
        }
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
            const RenderPassCreationOptions::ColorTarget& c = o.color[a];
            if(c.format == TextureFormat::NONE) continue;
            if(isDepthFormat(c.format) || toVkFormat(c.format) == VK_FORMAT_UNDEFINED) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(formatBaseType(c.format) != ShaderBaseType::FLOAT) {   // 정수 포맷은 사슬에 아직 없음(spec-04r G10c — 단일 패스만)
                LOGWITH("Render pass chain: integer color formats are not supported in chains");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(c.sampledAfter && !supportsFormat(c.format, FormatUsage::SAMPLED)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
                return {};
            }
            if(c.copySource) {   // 사슬 첨부의 복사·읽기는 아직 없음
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
                return {};
            }
        }
        const RenderPassCreationOptions::DepthTarget& dt = o.depth;
        const bool hasDepth = dt.format != TextureFormat::NONE;
        if(hasDepth && !isDepthFormat(dt.format)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(hasDepth && !supportsFormat(dt.format, FormatUsage::DEPTH_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_DEPTH_TARGET);
            return {};
        }
        if(hasDepth && dt.sampledAfter && !supportsFormat(dt.format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(dt.stencilSampledAfter) {   // 사슬 첨부의 스텐실 읽기는 두지 않음(spec-38 GB④)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
            return {};
        }
        if(hasDepth && dt.copySource) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }

        auto c = makeUnique<ChainObject>();
        c->options = o;
        c->layout = layout;
        c->layoutId = detail::ChainLayout::intern(layout);
        c->depthAspects = hasStencil(dt.format) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
        c->destroy = destroyChainObject;

        // ---- 첨부 이미지: 텍스처 객체로. 사슬 안에서만 쓰는 것(처음 내용 없음, 버림, 사슬 밖에서 안 읽음)은 지연 할당 메모리 ----
        const ChainPassDescription desc(layout);
        VkImageView attachments[ChainPassDescription::MAX_ATT]{};
        VkResult r = VK_SUCCESS;
        const ChainObject* const revived = revivingChain;   // 되살리는 사슬(spec-62): 첨부 텍스처는 이미 제자리에서 살아났음
        for(uint32_t a = 0; a <= TargetLayout::MAX_COLOR_TARGETS && r == VK_SUCCESS; ++a) {
            const bool isDepth = a == TargetLayout::MAX_COLOR_TARGETS;
            const TextureFormat format = isDepth ? dt.format : o.color[a].format;
            if(format == TextureFormat::NONE) continue;
            // 표본 > 1 이면 첨부는 다중 표본 본체라 사슬 밖에서 읽지 않음(sampledAfter 는 resolve 결과 — 아래), 엮으면 늘 버림(지연 할당)
            const bool sampled = samples == 1 && (isDepth ? dt.sampledAfter : o.color[a].sampledAfter);
            const LoadOp load = isDepth ? dt.load : o.color[a].load;
            const StoreOp store = samples > 1 ? StoreOp::DISCARD : isDepth ? dt.store : o.color[a].store;
            if(revived) {
                const Texture& tx = isDepth ? revived->depth : revived->colors[a];
                auto old = static_cast<const TextureObject*>(tx.get());
                VkImageView view = old->view;
                if(isDepth && c->depthAspects != VK_IMAGE_ASPECT_DEPTH_BIT) {
                    VkImageViewCreateInfo vi{};
                    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                    vi.image = old->image;
                    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                    vi.format = old->format;
                    vi.subresourceRange = { c->depthAspects, 0, 1, 0, 1 };
                    r = vkCreateImageView(ctx->device, &vi, nullptr, &c->depthAttachmentView);
                    view = c->depthAttachmentView;
                }
                attachments[isDepth ? desc.depthIndex : desc.attIndex[a]] = view;
                (isDepth ? c->depth : c->colors[a]) = tx;
                (isDepth ? c->depthLayout : c->colorLayout[a]) = old->layout;
                continue;
            }
            const bool input = ((inputs >> a) & 1u) != 0;   // 깊이(a = MAX_COLOR_TARGETS)는 CHAIN_INPUT_DEPTH_BIT 와 같은 자리
            auto t = makeUnique<TextureObject>();
            t->format = toVkFormat(format);
            t->engineFormat = format;
            t->width = o.width;
            t->height = o.height;
            t->target = true;
            t->destroy = destroyTexture;
            VkImageCreateInfo ii{};
            ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ii.imageType = VK_IMAGE_TYPE_2D;
            ii.format = t->format;
            ii.extent = { o.width, o.height, 1 };
            ii.mipLevels = 1;
            ii.arrayLayers = 1;
            ii.samples = static_cast<VkSampleCountFlagBits>(samples);
            ii.tiling = VK_IMAGE_TILING_OPTIMAL;
            ii.usage = (isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
                | (sampled ? VK_IMAGE_USAGE_SAMPLED_BIT : 0) | (input ? VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT : 0);
            YR_CAPTURE(t->copyable = samples == 1 && (store == StoreOp::STORE || sampled) && detail::gpuCapturePrepared();
                       if(t->copyable) ii.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;)
            ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VmaAllocationCreateInfo ai{};
            ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
            r = VK_ERROR_FEATURE_NOT_PRESENT;
            if(ctx->lazyMemory && !ctx->chainUnmerged && store == StoreOp::DISCARD && load != LoadOp::LOAD && !sampled) {   // 엮지 않으면 서브패스 사이에 저장
                ii.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
                ai.usage = VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED;
                r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
                if(r != VK_SUCCESS) ii.usage &= ~VkImageUsageFlags(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
            }
            if(r != VK_SUCCESS) {
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
            }
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = t->image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = t->format;
            vi.subresourceRange = { isDepth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1 };
            if(r == VK_SUCCESS) r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
            t->imageUsage = ii.usage;
            t->samples = ii.samples;
            const uint32_t at = isDepth ? desc.depthIndex : desc.attIndex[a];
            attachments[at] = t->view;
            if(r == VK_SUCCESS && isDepth && c->depthAspects != VK_IMAGE_ASPECT_DEPTH_BIT) {
                vi.subresourceRange.aspectMask = c->depthAspects;
                r = vkCreateImageView(ctx->device, &vi, nullptr, &c->depthAttachmentView);
                attachments[at] = c->depthAttachmentView;
            }
            if(r == VK_SUCCESS && sampled) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) r = VK_ERROR_OUT_OF_HOST_MEMORY;
            }
            if(r != VK_SUCCESS) {
                destroyTexture(t.release(), ctx->vma);
                break;
            }
            t->releaseGpu = releaseTextureGpu;
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            (isDepth ? c->depth : c->colors[a]) = Texture(t.release());
        }
        // ---- resolve 결과(표본 > 1, layout.resolveMask): 단일 표본 색 첨부. sampledAfter 면 샘플 용도·기본 샘플러 ----
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS && r == VK_SUCCESS; ++a) {
            if(!((layout.resolveMask >> a) & 1u)) continue;
            const bool sampled = o.color[a].sampledAfter;
            if(revived) {
                auto old = static_cast<const TextureObject*>(revived->results[a].get());
                if(desc.resolveIndex[a] != VK_ATTACHMENT_UNUSED) attachments[desc.resolveIndex[a]] = old->view;
                c->results[a] = revived->results[a];
                c->resultLayout[a] = old->layout;
                continue;
            }
            auto t = makeUnique<TextureObject>();
            t->format = toVkFormat(o.color[a].format);
            t->engineFormat = o.color[a].format;
            t->width = o.width;
            t->height = o.height;
            t->target = true;
            t->destroy = destroyTexture;
            VkImageCreateInfo ii{};
            ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ii.imageType = VK_IMAGE_TYPE_2D;
            ii.format = t->format;
            ii.extent = { o.width, o.height, 1 };
            ii.mipLevels = 1;
            ii.arrayLayers = 1;
            ii.samples = VK_SAMPLE_COUNT_1_BIT;
            ii.tiling = VK_IMAGE_TILING_OPTIMAL;
            ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (sampled ? VK_IMAGE_USAGE_SAMPLED_BIT : 0);
            YR_CAPTURE(t->copyable = detail::gpuCapturePrepared(); if(t->copyable) ii.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;)
            ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VmaAllocationCreateInfo ai{};
            ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
            ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = t->image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = t->format;
            vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if(r == VK_SUCCESS) r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
            t->imageUsage = ii.usage;
            if(desc.resolveIndex[a] != VK_ATTACHMENT_UNUSED) attachments[desc.resolveIndex[a]] = t->view;
            if(r == VK_SUCCESS && sampled) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) r = VK_ERROR_OUT_OF_HOST_MEMORY;
            }
            if(r != VK_SUCCESS) {
                destroyTexture(t.release(), ctx->vma);
                break;
            }
            t->releaseGpu = releaseTextureGpu;
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            c->results[a] = Texture(t.release());
        }

        // ---- 렌더 패스(호환 구조 + 이 사슬의 불러오기·저장)와 프레임버퍼 ----
        constexpr VkAttachmentLoadOp LOAD_OPS[] = { VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_DONT_CARE };
        constexpr VkAttachmentStoreOp STORE_OPS[] = { VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_DONT_CARE };
        if(r == VK_SUCCESS && !ctx->chainUnmerged) {
            VkAttachmentDescription att[ChainPassDescription::MAX_ATT]{};
            std::memcpy(att, desc.att, sizeof(att));
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                if(desc.attIndex[a] == VK_ATTACHMENT_UNUSED) continue;
                // sampledAfter 는 사슬 뒤에 읽으므로 저장(DISCARD 를 줬어도). 표본 > 1 이면 본체는 버리고 resolve 결과를 저장
                const StoreOp store = samples > 1 ? StoreOp::DISCARD : o.color[a].sampledAfter ? StoreOp::STORE : o.color[a].store;
                att[desc.attIndex[a]].loadOp = LOAD_OPS[static_cast<size_t>(o.color[a].load)];
                att[desc.attIndex[a]].storeOp = STORE_OPS[static_cast<size_t>(store)];
                if(desc.resolveIndex[a] != VK_ATTACHMENT_UNUSED) att[desc.resolveIndex[a]].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            }
            if(hasDepth) {
                const StoreOp store = samples > 1 ? StoreOp::DISCARD : dt.sampledAfter ? StoreOp::STORE : dt.store;
                const bool stencil = hasStencil(dt.format);
                att[desc.depthIndex].loadOp = LOAD_OPS[static_cast<size_t>(dt.load)];
                att[desc.depthIndex].storeOp = STORE_OPS[static_cast<size_t>(store)];
                att[desc.depthIndex].stencilLoadOp = stencil ? LOAD_OPS[static_cast<size_t>(dt.load)] : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                att[desc.depthIndex].stencilStoreOp = stencil ? STORE_OPS[static_cast<size_t>(store)] : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            }
            VkRenderPassCreateInfo info = desc.info;
            info.pAttachments = att;
            r = vkCreateRenderPass(ctx->device, &info, nullptr, &c->pass);
            for(uint32_t i = 0; revived && i < desc.attCount; ++i) {   // 되살린 사슬의 첫 실행: 이어 그릴 내용이 없으므로 지움 값으로
                if(att[i].loadOp != VK_ATTACHMENT_LOAD_OP_LOAD) continue;
                att[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                if(att[i].stencilLoadOp == VK_ATTACHMENT_LOAD_OP_LOAD) att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                c->restart = true;
            }
            if(r == VK_SUCCESS && c->restart) r = vkCreateRenderPass(ctx->device, &info, nullptr, &c->restartPass);
        }
        if(r == VK_SUCCESS && !ctx->chainUnmerged) {
            VkFramebufferCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fi.renderPass = c->pass;
            fi.attachmentCount = desc.attCount;
            fi.pAttachments = attachments;
            fi.width = o.width;
            fi.height = o.height;
            fi.layers = 1;
            r = vkCreateFramebuffer(ctx->device, &fi, nullptr, &c->framebuffer);
        }
        // ---- 엮지 않는 판(YR_CHAIN_UNMERGED): 서브패스마다 그 서브패스가 참조하는 첨부만의 렌더 패스·프레임버퍼 ----
        // 첨부는 처음 참조하는 서브패스가 사슬의 불러오기로, 뒤는 LOAD. 마지막으로 참조하는 서브패스가 사슬의 저장으로(sampledAfter 면 저장),
        // 앞은 STORE(다음 패스가 다시 불러옴) — 서브패스 사이에 첨부가 메모리를 거칩니다.
        if(r == VK_SUCCESS && ctx->chainUnmerged) {
            constexpr uint32_t MAX_COLOR = TargetLayout::MAX_COLOR_TARGETS;
            uint32_t first[MAX_COLOR + 1], last[MAX_COLOR + 1];
            for(uint32_t i = 0; i <= MAX_COLOR; ++i) { first[i] = UINT32_MAX; last[i] = 0; }
            for(uint32_t k = 0; k < layout.subpassCount; ++k) {
                const detail::ChainLayout::Subpass& s = layout.subpasses[k];
                for(uint32_t a = 0; a <= MAX_COLOR; ++a) {
                    const bool refd = a == MAX_COLOR ? s.depth != SubpassDepth::NONE : (((s.colorMask | s.inputMask) >> a) & 1u) != 0;
                    if(!refd) continue;
                    first[a] = yr::min(first[a], k);
                    last[a] = yr::max(last[a], k);
                }
            }
            for(uint32_t k = 0; r == VK_SUCCESS && k < layout.subpassCount; ++k) {
                const ChainPassDescription d(layout, k);
                VkAttachmentDescription att[ChainPassDescription::MAX_ATT]{};
                VkImageView views[ChainPassDescription::MAX_ATT]{};
                std::memcpy(att, d.att, sizeof(att));
                for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                    if(d.resolveIndex[a] != VK_ATTACHMENT_UNUSED) {   // 표본 > 1: 이 서브패스가 a 를 마지막으로 씀 — resolve 결과를 저장
                        att[d.resolveIndex[a]].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                        views[d.resolveIndex[a]] = static_cast<TextureObject*>(c->results[a].get())->view;
                    }
                    const uint32_t i = d.attIndex[a];
                    if(i == VK_ATTACHMENT_UNUSED) continue;
                    const StoreOp store = samples > 1 ? StoreOp::DISCARD : o.color[a].sampledAfter ? StoreOp::STORE : o.color[a].store;
                    att[i].loadOp = k == first[a] ? LOAD_OPS[static_cast<size_t>(o.color[a].load)] : VK_ATTACHMENT_LOAD_OP_LOAD;
                    att[i].storeOp = k == last[a] ? STORE_OPS[static_cast<size_t>(store)] : VK_ATTACHMENT_STORE_OP_STORE;
                    views[i] = attachments[desc.attIndex[a]];
                    for(int ch = 0; ch < 4; ++ch) c->subClears[k][i].color.float32[ch] = o.color[a].clear[ch];
                }
                if(d.depthIndex != VK_ATTACHMENT_UNUSED) {
                    const uint32_t i = d.depthIndex;
                    const StoreOp store = samples > 1 ? StoreOp::DISCARD : dt.sampledAfter ? StoreOp::STORE : dt.store;
                    const bool stencil = hasStencil(dt.format);
                    const VkAttachmentLoadOp lo = k == first[MAX_COLOR] ? LOAD_OPS[static_cast<size_t>(dt.load)] : VK_ATTACHMENT_LOAD_OP_LOAD;
                    const VkAttachmentStoreOp so = k == last[MAX_COLOR] ? STORE_OPS[static_cast<size_t>(store)] : VK_ATTACHMENT_STORE_OP_STORE;
                    att[i].loadOp = lo;
                    att[i].storeOp = so;
                    att[i].stencilLoadOp = stencil ? lo : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    att[i].stencilStoreOp = stencil ? so : VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    views[i] = attachments[desc.depthIndex];
                    c->subClears[k][i].depthStencil = { dt.clearDepth, dt.clearStencil };
                }
                c->subClearCount[k] = d.attCount;
                VkRenderPassCreateInfo info = d.info;
                info.pAttachments = att;
                r = vkCreateRenderPass(ctx->device, &info, nullptr, &c->subPasses[k]);
                if(r != VK_SUCCESS) break;
                VkFramebufferCreateInfo fi{};
                fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                fi.renderPass = c->subPasses[k];
                fi.attachmentCount = d.attCount;
                fi.pAttachments = views;
                fi.width = o.width;
                fi.height = o.height;
                fi.layers = 1;
                r = vkCreateFramebuffer(ctx->device, &fi, nullptr, &c->subFramebuffers[k]);
            }
        }
        // ---- 엮어 내는 주 명령 버퍼(사슬 전용 풀) ----
        if(r == VK_SUCCESS) {
            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            r = vkCreateCommandPool(ctx->device, &pi, nullptr, &c->pool);
        }
        if(r == VK_SUCCESS) {
            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = c->pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = SLOTS;
            r = vkAllocateCommandBuffers(ctx->device, &ai, cmds);
            for(uint32_t i = 0; r == VK_SUCCESS && i < SLOTS; ++i) c->slots[i].cmd = cmds[i];
        }
        // ---- sampledAfter 첨부는 처음부터 셰이더 읽기 레이아웃으로(createRenderPass 와 같음) ----
        if(r == VK_SUCCESS && !revived) {
            VkImageMemoryBarrier inits[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            TextureObject* targets[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            uint32_t n = 0;
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                if(o.color[a].format == TextureFormat::NONE || !o.color[a].sampledAfter) continue;
                const bool resolved = static_cast<bool>(c->results[a]);
                targets[n] = static_cast<TextureObject*>((resolved ? c->results[a] : c->colors[a]).get());
                inits[n] = layoutTransitionBarrier(targets[n]->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    0, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                ++n;
                (resolved ? c->resultLayout[a] : c->colorLayout[a]) = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
            if(hasDepth && dt.sampledAfter) {
                targets[n] = static_cast<TextureObject*>(c->depth.get());
                inits[n] = layoutTransitionBarrier(targets[n]->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    0, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                inits[n++].subresourceRange.aspectMask = c->depthAspects;
                c->depthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
            if(n) r = openUploadCmd();
            if(n && r == VK_SUCCESS) {
                UploadRecorder& u = ctx->upload;
                if(ctx->hasTransferQueue) u.acquireImages.insert(u.acquireImages.end(), inits, inits + n);
                else vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, n, inits);
                for(uint32_t i = 0; i < n; ++i) {
                    targets[i]->uploadSerial = UNSUBMITTED;
                    u.stamps.pushBack(targets[i]);
                }
                r = finishCreationUpload();
            }
        }
        // ---- 서브패스마다 원시 함수 상태(RenderPassObject). 자기 VkRenderPass 없이 사슬 첨부를 칸 = 첨부 번호로 듦 ----
        for(uint32_t k = 0; r == VK_SUCCESS && k < layout.subpassCount; ++k) {
            auto p = makeUnique<RenderPassObject>();
            p->options.width = o.width;
            p->options.height = o.height;
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                p->options.color[a] = o.color[a];
                p->colors[a] = c->colors[a];
            }
            p->options.depth = dt;
            p->depth = c->depth;
            p->depthAspects = c->depthAspects;
            p->colorCount = TargetLayout::MAX_COLOR_TARGETS;
            p->layout = layout.targetLayout(c->layoutId, k);
            p->extent = { o.width, o.height };
            p->chain = c.get();
            p->subpass = k;
            p->destroy = destroyRenderPassObject;
            p->releaseGpu = releaseRenderPassGpu;
            p->generation = ctx->generation;
            ctx->live.link(p.get());
            c->passes[k] = RenderPass(p.release());
        }
        if(r != VK_SUCCESS) {
            destroyChainObject(c.release(), ctx->vma);
            failVk(r);
            return {};
        }
        c->releaseGpu = releaseChainGpu;
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        RenderPassChain created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void RenderPassChain::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        disposeObject(static_cast<VulkanObject*>(get()));
    }

    uint32_t RenderPassChain::width() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return 0; }
        return c->options.width;
    }

    uint32_t RenderPassChain::height() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return 0; }
        return c->options.height;
    }

    uint32_t RenderPassChain::subpassCount() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return 0; }
        return c->layout.subpassCount;
    }

    RenderPass RenderPassChain::pass(uint32_t subpass) const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || subpass >= c->layout.subpassCount) return {};
        return c->passes[subpass];
    }

    Texture RenderPassChain::colorTarget(uint32_t i) const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || i >= TargetLayout::MAX_COLOR_TARGETS || !c->options.color[i].sampledAfter) return {};
        return c->layout.samples > 1 ? c->results[i] : c->colors[i];   // 표본 > 1 이면 resolve 결과(spec-04q G9c)
    }

    Texture RenderPassChain::depthTarget() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || !c->options.depth.sampledAfter) return {};
        return c->depth;
    }

    bool RenderPassChain::merged() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPassChain handle"); }
        return !ctx || !ctx->chainUnmerged;   // 시험용 YR_CHAIN_UNMERGED 이면 서브패스마다 따로 렌더 패스
    }

    void SubpassGraph::execute() {
        if(!ctx || !ctx->device) return;
        auto c = static_cast<ChainObject*>(chain.get());
        if(!c || !isCurrent(c)) return;
        if(subpass >= c->layout.subpassCount) {
            YR_DEBUG_ALERT("SubpassGraph: subpass", subpass, "is outside its render pass chain");
            return;
        }
        // ---- 순서(yr_gfx_pass.h 사슬 절): 다른 사슬이 열려 있으면 닫고, 번호가 다음 것이 아니면 열린 사슬을 닫고 0 이 아니면 건너뜀 ----
        if(ctx->openChain && ctx->openChain != c) {
            LOGWITH("a subpass node of another chain ran inside an open render pass chain; closing that chain");
            ctx->openChain->close();
        }
        if(subpass != c->next) {
            if(c->next != 0) {
                LOGWITH("render pass chain: subpass", subpass, "ran while subpass", c->next, "was expected; closing the chain");
                c->close();
            }
            if(subpass != 0) {
                LOGWITH("render pass chain: subpass", subpass, "ran without the earlier subpasses; skipped");
                return;
            }
        }

        // ---- 노드 상태(명령 풀·슬롯의 보조 명령 버퍼). 디바이스를 다시 만들었으면 새로 ----
        auto d = data ? static_cast<PassData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new PassData;
            data = static_cast<NodeData*>(d);
        }
        if(d->parallelJob) waitRecording();
        if(!d->valid()) {
            d->destroy();
            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            if(vkCreateCommandPool(ctx->device, &pi, nullptr, &d->pool) != VK_SUCCESS) {
                d->pool = VK_NULL_HANDLE;
                return;
            }
            d->deviceGeneration = ctx->generation;
            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = d->pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
            ai.commandBufferCount = SLOTS;
            if(vkAllocateCommandBuffers(ctx->device, &ai, cmds) != VK_SUCCESS) {
                LOGWITH("Failed to create per-frame objects of a subpass node");
                d->destroy();
                return;
            }
            for(uint32_t i = 0; i < SLOTS; ++i) d->slots[i].cmd = cmds[i];
        }
        // 이 슬롯의 보조 명령 버퍼를 실은 앞선 제출이 끝나기를 기다림
        PassData::Slot& sl = d->slots[d->slot];
        if(sl.serial > ctx->gq.submitted) submitPending();
        if(!ctx->gq.waitFor(ctx->device, sl.serial)) return;
        d->slot = (d->slot + 1) % SLOTS;
        d->cmd = sl.cmd;
        d->serial = 0;   // 제출 번호는 사슬을 닫을 때
        d->recorder = recorder;
        d->passRef = c->passes[subpass];
        d->copies.clear();
        auto rp = static_cast<RenderPassObject*>(d->passRef.get());
        c->recorded[subpass] = sl.cmd;
        c->recordedSlot[subpass] = &sl.serial;
#if YR_GPU_PROFILE
        {
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            c->profileNode[subpass] = gp && gp->open ? gp->open(nullptr, GpuProfileKind::SUBPASS, debugName()) : GPU_PROFILE_NONE;
            rp->profileNode = c->profileNode[subpass];   // 보조 명령 버퍼 안 구간이 씀
            rp->profileLabel = debugName();              // 보조 명령 버퍼 안 패스 표시(③a — 기록 동안 노드가 살아 있음)
        }
#endif
        bool parallel = isParallel() && ctx->pool && !rp->parallelBusy;
#if YR_GPU_CAPTURE
        parallel = parallel && !detail::gpuCaptureContents();   // 내용을 담는 동안은 직렬
        d->captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::SUBPASS, debugName(), parallel);
        if(subpass == 0) c->captureNode = nullptr;
        if(detail::gpuCaptureWants(d->captureNode)) {
            c->captureNode = d->captureNode;
            c->captureEpoch = detail::gpuCaptureEpoch();
        }
        detail::gpuCaptureTargets(d->captureNode, d->passRef, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = d->captureNode;
#endif
        c->used[subpass].clear();
        rp->used = &c->used[subpass];   // 번호를 아직 모르므로 쓴 리소스는 사슬이 모음(닫을 때 찍음)
        if(subpass == 0) {
            ctx->openChain = c;
            ctx->openChainRef = chain;
        }
        c->next = subpass + 1;

        // ---- 기록 몸통: 사슬 렌더 패스·번호를 상속한 보조 명령 버퍼. 병렬이면 작업 스레드가, 아니면 지금 tick 이 부릅니다 ----
        void (*body)(void*) = [](void* user) {
            auto d = static_cast<PassData*>(user);
            auto rp = static_cast<RenderPassObject*>(d->passRef.get());
            const ChainObject* c = rp->chain;
            VkCommandBufferInheritanceInfo inh{};
            inh.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
            inh.renderPass = ctx->chainUnmerged ? c->subPasses[rp->subpass] : c->pass;
            inh.subpass = ctx->chainUnmerged ? 0 : rp->subpass;
            inh.framebuffer = ctx->chainUnmerged ? c->subFramebuffers[rp->subpass] : c->framebuffer;
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
            bi.pInheritanceInfo = &inh;
            vkBeginCommandBuffer(d->cmd, &bi);
            const VkViewport vp{ 0.0f, 0.0f, float(c->options.width), float(c->options.height), 0.0f, 1.0f };
            const VkRect2D area{ { 0, 0 }, { c->options.width, c->options.height } };
            vkCmdSetViewport(d->cmd, 0, 1, &vp);
            vkCmdSetScissor(d->cmd, 0, 1, &area);
#if YR_GPU_PROFILE
            // GPU 측정: 서브패스 앞뒤 자국·통계는 이 보조 명령 버퍼 안에(자리는 사슬을 닫을 때 렌더 패스 앞에서 비움)
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            const uint32_t profileNode = rp->profileNode;
            if(gp && gp->stamp && profileNode != GPU_PROFILE_NONE) gp->stamp(d->cmd, profileNode, false);
            detail::gpuProfileLabelBegin(d->cmd, rp->profileLabel, GpuProfileKind::SUBPASS);
#endif
            rp->beginRecording(d->cmd, rp->graphicsUse);   // 번호는 그대로 두고(used 로 모음) 기록 상태만 비움
            if(d->recorder) d->recorder->record(d->passRef);
            rp->endRecording();
#if YR_GPU_PROFILE
            detail::gpuProfileLabelEnd(d->cmd);
            if(gp && gp->stamp && profileNode != GPU_PROFILE_NONE) gp->stamp(d->cmd, profileNode, true);
#endif
            vkEndCommandBuffer(d->cmd);
            YR_CAPTURE(detail::gpuCaptureNodeClose(d->captureNode); d->captureNode = nullptr;)
        };

        if(parallel) {
            // 작업 스레드로. 닫기(waitRecording)가 거둡니다
            d->parallelJob = true;
            rp->parallelBusy = true;
            ctx->activeJobs.pushBack(d);
            ctx->pool->push(body, d);
        }
        else {
            body(d);
            rp->used = nullptr;
            d->cmd = VK_NULL_HANDLE;
            d->passRef = RenderPass{};
        }
        if(subpass + 1 == c->layout.subpassCount) c->close();
    }

    // =====================================================================
    // 컴퓨트 패스·노드 (spec-04j G5b)
    // =====================================================================
    //
    // 컴퓨트 노드는 패스 노드와 같은 그래픽스 큐에 같은 꼴(슬롯 펜스, 기록 중 rides, 예상 번호)로 냅니다. 렌더 패스·첨부가 없어
    // 배리어는 메모리·실행 배리어뿐입니다(저장 텍스처는 늘 GENERAL 이라 레이아웃 전이가 없음).
    //   시작 전: 앞선 셰이더 단계(정점·조각·컴퓨트)가 끝난 뒤 컴퓨트를 시작하는 실행 배리어. 앞 노드가 읽던 것을 이 노드가 덮어쓰는
    //            경우(읽기 뒤 쓰기)는 실행 순서만 있으면 됩니다. 앞선 쓰기는 그 쓰기를 한 쪽(컴퓨트 노드 끝, 업로드)이 이미 넘겼습니다.
    //   끝난 뒤: 쓰는 자리(readonly 가 아닌 저장 버퍼·저장 텍스처)가 든 세트로 디스패치했으면, 셰이더 쓰기를 뒤의 셰이더 읽기·쓰기에
    //            보이게 하는 전역 메모리 배리어 하나. 리소스마다가 아니라 전역이라 쓴 리소스 목록이 필요 없습니다.
    // 한 노드 안의 디스패치 사이는 콜백이 memoryBarrier 로 직접 칩니다(엔진은 짐작하지 않음, yr_gfx_pass.h).

    namespace {
        /// 컴퓨트 노드의 백엔드 상태: 패스 노드와 같은 명령 풀·슬롯에 기록 상태를 더합니다. ComputePass 의 state 가 이것을 가리킵니다.
        /// 기록 중 여부·명령 버퍼·예약 번호는 기반(PassData)의 cmd·serial 을 씁니다.
        struct ComputeData : PassData {
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            ComputeRecorder* computeRecorder = nullptr;
            const ComputePipelineObject* pipeline = nullptr;
            RenderPassObject::WantedSet wanted[SHADER_SET_COUNT];   // 패스와 같은 규칙(정해 두고 디스패치 직전에 묶음)
            RenderPassObject::BoundSet bound[SHADER_SET_COUNT];
            bool wrote = false;                        // 쓰는 저장 자리가 든 세트로 디스패치함 → 노드 끝에서 넘김
            // ---- 가속 구조 빌드(spec-09a RT2, 직렬 노드만) ----
            Array<AccelObject*> builds;          // 모은 빌드(memoryBarrier·dispatch·기록 끝에서 명령 하나로)
            bool buildBarrier = false;                 // 이 기록의 첫 빌드 앞 전역 배리어를 쳤음
            bool built = false;                        // 빌드를 기록함 → 노드 끝에서 넘김

            /// 리소스의 graphicsUse 에 이 기록의 번호를 찍습니다(병렬이면 목록에 모아 waitRecording 이 찍음 — RenderPassObject::markUsed 와 같음).
            void markUsed(uint64_t& graphicsUse) {
                if(parallelJob) used.pushBack(&graphicsUse);
                else graphicsUse = serial;
            }

            /// 모은 빌드를 명령 하나로 기록합니다(머리말 "가속 구조"). 없으면 아무것도 안 함.
            void flushBuilds() {
                if(builds.empty()) return;
                if(!buildBarrier) {   // 앞선 모든 쓰기(메시 업로드·컴퓨트) → 빌드 입력 읽기, 앞선 훑기 → 다시 빌드(쓰기)
                    VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
                    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
                    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0,
                        1, &mb, 0, nullptr, 0, nullptr);
                    buildBarrier = true;
                }
                const size_t n = builds.size();
                // 스크래치: 묶음 하나, 칸마다 장치 정렬
                const VkDeviceSize align = ctx->rq.scratchAlignment;
                Array<VkDeviceSize> offsets(n);
                VkDeviceSize total = 0;
                for(size_t i = 0; i < n; ++i) {
                    offsets[i] = alignUp(total, align);
                    total = offsets[i] + yr::max<VkDeviceSize>(builds[i]->updateMode ? builds[i]->updateScratch : builds[i]->buildScratch, 1);
                }
                auto scratch = makeUnique<StagingObject>();
                VkBufferCreateInfo bi{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
                bi.size = total;
                bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
                bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                VmaAllocationCreateInfo ai{};
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                if(vmaCreateBufferWithAlignment(ctx->vma, &bi, &ai, align, &scratch->buffer, &scratch->alloc, nullptr) != VK_SUCCESS) {
                    LOGWITH("Failed to allocate acceleration structure build scratch of", static_cast<uint64_t>(total), "bytes; builds skipped");
                    for(AccelObject* a : builds) a->built = false;
                    builds.clear();
                    return;
                }
                VkBufferDeviceAddressInfo bai{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
                bai.buffer = scratch->buffer;
                const VkDeviceAddress scratchAddress = ctx->rq.getBufferDeviceAddress(ctx->device, &bai);

                Array<VkAccelerationStructureGeometryKHR> geometries(n);
                Array<VkAccelerationStructureBuildGeometryInfoKHR> infos(n);
                Array<VkAccelerationStructureBuildRangeInfoKHR> ranges(n);
                Array<const VkAccelerationStructureBuildRangeInfoKHR*> rangePointers(n);
                size_t m = 0;
                for(size_t i = 0; i < n; ++i) {
                    AccelObject* a = builds[i];
                    VkAccelerationStructureGeometryKHR& g = geometries[m];
                    g = VkAccelerationStructureGeometryKHR{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
                    g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
                    VkAccelerationStructureBuildGeometryInfoKHR& info = infos[m];
                    info = VkAccelerationStructureBuildGeometryInfoKHR{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
                    info.mode = a->updateMode ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
                    info.srcAccelerationStructure = a->updateMode ? a->handle : VK_NULL_HANDLE;   // 갱신은 제자리
                    info.dstAccelerationStructure = a->handle;
                    info.geometryCount = 1;
                    info.pGeometries = &g;
                    info.scratchData.deviceAddress = scratchAddress + offsets[i];
                    ranges[m] = VkAccelerationStructureBuildRangeInfoKHR{};
                    if(a->kind == AccelerationStructureKind::BOTTOM_LEVEL) {
                        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                        g.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
                        g.geometry.triangles.vertexFormat = a->vertexFormat;
                        g.geometry.triangles.vertexData.deviceAddress = a->vertexAddress;
                        g.geometry.triangles.vertexStride = a->vertexStride;
                        g.geometry.triangles.maxVertex = a->maxVertex;
                        g.geometry.triangles.indexType = a->indexType;
                        g.geometry.triangles.indexData.deviceAddress = a->indexAddress;
                        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
                        info.flags = a->allowUpdate ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR
                                                    : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
                        ranges[m].primitiveCount = a->primitiveCount;
                        a->updateMode = false;
                        markUsed(static_cast<BufferObject*>(a->mesh.get())->graphicsUse);
                    }
                    else {
                        // 인스턴스 버퍼: GPU 가 다 읽은 사본(없으면 상한까지 늘리고, 그다음엔 가장 먼저 끝날 것을 기다림)에 그림자를 통째로
                        QueueTimeline& gq = ctx->gq;
                        uint32_t pick = UINT32_MAX;
                        for(uint32_t c = 0; c < a->copyCount && pick == UINT32_MAX; ++c) {
                            if(gq.isDone(ctx->device, a->copies[c].graphicsUse)) pick = c;
                        }
                        if(pick == UINT32_MAX && a->copyCount < Graphics::MAX_RING_COPIES) {
                            BufferCopy& c = a->copies[a->copyCount];
                            if(createVkBuffer(VkDeviceSize(a->capacity) * sizeof(VkAccelerationStructureInstanceKHR),
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true,
                                &c.buffer, &c.alloc, &c.mapped) == VK_SUCCESS) {
#if YR_GPU_PROFILE
                                nameVk(a->debugName.cStr(), GpuDebugObjectType::BUFFER, c.buffer);   // 늘어난 인스턴스 버퍼 사본(③a)
#endif
                                pick = a->copyCount++;
                            }
                            else c = BufferCopy{};
                        }
                        if(pick == UINT32_MAX && a->copyCount) {
                            uint32_t oldest = 0;
                            for(uint32_t c = 1; c < a->copyCount; ++c) {
                                if(a->copies[c].graphicsUse < a->copies[oldest].graphicsUse) oldest = c;
                            }
                            if(gq.waitFor(ctx->device, a->copies[oldest].graphicsUse)) pick = oldest;
                        }
                        if(pick == UINT32_MAX) {
                            YR_DEBUG_ALERT("no instance buffer copy for a top level build; skipped");
                            a->built = false;
                            continue;
                        }
                        BufferCopy& c = a->copies[pick];
                        const size_t bytes = a->shadow.size() * sizeof(VkAccelerationStructureInstanceKHR);
                        if(bytes) {
                            std::memcpy(c.mapped, a->shadow.data(), bytes);
                            vmaFlushAllocation(ctx->vma, c.alloc, 0, bytes);
                        }
                        markUsed(c.graphicsUse);
                        VkBufferDeviceAddressInfo ib{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
                        ib.buffer = c.buffer;
                        g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
                        g.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
                        g.geometry.instances.arrayOfPointers = VK_FALSE;
                        g.geometry.instances.data.deviceAddress = ctx->rq.getBufferDeviceAddress(ctx->device, &ib);
                        info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
                        info.flags = a->fastTrace ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR
                                                  : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
                        ranges[m].primitiveCount = static_cast<uint32_t>(a->shadow.size());
                        // 지난 구조가 가리키던 BLAS 는 이 빌드 노드가 끝난 뒤에 놓습니다(그 구조를 훑던 그리기는 모두 앞 번호).
                        if(!a->builtRefs.empty()) {
                            auto holder = makeUnique<AccelRefsObject>();
                            holder->refs.swap(a->builtRefs);
                            holder->destroy = destroyAccelRefs;
                            holder->generation = ctx->generation;
                            holder->graphicsUse = serial;
                            ctx->releaseWhenDone(holder.release());
                        }
                        a->builtRefs = a->refs;   // 공유(참조 수 올림 하나) — BLAS 가 바뀌어 refs 를 고칠 때 그쪽이 떼어 냄
                        a->dirty = false;
                    }
                    markUsed(a->graphicsUse);
                    rangePointers[m] = &ranges[m];
                    info.pGeometries = &geometries[m];
                    ++m;
                }
                if(m) ctx->rq.cmdBuild(cmd, static_cast<uint32_t>(m), infos.data(), rangePointers.data());
                scratch->destroy = destroyStaging;
                scratch->generation = ctx->generation;
                scratch->graphicsUse = serial;
                ctx->releaseWhenDone(scratch.release());   // 이 노드를 내고 끝나면 놓임
                built = built || m > 0;
                builds.clear();
                ++ctx->rq.batch;
            }
        };
    }

    void ComputePass::bindPipeline(const ComputePipeline& pipeline) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::bindPipeline outside recording"); return; }
        auto po = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!po || !isCurrent(po)) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(po, "ComputePipeline");
            YR_DEBUG_ALERT("empty or stale ComputePipeline handle");
            d->pipeline = nullptr;
            return;
        }
        if(d->pipeline == po) {   // 같은 파이프라인은 생략
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;
        }
        vkCmdBindPipeline(d->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, po->pipeline);
        d->markUsed(const_cast<ComputePipelineObject*>(po)->graphicsUse);
        d->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("ComputePass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !isCurrent(s)) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s, "ShaderResourceSet");
            YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle");
            d->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        // RenderPass::bindSet 과 같은 규칙: 동적 UBO 먼저, 이어서 동적 저장 버퍼마다 칸 번호 하나
        const uint32_t nu = static_cast<uint32_t>(s->dynamicUniformBuffers.size());
        const uint32_t n = nu + static_cast<uint32_t>(s->dynamicStorageBuffers.size());
        if(dynamicIndexCount != n || (n && !dynamicIndices)) {
            YR_DEBUG_ALERT("ComputePass::bindSet needs", n, "dynamic indices, got", dynamicIndexCount);
            return;
        }
        if(n > RenderPassObject::MAX_DYNAMIC_OFFSETS) { YR_DEBUG_ALERT("too many dynamic buffers in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.offsetCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(i < nu ? s->dynamicUniformBuffers[i].get() : s->dynamicStorageBuffers[i - nu].get());
            if(dynamicIndices[i] >= b->elementCount) {
                YR_DEBUG_ALERT("dynamic index", dynamicIndices[i], "out of range for a buffer of", b->elementCount, "elements");
                return;
            }
            w.offsets[i] = dynamicIndices[i] * b->elementStride;
        }
        d->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, dynamicIndices); cap.sent();)
    }

    void ComputePass::bindTable(uint32_t slot, const TextureTable& table) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_TABLE); cap.uintArg("slot", slot).resourceArg("table", table);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::bindTable outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("ComputePass::bindTable slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(table.get());
        if(!s || !isCurrent(s) || !s->table) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s && !isCurrent(s) ? s : nullptr, "TextureTable");
            YR_DEBUG_ALERT("empty or stale TextureTable handle");
            d->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        RenderPassObject::WantedSet w;
        w.set = s;
        d->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, nullptr); cap.sent();)
    }

    void ComputePass::push(const void* data, uint32_t size, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::PUSH); cap.uintArg("offset", offset).bytesArg("data", data, size);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::push outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::push without a pipeline"); return; }
        const LayoutCache::PipelineLayoutEntry* l = d->pipeline->layout;
        if(!data || size == 0 || offset % 4 || size % 4 || offset > l->pushSize || size > l->pushSize - offset) {
            YR_DEBUG_ALERT("ComputePass::push range", offset, "+", size, "does not fit the pipeline's push size", l->pushSize, "(or not 4-byte aligned)");
            return;
        }
        vkCmdPushConstants(d->cmd, l->layout, l->stages, offset, size, data);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::dispatch(uint32_t x, uint32_t y, uint32_t z) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH); cap.uintArg("x", x).uintArg("y", y).uintArg("z", z);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::dispatch outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatch without a pipeline — is this a mistake?"); return; }
        const uint32_t* maxCount = ctx->gfxLimits.maxDispatchGroups;
        if(x == 0 || y == 0 || z == 0 || x > maxCount[0] || y > maxCount[1] || z > maxCount[2]) {
            YR_DEBUG_ALERT("ComputePass::dispatch group count", x, y, z, "is 0 or exceeds the device limit", maxCount[0], maxCount[1], maxCount[2]);
            return;
        }

        // ---- 세트: RenderPass::draw 와 같은 규칙(선언한 자리마다 정해 둔 세트, 호환이면 생략) ----
        const LayoutCache::PipelineLayoutEntry* l = d->pipeline->layout;
        bool wrote = false;
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->sets[s]->bindingCount == 0) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout"); return; }
            VkDescriptorSet vs{};
            const VkResult r = w.set->current(&vs);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<int>(r));
                return;
            }
            RenderPassObject::BoundSet& b = d->bound[s];
            bool compatible = b.layout == l;
            if(!compatible && b.layout && b.layout->pushSize == l->pushSize && b.layout->stages == l->stages && s < b.layout->setCount) {
                compatible = yr::equal(l->sets, l->sets + s + 1, b.layout->sets);
            }
            if(!compatible || b.set != vs || b.offsetCount != w.offsetCount
                || std::memcmp(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount) != 0) {
                vkCmdBindDescriptorSets(d->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, l->layout, s, 1, &vs, w.offsetCount, w.offsets);
                b.set = vs;
                b.layout = l;
                b.offsetCount = w.offsetCount;
                std::memcpy(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount);
                for(uint32_t k = s + 1; k < SHADER_SET_COUNT; ++k) {
                    if(d->bound[k].layout != l) d->bound[k].layout = nullptr;
                }
                // 앞 자리 흐트러짐: RenderPass::draw 와 같음
                for(uint32_t k = 0; k < s; ++k) {
                    const LayoutCache::PipelineLayoutEntry* bl = d->bound[k].layout;
                    if(!bl || bl == l) continue;
                    const bool same = bl->pushSize == l->pushSize && bl->stages == l->stages && k < bl->setCount && yr::equal(l->sets, l->sets + k + 1, bl->sets);
                    if(!same) d->bound[k].layout = nullptr;
                }
            }
            d->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) d->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* a : w.set->accelObjects) d->markUsed(a->graphicsUse);
            wrote = wrote || w.set->writesStorage;
        }
        d->wrote = d->wrote || wrote;
        d->flushBuilds();   // 모은 빌드는 이 디스패치 앞(도는 순서 = 부른 순서)
        vkCmdDispatch(d->cmd, x, y, z);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::dispatchIndirect(const StorageBuffer& args, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH_INDIRECT); cap.resourceArg("args", args).uintArg("offset", offset);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect without a pipeline — is this a mistake?"); return; }
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args is not an indirect storage buffer"); return; }
        if(offset % 4 || offset > a->size || a->size - offset < sizeof(DispatchIndirectArgs)) {
            YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args offset", offset, "does not fit the buffer of", uint64_t(a->size), "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: dispatch 와 같음 ----
        const LayoutCache::PipelineLayoutEntry* l = d->pipeline->layout;
        bool wrote = false;
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->sets[s]->bindingCount == 0) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout"); return; }
            VkDescriptorSet vs{};
            const VkResult r = w.set->current(&vs);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<int>(r));
                return;
            }
            RenderPassObject::BoundSet& b = d->bound[s];
            bool compatible = b.layout == l;
            if(!compatible && b.layout && b.layout->pushSize == l->pushSize && b.layout->stages == l->stages && s < b.layout->setCount) {
                compatible = yr::equal(l->sets, l->sets + s + 1, b.layout->sets);
            }
            if(!compatible || b.set != vs || b.offsetCount != w.offsetCount
                || std::memcmp(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount) != 0) {
                vkCmdBindDescriptorSets(d->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, l->layout, s, 1, &vs, w.offsetCount, w.offsets);
                b.set = vs;
                b.layout = l;
                b.offsetCount = w.offsetCount;
                std::memcpy(b.offsets, w.offsets, sizeof(uint32_t) * w.offsetCount);
                for(uint32_t k = s + 1; k < SHADER_SET_COUNT; ++k) {
                    if(d->bound[k].layout != l) d->bound[k].layout = nullptr;
                }
            }
            d->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) d->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* ao : w.set->accelObjects) d->markUsed(ao->graphicsUse);
            wrote = wrote || w.set->writesStorage;
        }
        d->wrote = d->wrote || wrote;
        d->flushBuilds();   // 모은 빌드는 이 디스패치 앞(dispatch 와 같음)
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        d->markUsed(a->graphicsUse);
        d->markUsed(ac.graphicsUse);
        vkCmdDispatchIndirect(d->cmd, ac.buffer, offset);
        YR_CAPTURE(cap.indirect(args, offset, sizeof(DispatchIndirectArgs)); cap.sent();)
    }

    void ComputePass::memoryBarrier() {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::MEMORY_BARRIER);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::memoryBarrier outside recording"); return; }
        d->flushBuilds();
        VkMemoryBarrier mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        // 뒤 dispatchIndirect 가 같은 노드에서 쓴 인자를 읽음(spec-34 IBe): DRAW_INDIRECT 단계·INDIRECT_COMMAND_READ 도 받는 쪽에
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        if(ctx->rq.enabled) {   // 빌드 → 빌드(BLAS → TLAS)·빌드 → 디스패치(ray query)·디스패치 → 빌드
            mb.srcAccessMask |= VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
            mb.dstAccessMask |= VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
            stages |= VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        }
        vkCmdPipelineBarrier(d->cmd, stages, stages | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::copyMesh(const Mesh& mesh, const StorageBuffer& dst, uint64_t dstOffset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_MESH); cap.resourceArg("mesh", mesh).resourceArg("target", dst).uintArg("offset", dstOffset);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::copyMesh outside recording"); return; }
        BufferObject* m = liveBuffer(mesh.get());
        BufferObject* t = liveBuffer(dst.get());
        if(!m || !t) return;
        if(!m->fixed || m->vertexStride == 0) { YR_DEBUG_ALERT("ComputePass::copyMesh: the mesh is not a fixed mesh"); return; }
        if(!t->fixed || t->dynamic || t->elementStride == 0) { YR_DEBUG_ALERT("ComputePass::copyMesh: the target is not a fixed static storage buffer"); return; }
        const VkDeviceSize size = alignUp(m->size, 4);
        if((dstOffset & 3u) != 0 || dstOffset + size > t->size) {
            YR_DEBUG_ALERT("ComputePass::copyMesh: range", dstOffset, "+", size, "does not fit the target of", t->size, "bytes (or not 4-byte aligned)");
            return;
        }
        d->flushBuilds();
        // 앞선 모든 쓰기(메시 업로드·앞 디스패치) → 복사, 복사 → 뒤의 모든 읽기(디스패치·빌드·뒤 노드)
        VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        VkBufferCopy region{ 0, dstOffset, yr::min(size, m->size) };
        vkCmdCopyBuffer(d->cmd, m->copies[0].buffer, t->copies[0].buffer, 1, &region);
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
        vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        d->markUsed(m->copies[0].graphicsUse);
        d->markUsed(t->copies[0].graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::build(const AccelerationStructure& structure) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BUILD); cap.resourceArg("structure", structure);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::build outside recording"); return; }
        auto a = static_cast<AccelObject*>(structure.get());
        if(!a || !isCurrent(a)) { YR_DEBUG_ALERT("empty or stale AccelerationStructure handle"); return; }
        if(d->parallelJob) { YR_DEBUG_ALERT("ComputePass::build in a parallel compute node; build in a serial node"); return; }
        if(a->kind == AccelerationStructureKind::BOTTOM_LEVEL) {
            if(a->built) return;   // 모양이 바뀌지 않음(고정 메시)
        }
        else {
            if(a->relink) {   // 되살린 뒤(spec-62): 주소를 다시 읽고, 다시 채워지지 않은 메시의 인스턴스는 빼 둠(주소 0 = 쉬는 인스턴스)
                bool waiting = false, queued = false;
                for(size_t i = 0; i < a->refs.size(); ++i) {
                    auto b = static_cast<AccelObject*>(const_cast<detail::GfxObject*>(a->refs[i].get()));
                    const bool live = isCurrent(b);
                    const VkDeviceAddress address = live ? b->address : 0;
                    waiting = waiting || !live;
                    if(a->shadow[i].accelerationStructureReference != address) {
                        a->shadow[i].accelerationStructureReference = address;
                        a->dirty = true;
                    }
                    if(live && b->rebuild && !b->built) {
                        b->built = true;
                        b->builtBatch = ctx->rq.batch;
                        d->builds.pushBack(b);
                        queued = true;
                    }
                }
                a->relink = waiting;
                if(queued) memoryBarrier();
            }
            // 가리키는 BLAS 를 이 TLAS 빌드 뒤에 고쳤으면(refit, spec-58 AN4) 인스턴스가 그대로여도 다시 빌드(경계가 BLAS 에서 옴)
            bool refitted = false;
            for(const AccelerationStructure& r : a->refs) {
                auto b = static_cast<const AccelObject*>(r.get());
                refitted = refitted || (b->allowUpdate && b->builtBatch > a->builtBatch);
            }
            if(a->built && !a->dirty && !refitted) return;
            for(const AccelerationStructure& r : a->refs) {
                auto b = static_cast<const AccelObject*>(r.get());
                if(!isCurrent(b)) continue;   // 위에서 빼 둔 인스턴스
                if(!b->built) { YR_DEBUG_ALERT("ComputePass::build: a top level instance's bottom level is not built yet; skipped"); return; }
                if(b->builtBatch == ctx->rq.batch) {   // 아직 내지 않은 묶음(이 노드의 앞쪽 build, 배리어 없음)
                    YR_DEBUG_ALERT("ComputePass::build: a bottom level built in the same batch; call memoryBarrier between them. skipped");
                    return;
                }
            }
            for(AccelObject* p : d->builds) if(p == a) return;   // 같은 묶음에 이미 있음
        }
        a->built = true;
        a->builtBatch = ctx->rq.batch;
        d->builds.pushBack(a);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::refit(const AccelerationStructure& bottomLevel, bool rebuild) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::REFIT); cap.resourceArg("structure", bottomLevel).uintArg("rebuild", rebuild);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::refit outside recording"); return; }
        auto a = static_cast<AccelObject*>(bottomLevel.get());
        if(!a || !isCurrent(a)) { YR_DEBUG_ALERT("empty or stale AccelerationStructure handle"); return; }
        if(d->parallelJob) { YR_DEBUG_ALERT("ComputePass::refit in a parallel compute node; refit in a serial node"); return; }
        if(a->kind != AccelerationStructureKind::BOTTOM_LEVEL || !a->allowUpdate) {
            YR_DEBUG_ALERT("ComputePass::refit: not a bottom level created with allowUpdate; skipped");
            return;
        }
        for(AccelObject* p : d->builds) if(p == a) return;   // 같은 묶음에 이미 있음
        a->updateMode = a->built && !rebuild;
        a->built = true;
        a->builtBatch = ctx->rq.batch;
        d->builds.pushBack(a);
        YR_CAPTURE(cap.sent();)
    }

    void ComputeGraph::execute() {
        if(!ctx || !ctx->device || !ctx->features.compute) return;   // 컴퓨트가 없으면 콜백을 부르지 않음(헤더)
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a compute node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        // 노드 상태(명령 풀·슬롯). 디바이스를 다시 만들었으면 새로. PassGraph::execute 와 같습니다.
        auto d = data ? static_cast<ComputeData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new ComputeData;
            data = static_cast<NodeData*>(d);
        }
        if(d->parallelJob) waitRecording();   // 같은 프레임에 다시 돌면 앞 기록을 거둔 뒤에 일감을 다시 씀
        if(!d->valid()) {
            d->destroy();
            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            if(vkCreateCommandPool(ctx->device, &pi, nullptr, &d->pool) != VK_SUCCESS) {
                d->pool = VK_NULL_HANDLE;
                return;
            }
            d->deviceGeneration = ctx->generation;
            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = d->pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = SLOTS;
            if(vkAllocateCommandBuffers(ctx->device, &ai, cmds) != VK_SUCCESS) {
                LOGWITH("Failed to create per-frame objects of a compute node");
                d->destroy();
                return;
            }
            for(uint32_t i = 0; i < SLOTS; ++i) d->slots[i].cmd = cmds[i];
        }

        // 1. 이 슬롯의 앞선 제출이 끝나기를 기다림(명령 버퍼를 다시 씀). 아직 내지 않았으면 먼저 냄
        PassData::Slot& sl = d->slots[d->slot];
        if(sl.serial > ctx->gq.submitted) submitPending();
        if(!ctx->gq.waitFor(ctx->device, sl.serial)) return;

        // 2. 제출 번호 예약과 기록 일감
        const uint64_t serial = ++ctx->gq.reserved;
        sl.serial = serial;
        d->slot = (d->slot + 1) % SLOTS;
        d->cmd = sl.cmd;
        d->serial = serial;
        d->computeRecorder = recorder;
        d->profileName = debugName();
        bool parallel = isParallel() && ctx->pool;
        YR_CAPTURE(parallel = parallel && !detail::gpuCaptureContents();)   // 내용을 담는 동안은 직렬
        d->parallelJob = parallel;   // 기록 몸통의 markUsed 가 봄(던지기 전에 정함)
        YR_CAPTURE(d->captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::COMPUTE, debugName(), parallel);)

        // 3. 기록 몸통: 시작 배리어 → record → 끝 배리어. 병렬이면 작업 스레드(또는 기다리는 tick)가, 아니면 지금 tick 이 부릅니다.
        void (*body)(void*) = [](void* user) {
            auto d = static_cast<ComputeData*>(user);
            const VkCommandBuffer cmd = d->cmd;
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(cmd, &bi);
#if YR_GPU_PROFILE
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            const uint32_t profileNode = gp && gp->open ? gp->open(cmd, GpuProfileKind::COMPUTE, d->profileName) : GPU_PROFILE_NONE;
            if(profileNode != GPU_PROFILE_NONE) gp->stamp(cmd, profileNode, false);
            detail::gpuProfileLabelBegin(cmd, d->profileName, GpuProfileKind::COMPUTE);
#endif

            // 시작 배리어: 앞선 셰이더 단계·간접 인자 읽기 뒤에 컴퓨트(읽기 뒤 쓰기는 실행 순서만)
            vkCmdPipelineBarrier(cmd,
                VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                    | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);

            // 기록 콜백
            d->pipeline = nullptr;
            for(RenderPassObject::WantedSet& w : d->wanted) w = RenderPassObject::WantedSet{};
            for(RenderPassObject::BoundSet& b : d->bound) b = RenderPassObject::BoundSet{};
            d->wrote = false;
            d->builds.clear();
            d->buildBarrier = false;
            d->built = false;
            if(d->computeRecorder) {
                ComputePass pass(d);
                d->computeRecorder->record(pass);
            }
            d->flushBuilds();
            d->pipeline = nullptr;
            for(RenderPassObject::WantedSet& w : d->wanted) w = RenderPassObject::WantedSet{};
            // 빌드를 기록했으면: 빌드 쓰기를 뒤 노드의 ray query(셰이더)·빌드 읽기에
            if(d->built) {
                VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
                mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
                mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                        | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }

            // 끝 배리어: 셰이더 쓰기를 뒤 노드의 셰이더 읽기·쓰기와 간접 인자 읽기(그리기·디스패치, spec-34 IBa), 정점·인덱스 입력
            // (gpuWritable 메시, spec-58 AN4)에(쓰기 뒤 쓰기 포함). ray query 가 켜졌으면 뒤 노드의 가속 구조 빌드가 읽는 기하(스키닝 출력의
            // 정점·인덱스 — 빌드의 기하 읽기는 빌드 단계의 SHADER_READ, spec-58 AN5)에도
            if(d->wrote) {
                VkMemoryBarrier mb{};
                mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT
                    | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
                VkPipelineStageFlags dst = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
                    | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
                if(ctx->rq.enabled) dst |= VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }
            YR_CAPTURE(if(detail::gpuCaptureWants(d->captureNode)) captureNodeContents(cmd, d->serial, d->captureNode, nullptr, nullptr);)
#if YR_GPU_PROFILE
            detail::gpuProfileLabelEnd(cmd);
            if(profileNode != GPU_PROFILE_NONE) gp->stamp(cmd, profileNode, true);
#endif
            vkEndCommandBuffer(cmd);
            d->cmd = VK_NULL_HANDLE;   // 밖에서 원시 함수를 부르면 알림
            YR_CAPTURE(detail::gpuCaptureNodeClose(d->captureNode); d->captureNode = nullptr;)
        };

        if(parallel) {
            ctx->activeJobs.pushBack(d);
            ctx->pendingNodes.pushBack({ sl.cmd, serial, {} });
            ctx->pool->push(body, d);
            return;
        }
        ctx->recording = true;
        ctx->recordingSerial = serial;
        body(d);
        ctx->recording = false;
        ctx->pendingNodes.pushBack({ sl.cmd, serial, std::move(ctx->rides) });
        ctx->rides.clear();
        submitPending();
    }

    // =====================================================================
    // 복사 노드 (spec-04n G8a)
    // =====================================================================
    //
    // 컴퓨트 노드와 같은 꼴(노드 명령 풀·슬롯, 기록 중 rides, 예약 번호)이고 늘 직렬로 기록합니다. 배리어는 복사·읽기 절의 TransferRecording 이
    // 칩니다: 시작에 전역 배리어 하나, 복사마다 앞뒤 배리어. 노드 끝에서 따로 넘길 것이 없습니다(뒤 배리어가 이미 뒤 노드의 모든 단계에 엶).

    namespace {
        /// 복사 노드의 백엔드 상태. TransferPass 의 state 가 이것을 가리킵니다. 기록 중 여부는 rec.cmd 로 봅니다.
        struct TransferData : PassData {
            TransferRecording rec;
        };
    }

    void TransferPass::copyColor(const RenderPass& pass, uint32_t colorIndex, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_COLOR); cap.resourceArg("pass", pass).uintArg("color", colorIndex).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->rec.cmd) { YR_DEBUG_ALERT("TransferPass::copyColor outside recording"); return; }
        [[maybe_unused]] const bool copied = d->rec.copyColor(static_cast<RenderPassObject*>(pass.get()), colorIndex, liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copyDepth(const RenderPass& pass, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_DEPTH); cap.resourceArg("pass", pass).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->rec.cmd) { YR_DEBUG_ALERT("TransferPass::copyDepth outside recording"); return; }
        [[maybe_unused]] const bool copied = d->rec.copyDepth(static_cast<RenderPassObject*>(pass.get()), liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copy(const Texture& texture, const CopyTarget& target, uint32_t x, uint32_t y, uint32_t layer, uint32_t mip) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_TEXTURE); cap.resourceArg("texture", texture).resourceArg("target", target).uintArg("x", x).uintArg("y", y).uintArg("layer", layer).uintArg("mip", mip);)
        if(!d->rec.cmd) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!t || !isCurrent(t)) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale Texture handle"); return; }
        if(!t->storage) { YR_DEBUG_ALERT("TransferPass::copy: the texture is not a storage texture"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::TEXTURE || c->format != t->engineFormat || c->mip != mip) {
            YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage texture of this format and mip", mip); return;
        }
        const uint32_t mw = yr::max(1u, t->width >> mip), mh = yr::max(1u, t->height >> mip);
        const uint32_t slices = t->depth > 1 ? yr::max(1u, t->depth >> mip) : t->layers;   // 3D 는 z 조각, 그 밖은 층(spec-04r G10b)
        if(mip >= t->mipLevels || layer >= slices) { YR_DEBUG_ALERT("TransferPass::copy: layer", layer, "mip", mip, "out of range"); return; }
        if(x > mw || c->width > mw - x || y > mh || c->height > mh - y) {
            YR_DEBUG_ALERT("TransferPass::copy: rectangle", x, y, c->width, c->height, "exceeds the mip", mw, mh); return;
        }
        VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;   // 저장 텍스처는 늘 GENERAL
        const bool volume = t->depth > 1;
        d->rec.copyImageToTarget(t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &layout, x, y, c, mip, volume ? 0u : layer, volume ? layer : 0u);
        d->rec.markUsed(t->graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::generateMips(const Texture& texture, uint32_t firstLayer, uint32_t layerCount) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::GENERATE_MIPS); cap.resourceArg("texture", texture).uintArg("firstLayer", firstLayer).uintArg("layerCount", layerCount);)
        if(!d->rec.cmd) { YR_DEBUG_ALERT("TransferPass::generateMips outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !isCurrent(t)) { YR_DEBUG_ALERT("TransferPass::generateMips: empty or stale Texture handle"); return; }
        if(!t->generateMips) { YR_DEBUG_ALERT("TransferPass::generateMips: the texture was not created with generateMips"); return; }
        if(firstLayer >= t->layers) { YR_DEBUG_ALERT("TransferPass::generateMips: firstLayer", firstLayer, "out of", t->layers); return; }
        if(t->mipLevels > 1) {
            const uint32_t count = yr::min(layerCount, t->layers - firstLayer);
            mipChainOf(t, firstLayer, count).record(d->rec.cmd);
            for(uint32_t i = firstLayer; !t->noContent.empty() && i < firstLayer + count; ++i) {
                for(uint32_t mip = 1; mip < t->mipLevels; ++mip) t->noContent[size_t(i) * t->mipLevels + mip] = 0;
            }
        }
        d->rec.markUsed(t->graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::copy(const StorageBuffer& buffer, const CopyTarget& target, uint64_t offset) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_BUFFER); cap.resourceArg("buffer", buffer).resourceArg("target", target).uintArg("offset", offset);)
        if(!d->rec.cmd) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto b = static_cast<BufferObject*>(buffer.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale StorageBuffer handle"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::BUFFER) { YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage buffer"); return; }
        if(offset % 4 || offset > b->size || c->size > b->size - offset) {
            YR_DEBUG_ALERT("TransferPass::copy: range", offset, "+", c->size, "exceeds the buffer of", b->size, "bytes (or not 4-byte aligned)"); return;
        }
        BufferCopy& src = b->copies[b->current];   // 갱신 가능 버퍼는 지금 사본
        d->rec.copyBuffer(src.buffer, offset, c->buffer, c->size);
        d->rec.markUsed(src.graphicsUse);
        d->rec.markUsed(b->graphicsUse);
        d->rec.markUsed(c->graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void TransferGraph::execute() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a transfer node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        // 노드 상태(명령 풀·슬롯). 디바이스를 다시 만들었으면 새로. ComputeGraph::execute 와 같습니다.
        auto d = data ? static_cast<TransferData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new TransferData;
            data = static_cast<NodeData*>(d);
        }
        if(!d->valid()) {
            d->destroy();
            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            if(vkCreateCommandPool(ctx->device, &pi, nullptr, &d->pool) != VK_SUCCESS) {
                d->pool = VK_NULL_HANDLE;
                return;
            }
            d->deviceGeneration = ctx->generation;
            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = d->pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = SLOTS;
            if(vkAllocateCommandBuffers(ctx->device, &ai, cmds) != VK_SUCCESS) {
                LOGWITH("Failed to create per-frame objects of a transfer node");
                d->destroy();
                return;
            }
            for(uint32_t i = 0; i < SLOTS; ++i) d->slots[i].cmd = cmds[i];
        }

        // 1. 이 슬롯의 앞선 제출이 끝나기를 기다림(명령 버퍼를 다시 씀). 아직 내지 않았으면 먼저 냄
        PassData::Slot& sl = d->slots[d->slot];
        if(sl.serial > ctx->gq.submitted) submitPending();
        if(!ctx->gq.waitFor(ctx->device, sl.serial)) return;

        // 2. 제출 번호 예약. 병렬 표시는 무시하고 tick 에서 기록합니다(헤더)
        const uint64_t serial = ++ctx->gq.reserved;
        sl.serial = serial;
        d->slot = (d->slot + 1) % SLOTS;

        // 3. 기록: 시작 배리어 → record(복사마다 앞뒤 배리어) → 닫기
        ctx->recording = true;
        ctx->recordingSerial = serial;
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(sl.cmd, &bi);
#if YR_GPU_PROFILE
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t profileNode = gp && gp->open ? gp->open(sl.cmd, GpuProfileKind::TRANSFER, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(sl.cmd, profileNode, false);
        detail::gpuProfileLabelBegin(sl.cmd, debugName(), GpuProfileKind::TRANSFER);
#endif
        d->rec.cmd = sl.cmd;
        d->rec.serial = serial;
        d->rec.used = nullptr;
        d->rec.begin();
        YR_CAPTURE(d->captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::TRANSFER, debugName(), false);)
        if(recorder) {
            TransferPass pass(d);
            recorder->record(pass);
        }
        YR_CAPTURE(if(detail::gpuCaptureWants(d->captureNode)) captureNodeContents(sl.cmd, serial, d->captureNode, nullptr, nullptr);)
        YR_CAPTURE(detail::gpuCaptureNodeClose(d->captureNode); d->captureNode = nullptr;)
        d->rec.cmd = VK_NULL_HANDLE;   // 밖에서 원시 함수를 부르면 알림
#if YR_GPU_PROFILE
        detail::gpuProfileLabelEnd(sl.cmd);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(sl.cmd, profileNode, true);
#endif
        vkEndCommandBuffer(sl.cmd);
        ctx->recording = false;
        ctx->pendingNodes.pushBack({ sl.cmd, serial, std::move(ctx->rides) });
        ctx->rides.clear();
        submitPending();
    }

    // =====================================================================
    // 화면 패스·present 노드 (설계 03 U8/U9, spec-04c G3c)
    // =====================================================================
    //
    // PresentGraph 는 스왑체인 이미지를 색 타깃 0 으로 하는 렌더 패스 하나를 듭니다. 오프스크린 패스와 같은 RenderPassObject 라
    // 원시 함수와 호환 규칙(서브패스 의존성 없음, 처음·마지막 레이아웃은 첨부 레이아웃)이 같고, 다른 점은 셋입니다.
    //   - 프레임버퍼는 스왑체인 이미지마다 하나(PresentData 가 듦)이고, 프레임마다 얻은 이미지의 것을 씁니다.
    //   - 구성(setPassOptions)의 색 타깃 0 은 불러오기·지울 값·저장만 쓰고(포맷·용도는 스왑체인), 색 타깃 1~3 은 쓰지 않습니다.
    //   - 스왑체인을 다시 만들었거나 구성이 바뀌면 디바이스 유휴를 기다린 뒤 패스(깊이 타깃 포함)와 프레임버퍼를 새로 만듭니다.
    // 동기화: 제출은 acquire 세마포어를 색 첨부 출력 단계에서 기다리고, 시작 배리어가 같은 단계에서 이미지를 첨부 레이아웃으로
    //        넘깁니다(세마포어 대기와 배리어가 단계로 이어짐). 끝에서 PRESENT_SRC 로 넘기고, 제출이 신호하는 이미지별 세마포어를
    //        present 가 기다립니다. 기록 중 그래픽스 큐 제출이 노드의 제출에 앞 배치로 실리는 것은 PassGraph 와 같습니다.

    // 노드 초기화 때 표면과 스왑체인을 만듭니다. 메인 창인데 지금 GPU 가 이 표면에 present 할 수 없거나
    // 스왑체인 생성이 DEVICE_LOST 로 실패하면 그 GPU 를 후보에서 빼고 디바이스를 다시 만듭니다
    // (위 "디바이스" 주석, D3D11 과 같은 흐름). 그 밖의 실패나 최소화면 execute 가 다시 시도합니다.
    // 화면 패스는 첫 execute 가 만듭니다(targetLayout 은 스왑체인 포맷과 구성만으로 답함).
    void PresentGraph::createSwapchain() {
        if(!ctx || !ctx->device || detail::deviceLostPending()) return;   // 잃었으면 되살린 뒤 execute 가 만듦
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = new PresentData;
        data = static_cast<NodeData*>(p);
        if(!ensureSurface(*p, h)) return;   // android 표면 없음 등

        const bool isMain = detail::WindowInternal::value(w) == detail::WindowInternal::value(Window::getMainWindow());
        for(;;) {
            if(!canPresent(p->surface)) {
                if(!isMain) {
                    LOGWITH("This GPU cannot present to the window");
                    return;
                }
                LOGWITH("This GPU cannot present to the main window. Trying the next GPU");
                if(!switchDevice()) return;
                continue;
            }
            if(!ensureDeviceObjects(*p)) return;
            uint32_t width = 0, height = 0;
            if(!framebufferSize(h, &width, &height)) return;   // 최소화

            p->vsync = detail::windowGfx(w)->vsync;
            const VkResult r = buildSwapchain(*p, width, height);
            if(r != VK_ERROR_DEVICE_LOST || !isMain) return;
            LOGWITH("Swapchain creation reported device loss. Trying the next GPU");
            p->destroyDeviceObjects();
            if(!switchDevice()) return;
        }
    }

    void PresentGraph::execute() {
        auto p = static_cast<PresentData*>(static_cast<NodeData*>(data));
        if(!ctx) { status = SurfaceStatus::LOST; return; }
        if(!ctx->device) { status = SurfaceStatus::DEVICE_LOST; return; }   // 쓸 GPU 가 남지 않음
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a present node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        const detail::NativeHandle h = detail::nativeHandle(getWindow());
        if(!p) {
            p = new PresentData;
            data = static_cast<NodeData*>(p);
        }
        if(!ensureSurface(*p, h)) { status = SurfaceStatus::LOST; return; }
        if(!ensureDeviceObjects(*p)) { status = SurfaceStatus::LOST; return; }

        uint32_t width = 0, height = 0;
        if(!framebufferSize(h, &width, &height)) { status = SurfaceStatus::MINIMIZED; return; }
        p->vsync = detail::windowGfx(getWindow())->vsync;

        auto failed = [&](VkResult r) {
            if(r == VK_NOT_READY) status = SurfaceStatus::MINIMIZED;
            else if(r == VK_ERROR_DEVICE_LOST) {
                detail::reportDeviceLost("swapchain", r);
                status = SurfaceStatus::DEVICE_LOST;
            }
            else status = SurfaceStatus::LOST;
        };

        if(!p->swapchain) {   // 처음 만듦(초기화 때 못 만든 경우)
            const VkResult r = buildSwapchain(*p, width, height);
            if(r != VK_SUCCESS) { failed(r); return; }
        }
        else if(p->outdated || width != p->builtWidth || height != p->builtHeight || p->vsync != p->builtVsync) {
            // 리사이즈·SUBOPTIMAL·vsync 변경: 다시 만들고 이 프레임은 건너뜀
            const VkResult r = rebuildSwapchain(*p, width, height);
            if(r != VK_SUCCESS) { failed(r); return; }
            status = SurfaceStatus::RECREATED;
            return;
        }

        // ---- 화면 패스: 스왑체인이나 구성이 바뀌었으면 패스(깊이 타깃 포함)와 이미지별 프레임버퍼를 새로 ----
        // 핸들 생성자가 이 클래스에만 열려 있어 여기서 만듭니다. 이미지 생성·렌더 패스 생성은 Graphics::createRenderPass 와 같은 꼴입니다.
        if(!p->screen || p->screenSwapchainSerial != p->swapchainSerial || p->screenOptionsVersion != passOptionsVersion) {
            if(p->screen || !p->framebuffers.empty()) {   // 앞선 프레임이 아직 쓰는 중일 수 있음
                deviceWaitIdle();
                p->destroyFramebuffers();
            }
            p->screen = RenderPass{};   // 지연 해제(유휴라 곧 놓임)
            p->screenSwapchainSerial = p->swapchainSerial;
            p->screenOptionsVersion = passOptionsVersion;

            // 구성: 크기는 논리 크기(회전 전), 색 타깃 0 은 스왑체인, 1~3 은 없음. 잘못된 깊이 타깃은 알리고 깊이 없이 그림
            auto sp = makeUnique<RenderPassObject>();
            RenderPassCreationOptions& o = sp->options;
            o = *passOptions;
            o.width = p->builtWidth;
            o.height = p->builtHeight;
            o.color[0].format = p->colorFormat;
            o.color[0].sampledAfter = false;
            o.color[0].copySource = false;
            if(static_cast<uint32_t>(o.color[0].load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(o.color[0].store) > static_cast<uint32_t>(StoreOp::DISCARD)) {
                YR_DEBUG_ALERT("invalid load/store op for the screen color target; using CLEAR/STORE");
                o.color[0].load = LoadOp::CLEAR;
                o.color[0].store = StoreOp::STORE;
            }
            for(uint32_t i = 1; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                if(o.color[i].format != TextureFormat::NONE) YR_DEBUG_ALERT("the screen pass has color target 0 only; ignoring color target", i);
                o.color[i].format = TextureFormat::NONE;
            }
            RenderPassCreationOptions::DepthTarget& dt = o.depth;
            if(dt.format != TextureFormat::NONE && (!isDepthFormat(dt.format)
                || static_cast<uint32_t>(dt.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(dt.store) > static_cast<uint32_t>(StoreOp::DISCARD))) {
                YR_DEBUG_ALERT("invalid depth target for the screen pass; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            if(dt.format != TextureFormat::NONE && (!Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET)
                || (dt.sampledAfter && !Graphics::supportsFormat(dt.format, FormatUsage::SAMPLED)))) {
                LOGWITH("The device does not support the depth target of the screen pass; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            // 표본 수(spec-04q G9a): MSAA 색 본체 → 스왑체인 이미지로 resolve. 잘못된 구성은 위와 같이 알리고 고쳐 그리고,
            // 장치가 그 표본 수를 못 하면 내리지 않고 지우기·표시만 합니다(기록 콜백 없음, targetLayout 은 구성의 수).
            if(o.sampleCount != 1 && o.sampleCount != 2 && o.sampleCount != 4 && o.sampleCount != 8) {
                YR_DEBUG_ALERT("invalid sample count for the screen pass; using 1", o.sampleCount);
                o.sampleCount = 1;
            }
            if(o.sampleCount > 1 && o.color[0].load == LoadOp::LOAD) {
                YR_DEBUG_ALERT("a multisampled screen pass takes no LOAD; using CLEAR");
                o.color[0].load = LoadOp::CLEAR;
            }
            // 화면 패스는 타깃 공유·본체 남기기·색 표본 0 resolve 를 받지 않음(spec-04q G9b)
            if(o.color[0].shareFrom || dt.shareFrom) YR_DEBUG_ALERT("the screen pass takes no shareFrom; ignoring it");
            for(RenderPassCreationOptions::ColorTarget& c : o.color) c.shareFrom = RenderPass{};
            dt.shareFrom = RenderPass{};
            // 텍스처 타깃(spec-38 GB①)도 받지 않음
            if(o.color[0].texture || dt.texture) YR_DEBUG_ALERT("the screen pass takes no texture target; ignoring it");
            for(RenderPassCreationOptions::ColorTarget& c : o.color) c.texture = Texture{};
            dt.texture = Texture{};
            // 스텐실 읽기(spec-38 GB④)도 받지 않음
            if(dt.stencilSampledAfter) YR_DEBUG_ALERT("the screen pass takes no stencilSampledAfter; ignoring it");
            dt.stencilSampledAfter = false;
            if(o.color[0].keepSamples || dt.keepSamples || o.color[0].resolve != ColorResolve::AVERAGE) {
                YR_DEBUG_ALERT("the screen pass takes no keepSamples or SAMPLE_ZERO color resolve; ignoring them");
                o.color[0].keepSamples = dt.keepSamples = false;
                o.color[0].resolve = ColorResolve::AVERAGE;
            }
            if(o.sampleCount > 1 && dt.format != TextureFormat::NONE
                && (dt.load == LoadOp::LOAD || dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource)) {
                YR_DEBUG_ALERT("the depth target of a multisampled screen pass must be DISCARD without LOAD/sampledAfter/copySource; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            sp->layout.samples = o.sampleCount;
            p->screenUnsupported = o.sampleCount > 1 && (!Graphics::supportsFormat(p->colorFormat, FormatUsage::COLOR_TARGET, o.sampleCount)
                || (dt.format != TextureFormat::NONE && !Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, o.sampleCount)));
            if(p->screenUnsupported) {
                LOGWITH("The device does not support", o.sampleCount, "samples for the screen pass; clearing and presenting without the recorder");
                o.sampleCount = 1;
            }
            const uint32_t samples = o.sampleCount;
            const bool msaa = samples > 1;
            const bool hasDepth = dt.format != TextureFormat::NONE;
            sp->colorCount = 1;
            sp->layout.color[0] = p->colorFormat;
            sp->layout.depthStencil = dt.format;
            sp->depthAspects = hasStencil(dt.format) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
            sp->extent = p->extent;
            switch(p->transform) {   // 거울 변환은 G3f 에서
                case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: sp->rotation = 1; break;
                case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: sp->rotation = 2; break;
                case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: sp->rotation = 3; break;
                default: sp->rotation = 0; break;
            }
            sp->screen = true;
            sp->destroy = destroyRenderPassObject;

            // 깊이 타깃 이미지와 MSAA 색 본체: 텍스처 객체로(깊이 용도는 sampledAfter·copySource 로 정함), 크기는 스왑체인 이미지와 같음.
            // 칸 0 = 깊이, 1 = 색 본체(MSAA 일 때, 버리고 읽지 않으니 지연 할당 후보)
            VkResult r = VK_SUCCESS;
            VkImageView depthView{};
            VkImageView bodyView{};
            for(uint32_t k = 0; k < 2 && r == VK_SUCCESS; ++k) {
                const bool isBody = k == 1;
                if(isBody ? !msaa : !hasDepth) continue;
                auto t = makeUnique<TextureObject>();
                t->format = isBody ? p->format : toVkFormat(dt.format);
                t->width = p->extent.width;
                t->height = p->extent.height;
                t->target = true;
                t->destroy = destroyTexture;
                VkImageCreateInfo ii{};
                ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ii.imageType = VK_IMAGE_TYPE_2D;
                ii.format = t->format;
                ii.extent = { p->extent.width, p->extent.height, 1 };
                ii.mipLevels = 1;
                ii.arrayLayers = 1;
                ii.samples = static_cast<VkSampleCountFlagBits>(samples);
                ii.tiling = VK_IMAGE_TILING_OPTIMAL;
                ii.usage = isBody ? VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                    | (dt.sampledAfter ? VK_IMAGE_USAGE_SAMPLED_BIT : 0) | (dt.copySource ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
                t->engineFormat = isBody ? p->colorFormat : dt.format;
                t->copyable = !isBody && dt.copySource;
                YR_CAPTURE(if(!isBody && !msaa && (dt.store == StoreOp::STORE || dt.sampledAfter) && detail::gpuCapturePrepared()) {
                    t->copyable = true;
                    ii.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                })
                ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                VmaAllocationCreateInfo ai{};
                ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;   // 렌더 타깃은 전용 할당이 유리한 장치가 많음
                // 버리는 깊이(읽지도 복사하지도 않음)·MSAA 본체는 지연 할당 메모리로. 그 메모리 형이 없거나 맞지 않으면 보통 할당입니다.
                r = VK_ERROR_FEATURE_NOT_PRESENT;
                if(ctx->lazyMemory && !ctx->noLazyTargets && (isBody || (dt.store == StoreOp::DISCARD && !dt.sampledAfter && !dt.copySource))) {
                    ii.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
                    ai.usage = VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED;
                    r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
                    if(r != VK_SUCCESS) ii.usage &= ~VkImageUsageFlags(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
                }
                if(r != VK_SUCCESS) {
                    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                    r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
                }
                // 텍스처의 뷰는 깊이 면만(셰이더로 읽을 수 있는 꼴). D24S8 첨부에는 두 면짜리 뷰를 따로 만듭니다.
                VkImageViewCreateInfo vi{};
                vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image = t->image;
                vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vi.format = t->format;
                vi.subresourceRange = { isBody ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT), 0, 1, 0, 1 };
                if(r == VK_SUCCESS) r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
                (isBody ? bodyView : depthView) = t->view;
                if(r == VK_SUCCESS && !isBody && sp->depthAspects != VK_IMAGE_ASPECT_DEPTH_BIT) {
                    vi.subresourceRange.aspectMask = sp->depthAspects;
                    r = vkCreateImageView(ctx->device, &vi, nullptr, &sp->depthAttachmentView);
                    depthView = sp->depthAttachmentView;
                }
                if(r == VK_SUCCESS && !isBody && dt.sampledAfter) {
                    t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    if(!t->defaultSampler) r = VK_ERROR_OUT_OF_HOST_MEMORY;
                }
                if(r != VK_SUCCESS) {
                    destroyTexture(t.release(), ctx->vma);
                }
                else {
                    t->releaseGpu = releaseTextureGpu;
                    t->generation = ctx->generation;
                    ctx->live.link(t.get());
                    (isBody ? sp->msaaColors[0] : msaa ? sp->msaaDepth : sp->depth) = Texture(t.release());
                }
            }

            // 렌더 패스(의존성 없음, 처음·마지막 레이아웃은 첨부 레이아웃 — 넘김은 패스 밖 배리어)
            constexpr VkAttachmentLoadOp LOAD_OPS[] = { VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_DONT_CARE };
            constexpr VkAttachmentStoreOp STORE_OPS[] = { VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_DONT_CARE };
            // 첨부: 스왑체인(0)·깊이(1), MSAA 면 스왑체인(0, resolve)·깊이(1)·색 본체(깊이가 있으면 2, 없으면 1)
            const uint32_t bodyAttachment = hasDepth ? 2u : 1u;
            if(r == VK_SUCCESS) {
                VkAttachmentDescription att[3]{};
                att[0].format = p->format;
                att[0].samples = VK_SAMPLE_COUNT_1_BIT;
                att[0].loadOp = msaa ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : LOAD_OPS[static_cast<size_t>(o.color[0].load)];
                att[0].storeOp = STORE_OPS[static_cast<size_t>(o.color[0].store)];
                att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                att[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                const bool stencil = hasDepth && hasStencil(dt.format);
                att[1].format = toVkFormat(dt.format);
                att[1].samples = static_cast<VkSampleCountFlagBits>(samples);
                att[1].loadOp = LOAD_OPS[static_cast<size_t>(dt.load)];
                att[1].storeOp = STORE_OPS[static_cast<size_t>(dt.store)];
                att[1].stencilLoadOp = stencil ? LOAD_OPS[static_cast<size_t>(dt.load)] : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                att[1].stencilStoreOp = stencil ? STORE_OPS[static_cast<size_t>(dt.store)] : VK_ATTACHMENT_STORE_OP_DONT_CARE;
                att[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                if(msaa) {
                    VkAttachmentDescription& b = att[bodyAttachment];
                    b.format = p->format;
                    b.samples = static_cast<VkSampleCountFlagBits>(samples);
                    b.loadOp = LOAD_OPS[static_cast<size_t>(o.color[0].load)];
                    b.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    b.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    b.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    b.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    b.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                }
                const VkAttachmentReference colorRef{ msaa ? bodyAttachment : 0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                const VkAttachmentReference resolveRef{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
                const VkAttachmentReference depthRef{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
                VkSubpassDescription sub{};
                sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                sub.colorAttachmentCount = 1;
                sub.pColorAttachments = &colorRef;
                sub.pResolveAttachments = msaa ? &resolveRef : nullptr;
                sub.pDepthStencilAttachment = hasDepth ? &depthRef : nullptr;
                VkRenderPassCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
                info.attachmentCount = 1 + (hasDepth ? 1 : 0) + (msaa ? 1 : 0);
                info.pAttachments = att;
                info.subpassCount = 1;
                info.pSubpasses = &sub;
                r = vkCreateRenderPass(ctx->device, &info, nullptr, &sp->pass);
            }

            // 이미지마다 첨부용 뷰와 프레임버퍼
            p->views.assign(p->images.size(), VK_NULL_HANDLE);
            p->framebuffers.assign(p->images.size(), VK_NULL_HANDLE);
            for(size_t i = 0; i < p->images.size() && r == VK_SUCCESS; ++i) {
                VkImageViewCreateInfo vi{};
                vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image = p->images[i];
                vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vi.format = p->format;
                vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                r = vkCreateImageView(ctx->device, &vi, nullptr, &p->views[i]);
                if(r != VK_SUCCESS) break;
                const VkImageView attachments[3] = { p->views[i], hasDepth ? depthView : bodyView, bodyView };
                VkFramebufferCreateInfo fi{};
                fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                fi.renderPass = sp->pass;
                fi.attachmentCount = 1 + (hasDepth ? 1 : 0) + (msaa ? 1 : 0);
                fi.pAttachments = attachments;
                fi.width = p->extent.width;
                fi.height = p->extent.height;
                fi.layers = 1;
                r = vkCreateFramebuffer(ctx->device, &fi, nullptr, &p->framebuffers[i]);
            }
            if(r != VK_SUCCESS) {   // 다음 프레임에 다시 시도
                LOGWITH("Failed to create the screen pass:", static_cast<int>(r));
                p->destroyFramebuffers();
                destroyRenderPassObject(sp.release(), ctx->vma);
                failed(r);
                return;
            }
            sp->releaseGpu = releaseRenderPassGpu;
            sp->generation = ctx->generation;
            ctx->live.link(sp.get());
            p->screen = RenderPass(sp.release());
        }

        Slot& sl = p->slots[p->slot];
        if(!sl.acquired) { status = SurfaceStatus::LOST; return; }   // 앞선 제출 실패에서 다시 만들지 못함
        if(sl.serial > ctx->gq.submitted) submitPending();   // 화면 노드는 바로 내므로 보통은 없음
        bool waited;
        {
            detail::FrameWait wait(detail::FrameWait::FENCE);   // 프레임 통계의 펜스 대기(yr_frame_stats.h)
            waited = ctx->gq.waitFor(ctx->device, sl.serial);
        }
        if(!waited) { status = SurfaceStatus::DEVICE_LOST; return; }   // 잃은 것이면 waitFor 가 보고했음
        VkResult r = VK_SUCCESS;

        uint32_t index = 0;
        {
            detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
            r = vkAcquireNextImageKHR(ctx->device, p->swapchain, SLOW_WAIT_NS, sl.acquired, VK_NULL_HANDLE, &index);
            if(r == VK_TIMEOUT) {   // 알리기만 하고 계속 기다림(spec-62)
                LOGWARN("Waiting for a swapchain image for more than 5 seconds");
                r = vkAcquireNextImageKHR(ctx->device, p->swapchain, UINT64_MAX, sl.acquired, VK_NULL_HANDLE, &index);
            }
        }
        if(r == VK_ERROR_OUT_OF_DATE_KHR) {   // 세마포어는 신호되지 않음
            r = rebuildSwapchain(*p, width, height);
            if(r != VK_SUCCESS) { failed(r); return; }
            status = SurfaceStatus::RECREATED;
            return;
        }
        if(r == VK_ERROR_SURFACE_LOST_KHR) {   // 다음 프레임에 표면부터 다시
            deviceWaitIdle();
            p->destroySwapchain();
            p->destroySurface();
            status = SurfaceStatus::LOST;
            return;
        }
        if(r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { failed(r); return; }
        const bool suboptimal = r == VK_SUBOPTIMAL_KHR;   // 이미지는 얻었으므로 이번엔 표시

        auto rp = static_cast<RenderPassObject*>(p->screen.get());
        const RenderPassCreationOptions& o = rp->options;
        const bool hasDepth = o.depth.format != TextureFormat::NONE;

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(sl.cmd, &bi);
#if YR_GPU_PROFILE
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t profileNode = gp && gp->open ? gp->open(sl.cmd, GpuProfileKind::PRESENT, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(sl.cmd, profileNode, false);
        detail::gpuProfileLabelBegin(sl.cmd, debugName(), GpuProfileKind::PRESENT);
#endif
        // 화면 노드는 늘 직렬(acquire 가 tick 이라 병렬 표시를 보지 않음). 번호를 예약하고 기록 중 업로드는 이 노드에 실림
        const uint64_t serial = ++ctx->gq.reserved;
        sl.serial = serial;
        ctx->recording = true;
        ctx->recordingSerial = serial;
        static_cast<RenderPassObject*>(p->screen.get())->used = nullptr;

        // 시작 배리어: 이미지는 acquire 를 기다린 색 첨부 출력 단계에서 첨부 레이아웃으로(처음 얻은 이미지는 UNDEFINED),
        // 깊이는 앞선 사용(지난 프레임의 깊이 시험, sampledAfter 면 셰이더 읽기)을 기다리며. LOAD 가 아니면 내용을 버림.
        const bool msaa = static_cast<bool>(rp->msaaColors[0]);
        VkImageMemoryBarrier barriers[3]{};
        uint32_t barrierCount = 0;
        barriers[barrierCount++] = layoutTransitionBarrier(p->images[index],
            o.color[0].load == LoadOp::LOAD ? p->imageLayouts[index] : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            0, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 1, 1);
        p->imageLayouts[index] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkPipelineStageFlags startSrc = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkPipelineStageFlags startDst = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        if(msaa) {   // MSAA 색 본체: 지난 프레임의 첨부 쓰기 뒤, 내용을 버리고 엶
            barriers[barrierCount++] = layoutTransitionBarrier(static_cast<TextureObject*>(rp->msaaColors[0].get())->image,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 1, 1);
        }
        if(hasDepth) {
            VkImageMemoryBarrier& b = barriers[barrierCount++];
            auto dtex = static_cast<TextureObject*>(rp->depthAttachment().get());
            b = layoutTransitionBarrier(dtex->image,
                o.depth.load == LoadOp::LOAD ? dtex->layout : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 1, 1);
            b.subresourceRange.aspectMask = rp->depthAspects;
            dtex->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            startSrc |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
            startDst |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        }
        vkCmdPipelineBarrier(sl.cmd, startSrc, startDst, 0, 0, nullptr, 0, nullptr, barrierCount, barriers);

        // 패스 시작(지울 값), 뷰포트·가위는 타깃 전체
        // 지울 값의 칸은 첨부 번호(스왑체인 0·깊이 1·MSAA 본체 hasDepth ? 2 : 1)
        VkClearValue clears[3]{};
        for(int k = 0; k < 4; ++k) clears[0].color.float32[k] = o.color[0].clear[k];
        clears[1].depthStencil = { o.depth.clearDepth, o.depth.clearStencil };
        if(msaa) clears[hasDepth ? 2 : 1] = clears[0];
        VkRenderPassBeginInfo rbi{};
        rbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rbi.renderPass = rp->pass;
        rbi.framebuffer = p->framebuffers[index];
        rbi.renderArea = { { 0, 0 }, rp->extent };
        rbi.clearValueCount = 1 + (hasDepth ? 1 : 0) + (msaa ? 1 : 0);
        rbi.pClearValues = clears;
        vkCmdBeginRenderPass(sl.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport vp{ 0.0f, 0.0f, float(rp->extent.width), float(rp->extent.height), 0.0f, 1.0f };
        vkCmdSetViewport(sl.cmd, 0, 1, &vp);
        vkCmdSetScissor(sl.cmd, 0, 1, &rbi.renderArea);

        // 기록 콜백. 패스와 깊이 타깃에 이 제출의 번호를 찍음
        rp->beginRecording(sl.cmd, serial);
        rp->screenImage = p->images[index];
        rp->screenView = p->views[index];
        rp->screenFramebuffer = p->framebuffers[index];
        if(hasDepth) static_cast<TextureObject*>(rp->depthAttachment().get())->graphicsUse = serial;
        if(msaa) static_cast<TextureObject*>(rp->msaaColors[0].get())->graphicsUse = serial;
#if YR_GPU_PROFILE
        rp->profileNode = profileNode;   // 화면 패스 안 구간이 씀
#endif
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PRESENT, debugName(), false);
        detail::gpuCaptureTargets(captureNode, p->screen, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->endRecording();
        YR_CAPTURE(detail::gpuCaptureNodeClose(captureNode);)
        rp->screenImage = VK_NULL_HANDLE;
        rp->screenView = VK_NULL_HANDLE;
        rp->screenFramebuffer = VK_NULL_HANDLE;

        // 패스 끝: 이미지는 PRESENT_SRC 로, sampledAfter 깊이는 셰이더 읽기 레이아웃으로
        vkCmdEndRenderPass(sl.cmd);
        barrierCount = 0;
        barriers[barrierCount++] = layoutTransitionBarrier(p->images[index],
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, 1, 1);
        p->imageLayouts[index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkPipelineStageFlags endSrc = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkPipelineStageFlags endDst = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;   // present 는 세마포어가 기다림
        if(hasDepth && o.depth.sampledAfter) {
            VkImageMemoryBarrier& b = barriers[barrierCount++];
            b = layoutTransitionBarrier(static_cast<TextureObject*>(rp->depth.get())->image,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 1, 1);
            b.subresourceRange.aspectMask = rp->depthAspects;
            static_cast<TextureObject*>(rp->depth.get())->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            endSrc |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            endDst |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        }
        vkCmdPipelineBarrier(sl.cmd, endSrc, endDst, 0, 0, nullptr, 0, nullptr, barrierCount, barriers);
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) captureNodeContents(sl.cmd, serial, captureNode, rp, nullptr);)
#if YR_GPU_PROFILE
        detail::gpuProfileLabelEnd(sl.cmd);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(sl.cmd, profileNode, true);
#endif
        vkEndCommandBuffer(sl.cmd);

        // 제출: 먼저 돈 병렬 노드와 이 노드(기록 중 업로드를 앞 배치로, acquire 대기·이미지별 세마포어 신호)를 한 번에
        ctx->recording = false;
        VulkanContext::PendingNode node{ sl.cmd, serial, std::move(ctx->rides) };
        ctx->rides.clear();
        node.wait = sl.acquired;
        node.waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        node.signal = p->rendered[index];
        ctx->pendingNodes.pushBack(std::move(node));
        r = submitPending();
        if(r != VK_SUCCESS) {
            // 실행되지 않음(submitPending 이 번호를 정리함). acquire 세마포어는 신호된 채라 새로 만들고, 스왑체인은 다음 프레임에 다시 만듦.
            LOGWITH("Present node submission failed:", static_cast<int>(r));
            VkSemaphoreCreateInfo smi{};
            smi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            vkDestroySemaphore(ctx->device, sl.acquired, nullptr);
            if(vkCreateSemaphore(ctx->device, &smi, nullptr, &sl.acquired) != VK_SUCCESS) sl.acquired = VK_NULL_HANDLE;
            sl.serial = 0;
            p->outdated = true;
            p->slot = (p->slot + 1) % SLOTS;
            failed(r);
            return;
        }

        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &p->rendered[index];
        present.swapchainCount = 1;
        present.pSwapchains = &p->swapchain;
        present.pImageIndices = &index;
        {
            detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
            r = vkQueuePresentKHR(ctx->graphicsQueue, &present);
        }
        p->slot = (p->slot + 1) % SLOTS;

        switch(r) {
            case VK_SUCCESS:
                status = suboptimal ? SurfaceStatus::SUBOPTIMAL : SurfaceStatus::READY;
                p->outdated = suboptimal;
                break;
            case VK_SUBOPTIMAL_KHR:
                status = SurfaceStatus::SUBOPTIMAL;
                p->outdated = true;
                break;
            case VK_ERROR_OUT_OF_DATE_KHR:   // 표시되지 않음. 바로 다시 만들고 이 프레임은 건너뛴 것으로
                r = rebuildSwapchain(*p, width, height);
                if(r != VK_SUCCESS) { failed(r); return; }
                status = SurfaceStatus::RECREATED;
                break;
            case VK_ERROR_SURFACE_LOST_KHR:
                deviceWaitIdle();
                p->destroySwapchain();
                p->destroySurface();
                status = SurfaceStatus::LOST;
                break;
            default:
                failed(r);
                break;
        }
    }

    TargetLayout PresentGraph::targetLayout() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        TargetLayout t;
        t.color[0] = p && p->swapchain ? p->colorFormat : TextureFormat::NONE;
        t.depthStencil = passOptions->depth.format;
        t.samples = passOptions->sampleCount;
        return t;
    }

    uint32_t PresentGraph::passWidth() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        return p && p->screen ? p->screen.width() : 0;
    }

    uint32_t PresentGraph::passHeight() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        return p && p->screen ? p->screen.height() : 0;
    }

    uint32_t PresentGraph::passRotationQuarters() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        return p && p->screen ? p->screen.rotationQuarters() : 0;
    }

    // =====================================================================
    // 되살리기 (spec-62 3·4단계)
    // =====================================================================
    //
    // 잃은 객체(lost 목록)의 GPU 쪽을 제자리에 다시 만듭니다. 다른 자원 없이 만들 수 있는 것은 reviveGraphicsObjects 가, 다른 자원을 든 것은
    // 그 자원이 모두 살아난 뒤 reviveResourceSets 가 합니다. GPU 가 쓴 내용은 돌아오지 않습니다: 저장 버퍼·저장 텍스처는 0, 렌더 타깃은
    // 처음 쓰는 패스가 이어 그리기(LOAD)여도 지움 값으로 시작합니다(TextureObject::noContent, ChainObject::restart).

    bool detail::isLostObject(const GfxObject* o) noexcept { return o && !isCurrent(static_cast<const VulkanObject*>(o)); }

    bool detail::moveIntoLost(GfxObject* lostObject, GfxObject* freshObject) {
        auto l = static_cast<VulkanObject*>(lostObject), f = static_cast<VulkanObject*>(freshObject);
        if(!l || !f || !ctx || !ctx->device || isCurrent(l) || !isCurrent(f) || l->destroy != f->destroy || f->refs != 1) return false;
        if(l->destroy == destroyBuffer) {
            auto a = static_cast<BufferObject*>(l), b = static_cast<BufferObject*>(f);
            // 이미 만든 세트·쓰는 쪽이 기대하는 꼴(메시인가, 동적 자리, 갱신 가능, 쓰기, 간접 인자)
            if((a->vertexStride != 0) != (b->vertexStride != 0) || a->dynamic != b->dynamic || (a->vertexStride == 0 && a->fixed != b->fixed) || (a->writable && !b->writable)
                || (a->indirect && !b->indirect)) return false;
            *a = std::move(*b);
            *b = BufferObject{};
        }
        else if(l->destroy == destroySampler) {
            auto a = static_cast<SamplerObject*>(l), b = static_cast<SamplerObject*>(f);
            *a = std::move(*b);
            *b = SamplerObject{};
        }
        else if(l->destroy == destroyTexture) {
            auto a = static_cast<TextureObject*>(l), b = static_cast<TextureObject*>(f);
            // 패스 타깃은 reviveGraphicsObjects 가 하고, 데이터 텍스처는 세트가 읽는 꼴이 같아야 합니다(큐브는 배열이 아닌 층 6).
            if(a->target || b->target || a->arrayType != b->arrayType || a->volume != b->volume || a->storage != b->storage
                || (!a->arrayType && a->layers != b->layers) || formatBaseType(a->engineFormat) != formatBaseType(b->engineFormat)) return false;
            TextureObject* const stencilView = a->stencilView;   // 스텐실 보기는 a 를 가리킨 채 따로 되살아남
            *a = std::move(*b);
            a->stencilView = stencilView;
            *b = TextureObject{};
        }
        else if(l->destroy == destroyShaderModule) {
            auto a = static_cast<ShaderModuleObject*>(l), b = static_cast<ShaderModuleObject*>(f);
            *a = std::move(*b);
            *b = ShaderModuleObject{};
        }
        else if(l->destroy == destroyPipeline) {
            auto a = static_cast<PipelineObject*>(l), b = static_cast<PipelineObject*>(f);
            *a = std::move(*b);
            *b = PipelineObject{};
        }
        else if(l->destroy == destroyComputePipeline) {
            auto a = static_cast<ComputePipelineObject*>(l), b = static_cast<ComputePipelineObject*>(f);
            *a = std::move(*b);
            *b = ComputePipelineObject{};
        }
        else if(l->destroy == destroyRenderPassObject) {
            auto a = static_cast<RenderPassObject*>(l), b = static_cast<RenderPassObject*>(f);
            *a = std::move(*b);
            *b = RenderPassObject{};
        }
        else if(l->destroy == destroyChainObject) {
            auto a = static_cast<ChainObject*>(l), b = static_cast<ChainObject*>(f);
            RenderPass passes[ChainObject::MAX_SUB];   // 앱이 쥔 서브패스 패스도 제자리에서
            for(uint32_t k = 0; k < ChainObject::MAX_SUB; ++k) passes[k] = std::move(a->passes[k]);
            *a = std::move(*b);
            *b = ChainObject{};
            for(uint32_t k = 0; k < ChainObject::MAX_SUB; ++k) {
                if(!passes[k]) continue;
                moveIntoLost(passes[k].get(), a->passes[k].get());
                static_cast<RenderPassObject*>(passes[k].get())->chain = a;
                a->passes[k] = std::move(passes[k]);
            }
        }
        else if(l->destroy == destroyAccel) {
            auto a = static_cast<AccelObject*>(l), b = static_cast<AccelObject*>(f);
            // 빌드는 다시 해야 합니다. TLAS 의 인스턴스는 CPU 에 있으므로 남기고, 다음 ComputePass::build 가 BLAS 의 새 주소로 잇습니다.
            const bool rebuild = a->built || a->rebuild;
            Array<VkAccelerationStructureInstanceKHR> shadow = std::move(a->shadow);
            CowArray<AccelerationStructure> refs;
            refs.swap(a->refs);
            *a = std::move(*b);
            *b = AccelObject{};
            if(a->kind == AccelerationStructureKind::BOTTOM_LEVEL) a->rebuild = rebuild;
            else {
                a->shadow = std::move(shadow);
                a->refs.swap(refs);
                a->relink = !a->refs.empty();
            }
        }
        else return false;
        for(VulkanObject*& o : ctx->upload.stamps) if(o == f) o = l;   // 묶음 안에서 만든 것: 제출 번호를 받을 객체도 바꿈
        l->uploadSerial = f->uploadSerial;
        l->graphicsUse = f->graphicsUse;
        f->uploadSerial = f->graphicsUse = 0;
        ctx->live.revive(l, lost, ctx->generation);
        return true;
    }

    void detail::reviveGraphicsObjects() {
        if(!ctx || !ctx->device || !lost.head) return;
        const UploadBatch batch;   // 올리기를 한 번에 제출
        Array<VulkanObject*> todo;   // 되살리면 목록에서 빠지므로 먼저 모음
        // 1. CPU 사본이 있는 버퍼와 0 으로 시작한 고정 버퍼. 옛 디바이스의 번호가 남지 않게 사본 칸을 새로 씁니다.
        for(VulkanObject* o = lost.head; o; o = o->liveNext) {
            if(o->destroy != destroyBuffer) continue;
            auto b = static_cast<BufferObject*>(o);
            if(!b->shadow.empty() || b->zeroed) todo.pushBack(o);
        }
        for(VulkanObject* o : todo) {
            auto b = static_cast<BufferObject*>(o);
            BufferCopy c{};
            c.vertexCount = b->copies[b->current].vertexCount;
            c.indexCount = b->copies[b->current].indexCount;
            o->uploadSerial = o->graphicsUse = 0;
            VkResult r = createVkBuffer(b->size, b->usage, !b->fixed, &c.buffer, &c.alloc, &c.mapped);
            if(r == VK_SUCCESS && b->fixed) {
                Array<uint8_t> zeros;
                if(b->zeroed) zeros.assign(static_cast<size_t>(b->size), 0);
                const UploadRegion region{ b->zeroed ? zeros.data() : b->shadow.data(), 0, b->size };
                r = recordUpload(b, c.buffer, &region, 1);
                if(r != VK_SUCCESS) vmaDestroyBuffer(ctx->vma, c.buffer, c.alloc);
            }
            if(r != VK_SUCCESS) {
                failVk(r);
                continue;
            }
            if(!b->fixed) writeCopy(c, 0, b->shadow.data(), b->size);
            for(BufferCopy& old : b->copies) old = BufferCopy{};
            b->copies[0] = c;
            b->copyCount = 1;
            b->current = 0;
            ctx->live.revive(o, lost, ctx->generation);
        }
        // 2. 샘플러. 옵션이 같은 잃은 것이 여럿일 수 있어, 있는 것을 돌려받지 않게 합치기 표를 잠시 비웁니다.
        todo.clear();
        for(VulkanObject* o = lost.head; o; o = o->liveNext) if(o->destroy == destroySampler) todo.pushBack(o);
        Array<VulkanObject*> table;
        table.swap(ctx->samplers);
        for(VulkanObject* o : todo) {
            const Sampler fresh = Graphics::createSampler(static_cast<SamplerObject*>(o)->options);
            if(fresh && moveIntoLost(o, fresh.get())) table.pushBack(o);
        }   // fresh 는 놓이며 표에서 스스로 빠짐
        table.swap(ctx->samplers);
        // 3. 패스·사슬이 만든 타깃 텍스처. 텍스처마다 하나씩이라, 여러 패스가 함께 쓰는(shareFrom) 것도 앱이 따로 쥔 것도 한 번에 됩니다.
        todo.clear();
        for(VulkanObject* o = lost.head; o; o = o->liveNext) {
            if(o->destroy == destroyTexture && static_cast<TextureObject*>(o)->imageUsage) todo.pushBack(o);
        }
        for(VulkanObject* o : todo) {
            auto t = static_cast<TextureObject*>(o);
            const bool isDepth = isDepthFormat(t->engineFormat);
            VkImageCreateInfo ii{};
            ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ii.imageType = VK_IMAGE_TYPE_2D;
            ii.format = t->format;
            ii.extent = { t->width, t->height, 1 };
            ii.mipLevels = 1;
            ii.arrayLayers = 1;
            ii.samples = t->samples;
            ii.tiling = VK_IMAGE_TILING_OPTIMAL;
            ii.usage = t->imageUsage;
            ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VmaAllocationCreateInfo ai{};
            ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
            VkResult r = VK_ERROR_FEATURE_NOT_PRESENT;
            if(ii.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) {   // 지연 할당이던 것(createRenderPass 와 같음)
                ai.usage = VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED;
                r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
                if(r != VK_SUCCESS) ii.usage &= ~VkImageUsageFlags(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
            }
            if(r != VK_SUCCESS) {
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                r = vmaCreateImage(ctx->vma, &ii, &ai, &t->image, &t->alloc, nullptr);
            }
            if(r == VK_SUCCESS) {
                VkImageViewCreateInfo vi{};
                vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image = t->image;
                vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vi.format = t->format;
                vi.subresourceRange = { isDepth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1 };
                r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
            }
            // 셰이더가 읽는 단일 표본 타깃은 처음부터 셰이더 읽기 레이아웃으로(createRenderPass 의 sampledAfter 와 같음)
            const bool sampled = t->samples == VK_SAMPLE_COUNT_1_BIT && (t->imageUsage & VK_IMAGE_USAGE_SAMPLED_BIT);
            if(r == VK_SUCCESS && sampled) r = openUploadCmd();
            if(r != VK_SUCCESS) {
                releaseTextureGpu(t, ctx->vma);
                failVk(r);
                continue;
            }
            t->imageUsage = ii.usage;
            t->uploadSerial = t->graphicsUse = 0;
            t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
            if(sampled) {
                VkImageMemoryBarrier init = layoutTransitionBarrier(t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    0, VK_ACCESS_SHADER_READ_BIT, 1, 1);
                if(isDepth) init.subresourceRange.aspectMask = hasStencil(t->engineFormat) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
                UploadRecorder& u = ctx->upload;
                if(ctx->hasTransferQueue) u.acquireImages.pushBack(init);
                else vkCmdPipelineBarrier(u.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &init);
                t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                t->uploadSerial = UNSUBMITTED;
                u.stamps.pushBack(t);
            }
            t->noContent.assign(1, 1);
            ctx->live.revive(t, lost, ctx->generation);
        }
        // 4. 재료가 있는 것.
        for(int order = 0; order < GfxRecipe::ORDERS; ++order) {
            todo.clear();
            for(VulkanObject* o = lost.head; o; o = o->liveNext) if(o->recipe && o->recipe->order == order) todo.pushBack(o);
            for(VulkanObject* o : todo) {
                if(!o->recipe->remake(o) || o->destroy != destroyTexture) continue;
                auto t = static_cast<TextureObject*>(o);
                if(t->renderTarget) t->noContent.assign(size_t(t->layers) * t->mipLevels, 1);
            }
        }
    }

    void detail::reviveResourceSets() {
        if(!ctx || !ctx->device || !lost.head) return;
        const UploadBatch batch;
        Array<VulkanObject*> todo;
        // 1. 스텐실 보기(뷰 하나) — 원래 텍스처가 살아난 뒤
        for(VulkanObject* o = lost.head; o; o = o->liveNext) {
            if(o->destroy == destroyStencilView && !isLostObject(static_cast<TextureObject*>(o)->owner.get())) todo.pushBack(o);
        }
        for(VulkanObject* o : todo) {
            auto t = static_cast<TextureObject*>(o);
            auto owner = static_cast<const TextureObject*>(t->owner.get());
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = owner->image;
            vi.viewType = t->arrayType ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
            vi.format = owner->format;
            vi.subresourceRange = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, owner->mipLevels, 0, owner->layers };
            const VkResult r = vkCreateImageView(ctx->device, &vi, nullptr, &t->view);
            if(r != VK_SUCCESS) {
                failVk(r);
                continue;
            }
            t->image = owner->image;
            t->mipLevels = owner->mipLevels;
            t->layers = owner->layers;
            t->uploadSerial = owner->uploadSerial;
            t->graphicsUse = 0;
            if(t->uploadSerial == UNSUBMITTED) ctx->upload.stamps.pushBack(t);
            ctx->live.revive(t, lost, ctx->generation);
        }
        // 2. 렌더 패스(텍스처 타깃은 주인이 다시 채울 수 있음)·사슬. 화면 패스는 화면 노드가 스스로, 사슬의 서브패스는 사슬과 함께.
        todo.clear();
        for(VulkanObject* o = lost.head; o; o = o->liveNext) {
            if(o->destroy == destroyRenderPassObject) {
                auto p = static_cast<RenderPassObject*>(o);
                bool ok = !p->screen && !p->chain && !isLostObject(p->depth.get()) && !isLostObject(p->msaaDepth.get());
                for(uint32_t i = 0; i < p->colorCount; ++i) ok = ok && !isLostObject(p->colors[i].get()) && !isLostObject(p->msaaColors[i].get());
                if(ok) todo.pushBack(o);
            }
            else if(o->destroy == destroyChainObject) {
                auto c = static_cast<ChainObject*>(o);
                bool ok = !isLostObject(c->depth.get());
                for(uint32_t i = 0; i < ChainObject::MAX_COLOR; ++i) ok = ok && !isLostObject(c->colors[i].get()) && !isLostObject(c->results[i].get());
                if(ok) todo.pushBack(o);
            }
        }
        for(VulkanObject* o : todo) {
            if(o->destroy == destroyChainObject) {
                revivingChain = static_cast<ChainObject*>(o);
                const RenderPassChain fresh = Graphics::createRenderPassChain(revivingChain->options);
                revivingChain = nullptr;
                if(fresh) moveIntoLost(o, fresh.get());
                continue;
            }
            revivingPass = static_cast<RenderPassObject*>(o);
            const RenderPass fresh = Graphics::createRenderPass(revivingPass->options);
            revivingPass = nullptr;
            if(fresh) moveIntoLost(o, fresh.get());
        }
        // 3. 복사 받는 쪽(내용 없음). 원본과 무관하게 크기·포맷만으로.
        todo.clear();
        for(VulkanObject* o = lost.head; o; o = o->liveNext) if(o->destroy == destroyCopyTarget) todo.pushBack(o);
        for(VulkanObject* o : todo) {
            auto c = static_cast<CopyTargetObject*>(o);
            TextureObject* made = nullptr;
            const VkResult r = c->allocate(&made);
            if(r != VK_SUCCESS) {
                failVk(r);
                continue;
            }
            const bool ok = !made || moveIntoLost(c->texture.get(), made);
            if(made) disposeObject(made);   // 옮겼으면 빈 껍데기
            if(!ok) continue;
            c->uploadSerial = c->graphicsUse = 0;
            ctx->live.revive(c, lost, ctx->generation);
        }
        // 4. 가속 구조. BLAS 는 메시가 다시 채워진 뒤, TLAS 는 바로(잇는 것은 다음 빌드 — ComputePass::build).
        todo.clear();
        for(VulkanObject* o = lost.head; o; o = o->liveNext) {
            if(o->destroy == destroyAccel && !isLostObject(static_cast<AccelObject*>(o)->mesh.get())) todo.pushBack(o);
        }
        for(VulkanObject* o : todo) {
            auto a = static_cast<AccelObject*>(o);
            const AccelerationStructure fresh = a->kind == AccelerationStructureKind::BOTTOM_LEVEL ? Graphics::createBottomLevel(a->mesh, a->options)
                : Graphics::createTopLevel(a->capacity, TopLevelCreationOptions{ a->fastTrace });
            if(fresh) moveIntoLost(o, fresh.get());
        }
        // 5. 자원 표와 세트.
        todo.clear();
        for(VulkanObject* o = lost.head; o; o = o->liveNext) {
            if(o->destroy != destroySet) continue;
            auto s = static_cast<SetObject*>(o);
            bool ok = true;
            for(const Array<UniformBuffer>* list : { &s->uniformBuffers, &s->dynamicUniformBuffers }) {
                for(const UniformBuffer& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Array<StorageBuffer>* list : { &s->storageBuffers, &s->dynamicStorageBuffers }) {
                for(const StorageBuffer& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Array<Texture>* list : { &s->textures, &s->storageTextures, &s->inputAttachments }) {
                for(const Texture& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Sampler& h : s->samplers) ok = ok && !isLostObject(h.get());
            for(const AccelerationStructure& h : s->accels) ok = ok && !isLostObject(h.get());
            if(ok) todo.pushBack(o);
        }
        for(VulkanObject* o : todo) {
            auto s = static_cast<SetObject*>(o);
            if(s->table) {   // 빈 표를 새로 만들어 풀·사본만 가져오고 칸을 모두 다시 씀
                TextureTableCreationOptions to;
                to.slotCount = static_cast<uint32_t>(s->textures.size());
                const TextureTable fresh = Graphics::createTextureTable(to);
                if(!fresh) continue;
                TableState& t = *s->table;
                auto f = static_cast<SetObject*>(const_cast<GfxObject*>(fresh.get()));
                s->layout = f->layout;
                t.pool = f->table->pool;
                f->table->pool = VK_NULL_HANDLE;
                t.copies[0] = f->table->copies[0];
                t.copies[0].version = 0;
                t.copyCount = 1;
                t.current = 0;
                t.slots.reclaim(UINT64_MAX);   // 옛 디바이스의 번호로 기다리던 비운 칸
                writeTableCopy(s, t.copies[0]);
            }
            // 변형은 처음 묶을 때 만듦(SetObject::current)
            else if(ctx->layouts.acquireSet(ctx->device, s->desc, s->stages, &s->layout) != VK_SUCCESS) continue;
            s->graphicsUse = 0;
            ctx->live.revive(s, lost, ctx->generation);
        }
    }

    // =====================================================================
    // 저수준 접근 (spec-04l G6a, yr_gfx_vulkan.h)
    // =====================================================================
    //
    // 엔진이 들고 있는 것을 그대로 돌려줍니다(새로 만들지 않음 — 세트 변형만 없으면 만듦). 화면 패스는 색 타깃이 스왑체인 이미지라
    // colors 가 비어 있고(colorCount 1), 지금 이미지·뷰·프레임버퍼는 화면 노드가 record 동안 screenImage 등에 둡니다.

    VkInstance GfxLowLevel::getInstance() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx ? ctx->instance : VK_NULL_HANDLE;
    }

    VkPhysicalDevice GfxLowLevel::getPhysicalDevice() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx && ctx->device ? ctx->gpu : VK_NULL_HANDLE;
    }

    VkDevice GfxLowLevel::getDevice() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx ? ctx->device : VK_NULL_HANDLE;
    }

    VmaAllocator GfxLowLevel::getAllocator() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx && ctx->device ? ctx->vma : VK_NULL_HANDLE;
    }

    VkQueue GfxLowLevel::getGraphicsQueue() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx && ctx->device ? ctx->gq.queue : VK_NULL_HANDLE;
    }

    uint32_t GfxLowLevel::getGraphicsQueueFamily() {
        YR_GFX_TICK_ONLY(0);
        return ctx && ctx->device ? ctx->gq.family : 0;
    }

    VkQueue GfxLowLevel::getTransferQueue() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx && ctx->device && ctx->hasTransferQueue ? ctx->tq.queue : VK_NULL_HANDLE;
    }

    uint32_t GfxLowLevel::getTransferQueueFamily() {
        YR_GFX_TICK_ONLY(VK_QUEUE_FAMILY_IGNORED);
        return ctx && ctx->device && ctx->hasTransferQueue ? ctx->tq.family : VK_QUEUE_FAMILY_IGNORED;
    }

    VkPipelineCache GfxLowLevel::getPipelineCache() {
        YR_GFX_TICK_ONLY(VK_NULL_HANDLE);
        return ctx && ctx->device ? ctx->pipelineCache : VK_NULL_HANDLE;
    }

    uint64_t GfxLowLevel::lastSubmitted() {
        YR_GFX_TICK_ONLY(0);
        return ctx && ctx->device ? ctx->gq.submitted : 0;
    }

    uint64_t GfxLowLevel::lastCompleted() {
        YR_GFX_TICK_ONLY(0);
        if(!ctx || !ctx->device) return 0;
        ctx->gq.poll(ctx->device);   // 막지 않고 끝난 칸을 거둠(거둔 해제 대상은 다음 releaseFinished 가 판정)
        return ctx->gq.completed;
    }

    void GfxLowLevel::forgetState() {}

    VkCommandBuffer GfxLowLevel::getCommandBuffer(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("GfxLowLevel::getCommandBuffer(RenderPass) outside recording"); return VK_NULL_HANDLE; }
        return p->cmd;
    }

    VkCommandBuffer GfxLowLevel::getCommandBuffer(const ComputePass& pass) {
        auto d = static_cast<const ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->cmd) { YR_DEBUG_ALERT("GfxLowLevel::getCommandBuffer(ComputePass) outside recording"); return VK_NULL_HANDLE; }
        return d->cmd;
    }

    VkRenderPass GfxLowLevel::getRenderPass(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_NULL_HANDLE; }
        return p->pass;
    }

    VkFramebuffer GfxLowLevel::getFramebuffer(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_NULL_HANDLE; }
        if(p->framebuffer) return p->framebuffer;
        // 화면 패스: 지금 이미지의 것(record 안에서만)
        if(!p->screenFramebuffer) YR_DEBUG_ALERT("GfxLowLevel::getFramebuffer of the screen pass outside recording");
        return p->screenFramebuffer;
    }

    VkImage GfxLowLevel::getColorImage(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_NULL_HANDLE; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorImage index", i, "out of range; the pass has", p->colorCount, "color targets"); return VK_NULL_HANDLE; }
        if(p->colors[i]) return static_cast<const TextureObject*>(p->colors[i].get())->image;
        if(!p->screenImage) YR_DEBUG_ALERT("GfxLowLevel::getColorImage of the screen pass outside recording");
        return p->screenImage;
    }

    VkImageView GfxLowLevel::getColorView(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_NULL_HANDLE; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorView index", i, "out of range; the pass has", p->colorCount, "color targets"); return VK_NULL_HANDLE; }
        if(p->textureViews[i]) return p->textureViews[i];   // 텍스처 타깃(spec-38 GB①): 그 (layer, mip) 의 뷰
        if(p->colors[i]) return static_cast<const TextureObject*>(p->colors[i].get())->view;
        if(!p->screenView) YR_DEBUG_ALERT("GfxLowLevel::getColorView of the screen pass outside recording");
        return p->screenView;
    }

    VkImage GfxLowLevel::getDepthImage(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_NULL_HANDLE; }
        // 깊이 첨부(표본 > 1 이면 MSAA 본체 — 결과는 패스 뒤에 resolve 됨)
        if(!p->depthAttachment()) { YR_DEBUG_ALERT("GfxLowLevel::getDepthImage: the pass has no depth target"); return VK_NULL_HANDLE; }
        return static_cast<const TextureObject*>(p->depthAttachment().get())->image;
    }

    VkImageView GfxLowLevel::getDepthView(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_NULL_HANDLE; }
        if(!p->depthAttachment()) { YR_DEBUG_ALERT("GfxLowLevel::getDepthView: the pass has no depth target"); return VK_NULL_HANDLE; }
        // D24S8 을 셰이더로 읽으면 텍스처의 뷰는 깊이만이라 첨부용 뷰를 따로 둠(createRenderPass)
        return p->depthAttachmentView ? p->depthAttachmentView : static_cast<const TextureObject*>(p->depthAttachment().get())->view;
    }

    VkImageLayout GfxLowLevel::getLayout(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getLayout index", i, "out of range; the pass has", p->colorCount, "color targets"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        // 텍스처 타깃(spec-38 GB①): 그 하위 자원은 record 동안 첨부 레이아웃, 그 밖은 셰이더 읽기
        if(p->textureTarget[i]) return p->cmd ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if(p->colors[i]) return static_cast<const TextureObject*>(p->colors[i].get())->layout;
        // 화면 패스: 스왑체인 이미지는 record 동안만 첨부 레이아웃이고, 그 밖은 화면 노드의 것
        if(!p->screenImage) { YR_DEBUG_ALERT("GfxLowLevel::getLayout of the screen pass outside recording"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    VkImageLayout GfxLowLevel::getDepthLayout(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        if(!p->depthAttachment()) { YR_DEBUG_ALERT("GfxLowLevel::getDepthLayout: the pass has no depth target"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        if(p->textureTarget[RenderPassObject::DEPTH_TARGET]) {   // 텍스처 타깃(spec-38 GB①)
            return p->cmd ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        return static_cast<const TextureObject*>(p->depthAttachment().get())->layout;
    }

    void GfxLowLevel::forgetState(RenderPass& pass) {
        auto p = static_cast<RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->cmd) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(RenderPass) outside recording"); return; }
        p->pipeline = nullptr;
        for(RenderPassObject::BoundSet& b : p->bound) b = RenderPassObject::BoundSet{};
        p->boundVertex = p->boundInstance = p->boundIndex = VK_NULL_HANDLE;
    }

    void GfxLowLevel::forgetState(ComputePass& pass) {
        auto d = static_cast<ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->cmd) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(ComputePass) outside recording"); return; }
        d->pipeline = nullptr;
        for(RenderPassObject::BoundSet& b : d->bound) b = RenderPassObject::BoundSet{};
    }

    VkBuffer GfxLowLevel::getBuffer(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return VK_NULL_HANDLE; }
        return b->copies[b->current].buffer;
    }

    VkBuffer GfxLowLevel::getBuffer(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return VK_NULL_HANDLE; }
        return b->copies[b->current].buffer;
    }

    VkBuffer GfxLowLevel::getBuffer(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return VK_NULL_HANDLE; }
        return b->copies[b->current].buffer;
    }

    VmaAllocation GfxLowLevel::getAllocation(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return VK_NULL_HANDLE; }
        return b->copies[b->current].alloc;
    }

    VmaAllocation GfxLowLevel::getAllocation(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return VK_NULL_HANDLE; }
        return b->copies[b->current].alloc;
    }

    VmaAllocation GfxLowLevel::getAllocation(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return VK_NULL_HANDLE; }
        return b->copies[b->current].alloc;
    }

    VkDeviceSize GfxLowLevel::getIndexOffset(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !isCurrent(b)) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->indexCapacity ? b->indexOffset : 0;
    }

    VkImage GfxLowLevel::getImage(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !isCurrent(t)) { YR_DEBUG_ALERT("empty or stale Texture handle"); return VK_NULL_HANDLE; }
        return t->image;
    }

    VkImageView GfxLowLevel::getImageView(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !isCurrent(t)) { YR_DEBUG_ALERT("empty or stale Texture handle"); return VK_NULL_HANDLE; }
        return t->view;
    }

    VmaAllocation GfxLowLevel::getAllocation(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !isCurrent(t)) { YR_DEBUG_ALERT("empty or stale Texture handle"); return VK_NULL_HANDLE; }
        return t->alloc;
    }

    VkImageLayout GfxLowLevel::getLayout(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !isCurrent(t)) { YR_DEBUG_ALERT("empty or stale Texture handle"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        if(t->target) { YR_DEBUG_ALERT("GfxLowLevel::getLayout: a render pass target follows its pass; use getLayout(pass, i) or getDepthLayout(pass)"); return VK_IMAGE_LAYOUT_UNDEFINED; }
        return t->shaderLayout;
    }

    VkSampler GfxLowLevel::getSampler(const Sampler& sampler) {
        auto s = static_cast<const SamplerObject*>(sampler.get());
        if(!s || !isCurrent(s)) { YR_DEBUG_ALERT("empty or stale Sampler handle"); return VK_NULL_HANDLE; }
        return s->sampler;
    }

    VkPipeline GfxLowLevel::getPipeline(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return VK_NULL_HANDLE; }
        return p->pipeline;
    }

    VkPipelineLayout GfxLowLevel::getPipelineLayout(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return VK_NULL_HANDLE; }
        return p->layout->layout;
    }

    VkPipeline GfxLowLevel::getPipeline(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return VK_NULL_HANDLE; }
        return p->pipeline;
    }

    VkPipelineLayout GfxLowLevel::getPipelineLayout(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !isCurrent(p)) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return VK_NULL_HANDLE; }
        return p->layout->layout;
    }

    VkDescriptorSet GfxLowLevel::getDescriptorSet(const ShaderResourceSet& set) {
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !isCurrent(s)) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return VK_NULL_HANDLE; }
        VkDescriptorSet out = VK_NULL_HANDLE;
        const VkResult r = s->current(&out);
        if(r != VK_SUCCESS) { YR_DEBUG_ALERT("GfxLowLevel::getDescriptorSet: failed to make the current variant:", static_cast<int>(r)); return VK_NULL_HANDLE; }
        return out;
    }

    VkDescriptorSetLayout GfxLowLevel::getDescriptorSetLayout(const ShaderResourceSet& set) {
        auto s = static_cast<const SetObject*>(set.get());
        if(!s || !isCurrent(s)) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return VK_NULL_HANDLE; }
        return s->layout->layout;
    }

#if YR_GPU_PROFILE
    // 디버그 이름(spec-29 GT ③a): 지금 있는 원래 핸들 모두에. 나중에 만드는 것(링 사본·세트 변형·인스턴스 버퍼 사본)은 만드는 자리에서 닮.
    void detail::gfxDebugNameChanged(GfxObject* o) noexcept {
        auto v = static_cast<VulkanObject*>(o);
        const char* n = o->debugName.cStr();
        if(v->destroy == destroyBuffer) {
            auto b = static_cast<BufferObject*>(v);
            for(uint32_t i = 0; i < b->copyCount; ++i) nameVk(n, GpuDebugObjectType::BUFFER, b->copies[i].buffer);
            nameVk(n, GpuDebugObjectType::BUFFER, b->accelPositions.buffer);
        }
        else if(v->destroy == destroySampler) nameVk(n, GpuDebugObjectType::SAMPLER, static_cast<SamplerObject*>(v)->sampler);
        else if(v->destroy == destroyTexture) {
            auto t = static_cast<TextureObject*>(v);
            nameVk(n, GpuDebugObjectType::TEXTURE, t->image);
            nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, t->view);
            for(VkImageView mv : t->mipViews) nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, mv);
        }
        else if(v->destroy == destroyShaderModule) nameVk(n, GpuDebugObjectType::SHADER, static_cast<ShaderModuleObject*>(v)->module);
        else if(v->destroy == destroyPipeline) nameVk(n, GpuDebugObjectType::PIPELINE, static_cast<PipelineObject*>(v)->pipeline);
        else if(v->destroy == destroyComputePipeline) nameVk(n, GpuDebugObjectType::PIPELINE, static_cast<ComputePipelineObject*>(v)->pipeline);
        else if(v->destroy == destroyAccel) {
            auto a = static_cast<AccelObject*>(v);
            nameVk(n, GpuDebugObjectType::ACCELERATION_STRUCTURE, a->handle);
            nameVk(n, GpuDebugObjectType::BUFFER, a->buffer);
            for(uint32_t i = 0; i < a->copyCount; ++i) nameVk(n, GpuDebugObjectType::BUFFER, a->copies[i].buffer);
        }
        else if(v->destroy == destroySet) {
            const SetObject::VariantList* list = static_cast<SetObject*>(v)->variants.load();
            if(list) for(const SetObject::Variant& x : list->items) nameVk(n, GpuDebugObjectType::SET, x.set);
        }
        else if(v->destroy == destroyRenderPassObject) {
            auto p = static_cast<RenderPassObject*>(v);
            nameVk(n, GpuDebugObjectType::RENDER_PASS, p->pass);
            nameVk(n, GpuDebugObjectType::FRAMEBUFFER, p->framebuffer);
            nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, p->depthAttachmentView);
            nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, p->depthResultView);
            // 패스가 만든 타깃 텍스처(③b — 다른 백엔드와 같은 규칙): 제 이름이 없으면 패스 이름으로
            auto target = [n](const Texture& h) {
                auto t = static_cast<TextureObject*>(h.get());
                if(!t || !t->debugName.empty()) return;
                nameVk(n, GpuDebugObjectType::TEXTURE, t->image);
                nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, t->view);
            };
            for(const Texture& h : p->colors) target(h);
            target(p->depth);
            for(const Texture& h : p->msaaColors) target(h);
            target(p->msaaDepth);
        }
        else if(v->destroy == destroyChainObject) {
            auto c = static_cast<ChainObject*>(v);
            nameVk(n, GpuDebugObjectType::RENDER_PASS, c->pass);
            nameVk(n, GpuDebugObjectType::FRAMEBUFFER, c->framebuffer);
            nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, c->depthAttachmentView);
            for(uint32_t k = 0; k < ChainObject::MAX_SUB; ++k) {
                nameVk(n, GpuDebugObjectType::RENDER_PASS, c->subPasses[k]);
                nameVk(n, GpuDebugObjectType::FRAMEBUFFER, c->subFramebuffers[k]);
            }
        }
        else if(v->destroy == destroyCopyTarget) {
            auto c = static_cast<CopyTargetObject*>(v);
            nameVk(n, GpuDebugObjectType::BUFFER, c->buffer);
            if(auto t = static_cast<TextureObject*>(c->texture.get())) {   // TEXTURE 꼴의 이미지는 복사 대상의 이름으로
                nameVk(n, GpuDebugObjectType::TEXTURE, t->image);
                nameVk(n, GpuDebugObjectType::TEXTURE_VIEW, t->view);
            }
        }
    }
#endif
}
