// stencilread 블록(spec-38 GB④): D24S8 깊이 타깃의 스텐실 면을 패스가 끝난 뒤 셰이더가 utexture2D(Array) 로 읽는 길을 CPU 기대와 텍셀마다 맞춥니다.
//   타깃  자체 패스 깊이 64x32(DepthTarget::stencilSampledAfter, store DISCARD — 스텐실은 그래도 남아야 함) — 지움 7 →
//         REPLACE 0x5A 를 [0, 32)x[0, 20) → PLUS1_CLAMP 를 [16, 48)x[4, 12). RenderPass::stencilTarget() 으로 읽음.
//         2D 배열 16x16 층 3(TextureCreationOptions::stencilSampledAfter, store DISCARD) — 층 l 은 지움 10 + l → PLUS1_CLAMP 를 [2, 10)x[0, 6).
//         큐브 16x16(store STORE) — 면 f 는 지움 20 + f → PLUS1_CLAMP 를 [f, 16)x[0, 8). 둘은 Texture::stencil()(큐브는 면 6 층의 2D 배열)로 읽음.
//         패스 10 개를 한 줄로 이어(앞 노드가 선행) 찍는 패스 앞에 둡니다. 모두 매 프레임 돎. 색 타깃은 없고 stencilread_fill.frag 가 사각형 밖을 버림.
//   그림  찍는 패스가 stencilread_show.frag(머리 참고)로 셋을 texelFetch(...).r — (스텐실, 구역, 0, 255), 나머지 0.
//   검사  모두 정확히. 접근자: 텍스처 타깃 패스의 stencilTarget() = 그 텍스처의 stencil(), stencil() 은 늘 같은 객체, 표시 없는 패스·텍스처는 빈 핸들.
//         거절: D32 텍스처·renderTarget 없는 텍스처·D32 패스(INVALID_ARGUMENT), 표본 4·사슬(UNSUPPORTED·STENCIL_SAMPLING), 표시 없는 텍스처를
//         타깃으로(INVALID_ARGUMENT·TEXTURE_TARGET), 표시 없는 원본을 shareFrom(INVALID_ARGUMENT·SHARED_TARGET).
//   GfxFeature::STENCIL_SAMPLING 이 거짓이면(GLES 3.0·WebGL2) 패스·텍스처가 UNSUPPORTED·STENCIL_SAMPLING 인지만 보고 GpuTest::skipped 로 알립니다.
// 크기 256x64 이상, 찍을 프레임 아무것이나.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "subpass_full_vert_yrsh.h"
#include "stencilread_fill_frag_yrsh.h"
#include "stencilread_show_frag_yrsh.h"

#include <cstdint>

namespace yr {
    namespace {
        constexpr uint32_t OWN_W = 64, OWN_H = 32, SMALL = 16, LAYERS = 3, OWN_CLEAR = 7, OWN_REF = 0x5A;
        constexpr uint32_t NODES = 1 + LAYERS + 6;

        struct Rect {
            uint32_t x0, y0, x1, y1;
            bool inside(uint32_t x, uint32_t y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
        };
        constexpr Rect OWN_REPLACE{ 0, 0, 32, 20 }, OWN_PLUS{ 16, 4, 48, 12 }, LAYER_PLUS{ 2, 0, 10, 6 };
        Rect facePlus(uint32_t f) { return Rect{ f, 0, SMALL, 8 }; }

