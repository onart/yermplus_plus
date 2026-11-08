// ui 블록(spec-08a P3): UI 루트 → 그리기 목록 → UI 렌더러를 한 장면에 그리고, 손으로 센 자리의 픽셀을 봅니다(640×360 만).
// 애셋: 아틀라스 텍스처는 EMBED 팩(gputest_ui.yrpack, tests/gpu/textures/ui_atlas.png — panel 9-slice 조각마다 단색, icon 왼쪽 자홍·
//   오른쪽 청록), 문서·스타일·아틀라스 글은 블록이 메모리 팩으로 붙여 애셋 관리자로 만듭니다(의존: 문서 → 스타일 → 아틀라스 → 텍스처).
// 장면(지움 (16, 24, 40)):
//   frame     panel 9-slice(300×180, padding 12, clip). 안에 inside(단색), spill(반투명, 오른쪽 아래로 40 넘침 → 내용 상자에서 잘림),
//             spun(45° 돌린 단색).
//   turn      30° 돌린 반투명 상자(clip). 안의 turnchild(icon) 가 오른쪽으로 넘쳐 돌린 좌표의 클립에서 잘림.
//   ghost     opacity 0.5, scale 1.5. small  12×40 panel(가로 여백이 사각형보다 커서 줄어듦, 가운데 열 없음).
//   textbox   clip 상자. 그 안의 label 성분으로 비트맵 글자 "AB"(손 글꼴 F1, 16px)와 SDF 'O'(손 글꼴 F2, 64px, 아래가 넘쳐 잘림)를
//             목록 끝에 더함(DrawList::addGlyphs).
// 검사(성분 차 TOLERANCE 이하): 9-slice 조각 안쪽, 단색·블렌드, 축 정렬 클립의 경계 양쪽 픽셀, 돌린 클립 안·밖, 투명도·배율,
//   줄어든 9-slice, 비트맵 글자(텍셀마다), SDF 원 안·잘린 쪽. 묶음: 그리기 수 = 줄 수(YR_UI_NOBATCH=1 이면 항목 수, 그림은 같아야 함).
#include "yr_gputest.h"
#include "yr_gputest_ui_yrpack.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/font/yr_font.h"
#include "../../src/font/yr_text_layout.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace yr {
    namespace {
        const uint8_t CLEAR[3] = { 16, 24, 40 };

        const char* const DOC_TEXT =
            "<ui reference=\"640 360\" style=\"ut/style\">\n"
            "  <panel id=\"frame\" class=\"framed\" width=\"300\" height=\"180\" margin=\"20\" padding=\"12\" clip=\"true\">\n"
            "    <box id=\"inside\" background=\"#40c080\" width=\"100\" height=\"60\" margin=\"24 0 0 30\"/>\n"
            "    <box id=\"spill\" background=\"#ff8000c0\" width=\"200\" height=\"70\" anchor=\"bottom-right\" margin=\"-40\"/>\n"
            "    <box id=\"spun\" background=\"#2040ff\" width=\"80\" height=\"80\" anchor=\"center\" rotation=\"45\"/>\n"
            "  </panel>\n"
            "  <box id=\"turn\" background=\"#3060ffc0\" width=\"140\" height=\"90\" anchor=\"top-right\" margin=\"40 60\" rotation=\"30\" clip=\"true\">\n"
            "    <box id=\"turnchild\" class=\"icon\" width=\"64\" height=\"64\" anchor=\"center\" offset=\"50 0\"/>\n"
            "  </box>\n"
            "  <box id=\"ghost\" background=\"#ffffff\" width=\"120\" height=\"60\" anchor=\"bottom-left\" margin=\"20\" opacity=\"0.5\" scale=\"1.5\"/>\n"
            "  <panel id=\"small\" class=\"framed\" width=\"12\" height=\"40\" anchor=\"bottom\" margin=\"20\"/>\n"
            "  <box id=\"textbox\" background=\"#202020\" width=\"200\" height=\"60\" anchor=\"bottom-right\" margin=\"20\" clip=\"true\">\n"
            "    <box id=\"label\" width=\"fill\" height=\"fill\"/>\n"
            "  </box>\n"
            "</ui>\n";
        const char* const STYLE_TEXT =
            "<style>\n"
            "  <rule select=\".framed\" image=\"ut/atlas#panel\"/>\n"
            "  <rule select=\".icon\" image=\"ut/atlas#icon\" tint=\"#ffffff\"/>\n"
            "</style>\n";
        const char* const ATLAS_TEXT =
            "<atlas texture=\"u/atlas.tex\">\n"
            "  <region name=\"panel\" rect=\"0 0 24 24\" slice=\"8 8 8 8\"/>\n"
            "  <region name=\"icon\" rect=\"32 0 16 16\"/>\n"
            "</atlas>\n";

        struct HandFont {
            FontFileHeader h{};
            std::vector<FontGlyph> glyphs;
            std::vector<uint32_t> codepoints;   // 글리프마다(0 이면 없음)
            std::vector<FontStrike> strikes;
            std::vector<FontGlyphRect> rects;   // 굽기 순, 굽기 안 글리프 순
            uint32_t pageWidth = 64, pageHeight = 64;
            std::vector<uint8_t> page;          // 페이지 하나(RAW R8, 밉 1)
        };

        std::vector<uint8_t> writeFont(const HandFont& f) {
            FontFileHeader h = f.h;
            h.magic = FONT_FILE_MAGIC; h.version = FONT_FILE_VERSION;
            h.glyphCount = uint32_t(f.glyphs.size()); h.strikeCount = uint32_t(f.strikes.size()); h.pageCount = 1;
            std::vector<FontCodepoint> cps;
            for (uint32_t g = 1; g < f.codepoints.size(); ++g) { if (f.codepoints[g]) { cps.push_back({ f.codepoints[g], g }); } }
            std::sort(cps.begin(), cps.end(), [](const FontCodepoint& a, const FontCodepoint& b) { return a.codepoint < b.codepoint; });
            h.codepointCount = uint32_t(cps.size());
            std::vector<uint8_t> o(sizeof(h));
            auto put = [&](const void* p, size_t n) { o.insert(o.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n); };
            put(f.strikes.data(), f.strikes.size() * sizeof(FontStrike));
            put(f.glyphs.data(), f.glyphs.size() * sizeof(FontGlyph));
            put(f.rects.data(), f.rects.size() * sizeof(FontGlyphRect));
            put(cps.data(), cps.size() * sizeof(FontCodepoint));
            const uint32_t dataOffset = uint32_t(o.size() + sizeof(FontPage) + 3) & ~3u;
            const FontPage p{ FontPageEncoding::RAW, uint32_t(TextureFormat::R8_UNORM), f.pageWidth, f.pageHeight, 1, dataOffset, f.pageWidth * f.pageHeight };
            put(&p, sizeof(p));
            o.resize(dataOffset, 0);
            put(f.page.data(), f.page.size());
            h.fileSize = uint32_t(o.size());
            std::memcpy(o.data(), &h, sizeof(h));
            return o;
        }

        class UiBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr int TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~UiBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[ui] size must be 640x360\n"); return false; }
                if (!renderer.create()) { YR_LOG("[ui] renderer\n"); return false; }
                const char* noBatch = std::getenv("YR_UI_NOBATCH");
                renderer.setBatching(!(noBatch && noBatch[0] == '1'));
                if (!loadDocument() || !makeFonts()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[ui] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                label = root.find("label");
                if (!label) { YR_LOG("[ui] no label\n"); return false; }

                const Font* bitmapChain[1] = { &fontF1 };
                TextLayoutOptions o;
                o.fonts = bitmapChain; o.fontCount = 1; o.mode = FontStrikeMode::BITMAP; o.size = 16.0f;
                if (layBitmap.layout("AB", 2, o) != TextLayout::Result::OK) { YR_LOG("[ui] layout bitmap\n"); return false; }
                const Font* sdfChain[1] = { &fontF2 };
                TextLayoutOptions s;
                s.fonts = sdfChain; s.fontCount = 1; s.mode = FontStrikeMode::SDF; s.size = 64.0f;
                if (laySdf.layout("O", 1, s) != TextLayout::Result::OK || laySdf.quads().size() != 1) { YR_LOG("[ui] layout sdf\n"); return false; }
                target.setRecorder(this);
                YR_LOG("[ui] batching %d\n", int(renderer.batching()));
                return true;
            }

            void update(uint32_t frame) override {
                root.update();
                root.buildDrawList(&list);
                // 글자는 목록 끝에(label 의 클립 아래). 더하면 목록이 바뀌므로 다음 프레임에 루트가 다시 채웁니다.
                const ui::Rect& r = label->rect();
                list.addGlyphs(*label, layBitmap, fontsF1, 1, r.x + 8, r.y + 8, 0xFFFFFFFFu);
                list.addGlyphs(*label, laySdf, fontsF2, 1, r.x + 110, r.y + 6, 0xFF40E0FFu);
                if (frame == 1) { YR_LOG("[ui] items %u runs %u\n", list.itemCount(), list.runCount()); }
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.width != 640 || img.height != 360 || img.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[ui] f%u readback %u\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0, checked = 0;
                auto expect = [&](int x, int y, float r, float g, float b, const char* what) {
                    const uint8_t* p = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                    const float e[3] = { r, g, b };
                    ++checked;
                    for (int c = 0; c < 3; ++c) {
                        if (std::abs(int(p[c]) - int(std::lround(e[c]))) > TOLERANCE) {
                            if (fails < 12) { YR_LOG("[ui] f%u %s (%d,%d) got %u %u %u want %.0f %.0f %.0f\n", frame, what, x, y, p[0], p[1], p[2], r, g, b); }
                            ++fails;
                            return;
                        }
                    }
                };
                auto blend = [](float src, float a8, float dst) { const float a = a8 / 255.0f; return src * a + dst * (1.0f - a); };

                expect(5, 5, CLEAR[0], CLEAR[1], CLEAR[2], "clear");
                // frame 9-slice: 사각형 (20, 20, 300, 180), 여백 8.
                expect(23, 23, 230, 40, 40, "frame top-left");
                expect(316, 23, 40, 200, 60, "frame top-right");
                expect(23, 196, 40, 80, 230, "frame bottom-left");
                expect(316, 196, 230, 210, 40, "frame bottom-right");
                expect(170, 23, 150, 150, 150, "frame top");
                expect(170, 196, 150, 150, 150, "frame bottom");
                expect(23, 110, 90, 90, 90, "frame left");
                expect(316, 110, 90, 90, 90, "frame right");
                expect(300, 40, 240, 240, 240, "frame center");
                // 내용 상자 (32, 32)~(308, 188).
                expect(100, 80, 0x40, 0xC0, 0x80, "inside");
                expect(170, 110, 0x20, 0x40, 0xFF, "spun center");
                expect(170, 62, 0x20, 0x40, 0xFF, "spun top");
                expect(210, 70, 240, 240, 240, "spun outside");
                expect(250, 180, blend(255, 192, 240), blend(128, 192, 240), blend(0, 192, 240), "spill");
                expect(307, 175, blend(255, 192, 240), blend(128, 192, 240), blend(0, 192, 240), "spill clip edge in");
                expect(308, 175, 240, 240, 240, "spill clip edge out");
                expect(250, 195, 150, 150, 150, "spill clipped bottom");
                expect(340, 175, CLEAR[0], CLEAR[1], CLEAR[2], "spill clipped right");
                // turn: 가운데 (510, 85), 30° 시계 방향. 지역 점 L → 화면 c + R(L − c).
                const float cs = std::cos(30.0f * 3.14159265f / 180.0f), sn = std::sin(30.0f * 3.14159265f / 180.0f);
                const struct { float lx; int kind; const char* what; } turnPoints[4] = {
                    { 510, 0, "turn center" }, { 545, 1, "turnchild magenta" }, { 575, 2, "turnchild cyan" }, { 588, 3, "turnchild clipped" },
                };
                for (const auto& t : turnPoints) {
                    const float dx = t.lx - 510.0f;
                    const int x = int(std::floor(510.0f + cs * dx)), y = int(std::floor(85.0f + sn * dx));
                    if (t.kind == 0) { expect(x, y, blend(0x30, 0xC0, CLEAR[0]), blend(0x60, 0xC0, CLEAR[1]), blend(0xFF, 0xC0, CLEAR[2]), t.what); }
                    else if (t.kind == 1) { expect(x, y, 220, 40, 200, t.what); }
                    else if (t.kind == 2) { expect(x, y, 40, 210, 220, t.what); }
                    else { expect(x, y, CLEAR[0], CLEAR[1], CLEAR[2], t.what); }
                }
                // ghost: 사각형 (20, 280, 120, 60), 가운데 기준 1.5 배 → (−10, 265)~(170, 355), 알파 128.
                expect(80, 310, blend(255, 128, CLEAR[0]), blend(255, 128, CLEAR[1]), blend(255, 128, CLEAR[2]), "ghost");
                expect(160, 350, blend(255, 128, CLEAR[0]), blend(255, 128, CLEAR[1]), blend(255, 128, CLEAR[2]), "ghost scaled");
                expect(175, 350, CLEAR[0], CLEAR[1], CLEAR[2], "ghost outside");
                // small: (314, 300, 12, 40), 가로 여백 8 + 8 > 12 → 6 + 6.
                expect(316, 303, 230, 40, 40, "small top-left");
                expect(322, 303, 40, 200, 60, "small top-right");
                expect(316, 320, 90, 90, 90, "small left");
                expect(322, 320, 90, 90, 90, "small right");
                expect(316, 336, 40, 80, 230, "small bottom-left");
                expect(323, 336, 230, 210, 40, "small bottom-right");
                // textbox (420, 280, 200, 60) 배경 #202020.
                expect(430, 330, 0x20, 0x20, 0x20, "textbox");
                // 비트맵 글자: 사각형 안 픽셀마다 텍셀의 덮임으로 흰색을 배경에 블렌드(겹치는 픽셀은 건너뜀).
                const ui::Rect& lr = label->rect();
                const std::vector<GlyphQuad>& quads = layBitmap.quads();
                for (size_t i = 0; i < quads.size(); ++i) {
                    const GlyphQuad& q = quads[i];
                    const int qx = int(lr.x + 8 + q.x), qy = int(lr.y + 8 + q.y);
                    const int tx0 = int(std::lround(q.u0 * 64.0f)), ty0 = int(std::lround(q.v0 * 64.0f));
                    for (int y = 0; y < int(q.height); ++y) {
                        for (int x = 0; x < int(q.width); ++x) {
                            bool shared = false;
                            for (size_t j = 0; j < quads.size(); ++j) {
                                const GlyphQuad& o = quads[j];
                                const float ox = lr.x + 8 + o.x, oy = lr.y + 8 + o.y;
                                shared = shared || (j != i && qx + x >= ox && qx + x < ox + o.width && qy + y >= oy && qy + y < oy + o.height);
                            }
                            if (shared) { continue; }
                            const float cov = float(handF1.page[size_t(ty0 + y) * 64 + size_t(tx0 + x)]);
                            expect(qx + x, qy + y, blend(255, cov, 0x20), blend(255, cov, 0x20), blend(255, cov, 0x20), "bitmap glyph");
                        }
                    }
                }
                // SDF 'O': 원 가운데 = 사각형 가운데, 반지름 = 너비 × 16/40. 아래 끝이 클립(y 340) 밖으로 넘침.
                const GlyphQuad& sq = laySdf.quads()[0];
                const float ccx = lr.x + 110 + sq.x + sq.width * 0.5f, ccy = lr.y + 6 + sq.y + sq.height * 0.5f, rad = sq.width * 16.0f / 40.0f;
                const int ix = int(std::floor(ccx)), inY = int(std::floor(ccy + rad - 8)), outY = int(lr.y + lr.height) + 2;
                const float outDist = std::sqrt((ix + 0.5f - ccx) * (ix + 0.5f - ccx) + (outY + 0.5f - ccy) * (outY + 0.5f - ccy));
                if (!(outDist < rad - 1.5f) || !(ccy + rad > lr.y + lr.height + 4)) {
                    YR_LOG("[ui] SDF geometry: center (%.1f, %.1f) radius %.1f does not cross the clip\n", ccx, ccy, rad);
                    ++fails;
                }
                expect(ix, int(std::floor(ccy)), 255, 0xE0, 0x40, "sdf center");
                expect(ix, inY, 255, 0xE0, 0x40, "sdf inside clip");
                expect(ix, outY, CLEAR[0], CLEAR[1], CLEAR[2], "sdf clipped");

                // 묶음: 그리기 수.
                const uint32_t wantDraws = renderer.batching() ? list.runCount() : list.itemCount();
                if (renderer.lastDrawCount() != wantDraws) {
                    YR_LOG("[ui] f%u draws %u want %u\n", frame, renderer.lastDrawCount(), wantDraws);
                    ++fails;
                }
                YR_LOG("[ui] f%u checked %u, failed %u, items %u runs %u draws %u\n", frame, checked, fails, list.itemCount(), list.runCount(),
                    renderer.lastDrawCount());
                return fails == 0;
            }

        private:
            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_ui_yrpack, yr_gputest_ui_yrpack_size)) {
                        YR_LOG("[ui] attachAssetPack embed (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    // 글 애셋 셋: 묶음 "ut", 압축 안 함 영역 하나.
                    static std::vector<uint8_t> pack;
                    const char* paths[3] = { "ut/menu", "ut/style", "ut/atlas" };
                    const AssetType types[3] = { AssetType::UI_DOCUMENT, AssetType::UI_STYLE, AssetType::UI_ATLAS };
                    const char* texts[3] = { DOC_TEXT, STYLE_TEXT, ATLAS_TEXT };
                    std::string chars("ut", 3);   // 묶음 이름 "ut" + NUL
                    uint32_t pathAt[3];
                    for (int i = 0; i < 3; ++i) { pathAt[i] = uint32_t(chars.size()); chars.append(paths[i]); chars.push_back('\0'); }
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 3 * sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    size_t raw = 0;
                    for (const char* t : texts) { raw += std::strlen(t); }
                    pack.assign(dataAt + raw, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 3, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                    PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                    size_t at = sizeof(h);
                    std::memcpy(pack.data(), &h, sizeof(h));
                    std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                    std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                    uint64_t off = 0;
                    for (int i = 0; i < 3; ++i) {
                        const size_t n = std::strlen(texts[i]);
                        const PackEntry e{ types[i], pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, n };
                        std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                        std::memcpy(pack.data() + dataAt + off, texts[i], n);
                        off += n;
                    }
                    std::memcpy(pack.data() + at, chars.data(), chars.size());
                    if (!attachAssetPack(pack.data(), pack.size())) {
                        YR_LOG("[ui] attachAssetPack text (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(1);
#endif
                assets.addLoader<Texture>();
                assets.addLoader<ui::Atlas>();
                assets.addLoader<ui::StyleSheet>();
                assets.addLoader<ui::Document>();
                AssetReceipt<ui::Document> slot;
                assets.order<ui::Document>("ut/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[ui] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            bool makeFonts() {
                // F1: 비트맵 16px, 'A'·'B'. 페이지 64×64, 값은 텍셀마다 다른 무늬(덮임 비율). glyph 블록의 F1 과 같은 글리프.
                HandFont& a = handF1;
                a.h.unitsPerEm = 1000; a.h.ascent = 800; a.h.descent = -200; a.h.lineGap = 0;
                a.glyphs = { { 625, 50, 1000, 100 }, { 625, 50, 1000, 100 }, { 750, 0, 1000, 100 } };
                a.codepoints = { 0, 'A', 'B' };
                a.strikes = { { FontStrikeMode::BITMAP, 16.0f, 0, 0, 1, 0, 1, 0 } };
                a.rects = { { 0, 40, 2, 8, 12, 1, -12, 0 }, { 0, 2, 3, 8, 12, 1, -12, 0 }, { 0, 12, 3, 9, 12, 0, -12, 0 } };
                a.page.resize(64 * 64);
                for (uint32_t y = 0; y < 64; ++y) { for (uint32_t x = 0; x < 64; ++x) { a.page[y * 64 + x] = uint8_t((x * 29 + y * 53 + x * y) & 255); } }
                // F2: SDF, 'O' = 40×40 사각형 안 중심 (20, 20) 반지름 16, 1 픽셀 = 1/8.
                HandFont& b = handF2;
                b.h.unitsPerEm = 1000; b.h.ascent = 800; b.h.descent = -200;
                b.glyphs = { { 1000, 0, 0, 0 }, { 1000, 0, 0, 0 } };
                b.codepoints = { 0, 'O' };
                b.strikes = { { FontStrikeMode::SDF, 32.0f, 0.5f, 1.0f / 8.0f, 4, 0, 1, 0 } };
                b.rects = { { FONT_NO_PAGE, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 40, 40, -4, -32, 0 } };
                b.page.resize(64 * 64);
                for (uint32_t y = 0; y < 64; ++y) {
                    for (uint32_t x = 0; x < 64; ++x) {
                        const float dx = x + 0.5f - 20.0f, dy = y + 0.5f - 20.0f;
                        const float v = std::clamp(0.5f + (16.0f - std::sqrt(dx * dx + dy * dy)) / 8.0f, 0.0f, 1.0f);
                        b.page[y * 64 + x] = x < 40 && y < 40 ? uint8_t(std::lround(v * 255.0f)) : 0;
                    }
                }
                const HandFont* hs[2] = { &handF1, &handF2 };
                Font* fs[2] = { &fontF1, &fontF2 };
                for (int i = 0; i < 2; ++i) {
                    const std::vector<uint8_t> bytes = writeFont(*hs[i]);
                    FontCreationOptions fo;
                    fo.data = bytes.data(); fo.size = bytes.size();
                    const Font::Result r = Font::create(fo, fs[i]);
                    if (r != Font::Result::OK) { YR_LOG("[ui] Font::create %d -> %d\n", i, int(r)); return false; }
                }
                return true;
            }

            PassGraph* node = nullptr;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Root root;
            AssetRef<ui::Document> document;
            ui::Element* label = nullptr;
            HandFont handF1, handF2;
            Font fontF1, fontF2;
            const Font* fontsF1[1] = { &fontF1 };
            const Font* fontsF2[1] = { &fontF2 };
            TextLayout layBitmap, laySdf;
        };
    }

    GpuTestBlock* createUiBlock() { return new UiBlock(); }
}
