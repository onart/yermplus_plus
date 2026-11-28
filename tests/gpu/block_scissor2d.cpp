// scissor2d 블록(spec-31 OS3b): 항목별 가위 사각(RenderItem2DBase::setScissorRect)을 그리고 CPU 기준과 모든 픽셀을 비교합니다.
// 스프라이트(흰 텍스처 × 색, SOLID — 가장자리가 정수 픽셀이라 AA 없음)와 타일맵(TileMapRenderer::setScissorRect)을 씁니다.
// 장면(지움 (32, 64, 96, 255)/255, 우선순위 = 차례):
//   S0 (20, 20)–(620, 340) 회색, 가위 없음        S1 같은 사각 빨강, 가위 (100, 50, 200, 120)
//   S2 같은 사각 초록, 가위 (350, 200, 150, 100)     S3 같은 사각 파랑, 가위 (−30, 300, 100, 100) — 화면 밖 부분은 잘림
//   S4 같은 사각 노랑, 가위 넓이 0 — 그리지 않음(건너뜀으로 셈)
//   S5 (500, 40)–(540, 80) 자주, 가위 (100, 50, 200, 120) — 겹치지 않아 건너뜀으로 셈
//   T  타일맵 8×8 칸 × 16 픽셀 (380, 10)–(508, 138) 하늘색, 가위 (400, 30, 40, 40)
// 프레임 1 은 카메라 (0, 0), 프레임 3 은 (30, 20) — 그림은 옮겨 가도 가위 사각은 화면에 그대로.
// 검사: 모든 픽셀 차 0, 가위로 건너뛴 항목 수(View2D::scissorCulledCount)는 기록한 프레임마다 2(기록 없는 tick 은 0, 2 를 한 번은 봐야 함).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_tile_map.h"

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
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create() || !mat.create(pipe, SpriteMode::SOLID)) { std::printf("[scissor2d] pipeline\n"); return false; }
                for (uint32_t i = 0; i < SPRITES; ++i) {
                    Sprite s;
                    s.position = i == 5 ? vec2(500, 40) : vec2(20, 20);
                    s.size = i == 5 ? vec2(40, 40) : vec2(600, 320);
                    s.color = COLORS[i];
                    if (!batches[i].update(&s, 1)) { std::printf("[scissor2d] batch %u\n", i); return false; }
                    batches[i].apply(&items[i]);
                    items[i].setMaterial(&mat);
                    items[i].setSortPriority(int16_t(i));
                    if (RECTS[i].on) { items[i].setScissorRect(RECTS[i].x, RECTS[i].y, RECTS[i].w, RECTS[i].h); }
                    if (!scene.add(&items[i])) { std::printf("[scissor2d] scene add %u\n", i); return false; }
                }
                const bool api = items[1].hasScissorRect() && !items[0].hasScissorRect() && items[3].getScissorRect().x == -30 && items[0].getScissorRect().width == 0;

                // 타일맵: 칸 하나짜리 타일셋(흰 텍스처 × 색), 가위는 build 전에 줘서 새 항목에 이어지는지도 봄.
                if (!tileSet.setGrid(16, 16, 16, 16, 0, 0, 1) || !tiles.map.setCellSize(vec2(16, 16)) || !tiles.map.setOrigin(vec2(380, 10)) ||
                    tiles.map.addLayer(8, 8, &tileSet) != 0) {
                    std::printf("[scissor2d] tile map\n");
                    return false;
                }
                TileCell c;
                c.tile = 1;
                for (uint32_t y = 0; y < 8; ++y) { for (uint32_t x = 0; x < 8; ++x) { tiles.map.layer(0).setTile(x, y, c); } }
                tiles.setScissorRect(0, 0, 1, 1);   // build 전(이어지는지)
                tiles.setScissorRect(400, 30, 40, 40);
                if (!tiles.build(pipe, SpriteMode::SOLID) || !tiles.material(0)->setColor(vec4(0x40 / 255.0f, 0xC0 / 255.0f, 0xF0 / 255.0f, 1.0f))) {
                    std::printf("[scissor2d] tile build\n");
                    return false;
                }
                const bool tileApi = tiles.items()[0].hasScissorRect() && tiles.items()[0].getScissorRect().x == 400;
                for (uint32_t i = 0; i < tiles.itemCount(); ++i) {
                    tiles.items()[i].setSortPriority(6);
                    if (!scene.add(&tiles.items()[i])) { std::printf("[scissor2d] scene add tile\n"); return false; }
                }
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
            SpriteMaterial mat;
            SpriteBatch batches[SPRITES];
            RenderItem2D<> items[SPRITES];
            TileSet tileSet;
            TileMapRenderer tiles;
            Transform2D<> camera;
            Scene2D<> scene;
            View2D view;
            uint32_t lastFrame = 0;
            bool badCull = false;
            bool sawCull = false;
        };
    }

    GpuTestBlock* createScissor2DBlock() { return new Scissor2DBlock(); }
}
