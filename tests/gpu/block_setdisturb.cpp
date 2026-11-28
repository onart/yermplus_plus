// setdisturb 블록: 세트를 묶을 때 앞 자리 묶음이 흐트러지는(disturbed) 순서를 그리기·디스패치 두 길에서 만듭니다.
//   Vulkan 규칙: 세트 N 을 레이아웃 L 로 묶으면, 앞 자리 M(< N)을 L 과 "M 까지 호환"이 아닌 레이아웃으로 묶어 두었던 것이 무효가 됩니다.
//   엔진이 자기 기록만 보고 다시 묶기를 생략하면 무효인 세트로 그리게 됩니다(VUID-vkCmdDraw-None-08600·vkCmdDispatch 같은 번호).
//   레이아웃 A = 세트 0 에 저장 버퍼, 레이아웃 B = 세트 0 비움 + 세트 1 에 저장 버퍼(세트 0 이 호환 아님).
//   컴퓨트  A(칸 0 = 빨강) → B(다른 버퍼 칸 0 = 초록) → A(칸 2 = 파랑), 한 노드 안(다른 칸이라 디스패치 사이 위험 없음).
//   그리기  찍는 패스를 가로 세 칸으로: A(칸 0) → B(칸 0) → A(칸 2), 가위로 칸을 나눔. 그림은 빨강·초록·파랑 세 띠.
//   검사    세 띠의 색이 정확히 같음 + 블록이 거는 로그 받는 쪽이 센 "Vulkan error:" 줄이 0(검증 층이 켜진 Vulkan Debug 에서만 뜻이 있음 —
//           층이 없으면 늘 0 이라 그림 검사만 남음). 받는 쪽은 앞 받는 쪽으로 이어 넘깁니다.
// STORAGE_BUFFER 가 없는 백엔드(GLES 3.0·WebGL2)는 그리지 않고 통과합니다(skip).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "subpass_full_vert_yrsh.h"
#include "setdisturb_a_comp_yrsh.h"
#include "setdisturb_b_comp_yrsh.h"
#include "setdisturb_a_frag_yrsh.h"
#include "setdisturb_b_frag_yrsh.h"

