// ui 블록(spec-08a P3): UI 루트 → 그리기 목록 → UI 렌더러를 한 장면에 그리고, 손으로 센 자리의 픽셀을 봅니다(640×360 만).
// 애셋: 아틀라스 텍스처는 EMBED 팩(gputest_ui.yrpack, tests/gpu/textures/ui_atlas.png — panel 9-slice 조각마다 단색, icon 왼쪽 자홍·
//   오른쪽 청록), 문서·스타일·아틀라스 글은 블록이 메모리 팩으로 붙여 애셋 관리자로 만듭니다(의존: 문서 → 스타일 → 아틀라스 → 텍스처).
// 장면(지움 (16, 24, 40)):
//   frame     panel 9-slice(300×180, padding 12, clip). 안에 inside(단색), spill(반투명, 오른쪽 아래로 40 넘침 → 내용 상자에서 잘림),
//             spun(45° 돌린 단색).
//   turn      30° 돌린 반투명 상자(clip). 안의 turnchild(icon) 가 오른쪽으로 넘쳐 돌린 좌표의 클립에서 잘림.
//   ghost     opacity 0.5, scale 1.5. small  12×40 panel(가로 여백이 사각형보다 커서 줄어듦, 가운데 열 없음).
//   field     입력칸(P6, 40×24, padding 4, 비트맵 F1 16px) 글 "ABBA" + 포커스 + 조합 중 "B" → 내용 상자 32 를 넘어 24 밀림(셋째 'B' 는
//             왼쪽이 잘림), 조합 밑줄, 오른쪽 끝에 붙은 캐럿. sel  입력칸(60×24) 글 "AB" 전부 선택(Ctrl+A), 포커스 없음 → 선택 사각형.
//   textbox   clip 상자. 그 안의 label 성분으로 비트맵 글자 "AB"(손 글꼴 F1, 16px)와 SDF 'O'(손 글꼴 F2, 64px, 아래가 넘쳐 잘림)를
//             목록 끝에 더함(DrawList::addGlyphs).
// 검사(성분 차 TOLERANCE 이하): 9-slice 조각 안쪽, 단색·블렌드, 축 정렬 클립의 경계 양쪽 픽셀, 돌린 클립 안·밖, 투명도·배율,
//   줄어든 9-slice, 비트맵 글자(텍셀마다), SDF 원 안·잘린 쪽, 입력칸(잘린 글자 텍셀·밑줄·캐럿·선택·패딩).
//   setup 에서 진짜 TextLayout 의 글자 경계(collectCarets)를 손으로 센 펜 자리와 맞춥니다. 묶음: 그리기 수 = 줄 수(YR_UI_NOBATCH=1 이면 항목 수, 그림은 같아야 함).
#include "yr_gputest.h"
#include "yr_gputest_ui_yrpack.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_system.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/font/yr_font.h"
#include "../../src/font/yr_text_layout.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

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
            "  <input id=\"field\" font=\"ut/f1\" font-mode=\"bitmap\" font-size=\"16\" text=\"ABBA\" background=\"#304050\" width=\"40\" height=\"24\"\n"
            "         padding=\"4\" margin=\"220 0 0 340\" focusable=\"true\"/>\n"
            "  <input id=\"sel\" font=\"ut/f1\" font-mode=\"bitmap\" font-size=\"16\" text=\"AB\" background=\"#304050\" width=\"60\" height=\"24\"\n"
            "         padding=\"4\" margin=\"250 0 0 340\" focusable=\"true\"/>\n"
            "  <panel id=\"values\" anchor=\"top-right\" margin=\"164 20\" width=\"200\" layout=\"column\" gap=\"2\" font=\"ut/f1\" font-mode=\"bitmap\" font-size=\"16\">\n"
            "    <slider id=\"vend\" width=\"200\" height=\"16\" min=\"0\" max=\"10\" step=\"1\" value=\"7\" suffix=\"B\" focusable=\"true\"\n"
            "            background=\"#404040\" fill-color=\"#30a030\" thumb-color=\"#ffffff\" thumb-width=\"4\"/>\n"
            "    <slider id=\"vthumb\" width=\"200\" height=\"16\" value=\"0.25\" value-place=\"thumb\" precision=\"1\" prefix=\"A\"\n"
            "            background=\"#404040\" fill-color=\"#a03030\" thumb-color=\"#ffffff\" thumb-width=\"4\"/>\n"
            "    <slider id=\"vinside\" width=\"200\" height=\"16\" value=\"0\" value-place=\"inside\" value-show=\"active\"\n"
            "            background=\"#404040\" fill-color=\"#3030a0\" thumb-color=\"#ffffff\" thumb-width=\"4\"/>\n"
            "    <progress id=\"vprog\" width=\"200\" height=\"16\" min=\"0\" max=\"4\" value=\"1\" percent=\"true\" background=\"#404040\" fill-color=\"#a0a030\"/>\n"
            "  </panel>\n"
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
            Array<FontGlyph> glyphs;
            Array<uint32_t> codepoints;   // 글리프마다(0 이면 없음)
            Array<FontStrike> strikes;
            Array<FontGlyphRect> rects;   // 굽기 순, 굽기 안 글리프 순
            uint32_t pageWidth = 64, pageHeight = 64;
            Array<uint8_t> page;          // 페이지 하나(RAW R8, 밉 1)
        };

        Array<uint8_t> writeFont(const HandFont& f) {
            FontFileHeader h = f.h;
            h.magic = FONT_FILE_MAGIC; h.version = FONT_FILE_VERSION;
            h.glyphCount = uint32_t(f.glyphs.size()); h.strikeCount = uint32_t(f.strikes.size()); h.pageCount = 1;
            Array<FontCodepoint> cps;
            for (uint32_t g = 1; g < f.codepoints.size(); ++g) { if (f.codepoints[g]) { cps.pushBack({ f.codepoints[g], g }); } }
            yr::sort(cps.begin(), cps.end(), [](const FontCodepoint& a, const FontCodepoint& b) { return a.codepoint < b.codepoint; });
            h.codepointCount = uint32_t(cps.size());
            Array<uint8_t> o(sizeof(h));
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
                if (!makeFonts() || !loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[ui] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                label = root.find("label");
                if (!label) { YR_LOG("[ui] no label\n"); return false; }
                field = dynamic_cast<ui::TextField*>(root.find("field"));
                sel = dynamic_cast<ui::TextField*>(root.find("sel"));
                if (!field || !sel) { YR_LOG("[ui] no input\n"); return false; }
                root.update();
                if (!checkValues()) { return false; }
                if (!checkRemoveInEvent()) { return false; }
                // 입력칸 상태: sel 은 전부 선택(포커스를 옮겨도 남음), field 는 포커스 + 조합 중 'B'
                root.update();
                root.setFocus(sel);
                root.key(Key::LEFT_CONTROL, true);
                root.key(Key::A, true);
                root.key(Key::LEFT_CONTROL, false);
                root.setFocus(field);
                const char32_t comp[1] = { U'B' };
                root.compose(comp, 1, 1);
                if (field->text() != "ABBA" || sel->text() != "AB") { YR_LOG("[ui] input text\n"); return false; }

                const Font* bitmapChain[1] = { &fontF1 };
                TextLayoutOptions o;
                o.fonts = bitmapChain; o.fontCount = 1; o.mode = FontStrikeMode::BITMAP; o.size = 16.0f;
                if (layBitmap.layout("AB", 2, o) != TextLayout::Result::OK) { YR_LOG("[ui] layout bitmap\n"); return false; }
                const Font* sdfChain[1] = { &fontF2 };
                TextLayoutOptions s;
                s.fonts = sdfChain; s.fontCount = 1; s.mode = FontStrikeMode::SDF; s.size = 64.0f;
                if (laySdf.layout("O", 1, s) != TextLayout::Result::OK || laySdf.quads().size() != 1) { YR_LOG("[ui] layout sdf\n"); return false; }
                // 글자 경계(P6): "ABBA" 의 펜 = 0, 10, 22, 34, 44(A 전진 625, B 750 / 1000 × 16), 기준선 12.8, 바이트 자리 0~4
                {
                    TextLayoutOptions c = o;
                    c.collectCarets = true;
                    TextLayout lay;
                    const float pens[5] = { 0, 10, 22, 34, 44 };
                    bool ok = lay.layout("ABBA", 4, c) == TextLayout::Result::OK && lay.carets().size() == 5;
                    for (size_t i = 0; ok && i < 5; ++i) {
                        const TextCaret& k = lay.carets()[i];
                        ok = k.textOffset == i && std::fabs(k.x - pens[i]) < 1e-3f && std::fabs(k.y - 12.8f) < 1e-3f;
                    }
                    TextLayout off;
                    ok = ok && off.layout("ABBA", 4, o) == TextLayout::Result::OK && off.carets().empty();   // 끄면 안 모음
                    TextLayout none;
                    ok = ok && none.layout("", 0, c) == TextLayout::Result::OK && none.carets().size() == 1 && none.carets()[0].x == 0.0f;
                    if (!ok) { YR_LOG("[ui] carets\n"); return false; }
                }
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
                const Array<GlyphQuad>& quads = layBitmap.quads();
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

                // 입력칸 field: 사각형 (340, 220, 40, 24), 내용 상자 (344, 224) 너비 32. 보이는 글 "ABBAB"(조합 B) 펜 0·10·22·34·44·56,
                // 밀기 56 − 32 = 24. 글자 꼭대기 = 반올림(12.8) − 12 = 1 → 225 부터.
                const float bgR = 0x30, bgG = 0x40, bgB = 0x50;
                expect(342, 230, bgR, bgG, bgB, "field padding left");
                {
                    // 셋째 글자 'B'(펜 22 → −2): 왼쪽 2 열이 잘려 344 = 텍셀 (12 + 2, 3 + 5)
                    const float cov = float(handF1.page[size_t(3 + 5) * 64 + 14]);
                    expect(344, 230, blend(255, cov, bgR), blend(255, cov, bgG), blend(255, cov, bgB), "field clipped glyph");
                }
                // 조합 밑줄: 기준선 236.8 + 1 → 줄 238, 펜 44 − 24 = 20 → 364 ~ 375. 확정 글 아래는 없음.
                expect(366, 238, 255, 255, 255, "field underline");
                expect(350, 238, bgR, bgG, bgB, "field no underline");
                // 캐럿: 56 − 24 = 32 = 끝 → 상자 안쪽 375 에 붙음(줄 224 ~ 239)
                expect(375, 226, 255, 255, 255, "field caret");
                expect(375, 239, 255, 255, 255, "field caret bottom");
                expect(377, 230, bgR, bgG, bgB, "field padding right");
                // sel: 내용 상자 (344, 254), "AB" 펜 0 ~ 22 전부 선택(기본 #3366CC80). 'A' 는 펜 + 1 부터라 344 열은 선택만.
                expect(344, 256, blend(0x33, 0x80, bgR), blend(0x66, 0x80, bgG), blend(0xCC, 0x80, bgB), "sel selection");
                expect(366, 256, bgR, bgG, bgB, "sel after selection");

                // 값 글 줄(spec-28 UV): vend 값 5/10 → 막대(200 − 칸 48) 왼쪽은 채움, 칸 안 왼쪽 끝 아래(글 밖)는 배경.
                // vinside 는 active(hover 없음) → 막대 가운데에 글을 안 그림(값 0 → 배경). vprog 25% → 채움 끝 앞·뒤.
                expect(int(vendAt.x) + 4, int(vendAt.y), 0x30, 0xA0, 0x30, "vend fill");
                expect(int(vendAt.x) + 150, int(vendAt.y), 0x40, 0x40, 0x40, "vend bar empty");
                expect(int(vinsideAt.x) + 100, int(vinsideAt.y), 0x40, 0x40, 0x40, "vinside no text");
                // vthumb: 값 글 "A0.2"(40 픽셀)를 손잡이 가운데(51)에 맞춤 → 'A' 가 채움 위 x 36 에(채움 색과 달라야 함).
                {
                    const uint8_t* p = px + size_t(vthumbTextAt.y) * img.rowBytes + size_t(vthumbTextAt.x) * 4;
                    ++checked;
                    if (std::abs(int(p[0]) - 0xA0) + std::abs(int(p[1]) - 0x30) + std::abs(int(p[2]) - 0x30) < 20) {
                        YR_LOG("[ui] f%u vthumb text not over the thumb (%d,%d) got %u %u %u\n", frame, int(vthumbTextAt.x), int(vthumbTextAt.y), p[0], p[1], p[2]);
                        ++fails;
                    }
                }
                expect(int(vprogAt.x) + 10, int(vprogAt.y), 0xA0, 0xA0, 0x30, "vprog fill");
                expect(int(vprogAt.x) + 60, int(vprogAt.y) - 7, 0x40, 0x40, 0x40, "vprog empty");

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
            /// 값 글·직접 입력(spec-28 UV) CPU 검사. 실패면 이유를 남기고 false.
            bool checkValues() {
                ui::Slider* vend = dynamic_cast<ui::Slider*>(root.find("vend"));
                ui::Slider* vthumb = dynamic_cast<ui::Slider*>(root.find("vthumb"));
                ui::Slider* vinside = dynamic_cast<ui::Slider*>(root.find("vinside"));
                ui::Progress* vprog = dynamic_cast<ui::Progress*>(root.find("vprog"));
                if (!vend || !vthumb || !vinside || !vprog) { YR_LOG("[ui] values: no elements\n"); return false; }
                int bad = 0;
                auto fail = [&](const char* what) {
                    YR_LOG("[ui] values: %s\n", what);
                    ++bad;
                };
                // 형식 글: 정수 step 은 정수, suffix·prefix, 백분율(precision 없으면 0).
                if (vend->shownText() != "7B") { fail("vend text"); }
                if (vthumb->shownText() != "A0.2" && vthumb->shownText() != "A0.3") { fail("vthumb text"); }
                if (vprog->shownText() != "25%") { fail("vprog text"); }
                {
                    ui::ValueFormat f;
                    String out;
                    f.precision = 2;
                    f.write(3.14159f, 0, 1, &out);
                    if (out != "3.14") { fail("format precision"); }
                    f.scientificAbove = 1000;
                    f.write(12345.0f, 0, 1, &out);
                    if (out != "1.23e+04") { fail("format scientific"); }
                    f.scientificAbove = 0;
                    f.write(0.5f, 0, 1, &out);
                    if (out != "5.00e-01") { fail("format scientific always"); }
                    f.write(0.0f, 0, 1, &out);
                    if (out != "0.00e+00") { fail("format scientific always zero"); }
                    f.scientificAbove = 1e7f;
                    f.prefix = "x=";
                    f.suffix = " m";
                    f.write(-2.0f, 0, 1, &out);
                    if (out != "x=-2.00 m") { fail("format prefix suffix"); }
                    f.percent = true;
                    f.precision = 1;
                    f.write(3.0f, 2, 6, &out);
                    if (out != "x=25.0% m") { fail("format percent"); }
                    f.write(3.0f, 2, 2, &out);
                    if (out != "x=0.0% m") { fail("format percent empty range"); }
                    String num;
                    f.writeNumber(7.25f, &num);
                    if (num != "7.2" && num != "7.3") { fail("format number only"); }
                }
                auto center = [](const ui::Element* e) { return vec2(e->rect().x + e->rect().width * 0.5f, e->rect().y + e->rect().height * 0.5f); };
                auto fieldOf = [](ui::Slider* s) { return s->childCount() > 0 ? dynamic_cast<ui::TextField*>(s->child(0)) : nullptr; };
                auto commit = [&](ui::Slider* s, const char* text) {
                    ui::TextField* f = fieldOf(s);
                    if (!f) { return false; }
                    f->setProperty("text", text);
                    root.key(Key::ENTER, true);
                    root.key(Key::ENTER, false);
                    root.update();
                    return !s->editing();
                };
                // ① end 칸 누름 → 입력 모드(값은 그대로 — 끌기 아님), "12" → 범위로 잘라 10, CHANGE.
                int changes = 0;
                vend->setEventHandler([&changes](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { ++changes; }
                    return false;
                });
                {
                    const ui::Rect r = vend->rect();
                    const vec2 cell(r.x + r.width - 10, r.y + r.height * 0.5f);
                    root.pointerMove(-1, cell);
                    root.pointerDown(-1, cell);
                    root.pointerUp(-1, cell);
                    root.update();
                    if (!vend->editing() || vend->value() != 7.0f || !vend->hasClass("editing") || !fieldOf(vend) || !fieldOf(vend)->hasClass("value-input") ||
                        fieldOf(vend)->text() != "7") {
                        fail("end cell press");
                    }
                    if (!commit(vend, "12") || vend->value() != 10.0f || changes != 1 || vend->shownText() != "10B" || vend->hasClass("editing")) { fail("commit clamp"); }
                }
                // ② 포커스 + CONFIRM → 입력, "3.4" → step 1 에 맞춰 3.
                root.setFocus(vend);
                root.navigate(ui::Navigation::CONFIRM);
                root.update();
                if (!vend->editing() || !commit(vend, "3.4") || vend->value() != 3.0f) { fail("focus confirm"); }
                // ③ 입력 중 포커스를 잃으면 확정("5").
                root.setFocus(vend);
                root.navigate(ui::Navigation::CONFIRM);
                root.update();
                if (ui::TextField* f = fieldOf(vend)) { f->setProperty("text", "5"); }
                root.setFocus(nullptr);
                root.update();
                if (vend->editing() || vend->value() != 5.0f) { fail("blur commits"); }
                // ④ 마우스로 0.4 초 안에 두 번 누름 → 입력, Escape → 취소(값은 두 번째 누름 자리 그대로).
                {
                    const vec2 c = center(vthumb);
                    root.pointerMove(-1, c);
                    root.pointerDown(-1, c);
                    root.pointerUp(-1, c);
                    const float afterClick = vthumb->value();
                    root.pointerDown(-1, c);
                    root.pointerUp(-1, c);
                    root.update();
                    if (!vthumb->editing()) { fail("double click"); }
                    if (ui::TextField* f = fieldOf(vthumb)) { f->setProperty("text", "0.9"); }
                    root.key(Key::ESCAPE, true);
                    root.key(Key::ESCAPE, false);
                    root.update();
                    if (vthumb->editing() || vthumb->value() != afterClick) { fail("escape cancels"); }
                    vthumb->setValue(0.25f);
                }
                // ⑤ 터치로 0.5 초 넘게 누른 뒤 뗌 → 누른 자리로 옮긴 값을 되돌리고 입력, 못 읽는 글은 그대로.
                {
                    const vec2 c = center(vinside);
                    root.pointerDown(3, c);
                    if (vinside->value() == 0.0f) { fail("touch press moves value"); }
                    sleepFor(Duration::ms(550));
                    root.pointerUp(3, c);
                    root.update();
                    if (!vinside->editing() || vinside->value() != 0.0f) { fail("long press"); }
                    if (!commit(vinside, "abc") || vinside->value() != 0.0f) { fail("unreadable keeps value"); }
                    // 짧게 누름은 입력이 아님(값만 옮김).
                    root.pointerDown(4, c);
                    root.pointerUp(4, c);
                    root.update();
                    if (vinside->editing()) { fail("short touch is not edit"); }
                    vinside->setValue(0.0f);
                }
                // ⑦ value-edit="false"(E7): end 칸 누름·CONFIRM·마우스 두 번·터치 길게 누름 모두 입력 모드가 아님. 두 번·길게는 보통 끌기.
                {
                    for (ui::Slider* s : { vend, vthumb, vinside }) { s->setProperty("value-edit", "false"); }
                    root.update();
                    const ui::Rect r = vend->rect();
                    const vec2 cell(r.x + r.width - 10, r.y + r.height * 0.5f);
                    root.pointerMove(-1, cell);
                    root.pointerDown(-1, cell);
                    root.pointerUp(-1, cell);
                    root.update();
                    if (vend->editing() || vend->value() != 5.0f) { fail("no edit: end cell"); }
                    root.setFocus(vend);
                    root.navigate(ui::Navigation::CONFIRM);
                    root.update();
                    if (vend->editing()) { fail("no edit: confirm"); }
                    root.setFocus(nullptr);
                    const vec2 c = center(vthumb);
                    root.pointerMove(-1, c);
                    root.pointerDown(-1, c);
                    root.pointerUp(-1, c);
                    root.pointerDown(-1, c);
                    root.pointerUp(-1, c);
                    root.update();
                    if (vthumb->editing()) { fail("no edit: double click"); }
                    const vec2 ci = center(vinside);
                    root.pointerDown(5, ci);
                    const float moved = vinside->value();
                    sleepFor(Duration::ms(550));
                    root.pointerUp(5, ci);
                    root.update();
                    if (vinside->editing() || vinside->value() != moved || moved == 0.0f) { fail("no edit: long press drags"); }
                    for (ui::Slider* s : { vend, vthumb, vinside }) { s->setProperty("value-edit", "true"); }
                    vthumb->setValue(0.25f);
                    vinside->setValue(0.0f);
                    root.update();
                }
                // ⑧ end 칸에 아무것도 나올 수 없으면 칸이 없음(E15): 글꼴 없음, 또는 value-show never + value-edit false.
                //    오른쪽 끝(옛 칸 자리)을 누르면 막대를 누른 것이라 값이 끝(10)으로 감 — 칸이 있으면 누름만 먹고 값은 그대로.
                {
                    auto pressEnd = [&]() {
                        root.update();
                        const ui::Rect r = vend->rect();
                        const vec2 end(r.x + r.width - 1, r.y + r.height * 0.5f);
                        root.pointerMove(-1, end);
                        root.pointerDown(-1, end);
                        root.pointerUp(-1, end);
                        root.update();
                        return vend->value();
                    };
                    vend->setProperty("font", "");
                    const float noFont = pressEnd();
                    if (vend->editing() || noFont != 10.0f) { fail("no font: end cell still there"); }
                    vend->setValue(5.0f);
                    vend->setProperty("font", "ut/f1");
                    vend->setProperty("value-show", "never");
                    vend->setProperty("value-edit", "false");
                    const float neverShown = pressEnd();
                    if (vend->editing() || neverShown != 10.0f) { fail("never + no edit: end cell still there"); }
                    vend->setValue(5.0f);
                    vend->setProperty("value-show", "never");
                    vend->setProperty("value-edit", "true");
                    const float editable = pressEnd();   // 입력은 열려 있으니 칸이 남아 누르면 입력 모드
                    if (!vend->editing() || editable != 5.0f) { fail("never + edit: end cell gone"); }
                    root.key(Key::ESCAPE, true);
                    root.key(Key::ESCAPE, false);
                    root.update();
                    vend->setProperty("value-show", "always");
                    vend->setValue(5.0f);
                    root.update();
                    if (vend->editing()) { fail("e15 restore"); }
                }
                // ⑥ active: hover 일 때만(그림 검사는 hover 없는 끝 상태에서 글이 없음을 봄).
                root.pointerMove(-1, center(vinside));
                if (!vinside->hasClass("hover")) { fail("hover"); }
                root.pointerMove(-1, vec2(5, 5));
                root.setFocus(nullptr);
                vend->setEventHandler(nullptr);
                root.update();
                vendAt = vec2(vend->rect().x, vend->rect().y + vend->rect().height * 0.5f);
                vthumbTextAt = vec2(vthumb->rect().x + 2 + 0.25f * 196 - 15, vthumb->rect().y + 8);
                vinsideAt = vec2(vinside->rect().x, vinside->rect().y + vinside->rect().height * 0.5f);
                vprogAt = vec2(vprog->rect().x, vprog->rect().y + vprog->rect().height * 0.5f);
                if (bad == 0) { YR_LOG("[ui] values ok\n"); }
                return bad == 0;
            }

            /// 앱 요청 E17: CLICK 안에서 판의 자식을 childCount 로 돌며 모두 지우고(removeChild) 새로 넣은 뒤 숨긴 바깥 판을 보이면,
            /// 지운 자식이 그 입력 함수 끝까지 자식 목록에 남아 돌기가 끝나지 않았음(앱은 멈춰 판이 안 보임). 지운 자식은 목록·배치에서
            /// 바로 빠지고, 새 자식은 그 이벤트 뒤 update 에서 놓이고 그려져야 함. 열고 닫기를 두 번(두 번째부터 지울 자식이 있음).
            bool checkRemoveInEvent() {
                ui::Element* top = root.top();
                ui::Element* opener = top->addChild("button");
                ui::Element* outer = top->addChild("panel");
                if (!opener || !outer) { YR_LOG("[ui] e17: addChild\n"); return false; }
                opener->setProperty("width", "40");
                opener->setProperty("height", "20");
                opener->setProperty("anchor", "bottom-right");
                outer->setProperty("width", "120");
                outer->setProperty("height", "fit");
                outer->setProperty("anchor", "bottom-left");
                outer->setProperty("visible", "false");
                ui::Element* inner = outer->addChild("panel");
                inner->setProperty("width", "fill");
                inner->setProperty("layout", "column");
                int bad = 0;
                auto fail = [&](const char* what, int round) {
                    YR_LOG("[ui] e17 round %d: %s\n", round, what);
                    ++bad;
                };
                const size_t ITEMS = 3;
                bool spun = false;      // 지우기 돌기가 상한에 닿음(고치기 전: 끝나지 않던 돌기)
                bool countNow = true;   // 지운 뒤 그 자리에서 자식 수가 0
                opener->setEventHandler([&](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    size_t guard = 0;
                    while (inner->childCount() > 0 && guard < 64) {
                        inner->removeChild(inner->child(inner->childCount() - 1));
                        ++guard;
                    }
                    spun = spun || guard >= 64;
                    countNow = countNow && inner->childCount() == 0;
                    for (size_t i = 0; i < ITEMS; ++i) {
                        ui::Element* b = inner->addChild("button");
                        b->setProperty("width", "fill");
                        b->setProperty("height", "20");
                    }
                    outer->setProperty("visible", "true");
                    return true;
                });
                root.update();
                const vec2 at(opener->rect().x + opener->rect().width * 0.5f, opener->rect().y + opener->rect().height * 0.5f);
                for (int round = 1; round <= 2; ++round) {
                    spun = false;
                    countNow = true;
                    root.pointerMove(-1, at);
                    root.pointerDown(-1, at);
                    root.pointerUp(-1, at);
                    root.update();
                    if (spun) { fail("remove loop did not end (removed child stays in childCount)", round); }
                    if (!countNow) { fail("childCount not 0 right after removeChild", round); }
                    if (inner->childCount() != ITEMS) { fail("child count after flush", round); }
                    if (outer->rect().height < float(ITEMS * 20) || outer->rect().width <= 0) { fail("outer panel not laid out", round); }
                    for (size_t i = 0; i < inner->childCount(); ++i) {
                        ui::Element* b = inner->child(i);
                        vec2 local;
                        if (b->rect().height <= 0 || b->rect().width <= 0) { fail("new child has no rect", round); }
                        if (!b->toLocal(vec2(b->rect().x + 1, b->rect().y + 1), &local)) { fail("new child not placed (not drawn)", round); }
                    }
                    outer->setProperty("visible", "false");   // 닫기(입력 밖)
                    root.update();
                }
                // 뒤 그림 검사가 그대로이게 걷어 냄(입력 밖이라 바로 버림).
                root.pointerMove(-1, vec2(5, 5));
                top->removeChild(outer);
                top->removeChild(opener);
                root.update();
                if (bad == 0) { YR_LOG("[ui] e17 remove in event ok\n"); }
                return bad == 0;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_ui_yrpack, yr_gputest_ui_yrpack_size)) {
                        YR_LOG("[ui] attachAssetPack embed (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    // 글 애셋 셋: 묶음 "ut", 압축 안 함 영역 하나.
                    static Array<uint8_t> pack;
                    // 입력칸 글꼴(P6): 손 글꼴 F1 의 .yrfont 바이트
                    static Array<uint8_t> fontBytes;
                    fontBytes = writeFont(handF1);
                    const char* paths[4] = { "ut/f1", "ut/menu", "ut/style", "ut/atlas" };   // 형식 번호 순(FONT 가 앞)
                    const AssetType types[4] = { AssetType::FONT, AssetType::UI_DOCUMENT, AssetType::UI_STYLE, AssetType::UI_ATLAS };
                    const uint8_t* datas[4] = { fontBytes.data(), reinterpret_cast<const uint8_t*>(DOC_TEXT), reinterpret_cast<const uint8_t*>(STYLE_TEXT),
                                                reinterpret_cast<const uint8_t*>(ATLAS_TEXT) };
                    const size_t sizes[4] = { fontBytes.size(), std::strlen(DOC_TEXT), std::strlen(STYLE_TEXT), std::strlen(ATLAS_TEXT) };
                    String chars("ut", 3);   // 묶음 이름 "ut" + NUL
                    uint32_t pathAt[4];
                    for (int i = 0; i < 4; ++i) { pathAt[i] = uint32_t(chars.size()); chars.append(paths[i]); chars.pushBack('\0'); }
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 4 * sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    size_t raw = 0;
                    for (size_t n : sizes) { raw += n; }
                    pack.assign(dataAt + raw, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 4, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                    PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                    size_t at = sizeof(h);
                    std::memcpy(pack.data(), &h, sizeof(h));
                    std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                    std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                    uint64_t off = 0;
                    for (int i = 0; i < 4; ++i) {
                        const size_t n = sizes[i];
                        const PackEntry e{ types[i], pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, n };
                        std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                        std::memcpy(pack.data() + dataAt + off, datas[i], n);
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
                assets.addLoader<Font>();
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
                        const float v = yr::clamp(0.5f + (16.0f - std::sqrt(dx * dx + dy * dy)) / 8.0f, 0.0f, 1.0f);
                        b.page[y * 64 + x] = x < 40 && y < 40 ? uint8_t(std::lround(v * 255.0f)) : 0;
                    }
                }
                const HandFont* hs[2] = { &handF1, &handF2 };
                Font* fs[2] = { &fontF1, &fontF2 };
                for (int i = 0; i < 2; ++i) {
                    const Array<uint8_t> bytes = writeFont(*hs[i]);
                    FontCreationOptions fo;
                    fo.data = bytes.data(); fo.size = bytes.size();
                    const Font::Result r = Font::create(fo, fs[i]);
                    if (r != Font::Result::OK) { YR_LOG("[ui] Font::create %d -> %d\n", i, int(r)); return false; }
                }
                return true;
            }

            PassGraph* node = nullptr;
            vec2 vendAt, vinsideAt, vprogAt, vthumbTextAt;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Root root;
            AssetRef<ui::Document> document;
            ui::Element* label = nullptr;
            ui::TextField* field = nullptr;
            ui::TextField* sel = nullptr;
            HandFont handF1, handF2;
            Font fontF1, fontF2;
            const Font* fontsF1[1] = { &fontF1 };
            const Font* fontsF2[1] = { &fontF2 };
            TextLayout layBitmap, laySdf;
        };
    }

    GpuTestBlock* createUiBlock() { return new UiBlock(); }
}
