#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#define VK_NO_PROTOTYPES   // 로더에 링크하지 않음 — 엔진이 넘긴 vkGetInstanceProcAddr 로 부름(spec-29 GT)
#include "../../externals/vulkan/vulkan.h"

// 측정 모듈의 Vulkan 쪽(spec-29 GT ①·②a): timestamp 질의 풀 하나(링 전체)·파이프라인 통계 풀 하나(노드마다), 기록 명령 버퍼에
// 비우기·쓰기, 기다리지 않고 읽기. 통계는 장치에 pipelineStatisticsQuery 를 켰을 때(vulkanWants → 엔진). 서브패스의 자국·통계는 그 보조
// 명령 버퍼 안에서 씀(자리 비우기만 사슬 1차 명령 버퍼가 렌더 패스 앞에서).
// 디버그 이름(③a): 인스턴스에 VK_EXT_debug_utils 를 켰을 때(vulkanWants debugUtils → 엔진) vkSetDebugUtilsObjectNameEXT·
// vkCmdBegin/EndDebugUtilsLabelEXT.

namespace yr::gpuprofile {
    namespace {
        // 통계 플래그(차례 = 결과 순서: 비트 오름차순) — yr_gpuprofile.cpp 의 hVulkanWants 와 같음
        constexpr VkQueryPipelineStatisticFlags STAT_FLAGS = VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT |
            VK_QUERY_PIPELINE_STATISTIC_CLIPPING_INVOCATIONS_BIT | VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT |
            VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT | VK_QUERY_PIPELINE_STATISTIC_COMPUTE_SHADER_INVOCATIONS_BIT;

        struct Vk {
            VkDevice device = VK_NULL_HANDLE;
            VkQueryPool pool = VK_NULL_HANDLE;
            VkQueryPool statsPool = VK_NULL_HANDLE;
            float period = 1;          // ns / 틱
            uint64_t mask = ~0ull;     // timestampValidBits
            PFN_vkDestroyQueryPool destroyQueryPool = nullptr;
            PFN_vkCmdResetQueryPool cmdResetQueryPool = nullptr;
            PFN_vkCmdWriteTimestamp cmdWriteTimestamp = nullptr;
            PFN_vkCmdBeginQuery cmdBeginQuery = nullptr;
            PFN_vkCmdEndQuery cmdEndQuery = nullptr;
            PFN_vkGetQueryPoolResults getQueryPoolResults = nullptr;
            PFN_vkCmdPipelineBarrier cmdPipelineBarrier = nullptr;   // 비교 판
            PFN_vkSetDebugUtilsObjectNameEXT setObjectName = nullptr;
            PFN_vkCmdBeginDebugUtilsLabelEXT cmdBeginLabel = nullptr;
            PFN_vkCmdEndDebugUtilsLabelEXT cmdEndLabel = nullptr;
            uint32_t namesReason = uint32_t(GfxReason::GPU_DEBUG_NAMES);
        } vk;

        void destroy() {
            if(vk.pool) vk.destroyQueryPool(vk.device, vk.pool, nullptr);
            if(vk.statsPool) vk.destroyQueryPool(vk.device, vk.statsPool, nullptr);
            vk = Vk{};
        }

