// tilemap 블록(spec-31 OS2a): TileMapRenderer 로 층 둘·청크 여럿을 그리고 CPU 기준(TileSet::cellUv × NEAREST)과 모든 픽셀을 비교합니다.
// 텍스처 52×40 은 식으로 정해지는 텍셀(메모리에서 만듦). 타일셋: 타일 8×8, 간격 2, 여백 1, 열 5(20 타일).
//   애니: 7 → 7(100 ms)·12(50 ms)·18(100 ms), 3 → 3(40 ms)·9(40 ms).
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255, SOLID·NEAREST):
//   M  타일맵 칸 16×24(타일 8×8 을 가로 2 배·세로 3 배 — 픽셀 중심이 텍셀 경계에 닿지 않는 배율), 원점 (4, 6), Transform (12, 10).
//      층 0: 13×9 칸, 청크 4(4×3 = 12 청크, 가장자리 작음), 칸마다 번호·뒤집기 여덟이 식으로, 몇 칸은 빔.
//      층 1: 13×9 칸, 청크 8(2×2), 우선순위 1, 듬성듬성 애니 7·3, D|X 뒤집은 5.
//   C  Manager<TileMapRenderer, NEVER, 0, Reap::MarkOnly> 컴포넌트: 칸 8×8(1:1) 4×3 맵, Transform (300, 40), 애니 없음(Manager 의 실제 dt 와 무관).
// 프레임: 1 = 처음(애니 시간 0). 2 의 update 에서 setTile 넷(층 0 둘 — 하나는 비움, 층 1 둘)·시간 120 ms·refresh → 3 은 바뀐 것.
// 검사: 모든 픽셀(층 차례로 덮음, 칸 변·텍셀 경계 0.02 픽셀 안은 뺌, 성분 차 0), 텍셀 경계 걸림 0, 항목 수·한 청크 그리기 한 번·bounds.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_generic_update.h"
#include "../../src/scene/yr_tile_map.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>

namespace yr {
    namespace {
        using TileMapRenderers = Manager<TileMapRenderer, NEVER, 0, Reap::MarkOnly>;
        constexpr uint64_t MS = 1000000ull;

        void texel(uint32_t x, uint32_t y, uint32_t rgb[3]) {
            rgb[0] = (x * 9 + 7) & 255;
            rgb[1] = (y * 11 + 3) & 255;
            rgb[2] = ((x * 5 + y * 17) * 3) & 255;
        }

