// background 블록(spec-62 E30): 앱이 화면 뒤에 있는 동안에도 그래픽스 호출이 그대로 되는지 봅니다(android). 뒤로 보내고 다시 부르는 것은
// 밖에서 합니다: scripts/gputest_background.sh(HOME 키 → am start). 화면 노드도 둡니다(돌아온 뒤 표면이 다시 붙는지).
//   한 판  그 자리에서 텍스처 둘(만들 때 데이터, updateRegion)·타깃·세트를 만들고, 텍스처를 타깃에 texupdate_copy.frag 로 1:1 로 옮겨
//          읽기 — 올린 바이트와 같아야 함
//   차례   FRONT 보이는 동안 한 판 → HIDDEN 가려진 첫 tick 에 한 판, 곧이어 한 판(앞서 만든 텍스처도 다시 그림) → RETURNED 다시 보이고
//          화면이 READY 가 된 뒤 가려진 동안 만든 텍스처를 다시 그리고, 새로 한 판
// 틀이 찍는 그림은 지우기만 합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "subpass_full_vert_yrsh.h"
#include "texupdate_copy_frag_yrsh.h"

#include <cstdint>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t SIDE = 16, TEXTURES = 2;
        constexpr Duration WAIT_LIMIT = Duration::s(15);   // 틀의 한도(20초)보다 먼저

        class BackgroundBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                (void)target;
#ifndef __ANDROID__
                GpuTest::notImplemented("sending the app to the background");
                step = Step::DONE;
                return true;
