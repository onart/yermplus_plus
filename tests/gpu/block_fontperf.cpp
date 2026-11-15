// fontperf 블록(spec-10 H6): 글자 1만 개의 배치(TextLayout)·GlyphRun 갱신·그리기 시간을 CPU 시계로 잽니다. 통과 기준 없는 실측입니다.
// 글꼴: YR_GPUTEST_FONT(.yrfont, 비트맵 16 굽기가 있어야 함, 아무 인코딩)가 있으면 그것을, 없으면(웹·android 포함) 블록이 짓는 글꼴을 씁니다.
//   지은 글꼴: ASCII + 한글 음절 11172자, 비트맵 16 굽기 하나, 페이지 하나(RAW R8 256×256), 사각형은 페이지 안 몇 자리를 돌려 씀.
// 글: 한글 음절(LCG)과 라틴을 섞고 2~5 자마다 공백, 공백 아닌 글자 GLYPHS 개. 글 A·B 둘(같은 길이, 다른 글자), 너비 = 화면 − 16, 줄바꿈 켬, 크기 16.
// 단계(프레임은 1 부터, 각 단계 앞 WARM 프레임은 빼고 셈):
//   1 ~ 40     빈 글자 줄(개수 0)만 그림 — 바탕 프레임 간격
//   41 ~ 80    글 A 를 그대로 그림 — 그리기만
//   81 ~ 120   매 프레임 글 A·B 를 번갈아 배치 + GlyphRun 갱신(페이지마다) + apply — 배치·갱신 시간과 프레임 간격
// 찍을 프레임은 120 뒤 하나(예 --frames 121, 틀이 PNG 를 쓰는 시간이 단계에 끼지 않게). 결과는 끝(passed)에 YR_LOG 로 냅니다(android 는 logcat 태그 yerm):
//   tick 간격  블록 update 사이 시간의 중앙값·최소(ms). 시험 틀은 GPU 를 기다리지 않으므로 CPU 쪽 몫만 봅니다.
//   처리량     단계 끝 프레임(40·80·120)의 1×1 자기 읽기 콜백 시각 − 단계 WARM 뒤 첫 update 시각, 을 그 사이 프레임 수로 나눔(ms/프레임).
//              읽기 결과는 GPU 가 그 프레임을 끝낸 뒤 오므로 GPU 그리기가 들어갑니다(읽기 한 번의 지연이 덤으로 붙음).
//   배치·갱신  81 ~ 120 의 TextLayout::layout 과 페이지마다 GlyphRun::update + apply 시간의 중앙값·최소(ms).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/font/yr_glyph_run.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        constexpr uint32_t GLYPHS = 10000;
        constexpr uint32_t WARM = 5;

        void appendUtf8(String* s, uint32_t c) {
            if (c < 0x80) { s->pushBack(char(c)); }
            else if (c < 0x800) { s->pushBack(char(0xC0 | (c >> 6))); s->pushBack(char(0x80 | (c & 63))); }
            else { s->pushBack(char(0xE0 | (c >> 12))); s->pushBack(char(0x80 | ((c >> 6) & 63))); s->pushBack(char(0x80 | (c & 63))); }
        }

        String makeText(uint32_t seed) {
            String s;
            uint32_t r = seed, word = 0, wordLen = 3;
            for (uint32_t n = 0; n < GLYPHS; ++n) {
                r = r * 1664525u + 1013904223u;
                const uint32_t k = r >> 8;
                appendUtf8(&s, k % 7 == 0 ? 'a' + k % 26 : 0xAC00 + k % 11172);
                if (++word == wordLen) { s.pushBack(' '); word = 0; wordLen = 2 + (k >> 4) % 4; }
            }
            return s;
        }

        double median(Array<double> v) {
            if (v.empty()) { return 0; }
            std::sort(v.begin(), v.end());
            return v[v.size() / 2];
        }
        double minimum(const Array<double>& v) { return v.empty() ? 0 : *std::min_element(v.begin(), v.end()); }

        class FontPerfBlock final : public GpuTestBlock {
        public:
            ~FontPerfBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { YR_LOG("[fontperf] pipeline\n"); return false; }
                Array<uint8_t> bytes;
                const char* path = std::getenv("YR_GPUTEST_FONT");
                if (path && path[0]) {
                    FILE* fp = std::fopen(path, "rb");
                    if (!fp) { YR_LOG("[fontperf] cannot read %s\n", path); return false; }
                    std::fseek(fp, 0, SEEK_END);
                    bytes.resize(size_t(std::max(std::ftell(fp), 0L)));
                    std::fseek(fp, 0, SEEK_SET);
                    const bool rd = !bytes.empty() && std::fread(bytes.data(), 1, bytes.size(), fp) == bytes.size();
                    std::fclose(fp);
                    if (!rd) { YR_LOG("[fontperf] cannot read %s\n", path); return false; }
                }
                else { bytes = makeFont(); }
                FontCreationOptions fo;
                fo.data = bytes.data(); fo.size = bytes.size();
                const Font::Result r = Font::create(fo, &font);
                if (r != Font::Result::OK) { YR_LOG("[fontperf] Font::create -> %d\n", int(r)); return false; }
                YR_LOG("[fontperf] font %s (%u pages)\n", path && path[0] ? path : "(built-in)", font.pageCount());

                texts[0] = makeText(1);
                texts[1] = makeText(2);
                chain[0] = &font;
                options.fonts = chain; options.fontCount = 1; options.mode = FontStrikeMode::BITMAP; options.size = 16.0f;
                const uint32_t nodeWidth = node.getPass().width();
                options.width = float(nodeWidth > 16 ? nodeWidth - 16 : nodeWidth);
                // 두 글이 쓰는 페이지마다 항목 하나(그 뒤 페이지 집합은 바뀌지 않음).
                Array<uint16_t> pages;
                for (int t = 0; t < 2; ++t) {
                    if (!relayout(t)) { return false; }
                    for (const GlyphQuad& q : layout.quads()) { if (std::find(pages.begin(), pages.end(), q.page) == pages.end()) { pages.pushBack(q.page); } }
                }
                std::sort(pages.begin(), pages.end());
                // 빈 항목은 경계가 없어 씬에 넣지 못하므로 글 A 로 넣고, 1 프레임에 비웁니다.
                if (!relayout(0)) { return false; }
                for (uint16_t p : pages) {
                    auto part = makeUnique<Part>();
                    part->page = p;
                    if (!part->mat.create(pipe, font, p) || !part->run.update(layout, 0, p)) { YR_LOG("[fontperf] page %u\n", unsigned(p)); return false; }
                    part->run.apply(&part->item);
                    part->item.setMaterial(&part->mat);
                    part->t.setLocalPosition(vec2(8.0f, 8.0f));
                    part->item.source.attachTo(&part->t);
                    if (!scene.add(&part->item)) { YR_LOG("[fontperf] scene add\n"); return false; }
                    parts.pushBack(std::move(part));
                }
                tiny = Graphics::createColorCopyTarget(node.getPass(), 0, CopyTargetKind::BUFFER, 1, 1);
                if (!tiny) { YR_LOG("[fontperf] copy target\n"); return false; }
                view.camera.attachTo(&camT);
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { YR_LOG("[fontperf] view\n"); return false; }
                YR_LOG("[fontperf] text bytes %zu/%zu, items %zu\n", texts[0].size(), texts[1].size(), parts.size());
                return true;
            }

            void update(uint32_t frame) override {
                const auto now = std::chrono::steady_clock::now();
                if (frame > 1) {
                    const double interval = std::chrono::duration<double, std::milli>(now - last).count();
                    const uint32_t f = frame - 1;   // 간격은 앞 프레임의 몫
                    if (f > WARM && f <= 40) { frameEmpty.pushBack(interval); }
                    else if (f > 40 + WARM && f <= 80) { frameStatic.pushBack(interval); }
                    else if (f > 80 + WARM && f <= 120) { frameUpdate.pushBack(interval); }
                }
                last = now;
                for (int k = 0; k < 3; ++k) {
                    if (frame == 40 * uint32_t(k) + 1 + WARM) { phaseStart[k] = now; }
                    if (frame == 40 * uint32_t(k) + 40) { target->copyColorAfter(0, tiny, 0, 0); }
                    if (frame == 40 * uint32_t(k) + 41) {
                        own[k] = { this, k };
                        ++pending;
                        Graphics::readback(tiny, onOwn, &own[k]);
                    }
                }
                if (frame == 1) {
                    for (auto& p : parts) { failed = !p->run.update(layout, 0, FONT_NO_PAGE) || failed; p->run.apply(&p->item); }
                }
                else if (frame == 41) { failed = !(relayout(0) && updateRuns()) || failed; }
                else if (frame > 80 && frame <= 120) {
                    const auto t0 = std::chrono::steady_clock::now();
                    const bool ok = relayout(int(frame & 1));
                    const auto t1 = std::chrono::steady_clock::now();
                    const bool ok2 = ok && updateRuns();
                    const auto t2 = std::chrono::steady_clock::now();
                    if (!ok2) { failed = true; }
                    if (frame > 80 + WARM) {
                        layoutMs.pushBack(std::chrono::duration<double, std::milli>(t1 - t0).count());
                        updateMs.pushBack(std::chrono::duration<double, std::milli>(t2 - t1).count());
                    }
                }
            }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (frame <= 120) { YR_LOG("[fontperf] capture frame must be after 120 (got %u)\n", frame); return false; }
                return true;
            }
            bool busy() const override { return pending > 0 || done < 3; }
            bool passed() const override {
                YR_LOG("[fontperf] glyphs %zu, lines %zu\n", layout.quads().size(), layout.lines().size());
                YR_LOG("[fontperf] throughput ms/frame: empty %.3f  static %.3f  relayout+update %.3f\n", perFrame[0], perFrame[1], perFrame[2]);
                YR_LOG("[fontperf] tick interval median/min ms: empty %.3f/%.3f  static %.3f/%.3f  relayout+update %.3f/%.3f\n",
                    median(frameEmpty.clone()), minimum(frameEmpty), median(frameStatic.clone()), minimum(frameStatic), median(frameUpdate.clone()), minimum(frameUpdate));
                YR_LOG("[fontperf] layout median/min ms %.3f/%.3f, GlyphRun update (all pages + apply) %.3f/%.3f, samples %zu\n",
                    median(layoutMs.clone()), minimum(layoutMs), median(updateMs.clone()), minimum(updateMs), layoutMs.size());
                return !failed && done == 3 && layout.quads().size() >= GLYPHS;
            }

        private:
            struct Part {
                uint16_t page = 0;
                GlyphMaterial mat;
                GlyphRun run;
                Transform2D<> t;
                RenderItem2D<> item;
            };

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Font font;
            const Font* chain[1] = {};
            TextLayoutOptions options;
            String texts[2];
            TextLayout layout;
            Array<UniquePtr<Part>> parts;
            Transform2D<> camT;
            Scene2D<> scene;
            View2D view;
            std::chrono::steady_clock::time_point last;
            Array<double> frameEmpty, frameStatic, frameUpdate, layoutMs, updateMs;
            struct Own { FontPerfBlock* self; int phase; };
            std::chrono::steady_clock::time_point phaseStart[3];
            double perFrame[3] = {};
            CopyTarget tiny;
            Own own[3] = {};
            uint32_t pending = 0, done = 0;

            static void onOwn(const ReadbackResult& r, void* user) {
                const auto now = std::chrono::steady_clock::now();
                const Own* o = static_cast<const Own*>(user);
                FontPerfBlock* self = o->self;
                --self->pending;
                if (r.result != GfxResult::OK) { YR_LOG("[fontperf] own readback %d failed\n", o->phase); self->failed = true; return; }
                self->perFrame[o->phase] = std::chrono::duration<double, std::milli>(now - self->phaseStart[o->phase]).count() / double(40 - WARM);
                ++self->done;
            }
            bool failed = false;

            bool relayout(int t) {
                if (layout.layout(texts[t].data(), texts[t].size(), options) != TextLayout::Result::OK) { YR_LOG("[fontperf] layout\n"); return false; }
                return true;
            }

            bool updateRuns() {
                for (auto& p : parts) {
                    if (!p->run.update(layout, 0, p->page)) { return false; }
                    p->run.apply(&p->item);
                }
                return true;
            }

            /// ASCII + 한글 음절 전부, 비트맵 16, 페이지 하나.
            static Array<uint8_t> makeFont() {
                constexpr uint32_t PAGE = 256;
                Array<uint32_t> cps;
                for (uint32_t c = 0x20; c < 0x7F; ++c) { cps.pushBack(c); }
                for (uint32_t c = 0xAC00; c <= 0xD7A3; ++c) { cps.pushBack(c); }
                const uint32_t glyphCount = uint32_t(cps.size()) + 1;
                FontFileHeader h{};
                h.magic = FONT_FILE_MAGIC; h.version = FONT_FILE_VERSION;
                h.unitsPerEm = 1000; h.ascent = 880; h.descent = -120;
                h.glyphCount = glyphCount; h.strikeCount = 1; h.codepointCount = uint32_t(cps.size()); h.pageCount = 1;
                Array<uint8_t> o(sizeof(h));
                auto put = [&](const void* p, size_t n) { o.insert(o.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n); };
                const FontStrike strike{ FontStrikeMode::BITMAP, 16.0f, 0, 0, 1, 0, 1, 0 };
                put(&strike, sizeof(strike));
                for (uint32_t g = 0; g < glyphCount; ++g) {
                    const bool hangul = g > 0x7F - 0x20;
                    const FontGlyph gl{ int16_t(hangul ? 1000 : 560), 40, 1000, 0 };
                    put(&gl, sizeof(gl));
                }
                for (uint32_t g = 0; g < glyphCount; ++g) {
                    FontGlyphRect rc{};
                    if (g == 0 || (g < cps.size() + 1 && cps[g - 1] == ' ')) { rc.page = FONT_NO_PAGE; }
                    else { const uint32_t slot = g % 256; rc = { 0, uint16_t((slot % 16) * 16), uint16_t((slot / 16) * 16), 15, 15, 1, -13, 0 }; }
                    put(&rc, sizeof(rc));
                }
                for (uint32_t i = 0; i < cps.size(); ++i) { const FontCodepoint c{ cps[i], i + 1 }; put(&c, sizeof(c)); }
                const uint32_t dataOffset = uint32_t(o.size() + sizeof(FontPage) + 3) & ~3u;
                const FontPage p{ FontPageEncoding::RAW, uint32_t(TextureFormat::R8_UNORM), PAGE, PAGE, 1, dataOffset, PAGE * PAGE };
                put(&p, sizeof(p));
                o.resize(dataOffset, 0);
                for (uint32_t y = 0; y < PAGE; ++y) { for (uint32_t x = 0; x < PAGE; ++x) { o.pushBack(uint8_t((x * 37 + y * 91 + x * y) & 255)); } }
                h.fileSize = uint32_t(o.size());
                std::memcpy(o.data(), &h, sizeof(h));
                return o;
            }
        };
    }

    GpuTestBlock* createFontPerfBlock() { return new FontPerfBlock(); }
}