        class TileMapBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 0;
            static constexpr uint32_t TEX_W = 52, TEX_H = 40;
            static constexpr uint32_t W0 = 13, H0 = 9;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~TileMapBlock() override {
                if (target) { view.removeTarget(target); }
                entity.destroy();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[tilemap] pipeline\n"); return false; }
                uint8_t pixels[TEX_W * TEX_H * 4];
                for (uint32_t y = 0; y < TEX_H; ++y) {
                    for (uint32_t x = 0; x < TEX_W; ++x) {
                        uint32_t rgb[3];
                        texel(x, y, rgb);
                        uint8_t* p = pixels + (y * TEX_W + x) * 4;
                        p[0] = uint8_t(rgb[0]); p[1] = uint8_t(rgb[1]); p[2] = uint8_t(rgb[2]); p[3] = 255;
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = TEX_W;
                to.height = TEX_H;
                to.data = pixels;
                tex = Graphics::createTexture(to);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!tex || !nearest) { std::printf("[tilemap] texture\n"); return false; }

                static const TileAnimFrame water[3] = { { 7, 100 * MS }, { 12, 50 * MS }, { 18, 100 * MS } };
                static const TileAnimFrame torch[2] = { { 3, 40 * MS }, { 9, 40 * MS } };
                const TileAnimation anims[2] = { { 7, water, 3 }, { 3, torch, 2 } };
                if (!set.setGrid(TEX_W, TEX_H, 8, 8, 2, 1, 5) || set.tileCount() != 20 || !set.setAnimations(anims, 2) ||
                    !plain.setGrid(TEX_W, TEX_H, 8, 8, 2, 1, 5)) {
                    std::printf("[tilemap] tile set\n");
                    return false;
                }

                // M: 층 둘.
                TileMap& m = mapR.map;
                if (!m.setCellSize(vec2(16, 24)) || !m.setOrigin(vec2(4, 6)) || m.addLayer(W0, H0, &set, 4) != 0 || m.addLayer(W0, H0, &set, 8) != 1) {
                    std::printf("[tilemap] map\n");
                    return false;
                }
                for (uint32_t y = 0; y < H0; ++y) {
                    for (uint32_t x = 0; x < W0; ++x) {
                        TileCell c;
                        if ((x * y) % 7 != 3) {
                            c.tile = uint16_t(1 + (x * 3 + y * 5) % 20);
                            c.flags = uint8_t((x + y * 2) % 8);
                        }
                        m.layer(0).setTile(x, y, c);
                        TileCell o;
                        if ((x + y) % 4 == 0) { o.tile = (x % 2) ? 7 : 3; }
                        else if ((x + 2 * y) % 9 == 1) { o.tile = 5; o.flags = TILE_FLIP_D | TILE_FLIP_X; }
                        m.layer(1).setTile(x, y, o);
                    }
                }
                m.setTime(0);
                if (!mapR.build(pipe, SpriteMode::SOLID)) { std::printf("[tilemap] build\n"); return false; }
                for (uint32_t l = 0; l < 2; ++l) {
                    if (!mapR.material(l)->setTexture(&tex, &nearest)) { std::printf("[tilemap] material %u\n", l); return false; }
                }
                mapTf.setLocalPosition(vec2(12, 10));
                for (uint32_t i = 0; i < mapR.itemCount(); ++i) {
                    mapR.items()[i].source.attachTo(&mapTf);
                    if (!scene.add(&mapR.items()[i])) { std::printf("[tilemap] scene add %u\n", i); return false; }
                }

                // C: 컴포넌트.
                comp = entity.addComponent<TileMapRenderers>().operator->();
                if (!comp || !comp->map.setCellSize(vec2(8, 8)) || comp->map.addLayer(4, 3, &plain) != 0) { std::printf("[tilemap] component\n"); return false; }
                for (uint32_t y = 0; y < 3; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        TileCell c;
                        c.tile = uint16_t(1 + (x + y * 4) % 20);
                        c.flags = uint8_t((x * 3 + y) % 8);
                        comp->map.layer(0).setTile(x, y, c);
                    }
                }
                if (!comp->build(pipe, SpriteMode::SOLID) || !comp->material(0)->setTexture(&tex, &nearest)) { std::printf("[tilemap] component build\n"); return false; }
                compTf.setLocalPosition(vec2(300, 40));
                for (uint32_t i = 0; i < comp->itemCount(); ++i) {
                    comp->items()[i].source.attachTo(&compTf);
                    if (!scene.add(&comp->items()[i])) { std::printf("[tilemap] scene add C\n"); return false; }
                }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[tilemap] view\n"); return false; }

                // 구조: 항목 16(12 + 4), 청크마다 그리기 한 번(정점 넷 × 빈 칸 뺀 수), bounds.
                uint32_t filled = 0;
                for (uint32_t y = 0; y < H0; ++y) { for (uint32_t x = 0; x < W0; ++x) { filled += m.layer(0).getTile(x, y).tile ? 1 : 0; } }
                uint32_t instances = 0;
                for (uint32_t k = 0; k < 12; ++k) { instances += mapR.batch(k)->count(); }
                const RenderItem2D<>& last = mapR.layerItems(0)[11];   // 오른쪽 아래 청크: 칸 12 × 8
                const bool structure = mapR.itemCount() == 16 && comp->itemCount() == 1 && instances == filled &&
                                       last.getGeometry().count == 4 && last.getGeometry().instanceCount == mapR.batch(11)->count() &&
                                       last.getLocalAABB().min.x == 4 + 12 * 16 && last.getLocalAABB().max.y == 6 + 9 * 24 && last.getSortPriority() == 0 &&
                                       mapR.layerItems(1)[0].getSortPriority() == 1;
                const AABB2D b = m.bounds();
                const bool bounds = b.min.x == 4 && b.min.y == 6 && b.max.x == 4 + W0 * 16 && b.max.y == 6 + H0 * 24;
                std::printf("[tilemap] items %u, layer 0 instances %u of %u filled, structure %d, bounds %d\n", mapR.itemCount(), instances, filled,
                            int(structure), int(bounds));
                return structure && bounds;
            }

