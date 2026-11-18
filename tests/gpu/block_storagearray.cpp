// storagearray 블록(spec-04r G10a): 저장 텍스처의 2D 배열(image2DArray)·밉 단위 묶기(ShaderResourceSetCreationOptions::storageTextureMips)·
// 같은 텍스처의 밉 사슬(Hi-Z 꼴)을 컴퓨트로 쓰고, 다른 노드(찍는 패스)에서 텍스처 통째로 읽어 칸에 옮겨 CPU 가 맞춥니다. 크기 448x256 이상.
//   배열  RGBA16F 64² · 층 3 · 밉 4. 밉 m 마다 그 밉을 묶은 세트로 storagearray_fill.comp 가 모든 층에 (l / 4, m / 8, x / 64, y / 64)를 씀.
//   사슬  R32F 64² · 밉 7. storagearray_seed.comp 가 밉 0 에 (7x + 13y) mod 61, 밉 k = 1~6 마다 storagearray_reduce.comp 가 세트 0(밉 k − 1)
//         을 imageLoad 해 세트 1(밉 k)에 2 × 2 최댓값(디스패치 사이 ComputePass::memoryBarrier).
//   그림  storagearray_show.frag(머리 참고). 검사: 모든 칸이 CPU 값과 정확히 같음(반정밀도로 정확한 값).
//   거절  setup 에서: 큐브 저장 텍스처 → UNSUPPORTED·STORAGE_TEXTURE_TYPE, 밉 수 이상의 storageTextureMips → INVALID_ARGUMENT,
//         image2DArray 자리에 2D·image2D 자리에 2D 배열 → MISMATCH·STORAGE_TEXTURE_TYPE.
// GfxFeature::STORAGE_TEXTURE 가 없는 백엔드(GLES 3.0·WebGL2)는 2D 배열 저장 텍스처 만들기가 UNSUPPORTED 인지 적고 그리지 않은 채 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "subpass_full_vert_yrsh.h"
#include "storagearray_fill_comp_yrsh.h"
#include "storagearray_seed_comp_yrsh.h"
#include "storagearray_reduce_comp_yrsh.h"
#include "storagearray_show_frag_yrsh.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstring>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        constexpr uint32_t SIDE = 64, LAYERS = 3, ARRAY_MIPS = 4, CHAIN_MIPS = 7;

        class StorageArrayBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                return o;
            }

            ~StorageArrayBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W < 448 || H < 256) { YR_LOG("[storagearray] size must be at least 448x256\n"); return false; }
                TextureCreationOptions ao;
                ao.type = TextureType::TEXTURE_2D_ARRAY;
                ao.format = TextureFormat::RGBA16_FLOAT;
                ao.width = ao.height = SIDE;
                ao.arrayLayers = LAYERS;
                ao.mipLevels = ARRAY_MIPS;
                ao.storage = true;
                if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE)) {
                    const Texture t = Graphics::createTexture(ao);
                    YR_LOG("[storagearray] no STORAGE_TEXTURE: 2D array storage texture %s (result %u reason %u)\n", t ? "made" : "refused",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("STORAGE_TEXTURE");
                    return !t && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                layers = Graphics::createTexture(ao);
                TextureCreationOptions co;
                co.format = TextureFormat::R32_FLOAT;
                co.width = co.height = SIDE;
                co.mipLevels = CHAIN_MIPS;
                co.storage = true;
                chain = Graphics::createTexture(co);
                if (!layers || !chain) { YR_LOG("[storagearray] textures (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                if (!makeCompute() || !checkRefusals() || !makeShow(target)) { return false; }
                computeNode.setRecorder(this);
                target.setPredecessor(0, &computeNode);
                target.setRecorder(this);
                return true;
            }

            void record(ComputePass& pass) override {
                pass.bindPipeline(fillPipe);
                for (uint32_t m = 0; m < ARRAY_MIPS; ++m) {
                    const int32_t push[4] = { int32_t(m), int32_t(SIDE >> m), int32_t(LAYERS), 0 };
                    pass.bindSet(0, fillSets[m]);
                    pass.push(push, sizeof(push));
                    pass.dispatch(((SIDE >> m) + 7) / 8, ((SIDE >> m) + 7) / 8);
                }
                const int32_t seedPush[4] = { int32_t(SIDE), 0, 0, 0 };
                pass.bindPipeline(seedPipe);
                pass.bindSet(0, seedSet);
                pass.push(seedPush, sizeof(seedPush));
                pass.dispatch(SIDE / 8, SIDE / 8);
                pass.bindPipeline(reducePipe);
                for (uint32_t k = 1; k < CHAIN_MIPS; ++k) {
                    pass.memoryBarrier();   // 앞 디스패치가 쓴 밉 k − 1 을 읽음(엔진이 짐작해 치지 않음)
                    const uint32_t side = yr::max(1u, SIDE >> k);
                    const int32_t push[4] = { int32_t(side), int32_t(yr::max(1u, SIDE >> (k - 1))), 0, 0 };
                    pass.bindSet(0, sourceSets[k]);
                    pass.bindSet(1, destinationSets[k]);
                    pass.push(push, sizeof(push));
                    pass.dispatch((side + 7) / 8, (side + 7) / 8);
                }
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (!refusalsOk) { return false; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[storagearray] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* bytes = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, bytes + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t sg = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return sg ? -v : v;
                };
                // CPU 밉 사슬
                Array<Array<float>> levels(CHAIN_MIPS);
                levels[0].resize(SIDE * SIDE);
                for (uint32_t y = 0; y < SIDE; ++y) for (uint32_t x = 0; x < SIDE; ++x) { levels[0][y * SIDE + x] = float((x * 7 + y * 13) % 61); }
                for (uint32_t k = 1; k < CHAIN_MIPS; ++k) {
                    const uint32_t s = yr::max(1u, SIDE >> k), ps = yr::max(1u, SIDE >> (k - 1));
                    levels[k].resize(s * s);
                    for (uint32_t y = 0; y < s; ++y) for (uint32_t x = 0; x < s; ++x) {
                        float v = -1.0f;
                        for (uint32_t dy = 0; dy < 2; ++dy) for (uint32_t dx = 0; dx < 2; ++dx) {
                            const uint32_t sx = yr::min(x * 2 + dx, ps - 1), sy = yr::min(y * 2 + dy, ps - 1);
                            v = yr::max(v, levels[k - 1][sy * ps + sx]);
                        }
                        levels[k][y * s + x] = v;
                    }
                }
                uint32_t arrayBad = 0, chainBad = 0;
                for (uint32_t py = 0; py < 256; ++py) {
                    for (uint32_t px = 0; px < 448; ++px) {
                        const uint32_t m = px / 64;
                        if (py < 192) {
                            if (m >= ARRAY_MIPS) { continue; }
                            const uint32_t qx = (px % 64) >> m, qy = (py % 64) >> m, l = py / 64;
                            const float want[4] = { float(l) / 4.0f, float(m) / 8.0f, float(qx) / 64.0f, float(qy) / 64.0f };
                            bool same = true;
                            for (int c = 0; c < 4; ++c) { same = same && value(px, py, c) == want[c]; }
                            if (!same && arrayBad++ < 4) {
                                YR_LOG("[storagearray] array layer %u mip %u texel (%u, %u): got (%g, %g, %g, %g)\n", l, m, qx, qy, value(px, py, 0),
                                       value(px, py, 1), value(px, py, 2), value(px, py, 3));
                            }
                        }
                        else {
                            const uint32_t s = yr::max(1u, SIDE >> m);
                            const uint32_t qx = yr::min((px % 64) >> m, s - 1), qy = yr::min((py - 192) >> m, s - 1);
                            const float want = levels[m][qy * s + qx];
                            if (value(px, py, 0) != want && chainBad++ < 4) {
                                YR_LOG("[storagearray] chain mip %u texel (%u, %u): got %g want %g\n", m, qx, qy, value(px, py, 0), want);
                            }
                        }
                    }
                }
                YR_LOG("[storagearray] frame %u: array pixels wrong %u, chain pixels wrong %u (chain mip 6 = %g)\n", frame, arrayBad, chainBad, levels[6][0]);
                return arrayBad == 0 && chainBad == 0;
            }

        private:
            bool makeCompute() {
                ShaderModuleCreationOptions fo{ storagearray_fill_comp_yrsh, storagearray_fill_comp_yrsh_size };
                fillShader = Graphics::createShaderModule(fo);
                ShaderModuleCreationOptions so{ storagearray_seed_comp_yrsh, storagearray_seed_comp_yrsh_size };
                seedShader = Graphics::createShaderModule(so);
                ShaderModuleCreationOptions ro{ storagearray_reduce_comp_yrsh, storagearray_reduce_comp_yrsh_size };
                reduceShader = Graphics::createShaderModule(ro);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &fillShader;
                fillPipe = fillShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                cp.computeShader = &seedShader;
                seedPipe = seedShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                cp.computeShader = &reduceShader;
                reducePipe = reduceShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                if (!fillPipe || !seedPipe || !reducePipe) { YR_LOG("[storagearray] compute pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const Texture* lt[1] = { &layers };
                const Texture* ct[1] = { &chain };
                for (uint32_t m = 0; m < ARRAY_MIPS; ++m) {
                    ShaderResourceSetCreationOptions s;
                    s.shader = &fillShader;
                    s.set = 0;
                    s.storageTextures = lt;
                    s.storageTextureCount = 1;
                    s.storageTextureMips = &m;
                    fillSets[m] = Graphics::createShaderResourceSet(s);
                    if (!fillSets[m]) { YR_LOG("[storagearray] fill set mip %u (result %u reason %u)\n", m, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                ShaderResourceSetCreationOptions ss;
                ss.shader = &seedShader;
                ss.set = 0;
                ss.storageTextures = ct;
                ss.storageTextureCount = 1;   // 밉 nullptr = 0
                seedSet = Graphics::createShaderResourceSet(ss);
                if (!seedSet) { YR_LOG("[storagearray] seed set (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                for (uint32_t k = 1; k < CHAIN_MIPS; ++k) {
                    for (uint32_t side = 0; side < 2; ++side) {
                        const uint32_t mip = side == 0 ? k - 1 : k;
                        ShaderResourceSetCreationOptions s;
                        s.shader = &reduceShader;
                        s.set = side;
                        s.storageTextures = ct;
                        s.storageTextureCount = 1;
                        s.storageTextureMips = &mip;
                        (side == 0 ? sourceSets[k] : destinationSets[k]) = Graphics::createShaderResourceSet(s);
                        if (!(side == 0 ? sourceSets[k] : destinationSets[k])) {
                            YR_LOG("[storagearray] reduce set %u mip %u (result %u reason %u)\n", side, mip, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                            return false;
                        }
                    }
                }
                return true;
            }

            /// 거절 길(머리말 "거절"). 결과는 refusalsOk 에 두고 check 가 봅니다(setup 은 계속).
            bool checkRefusals() {
                TextureCreationOptions cube;
                cube.type = TextureType::CUBE;
                cube.format = TextureFormat::RGBA16_FLOAT;
                cube.width = cube.height = 16;
                cube.storage = true;
                const Texture c = Graphics::createTexture(cube);
                const bool cubeOk = !c && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::STORAGE_TEXTURE_TYPE;
                const Texture* lt[1] = { &layers };
                const Texture* ct[1] = { &chain };
                const uint32_t tooFar = ARRAY_MIPS;
                ShaderResourceSetCreationOptions s;
                s.shader = &fillShader;
                s.set = 0;
                s.storageTextures = lt;
                s.storageTextureCount = 1;
                s.storageTextureMips = &tooFar;
                const ShaderResourceSet far = Graphics::createShaderResourceSet(s);
                const bool mipOk = !far && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                // image2DArray 자리에 2D(R32F 라 포맷도 다르니 RGBA16F 2D 를 따로)
                TextureCreationOptions flat;
                flat.format = TextureFormat::RGBA16_FLOAT;
                flat.width = flat.height = 16;
                flat.storage = true;
                const Texture f = Graphics::createTexture(flat);
                const Texture* ft[1] = { &f };
                s.storageTextures = ft;
                s.storageTextureMips = nullptr;
                const ShaderResourceSet notArray = f ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                const bool notArrayOk = f && !notArray && Graphics::lastResult() == GfxResult::MISMATCH && Graphics::lastReason() == GfxReason::STORAGE_TEXTURE_TYPE;
                // image2D(r32f) 자리에 2D 배열(R32F)
                TextureCreationOptions arr;
                arr.type = TextureType::TEXTURE_2D_ARRAY;
                arr.format = TextureFormat::R32_FLOAT;
                arr.width = arr.height = 16;
                arr.arrayLayers = 2;
                arr.storage = true;
                const Texture a = Graphics::createTexture(arr);
                const Texture* at[1] = { &a };
                ShaderResourceSetCreationOptions s2;
                s2.shader = &seedShader;
                s2.set = 0;
                s2.storageTextures = at;
                s2.storageTextureCount = 1;
                const ShaderResourceSet isArray = a ? Graphics::createShaderResourceSet(s2) : ShaderResourceSet();
                const bool isArrayOk = a && !isArray && Graphics::lastResult() == GfxResult::MISMATCH && Graphics::lastReason() == GfxReason::STORAGE_TEXTURE_TYPE;
                (void)ct;
                refusalsOk = cubeOk && mipOk && notArrayOk && isArrayOk;
                YR_LOG("[storagearray] refusals: cube storage %s, mip out of range %s, 2D in image2DArray %s, 2D array in image2D %s\n",
                       cubeOk ? "ok" : "WRONG", mipOk ? "ok" : "WRONG", notArrayOk ? "ok" : "WRONG", isArrayOk ? "ok" : "WRONG");
                return true;
            }

            bool makeShow(PassGraph& target) {
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ storagearray_show_frag_yrsh, storagearray_show_frag_yrsh_size };
                frag = Graphics::createShaderModule(fo);
                PipelineCreationOptions po;
                po.vertexShader = &vert;
                po.fragmentShader = &frag;
                po.cullMode = Culling::NONE;
                po.targets = target.getPass().targetLayout();
                show = vert && frag ? Graphics::createPipeline(po) : Pipeline();
                const Texture* list[2] = { &layers, &chain };
                ShaderResourceSetCreationOptions s;
                s.shader = &frag;
                s.set = 0;
                s.textures = list;
                s.textureCount = 2;
                showSet = show ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[storagearray] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                return true;
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool skipped = false, refusalsOk = false;
            Texture layers, chain;
            ShaderModule fillShader, seedShader, reduceShader, vert, frag;
            ComputePipeline fillPipe, seedPipe, reducePipe;
            Pipeline show;
            ShaderResourceSet fillSets[ARRAY_MIPS], seedSet, sourceSets[CHAIN_MIPS], destinationSets[CHAIN_MIPS], showSet;
            ComputeGraph computeNode;
        };
    }

    GpuTestBlock* createStorageArrayBlock() { return new StorageArrayBlock; }
}
