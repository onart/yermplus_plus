// texupdate 블록(spec-38 GB③): Texture::updateRegion(부분 갱신·스트림)을 CPU 모형과 맞춥니다. 모두 updatable.
//   setup   plain  2D RGBA8 32x32 밉 2, data 없음(0 시작) — 밉 0 사각형 둘(하나는 rowBytes 로 행 사이 쓰레기), 오른쪽 끝 열, 밉 1 사각형
//           arr    2D 배열 16x16 층 3 — 층 2 의 아래 반       cube  큐브 16 — 면 3 의 가운데 세로 띠
//           vol    3D 8x8x4 밉 2 — 밉 0 z 2 사각형, 밉 1 z 1 사각형   bgra  BGRA8 8x8 — 사각형(원본은 BGRA 바이트 순서)
//           bc     BC4 12x12 밉 2(4x4 블록마다 한 값 — r0 = r1 이면 색인 0 이 그 값). 장치가 BC4 를 못 읽으면 같은 값의 R8 로 대신 —
//                  밉 0 블록 둘, 밉 1(6x6)의 끝 조각 블록 하나(x + width = 밉 끝)
//   매 프레임(노드 다섯을 한 줄로)
//           update  order(16x16) 통째를 old 로, stream(32x16) 통째를 프레임 무늬로, gm(16x16 밉 5, generateMips) 밉 0 을 프레임 색 하나로
//           fill    target(renderTarget 16x16) 에 texturetarget_fill.frag id 1 — (40, 8x, 8y, 255)
//           snapA   order 를 snapA 에 옮김(→ old)
//           snapB   기록 콜백에서 order 를 new 로, target 의 (0, 0, 8x8) 을 Q 로 갱신한 뒤 order 를 snapB 에 옮김(→ new — 그 노드부터 새 내용)
//           mips    복사 노드 TransferPass::generateMips(gm) — 갱신은 밉을 다시 만들지 않음
//           찍기    texupdate_show.frag(머리 참고)로 텍셀 1:1
//   검사    모든 칸이 CPU 모형과 같음(gm 은 ±1). 거절: 갱신 불가·밉·층·z 범위 밖·넘침·width 0·data nullptr·rowBytes 부족·압축 정렬
//           어긋남은 false 이고 내용이 그대로(검사 그림에 드러남), 깊이 + updatable 은 UNSUPPORTED, DEPTH_TEXTURE.
// 크기 256x64 이상, 찍을 프레임 아무것이나(stream·gm 은 그 프레임 값).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"
#include "subpass_full_vert_yrsh.h"
#include "texturetarget_fill_frag_yrsh.h"
#include "texupdate_copy_frag_yrsh.h"
#include "texupdate_show_frag_yrsh.h"

