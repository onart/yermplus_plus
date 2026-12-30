// deviceeffect 블록(spec-68 FX1, spec-62): 그래픽스 디바이스를 잃었다 되살린 뒤 2D 이펙트·잔상이 앱의 손 없이 잃기 전과 같은 그림을 내는지.
//   y 0~64   코드로 만든 것 일곱(칸 64): 작은 텍스처 | 녹아 사라짐(내장 잡음) | 흐름 지도(내장 잡음) | 흐름 지도 + 녹음 | 잔상(실루엣 + 녹음) | 띠(되풀이 + 녹음) | 무늬(내장 잡음 둘)
//   y 64~    장 부품 Effect2D: 폭발(흐름 플립북·시트 여럿)·연기·타는 카드(녹음)
// 재생기는 멈춰 두고 묶음은 매 tick 갱신합니다(앱이 하듯). 되살린 뒤 애셋 텍스처는 관리자가 나중 tick 에 채우므로 같은 그림이 될 때까지
// 한도 안에서 다시 읽습니다. 그다음 녹음 머티리얼을 새로 만들어 갈아 끼워도 같은 그림이어야 합니다(공유하는 잡음이 살아 있는가).
// 흉내가 없는 빌드(NDEBUG)·백엔드는 notImplemented 로 통과합니다. 틀이 찍는 그림은 지우기만.
#if defined(YR_EFFECT)
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_device_lost.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_stage.h"
#include "../../src/core/yr_stage_record.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/effect/yr_afterimage2d.h"
#include "../../src/effect/yr_effect.h"
#include "../../src/effect/yr_effect_asset.h"
#include "../../src/effect/yr_effect_draw2d.h"
#include "../../src/effect/yr_effect_strip2d.h"
#include "../../src/effect/yr_stage_effect2d.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_sprite_anim.h"
#include "../../src/scene/yr_sprite_sheet.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "effects_pack_yrpack.h"
#include "yr_gputest_stages_yrpack.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t CELL = 64, CASES = 7, TEX = 8, W = 448, H = 256;
        constexpr uint32_t LOSE_AT = 6;        // 틀이 찍기를 끝내고(--frames 3) 그 읽기도 받은 뒤
        constexpr Duration WAIT_LIMIT = Duration::s(5);
        constexpr uint64_t MS = 1000000;
        const char* const KEYS[3] = { "explosion", "puff", "burn" };
        const uint32_t AGES[3] = { 160, 400, 500 };   // ms

        class DeviceEffectBlock final : public GpuTestBlock, public DeviceListener {
        public:
            DeviceEffectBlock() : DeviceListener(0) {}
            ~DeviceEffectBlock() override {
                stage.unload();
                if (node) { view.removeTarget(node.get()); }
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::NOTIFY);
            }

            bool setup(PassGraph& target) override {
                (void)target;
#ifdef NDEBUG
                GpuTest::notImplemented("device loss simulation (debug builds only)");
                step = Step::DONE;
                return true;
#else
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::RECREATE);
                RenderPassCreationOptions ro;
                ro.width = W;
                ro.height = H;
                ro.color[0].format = TextureFormat::RGBA8_UNORM;
                ro.color[0].copySource = true;
                pass = Graphics::createRenderPass(ro);
                if (!pass || !pipe.create()) { return report("pass, pipeline"); }
                copy = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                node = makeUnique<PassGraph>(pass);
                if (!copy || !view.addScene(&scene) || !view.addTarget(node.get(), 0, &pipe.pass(), 1)) { return report("view"); }
                if (!buildCases() || !buildStage()) { return false; }
                alertsBefore = debugAlertCount();
                waitStart = TimePoint::now();
                return true;
