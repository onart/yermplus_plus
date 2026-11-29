// texturetable 블록(spec-34 IBc): 자원 표(TextureTable) 칸 8 개를 그리기와 컴퓨트가 번호로 읽습니다. 크기 640x360 고정, 찍는 프레임 1·3.
//   표       단색 2×2 텍스처 A~D 를 add(칸 0~3), 칸 4~7 은 빈 칸(엔진 기본 1×1 검정 불투명)
//   프레임 2  add(F) → 칸 4 · replace(1, E) · remove(2) — 빈 칸 2 는 기본 검정. 앞 프레임이 아직 GPU 에 있으면 표가 다른 사본으로 옮김.
//            add 를 remove 앞에 둡니다: 비운 칸을 다시 내주는 때는 그 칸을 쓴 제출이 끝났는지에 달려(사양대로) 백엔드·때마다 다를 수 있어
//            그림이 갈리므로 — 지연 재사용은 unit/tableslots 가 봅니다.
//   컴퓨트 노드  texturetable_fetch.comp — ComputePass::bindTable(0) 로 칸 0~7 의 텍셀 (0, 0) 을 저장 버퍼에
//   찍는 패스    위: 4 열 × 2 행 격자(칸 160 × 150, 안쪽 8 띄움)에 칸마다 사각형, texturetable.frag 가 RenderPass::bindTable(1) 의 칸을
//               인스턴스 속성 번호(nonuniformEXT)로 읽음 / 아래 띠(y 300~360): 컴퓨트가 쓴 칸 색 상자 8 개
//   검사: 모든 픽셀이 CPU 가 만든 기대 그림과 바이트로 같음(배경은 회색 지움 — 빈 칸의 검정과 가름).
// TEXTURE_TABLE 이 없는 백엔드(D3D11·GL·GLES·WebGL·WebGPU)는 supports 가 거짓이고 표 만들기가 UNSUPPORTED 인지만 보고 그리지 않은 채 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "texturetable_vert_yrsh.h"
#include "texturetable_frag_yrsh.h"
#include "texturetable_fetch_comp_yrsh.h"
#include "texturetable_strip_vert_yrsh.h"
#include "drawindirect_frag_yrsh.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360, SLOTS = 8, COLORS = 6;
        constexpr uint8_t BG[4] = { 64, 64, 64, 255 };
        constexpr uint8_t EMPTY[4] = { 0, 0, 0, 255 };
        // A B C D E F
        constexpr uint8_t COLOR[COLORS][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 },
                                               { 0, 255, 255, 255 }, { 255, 0, 255, 255 } };

        class TextureTableBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            ~TextureTableBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po = GpuTestBlock::passOptions();
                for (int i = 0; i < 4; ++i) { po.color[0].clear[i] = float(BG[i]) / 255.0f; }
                return po;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[texturetable] size must be 640x360\n"); return false; }
                YR_LOG("[texturetable] TEXTURE_TABLE %d maxTextureTableSlots %u\n", int(Graphics::supports(GfxFeature::TEXTURE_TABLE)),
                       Graphics::limits().maxTextureTableSlots);
                if (!Graphics::supports(GfxFeature::TEXTURE_TABLE)) {
                    // 없는 백엔드: 만들기가 UNSUPPORTED 이고 한도 칸이 0 인지(축 7 (가))
                    TextureTableCreationOptions to;
                    to.slotCount = SLOTS;
                    const TextureTable none = Graphics::createTextureTable(to);
                    if (none || Graphics::lastResult() != GfxResult::UNSUPPORTED || Graphics::limits().maxTextureTableSlots != 0) {
                        YR_LOG("[texturetable] unsupported backend: table %d result %u reason %u\n", int(bool(none)), unsigned(Graphics::lastResult()),
                               unsigned(Graphics::lastReason()));
                        return false;
                    }
                    skipped = true;
                    GpuTest::skipped("TEXTURE_TABLE");
                    target.setRecorder(this);
                    return true;
                }
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER) || Graphics::limits().maxTextureTableSlots < SLOTS) {
                    YR_LOG("[texturetable] a table backend needs storage buffers and %u slots\n", SLOTS);
                    return false;
                }

                for (uint32_t c = 0; c < COLORS; ++c) {
                    uint8_t texels[16];
                    for (uint32_t k = 0; k < 4; ++k) { std::memcpy(texels + k * 4, COLOR[c], 4); }
                    TextureCreationOptions o;
                    o.width = 2;
                    o.height = 2;
                    o.data = texels;
                    textures[c] = Graphics::createTexture(o);
                    if (!textures[c]) { YR_LOG("[texturetable] texture %u (result %u)\n", c, unsigned(Graphics::lastResult())); return false; }
                }
                TextureTableCreationOptions to;
                to.slotCount = SLOTS;
                table = Graphics::createTextureTable(to);
                if (!table || table.slotCount() != SLOTS) {
                    YR_LOG("[texturetable] table (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                for (uint32_t c = 0; c < 4; ++c) {
                    const uint32_t slot = table.add(textures[c]);
                    if (slot != c) { YR_LOG("[texturetable] add %u gave slot %u (want %u)\n", c, slot, c); return false; }
                }

                uint32_t slots[SLOTS];
                for (uint32_t i = 0; i < SLOTS; ++i) { slots[i] = i; }
                MeshCreationOptions mo;
                mo.vertices = slots;
                mo.vertexCount = SLOTS;
                mo.vertexStride = 4;
                slotMesh = Graphics::createMesh(mo);
                StorageBufferCreationOptions so;
                so.writable = true;
                so.size = SLOTS * 16;
                fetched = Graphics::createStorageBuffer(so);
                if (!slotMesh || !fetched) { YR_LOG("[texturetable] buffers (result %u)\n", unsigned(Graphics::lastResult())); return false; }

                // 컴퓨트: 세트 0 = 표, 세트 1 = 저장 버퍼
                ShaderModuleCreationOptions cc{ texturetable_fetch_comp_yrsh, texturetable_fetch_comp_yrsh_size };
                fetchShader = Graphics::createShaderModule(cc);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &fetchShader;
                fetchPipe = fetchShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                const StorageBuffer* fb[1] = { &fetched };
                ShaderResourceSetCreationOptions fs;
                fs.shader = &fetchShader;
                fs.set = 1;
                fs.storageBuffers = fb;
                fs.storageBufferCount = 1;
                fetchSet = fetchPipe ? Graphics::createShaderResourceSet(fs) : ShaderResourceSet();
                // 표 자리는 세트로 만들지 않음(INVALID_ARGUMENT)
                ShaderResourceSetCreationOptions wrong;
                wrong.shader = &fetchShader;
                wrong.set = 0;
                const ShaderResourceSet notASet = fetchPipe ? Graphics::createShaderResourceSet(wrong) : ShaderResourceSet();
                if (!fetchSet || notASet || Graphics::lastResult() != GfxResult::INVALID_ARGUMENT) {
                    YR_LOG("[texturetable] compute (set %d, table-as-set %d, result %u reason %u)\n", int(bool(fetchSet)), int(bool(notASet)),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }

                // 그리기: 격자(세트 0 샘플러, 세트 1 표) + 띠(세트 0 저장 버퍼)
                ShaderModuleCreationOptions vc{ texturetable_vert_yrsh, texturetable_vert_yrsh_size };
                gridVert = Graphics::createShaderModule(vc);
                ShaderModuleCreationOptions fc{ texturetable_frag_yrsh, texturetable_frag_yrsh_size };
                gridFrag = Graphics::createShaderModule(fc);
                const VertexAttribute slotAttr[1] = { { 0, 0, 1, VertexType::U32, false } };
                PipelineCreationOptions p;
                p.vertexShader = &gridVert;
                p.fragmentShader = &gridFrag;
                p.instanceAttributes = slotAttr;
                p.instanceAttributeCount = 1;
                p.instanceStride = 4;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                gridPipe = gridVert && gridFrag ? Graphics::createPipeline(p) : Pipeline();
                SamplerCreationOptions sa;
                sa.magFilter = Filter::NEAREST;
                sa.minFilter = Filter::NEAREST;
                sampler = Graphics::createSampler(sa);
                const Sampler* sp[1] = { &sampler };
                ShaderResourceSetCreationOptions gs;
                gs.shader = &gridFrag;
                gs.set = 0;
                gs.samplers = sp;
                gs.samplerCount = 1;
                samplerSet = gridPipe && sampler ? Graphics::createShaderResourceSet(gs) : ShaderResourceSet();

                ShaderModuleCreationOptions sc{ texturetable_strip_vert_yrsh, texturetable_strip_vert_yrsh_size };
                stripVert = Graphics::createShaderModule(sc);
                ShaderModuleCreationOptions dc{ drawindirect_frag_yrsh, drawindirect_frag_yrsh_size };
                stripFrag = Graphics::createShaderModule(dc);
                PipelineCreationOptions q;
                q.vertexShader = &stripVert;
                q.fragmentShader = &stripFrag;
                q.cullMode = Culling::NONE;
                q.targets = target.getPass().targetLayout();
                stripPipe = stripVert && stripFrag ? Graphics::createPipeline(q) : Pipeline();
                ShaderResourceSetCreationOptions ss;
                ss.shader = &stripVert;
                ss.set = 0;
                ss.storageBuffers = fb;
                ss.storageBufferCount = 1;
                stripSet = stripPipe ? Graphics::createShaderResourceSet(ss) : ShaderResourceSet();
                if (!samplerSet || !stripSet) { YR_LOG("[texturetable] draw (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                const ClipConvention conv = target.getPass().clipConvention();
                ySign = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED ? -1.0f : 1.0f;
                computeNode.setRecorder(this);
                target.setPredecessor(0, &computeNode);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped || frame != 2) { return; }
                // 칸 바꿈: 앞 프레임이 아직 GPU 에 있을 수 있음(표가 다른 사본으로 옮김). add 를 remove 앞에(머리 주석)
                const uint32_t slot = table.add(textures[5]);   // 빈 칸 중 다음(칸 4)
                if (slot != 4) {
                    YR_LOG("[texturetable] add gave slot %u (want 4)\n", slot);
                    failed = true;
                }
                table.replace(1, textures[4]);
                table.remove(2);
            }

            void record(ComputePass& pass) override {
                if (skipped) { return; }
                pass.bindPipeline(fetchPipe);
                pass.bindTable(0, table);
                pass.bindSet(1, fetchSet);
                pass.dispatch(1);
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                const float flip[4] = { ySign, 0.0f, 0.0f, 0.0f };
                pass.bindPipeline(gridPipe);
                pass.bindSet(0, samplerSet);
                pass.bindTable(1, table);
                pass.push(flip, sizeof(flip));
                pass.draw(nullptr, 0, 6, &slotMesh, 0, SLOTS);
                pass.bindPipeline(stripPipe);
                pass.bindSet(0, stripSet);
                pass.push(flip, sizeof(flip));
                pass.draw(nullptr, 0, 6, nullptr, 0, SLOTS);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[texturetable] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                // 찍는 프레임의 기대 칸(프레임 2 에서 바뀜 — check 는 그 프레임의 update 뒤에 오므로 frame 으로 고름)
                int32_t want[SLOTS] = { 0, 1, 2, 3, -1, -1, -1, -1 };
                if (frame >= 2) { want[1] = 4; want[2] = -1; want[4] = 5; }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t bad = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const uint8_t* w = BG;
                        if (y < 300) {
                            const uint32_t cx = x / 160, cy = y / 150, lx = x % 160, ly = y % 150;
                            if (lx >= 8 && lx < 152 && ly >= 8 && ly < 142) {
                                const int32_t c = want[cy * 4 + cx];
                                w = c < 0 ? EMPTY : COLOR[c];
                            }
                        }
                        else {
                            const uint32_t box = x / 80, lx = x % 80;
                            if (lx >= 8 && lx < 72 && y >= 308 && y < 352) {
                                const int32_t c = want[box];
                                w = c < 0 ? EMPTY : COLOR[c];
                            }
                        }
                        const uint8_t* got = px + (size_t(y) * W + x) * 4;
                        if (std::memcmp(got, w, 4) != 0 && bad++ < 4) {
                            YR_LOG("[texturetable] frame %u (%u, %u) got (%u %u %u %u) want (%u %u %u %u)\n", frame, x, y, got[0], got[1], got[2], got[3], w[0], w[1],
                                   w[2], w[3]);
                        }
                    }
                }
                YR_LOG("[texturetable] frame %u: wrong pixels %u\n", frame, bad);
                return bad == 0 && !failed;
            }

            bool passed() const override { return !failed; }

        private:
            PassGraph* node = nullptr;
            bool skipped = false;
            bool failed = false;
            float ySign = 1.0f;
            Texture textures[COLORS];
            TextureTable table;
            Mesh slotMesh;
            StorageBuffer fetched;
            Sampler sampler;
            ShaderModule fetchShader, gridVert, gridFrag, stripVert, stripFrag;
            ComputePipeline fetchPipe;
            Pipeline gridPipe, stripPipe;
            ShaderResourceSet fetchSet, samplerSet, stripSet;
            ComputeGraph computeNode;
        };
    }

    GpuTestBlock* createTextureTableBlock() { return new TextureTableBlock; }
}
