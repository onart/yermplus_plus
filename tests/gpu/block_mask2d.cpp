// mask2d 블록(spec-31 OS3c): 2D 빌트인 일곱 머티리얼의 알파 마스크 변형(setMask)을 그리고 CPU 기준과 모든 픽셀을 비교합니다.
// 마스크 텍스처 32×32(애셋 j2d_mask32.png): R = 4 텍셀 바둑판(255/0), A = 왼쪽 절반 255·오른쪽 절반 96. 월드 (32, 32)–(288, 288) 에 깔림
// (Mask2D::fromRect, 텍셀 하나 = 8 픽셀 — 픽셀 중심이 텍셀 경계에 닿지 않음), 샘플러 NEAREST(스프라이트 계열은 색 쪽 샘플러를 NEAREST 로 —
// 마스크도 그것으로 읽음, 글자는 LINEAR 지만 글자 자리의 A 는 고른 96 이라 같음).
// 장면(지움 (32, 64, 96, 255)/255, 항목 Transform 항등, 우선순위 = 차례):
//   A 스프라이트 빨강 (120, 40)–(200, 120) BLENDED, ALPHA(x 160 에서 255 → 96)      B 9-slice 초록 (40, 140)–(200, 200), RED(바둑판)
//   C 타일맵 4×4 × 16 (210, 40)–(274, 104) 파랑, RED 뒤집기                           D SDF 사각 자주 (210, 140)–(280, 200), ALPHA
//   E SDF 사각 + 그라디언트(빨강 → 하늘) (40, 210)–(200, 270), RED — 그라디언트 + 마스크 판   F 다각형 노랑 (210, 210)–(280, 270), ALPHA 뒤집기
//   G 폴리라인 하늘 (40, 280)–(200, 280) 폭 10 BUTT, RED                              H 글자 'A'(손으로 지은 비트맵 글꼴, 12×12 꽉 찬 글리프) ALPHA
//   I 스프라이트 흰색 (300, 40)–(340, 80): 마스크를 줬다가 끔(보통 판으로 돌아감)       J 스프라이트 흰색 (300, 100)–(340, 140): 마스크 사각 밖 → 0(안 보임)
// I 를 뺀 장면은 장 파일 stages/mask2d.yrstage(spec-53 J2D-6 — 마스크마다 Mask2D 노드(filter NEAREST), 그리는 부품의 mask 칸,
// 글꼴은 애셋 tests/gpu/fonts/j2d_bitmap_a.yrfont, 스프라이트 계열 머티리얼은 filter NEAREST)가 놓고, I(만들기 전에 마스크를 줬다가 끔)와
// 거절 검사는 머티리얼 API 를 보므로 블록 코드에 남습니다.
// 검사: 모든 픽셀(도형 셋은 가장자리 2 픽셀 안을 뺌), 성분 차 TOLERANCE(그라디언트·SDF 덮임 부동소수).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/font/yr_glyph_run.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/scene/yr_nine_slice.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_tile_map.h"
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
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        constexpr uint32_t MASK = 32;

        uint8_t maskR(uint32_t x, uint32_t y) { return ((x >> 2) + (y >> 2)) & 1 ? 255 : 0; }
        uint8_t maskA(uint32_t x, uint32_t) { return x < 16 ? 255 : 96; }

        class Mask2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Mask2DBlock() override {
                if (target) { view.removeTarget(target); }
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[mask2d] pipeline\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[mask2d] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                assets->addLoader<Font>();
                if (!context.registerParts(registry)) { YR_LOG("[mask2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/mask2d.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[mask2d] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto alphaNode = stage.find(StageKey("alpha")).getComponent<StageMask2D, NEVER, 0, Reap::MarkCompact>();
                const auto spriteA = stage.find(StageKey("a")).getComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>();
                const auto tileC = stage.find(StageKey("c")).getComponent<StageTileMap2D>();
                const auto shapeD = stage.find(StageKey("d")).getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>();
                const auto shapeE = stage.find(StageKey("e")).getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>();
                const auto textH = stage.find(StageKey("h")).getComponent<StageText2D, NEVER, 0, Reap::MarkCompact>();
                if (!alphaNode || !alphaNode->texture || !spriteA || !spriteA->material.get() || !tileC || !tileC->live || !shapeD || !shapeD->material.get() ||
                    !shapeE || !shapeE->material.get() || !textH || !textH->font) {
                    std::printf("[mask2d] stage parts\n");
                    return false;
                }
                // CPU 기준의 마스크(장의 Mask2D 노드와 같은 값: 월드 (32, 32)–(288, 288)).
                const Mask2D alpha = Mask2D::fromRect(alphaNode->texture.get(), nullptr, AABB2D(vec2(32, 32), vec2(288, 288)));
                Mask2D red = alpha;
                red.channel = MaskChannel::RED;
                Mask2D redInv = red;
                redInv.invert = true;
                Mask2D alphaInv = alpha;
                alphaInv.invert = true;
                masks[0] = alpha; masks[1] = red; masks[2] = redInv; masks[3] = alpha; masks[4] = red; masks[5] = alphaInv; masks[6] = red; masks[7] = alpha;
                grad.a = vec2(40, 0); grad.b = vec2(200, 0);
                grad.colors[0] = 0xFF2020F0u; grad.colors[1] = 0xFFF0C020u;

                // I: 만들기 전에 마스크를 줬다가 끔(보통 판).
                bool ok = matI.setMask(&alpha) && matI.create(pipe, SpriteMode::BLENDED) && matI.setMask(nullptr);
                if (ok) {
                    Sprite s;
                    s.position = vec2(300, 40);
                    s.size = vec2(40, 40);
                    ok = spriteBatchI.update(&s, 1);
                    spriteBatchI.apply(&spriteItemI);
                    spriteItemI.setMaterial(&matI);
                    spriteItemI.setSortPriority(8);
                    ok = ok && scene.add(&spriteItemI);
                }
                if (!ok) { std::printf("[mask2d] objects\n"); return false; }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[mask2d] view\n"); return false; }

                // 글자 자리: 장의 Text 와 같은 배치(크기 16, BITMAP, 상자 없음)를 다시 해 사각을 얻음.
                const Font* chain[1] = { textH->font.get() };
                TextLayoutOptions o;
                o.fonts = chain; o.fontCount = 1; o.mode = FontStrikeMode::BITMAP; o.size = 16.0f;
                TextLayout layout;
                if (layout.layout("A", 1, o) != TextLayout::Result::OK || layout.quads().size() != 1) { std::printf("[mask2d] layout\n"); return false; }
                const GlyphQuad& q = layout.quads()[0];
                glyphRect[0] = std::floor(230.0f + q.x + 0.5f); glyphRect[1] = std::floor(268.0f + q.y + 0.5f);
                glyphRect[2] = glyphRect[0] + q.width; glyphRect[3] = glyphRect[1] + q.height;
                const SpriteMaterial* matA = static_cast<const SpriteMaterial*>(spriteA->material.get());
                ShapeMaterial* matD = static_cast<ShapeMaterial*>(shapeD->material.get());
                const ShapeMaterial* matE = static_cast<const ShapeMaterial*>(shapeE->material.get());
                const TileMaterial* matC = tileC->renderer->material(0);
                const bool api = matA->getMask() && matA->getMask()->channel == MaskChannel::ALPHA && !matI.getMask() && matE->getMask() && matE->getGradient() &&
                                 matC && matC->getMask() && matC->getMask()->invert;
                Mask2D bad;
                const bool rejects = !matD->setMask(&bad) && matD->getMask() != nullptr;
                std::printf("[mask2d] api %d, rejects %d, glyph (%.1f, %.1f)–(%.1f, %.1f)\n", int(api), int(rejects), glyphRect[0], glyphRect[1], glyphRect[2], glyphRect[3]);
                return api && rejects;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[mask2d] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1;
                int covered[10] = {};
                struct Obj { float x0, y0, x1, y1; bool pma; bool edge2; vec4 color; };   // color: 곱하지 않은 RGBA
                const Obj objs[10] = {
                    { 120, 40, 200, 120, false, false, vec4(0xE0 / 255.0f, 0x20 / 255.0f, 0x20 / 255.0f, 255 / 255.0f) },
                    { 40, 140, 200, 200, false, false, vec4(0x20 / 255.0f, 0xE0 / 255.0f, 0x20 / 255.0f, 255 / 255.0f) },
                    { 210, 40, 274, 104, false, false, vec4(0x20 / 255.0f, 0x40 / 255.0f, 0xE0 / 255.0f, 255 / 255.0f) },
                    { 210, 140, 280, 200, true, true, vec4(0xE0 / 255.0f, 0x20 / 255.0f, 0xE0 / 255.0f, 255 / 255.0f) },
                    { 40, 210, 200, 270, true, true, vec4(1, 1, 1, 1) },
                    { 210, 210, 280, 270, true, true, vec4(0xF0 / 255.0f, 0xE0 / 255.0f, 0x20 / 255.0f, 255 / 255.0f) },
                    { 40, 275, 200, 285, true, true, vec4(0x20 / 255.0f, 0xE0 / 255.0f, 0xE0 / 255.0f, 255 / 255.0f) },
                    { glyphRect[0], glyphRect[1], glyphRect[2], glyphRect[3], false, false, vec4(1.0f, 0.9f, 0.3f, 1.0f) },
                    { 300, 40, 340, 80, false, false, vec4(1, 1, 1, 1) },
                    { 300, 100, 340, 140, false, false, vec4(1, 1, 1, 1) },
                };
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        const vec2 p(float(px) + 0.5f, float(py) + 0.5f);
                        float c[3] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f };
                        bool skip = false;
                        for (uint32_t k = 0; k < 10; ++k) {
                            const Obj& o = objs[k];
                            const float e = o.edge2 ? 2.0f : 0.0f;
                            const bool inner = p.x > o.x0 + e && p.x < o.x1 - e && p.y > o.y0 + e && p.y < o.y1 - e;
                            const bool near = p.x > o.x0 - e && p.x < o.x1 + e && p.y > o.y0 - e && p.y < o.y1 + e;
                            if (!near) { continue; }
                            if (!inner) { skip = true; continue; }
                            // 마스크 값(NEAREST, 사각 밖 0).
                            float m = 1.0f;
                            if (k != 8) {
                                const Mask2D& mk = masks[k == 9 ? 7 : k];
                                const vec2 uv = mk.maskUv(p);
                                float v = 0.0f;
                                if (uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1) {
                                    const uint32_t tx = yr::min(uint32_t(uv.x * MASK), MASK - 1), ty = yr::min(uint32_t(uv.y * MASK), MASK - 1);
                                    v = (mk.channel == MaskChannel::RED ? maskR(tx, ty) : maskA(tx, ty)) / 255.0f;
                                }
                                m = mk.invert ? 1.0f - v : v;
                            }
                            vec4 src = o.color;
                            if (k == 4) {   // 그라디언트(미리 곱한 g): 흰 채움 × g
                                const vec4 g = grad.colorAt(p);
                                src = vec4(g.x, g.y, g.z, g.w);   // 불투명이라 미리 곱함 = 그대로
                            }
                            const float a = src.w * m;
                            for (int ch = 0; ch < 3; ++ch) { c[ch] = (&src.x)[ch] * a + c[ch] * (1.0f - a); }
                            ++covered[k];
                        }
                        if (skip) { ++skipped; continue; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int ch = 0; ch < 3; ++ch) { diff = yr::max(diff, std::abs(int(q[ch]) - int(std::lround(yr::clamp(c[ch], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[mask2d] (%u,%u) got %u %u %u, want %.1f %.1f %.1f\n", px, py, q[0], q[1], q[2], c[0] * 255, c[1] * 255, c[2] * 255); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[mask2d] f%u %ux%u: checked %d, skipped %d, over %d, max %d at (%d,%d); covered", frame, W, H, checked, skipped, over, maxDiff, wx, wy);
                for (int k = 0; k < 10; ++k) { std::printf(" %d", covered[k]); }
                std::printf("\n");
                bool all = true;
                for (int k = 0; k < 10; ++k) { all = all && covered[k] > 0; }
                return over == 0 && all;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Mask2D masks[8];
            Gradient2D grad;
            SpriteMaterial matI;
            SpriteBatch spriteBatchI;
            RenderItem2D<> spriteItemI;
            float glyphRect[4] = {};
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;
        };
    }

    GpuTestBlock* createMask2DBlock() { return new Mask2DBlock(); }
}
