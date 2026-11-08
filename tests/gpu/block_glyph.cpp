// glyph 블록(spec-10 H5): 2D 빌트인 글자(GlyphMaterial·GlyphRun)를 손으로 지은 글꼴 셋(RAW R8 페이지)으로 그리고 CPU 기준과 비교합니다.
// 글꼴(리포에 글꼴 파일을 두지 않으려고 블록이 바이트로 지음):
//   F1  비트맵 16px, 세로 표 있음. 'A'·'B'·' '·'가'. 페이지 64×64, 값은 텍셀마다 다른 무늬(덮임 비율).
//   F3  비트맵 16px, 'Z' 만(대체 글꼴, 따로 된 페이지 → 따로 된 항목).
//   F2  SDF(emPixels 32, 경계 0.5, 1 픽셀 = 1/8), 'O' = 반지름 16 원.
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255):
//   가로 "AB가 AZB"(글꼴 F1 → F3) 를 항목 (20.3, 30.6) 에: (F1, 0)·(F3, 0) 항목 둘. 글자마다 색이 번갈고 F1 머티리얼은 (1, 0.8, 0.6, 1).
//   세로 "A가" 를 항목 (400.7, 20.2) 에(A 는 돌림).
//   SDF "O" 를 크기 64(2 배) 항목 (60.4, 150.3) 과 크기 16(0.5 배) 항목 (220.6, 170.2) 에(같은 머티리얼, 항목 둘).
// 검사:
//   비트맵  스냅(왼쪽 위 floor(x + 0.5))한 사각형 안 픽셀이 그 텍셀의 덮임으로 블렌드한 값과 성분 차 1 이하. 나머지는 배경과 같음.
//           페이지 샘플러가 LINEAR 라 스냅이 없으면 이웃 텍셀과 섞여 틀립니다. YR_GLYPH_NOSNAP=1 이면 스냅을 끄는 역시험(실패해야 함).
//   SDF     원 경계에서 화면 거리 |s| > 1.5 인 픽셀은 안 = 글자 색, 밖 = 배경(차 1 이하). 경계 띠는 덮임이 clamp(s / (|nx| + |ny|) + 0.5)
//           (fwidth 는 L1 기울기)와 0.25 이하로 맞아야 함.
// YR_GLYPH_ASSET=1 이면 글꼴 셋을 Font::create 대신 애셋 관리자로 만듭니다(spec-07a K4 의 AssetLoader<Font>): 같은 바이트를
// 메모리 팩(압축 안 함 영역 하나)으로 붙이고 order + wait. 검사는 같습니다(픽셀이 같아야 함).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/font/yr_glyph_run.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_file.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace yr {
    namespace {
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

        class GlyphBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 1;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~GlyphBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[glyph] pipeline\n"); return false; }
                if (!makeFonts()) { return false; }

                // 머티리얼: 페이지마다 하나.
                bool ok = matF1.create(pipe, *f1, 0) && matF1.setColor(vec4(1.0f, 0.8f, 0.6f, 1.0f));
                ok = ok && matF3.create(pipe, *f3, 0) && matF2.create(pipe, *f2, 0);
                if (!ok) { std::printf("[glyph] materials\n"); return false; }
                const char* noSnap = std::getenv("YR_GLYPH_NOSNAP");
                if (noSnap && noSnap[0] == '1' && !matF1.setSnap(false)) { std::printf("[glyph] setSnap\n"); return false; }
                std::printf("[glyph] modes F1 %u snap %d, F2 %u snap %d\n", unsigned(matF1.getMode()), int(matF1.getSnap()), unsigned(matF2.getMode()), int(matF2.getSnap()));

                // 가로: F1 → F3 대체.
                const Font* chain[2] = { f1, f3 };
                TextLayoutOptions o;
                o.fonts = chain; o.fontCount = 2; o.mode = FontStrikeMode::BITMAP; o.size = 16.0f;
                const char* text = "AB\xEA\xB0\x80 AZB";
                if (layH.layout(text, std::strlen(text), o) != TextLayout::Result::OK) { std::printf("[glyph] layout H\n"); return false; }
                colorsH.resize(layH.quads().size());
                for (size_t i = 0; i < colorsH.size(); ++i) { colorsH[i] = i % 2 ? 0xC04080FFu : 0xFFFFFFFFu; }
                ok = runH1.update(layH, 0, 0, colorsH.data()) && runH3.update(layH, 1, 0, colorsH.data());
                // 세로: F1 만.
                o.fontCount = 1; o.direction = TextDirection::VERTICAL;
                const char* vtext = "A\xEA\xB0\x80";
                if (!ok || layV.layout(vtext, std::strlen(vtext), o) != TextLayout::Result::OK) { std::printf("[glyph] layout V\n"); return false; }
                ok = runV.update(layV, 0, 0);
                // SDF: 크기 64·16.
                const Font* sdfChain[1] = { f2 };
                TextLayoutOptions s;
                s.fonts = sdfChain; s.fontCount = 1; s.mode = FontStrikeMode::SDF; s.size = 64.0f;
                if (!ok || layS1.layout("O", 1, s) != TextLayout::Result::OK) { std::printf("[glyph] layout S1\n"); return false; }
                s.size = 16.0f;
                if (layS2.layout("O", 1, s) != TextLayout::Result::OK) { std::printf("[glyph] layout S2\n"); return false; }
                ok = runS1.update(layS1, 0, 0, nullptr, 0xFF20C0FFu) && runS2.update(layS2, 0, 0, nullptr, 0xFF20C0FFu);
                if (!ok) { std::printf("[glyph] runs\n"); return false; }

                const struct { RenderItem2D<>* item; GlyphRun* run; GlyphMaterial* mat; Transform2D<>* t; vec2 at; } places[5] = {
                    { &itemH1, &runH1, &matF1, &tH, vec2(20.3f, 30.6f) }, { &itemH3, &runH3, &matF3, &tH, vec2(20.3f, 30.6f) },
                    { &itemV, &runV, &matF1, &tV, vec2(400.7f, 20.2f) },
                    { &itemS1, &runS1, &matF2, &tS1, vec2(60.4f, 150.3f) }, { &itemS2, &runS2, &matF2, &tS2, vec2(220.6f, 170.2f) },
                };
                for (const auto& p : places) {
                    p.t->setLocalPosition(p.at);
                    p.run->apply(p.item);
                    p.item->setMaterial(p.mat);
                    p.item->source.attachTo(p.t);
                    if (!scene.add(p.item)) { std::printf("[glyph] scene add\n"); return false; }
                }
                view.camera.attachTo(&camT);
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[glyph] view\n"); return false; }
                std::printf("[glyph] runs H1 %u H3 %u V %u S1 %u S2 %u\n", runH1.count(), runH3.count(), runV.count(), runS1.count(), runS2.count());

                // 경계 = 고른 사각형의 합, 개수 = 고른 수, 고른 것이 없는 쌍은 비움(용량은 남음).
                bool boundsOk = true;
                for (const auto& p : places) {
                    const TextLayout& L = p.run == &runV ? layV : p.run == &runS1 ? layS1 : p.run == &runS2 ? layS2 : layH;
                    const uint16_t f = p.run == &runH3 ? 1 : 0;
                    AABB2D want;
                    uint32_t n = 0;
                    for (const GlyphQuad& q : L.quads()) {
                        if (q.font != f || q.page != 0) { continue; }
                        want.min.x = std::min(want.min.x, q.x); want.min.y = std::min(want.min.y, q.y);
                        want.max.x = std::max(want.max.x, q.x + q.width); want.max.y = std::max(want.max.y, q.y + q.height);
                        ++n;
                    }
                    const AABB2D& got = p.run->bounds();
                    boundsOk = boundsOk && n == p.run->count() && n > 0 && got.min.x == want.min.x && got.min.y == want.min.y && got.max.x == want.max.x && got.max.y == want.max.y;
                }
                GlyphRun empty;
                const bool emptyOk = empty.update(layH, 0, 5) && empty.count() == 0 && empty.capacity() == 1 && empty.bounds().isEmpty();
                std::printf("[glyph] bounds ok %d, empty run ok %d\n", int(boundsOk), int(emptyOk));
                return boundsOk && emptyOk;
            }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[glyph] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                std::vector<float> ref(size_t(W) * H * 4);
                std::vector<uint8_t> kind(size_t(W) * H, 0);   // 0 배경, 1 비트맵, 2 SDF 확실, 3 SDF 경계
                std::vector<float> want(size_t(W) * H, 0.0f);   // SDF 경계의 기대 덮임
                for (size_t i = 0; i < size_t(W) * H; ++i) { ref[i * 4] = 32 / 255.0f; ref[i * 4 + 1] = 64 / 255.0f; ref[i * 4 + 2] = 96 / 255.0f; ref[i * 4 + 3] = 1; }

                // 비트맵: 사각형마다 스냅 후 텍셀.
                const struct { const TextLayout* lay; uint16_t font; const HandFont* hf; vec4 mat; const uint32_t* colors; vec2 at; } bitmaps[3] = {
                    { &layH, 0, &handF1, vec4(1.0f, 0.8f, 0.6f, 1.0f), colorsH.data(), vec2(20.3f, 30.6f) },
                    { &layH, 1, &handF3, vec4(1, 1, 1, 1), colorsH.data(), vec2(20.3f, 30.6f) },
                    { &layV, 0, &handF1, vec4(1.0f, 0.8f, 0.6f, 1.0f), nullptr, vec2(400.7f, 20.2f) },
                };
                int bitmapPixels = 0, rotatedPixels = 0;
                for (const auto& b : bitmaps) {
                    const std::vector<GlyphQuad>& qs = b.lay->quads();
                    for (size_t i = 0; i < qs.size(); ++i) {
                        const GlyphQuad& q = qs[i];
                        if (q.font != b.font) { continue; }
                        const int ox = int(std::floor(q.x + b.at.x + 0.5f)), oy = int(std::floor(q.y + b.at.y + 0.5f));
                        const int w = int(std::lround(q.width)), h = int(std::lround(q.height));
                        const uint32_t col = b.colors ? b.colors[i] : 0xFFFFFFFFu;
                        const float mc[4] = { b.mat.x, b.mat.y, b.mat.z, b.mat.w };
                        float src[4];
                        for (int k = 0; k < 4; ++k) { src[k] = mc[k] * float((col >> (8 * k)) & 255u) / 255.0f; }
                        for (int y = 0; y < h; ++y) {
                            for (int x = 0; x < w; ++x) {
                                const int X = ox + x, Y = oy + y;
                                if (X < 0 || Y < 0 || X >= int(W) || Y >= int(H)) { continue; }
                                const float fx = (x + 0.5f) / w, fy = (y + 0.5f) / h;
                                float u, v;
                                if (!q.rotated) { u = q.u0 + (q.u1 - q.u0) * fx; v = q.v0 + (q.v1 - q.v0) * fy; }
                                else { u = q.u0 + (q.u1 - q.u0) * fy; v = q.v1 + (q.v0 - q.v1) * fx; }
                                const uint32_t tx = std::min(uint32_t(u * b.hf->pageWidth), b.hf->pageWidth - 1);
                                const uint32_t ty = std::min(uint32_t(v * b.hf->pageHeight), b.hf->pageHeight - 1);
                                const float a = src[3] * b.hf->page[size_t(ty) * b.hf->pageWidth + tx] / 255.0f;
                                float* r = &ref[(size_t(Y) * W + X) * 4];
                                for (int k = 0; k < 3; ++k) { r[k] = src[k] * a + r[k] * (1 - a); }
                                r[3] = a + r[3] * (1 - a);
                                kind[size_t(Y) * W + X] = 1;
                                ++bitmapPixels;
                                if (q.rotated) { ++rotatedPixels; }
                            }
                        }
                    }
                }

                // SDF: 원의 화면 중심·반지름에서 화면 거리.
                const struct { const TextLayout* lay; vec2 at; } sdfs[2] = { { &layS1, vec2(60.4f, 150.3f) }, { &layS2, vec2(220.6f, 170.2f) } };
                const float sdfColor[4] = { 1.0f, 192 / 255.0f, 32 / 255.0f, 1.0f };
                int sdfSure = 0, sdfEdge = 0;
                for (const auto& s : sdfs) {
                    for (const GlyphQuad& q : s.lay->quads()) {
                        const float scale = q.width / 40.0f;
                        const float cx = q.x + s.at.x + q.width * 0.5f, cy = q.y + s.at.y + q.height * 0.5f, R = 16.0f * scale;
                        const int x0 = int(std::floor(q.x + s.at.x)) - 1, y0 = int(std::floor(q.y + s.at.y)) - 1;
                        const int x1 = int(std::ceil(q.x + s.at.x + q.width)) + 1, y1 = int(std::ceil(q.y + s.at.y + q.height)) + 1;
                        for (int Y = std::max(y0, 0); Y < std::min(y1, int(H)); ++Y) {
                            for (int X = std::max(x0, 0); X < std::min(x1, int(W)); ++X) {
                                const float dx = X + 0.5f - cx, dy = Y + 0.5f - cy, d = std::sqrt(dx * dx + dy * dy);
                                const float sd = R - d;
                                const size_t i = size_t(Y) * W + X;
                                if (sd > 1.5f) {
                                    for (int k = 0; k < 4; ++k) { ref[i * 4 + k] = sdfColor[k]; }
                                    kind[i] = 2; ++sdfSure;
                                }
                                else if (sd > -1.5f) {
                                    const float nx = d > 0 ? std::abs(dx / d) : 1.0f, ny = d > 0 ? std::abs(dy / d) : 0.0f;
                                    want[i] = std::clamp(sd / (nx + ny) + 0.5f, 0.0f, 1.0f);
                                    kind[i] = 3; ++sdfEdge;
                                }
                            }
                        }
                    }
                }

                int checked = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, edgeOver = 0;
                float edgeMax = 0.0f;
                for (uint32_t Y = 0; Y < H; ++Y) {
                    for (uint32_t X = 0; X < W; ++X) {
                        const size_t i = size_t(Y) * W + X;
                        const uint8_t* q = pix + i * 4;
                        if (kind[i] == 3) {
                            // 덮임 = (G − 배경 G) / (글자 G − 배경 G), 글자 G 192·배경 64.
                            const float cov = (float(q[1]) - 64.0f) / (192.0f - 64.0f);
                            const float e = std::abs(cov - want[i]);
                            edgeMax = std::max(edgeMax, e);
                            if (e > 0.25f) {
                                if (edgeOver < 5) { std::printf("[glyph] sdf edge (%u,%u) coverage %.3f want %.3f\n", X, Y, cov, want[i]); }
                                ++edgeOver;
                            }
                            continue;
                        }
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = std::max(diff, std::abs(int(q[k]) - int(std::lround(std::clamp(ref[i * 4 + k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 5) { std::printf("[glyph] (%u,%u) kind %u got %u %u %u %u\n", X, Y, unsigned(kind[i]), q[0], q[1], q[2], q[3]); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(X); wy = int(Y); }
                    }
                }
                std::printf("[glyph] %ux%u: bitmap pixels %d (rotated %d), sdf sure %d edge %d (max coverage error %.3f, over 0.25: %d)\n",
                    W, H, bitmapPixels, rotatedPixels, sdfSure, sdfEdge, edgeMax, edgeOver);
                std::printf("[glyph] checked %d, over %d: %d, max %d at (%d,%d)\n", checked, TOLERANCE, over, maxDiff, wx, wy);
                return bitmapPixels > 0 && rotatedPixels > 0 && sdfSure > 0 && sdfEdge > 0 && over == 0 && edgeOver == 0;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            HandFont handF1, handF2, handF3;
            Font fontF1, fontF2, fontF3;
            const Font* f1 = &fontF1;
            const Font* f2 = &fontF2;
            const Font* f3 = &fontF3;
            AssetRef<Font> refF[3];   // YR_GLYPH_ASSET=1: 관리자가 만든 글꼴(블록이 사는 동안 쥠)
            GlyphMaterial matF1, matF2, matF3;
            TextLayout layH, layV, layS1, layS2;
            std::vector<uint32_t> colorsH;
            GlyphRun runH1, runH3, runV, runS1, runS2;
            Transform2D<> tH, tV, tS1, tS2, camT;
            RenderItem2D<> itemH1, itemH3, itemV, itemS1, itemS2;
            Scene2D<> scene;
            View2D view;

            bool makeFonts() {
                // F1: 비트맵 16px, 글꼴 단위 1000(16px 에 1000 = 16px).
                HandFont& a = handF1;
                a.h.flags = FONT_FLAG_VERTICAL; a.h.unitsPerEm = 1000; a.h.ascent = 800; a.h.descent = -200; a.h.lineGap = 0;
                a.h.verticalAscent = 500; a.h.verticalDescent = -500; a.h.verticalLineGap = 0;
                a.glyphs = { { 625, 50, 1000, 100 }, { 625, 50, 1000, 100 }, { 750, 0, 1000, 100 }, { 250, 0, 1000, 0 }, { 1000, 60, 1000, 60 } };
                a.codepoints = { 0, 'A', 'B', ' ', 0xAC00 };
                a.strikes = { { FontStrikeMode::BITMAP, 16.0f, 0, 0, 1, 0, 1, 0 } };
                a.rects = { { 0, 40, 2, 8, 12, 1, -12, 0 }, { 0, 2, 3, 8, 12, 1, -12, 0 }, { 0, 12, 3, 9, 12, 0, -12, 0 },
                            { FONT_NO_PAGE, 0, 0, 0, 0, 0, 0, 0 }, { 0, 24, 20, 14, 15, 1, -13, 0 } };
                a.page.resize(64 * 64);
                for (uint32_t y = 0; y < 64; ++y) { for (uint32_t x = 0; x < 64; ++x) { a.page[y * 64 + x] = uint8_t((x * 29 + y * 53 + x * y) & 255); } }
                // F3: 'Z' 만, 페이지 32×32.
                HandFont& c = handF3;
                c.h.unitsPerEm = 1000; c.h.ascent = 800; c.h.descent = -200;
                c.glyphs = { { 625, 0, 0, 0 }, { 625, 0, 0, 0 } };
                c.codepoints = { 0, 'Z' };
                c.strikes = { { FontStrikeMode::BITMAP, 16.0f, 0, 0, 1, 0, 1, 0 } };
                c.rects = { { 0, 20, 1, 8, 12, 1, -12, 0 }, { 0, 1, 1, 9, 12, 0, -12, 0 } };
                c.pageWidth = 32; c.pageHeight = 32;
                c.page.resize(32 * 32);
                for (uint32_t y = 0; y < 32; ++y) { for (uint32_t x = 0; x < 32; ++x) { c.page[y * 32 + x] = uint8_t(255 - ((x * 41 + y * 17) & 255)); } }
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
                const HandFont* hs[3] = { &handF1, &handF2, &handF3 };
                const char* asset = std::getenv("YR_GLYPH_ASSET");
                if (asset && asset[0] == '1') {
                    std::vector<uint8_t> files[3];
                    for (int i = 0; i < 3; ++i) { files[i] = writeFont(*hs[i]); }
                    return makeFontsByAsset(files);
                }
                Font* fs[3] = { &fontF1, &fontF2, &fontF3 };
                for (int i = 0; i < 3; ++i) {
                    const std::vector<uint8_t> bytes = writeFont(*hs[i]);
                    FontCreationOptions fo;
                    fo.data = bytes.data(); fo.size = bytes.size();
                    const Font::Result r = Font::create(fo, fs[i]);
                    if (r != Font::Result::OK) { std::printf("[glyph] Font::create %d -> %d\n", i, int(r)); return false; }
                }
                return true;
            }

            /// 글꼴 셋을 메모리 팩(묶음 "g", 압축 안 함 영역 하나, FONT g/f1·g/f2·g/f3)으로 붙이고 관리자로 만듭니다.
            /// 팩은 떼지 않으므로 바이트는 프로그램 끝까지 둡니다(블록을 다시 만들면 같은 경로가 앞의 팩에서 먼저 찾아지나 바이트가 같음).
            bool makeFontsByAsset(const std::vector<uint8_t> (&files)[3]) {
                static std::vector<uint8_t> pack;
                const char* paths[3] = { "g/f1", "g/f2", "g/f3" };
                std::string chars("g", 2);   // 묶음 이름 "g" + NUL
                uint32_t pathAt[3];
                for (int i = 0; i < 3; ++i) { pathAt[i] = uint32_t(chars.size()); chars.append(paths[i]); chars.push_back('\0'); }
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 3 * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                size_t raw = 0;
                for (const auto& f : files) { raw += f.size(); }
                pack.assign(dataAt + raw, 0);
                PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 3, uint32_t(chars.size()) };
                PackBundle bu{ 0, 1, 0, 1 };
                PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                size_t at = sizeof(h);
                std::memcpy(pack.data(), &h, sizeof(h));
                std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                uint64_t off = 0;
                for (int i = 0; i < 3; ++i) {
                    const PackEntry e{ AssetType::FONT, pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, files[i].size() };
                    std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack.data() + dataAt + off, files[i].data(), files[i].size());
                    off += files[i].size();
                }
                std::memcpy(pack.data() + at, chars.data(), chars.size());
                if (!attachAssetPack(pack.data(), pack.size())) {
                    YR_LOG("[glyph] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                    return false;
                }
                AssetManager assets(1);
                assets.addLoader<Font>();
                AssetReceipt<Font> slots[3];
                for (int i = 0; i < 3; ++i) { assets.order<Font>(paths[i], &slots[i]); }
                for (int i = 0; i < 3; ++i) {
                    assets.wait(slots[i].order());
                    if (slots[i].status() != AssetReceipt<Font>::Status::RECEIVED) {
                        YR_LOG("[glyph] asset font %d -> result %u detail %u\n", i, unsigned(slots[i].result()), slots[i].detail());
                        return false;
                    }
                    refF[i] = slots[i].ref();
                }
                f1 = refF[0].get(); f2 = refF[1].get(); f3 = refF[2].get();
                YR_LOG("[glyph] fonts by AssetManager (glyphs %u %u %u)\n", f1->glyphCount(), f2->glyphCount(), f3->glyphCount());
                return true;
            }
        };
    }

    GpuTestBlock* createGlyphBlock() { return new GlyphBlock(); }
}
