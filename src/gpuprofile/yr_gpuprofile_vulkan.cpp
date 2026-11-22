#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#define VK_NO_PROTOTYPES   // 로더에 링크하지 않음 — 엔진이 넘긴 vkGetInstanceProcAddr 로 부름(spec-29 GT)
#include "../../externals/vulkan/vulkan.h"

// 측정 모듈의 Vulkan 쪽(spec-29 GT ①): timestamp 질의 풀 하나(링 전체), 기록 명령 버퍼에 비우기·쓰기, 기다리지 않고 읽기.

namespace yr::gpuprofile::backend {
    namespace {
        struct Vk {
            VkDevice device = VK_NULL_HANDLE;
            VkQueryPool pool = VK_NULL_HANDLE;
            float period = 1;          // ns / 틱
            uint64_t mask = ~0ull;     // timestampValidBits
            PFN_vkDestroyQueryPool destroyQueryPool = nullptr;
            PFN_vkCmdResetQueryPool cmdResetQueryPool = nullptr;
            PFN_vkCmdWriteTimestamp cmdWriteTimestamp = nullptr;
            PFN_vkGetQueryPoolResults getQueryPoolResults = nullptr;
        } vk;
    }

    bool create(const GpuProfileHost& host, uint32_t* reason) {
        vk = Vk{};
        if(!host.vkGetInstanceProcAddr || !host.vkInstance || !host.vkDevice) {
            *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);   // Vulkan 이 아닌 백엔드(② 까지)
            return false;
        }
        if(host.vkTimestampValidBits == 0 || host.vkTimestampPeriod <= 0) {
            *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
            return false;
        }
        auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(host.vkGetInstanceProcAddr);
        auto instance = static_cast<VkInstance>(host.vkInstance);
        auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
        vk.device = static_cast<VkDevice>(host.vkDevice);
        auto createQueryPool = gdpa ? reinterpret_cast<PFN_vkCreateQueryPool>(gdpa(vk.device, "vkCreateQueryPool")) : nullptr;
        if(gdpa) {
            vk.destroyQueryPool = reinterpret_cast<PFN_vkDestroyQueryPool>(gdpa(vk.device, "vkDestroyQueryPool"));
            vk.cmdResetQueryPool = reinterpret_cast<PFN_vkCmdResetQueryPool>(gdpa(vk.device, "vkCmdResetQueryPool"));
            vk.cmdWriteTimestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp>(gdpa(vk.device, "vkCmdWriteTimestamp"));
            vk.getQueryPoolResults = reinterpret_cast<PFN_vkGetQueryPoolResults>(gdpa(vk.device, "vkGetQueryPoolResults"));
        }
        if(!createQueryPool || !vk.destroyQueryPool || !vk.cmdResetQueryPool || !vk.cmdWriteTimestamp || !vk.getQueryPoolResults) {
            *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
            vk = Vk{};
            return false;
        }
        VkQueryPoolCreateInfo qi{};
        qi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = QUERY_COUNT;
        if(createQueryPool(vk.device, &qi, nullptr, &vk.pool) != VK_SUCCESS) {
            *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
            vk = Vk{};
            return false;
        }
        vk.period = host.vkTimestampPeriod;
        vk.mask = host.vkTimestampValidBits >= 64 ? ~0ull : ((1ull << host.vkTimestampValidBits) - 1);
        *reason = 0;
        return true;
    }

    void destroy() {
        if(vk.pool) vk.destroyQueryPool(vk.device, vk.pool, nullptr);
        vk = Vk{};
    }

    void reset(void* cmd, uint32_t firstQuery, uint32_t count) {
        vk.cmdResetQueryPool(static_cast<VkCommandBuffer>(cmd), vk.pool, firstQuery, count);
    }

    void write(void* cmd, uint32_t query, bool end) {
        vk.cmdWriteTimestamp(static_cast<VkCommandBuffer>(cmd), end ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             vk.pool, query);
    }

    bool read(uint32_t first, uint32_t count, uint64_t* out) {
        uint64_t raw[2 * 2];   // 값·가용 쌍(count ≤ 2)
        if(count > 2) return false;
        const VkResult r = vk.getQueryPoolResults(vk.device, vk.pool, first, count, sizeof(raw), raw, 2 * sizeof(uint64_t),
                                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if(r != VK_SUCCESS && r != VK_NOT_READY) return false;
        for(uint32_t i = 0; i < count; ++i) {
            if(raw[2 * i + 1] == 0) return false;
            out[i] = raw[2 * i];
        }
        return true;
    }

    float ticksToMs(uint64_t begin, uint64_t end) {
        const uint64_t d = (end - begin) & vk.mask;
        return float(double(d) * double(vk.period) / 1.0e6);
    }

    bool tiled() { return false; }   // 데스크톱 ① — android 는 ② 에서
}
