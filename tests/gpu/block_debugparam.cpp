// debugparam 블록(spec-11 M3): Debug Parameter 표 → DebugParamView 로 만든 UI 트리 → UI 렌더러(640×360 만).
// 애셋: 손 글꼴 F1(ui 블록의 비트맵 16px 'A'·'B', 나머지 글자는 glyph 0 상자)·문서·스타일을 블록이 메모리 팩(묶음 "dp")으로 붙입니다.
// 표(setup 에서 등록): lab/{rebuild(트리거, order -1), a_check, count(int), mode(enum 드롭다운), name(String), offset(vec3),
//   radius(Ranged<float> 0~4 단계 0.5), sub/{x(float), y(bool)}, tint(색)}, other/{w, z}(int, order 5).
// setup 의 CPU 검사(실패면 setup false → 종료 코드 1, 이유는 로그):
//   붙인 뒤 맨 위 묶음 lab·other(접힘) 차례, lab 머리 누름 → 펼침 + 몸의 차례(order → 이름: rebuild, a_check, count, mode, name, offset,
//   radius, sub(묶음), tint), 가짜 포인터 열로 체크·슬라이더 끌기·트리거·드롭다운(펼침 → 셋째 항목)을 바꾸고 반영(applyRequests) 뒤 표 값과
//   popTrigger, 코드 request → view.update 뒤 number 칸 값, sub 를 펼친 뒤 drop("lab/sub/x") → sub 몸만 다시(lab 의 다른 줄 성분은 그대로),
//   other/z 의 order 를 바꿔 other 안 차례가 뒤집힘 → other 몸만 다시(맨 위·lab 그대로), 같은 order 로 다시 부르면 아무것도 다시 안 만듦,
//   반영 기다리는 동안(pending) 표의 옛 값으로 되돌리지 않음.
// 그림 검사(성분 차 TOLERANCE 이하): 지움, 그릇 배경, 체크 표(mark-color), 색 미리보기(선형 (0.5, 0.25, 1, 1) → sRGB #bc89ff), 슬라이더 채움·밖.
#include "yr_gputest.h"
#include "../../src/core/yr_debug_param.h"
#include "../../src/core/yr_debug_param_enum.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/font/yr_font.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_debug_param.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        const uint8_t CLEAR[3] = { 16, 24, 40 };
        enum class LabMode { FORWARD, DEFERRED, CLUSTER };

        const char* const DOC_TEXT =
            "<ui reference=\"640 360\" style=\"dp/style\">\n"
            "  <panel id=\"debug\" font=\"dp/f1\" font-mode=\"bitmap\" font-size=\"16\" text-color=\"#e0e0e0\" background=\"#202830\"\n"
            "         width=\"620\" height=\"340\" margin=\"10\" padding=\"6\" clip=\"true\"/>\n"
            "</ui>\n";
        const char* const STYLE_TEXT =
            "<style>\n"
            "  <rule select=\".dp-group-header\" background=\"#405060\" padding=\"2 4\"/>\n"
            "  <rule select=\".dp-row\" height=\"20\"/>\n"
            "  <rule select=\".dp-check\" background=\"#303030\" padding=\"3\" mark-color=\"#40ff40\"/>\n"
            "  <rule select=\".dp-slider\" background=\"#303030\" fill-color=\"#3080ff\" thumb-color=\"#ffffff\" thumb-width=\"6\" width=\"96\"/>\n"
            "  <rule select=\".dp-label\" width=\"60\"/>\n"
            "  <rule select=\".dp-color-hex\" background=\"#383838\" width=\"60\"/>\n"
            "  <rule select=\".dp-number\" background=\"#383838\"/>\n"
            "  <rule select=\".dp-input\" background=\"#383838\"/>\n"
            "  <rule select=\".dp-dropdown\" background=\"#384858\" width=\"100\"/>\n"
            "  <rule select=\".dropdown-list\" background=\"#101010\"/>\n"
            "  <rule select=\".dp-button\" background=\"#605030\" padding=\"0 6\"/>\n"
            "</style>\n";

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

        class DebugParamBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr int TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~DebugParamBlock() override {
                view.detach();
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[debugparam] size must be 640x360\n"); return false; }
                if (!renderer.create()) { YR_LOG("[debugparam] renderer\n"); return false; }
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[debugparam] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                ui::Element* box = root.find("debug");
                if (!box) { YR_LOG("[debugparam] no container\n"); return false; }
                if (!runChecks(box)) { return false; }
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                view.update();
                root.update();
                root.buildDrawList(&list);
                if (frame == 1) { YR_LOG("[debugparam] items %u runs %u\n", list.itemCount(), list.runCount()); }
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.width != 640 || img.height != 360 || img.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[debugparam] f%u readback %u\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0;
                auto expect = [&](int x, int y, int r, int g, int b, const char* what) {
                    const uint8_t* p = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                    const int e[3] = { r, g, b };
                    for (int c = 0; c < 3; ++c) {
                        if (std::abs(int(p[c]) - e[c]) > TOLERANCE) {
                            if (fails < 12) { YR_LOG("[debugparam] f%u %s (%d,%d) got %u %u %u want %d %d %d\n", frame, what, x, y, p[0], p[1], p[2], r, g, b); }
                            ++fails;
                            return;
                        }
                    }
                };
                expect(3, 3, CLEAR[0], CLEAR[1], CLEAR[2], "clear");
                expect(625, 345, 0x20, 0x28, 0x30, "container");
                expect(int(markAt.x), int(markAt.y), 0x40, 0xFF, 0x40, "check mark");
                expect(int(previewAt.x), int(previewAt.y), 0xBC, 0x89, 0xFF, "color preview");
                expect(int(fillAt.x), int(fillAt.y), 0x30, 0x80, 0xFF, "slider fill");
                expect(int(emptyAt.x), int(emptyAt.y), 0x30, 0x30, 0x30, "slider empty");
                return fails == 0;
            }

        private:
            static vec2 centerOf(const ui::Element* e) { return vec2(e->rect().x + e->rect().width * 0.5f, e->rect().y + e->rect().height * 0.5f); }

            void click(const ui::Element* e) {
                const vec2 c = centerOf(e);
                root.pointerMove(-1, c);
                root.pointerDown(-1, c);
                root.pointerUp(-1, c);
            }

            /// 표 반영 → view 맞춤 → 배치(한 프레임의 앞부분과 같은 차례).
            void frameStep() {
                DebugParam::applyRequests();
                view.update();
                root.update();
            }

            /// 묶음(dp-group) 또는 잎(dp-row)의 이름: 묶음은 머리 글("+ x"/"- x"), 잎은 이름 글(트리거는 버튼 글).
            static StringView nameOf(const ui::Element* e) {
                const ui::Element* t = e->hasClass("dp-color") ? e->child(0)->child(0) : e->child(0);
                return static_cast<const ui::Text*>(t)->shownText();
            }

            /// 몸의 i 번째 잎·묶음(잎 다음 형제인 이유 줄 dp-reason 은 건너뜀 — spec-27 잠금).
            static ui::Element* item(const ui::Element* body, size_t i) {
                for (size_t k = 0; k < body->childCount(); ++k) {
                    ui::Element* c = const_cast<ui::Element*>(body->child(k));
                    if (c->hasClass("dp-reason")) { continue; }
                    if (i-- == 0) { return c; }
                }
                return nullptr;
            }
            static size_t itemCount(const ui::Element* body) {
                size_t n = 0;
                for (size_t k = 0; k < body->childCount(); ++k) { n += body->child(k)->hasClass("dp-reason") ? 0 : 1; }
                return n;
            }
            static StringView prop(const ui::Element* e, StringView name) {
                bool found = false;
                return e->property(name, &found);
            }
            /// 잎 줄 다음 형제(이유 줄).
            static ui::Element* reasonOf(const ui::Element* row) {
                const ui::Element* body = row->parent();
                for (size_t k = 0; k + 1 < body->childCount(); ++k) {
                    if (body->child(k) == row) { return const_cast<ui::Element*>(body->child(k + 1)); }
                }
                return nullptr;
            }

            bool expectOrder(const ui::Element* body, const char* const* names, size_t n, const char* what) {
                bool ok = itemCount(body) == n;
                for (size_t i = 0; ok && i < n; ++i) { ok = nameOf(item(body, i)) == names[i]; }
                if (!ok) {
                    YR_LOG("[debugparam] order %s: %u children\n", what, unsigned(itemCount(body)));
                    for (size_t i = 0; i < itemCount(body); ++i) {
                        const String s(nameOf(item(body, i)));
                        YR_LOG("[debugparam]   %u '%s'\n", unsigned(i), s.cStr());
                    }
                }
                return ok;
            }

            bool runChecks(ui::Element* box) {
                DebugParam::popTrigger("lab/rebuild", -1);
                DebugParam::get<bool, UiCheck>("lab/a_check", false);
                DebugParam::get<int32_t, UiInput>("lab/count", 3);
                DebugParam::get<LabMode, UiDropdown>("lab/mode", LabMode::FORWARD);
                DebugParam::get<String, UiText>("lab/name", String("AB"));
                DebugParam::get<vec3, UiInput>("lab/offset", vec3(1, 2, 3));
                DebugParam::get<Ranged<float>, UiSlider>("lab/radius", { 0, 4, 1, 0.5f });
                DebugParam::get<float, UiInput>("lab/sub/x", 0.5f);
                DebugParam::get<bool, UiCheck>("lab/sub/y", true);
                DebugParam::get<vec4, UiColor>("lab/tint", vec4(0.5f, 0.25f, 1.0f, 1.0f));
                DebugParam::get<int32_t, UiInput>("other/w", 1, 5);
                DebugParam::get<int32_t, UiInput>("other/z", 7, 5);

                if (!view.attach(box)) { YR_LOG("[debugparam] attach\n"); return false; }
                root.update();
                ui::Element* top = box->child(box->childCount() - 1);
                const char* topNames[2] = { "+ lab", "+ other" };
                if (!expectOrder(top, topNames, 2, "top")) { return false; }
                ui::Element* lab = top->child(0);
                ui::Element* other = top->child(1);
                click(lab->child(0));   // lab 머리
                root.update();
                ui::Element* labBody = lab->child(1);
                const char* labNames[9] = { "rebuild", "a_check", "count", "mode", "name", "offset", "radius", "+ sub", "tint" };
                if (nameOf(lab) != "- lab" || !expectOrder(labBody, labNames, 9, "lab")) { return false; }

                // 체크·트리거·슬라이더·드롭다운을 가짜 포인터로.
                ui::Element* checkRow = item(labBody, 1);
                ui::Element* check = checkRow->child(1);
                click(check);
                click(item(labBody, 0)->child(0));   // rebuild 버튼
                ui::Element* slider = item(labBody, 6)->child(1);
                {
                    const ui::Rect r = slider->rect();
                    const vec2 a(r.x + 2, r.y + r.height * 0.5f), b(r.x + (r.width - 48) * 0.8f, r.y + r.height * 0.5f);
                    root.pointerMove(-1, a);
                    root.pointerDown(-1, a);
                    root.pointerMove(-1, b);
                    root.pointerUp(-1, b);
                }
                ui::Element* dropdown = item(labBody, 3)->child(1);
                click(dropdown);
                root.update();
                {
                    ui::Element* listEl = dropdown->child(dropdown->childCount() - 1);
                    if (listEl->childCount() != 3) { YR_LOG("[debugparam] dropdown items %u\n", unsigned(listEl->childCount())); return false; }
                    // 항목은 목록 폭을 채움(E5): 글 옆 빈 곳(목록 오른쪽 끝 바로 안)을 눌러도 그 항목이 골라짐.
                    const ui::Rect lr = listEl->rect(), ir = listEl->child(2)->rect();
                    if (ir.width < lr.width * 0.9f) { YR_LOG("[debugparam] dropdown item width %g of list %g\n", double(ir.width), double(lr.width)); return false; }
                    const vec2 edge(ir.x + ir.width - 2, ir.y + ir.height * 0.5f);
                    root.pointerMove(-1, edge);
                    root.pointerDown(-1, edge);
                    root.pointerUp(-1, edge);
                }
                // 반영 전에는 표가 그대로.
                if (DebugParam::get<bool, UiCheck>("lab/a_check", false)) { YR_LOG("[debugparam] applied too early\n"); return false; }
                // 반영 전 view.update: 보낸 값(pending)을 표의 옛 값으로 되돌리지 않음.
                view.update();
                if (!static_cast<ui::Check*>(check)->checked()) { YR_LOG("[debugparam] pending reverted\n"); return false; }
                frameStep();
                const Ranged<float> radius = DebugParam::get<Ranged<float>, UiSlider>("lab/radius", { 0, 0, 0, 0 });
                const float rv = radius.val;
                if (!DebugParam::get<bool, UiCheck>("lab/a_check", false) || !DebugParam::popTrigger("lab/rebuild") || DebugParam::popTrigger("lab/rebuild") ||
                    DebugParam::get<LabMode, UiDropdown>("lab/mode", LabMode::FORWARD) != LabMode::CLUSTER || !(rv > 1.0f && rv <= 4.0f) ||
                    std::fabs(rv * 2.0f - std::round(rv * 2.0f)) > 1e-4f || radius.min != 0 || radius.max != 4) {
                    YR_LOG("[debugparam] values after apply (radius %.3f)\n", double(rv));
                    return false;
                }
                // 값 글은 slider 자신이 그림(spec-28 UV — 오른쪽 끝·늘, step 0.5 라 소수 3 자리).
                const String radiusText(static_cast<ui::Text*>(slider)->shownText());
                char want[32];
                std::snprintf(want, sizeof(want), "%.3f", double(rv));
                if (radiusText.view() != StringView(want) || rv == 4.0f) {
                    YR_LOG("[debugparam] slider value text '%s'\n", radiusText.cStr());
                    return false;
                }
                // 코드 request → UI 가 따라감.
                DebugParam::request<int32_t>("lab/count", 42);
                DebugParam::request<Ranged<float>>("lab/radius", { 9, 9, 4.0f, 9 });
                frameStep();
                if (static_cast<ui::NumberField*>(item(labBody, 2)->child(1))->value() != 42.0f || static_cast<ui::Slider*>(slider)->value() != 4.0f ||
                    static_cast<ui::Text*>(slider)->shownText() != "4.000") {
                    YR_LOG("[debugparam] ui did not follow the table\n");
                    return false;
                }
                // 코드가 바꾼 enum·vec3 도 따라감(vec3 는 칸마다 제 성분).
                DebugParam::request<LabMode>("lab/mode", LabMode::DEFERRED);
                DebugParam::request<vec3>("lab/offset", vec3(5, 6, 7));
                frameStep();
                {
                    const ui::Element* off = item(labBody, 5);
                    if (static_cast<ui::Dropdown*>(dropdown)->selected() != 1 || static_cast<const ui::NumberField*>(off->child(1))->value() != 5.0f ||
                        static_cast<const ui::NumberField*>(off->child(2))->value() != 6.0f || static_cast<const ui::NumberField*>(off->child(3))->value() != 7.0f) {
                        YR_LOG("[debugparam] enum/vec3 did not follow the table\n");
                        return false;
                    }
                }
                // 반영 사이의 끌기: 먼저 보낸 값(v1)이 반영돼도 그 뒤 보낸 값(v2 = 0)을 덮지 않음(pending).
                {
                    const ui::Rect r = slider->rect();
                    const vec2 a(r.x + (r.width - 48) * 0.3f, r.y + r.height * 0.5f), b(r.x + 1, r.y + r.height * 0.5f);
                    // 터치 포인터(7)로 — 마우스로 0.4 초 안에 다시 누르면 입력 모드(두 번 누름)라서.
                    root.pointerDown(7, a);
                    DebugParam::applyRequests();   // 표 = v1
                    root.pointerMove(7, b);        // v2 = 0 보냄(아직 반영 안 됨)
                    view.update();
                    const float shownNow = static_cast<ui::Slider*>(slider)->value();
                    root.pointerUp(7, b);
                    frameStep();
                    const float applied = DebugParam::get<Ranged<float>, UiSlider>("lab/radius", { 0, 0, 0, 0 }).val;
                    if (shownNow != 0.0f || applied != 0.0f) {
                        YR_LOG("[debugparam] drag between applies: shown %.2f applied %.2f\n", double(shownNow), double(applied));
                        return false;
                    }
                    DebugParam::request<Ranged<float>>("lab/radius", { 0, 0, 4.0f, 0 });   // 그림 검사는 끝(4)에서
                    frameStep();
                }

                // sub 를 펼친 뒤 drop("lab/sub/x"): sub 몸만 다시.
                ui::Element* sub = item(labBody, 7);
                click(sub->child(0));
                root.update();
                const char* subNames[2] = { "x", "y" };
                if (!expectOrder(sub->child(1), subNames, 2, "sub")) { return false; }
                // 다시 만들었는지는 포인터가 아니라 표식 클래스로 봄(버린 성분의 주소를 새 성분이 다시 받을 수 있음).
                item(sub->child(1), 1)->addClass("t-old");
                checkRow->addClass("t-old");
                sub->addClass("t-old");
                other->addClass("t-old");
                DebugParam::drop("lab/sub/x");
                frameStep();
                const char* subNames2[1] = { "y" };
                if (!expectOrder(sub->child(1), subNames2, 1, "sub after drop") || !item(labBody, 1)->hasClass("t-old") || !item(labBody, 7)->hasClass("t-old") ||
                    item(sub->child(1), 0)->hasClass("t-old")) {
                    YR_LOG("[debugparam] drop rebuilt the wrong group\n");
                    return false;
                }
                // other 를 펼치고 z 의 order 를 바꿔 차례를 뒤집음(w, z → z, w): other 몸만 다시(맨 위·lab 그대로 — other 묶음 order 는 2 로).
                click(other->child(0));
                root.update();
                const char* otherNames[2] = { "w", "z" };
                if (!expectOrder(other->child(1), otherNames, 2, "other")) { return false; }
                item(other->child(1), 0)->addClass("t-old");
                DebugParam::get<int32_t, UiInput>("other/z", 0, 2);
                frameStep();
                const char* otherNames2[2] = { "z", "w" };
                if (!expectOrder(other->child(1), otherNames2, 2, "other after") || item(other->child(1), 1)->hasClass("t-old") ||
                    !item(labBody, 1)->hasClass("t-old") || !top->child(1)->hasClass("t-old")) {
                    YR_LOG("[debugparam] order change rebuilt the wrong group\n");
                    return false;
                }
                // 같은 order 로 다시 부르면 아무것도 다시 만들지 않음.
                item(other->child(1), 0)->addClass("t-old");
                DebugParam::get<int32_t, UiInput>("other/z", 0, 2);
                frameStep();
                if (!item(other->child(1), 0)->hasClass("t-old")) { YR_LOG("[debugparam] rebuilt without change\n"); return false; }
                const char* topNames2[2] = { "- lab", "- other" };
                if (!expectOrder(top, topNames2, 2, "top after")) { return false; }

                // 색 16진 줄(spec-28 축 5): 선형 (0.5, 0.25, 1, 1) → "#BC89FFFF", 입력 "#C08000C0"(sRGB 192·128·0) → 선형 (0.527, 0.216, 0, 192/255),
                // 못 읽는 글은 표를 바꾸지 않고 포커스를 잃은 뒤 지금 값의 글로 되돌림.
                ui::Element* tintRow = item(labBody, 8);
                if (!tintRow->hasClass("dp-color") || tintRow->childCount() != 3 || tintRow->child(0)->childCount() != 3 || tintRow->child(1)->childCount() != 2 || tintRow->child(2)->childCount() != 2) {
                    YR_LOG("[debugparam] color rows: %u\n", unsigned(tintRow->childCount()));
                    return false;
                }
                ui::TextField* hex = static_cast<ui::TextField*>(const_cast<ui::Element*>(tintRow->child(0)->child(2)));
                if (hex->text() != "#BC89FFFF" || static_cast<const ui::Text*>(tintRow->child(1)->child(0))->shownText() != "0.500") {
                    YR_LOG("[debugparam] color row: %u children hex '%s'\n", unsigned(tintRow->childCount()), String(hex->text()).cStr());
                    return false;
                }
                root.setFocus(hex);
                hex->setProperty("text", "#C08000C0");
                root.key(Key::ENTER, true);
                root.key(Key::ENTER, false);
                root.setFocus(nullptr);
                frameStep();
                {
                    const vec4 t = DebugParam::get<vec4, UiColor>("lab/tint", vec4(0.0f));
                    if (std::fabs(t.x - 0.5271f) > 2e-3f || std::fabs(t.y - 0.2159f) > 2e-3f || t.z != 0.0f || std::fabs(t.w - 192.0f / 255.0f) > 1e-6f || hex->text() != "#C08000C0") {
                        YR_LOG("[debugparam] hex in: %.4f %.4f %.4f %.4f '%s'\n", double(t.x), double(t.y), double(t.z), double(t.w), String(hex->text()).cStr());
                        return false;
                    }
                }
                root.setFocus(hex);
                hex->setProperty("text", "zz");
                root.key(Key::ENTER, true);
                root.key(Key::ENTER, false);
                frameStep();
                root.setFocus(nullptr);
                frameStep();
                if (DebugParam::get<vec4, UiColor>("lab/tint", vec4(0.0f)).z != 0.0f || hex->text() != "#C08000C0") {
                    YR_LOG("[debugparam] hex unreadable not restored '%s'\n", String(hex->text()).cStr());
                    return false;
                }
                // 입력 중(포커스)에는 표가 바뀌어도 16진 줄을 덮지 않고, 못 읽는 글로 포커스를 잃으면 지금 값의 글로.
                root.setFocus(hex);
                hex->setProperty("text", "#1");
                DebugParam::request<vec4>("lab/tint", vec4(0.0f, 0.0f, 0.0f, 1.0f));
                frameStep();
                if (hex->text() != "#1") { YR_LOG("[debugparam] hex overwritten while editing\n"); return false; }
                root.setFocus(nullptr);
                frameStep();
                if (hex->text() != "#000000FF") { YR_LOG("[debugparam] hex after blur '%s'\n", String(hex->text()).cStr()); return false; }
                DebugParam::request<vec4>("lab/tint", vec4(0.5f, 0.25f, 1.0f, 1.0f));
                frameStep();

                // 잠금(spec-27): 통째 잠금 → 체크 disabled·이유 줄 보임, 값 하나 잠금 → 드롭다운 항목 꺼짐·이유 "CLUSTER: …"·눌러도 안 바뀜,
                // 풀면 되돌아감(그림은 푼 채로 찍음). 이유 글은 글꼴에 있는 'A'·'B' 로.
                {
                    ui::Element* checkReason = reasonOf(checkRow);
                    ui::Element* modeReason = reasonOf(item(labBody, 3));
                    ui::Dropdown* dd = static_cast<ui::Dropdown*>(dropdown);
                    if (!checkReason || !modeReason || !checkReason->hasClass("dp-reason") || prop(checkReason, "visible") != StringView("false")) {
                        YR_LOG("[debugparam] lock: reason rows missing\n");
                        return false;
                    }
                    const bool checkedBefore = DebugParam::get<bool, UiCheck>("lab/a_check", false);
                    DebugParam::lock("lab/a_check", "AB");
                    DebugParam::lockOption("lab/mode", LabMode::CLUSTER, "B");
                    frameStep();
                    if (!check->hasClass("disabled") || prop(checkReason, "visible") != StringView("true") || static_cast<ui::Text*>(checkReason)->shownText() != "AB" ||
                        dd->isOptionEnabled(2) || !dd->isOptionEnabled(1) || dropdown->hasClass("disabled") || prop(modeReason, "visible") != StringView("true") ||
                        static_cast<ui::Text*>(modeReason)->shownText() != "CLUSTER: B") {
                        YR_LOG("[debugparam] lock not shown\n");
                        return false;
                    }
                    // 잠긴 체크를 눌러도 바꾸기가 나가지 않고, 꺼진 항목을 눌러도 고르지 않음
                    click(check);
                    click(dropdown);
                    root.update();
                    ui::Element* listEl = dropdown->child(dropdown->childCount() - 1);
                    if (!dd->isOpen() || !listEl->child(2)->hasClass("disabled")) { YR_LOG("[debugparam] lock: list item not disabled\n"); return false; }
                    click(listEl->child(2));
                    root.update();
                    if (dd->isOpen()) { dd->close(); }
                    frameStep();
                    if (DebugParam::get<bool, UiCheck>("lab/a_check", false) != checkedBefore ||
                        DebugParam::get<LabMode, UiDropdown>("lab/mode", LabMode::FORWARD) != LabMode::DEFERRED) {
                        YR_LOG("[debugparam] lock: locked widget changed the table\n");
                        return false;
                    }
                    DebugParam::unlock("lab/a_check");
                    DebugParam::unlockOption("lab/mode", LabMode::CLUSTER);
                    frameStep();
                    if (check->hasClass("disabled") || prop(checkReason, "visible") != StringView("false") || !dd->isOptionEnabled(2) ||
                        prop(modeReason, "visible") != StringView("false")) {
                        YR_LOG("[debugparam] unlock not shown\n");
                        return false;
                    }
                }

                // 그림 검사 자리.
                root.update();
                const ui::Rect cr = check->rect();
                markAt = vec2(cr.x + cr.width * 0.5f, cr.y + cr.height * 0.5f);
                previewAt = centerOf(tintRow->child(0)->child(1));
                const ui::Rect sr = slider->rect();
                fillAt = vec2(sr.x + 3, sr.y + sr.height * 0.5f);   // 값 4(끝) → 거의 다 채움
                // 비어 있는 슬라이더 자리: 색의 R 채널(값 0.5)의 막대 오른쪽 끝 근처(막대 = 너비 − 값 칸 48).
                const ui::Rect rr = tintRow->child(1)->child(0)->rect();
                emptyAt = vec2(rr.x + rr.width - 48 - 2, rr.y + rr.height * 0.5f);
                YR_LOG("[debugparam] checks ok: radius %.2f, check (%.0f,%.0f), preview (%.0f,%.0f)\n", double(rv), double(markAt.x), double(markAt.y),
                       double(previewAt.x), double(previewAt.y));
                return true;
            }

            bool loadDocument() {
                // F1: 비트맵 16px, 'A'·'B'(ui 블록의 F1 과 같은 글리프 — 다른 글자는 glyph 0 상자).
                HandFont& a = handF1;
                a.h.unitsPerEm = 1000; a.h.ascent = 800; a.h.descent = -200; a.h.lineGap = 0;
                a.glyphs = { { 625, 50, 1000, 100 }, { 625, 50, 1000, 100 }, { 750, 0, 1000, 100 } };
                a.codepoints = { 0, 'A', 'B' };
                a.strikes = { { FontStrikeMode::BITMAP, 16.0f, 0, 0, 1, 0, 1, 0 } };
                a.rects = { { 0, 40, 2, 8, 12, 1, -12, 0 }, { 0, 2, 3, 8, 12, 1, -12, 0 }, { 0, 12, 3, 9, 12, 0, -12, 0 } };
                a.page.resize(64 * 64);
                for (uint32_t y = 0; y < 64; ++y) { for (uint32_t x = 0; x < 64; ++x) { a.page[y * 64 + x] = uint8_t((x * 29 + y * 53 + x * y) & 255); } }

                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    static Array<uint8_t> pack;
                    static Array<uint8_t> fontBytes;
                    fontBytes = writeFont(handF1);
                    const char* paths[3] = { "dp/f1", "dp/menu", "dp/style" };   // 형식 번호 순(FONT 가 앞)
                    const AssetType types[3] = { AssetType::FONT, AssetType::UI_DOCUMENT, AssetType::UI_STYLE };
                    const uint8_t* datas[3] = { fontBytes.data(), reinterpret_cast<const uint8_t*>(DOC_TEXT), reinterpret_cast<const uint8_t*>(STYLE_TEXT) };
                    const size_t sizes[3] = { fontBytes.size(), std::strlen(DOC_TEXT), std::strlen(STYLE_TEXT) };
                    String chars("dp", 3);   // 묶음 이름 "dp" + NUL
                    uint32_t pathAt[3];
                    for (int i = 0; i < 3; ++i) { pathAt[i] = uint32_t(chars.size()); chars.append(paths[i]); chars.pushBack('\0'); }
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 3 * sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    size_t raw = 0;
                    for (size_t n : sizes) { raw += n; }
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
                        const size_t n = sizes[i];
                        const PackEntry e{ types[i], pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, n };
                        std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                        std::memcpy(pack.data() + dataAt + off, datas[i], n);
                        off += n;
                    }
                    std::memcpy(pack.data() + at, chars.data(), chars.size());
                    if (!attachAssetPack(pack.data(), pack.size())) {
                        YR_LOG("[debugparam] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                assets.order<ui::Document>("dp/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[debugparam] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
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
            DebugParamView view;
            HandFont handF1;
            vec2 markAt, previewAt, fillAt, emptyAt;
        };
    }

    GpuTestBlock* createDebugParamBlock() { return new DebugParamBlock(); }
}