#else
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions co{ texupdate_copy_frag_yrsh, texupdate_copy_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                copyFrag = Graphics::createShaderModule(co);
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                sampler = Graphics::createSampler(sa);
                screen.reset(new PresentGraph(Window::getMainWindow()));
                waitStart = TimePoint::now();
                return vert && copyFrag && sampler;
#endif
            }

            void update(uint32_t) override {
                if (step == Step::DONE) { return; }
                if (TimePoint::now() - waitStart > WAIT_LIMIT) {
                    YR_LOG("[background] step %u runs %u pending %u hidden %u\n", unsigned(step), runs, pending, unsigned(Window::getMainWindow().isHidden()));
                    expect(false, pending ? "the readbacks arrived in time" : "the app went to the background and came back in time");
                    step = Step::DONE;
                    return;
                }
                if (pending != 0) { return; }
                const bool hidden = Window::getMainWindow().isHidden();
                switch (step) {
                    case Step::FRONT:
                        if (hidden || screen->surfaceStatus() != SurfaceStatus::READY) { return; }
                        if (runs == 0) { fresh(); return; }
                        next(Step::HIDDEN);
                        YR_LOG("[background] waiting for the background\n");
                        return;
                    case Step::HIDDEN:
                        if (runs < 2 && !hidden) {
                            if (runs != 0) { expect(false, "the app stays in the background"); }
                            return;
                        }
                        if (runs == 0) { fresh(); return; }
                        if (runs == 1) {
                            draw(0);
                            fresh();
                            return;
                        }
                        next(Step::RETURNED);
                        YR_LOG("[background] waiting for the return\n");
                        return;
                    case Step::RETURNED:
                        if (hidden || screen->surfaceStatus() != SurfaceStatus::READY) { return; }
                        if (runs == 0) {
                            draw(0);
                            fresh();
                            return;
                        }
                        step = Step::DONE;
                        return;
                    case Step::DONE:
                        return;
                }
            }

            bool busy() const override { return step != Step::DONE || pending != 0; }
            bool passed() const override {
                YR_LOG("[background] checks %u, failed %u\n", checks, failed);
                return failed == 0;
            }

        private:
            enum class Step : uint32_t { FRONT, HIDDEN, RETURNED, DONE };

            struct Copy final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                ShaderResourceSet set;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.sets[0] = &set;
                    d.count = 3;
                    pass.record(d);
                }
            };
            struct Read {
                BackgroundBlock* self = nullptr;
                const char* what = nullptr;
                uint32_t index = 0;
            };

            void expect(bool ok, const char* what) {
                ++checks;
                if (ok) { return; }
                ++failed;
                YR_LOG("[background] step %u run %u FAILED: %s (result %u)\n", unsigned(step), runs, what, unsigned(Graphics::lastResult()));
            }

            void next(Step s) {
                step = s;
                runs = 0;
                waitStart = TimePoint::now();
            }

            /// 텍스처 둘을 새로 만들어 그리고 읽음.
            void fresh() {
                ++runs;
                for (uint32_t t = 0; t < TEXTURES; ++t) {
                    bytes[t].resize(size_t(SIDE) * SIDE * 4);
                    for (uint8_t& b : bytes[t]) {
                        seed = seed * 1664525u + 1013904223u;
                        b = uint8_t(seed >> 24);
                    }
                    TextureCreationOptions o;
                    o.width = o.height = SIDE;
                    o.format = TextureFormat::RGBA8_UNORM;
                    o.updatable = t == 1;
                    if (t == 0) { o.data = bytes[0].data(); }
                    textures[t] = Graphics::createTexture(o);
                    expect(bool(textures[t]), "createTexture");
                    if (t == 1) { expect(textures[1].updateRegion(bytes[1].data(), 0, 0, 0, 0, SIDE, SIDE), "Texture::updateRegion"); }
                    draw(t, "a texture made now has its bytes");
                }
            }

            /// 앞서 만든 텍스처를 새 타깃에 옮겨 읽음.
            void draw(uint32_t t, const char* what = "a texture made before still has its bytes") {
                RenderPassCreationOptions po;
                po.width = po.height = SIDE;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].copySource = true;
                const RenderPass pass = Graphics::createRenderPass(po);
                const CopyTarget image = pass ? Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER) : CopyTarget();
                PipelineCreationOptions p;
                p.vertexShader = &vert;
                p.fragmentShader = &copyFrag;
                p.cullMode = Culling::NONE;
                if (pass) { p.targets = pass.targetLayout(); }
                pipeline = pass ? Graphics::createPipeline(p) : Pipeline();
                const Sampler* ss[1] = { &sampler };
                const Texture* ts[1] = { &textures[t] };
                ShaderResourceSetCreationOptions s;
                s.set = 0;
                s.shader = &copyFrag;
                s.samplers = ss;
                s.samplerCount = 1;
                s.textures = ts;
                s.textureCount = 1;
                Copy copy;
                copy.pipeline = &pipeline;
                copy.set = pipeline && textures[t] ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                const bool made = image && pipeline && copy.set;
                expect(made, "the pass, pipeline and set are created");
                if (!made) { return; }
                PassGraph node(pass, &copy);
                node.copyColorAfter(0, image);
                node.run(uint64_t(Context::frameSN));
                Read* r = new Read{ this, what, uint32_t(expected.size()) };
                expected.pushBack(bytes[t].clone());
                ++pending;
                Graphics::readback(image, &BackgroundBlock::onRead, r);
            }

            static void onRead(const ReadbackResult& r, void* user) {
                const UniquePtr<Read> read(static_cast<Read*>(user));
                BackgroundBlock* self = read->self;
                --self->pending;
                const Array<uint8_t>& want = self->expected[read->index];
                bool same = r.result == GfxResult::OK && r.data && r.width == SIDE && r.height == SIDE;
                self->expect(same, "the image is read");
                for (uint32_t y = 0; same && y < SIDE; ++y) {
                    same = std::memcmp(static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes, want.data() + size_t(y) * SIDE * 4, SIDE * 4) == 0;
                }
                self->expect(same, read->what);
            }

            Step step = Step::FRONT;
            TimePoint waitStart;
            uint32_t runs = 0, pending = 0, checks = 0, failed = 0, seed = 0x51ed270bu;
            Array<uint8_t> bytes[TEXTURES];
            Array<Array<uint8_t>> expected;
            ShaderModule vert, copyFrag;
            Sampler sampler;
            Pipeline pipeline;
            Texture textures[TEXTURES];
            UniquePtr<PresentGraph> screen;
        };
    }

    GpuTestBlock* createBackgroundBlock() { return new BackgroundBlock; }
}
