// texturetarget 블록(spec-38 GB①): renderTarget 텍스처의 (layer, mip) 하나에 그리는 패스(텍스처 타깃)를 CPU 기대와 픽셀마다 맞춥니다.
//   타깃  색 큐브 RGBA8 32x32 밉 2 — 면 6 × 밉 2 = 패스 12 개가 texturetarget_fill.frag 로 (40 면 + 20 밉, 8x, 8y) 를 채움.
//         2D 배열 RGBA8 16x16 층 4 — 층마다 패스 하나. 층 3 은 두 패스: 지움만(250, 0, 0) → LOAD 로 왼쪽 반(x < 8)만 그림(오른쪽은 지움 값이 남음).
//         깊이 큐브 D32_FLOAT 16x16 — 면마다 깊이만 그리는 패스가 texturetarget_depth.frag 로 (40 면 + 2x + (y + 0.5) / 32) / 255 를 씀.
//         패스 23 개를 한 줄로 이어(앞 노드가 선행) 찍는 패스 앞에 둡니다. 모두 매 프레임 돎.
//   그림  찍는 패스가 texturetarget_show.frag(머리 참고)로 셋을 샘플링(가장 가까운 점·텍셀 가운데) — 면의 방향·밉·층이 맞아야 기대와 같음.
//   검사  모두 정확히: 색 큐브·배열 칸은 채운 값, 깊이 칸은 (255, 0, 0, 255)(기대 깊이 둘레 비교 두 번 — 깊이는 비교 샘플러로 읽음), 나머지 0. 거절: renderTarget + storage·3D·renderTarget 없는
//         깊이 포맷 텍스처, 패스에 renderTarget 아닌 텍스처·layer·mip 범위 밖·포맷 다름·copySource·표본 4·사슬 첨부(TEXTURE_TARGET),
//         밉 크기 다름(TARGET_SIZE).
// 크기 256x64 이상, 찍을 프레임 아무것이나.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "subpass_full_vert_yrsh.h"
#include "texturetarget_fill_frag_yrsh.h"
#include "texturetarget_depth_frag_yrsh.h"
#include "texturetarget_show_frag_yrsh.h"

#include <cstdint>

namespace yr {
    namespace {
        constexpr uint32_t CUBE = 32, SMALL = 16, LAYERS = 4, LOAD_CLEAR = 250;
        constexpr uint32_t NODES = 6 * 2 + LAYERS + 1 + 6;