#endif
            }

            void onDeviceLost() override { ++lost; }
            void onDeviceRestored() override { ++restored; }

            void update(uint32_t frame) override {
#ifdef NDEBUG
                (void)frame;
#else
                if (step == Step::DONE) { return; }
                const bool fresh = refresh();
                if (TimePoint::now() - waitStart > WAIT_LIMIT) {
                    YR_LOG("[deviceeffect] step %u lost %u restored %u\n", unsigned(step), lost, restored);
                    describe();
                    expect(false, step == Step::AFTER ? "the image is the same as before the loss" : step == Step::REMADE ? "a new dissolve material draws the same" : "the next step arrived in time");
                    step = Step::DONE;
                    return;
                }
                switch (step) {
                    case Step::BEFORE:
                        if (!requested) { draw(&before); }
                        if (frame < LOSE_AT || !captured || before.empty()) { return; }
                        for (uint32_t i = 0; i < CASES + 3; ++i) { expect(drawnIn(i) > 200, "something was drawn in each area"); }
                        if (!detail::simulateDeviceLost()) {
                            GpuTest::notImplemented("device loss simulation");
                            step = Step::DONE;
                            return;
                        }
                        next(Step::RESTORING);
                        return;
                    case Step::RESTORING:
                        if (restored == 0) {   // 앱처럼 계속 그림(d3d12 는 다음 제출에서야 잃은 것을 앎)
                            node->run(uint64_t(Context::frameSN));
                            return;
                        }
                        next(Step::AFTER);
                        return;
                    case Step::AFTER:
                    case Step::REMADE:
                        if (!requested) {
                            if (reads++ == 0) { expect(fresh, "the batches update on the new device"); }
                            draw(&after);
                            return;
                        }
                        if (after.empty()) { return; }
                        requested = false;
                        if (std::memcmp(before.data(), after.data(), before.size()) != 0) {   // 애셋이 아직이면 다시
                            last = after.clone();
                            return;
                        }
                        YR_LOG("[deviceeffect] same after %u reads\n", reads);
                        expect(true, step == Step::AFTER ? "the image is the same as before the loss" : "a new dissolve material draws the same");
                        if (step == Step::REMADE) {
                            expect(lost == 1 && restored == 1, "one loss, one restore");
                            expect(debugAlertCount() == alertsBefore, "no debug alert through the loss");
                            step = Step::DONE;
                            return;
                        }
                        expect(remade.setTexture(&small, &nearest) && remade.create(pipe, surfaceOf(1)), "a dissolve material after the restore");
                        items[1].setMaterial(&remade);
                        next(Step::REMADE);
                        return;
                    case Step::DONE:
                        return;
                }
#endif
            }

            bool check(uint32_t frame, const ReadbackResult& color) override {
                (void)frame;
                (void)color;
                captured = true;
                return true;
            }

            bool busy() const override { return step != Step::DONE; }

            bool passed() const override {
                YR_LOG("[deviceeffect] checks %u, failed %u\n", checks, failed);
                return failed == 0;
            }

        private:
            enum class Step : uint8_t { BEFORE, RESTORING, AFTER, REMADE, DONE };

            void next(Step s) {
                step = s;
                requested = false;
                reads = 0;
                last.clear();
                waitStart = TimePoint::now();
            }

            void expect(bool ok, const char* what) {
                ++checks;
                if (!ok) { ++failed; }
                YR_LOG("[deviceeffect] %s: %s\n", ok ? "ok" : "FAILED", what);
            }

            static bool report(const char* what) {
                YR_LOG("[deviceeffect] %s (result %u)\n", what, unsigned(Graphics::lastResult()));
                return false;
            }

            static EffectSurface2D surfaceOf(uint32_t i) {
                EffectSurface2D s;
                s.dissolve = i == 1 || (i >= 3 && i < 6);
                s.strip = i == 5;
                s.dissolveEdge = 0.1f;
                if (i == 2 || i == 3) {
                    s.flow = EffectFlow::MAP;
                    s.flowStrength = 0.3f;
                }
                s.silhouette = i == 4;
                s.scroll.patternCount = i == 6 ? 2 : 0;
                s.scroll.patterns[0].speed = vec2(40, 0);
                s.scroll.patterns[1].tile = vec2(30, 50);
                s.scroll.distort = 0.2f;
                return s;
            }

            bool buildCases() {
                uint8_t texels[TEX * TEX * 4];
                for (uint32_t i = 0; i < TEX * TEX; ++i) {
                    texels[i * 4] = uint8_t(80 + (i % TEX) * 25);
                    texels[i * 4 + 1] = uint8_t(80 + (i / TEX) * 25);
                    texels[i * 4 + 2] = (i ^ (i >> 3)) & 1 ? 220 : 60;
                    texels[i * 4 + 3] = 255;
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = TEX;   // 256 바이트: 엔진이 되살림
                to.data = texels;
                small = Graphics::createTexture(to);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!small || !nearest) { return report("texture"); }
                for (uint32_t i = 0; i < CASES; ++i) {
                    EffectBuilder b;
                    EffectEmitterDesc d;
                    d.center = vec3(float(CELL * i) + 32.0f, 32, 0);
                    d.life = 10.0f;
                    d.size = i == 4 ? 1.0f : 56.0f;   // 잔상의 크기는 배율
                    if (i == 5) {   // 60 px 를 가는 띠
                        d.center.x -= 30.0f;
                        d.size = 30.0f;
                        d.perDistance = 0.2f;
                        d.strip = true;
                    }
                    const uint32_t e = b.emitter(d);
                    b.burst(e, 0, 1);
                    const EffectSurface2D surface = surfaceOf(i);
                    if (surface.dissolve) { b.dissolveOverLife(e, 0.4f); }
                    if (b.build(&effects[i]) != EffectBuilder::Result::OK) { return report("effect"); }
                    players[i].setEffect(&effects[i]);
                    if (!players[i].play(i + 1)) { return report("play"); }
                    if (i == 5) {
                        players[i].update(0);
                        players[i].setPosition(vec3(55, 0, 0));
                    }
                    players[i].update(130 * MS);
                    if (i == 5) {
                        if (!stripMaterial.setTexture(&small, &nearest) || !stripMaterial.create(pipe, surface)) { return report("strip material"); }
                        stripItem.setMaterial(&stripMaterial);
                        continue;
                    }
                    if (i == 4) {
                        AfterimageDraw2D draw;
                        draw.surface = surface;
                        AfterimageLook2D look;
                        look.texture = small;
                        look.sampler = nearest;
                        look.sprite.size = vec2(56, 56);
                        look.sprite.pivot = vec2(0.5f, 0.5f);
                        look.sprite.color = 0xFF40C0FFu;
                        if (!afterimage.create(pipe, scene, draw) || !afterimage.setLook(look)) { return report("afterimage"); }
                        continue;
                    }
                    if (!materials[i].setTexture(&small, &nearest) || !materials[i].create(pipe, surface)) { return report("material"); }
                    items[i].setMaterial(&materials[i]);
                }
                if (!refresh()) { return report("batches"); }
                for (uint32_t i : { 0, 1, 2, 3, 6 }) { if (!scene.add(&items[i])) { return report("item"); } }
                if (!scene.add(&stripItem)) { return report("item"); }
                return true;
            }

            bool buildStage() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached && (!attachAssetPack(effects_pack_yrpack, effects_pack_yrpack_size) || !attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size))) { return report("pack"); }
                attached = true;
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                assets = makeUnique<AssetManager>(0u);
#else
                assets = makeUnique<AssetManager>(1u);