#include <cstdint>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t PLAIN = 32, SIDE = 16, ARR_LAYERS = 3, VOL = 8, VOL_D = 4, BGRA = 8, BC = 12, STREAM_W = 32, STREAM_H = 16, GM_MIPS = 5;

        uint32_t nextRandom(uint32_t* s) {
            *s ^= *s << 13;
            *s ^= *s >> 17;
            *s ^= *s << 5;
            return *s;
        }

        void randomBytes(Array<uint8_t>& out, size_t n, uint32_t* seed) {
            out.resize(n);
            for (size_t i = 0; i < n; ++i) { out[i] = uint8_t(nextRandom(seed) >> 24); }
        }

        /// 모형 그림(행 우선, 칸 bpp 바이트)의 사각형을 src(행 간격 pitch)로 덮습니다.
        void applyRegion(Array<uint8_t>& img, uint32_t imgW, uint32_t bpp, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t* src, uint32_t pitch) {
            for (uint32_t r = 0; r < h; ++r) { std::memcpy(img.data() + (size_t(y + r) * imgW + x) * bpp, src + size_t(r) * pitch, size_t(w) * bpp); }
        }

        void streamPattern(uint32_t frame, Array<uint8_t>& out) {
            uint32_t seed = 0x1234567u + frame * 7919u;
            randomBytes(out, size_t(STREAM_W) * STREAM_H * 4, &seed);
        }

        void gmColor(uint32_t frame, uint8_t* c) {
            c[0] = uint8_t(frame * 60u);
            c[1] = uint8_t(255u - frame * 50u);
            c[2] = 77;
            c[3] = 255;
        }

        class TexUpdateBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~TexUpdateBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W < 256 || H < 64) { YR_LOG("[texupdate] size must be at least 256x64\n"); return false; }
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ texturetarget_fill_frag_yrsh, texturetarget_fill_frag_yrsh_size };
                ShaderModuleCreationOptions co{ texupdate_copy_frag_yrsh, texupdate_copy_frag_yrsh_size };
                ShaderModuleCreationOptions so{ texupdate_show_frag_yrsh, texupdate_show_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                fillFrag = Graphics::createShaderModule(fo);
                copyFrag = Graphics::createShaderModule(co);
                showFrag = Graphics::createShaderModule(so);
                if (!vert || !fillFrag || !copyFrag || !showFrag) { YR_LOG("[texupdate] shader modules (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!makeTextures() || !makeNodes(target)) { return false; }
                uploadStatic();
                checkRefusals();
                YR_LOG("[texupdate] bc as %s, static updates %s\n", bc4 ? "BC4" : "R8 (BC4 not sampled)", staticOk ? "accepted" : "WRONG");
                return true;
            }

            void update(uint32_t frame) override {
                bool ok = order.updateRegion(oldData.data(), 0, 0, 0, 0, SIDE, SIDE);
                Array<uint8_t> s;
                streamPattern(frame, s);
                ok = stream.updateRegion(s.data(), 0, 0, 0, 0, STREAM_W, STREAM_H) && ok;
                uint8_t c[4];
                gmColor(frame, c);
                Array<uint8_t> g;
                g.resize(size_t(SIDE) * SIDE * 4);
                for (size_t i = 0; i < g.size(); ++i) { g[i] = c[i % 4]; }
                ok = gm.updateRegion(g.data(), 0, 0, 0, 0, SIDE, SIDE) && ok;
                if (!ok) {
                    YR_LOG("[texupdate] frame %u: per-frame update refused\n", frame);
                    frameOk = false;
                }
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
                    YR_LOG("[texupdate] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                Array<uint8_t> want;
                want.resize(size_t(W) * H * 4, uint8_t(0));
                auto put = [&](uint32_t ox, uint32_t oy, uint32_t w, uint32_t h, const uint8_t* src, uint32_t srcW) {
                    for (uint32_t y = 0; y < h; ++y) { std::memcpy(want.data() + (size_t(oy + y) * W + ox) * 4, src + (size_t(y) * srcW) * 4, size_t(w) * 4); }
                };
                auto putR = [&](uint32_t ox, uint32_t oy, uint32_t w, uint32_t h, const uint8_t* src) {
                    for (uint32_t y = 0; y < h; ++y) {
                        for (uint32_t x = 0; x < w; ++x) {
                            uint8_t* o = want.data() + (size_t(oy + y) * W + ox + x) * 4;
                            o[0] = src[size_t(y) * w + x];
                            o[3] = 255;
                        }
                    }
                };
                const size_t slice = size_t(SIDE) * SIDE * 4;
                put(0, 0, PLAIN, PLAIN, plainM0.data(), PLAIN);
                put(32, 0, SIDE, SIDE, plainM1.data(), SIDE);
                put(48, 0, SIDE, SIDE, arrM.data() + slice, SIDE);
                put(64, 0, SIDE, SIDE, arrM.data() + 2 * slice, SIDE);
                put(80, 0, SIDE, SIDE, cubeM.data() + 3 * slice, SIDE);
                put(96, 0, SIDE, SIDE, cubeM.data() + 2 * slice, SIDE);
                put(112, 0, VOL, VOL, volM0.data() + 2 * size_t(VOL) * VOL * 4, VOL);
                put(120, 0, VOL, VOL, volM0.data() + 1 * size_t(VOL) * VOL * 4, VOL);
                put(128, 0, VOL / 2, VOL / 2, volM1.data() + 1 * size_t(VOL / 2) * (VOL / 2) * 4, VOL / 2);
                put(132, 0, VOL / 2, VOL / 2, volM1.data(), VOL / 2);
                put(136, 0, BGRA, BGRA, bgraM.data(), BGRA);
                putR(144, 0, BC, BC, bcM0.data());
                putR(156, 0, BC / 2, BC / 2, bcM1.data());
                put(0, 32, SIDE, SIDE, targetM.data(), SIDE);
                put(16, 32, SIDE, SIDE, oldData.data(), SIDE);
                put(32, 32, SIDE, SIDE, newData.data(), SIDE);
                Array<uint8_t> s;
                streamPattern(frame, s);
                put(48, 32, STREAM_W, STREAM_H, s.data(), STREAM_W);
                uint8_t c[4];
                gmColor(frame, c);
                const uint32_t gmX[GM_MIPS] = { 80, 96, 104, 108, 110 };
                for (uint32_t m = 0; m < GM_MIPS; ++m) {
                    const uint32_t side = SIDE >> m;
                    for (uint32_t y = 0; y < side; ++y) {
                        for (uint32_t x = 0; x < side; ++x) { std::memcpy(want.data() + (size_t(32 + y) * W + gmX[m] + x) * 4, c, 4); }
                    }
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t bad = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const uint8_t* g = px + size_t(y) * r.rowBytes + size_t(x) * 4;
                        const uint8_t* e = want.data() + (size_t(y) * W + x) * 4;
                        const int tol = (y >= 32 && y < 48 && x >= 80 && x < 112) ? 1 : 0;   // gm 밉(박스 평균의 반올림)
                        bool ok = true;
                        for (int k = 0; k < 4; ++k) {
                            const int dlt = int(g[k]) - int(e[k]);
                            ok = ok && dlt <= tol && dlt >= -tol;
                        }
                        if (!ok) {
                            if (bad < 8) { YR_LOG("[texupdate] (%u, %u): %u %u %u %u want %u %u %u %u\n", x, y, g[0], g[1], g[2], g[3], e[0], e[1], e[2], e[3]); }
                            ++bad;
                        }
                    }
                }
                YR_LOG("[texupdate] frame %u: bad %u of %u, refusals %s, updates %s\n", frame, bad, W * H, refusalsOk ? "ok" : "WRONG",
                       staticOk && frameOk ? "ok" : "WRONG");
                return bad == 0 && refusalsOk && staticOk && frameOk;
            }

        private:
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                void record(RenderPass& pass) override {
                    const float push[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.push = push;
                    d.pushSize = sizeof(push);
                    d.count = 3;
                    pass.record(d);
                }
            };

            /// order 를 타깃에 옮김. before 가 있으면 기록 콜백에서 먼저 부름(snapB — order·target 갱신).
            struct CopyRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                const ShaderResourceSet* set = nullptr;
                TexUpdateBlock* before = nullptr;
                void record(RenderPass& pass) override {
                    if (before) { before->updateInRecording(); }
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.sets[0] = set;
                    d.count = 3;
                    pass.record(d);
                }
            };

            struct MipRecorder final : TransferRecorder {
                const Texture* texture = nullptr;
                void record(TransferPass& pass) override { pass.generateMips(*texture); }
            };

            void updateInRecording() {
                const bool a = order.updateRegion(newData.data(), 0, 0, 0, 0, SIDE, SIDE);
                const bool b = targetTex.updateRegion(qData.data(), 0, 0, 0, 0, 8, 8);
                if (!a || !b) {
                    YR_LOG("[texupdate] update while recording refused (%d %d)\n", int(a), int(b));
                    frameOk = false;
                }
            }

            bool makeTextures() {
                uint32_t seed = 0x2545f491u;
                TextureCreationOptions to;
                to.updatable = true;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = PLAIN;
                to.mipLevels = 2;
                plain = Graphics::createTexture(to);   // data 없음 → 0
                plainM0.resize(size_t(PLAIN) * PLAIN * 4, uint8_t(0));
                plainM1.resize(size_t(SIDE) * SIDE * 4, uint8_t(0));

                to.type = TextureType::TEXTURE_2D_ARRAY;
                to.width = to.height = SIDE;
                to.mipLevels = 1;
                to.arrayLayers = ARR_LAYERS;
                randomBytes(arrM, size_t(SIDE) * SIDE * 4 * ARR_LAYERS, &seed);
                to.data = arrM.data();
                arr = Graphics::createTexture(to);

                to.type = TextureType::CUBE;
                to.arrayLayers = 1;
                randomBytes(cubeM, size_t(SIDE) * SIDE * 4 * 6, &seed);
                to.data = cubeM.data();
                cube = Graphics::createTexture(to);

                to.type = TextureType::TEXTURE_3D;
                to.width = to.height = VOL;
                to.depth = VOL_D;
                to.mipLevels = 2;
                randomBytes(volM0, size_t(VOL) * VOL * VOL_D * 4, &seed);
                randomBytes(volM1, size_t(VOL / 2) * (VOL / 2) * (VOL_D / 2) * 4, &seed);
                Array<uint8_t> volData;
                volData.resize(volM0.size() + volM1.size());
                std::memcpy(volData.data(), volM0.data(), volM0.size());
                std::memcpy(volData.data() + volM0.size(), volM1.data(), volM1.size());
                to.data = volData.data();
                vol = Graphics::createTexture(to);

                to.type = TextureType::TEXTURE_2D;
                to.depth = 1;
                to.mipLevels = 1;
                to.width = to.height = BGRA;
                to.format = TextureFormat::BGRA8_UNORM;
                Array<uint8_t> bgraData;
                randomBytes(bgraData, size_t(BGRA) * BGRA * 4, &seed);
                to.data = bgraData.data();
                bgra = Graphics::createTexture(to);
                bgraM.resize(bgraData.size());
                for (size_t i = 0; i < bgraData.size(); i += 4) {
                    bgraM[i] = bgraData[i + 2];
                    bgraM[i + 1] = bgraData[i + 1];
                    bgraM[i + 2] = bgraData[i];
                    bgraM[i + 3] = bgraData[i + 3];
                }

                // bc: 블록(4x4)마다 한 값. 밉 0 은 3x3 블록, 밉 1(6x6)은 2x2 블록(끝은 조각)
                bc4 = Graphics::supportsFormat(TextureFormat::BC4_UNORM, FormatUsage::SAMPLED);
                to.format = bc4 ? TextureFormat::BC4_UNORM : TextureFormat::R8_UNORM;
                to.width = to.height = BC;
                to.mipLevels = 2;
                for (uint32_t i = 0; i < 9; ++i) { bcBlocks0[i] = uint8_t(nextRandom(&seed) >> 24); }
                for (uint32_t i = 0; i < 4; ++i) { bcBlocks1[i] = uint8_t(nextRandom(&seed) >> 24); }
                bcM0.resize(size_t(BC) * BC);
                bcM1.resize(size_t(BC / 2) * (BC / 2));
                for (uint32_t y = 0; y < BC; ++y) for (uint32_t x = 0; x < BC; ++x) { bcM0[size_t(y) * BC + x] = bcBlocks0[(y / 4) * 3 + x / 4]; }
                for (uint32_t y = 0; y < BC / 2; ++y) for (uint32_t x = 0; x < BC / 2; ++x) { bcM1[size_t(y) * (BC / 2) + x] = bcBlocks1[(y / 4) * 2 + x / 4]; }
                Array<uint8_t> bcData;
                if (bc4) {
                    bcData.resize((9 + 4) * 8, uint8_t(0));
                    for (uint32_t i = 0; i < 13; ++i) { bcData[i * 8] = bcData[i * 8 + 1] = i < 9 ? bcBlocks0[i] : bcBlocks1[i - 9]; }
                }
                else {
                    bcData.resize(bcM0.size() + bcM1.size());
                    std::memcpy(bcData.data(), bcM0.data(), bcM0.size());
                    std::memcpy(bcData.data() + bcM0.size(), bcM1.data(), bcM1.size());
                }
                to.data = bcData.data();
                bc = Graphics::createTexture(to);

                // 패스 타깃 셋(data 없음), 순서·스트림·밉 생성
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = SIDE;
                to.mipLevels = 1;
                to.data = nullptr;
                to.renderTarget = true;
                targetTex = Graphics::createTexture(to);
                to.updatable = false;
                snapA = Graphics::createTexture(to);
                snapB = Graphics::createTexture(to);
                to.renderTarget = false;
                to.updatable = true;
                order = Graphics::createTexture(to);
                to.width = STREAM_W;
                to.height = STREAM_H;
                stream = Graphics::createTexture(to);
                to.width = to.height = SIDE;
                to.mipLevels = GM_MIPS;
                to.generateMips = true;
                gm = Graphics::createTexture(to);

                randomBytes(oldData, size_t(SIDE) * SIDE * 4, &seed);
                randomBytes(newData, size_t(SIDE) * SIDE * 4, &seed);
                randomBytes(qData, size_t(8) * 8 * 4, &seed);
                targetM.resize(size_t(SIDE) * SIDE * 4);
                for (uint32_t y = 0; y < SIDE; ++y) {
                    for (uint32_t x = 0; x < SIDE; ++x) {
                        uint8_t* o = targetM.data() + (size_t(y) * SIDE + x) * 4;
                        o[0] = 40;
                        o[1] = uint8_t(8 * x);
                        o[2] = uint8_t(8 * y);
                        o[3] = 255;
                    }
                }
                applyRegion(targetM, SIDE, 4, 0, 0, 8, 8, qData.data(), 8 * 4);
                if (!plain || !arr || !cube || !vol || !bgra || !bc || !targetTex || !snapA || !snapB || !order || !stream || !gm) {
                    YR_LOG("[texupdate] textures %d %d %d %d %d %d %d %d %d %d %d %d (result %u reason %u)\n", int(bool(plain)), int(bool(arr)), int(bool(cube)),
                           int(bool(vol)), int(bool(bgra)), int(bool(bc)), int(bool(targetTex)), int(bool(snapA)), int(bool(snapB)), int(bool(order)),
                           int(bool(stream)), int(bool(gm)), unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                return true;
            }

            /// 노드 다섯: fill → snapA → snapB → mips → 찍기.
            bool makeNodes(PassGraph& target) {
                RenderPassCreationOptions o;
                o.width = o.height = SIDE;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].texture = targetTex;
                RenderPass fillPass = Graphics::createRenderPass(o);
                o.color[0].texture = snapA;
                RenderPass passA = Graphics::createRenderPass(o);
                o.color[0].texture = snapB;
                RenderPass passB = Graphics::createRenderPass(o);
                if (!fillPass || !passA || !passB) {
                    YR_LOG("[texupdate] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                sa.addressU = sa.addressV = sa.addressW = AddressMode::CLAMP_TO_EDGE;
                pointSampler = Graphics::createSampler(sa);
                PipelineCreationOptions p;
                p.vertexShader = &vert;
                p.cullMode = Culling::NONE;
                p.targets = fillPass.targetLayout();
                p.fragmentShader = &fillFrag;
                fillPipe = Graphics::createPipeline(p);
                p.fragmentShader = &copyFrag;
                copyPipe = Graphics::createPipeline(p);
                p.fragmentShader = &showFrag;
                p.targets = target.getPass().targetLayout();
                show = Graphics::createPipeline(p);
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.set = 0;
                s.samplers = ss;
                s.samplerCount = 1;
                const Texture* copyTs[1] = { &order };
                s.shader = &copyFrag;
                s.textures = copyTs;
                s.textureCount = 1;
                copySet = copyPipe && pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                const Texture* showTs[11] = { &plain, &arr, &cube, &vol, &bgra, &bc, &targetTex, &snapA, &snapB, &stream, &gm };
                s.shader = &showFrag;
                s.textures = showTs;
                s.textureCount = 11;
                showSet = show && pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!fillPipe || !copySet || !showSet) {
                    YR_LOG("[texupdate] pipelines/sets (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                fill.pipeline = &fillPipe;
                copyA.pipeline = copyB.pipeline = &copyPipe;
                copyA.set = copyB.set = &copySet;
                copyB.before = this;
                mip.texture = &gm;
                fillNode.reset(new PassGraph(fillPass, &fill));
                nodeA.reset(new PassGraph(passA, &copyA));
                nodeB.reset(new PassGraph(passB, &copyB));
                mipNode.setRecorder(&mip);
                nodeA->setPredecessor(0, fillNode.get());
                nodeB->setPredecessor(0, nodeA.get());
                mipNode.setPredecessor(0, nodeB.get());
                target.setPredecessor(0, &mipNode);
                target.setRecorder(this);
                return true;
            }

            /// setup 의 갱신(노드 밖). 모형에도 같이.
            void uploadStatic() {
                uint32_t seed = 0x7f4a7c15u;
                bool ok = true;
                Array<uint8_t> a;
                // plain 밉 0: (4, 4, 8x8) 빈틈 없음
                randomBytes(a, size_t(8) * 8 * 4, &seed);
                ok = plain.updateRegion(a.data(), 0, 0, 4, 4, 8, 8) && ok;
                applyRegion(plainM0, PLAIN, 4, 4, 4, 8, 8, a.data(), 8 * 4);
                // plain 밉 0: (16, 20, 12x6) 행 간격 68(행 끝 20 바이트는 쓰레기)
                randomBytes(a, size_t(68) * 6, &seed);
                ok = plain.updateRegion(a.data(), 0, 0, 16, 20, 12, 6, 68) && ok;
                applyRegion(plainM0, PLAIN, 4, 16, 20, 12, 6, a.data(), 68);
                // plain 밉 0: 오른쪽 끝 두 열 (30, 0, 2x32)
                randomBytes(a, size_t(2) * 32 * 4, &seed);
                ok = plain.updateRegion(a.data(), 0, 0, 30, 0, 2, 32) && ok;
                applyRegion(plainM0, PLAIN, 4, 30, 0, 2, 32, a.data(), 2 * 4);
                // plain 밉 1: (2, 3, 5x4)
                randomBytes(a, size_t(5) * 4 * 4, &seed);
                ok = plain.updateRegion(a.data(), 0, 1, 2, 3, 5, 4) && ok;
                applyRegion(plainM1, SIDE, 4, 2, 3, 5, 4, a.data(), 5 * 4);
                // arr 층 2 아래 반 (0, 8, 16x8)
                const size_t slice = size_t(SIDE) * SIDE * 4;
                randomBytes(a, size_t(SIDE) * 8 * 4, &seed);
                ok = arr.updateRegion(a.data(), 2, 0, 0, 8, SIDE, 8) && ok;
                {
                    Array<uint8_t> layer2(arrM.data() + 2 * slice, slice);
                    applyRegion(layer2, SIDE, 4, 0, 8, SIDE, 8, a.data(), SIDE * 4);
                    std::memcpy(arrM.data() + 2 * slice, layer2.data(), slice);
                }
                // cube 면 3 (4, 0, 8x16)
                randomBytes(a, size_t(8) * SIDE * 4, &seed);
                ok = cube.updateRegion(a.data(), 3, 0, 4, 0, 8, SIDE) && ok;
                {
                    Array<uint8_t> face(cubeM.data() + 3 * slice, slice);
                    applyRegion(face, SIDE, 4, 4, 0, 8, SIDE, a.data(), 8 * 4);
                    std::memcpy(cubeM.data() + 3 * slice, face.data(), slice);
                }
                // vol 밉 0 z 2 (1, 1, 6x6), 밉 1 z 1 (0, 0, 4x2)
                randomBytes(a, size_t(6) * 6 * 4, &seed);
                ok = vol.updateRegion(a.data(), 2, 0, 1, 1, 6, 6) && ok;
                {
                    const size_t vs = size_t(VOL) * VOL * 4;
                    Array<uint8_t> z(volM0.data() + 2 * vs, vs);
                    applyRegion(z, VOL, 4, 1, 1, 6, 6, a.data(), 6 * 4);
                    std::memcpy(volM0.data() + 2 * vs, z.data(), vs);
                }
                randomBytes(a, size_t(4) * 2 * 4, &seed);
                ok = vol.updateRegion(a.data(), 1, 1, 0, 0, 4, 2) && ok;
                {
                    const size_t vs = size_t(VOL / 2) * (VOL / 2) * 4;
                    Array<uint8_t> z(volM1.data() + vs, vs);
                    applyRegion(z, VOL / 2, 4, 0, 0, 4, 2, a.data(), 4 * 4);
                    std::memcpy(volM1.data() + vs, z.data(), vs);
                }
                // bgra (2, 2, 4x4) — 원본은 BGRA 순서, 모형은 RGBA
                randomBytes(a, size_t(4) * 4 * 4, &seed);
                ok = bgra.updateRegion(a.data(), 0, 0, 2, 2, 4, 4) && ok;
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint8_t* s = a.data() + (size_t(y) * 4 + x) * 4;
                        uint8_t* o = bgraM.data() + (size_t(2 + y) * BGRA + 2 + x) * 4;
                        o[0] = s[2];
                        o[1] = s[1];
                        o[2] = s[0];
                        o[3] = s[3];
                    }
                }
                // bc 밉 0 (4, 8, 8x4) = 블록 둘, 밉 1 (4, 4, 2x2) = 끝 조각 블록 하나
                const uint8_t v0 = uint8_t(nextRandom(&seed) >> 24), v1 = uint8_t(nextRandom(&seed) >> 24), v2 = uint8_t(nextRandom(&seed) >> 24);
                if (bc4) {
                    uint8_t blocks[16] = { v0, v0, 0, 0, 0, 0, 0, 0, v1, v1, 0, 0, 0, 0, 0, 0 };
                    ok = bc.updateRegion(blocks, 0, 0, 4, 8, 8, 4) && ok;
                    uint8_t edge[8] = { v2, v2, 0, 0, 0, 0, 0, 0 };
                    ok = bc.updateRegion(edge, 0, 1, 4, 4, 2, 2) && ok;
                }
                else {
                    uint8_t r[32];
                    for (uint32_t i = 0; i < 32; ++i) { r[i] = (i % 8) < 4 ? v0 : v1; }
                    ok = bc.updateRegion(r, 0, 0, 4, 8, 8, 4) && ok;
                    uint8_t e[4] = { v2, v2, v2, v2 };
                    ok = bc.updateRegion(e, 0, 1, 4, 4, 2, 2) && ok;
                }
                for (uint32_t y = 8; y < 12; ++y) for (uint32_t x = 4; x < 12; ++x) { bcM0[size_t(y) * BC + x] = x < 8 ? v0 : v1; }
                for (uint32_t y = 4; y < 6; ++y) for (uint32_t x = 4; x < 6; ++x) { bcM1[size_t(y) * (BC / 2) + x] = v2; }
                staticOk = ok;
            }

            /// 거절은 모두 내용을 바꾸지 않아야 함(검사 그림에 드러남 — 쓰레기 원본을 줌).
            void checkRefusals() {
                uint8_t junk[64 * 64 * 4];
                for (size_t i = 0; i < sizeof(junk); ++i) { junk[i] = uint8_t(0xA5 ^ i); }
                bool ok = true;
                int which = 0;
                auto no = [&](bool r) {
                    ++which;
                    if (r) { YR_LOG("[texupdate] refusal %d was accepted\n", which); }
                    ok = ok && !r;
                };
                // 1 갱신 불가(snapA 는 updatable 아님)
                no(snapA.updateRegion(junk, 0, 0, 0, 0, 4, 4));
                // 2 밉 범위 밖 3 2D 의 층 1 4 넘침 5 width 0 6 data nullptr 7 rowBytes 부족 8 height 넘침
                no(plain.updateRegion(junk, 0, 2, 0, 0, 1, 1));
                no(plain.updateRegion(junk, 1, 0, 0, 0, 4, 4));
                no(plain.updateRegion(junk, 0, 0, 30, 0, 4, 1));
                no(plain.updateRegion(junk, 0, 0, 0, 0, 0, 4));
                no(plain.updateRegion(nullptr, 0, 0, 0, 0, 4, 4));
                no(plain.updateRegion(junk, 0, 0, 0, 0, 2, 2, 4));
                no(plain.updateRegion(junk, 0, 1, 0, 10, 4, 7));
                // 9 배열 층 3(층 3 개) 10 큐브 면 6
                no(arr.updateRegion(junk, ARR_LAYERS, 0, 0, 0, 4, 4));
                no(cube.updateRegion(junk, 6, 0, 0, 0, 4, 4));
                // 11 3D 밉 0 z 4 12 밉 1 z 2(밉 1 깊이 2)
                no(vol.updateRegion(junk, VOL_D, 0, 0, 0, 4, 4));
                no(vol.updateRegion(junk, 2, 1, 0, 0, 2, 2));
                // 13~15 압축 정렬 어긋남(BC4 일 때): x 2, width 6(밉 끝 아님), height 2(밉 끝 아님)
                if (bc4) {
                    no(bc.updateRegion(junk, 0, 0, 2, 0, 4, 4));
                    no(bc.updateRegion(junk, 0, 0, 0, 0, 6, 4));
                    no(bc.updateRegion(junk, 0, 0, 0, 0, 4, 2));
                }
                // 깊이 + updatable: 패스 타깃이든 아니든 UNSUPPORTED, DEPTH_TEXTURE
                TextureCreationOptions to;
                to.format = TextureFormat::D32_FLOAT;
                to.width = to.height = SIDE;
                to.updatable = true;
                to.renderTarget = true;
                const Texture d1 = Graphics::createTexture(to);
                const bool depthTarget = !d1 && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::DEPTH_TEXTURE;
                to.renderTarget = false;
                const Texture d2 = Graphics::createTexture(to);
                const bool depthPlain = !d2 && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::DEPTH_TEXTURE;
                refusalsOk = ok && depthTarget && depthPlain;
                YR_LOG("[texupdate] refusals: region %d (%d checked), depth target %d, depth %d\n", int(ok), which, int(depthTarget), int(depthPlain));
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool bc4 = false, staticOk = false, frameOk = true, refusalsOk = false;
            ShaderModule vert, fillFrag, copyFrag, showFrag;
            Pipeline fillPipe, copyPipe, show;
            Sampler pointSampler;
            ShaderResourceSet copySet, showSet;
            Texture plain, arr, cube, vol, bgra, bc, targetTex, snapA, snapB, order, stream, gm;
            Array<uint8_t> plainM0, plainM1, arrM, cubeM, volM0, volM1, bgraM, bcM0, bcM1, targetM, oldData, newData, qData;
            uint8_t bcBlocks0[9] = {}, bcBlocks1[4] = {};
            FillRecorder fill;
            CopyRecorder copyA, copyB;
            MipRecorder mip;
            UniquePtr<PassGraph> fillNode, nodeA, nodeB;
            TransferGraph mipNode;
        };
    }

    GpuTestBlock* createTexUpdateBlock() { return new TexUpdateBlock; }
}