        class StencilReadBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~StencilReadBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W < 256 || H < 64) { YR_LOG("[stencilread] size must be at least 256x64\n"); return false; }
                supported = Graphics::supports(GfxFeature::STENCIL_SAMPLING);
                YR_LOG("[stencilread] STENCIL_SAMPLING %d\n", int(supported));
                if (!supported) {
                    checkUnsupported();
                    GpuTest::skipped("STENCIL_SAMPLING");
                    target.setRecorder(this);
                    return true;
                }
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ stencilread_fill_frag_yrsh, stencilread_fill_frag_yrsh_size };
                ShaderModuleCreationOptions so{ stencilread_show_frag_yrsh, stencilread_show_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                fillFrag = Graphics::createShaderModule(fo);
                showFrag = Graphics::createShaderModule(so);
                if (!vert || !fillFrag || !showFrag) { YR_LOG("[stencilread] shader modules (result %u)\n", unsigned(Graphics::lastResult())); return false; }

                // 텍스처 둘
                TextureCreationOptions to;
                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.format = TextureFormat::D24_UNORM_S8_UINT;
                to.width = to.height = SMALL;
                to.arrayLayers = LAYERS;
                to.renderTarget = true;
                to.stencilSampledAfter = true;
                layers = Graphics::createTexture(to);
                to.type = TextureType::CUBE;
                to.arrayLayers = 1;
                cube = Graphics::createTexture(to);
                if (!layers || !cube) {
                    YR_LOG("[stencilread] textures %d %d (result %u reason %u)\n", int(bool(layers)), int(bool(cube)), unsigned(Graphics::lastResult()),
                           unsigned(Graphics::lastReason()));
                    return false;
                }
                accessorsOk = layers.stencil() && cube.stencil() && layers.stencil().get() == layers.stencil().get();

                // 채우는 패스들
                uint32_t n = 0;
                if (!addPass(Texture{}, 0, OWN_W, OWN_H, OWN_CLEAR, StoreOp::DISCARD, &n)) { return false; }
                recorders[0].draws[0] = { &replacePipe, OWN_REPLACE };
                recorders[0].draws[1] = { &plusPipe, OWN_PLUS };
                recorders[0].drawCount = 2;
                for (uint32_t l = 0; l < LAYERS; ++l) {
                    if (!addPass(layers, l, SMALL, SMALL, 10 + l, StoreOp::DISCARD, &n)) { return false; }
                    recorders[n - 1].draws[0] = { &plusPipe, LAYER_PLUS };
                    recorders[n - 1].drawCount = 1;
                }
                for (uint32_t f = 0; f < 6; ++f) {
                    if (!addPass(cube, f, SMALL, SMALL, 20 + f, StoreOp::STORE, &n)) { return false; }
                    recorders[n - 1].draws[0] = { &plusPipe, facePlus(f) };
                    recorders[n - 1].drawCount = 1;
                }
                if (n != NODES) { YR_LOG("[stencilread] node count %u\n", n); return false; }
                for (uint32_t i = 1; i < NODES; ++i) { nodes[i]->setPredecessor(0, nodes[i - 1].get()); }
                ownStencil = nodes[0]->getPass().stencilTarget();
                if (!ownStencil) { YR_LOG("[stencilread] stencilTarget() of the own pass is empty\n"); return false; }

                // 찍는 패스
                PipelineCreationOptions po;
                po.vertexShader = &vert;
                po.fragmentShader = &showFrag;
                po.cullMode = Culling::NONE;
                po.targets = target.getPass().targetLayout();
                show = Graphics::createPipeline(po);
                const Texture layerStencil = layers.stencil(), cubeStencil = cube.stencil();
                const Texture* ts[3] = { &ownStencil, &layerStencil, &cubeStencil };
                ShaderResourceSetCreationOptions s;
                s.shader = &showFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 3;
                showSet = show ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[stencilread] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                checkRefusals();
                target.setPredecessor(0, nodes[NODES - 1].get());
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override {
                if (!supported) { return; }
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (!supported) {
                    YR_LOG("[stencilread] frame %u: skipped, refusals %s\n", frame, refusalsOk ? "ok" : "WRONG");
                    return refusalsOk;
                }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[stencilread] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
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
                                YR_LOG("[stencilread] (%u, %u): %u %u %u %u want %u %u %u %u\n", x, y, g[0], g[1], g[2], g[3], e[0], e[1], e[2], e[3]);
                            }
                            ++bad;
                        }
                    }
                }
                YR_LOG("[stencilread] frame %u: bad %u of %u, accessors %s, refusals %s\n", frame, bad, W * H, accessorsOk ? "ok" : "WRONG",
                       refusalsOk ? "ok" : "WRONG");
                return bad == 0 && accessorsOk && refusalsOk;
            }

        private:
            struct Draw {
                const Pipeline* pipeline;
                Rect rect;
            };
            struct FillRecorder final : PassRecorder {
                Draw draws[2] = {};
                uint32_t drawCount = 0;
                void record(RenderPass& pass) override {
                    for (uint32_t i = 0; i < drawCount; ++i) {
                        const Rect& q = draws[i].rect;
                        const float push[4] = { float(q.x0), float(q.y0), float(q.x1), float(q.y1) };
                        DrawItem d;
                        d.pipeline = draws[i].pipeline;
                        d.push = push;
                        d.pushSize = sizeof(push);
                        d.count = 3;
                        pass.record(d);
                    }
                }
            };

            static RenderPassCreationOptions depthPass(uint32_t w, uint32_t h) {
                RenderPassCreationOptions o;
                o.width = w;
                o.height = h;
                o.color[0].format = TextureFormat::NONE;
                o.depth.format = TextureFormat::D24_UNORM_S8_UINT;
                o.depth.stencilSampledAfter = true;
                return o;
            }

            /// tex 가 비어 있으면 자체 패스(w x h), 아니면 tex 의 layer 에 그리는 패스.
            bool addPass(const Texture& tex, uint32_t layer, uint32_t w, uint32_t h, uint32_t clearStencil, StoreOp store, uint32_t* n) {
                RenderPassCreationOptions o = depthPass(w, h);
                o.depth.clearStencil = clearStencil;
                o.depth.store = store;
                o.depth.texture = tex;
                o.depth.layer = layer;
                RenderPass pass = Graphics::createRenderPass(o);
                if (!pass) {
                    YR_LOG("[stencilread] pass %u (result %u reason %u)\n", *n, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (tex) { accessorsOk = accessorsOk && pass.stencilTarget().get() == tex.stencil().get() && pass.depthTarget().get() == tex.get(); }
                if (!replacePipe) {
                    PipelineCreationOptions p;
                    p.vertexShader = &vert;
                    p.fragmentShader = &fillFrag;
                    p.cullMode = Culling::NONE;
                    p.targets = pass.targetLayout();
                    p.depthStencil.stencilTest = true;
                    p.depthStencil.stencilFront.onPass = StencilOp::REPLACE;
                    p.depthStencil.stencilFront.reference = OWN_REF;
                    p.depthStencil.stencilBack = p.depthStencil.stencilFront;
                    replacePipe = Graphics::createPipeline(p);
                    p.depthStencil.stencilFront.onPass = StencilOp::PLUS1_CLAMP;
                    p.depthStencil.stencilFront.reference = 0;
                    p.depthStencil.stencilBack = p.depthStencil.stencilFront;
                    plusPipe = Graphics::createPipeline(p);
                    if (!replacePipe || !plusPipe) {
                        YR_LOG("[stencilread] fill pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                }
                nodes[*n].reset(new PassGraph(pass, &recorders[*n]));
                ++*n;
                return true;
            }

            /// 찍는 그림 (x, y) 의 기대 RGBA(stencilread_show.frag 머리).
            void expected(uint32_t x, uint32_t y, uint8_t e[4]) const {
                e[0] = e[1] = e[2] = e[3] = 0;
                auto put = [&](uint32_t stencil, uint32_t region) {
                    e[0] = uint8_t(stencil);
                    e[1] = uint8_t(region);
                    e[3] = 255;
                };
                if (y < OWN_H && x < OWN_W) {
                    uint32_t s = OWN_REPLACE.inside(x, y) ? OWN_REF : OWN_CLEAR;
                    if (OWN_PLUS.inside(x, y)) { ++s; }
                    put(s, 1);
                    return;
                }
                if (y >= 32 && y < 48 && x < 48) {
                    const uint32_t l = x / 16, u = x % 16, v = y - 32;
                    put(10 + l + (LAYER_PLUS.inside(u, v) ? 1 : 0), 2);
                    return;
                }
                if (y >= 32 && y < 48 && x < 144) {
                    const uint32_t f = (x - 48) / 16, u = (x - 48) % 16, v = y - 32;
                    put(20 + f + (facePlus(f).inside(u, v) ? 1 : 0), 3);
                }
            }

            static bool refused(GfxResult result, GfxReason reason) { return Graphics::lastResult() == result && Graphics::lastReason() == reason; }

            void checkRefusals() {
                // 텍스처 만들기
                TextureCreationOptions to;
                to.format = TextureFormat::D32_FLOAT;
                to.width = to.height = SMALL;
                to.renderTarget = true;
                to.stencilSampledAfter = true;
                const bool texD32Ok = !Graphics::createTexture(to) && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                to.format = TextureFormat::D24_UNORM_S8_UINT;
                to.renderTarget = false;
                const bool texNoTargetOk = !Graphics::createTexture(to) && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                to.renderTarget = true;
                to.stencilSampledAfter = false;
                const Texture plain = Graphics::createTexture(to);
                const bool plainOk = plain && !plain.stencil();
                // 패스
                RenderPassCreationOptions o = depthPass(SMALL, SMALL);
                o.depth.format = TextureFormat::D32_FLOAT;
                const bool passD32Ok = !Graphics::createRenderPass(o) && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                bool msaaOk = true;
                if (Graphics::supportsFormat(TextureFormat::D24_UNORM_S8_UINT, FormatUsage::DEPTH_TARGET, 4)) {
                    o = depthPass(SMALL, SMALL);
                    o.sampleCount = 4;
                    msaaOk = !Graphics::createRenderPass(o) && refused(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
                }
                o = depthPass(SMALL, SMALL);
                o.depth.texture = plain;
                const bool targetOk = !Graphics::createRenderPass(o) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                o = depthPass(SMALL, SMALL);
                o.depth.stencilSampledAfter = false;
                const RenderPass unflagged = Graphics::createRenderPass(o);
                const bool unflaggedOk = unflagged && !unflagged.stencilTarget();
                o.depth.stencilSampledAfter = true;
                o.depth.shareFrom = unflagged;
                const bool shareOk = unflagged && !Graphics::createRenderPass(o) && refused(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                RenderPassChainCreationOptions co;
                co.width = co.height = SMALL;
                co.color[0].format = TextureFormat::RGBA8_UNORM;
                co.depth.format = TextureFormat::D24_UNORM_S8_UINT;
                co.depth.stencilSampledAfter = true;
                co.subpasses[0].colorMask = 1;
                co.subpasses[0].depth = SubpassDepth::READ_WRITE;
                co.subpassCount = 1;
                const bool chainOk = !Graphics::createRenderPassChain(co) && refused(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
                refusalsOk = texD32Ok && texNoTargetOk && plainOk && passD32Ok && msaaOk && targetOk && unflaggedOk && shareOk && chainOk;
                YR_LOG("[stencilread] refusals: texD32 %d texNoTarget %d plain %d passD32 %d msaa %d target %d unflagged %d share %d chain %d\n", texD32Ok,
                       texNoTargetOk, plainOk, passD32Ok, msaaOk, targetOk, unflaggedOk, shareOk, chainOk);
            }

            /// 기능이 없는 백엔드: 패스·텍스처 모두 UNSUPPORTED·STENCIL_SAMPLING, 표시 없는 것의 접근자는 빈 핸들.
            void checkUnsupported() {
                const bool passOk = !Graphics::createRenderPass(depthPass(SMALL, SMALL)) && refused(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
                TextureCreationOptions to;
                to.format = TextureFormat::D24_UNORM_S8_UINT;
                to.width = to.height = SMALL;
                to.renderTarget = true;
                to.stencilSampledAfter = true;
                const bool texOk = !Graphics::createTexture(to) && refused(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
                RenderPassCreationOptions o = depthPass(SMALL, SMALL);
                o.depth.stencilSampledAfter = false;
                const RenderPass unflagged = Graphics::createRenderPass(o);
                const bool unflaggedOk = unflagged && !unflagged.stencilTarget();
                refusalsOk = passOk && texOk && unflaggedOk;
                YR_LOG("[stencilread] unsupported: pass %d texture %d unflagged %d\n", passOk, texOk, unflaggedOk);
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool supported = false;
            ShaderModule vert, fillFrag, showFrag;
            Pipeline replacePipe, plusPipe, show;
            Texture layers, cube, ownStencil;
            ShaderResourceSet showSet;
            FillRecorder recorders[NODES];
            UniquePtr<PassGraph> nodes[NODES];
            bool accessorsOk = false;
            bool refusalsOk = false;
        };
    }

    GpuTestBlock* createStencilReadBlock() { return new StencilReadBlock; }
}
