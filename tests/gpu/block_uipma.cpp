// uipma 블록(앱 요청 E43): UI 의 미리 곱한 알파 그림 — <atlas pma="true"> 와 ui::Quad::pma.
// 왼쪽 반은 곱하지 않은 알파, 오른쪽 반은 같은 것을 320 옮겨 미리 곱한 알파로 그려 픽셀을 맞댑니다(지움 (16, 24, 40), 640×360).
//   icon   아틀라스 텍스처(u/atlas.tex, 불투명)를 pma 없는 아틀라스와 pma="true" 아틀라스로(투명도 0.5, 반투명 tint) — 문서 → 스타일 → 아틀라스 길.
//   turn   30° 돌린 clip 상자. 안의 leaf 에 텍셀 넷(알파 1/5·2/5·3/5·1, 묶기 inset 으로 텍셀 하나씩)을 Quad 로 더함 — 돌린 클립의 부분 덮임.
//   addScreen 으로 넣은 텍셀 하나.
// 아래쪽(y 300): 색이 알파보다 큰 텍셀(알파 0·1/5)을 pma 로 — CPU 기준(텍스처 × 색 × 알파 + 바탕 × (1 − 알파)).
// 검사: 두 쪽의 차 TOLERANCE 이하, 기준 값, 그린 자리, 줄(Run)의 pma 와 그리기 수, Atlas::parse 의 pma 값(없음·true·false·틀린 값).
#include "yr_gputest.h"
#include "yr_gputest_ui_yrpack.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/platform/yr_file.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        const uint8_t CLEAR[3] = { 16, 24, 40 };

        const char* const DOC_TEXT =
            "<ui reference=\"640 360\" style=\"up/style\">\n"
            "  <box id=\"icon0\" class=\"plain\" width=\"64\" height=\"64\" margin=\"20 0 0 20\" opacity=\"0.5\"/>\n"
            "  <box id=\"icon1\" class=\"pma\" width=\"64\" height=\"64\" margin=\"20 0 0 340\" opacity=\"0.5\"/>\n"
            "  <box id=\"turn0\" width=\"120\" height=\"80\" margin=\"120 0 0 100\" rotation=\"30\" clip=\"true\">\n"
            "    <box id=\"leaf0\" width=\"160\" height=\"120\" margin=\"-20 0 0 -20\" opacity=\"0.8\"/>\n"
            "  </box>\n"
            "  <box id=\"turn1\" width=\"120\" height=\"80\" margin=\"120 0 0 420\" rotation=\"30\" clip=\"true\">\n"
            "    <box id=\"leaf1\" width=\"160\" height=\"120\" margin=\"-20 0 0 -20\" opacity=\"0.8\"/>\n"
            "  </box>\n"
            "  <box id=\"glow\" width=\"80\" height=\"40\" margin=\"300 0 0 20\" opacity=\"0.5\"/>\n"
            "</ui>\n";
        const char* const STYLE_TEXT =
            "<style>\n"
            "  <rule select=\".plain\" image=\"up/plain#icon\" tint=\"#ff80ffc0\"/>\n"
            "  <rule select=\".pma\" image=\"up/pma#icon\" tint=\"#ff80ffc0\"/>\n"
            "</style>\n";
        const char* const PLAIN_TEXT = "<atlas texture=\"u/atlas.tex\"><region name=\"icon\" rect=\"32 0 16 16\"/></atlas>\n";
        const char* const PMA_TEXT = "<atlas texture=\"u/atlas.tex\" pma=\"true\"><region name=\"icon\" rect=\"32 0 16 16\"/></atlas>\n";

        /// 텍셀 넷(곱하지 않은 값): 알파 k/5, 색은 5 의 배수라 곱한 값이 정확함.
        const uint8_t STRAIGHT[4][4] = { { 250, 100, 50, 51 }, { 40, 220, 150, 102 }, { 200, 200, 20, 153 }, { 60, 90, 240, 255 } };
        /// 색이 알파보다 큰 텍셀 둘.
        const uint8_t GLOW[2][4] = { { 200, 120, 60, 0 }, { 150, 220, 90, 51 } };
        constexpr uint32_t QUAD_COLOR = 0xC0FF80E0u;   // 알파 192

        class UiPmaBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr int TOLERANCE = 1;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~UiPmaBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[uipma] size must be 640x360\n"); return false; }
                if (!parses()) { return false; }
                if (!renderer.create()) { YR_LOG("[uipma] renderer\n"); return false; }
                uint8_t pixels[3][4 * 4] = {};
                for (int i = 0; i < 4; ++i) {
                    std::memcpy(pixels[0] + i * 4, STRAIGHT[i], 4);
                    for (int c = 0; c < 3; ++c) { pixels[1][i * 4 + c] = uint8_t(uint32_t(STRAIGHT[i][c]) * STRAIGHT[i][3] / 255); }
                    pixels[1][i * 4 + 3] = STRAIGHT[i][3];
                    std::memcpy(pixels[2] + i * 4, GLOW[i & 1], 4);
                }
                for (int i = 0; i < 3; ++i) {
                    TextureCreationOptions to;
                    to.format = TextureFormat::RGBA8_UNORM;
                    to.width = 4;
                    to.height = 1;
                    to.data = pixels[i];
                    textures[i] = Graphics::createTexture(to);
                    if (!textures[i]) { YR_LOG("[uipma] texture %d\n", i); return false; }
                }
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[uipma] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                leaf[0] = root.find("leaf0");
                leaf[1] = root.find("leaf1");
                glow = root.find("glow");
                if (!leaf[0] || !leaf[1] || !glow) { YR_LOG("[uipma] elements\n"); return false; }
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t) override {
                root.update();
                root.buildDrawList(&list);
                for (int side = 0; side < 2; ++side) {
                    const ui::Rect r = leaf[side]->rect();
                    for (int i = 0; i < 4; ++i) {
                        list.add(*leaf[side], texel(textures[side], i, side == 1, ui::Rect{ r.x + float(i % 2) * 80, r.y + float(i / 2) * 60, 80, 60 }));
                    }
                    list.addScreen(texel(textures[side], 1, side == 1, ui::Rect{ side * 320.0f + 240, 20, 40, 40 }));
                }
                const ui::Rect g = glow->rect();
                for (int i = 0; i < 2; ++i) { list.add(*glow, texel(textures[2], i, true, ui::Rect{ g.x + float(i) * 40, g.y, 40, 40 })); }
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.width != 640 || img.height != 360 || img.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[uipma] f%u readback %u\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0, drawn[3] = {};
                int maxPair = 0, maxGlow = 0;
                for (int y = 0; y < 290; ++y) {
                    for (int x = 0; x < 320; ++x) {
                        const uint8_t* a = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                        const uint8_t* b = a + 320 * 4;
                        int diff = 0, clear = 0;
                        for (int c = 0; c < 3; ++c) {
                            diff = yr::max(diff, std::abs(int(a[c]) - int(b[c])));
                            clear = yr::max(clear, std::abs(int(a[c]) - int(CLEAR[c])));
                        }
                        if (clear > 8) { ++drawn[y >= 90 ? 2 : x < 100 ? 0 : 1]; }
                        maxPair = yr::max(maxPair, diff);
                        if (diff > TOLERANCE && ++fails <= 8) {
                            YR_LOG("[uipma] f%u pair (%d,%d) straight %u %u %u pma %u %u %u\n", frame, x, y, a[0], a[1], a[2], b[0], b[1], b[2]);
                        }
                    }
                }
                const float alpha = std::round(float(QUAD_COLOR >> 24) * 0.5f) / 255.0f;
                for (int i = 0; i < 2; ++i) {
                    const uint8_t* p = px + size_t(320) * img.rowBytes + size_t(40 + i * 40) * 4;
                    for (int c = 0; c < 3; ++c) {
                        const float want = float(GLOW[i][c]) * float((QUAD_COLOR >> (8 * c)) & 255u) / 255.0f * alpha + float(CLEAR[c]) * (1.0f - float(GLOW[i][3]) / 255.0f * alpha);
                        const int diff = std::abs(int(p[c]) - int(std::lround(want)));
                        maxGlow = yr::max(maxGlow, diff);
                        if (diff > TOLERANCE) { ++fails; YR_LOG("[uipma] f%u glow %d c%d got %u want %.1f\n", frame, i, c, p[c], want); }
                    }
                }
                // 줄: icon0 | icon1(같은 텍스처, pma) | leaf0 + 화면 | leaf1 + 화면(pma) | glow(pma).
                const bool wantPma[5] = { false, true, false, true, true };
                bool runs = list.runCount() == 5 && renderer.lastDrawCount() == 5;
                for (uint32_t i = 0; runs && i < 5; ++i) { runs = list.runs()[i].pma == wantPma[i]; }
                YR_LOG("[uipma] f%u pair max %d, glow max %d, failed %u, drawn %u %u %u, runs %u draws %u ok %d\n", frame, maxPair, maxGlow, fails,
                       drawn[0], drawn[1], drawn[2], list.runCount(), renderer.lastDrawCount(), int(runs));
                return fails == 0 && runs && drawn[0] > 500 && drawn[1] > 500 && drawn[2] > 2000;
            }

        private:
            static ui::Quad texel(const Texture& texture, int i, bool pma, const ui::Rect& rect) {
                ui::Quad q;
                q.rect = rect;
                q.u0 = float(i) * 0.25f; q.u1 = q.u0 + 0.25f;
                q.insetU = 0.125f; q.insetV = 0.5f;   // 텍셀 가운데 한 점
                q.color = QUAD_COLOR;
                q.texture = &texture;
                q.pma = pma;
                return q;
            }

            static bool parses() {
                using R = ui::Atlas::Result;
                struct Case { const char* text; R result; bool pma; };
                const Case cases[] = {
                    { "<atlas texture=\"a\"/>", R::OK, false },
                    { "<atlas texture=\"a\" pma=\"true\"/>", R::OK, true },
                    { "<atlas texture=\"a\" pma=\"false\"/>", R::OK, false },
                    { "<atlas texture=\"a\" pma=\"1\"/>", R::BAD_PMA, false },
                    { "<atlas texture=\"a\" pma=\"\"/>", R::BAD_PMA, false },
                    { "<atlas pma=\"true\"/>", R::NO_TEXTURE, false },
                };
                bool ok = true;
                for (const Case& c : cases) {
                    ui::Atlas a;
                    uint32_t line = 0;
                    const R r = ui::Atlas::parse(c.text, std::strlen(c.text), &a, &line);
                    if (r != c.result || a.pma() != c.pma) { YR_LOG("[uipma] parse %s: result %u pma %d\n", c.text, unsigned(r), int(a.pma())); ok = false; }
                }
                return ok;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_ui_yrpack, yr_gputest_ui_yrpack_size)) {
                        YR_LOG("[uipma] attachAssetPack embed (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    // 글 애셋 넷: 묶음 "up", 압축 안 함 영역 하나. 형식 번호·경로 순.
                    static Array<uint8_t> pack;
                    const char* paths[4] = { "up/menu", "up/style", "up/plain", "up/pma" };
                    const AssetType types[4] = { AssetType::UI_DOCUMENT, AssetType::UI_STYLE, AssetType::UI_ATLAS, AssetType::UI_ATLAS };
                    const char* texts[4] = { DOC_TEXT, STYLE_TEXT, PLAIN_TEXT, PMA_TEXT };
                    String chars("up", 3);   // 묶음 이름 "up" + NUL
                    uint32_t pathAt[4];
                    size_t raw = 0;
                    for (int i = 0; i < 4; ++i) {
                        pathAt[i] = uint32_t(chars.size());
                        chars.append(paths[i]);
                        chars.pushBack('\0');
                        raw += std::strlen(texts[i]);
                    }
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 4 * sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    pack.assign(dataAt + raw, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 4, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                    PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                    size_t at = 0;
                    std::memcpy(pack.data() + at, &h, sizeof(h)); at += sizeof(h);
                    std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                    std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                    uint64_t off = 0;
                    for (int i = 0; i < 4; ++i) {
                        const size_t n = std::strlen(texts[i]);
                        const PackEntry e{ types[i], pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, n };
                        std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                        std::memcpy(pack.data() + dataAt + off, texts[i], n);
                        off += n;
                    }
                    std::memcpy(pack.data() + at, chars.data(), chars.size());
                    if (!attachAssetPack(pack.data(), pack.size())) {
                        YR_LOG("[uipma] attachAssetPack text (reason %u)\n", unsigned(lastAssetReason()));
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
                assets.order<ui::Document>("up/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[uipma] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            PassGraph* node = nullptr;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Root root;
            AssetRef<ui::Document> document;
            Texture textures[3];   // 곱하지 않은 것, 미리 곱한 것, 더하기 텍셀
            ui::Element* leaf[2] = {};
            ui::Element* glow = nullptr;
        };
    }

    GpuTestBlock* createUiPmaBlock() { return new UiPmaBlock(); }
}
