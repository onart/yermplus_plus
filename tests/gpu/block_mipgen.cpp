// mipgen 블록(spec-38 GB②): 밉 생성(TextureCreationOptions::generateMips·TransferPass::generateMips)으로 채운 밉을 CPU 2×2 박스와 맞춥니다.
//   올릴 때  plain 2D RGBA8 32x32 밉 6, odd 2D RGBA8 13x7 밉 4, srgb 2D 배열 RGBA8_SRGB 16x16 층 2 밉 5, cube 큐브 RGBA8 16x16 밉 5 —
//           data 는 층(면)마다 밉 0 만(무작위 바이트, 고정 씨앗).
//   그린 뒤  drawn 2D 배열 RGBA8 16x16 층 2 밉 5(renderTarget + generateMips, data 없음). 매 프레임 노드 다섯을 한 줄로:
//           층 0 밉 0 에 id 1 → 층 1 밉 0 에 id 2 → 복사 노드 generateMips(전부) → 층 0 밉 0 에 id 3 → 복사 노드 generateMips(층 1, 1 개).
//           texturetarget_fill.frag 라 밉 0 = (40 id, 8x, 8y, 255) 로 CPU 가 압니다. 층 0 의 밉 1 ~ 은 id 1 에서(층 범위가 지켜지면),
//           GLES·WebGL 은 층을 고르지 못해 id 3 에서(yr_gfx_pass.h TransferPass::generateMips).
//   그림    찍는 패스가 mipgen_show.frag(머리 참고)로 밉 1 ~ 끝을 텍셀 1:1 로 찍음.
//   검사    2 의 거듭제곱 크기: CPU 박스 사슬(앞 밉의 8비트 값에서 다음 밉, 반올림 — sRGB 는 선형으로 풀어 평균 뒤 다시 sRGB)과 성분마다
//           ±3(srgb 는 선형으로 찍혀 ±5). 홀수 크기(odd): 백엔드마다 거르는 자리가 달라(blit·GenerateMips 는 선형 필터, 그리기 길은 가장자리
//           재사용) 앞 밉(밉 0 은 CPU, 그 뒤는 읽은 그림)의 둘레 4x4 (2p-1 ~ 2p+2, 가장자리 자름) 최소~최대 ±2 안인지.
//           그 밖 0. 거절: 3D·정수·깊이·압축(UNSUPPORTED, MIP_GENERATION), supportsFormat(GENERATE_MIPS) 이 만들기와 맞음(R32_FLOAT 포함).
// 크기 256x64 이상, 찍을 프레임 아무것이나.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/shaders/yr_shader_format.h"
#include "subpass_full_vert_yrsh.h"
#include "texturetarget_fill_frag_yrsh.h"
#include "mipgen_show_frag_yrsh.h"

#include <cmath>
#include <cstdint>

namespace yr {
    namespace {
        constexpr uint32_t PLAIN = 32, PLAIN_MIPS = 6, ODD_W = 13, ODD_H = 7, ODD_MIPS = 4, SIDE = 16, SIDE_MIPS = 5, LAYERS = 2;
        constexpr uint32_t ID_FIRST = 1, ID_SECOND = 2, ID_LATE = 3;
        constexpr int TOL = 3, TOL_SRGB = 5, TOL_ODD = 2;

        /// RGBA8 그림 한 밉.
        struct Level {
            uint32_t w = 0, h = 0;
            Array<uint8_t> px;
            const uint8_t* at(uint32_t x, uint32_t y) const { return px.data() + (size_t(y) * w + x) * 4; }
        };

        float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
        float linearToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }
        uint8_t toByte(float c) {
            const float v = std::floor(c * 255.0f + 0.5f);
            return uint8_t(v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v);
        }

        /// 밉 사슬(밉 0 은 넣은 값, 1 ~ 는 앞 밉의 2×2 박스 — 가장자리 재사용). sRGB 면 색 셋을 선형으로 풀어 평균.
        struct Chain {
            Level mips[PLAIN_MIPS];
            uint32_t count = 0;

