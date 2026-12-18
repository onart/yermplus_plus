// scissor2d 블록(spec-31 OS3b): 항목별 가위 사각(RenderItem2DBase::setScissorRect)을 그리고 CPU 기준과 모든 픽셀을 비교합니다.
// 스프라이트(흰 텍스처 × 색, SOLID — 가장자리가 정수 픽셀이라 AA 없음)와 타일맵(TileMapRenderer::setScissorRect)을 씁니다.
// 장면(지움 (32, 64, 96, 255)/255, 우선순위 = 차례):
//   S0 (20, 20)–(620, 340) 회색, 가위 없음        S1 같은 사각 빨강, 가위 (100, 50, 200, 120)
//   S2 같은 사각 초록, 가위 (350, 200, 150, 100)     S3 같은 사각 파랑, 가위 (−30, 300, 100, 100) — 화면 밖 부분은 잘림
//   S4 같은 사각 노랑, 가위 넓이 0 — 그리지 않음(건너뜀으로 셈)
//   S5 (500, 40)–(540, 80) 자주, 가위 (100, 50, 200, 120) — 겹치지 않아 건너뜀으로 셈
//   T  타일맵 8×8 칸 × 16 픽셀 (380, 10)–(508, 138) 하늘색, 가위 (400, 30, 40, 40)
// 프레임 1 은 카메라 (0, 0), 프레임 3 은 (30, 20) — 그림은 옮겨 가도 가위 사각은 화면에 그대로.
// 장면은 장 파일 stages/scissor2d.yrstage(spec-53 J2D-6 — 스프라이트마다 노드, 타일맵은 흰 16x16 텍스처 한 칸 타일셋 애셋, 가위는 공통 칸
// scissor)가 놓고, 카메라 이동·수 검사는 블록이 합니다.
// 검사: 모든 픽셀 차 0, 가위로 건너뛴 항목 수(View2D::scissorCulledCount)는 기록한 프레임마다 2(기록 없는 tick 은 0, 2 를 한 번은 봐야 함).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_tile_map.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/scene/yr_material2d_asset.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stages_yrpack.h"

#include "../../src/core/yr_algorithm.h"
#include <cstdio>

