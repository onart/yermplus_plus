// nineslice 블록(spec-31 OS1d): 시트 스프라이트의 "slice" 여백으로 NineSlice 를 만들어 그리고 CPU 기준과 비교합니다.
// 텍스처 24×24 는 식으로 정해지는 텍셀(애셋 j2d_nineslice24.png — make_textures.py), 시트는 tests/gpu/sprites/j2d_nineslice.sheet.json.
// 장면은 장 파일 stages/nineslice.yrstage(spec-53 J2D-6 — N1~N5·C 를 노드마다 NineSlice 부품)가 놓고, 묶음 B(항목 하나·인스턴스 둘)는
// NineSliceBatch API 를 보므로 코드에 남겨 장 부품의 머티리얼·시트를 빌려 씁니다.
//   panel  rect (0, 0)–(24, 24), slice 왼 5 위 4 오른 7 아래 6(비대칭 — 거울을 가려냄)
//   flip   rect (24, 24)–(0, 0)(좌우·위아래 뒤집힘), 같은 slice → 그린 쪽 여백은 왼 7 위 6 오른 5 아래 4
//   center rect (2, 2)–(22, 22), slice 3 3 3 3, 원점 (10, 10)(pivot 0.5)
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255, SOLID·NEAREST, 항목마다 Transform):
//   N1 panel 1:1(24×24) × 2 배          N2 panel 200×30(가로로 늘림)        N3 panel 60×40, 회전 0.4, 크기 (2, 1.5)
//   N4 panel 8×6(여백 합보다 작음 — 줄임) × 4 배                            N5 flip 100×50 × 1.55 배
//   B  묶음 하나에 둘(center 80×60·borderScale 2·각 0.2, panel 72.3×37.7 — 정수 크기면 가운데 조각 한가운데가 픽셀 중심에 걸림) — 항목 하나·인스턴스 둘
//   C  panel 120×40(장 부품 — 부품의 NineSliceRenderer)
// 검사: 모든 픽셀(격자 사상 → 텍셀 식 × NEAREST, 조각·사각형·텍셀 경계 0.02 안은 뺌, 성분 차 0).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_nine_slice.h"
#include "../../src/scene/yr_sprite_sheet.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/scene/yr_material2d_asset.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stages_yrpack.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>

namespace yr {
    namespace {
        void texel(uint32_t x, uint32_t y, uint32_t rgb[3]) {
            rgb[0] = (x * 10 + 5) & 255;
            rgb[1] = (y * 10 + 5) & 255;
            rgb[2] = ((x * 7 + y * 13) * 5) & 255;
        }