            void build(uint32_t w, uint32_t h, const uint8_t* base, uint32_t mipCount, bool srgb) {
                count = mipCount;
                mips[0].w = w;
                mips[0].h = h;
                mips[0].px.resize(size_t(w) * h * 4);
                for (size_t i = 0; i < mips[0].px.size(); ++i) { mips[0].px[i] = base[i]; }
                for (uint32_t m = 1; m < mipCount; ++m) {
                    const Level& s = mips[m - 1];
                    Level& d = mips[m];
                    d.w = s.w / 2 > 0 ? s.w / 2 : 1;
                    d.h = s.h / 2 > 0 ? s.h / 2 : 1;
                    d.px.resize(size_t(d.w) * d.h * 4);
                    for (uint32_t y = 0; y < d.h; ++y) {
                        for (uint32_t x = 0; x < d.w; ++x) {
                            const uint32_t x0 = 2 * x < s.w ? 2 * x : s.w - 1, x1 = 2 * x + 1 < s.w ? 2 * x + 1 : s.w - 1;
                            const uint32_t y0 = 2 * y < s.h ? 2 * y : s.h - 1, y1 = 2 * y + 1 < s.h ? 2 * y + 1 : s.h - 1;
                            const uint8_t* q[4] = { s.at(x0, y0), s.at(x1, y0), s.at(x0, y1), s.at(x1, y1) };
                            uint8_t* o = d.px.data() + (size_t(y) * d.w + x) * 4;
                            for (int c = 0; c < 4; ++c) {
                                float sum = 0.0f;
                                for (int k = 0; k < 4; ++k) {
                                    const float v = q[k][c] / 255.0f;
                                    sum += srgb && c < 3 ? srgbToLinear(v) : v;
                                }
                                const float avg = sum * 0.25f;
                                o[c] = toByte(srgb && c < 3 ? linearToSrgb(avg) : avg);
                            }
                        }
                    }
                }
            }
        };

        uint32_t nextRandom(uint32_t* s) {
            *s ^= *s << 13;
            *s ^= *s >> 17;
            *s ^= *s << 5;
            return *s;
        }

