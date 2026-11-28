// indirectcull 블록(spec-34 IBb): 컴퓨트 컬링이 쓴 간접 인자로 다중·개수 간접 그리기를 하고, 인스턴스 속성의 기록 번호(firstInstance 가 고른
// 칸)로 물체 저장 버퍼를 읽습니다. 크기 640x360 고정.
//   컴퓨트 노드  indirectcull.comp — 디스패치 ① 지우기(두 인자 배열·개수 0), memoryBarrier, 디스패치 ② 컬링(물체 64 중 (i × 7) mod 5 ≠ 0 인
//               51 개를 atomicAdd 차례로 칸에 — DrawIndirectArgs{6, 1, 0, firstInstance = i}). 배열 A 간격 16 B, 배열 B 간격 32 B
//   찍는 패스    왼쪽 판: drawIndirectCount(nullptr, A, 0, 개수, 0, 64, 16, 기록 메시)
//               오른쪽 판: drawIndirect(nullptr, B, 0, 64, 32, 기록 메시) — 안 쓴 칸 13 개는 instanceCount 0(쓰는 쪽 규약)
//               기록 메시 = 인스턴스 속성 uint 0~63, indirectcull.vert 가 그 번호로 물체(사각형·색)를 읽음
//   검사: 모든 픽셀이 CPU 가 만든 기대 그림과 바이트로 같음(판마다 8 × 8 칸 40 픽셀, 사각형은 칸 안 4~36 픽셀, 보이는 물체만 색).
// 판 indirectcull_fallback(YR_INDIRECT_FALLBACK=1)은 다중·개수 폴백(하나씩·최대 수)으로 같은 그림이어야 합니다.
// INDIRECT_FIRST_INSTANCE 가 없는 장치(기록 번호 길이 안 됨)와 저장 버퍼가 없는 백엔드(GLES 3.0·WebGL2)는 그리지 않은 채 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "indirectcull_comp_yrsh.h"
#include "indirectcull_vert_yrsh.h"
#include "drawindirect_frag_yrsh.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360, HALF = 320, OBJECTS = 64, GRID = 8, CELL = 40, INSET = 4;

        bool visible(uint32_t i) { return (i * 7u) % 5u != 0u; }

        class IndirectCullBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            ~IndirectCullBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[indirectcull] size must be 640x360\n"); return false; }
                YR_LOG("[indirectcull] MULTI_DRAW_INDIRECT %d DRAW_INDIRECT_COUNT %d INDIRECT_FIRST_INSTANCE %d maxDrawIndirectCount %u\n",
                       int(Graphics::supports(GfxFeature::MULTI_DRAW_INDIRECT)), int(Graphics::supports(GfxFeature::DRAW_INDIRECT_COUNT)),
                       int(Graphics::supports(GfxFeature::INDIRECT_FIRST_INSTANCE)), Graphics::limits().maxDrawIndirectCount);
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER) || !Graphics::supports(GfxFeature::INDIRECT_FIRST_INSTANCE)) {
                    skipped = true;
                    GpuTest::skipped(Graphics::supports(GfxFeature::STORAGE_BUFFER) ? "INDIRECT_FIRST_INSTANCE" : "STORAGE_BUFFER");
                    target.setRecorder(this);
                    return true;
                }
                StorageBufferCreationOptions o;
                o.writable = true;
                o.indirect = true;
                o.size = OBJECTS * 16;
                argsA = Graphics::createStorageBuffer(o);
                o.size = OBJECTS * 32;
                argsB = Graphics::createStorageBuffer(o);
                o.size = 16;
                count = Graphics::createStorageBuffer(o);
                // 물체: 칸 (i % 8, i / 8) 안 사각형(NDC, 왼쪽 판 기준 — y 는 패스의 클립 규약대로 위 행이 픽셀 0), 색 (4i, 255 − 4i, 128)/255
                const ClipConvention conv = target.getPass().clipConvention();
                const float ySign = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED ? -1.0f : 1.0f;
                float obj[OBJECTS * 8];
                for (uint32_t i = 0; i < OBJECTS; ++i) {
                    const uint32_t cx = i % GRID, cy = i / GRID;
                    const float x0 = float(cx * CELL + INSET), x1 = float(cx * CELL + CELL - INSET);
                    const float y0 = float(cy * CELL + INSET), y1 = float(cy * CELL + CELL - INSET);
                    obj[i * 8 + 0] = -1.0f + x0 / float(HALF);
                    obj[i * 8 + 1] = ySign * (1.0f - y1 * 2.0f / float(H));
                    obj[i * 8 + 2] = -1.0f + x1 / float(HALF);
                    obj[i * 8 + 3] = ySign * (1.0f - y0 * 2.0f / float(H));
                    obj[i * 8 + 4] = float(i * 4) / 255.0f;
                    obj[i * 8 + 5] = float(255 - i * 4) / 255.0f;
                    obj[i * 8 + 6] = 128.0f / 255.0f;
                    obj[i * 8 + 7] = 1.0f;
                }
                StorageBufferCreationOptions ob;
                ob.size = sizeof(obj);
                ob.initialData = obj;
                objects = Graphics::createStorageBuffer(ob);
                uint32_t records[OBJECTS];
                for (uint32_t i = 0; i < OBJECTS; ++i) { records[i] = i; }
                MeshCreationOptions mo;
                mo.vertices = records;
                mo.vertexCount = OBJECTS;
                mo.vertexStride = 4;
                recordMesh = Graphics::createMesh(mo);
                if (!argsA || !argsB || !count || !objects || !recordMesh) {
                    YR_LOG("[indirectcull] buffers (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }

                ShaderModuleCreationOptions cc{ indirectcull_comp_yrsh, indirectcull_comp_yrsh_size };
                cullShader = Graphics::createShaderModule(cc);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &cullShader;
                cullPipe = cullShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                const StorageBuffer* cb[3] = { &argsA, &argsB, &count };
                for (uint32_t k = 0; k < 3; ++k) {   // 세트마다 저장 버퍼 하나(세트 0 A, 1 B, 2 개수)
                    ShaderResourceSetCreationOptions cs;
                    cs.shader = &cullShader;
                    cs.set = k;
                    cs.storageBuffers = &cb[k];
                    cs.storageBufferCount = 1;
                    cullSets[k] = cullPipe ? Graphics::createShaderResourceSet(cs) : ShaderResourceSet();
                }
                if (!cullSets[0] || !cullSets[1] || !cullSets[2]) { YR_LOG("[indirectcull] compute (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                ShaderModuleCreationOptions vc{ indirectcull_vert_yrsh, indirectcull_vert_yrsh_size };
                vert = Graphics::createShaderModule(vc);
                ShaderModuleCreationOptions fc{ drawindirect_frag_yrsh, drawindirect_frag_yrsh_size };
                frag = Graphics::createShaderModule(fc);
                const VertexAttribute rec[1] = { { 0, 0, 1, VertexType::U32, false } };
                PipelineCreationOptions p;
                p.vertexShader = &vert;
                p.fragmentShader = &frag;
                p.instanceAttributes = rec;
                p.instanceAttributeCount = 1;
                p.instanceStride = 4;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                pipe = vert && frag ? Graphics::createPipeline(p) : Pipeline();
                const StorageBuffer* vb[1] = { &objects };
                ShaderResourceSetCreationOptions vs;
                vs.shader = &vert;
                vs.set = 0;
                vs.storageBuffers = vb;
                vs.storageBufferCount = 1;
                drawSet = pipe ? Graphics::createShaderResourceSet(vs) : ShaderResourceSet();
                if (!drawSet) { YR_LOG("[indirectcull] draw (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                computeNode.setRecorder(this);
                target.setPredecessor(0, &computeNode);
                target.setRecorder(this);
                return true;
            }

            void record(ComputePass& pass) override {
                pass.bindPipeline(cullPipe);
                for (uint32_t k = 0; k < 3; ++k) { pass.bindSet(k, cullSets[k]); }
                const uint32_t clear[4] = { 0, OBJECTS, 0, 0 };
                pass.push(clear, sizeof(clear));
                pass.dispatch(1);
                pass.memoryBarrier();   // 지운 칸·개수를 컬링이 봄(엔진은 짐작해 치지 않음)
                const uint32_t cull[4] = { 1, OBJECTS, 0, 0 };
                pass.push(cull, sizeof(cull));
                pass.dispatch(1);
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                pass.bindPipeline(pipe);
                pass.bindSet(0, drawSet);
                const float left[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                pass.push(left, sizeof(left));
                pass.drawIndirectCount(nullptr, argsA, 0, count, 0, OBJECTS, 16, &recordMesh);
                const float right[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
                pass.push(right, sizeof(right));
                pass.drawIndirect(nullptr, argsB, 0, OBJECTS, 32, &recordMesh);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[indirectcull] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                const uint8_t* bg = px + (size_t(H - 1) * W + (W - 1)) * 4;   // 지운 색(그리지 않는 구석)
                if (bg[0] | bg[1] | bg[2]) { YR_LOG("[indirectcull] background is not black\n"); return false; }
                uint32_t bad = 0, painted = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        uint8_t want[4] = { bg[0], bg[1], bg[2], bg[3] };
                        const uint32_t lx = x % HALF, cx = lx / CELL, cy = y / CELL;
                        if (cx < GRID && cy < GRID && lx % CELL >= INSET && lx % CELL < CELL - INSET && y % CELL >= INSET && y % CELL < CELL - INSET) {
                            const uint32_t i = cy * GRID + cx;
                            if (visible(i)) {
                                want[0] = uint8_t(i * 4);
                                want[1] = uint8_t(255 - i * 4);
                                want[2] = 128;
                                want[3] = 255;
                                ++painted;
                            }
                        }
                        const uint8_t* got = px + (size_t(y) * W + x) * 4;
                        if (std::memcmp(got, want, 4) != 0 && bad++ < 4) {
                            YR_LOG("[indirectcull] (%u, %u) got (%u %u %u %u) want (%u %u %u %u)\n", x, y, got[0], got[1], got[2], got[3], want[0], want[1], want[2],
                                   want[3]);
                        }
                    }
                }
                YR_LOG("[indirectcull] frame %u: wrong pixels %u (painted %u)\n", frame, bad, painted);
                return bad == 0;
            }

        private:
            PassGraph* node = nullptr;
            bool skipped = false;
            StorageBuffer argsA, argsB, count, objects;
            Mesh recordMesh;
            ShaderModule cullShader, vert, frag;
            ComputePipeline cullPipe;
            Pipeline pipe;
            ShaderResourceSet cullSets[3], drawSet;
            ComputeGraph computeNode;
        };
    }

    GpuTestBlock* createIndirectCullBlock() { return new IndirectCullBlock; }
}