        class NineSliceBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 0;
            static constexpr uint32_t TEX = 24;
            static constexpr uint32_t ALL = 8;      // N1~N5, B 둘, C

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~NineSliceBlock() override {
                if (target) { view.removeTarget(target); }
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[nineslice] pipeline\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[nineslice] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                assets->addLoader<SpriteSheet>();
                if (!context.registerParts(registry)) { YR_LOG("[nineslice] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/nineslice.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[nineslice] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto n1 = stage.find(StageKey("n1")).getComponent<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>();
                if (!n1 || !n1->sheet || !n1->renderer) { std::printf("[nineslice] stage n1\n"); return false; }
                const SpriteSheet& sheet = *n1->sheet;
                const StageScene2DContext::Stats stats = context.stats();
                if (stats.materials != 1 || !sheet.texture() || sheet.texture()->width() != TEX) { std::printf("[nineslice] stage materials %u\n", stats.materials); return false; }
                const uint32_t panel = sheet.find("panel"), flip = sheet.find("flip"), center = sheet.find("center");

                // 항목 Transform: 자리·회전·크기.
                const Place places[ALL] = {
                    { vec2(20, 20), 0.0f, vec2(2, 2) },
                    { vec2(100, 20), 0.0f, vec2(1, 1) },
                    { vec2(430, 30), 0.4f, vec2(2, 1.5f) },
                    { vec2(30, 150), 0.0f, vec2(4, 4) },
                    { vec2(100, 150), 0.0f, vec2(1.55f, 1.55f) },
                    { vec2(0, 0), 0.0f, vec2(1, 1) },
                    { vec2(0, 0), 0.0f, vec2(1, 1) },
                    { vec2(450, 280), 0.0f, vec2(1, 1) },
                };
                slices[0] = sheet.nineSlice(panel, vec2(24, 24));
                slices[1] = sheet.nineSlice(panel, vec2(200, 30));
                slices[2] = sheet.nineSlice(panel, vec2(60, 40));
                slices[3] = sheet.nineSlice(panel, vec2(8, 6));
                slices[4] = sheet.nineSlice(flip, vec2(100, 50));
                slices[5] = sheet.nineSlice(center, vec2(80, 60), 2.0f);
                slices[5].position = vec2(330, 230);
                slices[5].angle = 0.2f;
                slices[6] = sheet.nineSlice(panel, vec2(72.3f, 37.7f));
                slices[6].position = vec2(220, 260);
                slices[7] = sheet.nineSlice(panel, vec2(120, 40));
                for (uint32_t i = 0; i < ALL; ++i) { place[i] = places[i]; }
                if (!batch.update(&slices[5], 2)) { std::printf("[nineslice] batch\n"); return false; }
                batch.apply(&batchItem);
                batchItem.setMaterial(n1->renderer->item.getMaterial());
                batchItem.source.attachTo(&batchT);   // 자리 (0, 0)
                if (!scene.add(&batchItem)) { std::printf("[nineslice] scene add\n"); return false; }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[nineslice] view\n"); return false; }

                // 그린 쪽 여백: flip 은 왼 7 위 6 오른 5 아래 4, center 는 3 × 2.
                const bool borders = slices[0].border.x == 5 && slices[0].border.y == 4 && slices[0].border.z == 7 && slices[0].border.w == 6 &&
                                     slices[4].border.x == 7 && slices[4].border.y == 6 && slices[4].border.z == 5 && slices[4].border.w == 4 &&
                                     slices[5].border.x == 6 && slices[5].pivot.x == 0.5f && slices[5].pivot.y == 0.5f;
                const bool oneDraw = batchItem.getGeometry().instanceCount == 2 && batchItem.getGeometry().count == NineSliceBatch::VERTICES;
                std::printf("[nineslice] borders %d, batch one draw of %u %d\n", int(borders), batchItem.getGeometry().instanceCount, int(oneDraw));
                return borders && oneDraw;
            }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[nineslice] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, covered = 0, ties = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        float c[4] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f, 1.0f };
                        bool skip = false, any = false;
                        for (uint32_t i = 0; i < ALL; ++i) {
                            const NineSlice& s = slices[i];
                            const Place& pl = place[i];
                            // 화면 → 항목 지역: S⁻¹ R⁻¹ (p − t).
                            const float ca = std::cos(pl.angle), sa = std::sin(pl.angle);
                            const float dx = float(px) + 0.5f - pl.at.x, dy = float(py) + 0.5f - pl.at.y;
                            const float lx = (ca * dx + sa * dy) / pl.scale.x, ly = (-sa * dx + ca * dy) / pl.scale.y;
                            // 항목 지역 → 9-slice 격자(0 ~ size).
                            const float cb = std::cos(s.angle), sb = std::sin(s.angle);
                            const float ex = lx - s.position.x, ey = ly - s.position.y;
                            const float g[2] = { cb * ex + sb * ey + s.pivot.x * s.size.x, -sb * ex + cb * ey + s.pivot.y * s.size.y };
                            const float size[2] = { s.size.x, s.size.y };
                            const float lo[2] = { s.border.x, s.border.y }, hi[2] = { s.border.z, s.border.w };
                            const float uo[2] = { s.uv.x, s.uv.y }, ui[2] = { s.innerUv.x, s.innerUv.y };
                            const float uo1[2] = { s.uv.z, s.uv.w }, ui1[2] = { s.innerUv.z, s.innerUv.w };
                            const float minScale = yr::min(pl.scale.x, pl.scale.y);
                            bool inside = true;
                            float t[2];
                            for (int a = 0; a < 2; ++a) {
                                const float sum = lo[a] + hi[a];
                                const float fit = sum > size[a] ? size[a] / sum : 1.0f;
                                const float l = lo[a] * fit, h = hi[a] * fit;
                                const float xs[4] = { 0.0f, l, size[a] - h, size[a] };
                                const float us[4] = { uo[a], ui[a], ui1[a], uo1[a] };
                                for (float e : xs) { if (std::abs(g[a] - e) * minScale < 0.02f) { skip = true; } }
                                if (!(g[a] >= 0.0f && g[a] < size[a])) { inside = false; break; }
                                int k = 0;
                                while (k < 2 && g[a] >= xs[k + 1]) { ++k; }
                                const float span = xs[k + 1] - xs[k];
                                t[a] = span > 0.0f ? us[k] + (us[k + 1] - us[k]) * ((g[a] - xs[k]) / span) : us[k];
                            }
                            if (!inside) { continue; }
                            const float u = t[0] * float(TEX), v = t[1] * float(TEX);
                            const float fu = u - std::floor(u), fv = v - std::floor(v);
                            if (yr::min(fu, 1 - fu) < 0.02f || yr::min(fv, 1 - fv) < 0.02f) { skip = true; }
                            if (pl.angle == 0.0f && s.angle == 0.0f && (yr::min(fu, 1 - fu) < 1e-5f || yr::min(fv, 1 - fv) < 1e-5f)) {   // 축에 맞춘 것만(유리수 비율로 정확히 걸림 — 회전은 우연한 근처뿐)
                                if (ties < 4) { std::printf("[nineslice] texel tie: instance %u pixel (%u,%u) texel (%.4f, %.4f)\n", i, px, py, u, v); }
                                ++ties;
                            }   // NEAREST 가 어느 텍셀을 고를지 GPU 마다 갈리는 자리
                            const uint32_t tx = uint32_t(yr::clamp(std::floor(u), 0.0f, float(TEX - 1)));
                            const uint32_t ty = uint32_t(yr::clamp(std::floor(v), 0.0f, float(TEX - 1)));
                            uint32_t rgb[3];
                            texel(tx, ty, rgb);
                            for (int k = 0; k < 3; ++k) { c[k] = float(rgb[k]) / 255.0f; }
                            c[3] = 1.0f;
                            any = true;
                        }
                        if (skip) { ++skipped; continue; }
                        if (any) { ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(c[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[nineslice] (%u,%u) got %u %u %u %u, want %ld %ld %ld %ld\n", px, py, q[0], q[1], q[2], q[3],
                                                        std::lround(c[0] * 255), std::lround(c[1] * 255), std::lround(c[2] * 255), std::lround(c[3] * 255)); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[nineslice] %ux%u: checked %d (covered %d), skipped %d (texel ties %d), over: %d, max %d at (%d,%d)\n", W, H, checked, covered, skipped, ties, over, maxDiff, wx, wy);
                return covered > 0 && over == 0 && ties == 0;   // 텍셀 경계에 걸린 픽셀이 있으면 장면을 고칠 것(android 가 win 과 갈림, 2026-11-28)
            }

        private:
            struct Place { vec2 at; float angle; vec2 scale; };
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            NineSlice slices[ALL];
            Place place[ALL];
            Transform2D<> batchT;
            NineSliceBatch batch;
            RenderItem2D<> batchItem;
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;
        };
    }

    GpuTestBlock* createNineSliceBlock() { return new NineSliceBlock(); }
}
