// mask2d 블록(spec-31 OS3c): 2D 빌트인 일곱 머티리얼의 알파 마스크 변형(setMask)을 그리고 CPU 기준과 모든 픽셀을 비교합니다.
// 마스크 텍스처 32×32(메모리): R = 4 텍셀 바둑판(255/0), A = 왼쪽 절반 255·오른쪽 절반 96. 월드 (32, 32)–(288, 288) 에 깔림
// (Mask2D::fromRect, 텍셀 하나 = 8 픽셀 — 픽셀 중심이 텍셀 경계에 닿지 않음), 샘플러 NEAREST(스프라이트 계열은 색 쪽 샘플러를 NEAREST 로 —
// 마스크도 그것으로 읽음, 글자는 LINEAR 지만 글자 자리의 A 는 고른 96 이라 같음).
// 장면(지움 (32, 64, 96, 255)/255, 항목 Transform 항등, 우선순위 = 차례):
//   A 스프라이트 빨강 (120, 40)–(200, 120) BLENDED, ALPHA(x 160 에서 255 → 96)      B 9-slice 초록 (40, 140)–(200, 200), RED(바둑판)
//   C 타일맵 4×4 × 16 (210, 40)–(274, 104) 파랑, RED 뒤집기                           D SDF 사각 자주 (210, 140)–(280, 200), ALPHA
//   E SDF 사각 + 그라디언트(빨강 → 하늘) (40, 210)–(200, 270), RED — 그라디언트 + 마스크 판   F 다각형 노랑 (210, 210)–(280, 270), ALPHA 뒤집기
//   G 폴리라인 하늘 (40, 280)–(200, 280) 폭 10 BUTT, RED                              H 글자 'A'(손으로 지은 비트맵 글꼴, 12×12 꽉 찬 글리프) ALPHA
//   I 스프라이트 흰색 (300, 40)–(340, 80): 마스크를 줬다가 끔(보통 판으로 돌아감)       J 스프라이트 흰색 (300, 100)–(340, 140): 마스크 사각 밖 → 0(안 보임)
// 검사: 모든 픽셀(도형 셋은 가장자리 2 픽셀 안을 뺌), 성분 차 TOLERANCE(그라디언트·SDF 덮임 부동소수).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/font/yr_glyph_run.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/scene/yr_nine_slice.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_tile_map.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include <cstring>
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
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[mask2d] pipeline\n"); return false; }
                uint8_t pixels[MASK * MASK * 4];
                for (uint32_t y = 0; y < MASK; ++y) {
                    for (uint32_t x = 0; x < MASK; ++x) {
                        uint8_t* p = pixels + (y * MASK + x) * 4;
                        p[0] = maskR(x, y); p[1] = 0; p[2] = 0; p[3] = maskA(x, y);
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = MASK;
                to.height = MASK;
                to.data = pixels;
                maskTex = Graphics::createTexture(to);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!maskTex || !nearest) { std::printf("[mask2d] mask texture\n"); return false; }
                const Mask2D alpha = Mask2D::fromRect(&maskTex, &nearest, AABB2D(vec2(32, 32), vec2(288, 288)));
                Mask2D red = alpha;
                red.channel = MaskChannel::RED;
                Mask2D redInv = red;
                redInv.invert = true;
                Mask2D alphaInv = alpha;
                alphaInv.invert = true;
                masks[0] = alpha; masks[1] = red; masks[2] = redInv; masks[3] = alpha; masks[4] = red; masks[5] = alphaInv; masks[6] = red; masks[7] = alpha;

                // A·I·J 스프라이트, B 9-slice.
                // 스프라이트 계열 마스크 판은 색 쪽 샘플러로 마스크도 읽음(yr_mask2d.h "샘플러") — 흰 텍스처에 NEAREST 를 줌.
                bool ok = matA.create(pipe, SpriteMode::BLENDED) && matA.setTexture(nullptr, &nearest) && matA.setMask(&alpha) && matI.setMask(&alpha) &&
                          matI.create(pipe, SpriteMode::BLENDED) && matI.setMask(nullptr) && matJ.create(pipe, SpriteMode::BLENDED) &&
                          matJ.setTexture(nullptr, &nearest) && matJ.setMask(&alpha) && matB.create(pipe, SpriteMode::BLENDED) && matB.setTexture(nullptr, &nearest) &&
                          matB.setMask(&red);
                const vec2 spritePos[3] = { vec2(120, 40), vec2(300, 40), vec2(300, 100) };
                const vec2 spriteSize[3] = { vec2(80, 80), vec2(40, 40), vec2(40, 40) };
                const uint32_t spriteColor[3] = { 0xFF2020E0u, 0xFFFFFFFFu, 0xFFFFFFFFu };
                SpriteMaterial* sm[3] = { &matA, &matI, &matJ };
                for (uint32_t i = 0; i < 3 && ok; ++i) {
                    Sprite s;
                    s.position = spritePos[i];
                    s.size = spriteSize[i];
                    s.color = spriteColor[i];
                    ok = spriteBatch[i].update(&s, 1);
                    spriteBatch[i].apply(&spriteItem[i]);
                    spriteItem[i].setMaterial(sm[i]);
                }
                NineSlice n;
                n.position = vec2(40, 140);
                n.size = vec2(160, 60);
                n.color = 0xFF20E020u;
                ok = ok && nineR.setSlices(&n, 1);
                nineR.item.setMaterial(&matB);
                // C 타일맵.
                ok = ok && tileSet.setGrid(16, 16, 16, 16, 0, 0, 1) && tiles.map.setCellSize(vec2(16, 16)) && tiles.map.setOrigin(vec2(210, 40)) &&
                     tiles.map.addLayer(4, 4, &tileSet) == 0;
                TileCell c;
                c.tile = 1;
                for (uint32_t y = 0; y < 4 && ok; ++y) { for (uint32_t x = 0; x < 4; ++x) { tiles.map.layer(0).setTile(x, y, c); } }
                ok = ok && tiles.build(pipe, SpriteMode::BLENDED) && tiles.material(0)->setColor(vec4(0x20 / 255.0f, 0x40 / 255.0f, 0xE0 / 255.0f, 1.0f)) &&
                     tiles.material(0)->setTexture(nullptr, &nearest) && tiles.material(0)->setMask(&redInv);
                // D·E SDF, F 다각형, G 폴리라인.
                grad.a = vec2(40, 0); grad.b = vec2(200, 0);
                grad.colors[0] = 0xFF2020F0u; grad.colors[1] = 0xFFF0C020u;
                ok = ok && matD.create(pipe) && matD.setMask(&alpha) && matE.create(pipe) && matE.setGradient(&grad) && matE.setMask(&red) &&
                     matF.create(pipe) && matF.setMask(&alphaInv) && matG.create(pipe) && matG.setMask(&red);
                const SdfShape d = SdfShape::rect(vec2(245, 170), vec2(35, 30), 0xFFE020E0u);
                const SdfShape e = SdfShape::rect(vec2(120, 240), vec2(80, 30), 0xFFFFFFFFu);
                const vec2 quad[4] = { vec2(210, 210), vec2(280, 210), vec2(280, 270), vec2(210, 270) };
                Polygon pg;
                pg.points = quad; pg.count = 4; pg.color = 0xFF20E0F0u;
                const vec2 line[2] = { vec2(40, 280), vec2(200, 280) };
                Polyline pl;
                pl.points = line; pl.count = 2; pl.width = 10.0f; pl.color = 0xFFE0E020u; pl.cap = LineCap::BUTT;
                ok = ok && rD.setShapes(&d, 1) && rE.setShapes(&e, 1) && rF.setPolygons(&pg, 1) && rG.setLines(&pl, 1);
                rD.item.setMaterial(&matD); rE.item.setMaterial(&matE); rF.item.setMaterial(&matF); rG.item.setMaterial(&matG);
                // H 글자.
                ok = ok && makeFont() && matH.create(pipe, font, 0) && matH.setColor(vec4(1.0f, 0.9f, 0.3f, 1.0f)) && matH.setMask(&alpha);
                if (ok) {
                    const Font* chain[1] = { &font };
                    TextLayoutOptions o;
                    o.fonts = chain; o.fontCount = 1; o.mode = FontStrikeMode::BITMAP; o.size = 16.0f;
                    ok = layout.layout("A", 1, o) == TextLayout::Result::OK && layout.quads().size() == 1 && run.update(layout, 0, 0);
                    run.apply(&glyphItem);
                    glyphItem.setMaterial(&matH);
                    glyphAt.setLocalPosition(vec2(230, 268));
                    glyphItem.source.attachTo(&glyphAt);
                }
                if (!ok) { std::printf("[mask2d] objects\n"); return false; }

                RenderItem2DBase* order[11] = { &spriteItem[0], &nineR.item, &tiles.items()[0], &rD.item, &rE.item, &rF.item, &rG.item, &glyphItem,
                                                &spriteItem[1], &spriteItem[2], nullptr };
                for (uint32_t i = 0; order[i]; ++i) {
                    order[i]->setSortPriority(int16_t(i));
                    if (!scene.add(static_cast<RenderItem2D<>*>(order[i]))) { std::printf("[mask2d] scene add %u\n", i); return false; }
                }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[mask2d] view\n"); return false; }
                const GlyphQuad& q = layout.quads()[0];
                glyphRect[0] = std::floor(230.0f + q.x + 0.5f); glyphRect[1] = std::floor(268.0f + q.y + 0.5f);
                glyphRect[2] = glyphRect[0] + q.width; glyphRect[3] = glyphRect[1] + q.height;
                const bool api = matA.getMask() && matA.getMask()->texture != &maskTex && !matI.getMask() && matE.getMask() && matE.getGradient() &&
                                 tiles.material(0)->getMask()->invert;
                Mask2D bad;
                const bool rejects = !matD.setMask(&bad) && matD.getMask() != nullptr;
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
            /// 손으로 지은 비트맵 글꼴: 'A' 하나, 16px 굽기, 12×12 꽉 찬 글리프(페이지 16×16 전부 255).
            bool makeFont() {
                FontFileHeader h{};
                h.magic = FONT_FILE_MAGIC; h.version = FONT_FILE_VERSION;
                h.unitsPerEm = 1000; h.ascent = 800; h.descent = -200;
                const FontGlyph glyphs[2] = { { 750, 0, 0, 0 }, { 750, 0, 0, 0 } };
                const FontStrike strike = { FontStrikeMode::BITMAP, 16.0f, 0, 0, 1, 0, 1, 0 };
                const FontGlyphRect rects[2] = { { 0, 2, 2, 12, 12, 0, -12, 0 }, { 0, 2, 2, 12, 12, 0, -12, 0 } };
                const FontCodepoint cp = { 'A', 1 };
                h.glyphCount = 2; h.strikeCount = 1; h.pageCount = 1; h.codepointCount = 1;
                Array<uint8_t> o(sizeof(h));
                const auto put = [&](const void* p, size_t n) { o.insert(o.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n); };
                put(&strike, sizeof(strike));
                put(glyphs, sizeof(glyphs));
                put(rects, sizeof(rects));
                put(&cp, sizeof(cp));
                const uint32_t dataOffset = uint32_t(o.size() + sizeof(FontPage) + 3) & ~3u;
                const FontPage pg{ FontPageEncoding::RAW, uint32_t(TextureFormat::R8_UNORM), 16, 16, 1, dataOffset, 16 * 16 };
                put(&pg, sizeof(pg));
                o.resize(dataOffset, 0);
                uint8_t page[16 * 16];
                std::memset(page, 255, sizeof(page));
                put(page, sizeof(page));
                h.fileSize = uint32_t(o.size());
                std::memcpy(o.data(), &h, sizeof(h));
                FontCreationOptions fo;
                fo.data = o.data();
                fo.size = o.size();
                const Font::Result r = Font::create(fo, &font);
                if (r != Font::Result::OK) { std::printf("[mask2d] Font::create -> %d\n", int(r)); return false; }
                return true;
            }

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Texture maskTex;
            Sampler nearest;
            Mask2D masks[8];
            Gradient2D grad;
            SpriteMaterial matA, matI, matJ;
            NineSliceMaterial matB;
            ShapeMaterial matD, matE;
            PolygonMaterial matF;
            PolylineMaterial matG;
            GlyphMaterial matH;
            SpriteBatch spriteBatch[3];
            RenderItem2D<> spriteItem[3];
            NineSliceRenderer nineR;
            TileSet tileSet;
            TileMapRenderer tiles;
            ShapeRenderer rD, rE;
            PolygonRenderer rF;
            PolylineRenderer rG;
            Font font;
            TextLayout layout;
            GlyphRun run;
            RenderItem2D<> glyphItem;
            Transform2D<> glyphAt;
            float glyphRect[4] = {};
            Scene2D<> scene;
            View2D view;
        };
    }

    GpuTestBlock* createMask2DBlock() { return new Mask2DBlock(); }
}