namespace yr {
    namespace {
        class Scissor2DBlock final : public GpuTestBlock {
        public:
            static constexpr uint32_t SPRITES = 6;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Scissor2DBlock() override {
                if (target) { view.removeTarget(target); }
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[scissor2d] pipeline\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[scissor2d] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<TileSet>();
                assets->addLoader<TileMap>();
                if (!context.registerParts(registry)) { YR_LOG("[scissor2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/scissor2d.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[scissor2d] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const RenderItem2DBase* items[SPRITES] = {};
                for (uint32_t i = 0; i < SPRITES; ++i) {
                    const char key[3] = { 's', char('0' + i), 0 };
                    const auto x = stage.find(StageKey(key)).getComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>();
                    if (!x || !x->slot) { std::printf("[scissor2d] sprite %u\n", i); return false; }
                    items[i] = &x->slot->item;
                }
                const bool api = items[1]->hasScissorRect() && !items[0]->hasScissorRect() && items[3]->getScissorRect().x == -30 && items[0]->getScissorRect().width == 0;
                const auto t = stage.find(StageKey("t")).getComponent<StageTileMap2D>();
                const bool tileApi = t && t->live && t->renderer->itemCount() > 0 && t->renderer->items()[0].hasScissorRect() && t->renderer->items()[0].getScissorRect().x == 400;
                view.camera.attachTo(&camera);
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[scissor2d] view\n"); return false; }
                std::printf("[scissor2d] api %d, tile api %d\n", int(api), int(tileApi));
                return api && tileApi;
            }

            void update(uint32_t frame) override {
                if (frame >= 2 && frame != lastFrame) {   // 앞 프레임의 기록 결과
                    const uint32_t culled = view.scissorCulledCount();
                    // 기록 없이 지나간 tick(보기 갱신만)이면 0 — 2 아니면 0 이어야 하고, 2 를 한 번은 봐야 함.
                    if (culled == 2) { sawCull = true; }
                    else if (culled != 0) { std::printf("[scissor2d] f%u: scissor culled %u (want 2)\n", frame - 1, culled); badCull = true; }
                }
                lastFrame = frame;
                camera.setLocalPosition(frame >= 2 ? vec2(30, 20) : vec2(0, 0));
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[scissor2d] unexpected format %u\n", unsigned(img.format)); return false; }
                const int camX = frame >= 2 ? 30 : 0, camY = frame >= 2 ? 20 : 0;
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int over = 0, covered[8] = {};
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        const int x = int(px), y = int(py);
                        uint32_t want = 0xFF604020u;   // 지움 (32, 64, 96)
                        int who = -1;
                        for (uint32_t i = 0; i < SPRITES; ++i) {
                            const int x0 = (i == 5 ? 500 : 20) - camX, y0 = (i == 5 ? 40 : 20) - camY;
                            const int x1 = x0 + (i == 5 ? 40 : 600), y1 = y0 + (i == 5 ? 40 : 320);
                            if (x < x0 || x >= x1 || y < y0 || y >= y1) { continue; }
                            const Rect_& r = RECTS[i];
                            if (r.on && (x < r.x || x >= r.x + int(r.w) || y < r.y || y >= r.y + int(r.h))) { continue; }
                            want = COLORS[i];
                            who = int(i);
                        }
                        const int tx0 = 380 - camX, ty0 = 10 - camY;
                        if (x >= tx0 && x < tx0 + 128 && y >= ty0 && y < ty0 + 128 && x >= 400 && x < 440 && y >= 30 && y < 70) { want = 0xFFF0C040u; who = 6; }
                        if (who >= 0) { ++covered[who]; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        const uint8_t w8[4] = { uint8_t(want), uint8_t(want >> 8), uint8_t(want >> 16), uint8_t(want >> 24) };
                        if (q[0] != w8[0] || q[1] != w8[1] || q[2] != w8[2] || q[3] != w8[3]) {
                            if (over < 8) { std::printf("[scissor2d] f%u (%u,%u) got %u %u %u %u, want %u %u %u %u\n", frame, px, py, q[0], q[1], q[2], q[3], w8[0], w8[1], w8[2], w8[3]); }
                            ++over;
                        }
                    }
                }
                std::printf("[scissor2d] f%u %ux%u: over %d, covered S0 %d S1 %d S2 %d S3 %d S4 %d S5 %d T %d\n", frame, W, H, over, covered[0], covered[1], covered[2],
                            covered[3], covered[4], covered[5], covered[6]);
                return over == 0 && covered[1] == 200 * 120 && covered[3] == (frame >= 2 ? 70 * 20 : 50 * 40)   /* 가위 x 0~70 ∩ 그림(프레임 1 은 x 20 부터) */ && covered[4] == 0 && covered[5] == 0 &&
                       covered[6] == 40 * 40 && !badCull && (frame < 3 || sawCull);
            }

            bool passed() const override { return !badCull && sawCull; }

        private:
            struct Rect_ { bool on; int32_t x, y; uint32_t w, h; };
            static constexpr uint32_t COLORS[SPRITES] = { 0xFF808080u, 0xFF2020E0u, 0xFF20E020u, 0xFFE02020u, 0xFF20E0E0u, 0xFFE020E0u };
            static constexpr Rect_ RECTS[SPRITES] = { { false, 0, 0, 0, 0 }, { true, 100, 50, 200, 120 }, { true, 350, 200, 150, 100 }, { true, -30, 300, 100, 100 },
                                                      { true, 10, 10, 0, 50 }, { true, 100, 50, 200, 120 } };
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Transform2D<> camera;
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;
            uint32_t lastFrame = 0;
            bool badCull = false;
            bool sawCull = false;
        };
    }

    GpuTestBlock* createScissor2DBlock() { return new Scissor2DBlock(); }
}
