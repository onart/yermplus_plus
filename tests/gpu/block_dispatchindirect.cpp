// dispatchindirect 블록(spec-34 IBa): GPU 가 쓴 간접 인자로 디스패치하고(ComputePass::dispatchIndirect) 그립니다(RenderPass::drawIndirect).
// 노드 사이 넘김(쓰는 노드 끝 → 간접 읽기)을 봅니다. 크기 640x360 고정.
//   노드 ① 인자  dispatchindirect_args.comp 가 간접 인자 버퍼(writable·indirect, uint 12)에 0xDEADBEEF 넷, 디스패치 인자 (4, 3, 1)(바이트 16),
//                그리기 인자 {6, 4, 0, 0}(바이트 32)을 씀
//   노드 ② 표시  dispatchIndirect(args, 16) — dispatchindirect_mark.comp(8 × 8 묶음)가 칸 64 × 64 판에 묶음 번호 + 1 을 씀(돈 묶음 4 × 3 = 칸 32 × 24)
//   찍는 패스    판 보이기(화면 전체 삼각형, 판은 세트로 읽음) + drawIndirect(nullptr, args, 32) — 흰 막대 넷(인스턴스 0~3)
//   검사: 모든 픽셀이 CPU 가 만든 기대 그림과 바이트로 같음(판 왼쪽 위 128 × 96 픽셀만 색, 막대 x 400 + 48 i 부터 24 픽셀, 다섯째 자리는 검정).
// 판 dispatchindirect_samenode(YR_DISPATCHINDIRECT_SAMENODE=1, spec-34 IBe): 노드 ① 이 인자를 쓴 뒤 memoryBarrier 를 치고 같은 노드에서
// dispatchIndirect(노드 ② 는 비어 있음) — 같은 노드에서 쓴 인자를 읽는 계약(넓힘)을 보고 그림은 원래 판과 같아야 합니다.
// 저장 버퍼가 없는 백엔드(GLES 3.0·WebGL2)는 간접 용도 저장 버퍼 만들기가 UNSUPPORTED 인지 적고 그리지 않은 채 통과합니다(축 4).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "subpass_full_vert_yrsh.h"
#include "dispatchindirect_args_comp_yrsh.h"
#include "dispatchindirect_mark_comp_yrsh.h"
#include "dispatchindirect_show_frag_yrsh.h"
#include "dispatchindirect_bar_vert_yrsh.h"
#include "drawindirect_frag_yrsh.h"

