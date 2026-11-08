// subpass 블록(spec-06f S7a): 렌더 패스 사슬(서브패스 0 = HDR 장면, 서브패스 1 = 입력 첨부로 읽어 톤 매핑)과 같은 일을 하는 보통 패스 둘을
// 나란히 그리고, 찍는 패스의 왼쪽 절반(사슬 결과)과 오른쪽 절반(보통 결과)이 픽셀까지 같은지 봅니다.
//   엮인 백엔드(supports(SUBPASS) — Vulkan 렌더 패스 하나, GLES3 framebuffer fetch)는 사슬이 타일 안에서 끝나고, 그 밖은 사슬도 폴백
//   (서브패스마다 패스 + 같은 픽셀 텍스처 읽기)이라, 어느 쪽이든 두 절반이 같아야 합니다.
//   사슬의 LDR 첨부는 칸 1 이라 서브패스 1 의 배치에 빈 칸(칸 0 NONE)이 생깁니다(빈 칸 location 확인).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_hdr_frag_yrsh.h"
#include "subpass_tone_frag_yrsh.h"
#include "subpass_tone_tex_frag_yrsh.h"
#include "subpass_blit_frag_yrsh.h"

#include <cstdio>
#include <memory>

namespace yr {
    namespace {
        /// 화면 전체 삼각형 하나(널 메시)를 세트 0·push 와 함께 그립니다.
        class FullscreenRecorder final : public PassRecorder {
        public:
            Pipeline pipeline;
            ShaderResourceSet set;
            int32_t push = 0;
            bool hasPush = false;

            void record(RenderPass& pass) override {
                DrawItem d;
                d.pipeline = &pipeline;
                if(set) { d.sets[0] = &set; }
                d.count = 3;
                if(hasPush) {
                    d.push = &push;
                    d.pushSize = sizeof(push);
                }
                pass.record(d);
            }
        };