        class MipGenBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~MipGenBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W < 256 || H < 64) { YR_LOG("[mipgen] size must be at least 256x64\n"); return false; }
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ texturetarget_fill_frag_yrsh, texturetarget_fill_frag_yrsh_size };
                ShaderModuleCreationOptions so{ mipgen_show_frag_yrsh, mipgen_show_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                fillFrag = Graphics::createShaderModule(fo);
                showFrag = Graphics::createShaderModule(so);
                if (!vert || !fillFrag || !showFrag) { YR_LOG("[mipgen] shader modules (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                // GLES·WebGL 은 generateMips 가 층을 고르지 못함
                layerRange = (backendShaderTargets() & (1u << uint32_t(ShaderTarget::ESSL))) == 0;

                // 올릴 때 채우는 텍스처 넷(층·면마다 밉 0 만)
                uint32_t seed = 0x9e3779b9u;
                auto randomBytes = [&](Array<uint8_t>& out, size_t n) {
                    out.resize(n);
                    for (size_t i = 0; i < n; ++i) { out[i] = uint8_t(nextRandom(&seed) >> 24); }
                };
                Array<uint8_t> plainData, oddData, srgbData, cubeData;
                randomBytes(plainData, size_t(PLAIN) * PLAIN * 4);
                randomBytes(oddData, size_t(ODD_W) * ODD_H * 4);
                randomBytes(srgbData, size_t(SIDE) * SIDE * 4 * LAYERS);
                randomBytes(cubeData, size_t(SIDE) * SIDE * 4 * 6);
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.generateMips = true;
                to.width = to.height = PLAIN;
                to.mipLevels = PLAIN_MIPS;
                to.data = plainData.data();
                plain = Graphics::createTexture(to);
                to.width = ODD_W;
                to.height = ODD_H;
                to.mipLevels = ODD_MIPS;
                to.data = oddData.data();
                odd = Graphics::createTexture(to);
                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.format = TextureFormat::RGBA8_SRGB;
                to.width = to.height = SIDE;
                to.mipLevels = SIDE_MIPS;
                to.arrayLayers = LAYERS;
                to.data = srgbData.data();
                srgb = Graphics::createTexture(to);
                to.type = TextureType::CUBE;
                to.format = TextureFormat::RGBA8_UNORM;
                to.arrayLayers = 1;
                to.data = cubeData.data();
                cube = Graphics::createTexture(to);
                // 그린 뒤 채우는 것
                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.arrayLayers = LAYERS;
                to.data = nullptr;
                to.renderTarget = true;
                drawn = Graphics::createTexture(to);
                if (!plain || !odd || !srgb || !cube || !drawn) {
                    YR_LOG("[mipgen] textures %d %d %d %d %d (result %u reason %u)\n", int(bool(plain)), int(bool(odd)), int(bool(srgb)), int(bool(cube)),
                           int(bool(drawn)), unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }

                // CPU 사슬
                plainChain.build(PLAIN, PLAIN, plainData.data(), PLAIN_MIPS, false);
                oddChain.build(ODD_W, ODD_H, oddData.data(), ODD_MIPS, false);
                for (uint32_t l = 0; l < LAYERS; ++l) { srgbChain[l].build(SIDE, SIDE, srgbData.data() + size_t(l) * SIDE * SIDE * 4, SIDE_MIPS, true); }
                for (uint32_t f = 0; f < 6; ++f) { cubeChain[f].build(SIDE, SIDE, cubeData.data() + size_t(f) * SIDE * SIDE * 4, SIDE_MIPS, false); }
                const uint32_t drawnIds[LAYERS] = { layerRange ? ID_FIRST : ID_LATE, ID_SECOND };
                for (uint32_t l = 0; l < LAYERS; ++l) {
                    Array<uint8_t> base;
                    base.resize(size_t(SIDE) * SIDE * 4);
                    for (uint32_t y = 0; y < SIDE; ++y) {
                        for (uint32_t x = 0; x < SIDE; ++x) {
                            uint8_t* o = base.data() + (size_t(y) * SIDE + x) * 4;
                            o[0] = uint8_t(40 * drawnIds[l]);
                            o[1] = uint8_t(8 * x);
                            o[2] = uint8_t(8 * y);
                            o[3] = 255;
                        }
                    }
                    drawnChain[l].build(SIDE, SIDE, base.data(), SIDE_MIPS, false);
                }

                // 노드 다섯: 그리기 → 그리기 → 밉(전부) → 그리기 → 밉(층 1)
                if (!addFill(0, ID_FIRST, 0) || !addFill(1, ID_SECOND, 1)) { return false; }
                transfers[0].firstLayer = 0;
                transfers[0].layerCount = UINT32_MAX;
                transfers[0].texture = &drawn;
                transferNodes[0].setRecorder(&transfers[0]);
                if (!addFill(2, ID_LATE, 0)) { return false; }
                transfers[1].firstLayer = 1;
                transfers[1].layerCount = 1;
                transfers[1].texture = &drawn;
                transferNodes[1].setRecorder(&transfers[1]);
                fillNodes[1]->setPredecessor(0, fillNodes[0].get());
                transferNodes[0].setPredecessor(0, fillNodes[1].get());
                fillNodes[2]->setPredecessor(0, &transferNodes[0]);
                transferNodes[1].setPredecessor(0, fillNodes[2].get());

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
                const Texture* ts[5] = { &plain, &odd, &srgb, &drawn, &cube };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &showFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 5;
                s.samplers = ss;
                s.samplerCount = 1;
                showSet = show && pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[mipgen] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                checkRefusals();
                target.setPredecessor(0, &transferNodes[1]);
                target.setRecorder(this);
                YR_LOG("[mipgen] layer range %s\n", layerRange ? "kept" : "whole texture (GLES/WebGL)");
                return true;
            }

            void record(RenderPass& pass) override {
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[mipgen] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                auto got = [&](uint32_t x, uint32_t y) { return px + size_t(y) * r.rowBytes + size_t(x) * 4; };
                // 화면 칸마다 허용 범위 [lo, hi](기본 0)
                Array<uint8_t> lo, hi;
                lo.resize(size_t(W) * H * 4, uint8_t(0));
                hi.resize(size_t(W) * H * 4, uint8_t(0));
                auto setRange = [&](uint32_t x, uint32_t y, const int* l, const int* h) {
                    for (int c = 0; c < 4; ++c) {
                        lo[(size_t(y) * W + x) * 4 + c] = uint8_t(l[c] < 0 ? 0 : l[c] > 255 ? 255 : l[c]);
                        hi[(size_t(y) * W + x) * 4 + c] = uint8_t(h[c] < 0 ? 0 : h[c] > 255 ? 255 : h[c]);
                    }
                };
                // 박스 띠: 밉 m 을 (ox, oy) 부터 왼쪽으로(mipgen_show.frag stripMip)
                auto boxStrip = [&](const Chain& ch, uint32_t ox, uint32_t oy, bool linearOut, int tol) {
                    uint32_t x0 = ox;
                    for (uint32_t m = 1; m < ch.count; ++m) {
                        const Level& lv = ch.mips[m];
                        for (uint32_t y = 0; y < lv.h; ++y) {
                            for (uint32_t x = 0; x < lv.w; ++x) {
                                int l[4], h[4];
                                for (int c = 0; c < 4; ++c) {
                                    int e = lv.at(x, y)[c];
                                    if (linearOut && c < 3) { e = toByte(srgbToLinear(e / 255.0f)); }
                                    l[c] = e - tol;
                                    h[c] = e + tol;
                                }
                                setRange(x0 + x, oy + y, l, h);
                            }
                        }
                        x0 += lv.w;
                    }
                };
                boxStrip(plainChain, 0, 0, false, TOL);
                for (uint32_t l = 0; l < LAYERS; ++l) {
                    boxStrip(srgbChain[l], 48 + 16 * l, 0, true, TOL_SRGB);
                    boxStrip(drawnChain[l], 80 + 16 * l, 0, false, TOL);
                }
                for (uint32_t f = 0; f < 6; ++f) { boxStrip(cubeChain[f], 16 * f, 16, false, TOL); }
                // 홀수 띠: 앞 밉 둘레 4x4 의 최소~최대 ±TOL_ODD(밉 0 은 CPU, 그 뒤는 읽은 그림)
                uint32_t prevX = 0, x0 = 32;
                for (uint32_t m = 1; m < ODD_MIPS; ++m) {
                    const Level& prev = oddChain.mips[m - 1];
                    const Level& lv = oddChain.mips[m];
                    for (uint32_t y = 0; y < lv.h; ++y) {
                        for (uint32_t x = 0; x < lv.w; ++x) {
                            int l[4] = { 255, 255, 255, 255 }, h[4] = { 0, 0, 0, 0 };
                            const uint32_t sx0 = 2 * x > 0 ? 2 * x - 1 : 0, sy0 = 2 * y > 0 ? 2 * y - 1 : 0;
                            for (uint32_t sy = sy0; sy <= 2 * y + 2 && sy < prev.h; ++sy) {
                                for (uint32_t sx = sx0; sx <= 2 * x + 2 && sx < prev.w; ++sx) {
                                    const uint8_t* v = m == 1 ? prev.at(sx, sy) : got(prevX + sx, sy);
                                    for (int c = 0; c < 4; ++c) {
                                        l[c] = v[c] < l[c] ? v[c] : l[c];
                                        h[c] = v[c] > h[c] ? v[c] : h[c];
                                    }
                                }
                            }
                            for (int c = 0; c < 4; ++c) {
                                l[c] -= TOL_ODD;
                                h[c] += TOL_ODD;
                            }
                            setRange(x0 + x, y, l, h);
                        }
                    }
                    prevX = x0;
                    x0 += lv.w;
                }
                uint32_t bad = 0;
                int worst = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const uint8_t* g = got(x, y);
                        const uint8_t* l = lo.data() + (size_t(y) * W + x) * 4;
                        const uint8_t* h = hi.data() + (size_t(y) * W + x) * 4;
                        bool ok = true;
                        for (int c = 0; c < 4; ++c) {
                            const int over = g[c] < l[c] ? l[c] - g[c] : g[c] > h[c] ? g[c] - h[c] : 0;
                            worst = over > worst ? over : worst;
                            ok = ok && over == 0;
                        }
                        if (!ok) {
                            if (bad < 8) {
                                YR_LOG("[mipgen] (%u, %u): %u %u %u %u want %u..%u %u..%u %u..%u %u..%u\n", x, y, g[0], g[1], g[2], g[3], l[0], h[0], l[1], h[1],
                                       l[2], h[2], l[3], h[3]);
                            }
                            ++bad;
                        }
                    }
                }
                YR_LOG("[mipgen] frame %u: bad %u of %u (worst over %d), refusals %s\n", frame, bad, W * H, worst, refusalsOk ? "ok" : "WRONG");
                return bad == 0 && refusalsOk;
            }

        private:
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                float id = 0.0f;
                void record(RenderPass& pass) override {
                    const float push[4] = { id, 0.0f, 0.0f, 0.0f };
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.push = push;
                    d.pushSize = sizeof(push);
                    d.count = 3;
                    pass.record(d);
                }
            };

            struct MipRecorder final : TransferRecorder {
                const Texture* texture = nullptr;
                uint32_t firstLayer = 0, layerCount = UINT32_MAX;
                void record(TransferPass& pass) override { pass.generateMips(*texture, firstLayer, layerCount); }
            };

            /// drawn 의 층 layer 밉 0 을 id 로 채우는 패스 i.
            bool addFill(uint32_t i, uint32_t id, uint32_t layer) {
                RenderPassCreationOptions o;
                o.width = o.height = SIDE;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].texture = drawn;
                o.color[0].layer = layer;
                RenderPass pass = Graphics::createRenderPass(o);
                if (!pass) {
                    YR_LOG("[mipgen] fill pass %u (result %u reason %u)\n", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (!fillPipe) {
                    PipelineCreationOptions p;
                    p.vertexShader = &vert;
                    p.fragmentShader = &fillFrag;
                    p.cullMode = Culling::NONE;
                    p.targets = pass.targetLayout();
                    fillPipe = Graphics::createPipeline(p);
                    if (!fillPipe) { YR_LOG("[mipgen] fill pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                fills[i].pipeline = &fillPipe;
                fills[i].id = float(id);
                fillNodes[i].reset(new PassGraph(pass, &fills[i]));
                return true;
            }

            void checkRefusals() {
                auto refused = [](const Texture& t) {
                    return !t && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::MIP_GENERATION;
                };
                uint8_t texels[SIDE * SIDE * 4 * 4] = {};
                TextureCreationOptions to;
                to.generateMips = true;
                to.width = to.height = SIDE;
                to.mipLevels = SIDE_MIPS;
                to.data = texels;
                // 3D
                to.type = TextureType::TEXTURE_3D;
                to.depth = 4;
                to.width = to.height = 4;
                to.mipLevels = 3;
                const bool volumeOk = refused(Graphics::createTexture(to));
                to.type = TextureType::TEXTURE_2D;
                to.depth = 1;
                to.width = to.height = SIDE;
                to.mipLevels = SIDE_MIPS;
                // 정수
                bool intOk = true;
                if (Graphics::supportsFormat(TextureFormat::R32_UINT, FormatUsage::SAMPLED)) {
                    to.format = TextureFormat::R32_UINT;
                    intOk = refused(Graphics::createTexture(to)) && !Graphics::supportsFormat(TextureFormat::R32_UINT, FormatUsage::GENERATE_MIPS);
                }
                // 깊이(그리는 깊이 텍스처)
                to.format = TextureFormat::D32_FLOAT;
                to.data = nullptr;
                to.renderTarget = true;
                const bool depthOk = refused(Graphics::createTexture(to)) && !Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::GENERATE_MIPS);
                to.renderTarget = false;
                to.data = texels;
                // 압축(밉 0 만 16x16 BC7 = 256 바이트)
                bool compressedOk = true;
                if (Graphics::supportsFormat(TextureFormat::BC7_UNORM, FormatUsage::SAMPLED)) {
                    to.format = TextureFormat::BC7_UNORM;
                    compressedOk = refused(Graphics::createTexture(to)) && !Graphics::supportsFormat(TextureFormat::BC7_UNORM, FormatUsage::GENERATE_MIPS);
                }
                // 보통 색 포맷은 참, R32_FLOAT 는 묻는 값과 만들기가 맞음
                const bool colorOk = Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::GENERATE_MIPS)
                    && Graphics::supportsFormat(TextureFormat::RGBA8_SRGB, FormatUsage::GENERATE_MIPS);
                to.format = TextureFormat::R32_FLOAT;
                const bool r32 = Graphics::supportsFormat(TextureFormat::R32_FLOAT, FormatUsage::GENERATE_MIPS);
                const Texture r32Tex = Graphics::createTexture(to);
                const bool r32Ok = r32 ? bool(r32Tex) : refused(r32Tex);
                refusalsOk = volumeOk && intOk && depthOk && compressedOk && colorOk && r32Ok;
                YR_LOG("[mipgen] refusals: 3d %d int %d depth %d compressed %d color %d r32f %d (%s)\n", volumeOk, intOk, depthOk, compressedOk, colorOk, r32Ok,
                       r32 ? "made" : "refused");
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool layerRange = true;
            ShaderModule vert, fillFrag, showFrag;
            Pipeline fillPipe, show;
            Texture plain, odd, srgb, cube, drawn;
            Sampler pointSampler;
            ShaderResourceSet showSet;
            Chain plainChain, oddChain, srgbChain[LAYERS], cubeChain[6], drawnChain[LAYERS];
            FillRecorder fills[3];
            UniquePtr<PassGraph> fillNodes[3];
            MipRecorder transfers[2];
            TransferGraph transferNodes[2];
            bool refusalsOk = false;
        };
    }

    GpuTestBlock* createMipGenBlock() { return new MipGenBlock; }
}