#endif
                assets->setDeviceLostMode(AssetDeviceLostMode::RELOAD);
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<SpriteSheet>();
                assets->addLoader<SpriteAnimation>();
                assets->addLoader<EffectAsset>();
                context = makeUnique<StageScene2DContext>(&scene, &pipe);
                effectContext = makeUnique<StageEffect2DContext>(*context);
                if (!context->registerParts(registry) || !effectContext->registerParts(registry)) { return report("registerParts"); }
                if (!stage.loadSync(*assets, "stages/deviceeffect.yrstage", registry) || stage.failures() != 0) { return report("stage"); }
                for (uint32_t i = 0; i < 3; ++i) {
                    const Entity e = stage.find(StageKey(KEYS[i]));
                    const auto part = e.getComponent<StageEffect2D>();
                    if (!part) { return report(KEYS[i]); }
                    for (uint32_t ms = 0; ms < AGES[i]; ms += 20) { part->update(size_t(20 * MS), e); }
                    part->player().pause();
                }
                return true;
            }

            /// 앱이 매 tick 하는 것처럼 묶음을 갱신(장 부품은 스스로 함).
            bool refresh() {
                bool ok = afterimage.update(players[4], 0);
                EffectStripDraw2D sd;
                sd.tile = 24.0f;
                ok = strip.update(players[5], 0, sd) && ok;
                strip.apply(&stripItem);
                for (uint32_t i : { 0, 1, 2, 3, 6 }) {
                    EffectDraw2D draw;
                    draw.flowPeriodNs = 400 * MS;
                    draw.scroll = i == 6;
                    draw.scrollRate = surfaceOf(i).scroll.rate();
                    ok = batches[i].update(players[i], 0, draw) && ok;
                    batches[i].apply(&items[i]);
                }
                return ok;
            }

            /// 코드 칸 일곱, 장 부품 셋.
            static uint32_t areaOf(uint32_t x, uint32_t y) { return y < CELL ? yr::min(x / CELL, CASES - 1) : CASES + (x < 150 ? 0u : x < 264 ? 1u : 2u); }

            uint32_t drawnIn(uint32_t area) const {
                uint32_t n = 0;
                for (uint32_t i = 0; i < W * H; ++i) {
                    if (areaOf(i % W, i / W) == area && (before[i * 4] | before[i * 4 + 1] | before[i * 4 + 2])) { ++n; }
                }
                return n;
            }

            void describe() const {
                if (before.empty() || last.size() != before.size()) { return; }
                uint32_t off[CASES + 3] = {};
                for (uint32_t i = 0; i < W * H; ++i) { if (std::memcmp(&before[i * 4], &last[i * 4], 4)) { ++off[areaOf(i % W, i / W)]; } }
                for (uint32_t i = 0; i < CASES + 3; ++i) { YR_LOG("[deviceeffect] area %u: %u of %u pixels differ\n", i, off[i], drawnIn(i)); }
            }

            void draw(Array<uint8_t>* out) {
                requested = true;
                reading = out;
                out->clear();
                node->copyColorAfter(0, copy);
                node->run(uint64_t(Context::frameSN));
                Graphics::readback(copy, &DeviceEffectBlock::onRead, this);
            }

            static void onRead(const ReadbackResult& r, void* user) {
                auto self = static_cast<DeviceEffectBlock*>(user);
                if (r.result != GfxResult::OK || r.size != W * H * 4) {
                    YR_LOG("[deviceeffect] read: result %u size %u\n", unsigned(r.result), unsigned(r.size));
                    self->expect(false, "reading the image");
                    self->step = Step::DONE;
                    return;
                }
                self->reading->resize(W * H * 4);
                std::memcpy(self->reading->data(), r.data, W * H * 4);
            }

            RenderPass pass;
            CopyTarget copy;
            UniquePtr<PassGraph> node;
            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            Texture small;
            Sampler nearest;
            Effect effects[CASES];
            EffectPlayer players[CASES];
            EffectMaterial2D materials[CASES], remade;
            EffectBatch2D batches[CASES];
            RenderItem2D<> items[CASES];   // 4·5 는 쓰지 않음(잔상·띠)
            Afterimage2D afterimage;
            EffectMaterial2D stripMaterial;
            EffectStripBatch2D strip;
            RenderItem2D<> stripItem;
            UniquePtr<AssetManager> assets;
            UniquePtr<StageScene2DContext> context;
            UniquePtr<StageEffect2DContext> effectContext;
            StageRegistry registry;
            Stage stage;
            Array<uint8_t> before, after, last;   // last: 앞의 다른 그림(실패를 설명)
            Array<uint8_t>* reading = nullptr;
            Step step = Step::BEFORE;
            TimePoint waitStart;
            uint32_t lost = 0, restored = 0, checks = 0, failed = 0;
            uint32_t alertsBefore = 0, reads = 0;
            bool requested = false, captured = false;
        };
    }

    GpuTestBlock* createDeviceEffectBlock() { return new DeviceEffectBlock(); }
}
#endif // YR_EFFECT