        class SubpassBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                const RenderPass& pass = target.getPass();
                W = pass.width();
                H = pass.height();
                if(W < 64 || H < 64 || (W & 1u)) { std::printf("[subpass] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;

                ShaderModule vs = module(subpass_full_vert_yrsh, subpass_full_vert_yrsh_size);
                ShaderModule hdr = module(subpass_hdr_frag_yrsh, subpass_hdr_frag_yrsh_size);
                ShaderModule tone = module(subpass_tone_frag_yrsh, subpass_tone_frag_yrsh_size);
                ShaderModule toneTex = module(subpass_tone_tex_frag_yrsh, subpass_tone_tex_frag_yrsh_size);
                ShaderModule blit = module(subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size);
                if(!vs || !hdr || !tone || !toneTex || !blit) { std::printf("[subpass] shader modules (%u)\n", unsigned(Graphics::lastResult())); return false; }

                // ---- 사슬: 첨부 0 = HDR(사슬 안에서만, 버림), 첨부 1 = LDR(사슬 뒤에 읽음) ----
                RenderPassChainCreationOptions co;
                co.width = half;
                co.height = H;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                co.color[0].store = StoreOp::DISCARD;
                co.color[1].format = TextureFormat::RGBA8_UNORM;
                co.color[1].sampledAfter = true;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0x1;
                co.subpasses[1].colorMask = 0x2;
                co.subpasses[1].inputMask = 0x1;
                chain = Graphics::createRenderPassChain(co);
                if(!chain) { std::printf("[subpass] chain (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                std::printf("[subpass] chain merged %u, supports(SUBPASS) %u\n", unsigned(chain.merged()), unsigned(Graphics::supports(GfxFeature::SUBPASS)));

                if(!pipeline(&chainHdr.pipeline, vs, hdr, chain.pass(0).targetLayout(), "chain HDR")) { return false; }
                if(!pipeline(&chainTone.pipeline, vs, tone, chain.pass(1).targetLayout(), "chain tone")) { return false; }
                ShaderResourceSetCreationOptions inputs;
                inputs.shader = &tone;
                inputs.set = 0;
                inputs.inputChain = &chain;
                inputs.inputSubpass = 1;
                chainTone.set = Graphics::createShaderResourceSet(inputs);
                if(!chainTone.set) { std::printf("[subpass] input set (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                sub0 = std::make_unique<SubpassGraph>(chain, 0, &chainHdr);
                sub1 = std::make_unique<SubpassGraph>(chain, 1, &chainTone);
                sub1->setPredecessor(0, sub0.get());

                // ---- 보통 경로: HDR 패스 → 톤 매핑 패스(텍스처 읽기) ----
                RenderPassCreationOptions ho;
                ho.width = half;
                ho.height = H;
                ho.color[0].format = TextureFormat::RGBA16_FLOAT;
                ho.color[0].sampledAfter = true;
                hdrPass = Graphics::createRenderPass(ho);
                RenderPassCreationOptions lo;
                lo.width = half;
                lo.height = H;
                lo.color[0].format = TextureFormat::RGBA8_UNORM;
                lo.color[0].sampledAfter = true;
                ldrPass = Graphics::createRenderPass(lo);
                if(!hdrPass || !ldrPass) { std::printf("[subpass] plain passes\n"); return false; }
                if(!pipeline(&plainHdr.pipeline, vs, hdr, hdrPass.targetLayout(), "plain HDR")) { return false; }
                if(!pipeline(&plainTone.pipeline, vs, toneTex, ldrPass.targetLayout(), "plain tone")) { return false; }
                const Texture hdrTex = hdrPass.colorTarget(0);
                ShaderResourceSetCreationOptions ts;
                ts.shader = &toneTex;
                ts.set = 0;
                const Texture* hdrList[1] = { &hdrTex };
                ts.textures = hdrList;
                ts.textureCount = 1;
                plainTone.set = Graphics::createShaderResourceSet(ts);
                if(!plainTone.set) { std::printf("[subpass] plain tone set (%u)\n", unsigned(Graphics::lastResult())); return false; }
                plain0 = std::make_unique<PassGraph>(hdrPass, &plainHdr);
                plain1 = std::make_unique<PassGraph>(ldrPass, &plainTone);
                plain1->setPredecessor(0, plain0.get());

                // ---- 찍는 패스: 왼쪽 = 사슬 LDR, 오른쪽 = 보통 LDR ----
                if(!pipeline(&blitter.pipeline, vs, blit, pass.targetLayout(), "blit")) { return false; }
                const Texture results[2] = { chain.colorTarget(1), ldrPass.colorTarget(0) };
                if(!results[0] || !results[1]) { std::printf("[subpass] result textures\n"); return false; }
                const Texture* resultList[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blit;
                bs.set = 0;
                bs.textures = resultList;
                bs.textureCount = 2;
                blitter.set = Graphics::createShaderResourceSet(bs);
                if(!blitter.set) { std::printf("[subpass] blit set (%u)\n", unsigned(Graphics::lastResult())); return false; }
                blitter.push = int32_t(half);
                blitter.hasPush = true;
                target.setRecorder(&blitter);
                target.setPredecessor(0, sub1.get());   // 사슬(0 → 1) 다음 보통 경로(0 → 1): 사슬 서브패스 사이에 다른 노드가 끼지 않음
                target.setPredecessor(1, plain1.get());
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    std::printf("[subpass] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t diff = 0, bright = 0, maxDelta = 0;
                uint32_t firstX = 0, firstY = 0;
                for(uint32_t y = 0; y < H; ++y) {
                    for(uint32_t x = 0; x < half; ++x) {
                        const uint8_t* a = p + (size_t(y) * W + x) * 4;
                        const uint8_t* b = p + (size_t(y) * W + x + half) * 4;
                        bool same = true;
                        for(int c = 0; c < 4; ++c) {
                            const uint32_t d = a[c] > b[c] ? a[c] - b[c] : b[c] - a[c];
                            maxDelta = d > maxDelta ? d : maxDelta;
                            same = same && d == 0;
                        }
                        if(!same && diff++ == 0) { firstX = x; firstY = y; }
                        bright += a[0] > 128 ? 1u : 0u;
                    }
                }
                std::printf("[subpass] frame %u: %u of %u pixels differ (max %u, first %u,%u), bright %u\n", frame, diff, half * H, maxDelta,
                            firstX, firstY, bright);
                // 톤 매핑이 돌았으면 밝은 픽셀(> 128)이 넉넉히 있습니다(HDR 6 배 → c / (1 + c) 가 0.5 를 넘는 쪽이 많음).
                return diff == 0 && bright > half * H / 4;
            }

        private:
            static ShaderModule module(const void* data, size_t size) {
                ShaderModuleCreationOptions o{ data, size };
                return Graphics::createShaderModule(o);
            }

            static bool pipeline(Pipeline* out, const ShaderModule& vs, const ShaderModule& fs, const TargetLayout& targets, const char* what) {
                PipelineCreationOptions p;
                p.vertexShader = &vs;
                p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.targets = targets;
                *out = Graphics::createPipeline(p);
                if(!*out) { std::printf("[subpass] %s pipeline (%u, reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
                return bool(*out);
            }

            uint32_t W = 0, H = 0, half = 0;
            RenderPassChain chain;
            RenderPass hdrPass, ldrPass;
            FullscreenRecorder chainHdr, chainTone, plainHdr, plainTone, blitter;
            std::unique_ptr<SubpassGraph> sub0, sub1;
            std::unique_ptr<PassGraph> plain0, plain1;
        };
    }

    GpuTestBlock* createSubpassBlock() { return new SubpassBlock; }
}
