// tileasset 블록(spec-31 OS2b): 팩(gputest_tilemap.yrpack — 텍스처 하나, 타일셋 JSON 둘, 타일맵 JSON 하나)을 애셋 관리자로 불러
// TileMapRenderer::setMap 으로 그리고, CPU 기준(TileSet::cellUv × NEAREST)과 모든 픽셀을 비교합니다.
//   타일셋 A: 타일 8×8, 간격 2, 여백 1, 열은 텍스처 너비에서(5), 애니 4 → 4·11(60 ms), 충돌 2 → 1·5 → 3.  B: 타일 10×10, 열 5.
//   타일맵: 칸 16×24, 원점 (4, 6), 층 ground(A, 6×4, 청크 4)·deco(B, 우선순위 3)·top(A, 3×2, 빈 층) — 칸은 base64.
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255, SOLID·NEAREST, 맵 Transform (40, 30), 애니 시간 0).
// 장면은 장 파일 stages/tileasset.yrstage(spec-53 J2D-6 — TileMap 부품, 머티리얼 SOLID·NEAREST .yrmat2d, animate false 로 시간 0)가 놓습니다.
// 검사: 읽은 값(층 이름·우선순위·타일셋 공유·열·충돌·애니·빈 층·항목 수), 모든 픽셀(칸 변·텍셀 경계 0.02 안은 뺌, 성분 차 0), 텍셀 경계 걸림 0.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_tile_map.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/scene/yr_material2d_asset.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "yr_gputest_tilemap_yrpack.h"
#include "yr_gputest_stages_yrpack.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>

namespace yr {
    namespace {
        void texel(uint32_t x, uint32_t y, uint32_t rgb[3]) {   // tests/gpu/textures/make_textures.py 의 tilemap_atlas
            rgb[0] = (x * 13 + 11) & 255;
            rgb[1] = (y * 7 + 29) & 255;
            rgb[2] = ((x * 3 + y * 11) * 7) & 255;
        }

        class TileAssetBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 0;
            static constexpr uint32_t TEX_W = 52, TEX_H = 40;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~TileAssetBlock() override {
                if (target) { view.removeTarget(target); }
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[tileasset] pipeline\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_tilemap_yrpack, yr_gputest_tilemap_yrpack_size) ||
                        !attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        std::printf("[tileasset] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                assets = makeUnique<AssetManager>(0u);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                assets = makeUnique<AssetManager>(1u);
#endif
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<TileSet>();
                assets->addLoader<TileMap>();
                if (!context.registerParts(registry)) { YR_LOG("[tileasset] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/tileasset.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[tileasset] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto part = stage.find(StageKey("map")).getComponent<StageTileMap2D>();
                if (!part || !part->live || !part->map) { std::printf("[tileasset] stage tile map\n"); return false; }
                rp = part->renderer;
                const TileMapRenderer& r = *rp;
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[tileasset] view\n"); return false; }

                // 읽은 값.
                const TileMap& m = r.map;
                const uint32_t g = m.findLayer("ground"), d = m.findLayer("deco"), t = m.findLayer("top");
                if (g != 0 || d != 1 || t != 2 || m.findLayer("none") != TileMap::NONE) { std::printf("[tileasset] layers %u %u %u\n", g, d, t); return false; }
                const TileSet* a = m.layer(0).tileSet();
                const TileSet* b = m.layer(1).tileSet();
                const bool sets = a && b && a != b && m.layer(2).tileSet() == a && a->columns() == 5 && a->tileCount() == 20 && b->columns() == 5 &&
                                  b->tileCount() == 20 && a->texture() && a->texture() == b->texture() && a->collision(2) == 1 && a->collision(5) == 3 &&
                                  a->collision(3) == 0 && a->animationOf(4) == 0 && a->animatedTile(0, 60000000ull) == 11 && b->animationCount() == 0;
                const bool layers = m.layer(0).getSortPriority() == 0 && m.layer(1).getSortPriority() == 3 && m.layer(2).getSortPriority() == 2 &&
                                    m.getCellSize().x == 16 && m.getCellSize().y == 24 && m.getOrigin().x == 4 && m.getOrigin().y == 6 &&
                                    m.layer(0).getTile(1, 0).tile == 8 && m.layer(0).getTile(1, 0).flags == 5 && m.layer(0).getTile(4, 0).tile == 0;
                const bool items = r.itemCount() == 2 + 1 + 2 && r.batch(3)->count() == 0 && r.batch(4)->count() == 0 && r.source() == part->map.get();   // ground 2×1 + deco 1 + top 2×1(빈 층)
                std::printf("[tileasset] sets %d, layers %d, items %u %d\n", int(sets), int(layers), r.itemCount(), int(items));
                return sets && layers && items;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[tileasset] unexpected format %u\n", unsigned(img.format)); return false; }
                const TileMap& m = rp->map;
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, covered = 0, ties = 0;
                // 그리는 차례 = 우선순위 차례(ground 0, top 2, deco 3).
                const uint32_t order[3] = { 0, 2, 1 };
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        uint32_t want[4] = { 32, 64, 96, 255 };
                        bool skip = false;
                        for (uint32_t li : order) {
                            const TileLayer& l = m.layer(li);
                            const vec2 cs = m.getCellSize(), org = m.getOrigin();
                            const float gx = (float(px) + 0.5f - 40.0f - org.x) / cs.x, gy = (float(py) + 0.5f - 30.0f - org.y) / cs.y;
                            const float fx = std::floor(gx), fy = std::floor(gy);
                            if (fx < 0 || fy < 0 || fx >= float(l.width()) || fy >= float(l.height())) { continue; }
                            const float cx = gx - fx, cy = gy - fy;
                            if (yr::min(cx, 1 - cx) * cs.x < 0.02f || yr::min(cy, 1 - cy) * cs.y < 0.02f) { skip = true; }
                            TileCell c = l.getTile(uint32_t(fx), uint32_t(fy));
                            if (!c.tile) { continue; }
                            const TileSet& s = *l.tileSet();
                            const uint32_t an = s.animationOf(c.tile);
                            if (an != TileSet::NONE) { c.tile = s.animatedTile(an, 0); }
                            const vec2 uv = s.cellUv(c, vec2(cx, cy));
                            const float u = uv.x * float(TEX_W), v = uv.y * float(TEX_H);
                            const float fu = u - std::floor(u), fv = v - std::floor(v);
                            if (yr::min(fu, 1 - fu) < 1e-5f || yr::min(fv, 1 - fv) < 1e-5f) {
                                if (ties < 4) { std::printf("[tileasset] texel tie: pixel (%u,%u) texel (%.4f, %.4f)\n", px, py, u, v); }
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
                            if (over < 8) { std::printf("[tileasset] (%u,%u) got %u %u %u %u, want %u %u %u %u\n", px, py, q[0], q[1], q[2], q[3],
                                                        want[0], want[1], want[2], want[3]); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[tileasset] f%u %ux%u: checked %d (covered %d), skipped %d (texel ties %d), over: %d, max %d at (%d,%d)\n", frame, W, H, checked,
                            covered, skipped, ties, over, maxDiff, wx, wy);
                return covered > 0 && over == 0 && ties == 0;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            const TileMapRenderer* rp = nullptr;
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;
        };
    }

    GpuTestBlock* createTileAssetBlock() { return new TileAssetBlock(); }
}