#include <atomic>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t RED = 0xFF0000FFu, GREEN = 0xFF00FF00u, BLUE = 0xFFFF0000u;   // unpackUnorm4x8: 낮은 바이트가 r

        std::atomic<uint32_t> g_vulkanErrors{ 0 };
        LogSink g_previousSink = nullptr;
        void* g_previousUser = nullptr;

        void countVulkanErrors(LogLevel level, const char* line, size_t length, void* user) {
            (void)user;
            if (std::strstr(line, "Vulkan error:")) { g_vulkanErrors.fetch_add(1, std::memory_order_relaxed); }
            if (g_previousSink) { g_previousSink(level, line, length, g_previousUser); }
        }

        class SetDisturbBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            ~SetDisturbBlock() override {
                if (node) { node->setRecorder(nullptr); }
                if (sinkSet) { setLogSink(g_previousSink, g_previousUser); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    YR_LOG("[setdisturb] no STORAGE_BUFFER: nothing drawn\n");
                    skipped = true;
                    GpuTest::skipped("STORAGE_BUFFER");
                    return true;
                }
                g_vulkanErrors.store(0, std::memory_order_relaxed);
                g_previousSink = setLogSink(countVulkanErrors, nullptr, &g_previousUser);
                sinkSet = true;

                StorageBufferCreationOptions bo;
                bo.size = 4 * 4;   // uint 칸 넷
                bo.writable = true;
                bo.fixed = true;
                bufferA = Graphics::createStorageBuffer(bo);
                bufferB = Graphics::createStorageBuffer(bo);
                if (!bufferA || !bufferB) { YR_LOG("[setdisturb] buffers (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                ShaderModuleCreationOptions ca{ setdisturb_a_comp_yrsh, setdisturb_a_comp_yrsh_size };
                ShaderModuleCreationOptions cb{ setdisturb_b_comp_yrsh, setdisturb_b_comp_yrsh_size };
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions fa{ setdisturb_a_frag_yrsh, setdisturb_a_frag_yrsh_size };
                ShaderModuleCreationOptions fb{ setdisturb_b_frag_yrsh, setdisturb_b_frag_yrsh_size };
                compA = Graphics::createShaderModule(ca);
                compB = Graphics::createShaderModule(cb);
                vert = Graphics::createShaderModule(vo);
                fragA = Graphics::createShaderModule(fa);
                fragB = Graphics::createShaderModule(fb);
                if (!compA || !compB || !vert || !fragA || !fragB) { YR_LOG("[setdisturb] shaders (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                ComputePipelineCreationOptions cp;
                cp.computeShader = &compA;
                compPipeA = Graphics::createComputePipeline(cp);
                cp.computeShader = &compB;
                compPipeB = Graphics::createComputePipeline(cp);
                PipelineCreationOptions po;
                po.vertexShader = &vert;
                po.cullMode = Culling::NONE;
                po.targets = target.getPass().targetLayout();
                po.fragmentShader = &fragA;
                drawPipeA = Graphics::createPipeline(po);
                po.fragmentShader = &fragB;
                drawPipeB = Graphics::createPipeline(po);
                if (!compPipeA || !compPipeB || !drawPipeA || !drawPipeB) { YR_LOG("[setdisturb] pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                const StorageBuffer* a[1] = { &bufferA };
                const StorageBuffer* b[1] = { &bufferB };
                ShaderResourceSetCreationOptions s;
                s.storageBuffers = a;
                s.storageBufferCount = 1;
                s.shader = &compA; s.set = 0;
                compSetA = Graphics::createShaderResourceSet(s);
                s.shader = &fragA; s.set = 0;
                drawSetA = Graphics::createShaderResourceSet(s);
                s.storageBuffers = b;
                s.shader = &compB; s.set = 1;
                compSetB = Graphics::createShaderResourceSet(s);
                s.shader = &fragB; s.set = 1;
                drawSetB = Graphics::createShaderResourceSet(s);
                if (!compSetA || !compSetB || !drawSetA || !drawSetB) { YR_LOG("[setdisturb] sets (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                computeNode.setRecorder(this);
                target.setPredecessor(0, &computeNode);
                target.setRecorder(this);
                return true;
            }

            void record(ComputePass& pass) override {
                const int32_t first[4] = { 0, int32_t(RED), 0, 0 };
                const int32_t middle[4] = { 0, int32_t(GREEN), 0, 0 };
                const int32_t last[4] = { 2, int32_t(BLUE), 0, 0 };
                pass.bindPipeline(compPipeA);
                pass.bindSet(0, compSetA);
                pass.push(first, sizeof(first));
                pass.dispatch(1);
                pass.bindPipeline(compPipeB);   // 세트 0 비움 — 세트 1 을 묶으면 A 의 세트 0 이 흐트러짐
                pass.bindSet(1, compSetB);
                pass.push(middle, sizeof(middle));
                pass.dispatch(1);
                pass.bindPipeline(compPipeA);   // 세트 0 은 정해 둔 그대로(엔진이 다시 묶어야 함)
                pass.push(last, sizeof(last));
                pass.dispatch(1);
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                const uint32_t third = W / 3;
                const int32_t slot0[4] = { 0, 0, 0, 0 };
                const int32_t slot2[4] = { 2, 0, 0, 0 };
                pass.bindPipeline(drawPipeA);
                pass.bindSet(0, drawSetA);
                pass.push(slot0, sizeof(slot0));
                pass.setScissor(0, 0, third, H);
                pass.draw(nullptr, 0, 3);
                pass.bindPipeline(drawPipeB);
                pass.bindSet(1, drawSetB);
                pass.push(slot0, sizeof(slot0));
                pass.setScissor(int32_t(third), 0, third, H);
                pass.draw(nullptr, 0, 3);
                pass.bindPipeline(drawPipeA);
                pass.push(slot2, sizeof(slot2));
                pass.setScissor(int32_t(third * 2), 0, W - third * 2, H);
                pass.draw(nullptr, 0, 3);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[setdisturb] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* bytes = static_cast<const uint8_t*>(r.data);
                const uint32_t third = W / 3;
                uint32_t bad = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const uint32_t want = x < third ? RED : x < third * 2 ? GREEN : BLUE;
                        uint32_t got; std::memcpy(&got, bytes + (size_t(y) * W + x) * 4, 4);
                        if (got != want && bad++ < 4) { YR_LOG("[setdisturb] frame %u pixel (%u, %u): got %08x want %08x\n", frame, x, y, got, want); }
                    }
                }
                const uint32_t errors = g_vulkanErrors.load(std::memory_order_relaxed);
                YR_LOG("[setdisturb] frame %u: pixels wrong %u, Vulkan validation errors so far %u\n", frame, bad, errors);
                return bad == 0 && errors == 0;
            }

            bool passed() const override {
                if (skipped) { return true; }
                const uint32_t errors = g_vulkanErrors.load(std::memory_order_relaxed);
                if (errors) { YR_LOG("[setdisturb] Vulkan validation errors at end: %u\n", errors); }
                return errors == 0;
            }

        private:
            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool skipped = false, sinkSet = false;
            StorageBuffer bufferA, bufferB;
            ShaderModule compA, compB, vert, fragA, fragB;
            ComputePipeline compPipeA, compPipeB;
            Pipeline drawPipeA, drawPipeB;
            ShaderResourceSet compSetA, compSetB, drawSetA, drawSetB;
            ComputeGraph computeNode;
        };
    }

    GpuTestBlock* createSetDisturbBlock() { return new SetDisturbBlock; }
}