        bool create(const GpuProfileHost& host, uint32_t* reason, uint32_t* statsReason) {
            vk = Vk{};
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            if(!host.vkGetInstanceProcAddr || !host.vkInstance || !host.vkDevice) {
                *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
                return false;
            }
            if(host.vkTimestampValidBits == 0 || host.vkTimestampPeriod <= 0) {
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(host.vkGetInstanceProcAddr);
            auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(static_cast<VkInstance>(host.vkInstance), "vkGetDeviceProcAddr"));
            vk.device = static_cast<VkDevice>(host.vkDevice);
            PFN_vkCreateQueryPool createQueryPool = nullptr;
            if(gdpa) {
                createQueryPool = reinterpret_cast<PFN_vkCreateQueryPool>(gdpa(vk.device, "vkCreateQueryPool"));
                vk.destroyQueryPool = reinterpret_cast<PFN_vkDestroyQueryPool>(gdpa(vk.device, "vkDestroyQueryPool"));
                vk.cmdResetQueryPool = reinterpret_cast<PFN_vkCmdResetQueryPool>(gdpa(vk.device, "vkCmdResetQueryPool"));
                vk.cmdWriteTimestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp>(gdpa(vk.device, "vkCmdWriteTimestamp"));
                vk.cmdBeginQuery = reinterpret_cast<PFN_vkCmdBeginQuery>(gdpa(vk.device, "vkCmdBeginQuery"));
                vk.cmdEndQuery = reinterpret_cast<PFN_vkCmdEndQuery>(gdpa(vk.device, "vkCmdEndQuery"));
                vk.getQueryPoolResults = reinterpret_cast<PFN_vkGetQueryPoolResults>(gdpa(vk.device, "vkGetQueryPoolResults"));
                vk.cmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(gdpa(vk.device, "vkCmdPipelineBarrier"));
            }
            if(!createQueryPool || !vk.destroyQueryPool || !vk.cmdResetQueryPool || !vk.cmdWriteTimestamp || !vk.cmdBeginQuery || !vk.cmdEndQuery ||
               !vk.getQueryPoolResults) {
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
            if(host.vkPipelineStatistics) {
                VkQueryPoolCreateInfo si{};
                si.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
                si.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
                si.queryCount = NODE_COUNT;
                si.pipelineStatistics = STAT_FLAGS;
                if(createQueryPool(vk.device, &si, nullptr, &vk.statsPool) == VK_SUCCESS) *statsReason = 0;
                else vk.statsPool = VK_NULL_HANDLE;
            }
            vk.period = host.vkTimestampPeriod;
            vk.mask = host.vkTimestampValidBits >= 64 ? ~0ull : ((1ull << host.vkTimestampValidBits) - 1);
            if(host.vkDebugUtils) {   // 디버그 이름(③a): 인스턴스 확장이라 인스턴스 함수 주소로
                const auto inst = static_cast<VkInstance>(host.vkInstance);
                vk.setObjectName = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(gipa(inst, "vkSetDebugUtilsObjectNameEXT"));
                vk.cmdBeginLabel = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(gipa(inst, "vkCmdBeginDebugUtilsLabelEXT"));
                vk.cmdEndLabel = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(gipa(inst, "vkCmdEndDebugUtilsLabelEXT"));
                if(vk.setObjectName && vk.cmdBeginLabel && vk.cmdEndLabel) vk.namesReason = 0;
                else {
                    vk.setObjectName = nullptr;
                    vk.cmdBeginLabel = nullptr;
                    vk.cmdEndLabel = nullptr;
                }
            }
            *reason = 0;
            return true;
        }

        void labelBegin(void* cmd, const char* name) {
            if(!vk.cmdBeginLabel) return;
            VkDebugUtilsLabelEXT l{};
            l.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
            l.pLabelName = name;
            vk.cmdBeginLabel(static_cast<VkCommandBuffer>(cmd), &l);
        }
        void labelEnd(void* cmd) {
            if(vk.cmdEndLabel) vk.cmdEndLabel(static_cast<VkCommandBuffer>(cmd));
        }

        VkObjectType objectType(GpuDebugObjectType t) {
            switch(t) {
                case GpuDebugObjectType::TEXTURE: return VK_OBJECT_TYPE_IMAGE;
                case GpuDebugObjectType::TEXTURE_VIEW: return VK_OBJECT_TYPE_IMAGE_VIEW;
                case GpuDebugObjectType::BUFFER: return VK_OBJECT_TYPE_BUFFER;
                case GpuDebugObjectType::SAMPLER: return VK_OBJECT_TYPE_SAMPLER;
                case GpuDebugObjectType::SHADER: return VK_OBJECT_TYPE_SHADER_MODULE;
                case GpuDebugObjectType::PIPELINE: case GpuDebugObjectType::COMPUTE_PIPELINE: return VK_OBJECT_TYPE_PIPELINE;
                case GpuDebugObjectType::RENDERBUFFER: return VK_OBJECT_TYPE_IMAGE;
                case GpuDebugObjectType::SET: return VK_OBJECT_TYPE_DESCRIPTOR_SET;
                case GpuDebugObjectType::RENDER_PASS: return VK_OBJECT_TYPE_RENDER_PASS;
                case GpuDebugObjectType::FRAMEBUFFER: return VK_OBJECT_TYPE_FRAMEBUFFER;
                case GpuDebugObjectType::ACCELERATION_STRUCTURE: return VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR;
            }
            return VK_OBJECT_TYPE_UNKNOWN;
        }

        void objectName(GpuDebugObjectType type, uint64_t handle, const char* name) {
            if(!vk.setObjectName) return;
            VkDebugUtilsObjectNameInfoEXT ni{};
            ni.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
            ni.objectType = objectType(type);
            ni.objectHandle = handle;
            ni.pObjectName = name;
            vk.setObjectName(vk.device, &ni);
        }

        uint32_t namesReason() { return vk.namesReason; }

        void reset(void* cmd, uint32_t node) {
            const auto c = static_cast<VkCommandBuffer>(cmd);
            vk.cmdResetQueryPool(c, vk.pool, node * QUERIES_PER_NODE, QUERIES_PER_NODE);
            if(vk.statsPool) vk.cmdResetQueryPool(c, vk.statsPool, node, 1);
        }

        void write(void* cmd, uint32_t query, bool end) {
            vk.cmdWriteTimestamp(static_cast<VkCommandBuffer>(cmd), end ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 vk.pool, query);
        }

        void statsBegin(void* cmd, uint32_t node, GpuProfileKind) { vk.cmdBeginQuery(static_cast<VkCommandBuffer>(cmd), vk.statsPool, node, 0); }
        void statsEnd(void* cmd, uint32_t node, GpuProfileKind) { vk.cmdEndQuery(static_cast<VkCommandBuffer>(cmd), vk.statsPool, node); }
        bool statsFor(GpuProfileKind) { return vk.statsPool != VK_NULL_HANDLE; }

        /// 비교 판: 실행 장벽(ALL_COMMANDS → ALL_COMMANDS) — 같은 큐의 앞선 제출까지 끝난 뒤에 뒤 명령이 시작(렌더 패스 밖 — open 의 cmd).
        void drain(void* cmd) {
            if(!cmd || !vk.cmdPipelineBarrier) return;
            vk.cmdPipelineBarrier(static_cast<VkCommandBuffer>(cmd), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                  nullptr, 0, nullptr);
        }

        bool readOne(uint32_t q, uint64_t* v) {
            uint64_t raw[2];   // 값·가용
            const VkResult r = vk.getQueryPoolResults(vk.device, vk.pool, q, 1, sizeof(raw), raw, sizeof(raw), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            if((r != VK_SUCCESS && r != VK_NOT_READY) || raw[1] == 0) return false;
            *v = raw[0];
            return true;
        }

        bool readSpan(uint32_t begin, uint32_t end, float* ms) {
            uint64_t a = 0, b = 0;
            if(!readOne(begin, &a) || !readOne(end, &b)) return false;
            *ms = float(double((b - a) & vk.mask) * double(vk.period) / 1.0e6);
            return true;
        }

        bool readMs(uint32_t first, float* ms) {
            uint64_t raw[4];   // 값·가용 쌍 둘
            const VkResult r = vk.getQueryPoolResults(vk.device, vk.pool, first, 2, sizeof(raw), raw, 2 * sizeof(uint64_t),
                                                      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            if((r != VK_SUCCESS && r != VK_NOT_READY) || raw[1] == 0 || raw[3] == 0) return false;
            const uint64_t d = (raw[2] - raw[0]) & vk.mask;
            *ms = float(double(d) * double(vk.period) / 1.0e6);
            return true;
        }

        bool readStats(uint32_t node, uint64_t out[STAT_COUNT]) {
            uint64_t raw[STAT_COUNT + 1];   // 비트 오름차순: 정점, 클리핑 들어감, 클리핑 뒤, 조각, 컴퓨트 + 가용
            const VkResult r = vk.getQueryPoolResults(vk.device, vk.statsPool, node, 1, sizeof(raw), raw, sizeof(raw),
                                                      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            if((r != VK_SUCCESS && r != VK_NOT_READY) || raw[STAT_COUNT] == 0) return false;
            out[0] = raw[0];   // 정점
            out[1] = raw[3];   // 조각
            out[2] = raw[4];   // 컴퓨트
            out[3] = raw[1];   // 클리핑 들어감
            out[4] = raw[2];   // 클리핑 뒤
            return true;
        }
    }

    extern const Backend VULKAN_BACKEND;
#if defined(__ANDROID__)
    constexpr bool TILED = true;    // android GPU 는 타일 방식(spec-29 GT ②b — 결과에 표시)
#else
    constexpr bool TILED = false;
#endif
    const Backend VULKAN_BACKEND = { "vulkan", create, destroy, reset, write, statsBegin, statsEnd, nullptr, nullptr, readMs, readStats, statsFor, TILED, 0,
                                     labelBegin, labelEnd, objectName, namesReason, drain, readSpan };
}