        class TextureTargetBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~TextureTargetBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W < 256 || H < 64) { YR_LOG("[texturetarget] size must be at least 256x64\n"); return false; }
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ texturetarget_fill_frag_yrsh, texturetarget_fill_frag_yrsh_size };
                ShaderModuleCreationOptions dfo{ texturetarget_depth_frag_yrsh, texturetarget_depth_frag_yrsh_size };
                ShaderModuleCreationOptions so{ texturetarget_show_frag_yrsh, texturetarget_show_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                fillFrag = Graphics::createShaderModule(fo);
                depthFrag = Graphics::createShaderModule(dfo);
                showFrag = Graphics::createShaderModule(so);
                if (!vert || !fillFrag || !depthFrag || !showFrag) { YR_LOG("[texturetarget] shader modules (result %u)\n", unsigned(Graphics::lastResult())); return false; }

                // 텍스처 셋
                TextureCreationOptions to;
                to.type = TextureType::CUBE;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = CUBE;
                to.mipLevels = 2;
                to.renderTarget = true;
                colorCube = Graphics::createTexture(to);
                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.width = to.height = SMALL;
                to.mipLevels = 1;
                to.arrayLayers = LAYERS;
                layers = Graphics::createTexture(to);
                to.type = TextureType::CUBE;
                to.format = TextureFormat::D32_FLOAT;
                to.arrayLayers = 1;
                depthCube = Graphics::createTexture(to);
                if (!colorCube || !layers || !depthCube) {
                    YR_LOG("[texturetarget] textures %d %d %d (result %u reason %u)\n", int(bool(colorCube)), int(bool(layers)), int(bool(depthCube)),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }

                // 채우는 패스들. 파이프라인은 색(RGBA8) 하나와 깊이(D32) 하나 — 같은 배치라 패스마다 다시 만들지 않음
                uint32_t n = 0;
                for (uint32_t mip = 0; mip < 2; ++mip) {
                    for (uint32_t face = 0; face < 6; ++face) {
                        if (!addColorPass(colorCube, face, mip, CUBE >> mip, float(face), float(mip), LoadOp::CLEAR, false, &n)) { return false; }
                    }
                }
                for (uint32_t l = 0; l < LAYERS; ++l) {
                    if (l + 1 == LAYERS) {   // LOAD 시험: 지움만 → 왼쪽 반 그리기
                        if (!addColorPass(layers, l, 0, SMALL, 0.0f, 0.0f, LoadOp::CLEAR, true, &n)) { return false; }
                        if (!addColorPass(layers, l, 0, SMALL, float(l), 0.0f, LoadOp::LOAD, false, &n)) { return false; }
                        recorders[n - 1].discardRight = true;
                    }
                    else if (!addColorPass(layers, l, 0, SMALL, float(l), 0.0f, LoadOp::CLEAR, false, &n)) { return false; }
                }
                for (uint32_t face = 0; face < 6; ++face) {
                    RenderPassCreationOptions o;
                    o.width = o.height = SMALL;
                    o.color[0].format = TextureFormat::NONE;
                    o.depth.format = TextureFormat::D32_FLOAT;
                    o.depth.store = StoreOp::STORE;
                    o.depth.texture = depthCube;
                    o.depth.layer = face;
                    RenderPass pass = Graphics::createRenderPass(o);
                    if (!pass) { YR_LOG("[texturetarget] depth pass face %u (result %u reason %u)\n", face, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    if (!depthPipe) {
                        PipelineCreationOptions p;
                        p.vertexShader = &vert;
                        p.fragmentShader = &depthFrag;
                        p.cullMode = Culling::NONE;
                        p.depthStencil.depthTest = true;   // GL 은 깊이 시험을 끄면 깊이도 쓰지 않음
                        p.depthStencil.comparison = CompareOp::ALWAYS;
                        p.depthStencil.depthWrite = true;
                        p.targets = pass.targetLayout();
                        depthPipe = Graphics::createPipeline(p);
                        if (!depthPipe) { YR_LOG("[texturetarget] depth pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    }
                    if (pass.depthTarget().get() != depthCube.get()) { YR_LOG("[texturetarget] depthTarget() is not the texture\n"); return false; }
                    recorders[n].pipeline = &depthPipe;
                    recorders[n].id = float(face);
                    nodes[n].reset(new PassGraph(pass, &recorders[n]));
                    ++n;
                }
                if (n != NODES) { YR_LOG("[texturetarget] node count %u\n", n); return false; }
                for (uint32_t i = 1; i < NODES; ++i) { nodes[i]->setPredecessor(0, nodes[i - 1].get()); }

                // 찍는 패스
                PipelineCreationOptions po;
                po.vertexShader = &vert;
                po.fragmentShader = &showFrag;
                po.cullMode = Culling::NONE;
                po.targets = target.getPass().targetLayout();
                show = Graphics::createPipeline(po);
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                sa.addressU = sa.addressV = sa.addressW = AddressMode::CLAMP_TO_EDGE;
                pointSampler = Graphics::createSampler(sa);
                sa.compare = true;
                sa.compareOp = CompareOp::LTE;
                depthSampler = Graphics::createSampler(sa);
                const Texture* ts[2] = { &colorCube, &layers };
                const Sampler* ss[2] = { &pointSampler, &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &showFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 2;
                s.samplers = ss;
                s.samplerCount = 2;
                showSet = show && pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                const Texture* dts[1] = { &depthCube };
                const Sampler* dss[1] = { &depthSampler };
                s.set = 1;
                s.textures = dts;
                s.textureCount = 1;
                s.samplers = dss;
                s.samplerCount = 1;
                depthSet = show && depthSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet || !depthSet) { YR_LOG("[texturetarget] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                checkRefusals();
                target.setPredecessor(0, nodes[NODES - 1].get());
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override {
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.sets[1] = &depthSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[texturetarget] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t bad = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        uint8_t e[4];
                        expected(x, y, e);
                        const uint8_t* g = px + size_t(y) * r.rowBytes + size_t(x) * 4;
                        bool ok = true;
                        for (int c = 0; c < 4; ++c) { ok = ok && g[c] == e[c]; }
                        if (!ok) {
                            if (bad < 8) {
                                YR_LOG("[texturetarget] (%u, %u): %u %u %u %u want %u %u %u %u\n", x, y, g[0], g[1], g[2], g[3], e[0], e[1], e[2], e[3]);
                            }
                            ++bad;
                        }
                    }
                }
                YR_LOG("[texturetarget] frame %u: bad %u of %u, refusals %s\n", frame, bad, W * H, refusalsOk ? "ok" : "WRONG");
                return bad == 0 && refusalsOk;
            }

        private:
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                float id = 0.0f, mip = 0.0f;
                bool discardRight = false;
                bool clearOnly = false;
                void record(RenderPass& pass) override {
                    if (clearOnly) { return; }
                    const float push[4] = { id, mip, discardRight ? 1.0f : 0.0f, 0.0f };
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.push = push;
                    d.pushSize = sizeof(push);
                    d.count = 3;
                    pass.record(d);
                }
            };

            bool addColorPass(const Texture& tex, uint32_t layer, uint32_t mip, uint32_t size, float id, float mipValue, LoadOp load, bool clearOnly,
                              uint32_t* n) {
                RenderPassCreationOptions o;
                o.width = o.height = size;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].load = load;
                o.color[0].clear[0] = float(LOAD_CLEAR) / 255.0f;
                o.color[0].clear[3] = 1.0f;
                o.color[0].texture = tex;
                o.color[0].layer = layer;
                o.color[0].mip = mip;
                RenderPass pass = Graphics::createRenderPass(o);
                if (!pass) {
                    YR_LOG("[texturetarget] color pass layer %u mip %u (result %u reason %u)\n", layer, mip, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (pass.colorTarget(0).get() != tex.get()) { YR_LOG("[texturetarget] colorTarget(0) is not the texture\n"); return false; }
                if (!fillPipe) {
                    PipelineCreationOptions p;
                    p.vertexShader = &vert;
                    p.fragmentShader = &fillFrag;
                    p.cullMode = Culling::NONE;
                    p.targets = pass.targetLayout();
                    fillPipe = Graphics::createPipeline(p);
                    if (!fillPipe) { YR_LOG("[texturetarget] fill pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                recorders[*n].pipeline = &fillPipe;
                recorders[*n].id = id;
                recorders[*n].mip = mipValue;
                recorders[*n].clearOnly = clearOnly;
                nodes[*n].reset(new PassGraph(pass, &recorders[*n]));
                ++*n;
                return true;
            }

            /// 찍는 그림 (x, y) 의 기대 RGBA(texturetarget_show.frag 머리).
            void expected(uint32_t x, uint32_t y, uint8_t e[4]) const {
                e[0] = e[1] = e[2] = e[3] = 0;
                auto fill = [&](uint32_t id, uint32_t mip, uint32_t u, uint32_t v) {
                    e[0] = uint8_t(40 * id + 20 * mip);
                    e[1] = uint8_t(8 * u);
                    e[2] = uint8_t(8 * v);
                    e[3] = 255;
                };
                if (y < 32 && x < 192) {
                    fill(x / 32, 0, x % 32, y);
                    return;
                }
                if (y >= 32 && y < 48 && x < 96) {
                    fill(x / 16, 1, x % 16, y - 32);
                    return;
                }
                if (y >= 32 && y < 48 && x < 160) {
                    const uint32_t l = (x - 96) / 16, u = (x - 96) % 16, v = y - 32;
                    if (l + 1 == LAYERS && u >= 8) {   // LOAD 시험의 오른쪽: 앞 패스의 지움 값
                        e[0] = uint8_t(LOAD_CLEAR);
                        e[3] = 255;
                    }
                    else { fill(l, 0, u, v); }
                    return;
                }
                if (y >= 32 && y < 48 && x < 256) {   // 깊이: 기대 - ε 비교는 참, 기대 + ε 비교는 거짓
                    e[0] = 255;
                    e[3] = 255;
                }
            }

            void checkRefusals() {
                auto refused = [](GfxResult result, GfxReason reason) { return Graphics::lastResult() == result && Graphics::lastReason() == reason; };
                bool ok = true;
                // 텍스처 만들기
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = SMALL;
                to.renderTarget = true;
                to.storage = true;
                const bool storageOk = !Graphics::createTexture(to) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                to.storage = false;
                to.type = TextureType::TEXTURE_3D;
                to.depth = 4;
                const bool volumeOk = !Graphics::createTexture(to) && refused(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_TARGET);
                to.type = TextureType::TEXTURE_2D;
                to.depth = 1;
                // renderTarget 없는 깊이 포맷은 데이터에서 올리는 길이 없음(데이터가 없으면 그 앞의 INVALID_ARGUMENT 라 데이터를 줌)
                uint8_t texels[SMALL * SMALL * 4] = {};
                to.format = TextureFormat::D32_FLOAT;
                to.renderTarget = false;
                to.data = texels;
                const bool depthOk = !Graphics::createTexture(to) && refused(GfxResult::UNSUPPORTED, GfxReason::DEPTH_TEXTURE);
                // renderTarget 아닌 보통 텍스처
                TextureCreationOptions plain;
                plain.width = plain.height = SMALL;
                plain.data = texels;
                const Texture plainTex = Graphics::createTexture(plain);
                ok = ok && plainTex;
                // 패스
                auto pass = [&](const Texture& tex, uint32_t size, uint32_t layer, uint32_t mip) {
                    RenderPassCreationOptions o;
                    o.width = o.height = size;
                    o.color[0].format = TextureFormat::RGBA8_UNORM;
                    o.color[0].texture = tex;
                    o.color[0].layer = layer;
                    o.color[0].mip = mip;
                    return o;
                };
                const bool plainOk = !Graphics::createRenderPass(pass(plainTex, SMALL, 0, 0)) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                const bool layerOk = !Graphics::createRenderPass(pass(colorCube, CUBE, 6, 0)) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                const bool mipOk = !Graphics::createRenderPass(pass(colorCube, 8, 0, 2)) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                const bool sizeOk = !Graphics::createRenderPass(pass(colorCube, CUBE, 0, 1)) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TARGET_SIZE);
                RenderPassCreationOptions o = pass(colorCube, CUBE, 0, 0);
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                const bool formatOk = !Graphics::createRenderPass(o) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                o = pass(colorCube, CUBE, 0, 0);
                o.color[0].copySource = true;
                const bool copyOk = !Graphics::createRenderPass(o) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                bool msaaOk = true;
                if (Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, 4)) {
                    o = pass(colorCube, CUBE, 0, 0);
                    o.sampleCount = 4;
                    msaaOk = !Graphics::createRenderPass(o) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                }
                RenderPassChainCreationOptions co;
                co.width = co.height = CUBE;
                co.color[0].format = TextureFormat::RGBA8_UNORM;
                co.color[0].texture = colorCube;
                co.subpasses[0].colorMask = 1;
                co.subpassCount = 1;
                const bool chainOk = !Graphics::createRenderPassChain(co) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                refusalsOk = ok && storageOk && volumeOk && depthOk && plainOk && layerOk && mipOk && sizeOk && formatOk && copyOk && msaaOk && chainOk;
                YR_LOG("[texturetarget] refusals: storage %d 3d %d depth %d plain %d layer %d mip %d size %d format %d copySource %d msaa %d chain %d\n",
                       storageOk, volumeOk, depthOk, plainOk, layerOk, mipOk, sizeOk, formatOk, copyOk, msaaOk, chainOk);
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            ShaderModule vert, fillFrag, depthFrag, showFrag;
            Pipeline fillPipe, depthPipe, show;
            Texture colorCube, layers, depthCube;
            Sampler pointSampler, depthSampler;
            ShaderResourceSet showSet, depthSet;
            FillRecorder recorders[NODES];
            UniquePtr<PassGraph> nodes[NODES];
            bool refusalsOk = false;
        };
    }

    GpuTestBlock* createTextureTargetBlock() { return new TextureTargetBlock; }
}
