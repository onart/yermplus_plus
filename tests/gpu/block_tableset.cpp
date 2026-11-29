// tableset 블록(spec-34 IBd): 세트 판 대 표 판 — 같은 격자를 두 길로 그려 같은 그림인지 봅니다. 크기 640x360 고정.
//   텍스처   단색 2×2 여덟 장(칸 0~7)
//   왼쪽 반  표 길: 자원 표(칸 8)에 여덟 장을 add, texturetable.frag 가 RenderPass::bindTable(1) 의 칸을 인스턴스 속성 번호로 읽음(그리기 하나).
//           TEXTURE_TABLE 이 없는 백엔드는 이 반도 세트 길(축 7 (가) — 윗단이 세트 판 셰이더로 그리는 꼴)
//   오른쪽 반  머티리얼 세트 길: 칸마다 세트(텍스처 하나 + 샘플러) 하나·그리기 하나(firstInstance = 칸, 속성으로 위치), tableset.frag
//   검사: 모든 픽셀이 CPU 가 만든 기대 그림과 바이트로 같음 → 백엔드마다(표 판·세트 판) 같은 그림(suite 는 vulkan 대비 tol 0).
// 거절(엔진, spec-34 IBd ③): 표 백엔드는 slotCount 0(INVALID_ARGUMENT)·한도 초과(UNSUPPORTED·RESOURCE_LIMIT)·맞지 않는 텍스처 add(배열·3D·큐브·정수
// → NO_SLOT)·빈 칸 replace·두 번 remove(무시)·가득 찬 표 add(NO_SLOT)를 작은 표 하나로 차례로 봅니다(알림이 남는 것이 정상).
// 표가 없는 백엔드는 만들기가 UNSUPPORTED·NOT_IMPLEMENTED 이고 한도가 0, 표 셰이더 모듈 만들기가 실패하는지 봅니다(④ 이유 정리).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "tableset_vert_yrsh.h"
#include "tableset_frag_yrsh.h"
#include "texturetable_frag_yrsh.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360, SLOTS = 8;
        constexpr uint8_t BG[4] = { 64, 64, 64, 255 };
        constexpr uint8_t COLOR[SLOTS][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 },
                                              { 0, 255, 255, 255 }, { 255, 0, 255, 255 }, { 255, 255, 255, 255 }, { 128, 32, 200, 255 } };

        class TableSetBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~TableSetBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po = GpuTestBlock::passOptions();
                for (int i = 0; i < 4; ++i) { po.color[0].clear[i] = float(BG[i]) / 255.0f; }
                return po;
            }

            /// 표 백엔드의 거절(③). 하나라도 어긋나면 false.
            bool rejections() {
                bool ok = true;
                auto expect = [&](bool cond, const char* what) {
                    if (!cond) {
                        YR_LOG("[tableset] rejection: %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        ok = false;
                    }
                };
                TextureTableCreationOptions zero;
                zero.slotCount = 0;
                expect(!Graphics::createTextureTable(zero) && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT, "slotCount 0");
                TextureTableCreationOptions over;
                over.slotCount = Graphics::limits().maxTextureTableSlots + 1;
                expect(!Graphics::createTextureTable(over) && Graphics::lastResult() == GfxResult::UNSUPPORTED
                       && Graphics::lastReason() == GfxReason::RESOURCE_LIMIT, "slotCount over the limit");

                TextureTableCreationOptions two;
                two.slotCount = 2;
                TextureTable probe = Graphics::createTextureTable(two);
                expect(bool(probe) && probe.slotCount() == 2, "probe table");
                if (!probe) { return false; }
                // 맞지 않는 텍스처: 2D 배열·3D·큐브·정수 포맷
                const uint8_t texels[4 * 4 * 6] = {};
                TextureCreationOptions a;
                a.type = TextureType::TEXTURE_2D_ARRAY;
                a.width = 2; a.height = 2; a.arrayLayers = 2; a.data = texels;
                TextureCreationOptions v;
                v.type = TextureType::TEXTURE_3D;
                v.width = 1; v.height = 1; v.depth = 2; v.data = texels;
                TextureCreationOptions c;
                c.type = TextureType::CUBE;
                c.width = 1; c.height = 1; c.data = texels;
                TextureCreationOptions n;
                n.format = TextureFormat::R32_UINT;
                n.width = 1; n.height = 1; n.data = texels;
                const TextureCreationOptions* bad[4] = { &a, &v, &c, &n };
                const char* names[4] = { "2D array", "3D", "cube", "integer" };
                for (uint32_t k = 0; k < 4; ++k) {
                    const Texture t = Graphics::createTexture(*bad[k]);
                    if (!t) { YR_LOG("[tableset] %s texture not created (result %u) — skip that check\n", names[k], unsigned(Graphics::lastResult())); continue; }
                    if (probe.add(t) != TextureTable::NO_SLOT) {
                        YR_LOG("[tableset] rejection: add of a %s texture got a slot\n", names[k]);
                        ok = false;
                    }
                }
                // 빈 칸 replace·빈 칸 remove 는 무시(칸이 그대로 비어 add 가 0 부터)
                probe.replace(1, textures[0]);
                probe.remove(1);
                expect(probe.add(textures[0]) == 0, "first add after ignored replace/remove is slot 0");
                probe.remove(0);
                probe.remove(0);   // 두 번째는 무시
                // 한 번도 쓰지 않은 표라 비운 칸 0 은 바로 돌아옴(쓴 제출이 없음), 이어서 칸 1, 그다음은 가득 참
                expect(probe.add(textures[1]) == 0, "removed slot of an unused table comes back");
                expect(probe.add(textures[2]) == 1, "second slot");
                expect(probe.add(textures[3]) == TextureTable::NO_SLOT, "full table");
                return ok;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[tableset] size must be 640x360\n"); return false; }
                useTable = Graphics::supports(GfxFeature::TEXTURE_TABLE);
                YR_LOG("[tableset] TEXTURE_TABLE %d maxTextureTableSlots %u\n", int(useTable), Graphics::limits().maxTextureTableSlots);

                for (uint32_t c = 0; c < SLOTS; ++c) {
                    uint8_t texels[16];
                    for (uint32_t k = 0; k < 4; ++k) { std::memcpy(texels + k * 4, COLOR[c], 4); }
                    TextureCreationOptions o;
                    o.width = 2;
                    o.height = 2;
                    o.data = texels;
                    textures[c] = Graphics::createTexture(o);
                    if (!textures[c]) { YR_LOG("[tableset] texture %u (result %u)\n", c, unsigned(Graphics::lastResult())); return false; }
                }
                uint32_t slots[SLOTS];
                for (uint32_t i = 0; i < SLOTS; ++i) { slots[i] = i; }
                MeshCreationOptions mo;
                mo.vertices = slots;
                mo.vertexCount = SLOTS;
                mo.vertexStride = 4;
                slotMesh = Graphics::createMesh(mo);
                SamplerCreationOptions sa;
                sa.magFilter = Filter::NEAREST;
                sa.minFilter = Filter::NEAREST;
                sampler = Graphics::createSampler(sa);
                if (!slotMesh || !sampler) { YR_LOG("[tableset] mesh/sampler (result %u)\n", unsigned(Graphics::lastResult())); return false; }

                ShaderModuleCreationOptions vc{ tableset_vert_yrsh, tableset_vert_yrsh_size };
                vert = Graphics::createShaderModule(vc);
                ShaderModuleCreationOptions sc{ tableset_frag_yrsh, tableset_frag_yrsh_size };
                setFrag = Graphics::createShaderModule(sc);
                const VertexAttribute slotAttr[1] = { { 0, 0, 1, VertexType::U32, false } };
                PipelineCreationOptions p;
                p.vertexShader = &vert;
                p.fragmentShader = &setFrag;
                p.instanceAttributes = slotAttr;
                p.instanceAttributeCount = 1;
                p.instanceStride = 4;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                setPipe = vert && setFrag ? Graphics::createPipeline(p) : Pipeline();
                for (uint32_t c = 0; c < SLOTS; ++c) {
                    const Texture* tx[1] = { &textures[c] };
                    const Sampler* sp[1] = { &sampler };
                    ShaderResourceSetCreationOptions so;
                    so.shader = &setFrag;
                    so.set = 0;
                    so.textures = tx;
                    so.textureCount = 1;
                    so.samplers = sp;
                    so.samplerCount = 1;
                    sets[c] = setPipe ? Graphics::createShaderResourceSet(so) : ShaderResourceSet();
                    if (!sets[c]) { YR_LOG("[tableset] set %u (result %u reason %u)\n", c, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }

                ShaderModuleCreationOptions tc{ texturetable_frag_yrsh, texturetable_frag_yrsh_size };
                if (!useTable) {
                    // ④ 표가 없는 백엔드: 만들기 UNSUPPORTED·NOT_IMPLEMENTED, 한도 0, 표 셰이더 모듈 실패
                    TextureTableCreationOptions to;
                    to.slotCount = SLOTS;
                    const TextureTable none = Graphics::createTextureTable(to);
                    const bool tableRefused = !none && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::NOT_IMPLEMENTED;
                    const ShaderModule tableShader = Graphics::createShaderModule(tc);
                    const GfxResult moduleResult = Graphics::lastResult();
                    YR_LOG("[tableset] no table: create %d, table shader module %d (result %u reason %u)\n", int(tableRefused), int(bool(tableShader)),
                           unsigned(moduleResult), unsigned(Graphics::lastReason()));
                    if (!tableRefused || tableShader || Graphics::limits().maxTextureTableSlots != 0) { return false; }
                    target.setRecorder(this);
                    return true;
                }

                if (!rejections()) { return false; }
                tableFrag = Graphics::createShaderModule(tc);
                PipelineCreationOptions q = p;
                q.fragmentShader = &tableFrag;
                tablePipe = tableFrag ? Graphics::createPipeline(q) : Pipeline();
                const Sampler* sp[1] = { &sampler };
                ShaderResourceSetCreationOptions ss;
                ss.shader = &tableFrag;
                ss.set = 0;
                ss.samplers = sp;
                ss.samplerCount = 1;
                samplerSet = tablePipe ? Graphics::createShaderResourceSet(ss) : ShaderResourceSet();
                TextureTableCreationOptions to;
                to.slotCount = SLOTS;
                table = Graphics::createTextureTable(to);
                if (!samplerSet || !table) { YR_LOG("[tableset] table path (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                for (uint32_t c = 0; c < SLOTS; ++c) {
                    if (table.add(textures[c]) != c) { YR_LOG("[tableset] add %u did not get slot %u\n", c, c); return false; }
                }
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override {
                const ClipConvention conv = pass.clipConvention();
                const float ySign = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED ? -1.0f : 1.0f;
                const float left[4] = { ySign, 0.0f, 0.0f, 0.0f };   // 왼쪽 반: 표 길(그리기 하나) 또는 세트 길
                if (useTable) {
                    pass.bindPipeline(tablePipe);
                    pass.bindSet(0, samplerSet);
                    pass.bindTable(1, table);
                    pass.push(left, sizeof(left));
                    pass.draw(nullptr, 0, 6, &slotMesh, 0, SLOTS);
                }
                else {
                    pass.bindPipeline(setPipe);
                    pass.push(left, sizeof(left));
                    for (uint32_t c = 0; c < SLOTS; ++c) {
                        pass.bindSet(0, sets[c]);
                        pass.draw(nullptr, 0, 6, &slotMesh, c, 1);
                    }
                }
                const float right[4] = { ySign, 320.0f, 0.0f, 0.0f };   // 오른쪽 반: 머티리얼 세트 길(칸마다 세트·그리기 하나)
                pass.bindPipeline(setPipe);
                pass.push(right, sizeof(right));
                for (uint32_t c = 0; c < SLOTS; ++c) {
                    pass.bindSet(0, sets[c]);
                    pass.draw(nullptr, 0, 6, &slotMesh, c, 1);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[tableset] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t bad = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const uint8_t* w = BG;
                        const uint32_t hx = x % 320, cx = hx / 80, cy = y / 150, lx = hx % 80, ly = y % 150;
                        if (y < 300 && lx >= 8 && lx < 72 && ly >= 8 && ly < 142) { w = COLOR[cy * 4 + cx]; }
                        const uint8_t* got = px + (size_t(y) * W + x) * 4;
                        if (std::memcmp(got, w, 4) != 0 && bad++ < 4) {
                            YR_LOG("[tableset] frame %u (%u, %u) got (%u %u %u %u) want (%u %u %u %u)\n", frame, x, y, got[0], got[1], got[2], got[3], w[0], w[1],
                                   w[2], w[3]);
                        }
                    }
                }
                YR_LOG("[tableset] frame %u (%s left half): wrong pixels %u\n", frame, useTable ? "table" : "set", bad);
                return bad == 0;
            }

        private:
            PassGraph* node = nullptr;
            bool useTable = false;
            Texture textures[SLOTS];
            TextureTable table;
            Mesh slotMesh;
            Sampler sampler;
            ShaderModule vert, setFrag, tableFrag;
            Pipeline setPipe, tablePipe;
            ShaderResourceSet sets[SLOTS], samplerSet;
        };
    }

    GpuTestBlock* createTableSetBlock() { return new TableSetBlock; }
}
