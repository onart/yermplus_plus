// depthpyramid 블록(spec-09c RT4c): 깊이 피라미드(DepthPyramid)를 CPU 기준과 맞춥니다. 크기 256x144 이상.
//   원본  깊이만 그리는 패스(100x60, D32_FLOAT sampledAfter)가 depthpyramid_fill.frag(머리 참고)로 오른쪽·아래로 줄어드는 기울기 + 작은 잡음을
//         씀 — 칸마다 최소가 오른쪽 아래 끝이라 홀수 축의 덧 텍셀을 빠뜨리면 잡힘(첫 무늬 (7x + 13y) mod 61 은 최솟값이 흔해 돌연변이가 살아남았음).
//         홀수 축(25·3)과 너비 > 높이(높이가 먼저 1 이 됨)를 함께 지나도록 고른 크기입니다(수준 7: 100x60 … 1x1).
//   노드  원본 패스 → DepthPyramid(꼴은 백엔드 능력: STORAGE_TEXTURE 면 MIPS, GLES3·WebGL2 는 ATLAS) → 찍는 패스. 찍는 셰이더는 꼴마다
//         한 판(depthpyramid_show.frag / depthpyramid_show_atlas.frag — 읽는 계약 depth_pyramid.glsl)이라 두 꼴이 같은 그림을 냅니다.
//   그림  depthpyramid_show_main.glsl 머리 참고: 수준 k 를 x = 앞 수준 너비 합부터 늘어놓음, 색 = (깊이, 1, 수준 / 16, 1).
//   검사  모든 수준 텍셀이 CPU 피라미드(가장 먼 = 최소, 홀수 축 마지막 텍셀은 3 칸)와 정확히 같음(값은 반정밀도로 정확), 수준 밖 0,
//         levelCount·levelRect·memorySize. setup 에서 setSource 를 빈 핸들 → 다시 원본으로 불러 놓기·다시 짓기 길도 지납니다.
//   판    환경 YR_DEPTHPYRAMID=nearest 면 DepthPyramidReduce::NEAREST(가장 가까운 = 최대, RT4e) — CPU 피라미드도 최대. 무늬의 칸마다 최대는 왼쪽
//         위라 홀수 축 덧 텍셀 규칙은 이 판에서 잡히지 않습니다(두 판이 같은 셰이더 본문 — FARTHEST 판이 잡음).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "subpass_full_vert_yrsh.h"
#include "depthpyramid_fill_frag_yrsh.h"
#include "depthpyramid_show_frag_yrsh.h"
#include "depthpyramid_show_atlas_frag_yrsh.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr uint32_t SW = 100, SH = 60, LEVELS = 7;

        class DepthPyramidBlock final : public GpuTestBlock, public PassRecorder {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                return o;
            }

            ~DepthPyramidBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W < 256 || H < 144) { YR_LOG("[depthpyramid] size must be at least 256x144\n"); return false; }
                // 원본 깊이 패스
                RenderPassCreationOptions dop;
                dop.width = SW;
                dop.height = SH;
                dop.color[0].format = TextureFormat::NONE;
                dop.depth.format = TextureFormat::D32_FLOAT;
                dop.depth.store = StoreOp::STORE;
                dop.depth.sampledAfter = true;
                RenderPass depthPass = Graphics::createRenderPass(dop);
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ depthpyramid_fill_frag_yrsh, depthpyramid_fill_frag_yrsh_size };
                fill = Graphics::createShaderModule(fo);
                if (!depthPass || !vert || !fill) { YR_LOG("[depthpyramid] depth pass/shaders (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                PipelineCreationOptions fp;
                fp.vertexShader = &vert;
                fp.fragmentShader = &fill;
                fp.cullMode = Culling::NONE;
                fp.depthStencil.depthTest = true;   // GL 은 깊이 시험을 끄면 깊이도 쓰지 않음
                fp.depthStencil.comparison = CompareOp::ALWAYS;
                fp.depthStencil.depthWrite = true;
                fp.targets = depthPass.targetLayout();
                fillPipe = Graphics::createPipeline(fp);
                if (!fillPipe) { YR_LOG("[depthpyramid] fill pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                depthNode.reset(new PassGraph(depthPass, &fillRecorder));
                fillRecorder.pipeline = &fillPipe;
                const Texture source = depthPass.depthTarget();
                // 피라미드: 만들기 → 원본 → 빈 원본(놓기) → 다시 원본(다시 짓기)
                const char* reduceEnv = std::getenv("YR_DEPTHPYRAMID");
                nearest = reduceEnv && std::strcmp(reduceEnv, "nearest") == 0;
                if (reduceEnv && !nearest) { YR_LOG("[depthpyramid] unknown YR_DEPTHPYRAMID=%s\n", reduceEnv); return false; }
                if (!pyramid.create(nearest ? DepthPyramidReduce::NEAREST : DepthPyramidReduce::FARTHEST)) { YR_LOG("[depthpyramid] create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const bool firstOk = pyramid.setSource(source);
                const bool releasedOk = pyramid.setSource(Texture()) && !pyramid.texture() && pyramid.levelCount() == 0;
                const bool againOk = pyramid.setSource(source);
                const bool sameOk = pyramid.setSource(source);   // 같은 크기: 자원 그대로, 세트만
                if (!firstOk || !releasedOk || !againOk || !sameOk) {
                    YR_LOG("[depthpyramid] setSource first %d release %d again %d same %d (result %u reason %u)\n", firstOk, releasedOk, againOk, sameOk,
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                const bool atlas = pyramid.layout() == DepthPyramidLayout::ATLAS;
                YR_LOG("[depthpyramid] layout %s, levels %u, base %ux%u, texture %ux%u, memory %llu bytes\n", atlas ? "ATLAS" : "MIPS", pyramid.levelCount(),
                       pyramid.baseWidth(), pyramid.baseHeight(), pyramid.texture().width(), pyramid.texture().height(), (unsigned long long)pyramid.memorySize());
                for (uint32_t k = 0; k < pyramid.levelCount(); ++k) {
                    const DepthPyramidRect r = pyramid.levelRect(k);
                    YR_LOG("[depthpyramid]   level %u rect (%u, %u) %ux%u\n", k, r.x, r.y, r.width, r.height);
                }
                // 찍는 패스
                ShaderModuleCreationOptions so{ atlas ? depthpyramid_show_atlas_frag_yrsh : depthpyramid_show_frag_yrsh,
                                                atlas ? depthpyramid_show_atlas_frag_yrsh_size : depthpyramid_show_frag_yrsh_size };
                showFrag = Graphics::createShaderModule(so);
                PipelineCreationOptions po;
                po.vertexShader = &vert;
                po.fragmentShader = &showFrag;
                po.cullMode = Culling::NONE;
                po.targets = target.getPass().targetLayout();
                show = showFrag ? Graphics::createPipeline(po) : Pipeline();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = show ? Graphics::createSampler(sa) : Sampler();
                const Texture* ts[1] = { &pyramid.texture() };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &showFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                showSet = pointSampler ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!showSet) { YR_LOG("[depthpyramid] show (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                pyramid.setPredecessor(0, depthNode.get());
                target.setPredecessor(0, &pyramid);
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override {
                const int32_t push[4] = { int32_t(SW), int32_t(SH), int32_t(pyramid.levelCount()), 0 };
                DrawItem d;
                d.pipeline = &show;
                d.sets[0] = &showSet;
                d.push = push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[depthpyramid] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* bytes = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, bytes + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t sg = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return sg ? -v : v;
                };
                // CPU 피라미드(머리말 "검사")
                Array<Array<float>> lv(LEVELS);
                Array<uint32_t> lw(LEVELS), lh(LEVELS);
                lw[0] = SW;
                lh[0] = SH;
                lv[0].resize(SW * SH);
                for (uint32_t y = 0; y < SH; ++y) for (uint32_t x = 0; x < SW; ++x) { lv[0][y * SW + x] = float(((99 - x) + (59 - y)) * 8 + (x * 7 + y * 13) % 7 + 1) / 2048.0f; }
                for (uint32_t k = 1; k < LEVELS; ++k) {
                    const uint32_t pw = lw[k - 1], ph = lh[k - 1], w = (pw > 1u ? pw >> 1 : 1u), h = (ph > 1u ? ph >> 1 : 1u);
                    lw[k] = w;
                    lh[k] = h;
                    lv[k].resize(w * h);
                    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
                        const uint32_t ex = (x == w - 1 && (pw & 1u)) ? 2u : 1u, ey = (y == h - 1 && (ph & 1u)) ? 2u : 1u;
                        float m = nearest ? -1.0f : 2.0f;
                        for (uint32_t dy = 0; dy <= ey; ++dy) for (uint32_t dx = 0; dx <= ex; ++dx) {
                            const uint32_t sx = x * 2 + dx < pw ? x * 2 + dx : pw - 1, sy = y * 2 + dy < ph ? y * 2 + dy : ph - 1;
                            const float t = lv[k - 1][sy * pw + sx];
                            if (nearest ? t > m : t < m) { m = t; }
                        }
                        lv[k][y * w + x] = m;
                    }
                }
                bool metaOk = pyramid.levelCount() == LEVELS && pyramid.baseWidth() == SW && pyramid.baseHeight() == SH;
                for (uint32_t k = 0; k < LEVELS; ++k) {
                    const DepthPyramidRect rc = pyramid.levelRect(k);
                    metaOk = metaOk && rc.width == lw[k] && rc.height == lh[k];
                }
                uint32_t bad = 0, outside = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    uint32_t x0 = 0;
                    for (uint32_t px = 0; px < W; ++px) {
                        int level = -1;
                        x0 = 0;
                        for (uint32_t k = 0; k < LEVELS; ++k) {
                            if (px >= x0 && px < x0 + lw[k]) { level = py < lh[k] ? int(k) : -2; break; }
                            x0 += lw[k];
                        }
                        if (level >= 0) {
                            const float want = lv[level][py * lw[level] + (px - x0)];
                            const float got = value(px, py, 0);
                            if ((got != want || value(px, py, 1) != 1.0f || value(px, py, 2) != float(level) / 16.0f) && bad++ < 6) {
                                YR_LOG("[depthpyramid] level %d texel (%u, %u): got (%g, %g, %g) want %g\n", level, px - x0, py, got, value(px, py, 1), value(px, py, 2), want);
                            }
                        }
                        else if (value(px, py, 0) != 0.0f || value(px, py, 3) != 0.0f) {
                            if (outside++ < 3) { YR_LOG("[depthpyramid] outside pixel (%u, %u) not 0\n", px, py); }
                        }
                    }
                }
                YR_LOG("[depthpyramid] frame %u: level texels wrong %u, outside wrong %u, meta %s (level 6 = %g)\n", frame, bad, outside, metaOk ? "ok" : "WRONG", lv[6][0]);
                return bad == 0 && outside == 0 && metaOk;
            }

        private:
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.count = 3;
                    pass.record(d);
                }
            };

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool nearest = false;   // YR_DEPTHPYRAMID=nearest(머리말 "판")
            ShaderModule vert, fill, showFrag;
            Pipeline fillPipe, show;
            Sampler pointSampler;
            ShaderResourceSet showSet;
            FillRecorder fillRecorder;
            UniquePtr<PassGraph> depthNode;
            DepthPyramid pyramid;
        };
    }

    GpuTestBlock* createDepthPyramidBlock() { return new DepthPyramidBlock; }
}
