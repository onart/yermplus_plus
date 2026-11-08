// fontreal 블록(spec-10 H6): 실제 글꼴(리포 밖 .yrfont)로 작은 한글 선명도와 압축 품질을 잽니다. 통과 기준 없는 실측이고, 수치는 로그로 냅니다.
// 글꼴은 환경 변수로 받습니다(android·웹은 틀의 --env NAME=VALUE 로, 파일은 기기에 둠):
//   YR_GPUTEST_FONT          RAW(R8) 로 구운 .yrfont(기준). 없으면 아무것도 그리지 않고 "skipped" 를 남긴 뒤 통과.
//   YR_GPUTEST_FONT_CMP      같은 설정을 압축(uastc·etc1s)으로 구운 .yrfont, ';' 로 둘까지. 없으면 기준 띠만.
//   YR_GPUTEST_FONT_FORMAT   압축 페이지의 변환 대상 하나(BC4·EAC_R11·ASTC·R8). 없으면 엔진 기본 표.
// 굽기는 비트맵 12·16 과 SDF 하나가 있어야 합니다(tools/yr_fontbake, 예: bitmap = 12 16, sdf = 48).
// 로그는 YR_LOG(android 는 logcat 태그 yerm).
// 장면(지움 검정, 글자 흰색, 정수 자리): 글꼴마다 높이 BAND 의 띠 하나, 띠 안에 같은 문장을 네 줄 — 비트맵 12, 비트맵 16, SDF 16, SDF 48.
//   띠끼리는 y 만 정수 BAND 만큼 다르므로 같은 화면 격자에 놓입니다.
// 잼:
//   기준 띠의 비트맵 줄은 페이지 텍셀(파일에서 읽음)을 스냅한 자리에 그대로 옮긴 CPU 기준과 성분 차 1 이하여야 합니다(유일한 검사).
//   선명도 = 줄 사각형 안 덮임 > 0 픽셀 중 중간값(64~191) 비율과 꽉 참(≥ 230) 비율. 띠·줄마다.
//   압축 품질 = 압축 띠와 기준 띠의 같은 자리 R 차: 최대, 평균(어느 쪽이든 0 이 아닌 픽셀), 16·32·64 넘는 픽셀 수. 줄마다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/font/yr_glyph_run.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {
    namespace {
        constexpr int BAND = 160;
        constexpr int LINES = 4;
        const char* const TEXT = "\xEB\x8B\xA4\xEB\x9E\x8C\xEC\xA5\x90 \xED\x97\x8C \xEC\xB3\x87\xEB\xB0\x94\xED\x80\xB4\xEC\x97\x90 \xED\x83\x80\xEA\xB3\xA0\xED\x8C\x8C. "
            "\xEB\x98\x91\xEB\x98\x91\xED\x95\x9C \xEC\x9E\x91\xEC\x9D\x80 \xED\x95\x9C\xEA\xB8\x80 \xEA\xB8\x80\xEC\x94\xA8\xEC\x99\x80 "
            "\xEA\xB2\xB9\xEB\xB0\x9B\xEC\xB9\xA8 \xEC\x95\x89\xEB\x8B\xA4 \xEC\x9D\xBD\xEB\x8B\xA4 \xEB\x8B\xAD\xEA\xB3\xBC \xEC\x83\x80\xEA\xB0\x80\xEB\xA6\xBC, The quick brown fox 0123456789";
        struct LineSpec { FontStrikeMode mode; float size; int y; const char* name; };
        const LineSpec LINE_SPECS[LINES] = {
            { FontStrikeMode::BITMAP, 12.0f, 4, "bitmap12" }, { FontStrikeMode::BITMAP, 16.0f, 24, "bitmap16" },
            { FontStrikeMode::SDF, 16.0f, 50, "sdf16" }, { FontStrikeMode::SDF, 48.0f, 80, "sdf48" },
        };

        bool readFile(const char* path, std::vector<uint8_t>* out) {
            FILE* fp = std::fopen(path, "rb");
            if (!fp) { return false; }
            std::fseek(fp, 0, SEEK_END);
            const long n = std::ftell(fp);
            std::fseek(fp, 0, SEEK_SET);
            out->resize(n > 0 ? size_t(n) : 0);
            const bool ok = n > 0 && std::fread(out->data(), 1, out->size(), fp) == out->size();
            std::fclose(fp);
            return ok;
        }

        const char* formatName(TextureFormat f) {
            switch (f) {
            case TextureFormat::R8_UNORM: return "R8";
            case TextureFormat::BC4_UNORM: return "BC4";
            case TextureFormat::EAC_R11_UNORM: return "EAC_R11";
            case TextureFormat::ASTC_4X4_UNORM: return "ASTC";
            default: return "?";
            }
        }

        class FontRealBlock final : public GpuTestBlock {
        public:
            ~FontRealBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                const char* rawPath = std::getenv("YR_GPUTEST_FONT");
                if (!rawPath || !rawPath[0]) { YR_LOG("[fontreal] skipped (YR_GPUTEST_FONT not set)\n"); return true; }
                target = &node;
                if (!pipe.create()) { YR_LOG("[fontreal] pipeline\n"); return false; }

                std::vector<std::string> paths{ rawPath };
                if (const char* cmp = std::getenv("YR_GPUTEST_FONT_CMP")) {
                    std::string s(cmp);
                    for (size_t b = 0; b <= s.size() && paths.size() < 3;) {
                        const size_t e = std::min(s.find(';', b), s.size());
                        if (e > b) { paths.push_back(s.substr(b, e - b)); }
                        b = e + 1;
                    }
                }
                TextureFormat forced{};
                bool hasForced = false;
                if (const char* f = std::getenv("YR_GPUTEST_FONT_FORMAT")) {
                    const struct { const char* n; TextureFormat f; } names[] = {
                        { "BC4", TextureFormat::BC4_UNORM }, { "EAC_R11", TextureFormat::EAC_R11_UNORM }, { "ASTC", TextureFormat::ASTC_4X4_UNORM }, { "R8", TextureFormat::R8_UNORM } };
                    for (const auto& n : names) { if (std::strcmp(f, n.n) == 0) { forced = n.f; hasForced = true; } }
                    if (!hasForced) { YR_LOG("[fontreal] unknown YR_GPUTEST_FONT_FORMAT %s\n", f); return false; }
                }

                fonts.resize(paths.size());
                for (size_t i = 0; i < paths.size(); ++i) {
                    std::vector<uint8_t> bytes;
                    if (!readFile(paths[i].c_str(), &bytes)) { YR_LOG("[fontreal] cannot read %s\n", paths[i].c_str()); return false; }
                    FontCreationOptions fo;
                    fo.data = bytes.data(); fo.size = bytes.size();
                    if (i > 0 && hasForced) { fo.formats = &forced; fo.formatCount = 1; }
                    const Font::Result r = Font::create(fo, &fonts[i]);
                    if (r != Font::Result::OK) { YR_LOG("[fontreal] Font::create %s -> %d\n", paths[i].c_str(), int(r)); return false; }
                    YR_LOG("[fontreal] band %zu: %s (%u pages, page 0 %s)\n", i, paths[i].c_str(), fonts[i].pageCount(), formatName(fonts[i].pageFormat(0)));
                    if (i == 0) { rawFile = std::move(bytes); }
                }
                if (!readRawPages()) { return false; }

                for (size_t b = 0; b < fonts.size(); ++b) {
                    const Font* chain[1] = { &fonts[b] };
                    for (int l = 0; l < LINES; ++l) {
                        TextLayoutOptions o;
                        o.fonts = chain; o.fontCount = 1; o.mode = LINE_SPECS[l].mode; o.size = LINE_SPECS[l].size; o.wrap = false;
                        auto lay = std::make_unique<TextLayout>();
                        if (lay->layout(TEXT, std::strlen(TEXT), o) != TextLayout::Result::OK) { YR_LOG("[fontreal] layout band %zu line %s\n", b, LINE_SPECS[l].name); return false; }
                        const vec2 at(8.0f, float(int(b) * BAND + LINE_SPECS[l].y));
                        std::vector<uint16_t> pages;
                        for (const GlyphQuad& q : lay->quads()) { if (std::find(pages.begin(), pages.end(), q.page) == pages.end()) { pages.push_back(q.page); } }
                        for (uint16_t p : pages) {
                            auto part = std::make_unique<Part>();
                            if (!part->mat.create(pipe, fonts[b], p) || !part->run.update(*lay, 0, p)) { YR_LOG("[fontreal] page %u\n", unsigned(p)); return false; }
                            part->t.setLocalPosition(at);
                            part->run.apply(&part->item);
                            part->item.setMaterial(&part->mat);
                            part->item.source.attachTo(&part->t);
                            if (!scene.add(&part->item)) { YR_LOG("[fontreal] scene add\n"); return false; }
                            parts.push_back(std::move(part));
                        }
                        layouts.push_back(std::move(lay));
                    }
                }
                view.camera.attachTo(&camT);
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { YR_LOG("[fontreal] view\n"); return false; }
                YR_LOG("[fontreal] items %zu\n", parts.size());
                return true;
            }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (fonts.empty()) { return true; }
                if (img.format != TextureFormat::RGBA8_UNORM) { YR_LOG("[fontreal] unexpected format %u\n", unsigned(img.format)); return false; }
                const int W = int(img.width), H = int(img.height);
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                auto R = [&](int x, int y) -> int { return x < 0 || y < 0 || x >= W || y >= H ? 0 : pix[(size_t(y) * W + x) * 4]; };
                bool ok = true;

                // 줄 사각형(기준 띠 좌표).
                struct Box { int x0, y0, x1, y1; };
                Box boxes[LINES];
                for (int l = 0; l < LINES; ++l) {
                    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
                    for (const GlyphQuad& q : layouts[l]->quads()) { x0 = std::min(x0, q.x); y0 = std::min(y0, q.y); x1 = std::max(x1, q.x + q.width); y1 = std::max(y1, q.y + q.height); }
                    boxes[l] = { int(std::floor(x0 + 8)) - 2, int(std::floor(y0 + LINE_SPECS[l].y)) - 2, std::min(int(std::ceil(x1 + 8)) + 2, W), int(std::ceil(y1 + LINE_SPECS[l].y)) + 2 };
                    if (boxes[l].y1 > BAND) { YR_LOG("[fontreal] line %s spills out of the band (%d > %d)\n", LINE_SPECS[l].name, boxes[l].y1, BAND); ok = false; }
                }
                if (int(fonts.size()) * BAND > H) { YR_LOG("[fontreal] image height %d < %d bands\n", H, int(fonts.size())); return false; }

                // 기준 띠 비트맵 줄: CPU 기준(흰색을 검정 위에, 덮임 합성 a + r(1 − a) 은 순서와 무관).
                for (int l = 0; l < 2; ++l) {
                    std::vector<float> ref(size_t(W) * BAND, 0.0f);
                    std::vector<uint8_t> in(size_t(W) * BAND, 0);
                    for (const GlyphQuad& q : layouts[l]->quads()) {
                        const RawPage& pg = rawPages[q.page];
                        const int ox = int(std::floor(q.x + 8 + 0.5f)), oy = int(std::floor(q.y + LINE_SPECS[l].y + 0.5f));
                        const int w = int(std::lround(q.width)), h = int(std::lround(q.height));
                        for (int y = 0; y < h; ++y) {
                            for (int x = 0; x < w; ++x) {
                                const int X = ox + x, Y = oy + y;
                                if (X < 0 || Y < 0 || X >= W || Y >= BAND) { continue; }
                                const uint32_t tx = std::min(uint32_t((q.u0 + (q.u1 - q.u0) * (x + 0.5f) / w) * pg.width), pg.width - 1);
                                const uint32_t ty = std::min(uint32_t((q.v0 + (q.v1 - q.v0) * (y + 0.5f) / h) * pg.height), pg.height - 1);
                                const float a = pg.data[size_t(ty) * pg.width + tx] / 255.0f;
                                float& r = ref[size_t(Y) * W + X];
                                r = a + r * (1 - a);
                                in[size_t(Y) * W + X] = 1;
                            }
                        }
                    }
                    int over = 0, maxDiff = 0, n = 0;
                    const Box& bx = boxes[l];
                    for (int Y = bx.y0; Y < bx.y1; ++Y) {
                        for (int X = std::max(bx.x0, 0); X < bx.x1; ++X) {
                            const int d = std::abs(R(X, Y) - int(std::lround(ref[size_t(Y) * W + X] * 255.0f)));
                            maxDiff = std::max(maxDiff, d);
                            if (d > 1) { if (over < 3) { YR_LOG("[fontreal] %s (%d,%d) got %d want %ld\n", LINE_SPECS[l].name, X, Y, R(X, Y), std::lround(ref[size_t(Y) * W + X] * 255.0f)); } ++over; }
                            n += in[size_t(Y) * W + X];
                        }
                    }
                    YR_LOG("[fontreal] reference %s: texel pixels %d, max diff %d, over 1: %d\n", LINE_SPECS[l].name, n, maxDiff, over);
                    ok = ok && over == 0 && n > 0;
                }

                // 선명도(띠·줄마다).
                for (size_t b = 0; b < fonts.size(); ++b) {
                    for (int l = 0; l < LINES; ++l) {
                        const Box& bx = boxes[l];
                        int lit = 0, mid = 0, full = 0;
                        for (int Y = bx.y0; Y < bx.y1; ++Y) {
                            for (int X = std::max(bx.x0, 0); X < bx.x1; ++X) {
                                const int v = R(X, Y + int(b) * BAND);
                                if (v == 0) { continue; }
                                ++lit; mid += v >= 64 && v <= 191; full += v >= 230;
                            }
                        }
                        YR_LOG("[fontreal] sharpness band %zu %-8s lit %6d  mid %5.1f%%  full %5.1f%%\n", b, LINE_SPECS[l].name, lit, lit ? 100.0 * mid / lit : 0.0, lit ? 100.0 * full / lit : 0.0);
                    }
                }

                // 압축 품질(띠 b vs 기준 띠).
                for (size_t b = 1; b < fonts.size(); ++b) {
                    for (int l = 0; l < LINES; ++l) {
                        const Box& bx = boxes[l];
                        int maxDiff = 0, n = 0, o16 = 0, o32 = 0, o64 = 0;
                        double sum = 0;
                        for (int Y = bx.y0; Y < bx.y1; ++Y) {
                            for (int X = std::max(bx.x0, 0); X < bx.x1; ++X) {
                                const int a = R(X, Y), c = R(X, Y + int(b) * BAND);
                                if (a == 0 && c == 0) { continue; }
                                const int d = std::abs(a - c);
                                ++n; sum += d; maxDiff = std::max(maxDiff, d);
                                o16 += d > 16; o32 += d > 32; o64 += d > 64;
                            }
                        }
                        YR_LOG("[fontreal] quality band %zu (%s) %-8s pixels %6d  max %3d  mean %6.3f  >16 %5d  >32 %5d  >64 %5d\n",
                            b, formatName(fonts[b].pageFormat(0)), LINE_SPECS[l].name, n, maxDiff, n ? sum / n : 0.0, o16, o32, o64);
                    }
                }
                return ok;
            }

        private:
            struct Part {
                GlyphMaterial mat;
                GlyphRun run;
                Transform2D<> t;
                RenderItem2D<> item;
            };
            struct RawPage { uint32_t width = 0, height = 0; const uint8_t* data = nullptr; };

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            std::vector<Font> fonts;
            std::vector<uint8_t> rawFile;
            std::vector<RawPage> rawPages;
            std::vector<std::unique_ptr<TextLayout>> layouts;   // 띠 순, 띠 안 줄 순
            std::vector<std::unique_ptr<Part>> parts;
            Transform2D<> camT;
            Scene2D<> scene;
            View2D view;

            /// 기준 파일의 페이지 표(RAW R8 이어야 함).
            bool readRawPages() {
                FontFileHeader h;
                std::memcpy(&h, rawFile.data(), sizeof(h));
                const size_t at = sizeof(h) + size_t(h.strikeCount) * sizeof(FontStrike) + size_t(h.glyphCount) * sizeof(FontGlyph)
                    + size_t(h.strikeCount) * h.glyphCount * sizeof(FontGlyphRect) + size_t(h.codepointCount) * sizeof(FontCodepoint)
                    + size_t(h.kerningCount) * sizeof(FontKerning) + size_t(h.verticalSubstitutionCount) * sizeof(FontSubstitution);
                rawPages.resize(h.pageCount);
                for (uint32_t i = 0; i < h.pageCount; ++i) {
                    FontPage p;
                    std::memcpy(&p, rawFile.data() + at + size_t(i) * sizeof(FontPage), sizeof(p));
                    if (p.encoding != FontPageEncoding::RAW || p.format != uint32_t(TextureFormat::R8_UNORM)) { YR_LOG("[fontreal] YR_GPUTEST_FONT must be baked with encode = raw\n"); return false; }
                    rawPages[i] = { p.width, p.height, rawFile.data() + p.offset };
                }
                return true;
            }
        };
    }

    GpuTestBlock* createFontRealBlock() { return new FontRealBlock(); }
}