#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360, GRID = 64, GROUPS_X = 4, GROUPS_Y = 3, BARS = 4;

        class DispatchIndirectBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~DispatchIndirectBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[dispatchindirect] size must be 640x360\n"); return false; }
                StorageBufferCreationOptions ao;
                ao.size = 48;
                ao.writable = true;
                ao.indirect = true;
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    const StorageBuffer b = Graphics::createStorageBuffer(ao);
                    YR_LOG("[dispatchindirect] no STORAGE_BUFFER: indirect storage buffer %s (result %u reason %u)\n", b ? "made" : "refused",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("STORAGE_BUFFER");
                    target.setRecorder(this);
                    return !b && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                args = Graphics::createStorageBuffer(ao);
                StorageBufferCreationOptions mo;
                mo.size = GRID * GRID * 4;
                mo.writable = true;
                marks = Graphics::createStorageBuffer(mo);
                if (!args || !marks) { YR_LOG("[dispatchindirect] storage buffers (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                ShaderModuleCreationOptions ac{ dispatchindirect_args_comp_yrsh, dispatchindirect_args_comp_yrsh_size };
                argsShader = Graphics::createShaderModule(ac);
                ShaderModuleCreationOptions mc{ dispatchindirect_mark_comp_yrsh, dispatchindirect_mark_comp_yrsh_size };
                markShader = Graphics::createShaderModule(mc);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &argsShader;
                argsPipe = argsShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                cp.computeShader = &markShader;
                markPipe = markShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                if (!argsPipe || !markPipe) { YR_LOG("[dispatchindirect] compute pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const StorageBuffer* ab[1] = { &args };
                const StorageBuffer* mb[1] = { &marks };
                ShaderResourceSetCreationOptions s;
                s.shader = &argsShader;
                s.set = 0;
                s.storageBuffers = ab;
                s.storageBufferCount = 1;
                argsSet = Graphics::createShaderResourceSet(s);
                s.shader = &markShader;
                s.storageBuffers = mb;
                markSet = Graphics::createShaderResourceSet(s);
                if (!argsSet || !markSet) { YR_LOG("[dispatchindirect] compute sets (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                ShaderModuleCreationOptions fv{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                fullVert = Graphics::createShaderModule(fv);
                ShaderModuleCreationOptions sf{ dispatchindirect_show_frag_yrsh, dispatchindirect_show_frag_yrsh_size };
                showFrag = Graphics::createShaderModule(sf);
                ShaderModuleCreationOptions bv{ dispatchindirect_bar_vert_yrsh, dispatchindirect_bar_vert_yrsh_size };
                barVert = Graphics::createShaderModule(bv);
                ShaderModuleCreationOptions bf{ drawindirect_frag_yrsh, drawindirect_frag_yrsh_size };
                barFrag = Graphics::createShaderModule(bf);
                PipelineCreationOptions p;
                p.vertexShader = &fullVert;
                p.fragmentShader = &showFrag;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                showPipe = fullVert && showFrag ? Graphics::createPipeline(p) : Pipeline();
                p.vertexShader = &barVert;
                p.fragmentShader = &barFrag;
                barPipe = barVert && barFrag ? Graphics::createPipeline(p) : Pipeline();
                ShaderResourceSetCreationOptions ss;
                ss.shader = &showFrag;
                ss.set = 0;
                ss.storageBuffers = mb;
                ss.storageBufferCount = 1;
                showSet = showPipe ? Graphics::createShaderResourceSet(ss) : ShaderResourceSet();
                if (!showPipe || !barPipe || !showSet) { YR_LOG("[dispatchindirect] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                sameNode = std::getenv("YR_DISPATCHINDIRECT_SAMENODE") != nullptr;
                if (sameNode) { YR_LOG("[dispatchindirect] same node: args, memoryBarrier, dispatchIndirect in node 1\n"); }
                argsRecorder.block = this;
                markRecorder.block = this;
                argsNode.setRecorder(&argsRecorder);
                markNode.setRecorder(&markRecorder);
                markNode.setPredecessor(0, &argsNode);
                target.setPredecessor(0, &markNode);
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                pass.bindPipeline(showPipe);
                pass.bindSet(0, showSet);
                pass.draw(nullptr, 0, 3);
                pass.bindPipeline(barPipe);
                pass.drawIndirect(nullptr, args, 32);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[dispatchindirect] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t bad = 0, marked = 0, barPixels = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        uint8_t want[4] = { 0, 0, 0, 255 };
                        const uint32_t cx = x / 4, cy = y / 4;
                        if (cx < GROUPS_X * 8 && cy < GROUPS_Y * 8) {
                            const uint32_t m = 1 + (cy / 8) * 8 + cx / 8;
                            want[0] = uint8_t(m * 12);
                            want[2] = 255;
                        }
                        for (uint32_t i = 0; i < BARS; ++i) {
                            if (x >= 400 + 48 * i && x < 424 + 48 * i) { want[0] = want[1] = want[2] = 255; }
                        }
                        const uint8_t* got = px + (size_t(y) * W + x) * 4;
                        if (want[2] == 255 && want[1] == 0) { ++marked; }
                        if (want[1] == 255) { ++barPixels; }
                        if (std::memcmp(got, want, 4) != 0 && bad++ < 4) {
                            YR_LOG("[dispatchindirect] (%u, %u) got (%u %u %u %u) want (%u %u %u %u)\n", x, y, got[0], got[1], got[2], got[3], want[0], want[1],
                                   want[2], want[3]);
                        }
                    }
                }
                YR_LOG("[dispatchindirect] frame %u: wrong pixels %u (expected marked %u, bar %u)\n", frame, bad, marked, barPixels);
                return bad == 0;
            }

        private:
            struct ArgsRecorder final : ComputeRecorder {
                DispatchIndirectBlock* block = nullptr;
                void record(ComputePass& pass) override {
                    const uint32_t push[8] = { GROUPS_X, GROUPS_Y, 1, 0, 6, BARS, 0, 0 };
                    pass.bindPipeline(block->argsPipe);
                    pass.bindSet(0, block->argsSet);
                    pass.push(push, sizeof(push));
                    pass.dispatch(1);
                    if (block->sameNode) {   // 같은 노드에서 쓴 인자 → memoryBarrier → 간접 디스패치(spec-34 IBe)
                        pass.memoryBarrier();
                        pass.bindPipeline(block->markPipe);
                        pass.bindSet(0, block->markSet);
                        pass.dispatchIndirect(block->args, 16);
                    }
                }
            };
            struct MarkRecorder final : ComputeRecorder {
                DispatchIndirectBlock* block = nullptr;
                void record(ComputePass& pass) override {
                    if (block->sameNode) { return; }   // 노드 ① 이 함
                    pass.bindPipeline(block->markPipe);
                    pass.bindSet(0, block->markSet);
                    pass.dispatchIndirect(block->args, 16);
                }
            };

            PassGraph* node = nullptr;
            bool skipped = false;
            bool sameNode = false;   // YR_DISPATCHINDIRECT_SAMENODE=1
            StorageBuffer args, marks;
            ShaderModule argsShader, markShader, fullVert, showFrag, barVert, barFrag;
            ComputePipeline argsPipe, markPipe;
            Pipeline showPipe, barPipe;
            ShaderResourceSet argsSet, markSet, showSet;
            ArgsRecorder argsRecorder;
            MarkRecorder markRecorder;
            ComputeGraph argsNode, markNode;
        };
    }

    GpuTestBlock* createDispatchIndirectBlock() { return new DispatchIndirectBlock; }
}