            void update(uint32_t frame) override {
                if (frame != 2 || edited) { return; }
                edited = true;
                TileMap& m = mapR.map;
                TileCell a;
                a.tile = 20;
                TileCell b;
                b.tile = 2;
                b.flags = TILE_FLIP_Y;
                const Edit edits[EDITS] = { { 0, 0, 0, TileCell(), a }, { 0, 5, 5, TileCell(), TileCell() }, { 1, 1, 1, TileCell(), b }, { 1, 12, 8, TileCell(), b } };
                for (uint32_t i = 0; i < EDITS; ++i) {
                    edit[i] = edits[i];
                    edit[i].before = m.layer(edit[i].layer).getTile(edit[i].x, edit[i].y);   // 앞 프레임 검사용(읽기는 비동기라 check(1) 이 이 뒤에 옴)
                    m.layer(edit[i].layer).setTile(edit[i].x, edit[i].y, edit[i].after);    // (5, 5) 는 비움
                }
                const uint32_t dirty = m.layer(0).dirtyChunkCount() + m.layer(1).dirtyChunkCount();
                m.setTime(120 * MS);   // 7 → 12(100 ≤ 120 < 150), 3 → 9(120 % 80 = 40)
                refreshed = mapR.refresh() && m.layer(0).dirtyChunkCount() == 0 && m.layer(1).dirtyChunkCount() == 0;
                std::printf("[tilemap] f2 edit: dirty chunks %u (want 4), refresh %d\n", dirty, int(refreshed));
                refreshed = refreshed && dirty == 4;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[tilemap] unexpected format %u\n", unsigned(img.format)); return false; }
                const bool late = frame >= 3;
                if (late && !refreshed) { std::printf("[tilemap] f%u: edit/refresh failed\n", frame); return false; }
                const uint64_t time = late ? 120 * MS : 0;
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, covered = 0, ties = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        uint32_t want[4] = { 32, 64, 96, 255 };
                        bool skip = false;
                        // M 의 층 0·1, 그다음 C(겹치지 않음).
                        for (uint32_t which = 0; which < 3; ++which) {
                            const TileMap& m = which < 2 ? mapR.map : comp->map;
                            const TileLayer& l = m.layer(which < 2 ? which : 0);
                            const vec2 at = which < 2 ? vec2(12, 10) : vec2(300, 40);
                            const vec2 cs = m.getCellSize(), org = m.getOrigin();
                            const float gx = (float(px) + 0.5f - at.x - org.x) / cs.x, gy = (float(py) + 0.5f - at.y - org.y) / cs.y;
                            const float fx = std::floor(gx), fy = std::floor(gy);
                            if (fx < 0 || fy < 0 || fx >= float(l.width()) || fy >= float(l.height())) { continue; }
                            const float cx = gx - fx, cy = gy - fy;
                            if (yr::min(cx, 1 - cx) * cs.x < 0.02f || yr::min(cy, 1 - cy) * cs.y < 0.02f) { skip = true; }
                            TileCell c = l.getTile(uint32_t(fx), uint32_t(fy));
                            if (which < 2 && edited && !late) {   // 편집 앞의 칸
                                for (const Edit& e : edit) {
                                    if (e.layer == which && e.x == uint32_t(fx) && e.y == uint32_t(fy)) { c = e.before; }
                                }
                            }
                            if (!c.tile) { continue; }
                            const TileSet& s = *l.tileSet();
                            const uint32_t a = s.animationOf(c.tile);
                            if (a != TileSet::NONE) { c.tile = s.animatedTile(a, time); }
                            const vec2 uv = s.cellUv(c, vec2(cx, cy));
                            const float u = uv.x * float(TEX_W), v = uv.y * float(TEX_H);
                            const float fu = u - std::floor(u), fv = v - std::floor(v);
                            if (yr::min(fu, 1 - fu) < 1e-5f || yr::min(fv, 1 - fv) < 1e-5f) {
                                if (ties < 4) { std::printf("[tilemap] texel tie: pixel (%u,%u) texel (%.4f, %.4f)\n", px, py, u, v); }
                                ++ties;
                            }
                            if (yr::min(fu, 1 - fu) < 0.02f || yr::min(fv, 1 - fv) < 0.02f) { skip = true; }
                            uint32_t rgb[3];
                            texel(uint32_t(std::floor(u)), uint32_t(std::floor(v)), rgb);
                            want[0] = rgb[0]; want[1] = rgb[1]; want[2] = rgb[2]; want[3] = 255;
                        }
                        if (skip) { ++skipped; continue; }
                        if (want[0] != 32 || want[1] != 64 || want[2] != 96) { ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(want[k]))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[tilemap] f%u (%u,%u) got %u %u %u %u, want %u %u %u %u\n", frame, px, py, q[0], q[1], q[2], q[3],
                                                        want[0], want[1], want[2], want[3]); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[tilemap] f%u %ux%u: checked %d (covered %d), skipped %d (texel ties %d), over: %d, max %d at (%d,%d)\n", frame, W, H, checked,
                            covered, skipped, ties, over, maxDiff, wx, wy);
                return covered > 0 && over == 0 && ties == 0;
            }

        private:
            struct Edit { uint32_t layer, x, y; TileCell before, after; };
            static constexpr uint32_t EDITS = 4;
            Edit edit[EDITS] = {};
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Texture tex;
            Sampler nearest;
            TileSet set;
            TileSet plain;
            TileMapRenderer mapR;
            Transform2D<> mapTf;
            Transform2D<> compTf;
            TileMapRenderer* comp = nullptr;
            Entity entity;
            Scene2D<> scene;
            View2D view;
            bool edited = false;
            bool refreshed = false;
        };
    }

    GpuTestBlock* createTileMapBlock() { return new TileMapBlock(); }
}
