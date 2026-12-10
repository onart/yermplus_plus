// textarea 블록(spec-48 ME3): 여러 줄 편집기 ui::TextArea 의 편집(CPU)과 그림(실제 글꼴 — Noto Sans Mono + 한글 대신 Noto Sans KR, 비트맵 16
// RAW, EMBED 팩 gputest_textarea.yrpack — 굽기 설정 fonts/ta_mono.fontbake·fonts/ta_kr.fontbake)을 봅니다(640×360 만). 문서는 블록이 메모리 팩으로 붙입니다.
// 편집 검사(setup, edit 상자 — Root 에 키·문자·조합을 직접 넣음): 처음 글의 \r\n·\r·제어 문자, 타자 묶음(공백 뒤 낱말에서 끊음)·되돌리기·다시 하기,
//   Enter 들여쓰기 이어감, 들여쓰기 공백 안 Backspace(탭 멈춤까지), Tab(멈춤까지 공백)·여러 줄 Tab·Shift+Tab, Ctrl+방향·Ctrl+Backspace(낱말),
//   Home(들여쓰기 끝 ↔ 줄 머리), 넓은 글자 줄의 위·아래(칸 자리 유지), Ctrl+D(줄 복제)·Ctrl+Shift+K(줄 지우기), Ctrl+C·X 의 글(시험용 하위
//   클래스로 클립보드 몫을 읽음 — OS 클립보드는 건드리지 않음), 붙이기(\r\n), undo-limit, 탭 문자 칸(insert-spaces=false).
// 장면(지움 (16, 24, 40), 상자 배경 #202830, 글 #E0E0E0):
//   view  300×120, padding 4. 열두 줄(세로 넘침)과 긴 줄(가로 넘침), 탭·한글. 포커스 없음, 선택 (0,4)~(1,5).
//   edit  300×120, padding 4. 편집 검사 뒤 글을 바꾸고 포커스 + 긴 줄 끝 캐럿(가로 스크롤) + 조합 중 「한」.
//   code  300×162, padding 4, syntax="glsl"(ME4) — 꼴 초록·키워드 빨강·수 노랑·주석 파랑, 연산자·이름은 text-color. 한 번 그린 뒤 줄 2 머리에
//         「k\n/*」 를 붙여 넣어(넣은 첫 줄 「k」 는 끝 상태가 그대로라도 넣은 줄 끝까지 읽어야 함) 줄 3~5 가 주석으로 바뀌고(끝 상태가 아래로
//         번짐) 「*/」 뒤와 줄 6 은 원래 색인지 봅니다(부분 다시 읽기). 여백 표식(ME5): 줄 1 막대·줄 2 배경을 달고 붙이기 뒤 배경이 줄 3 으로.
// 여백(ME5, line-numbers 기본 켬): 세 상자 모두 줄 번호 칸이 있음. 편집 검사에 표식 이동(위에 줄 넣기·표식 줄 머리 Enter·표식 줄 지우기·
//   여러 줄 지우기)·message 복사, 그림 검사에 막대·줄 배경·줄 번호 칸 잉크.
// 그림 검사(성분 차 TOLERANCE 이하 — 칸·줄 자리는 caretRect 로 잼): 선택 사각형(탭 칸·줄 끝 줄바꿈 칸 — 글자 없는 칸)과 선택 밖, 글자 칸에 잉크가
//   있고 공백 칸은 비어 있음, 한글이 두 칸의 가운데(잉크 범위), 오른쪽·왼쪽 패딩에 글이 새지 않음(가로 스크롤 양쪽), 막대 엄지, 캐럿, 조합 밑줄,
//   code 글자 칸의 가장 진한 픽셀이 어느 색에 가장 가까운지(바탕에서 그 색 쪽으로 섞인 꼴).
#include "yr_gputest.h"
#include "yr_gputest_textarea_yrpack.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/platform/yr_file.h"
#include "../../src/font/yr_font.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_registry.h"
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
        const uint8_t BG[3] = { 0x20, 0x28, 0x30 };
        const uint8_t FG[3] = { 0xE0, 0xE0, 0xE0 };

        const char* const DOC_TEXT =
            "<ui reference=\"640 360\">\n"
            "  <textarea id=\"view\" font=\"ta/mono ta/kr\" font-mode=\"bitmap\" font-size=\"16\" text-color=\"#e0e0e0\" background=\"#202830\"\n"
            "            width=\"300\" height=\"120\" padding=\"4\" margin=\"20 0 0 20\" focusable=\"true\"/>\n"
            "  <textarea id=\"edit\" font=\"ta/mono ta/kr\" font-mode=\"bitmap\" font-size=\"16\" text-color=\"#e0e0e0\" background=\"#202830\"\n"
            "            width=\"300\" height=\"120\" padding=\"4\" margin=\"20 0 0 340\" focusable=\"true\"/>\n"
            "  <textarea id=\"code\" font=\"ta/mono ta/kr\" font-mode=\"bitmap\" font-size=\"16\" text-color=\"#e0e0e0\" background=\"#202830\"\n"
            "            width=\"300\" height=\"162\" padding=\"4\" margin=\"160 0 0 20\" focusable=\"true\" syntax=\"glsl\"\n"
            "            syntax-type=\"#60ff60\" syntax-keyword=\"#ff6060\" syntax-number=\"#ffff40\" syntax-comment=\"#6080ff\"/>\n"
            "</ui>\n";

        // 색칠 상자: 줄 2 머리에 「k\n/*」 를 붙이기 전
        const char* const CODE_TEXT = "vec4 a = 1.0;\nout b; // c\nx\ny\n*/ vec4 z;\nout w;";
        // 칸 색: 0 글(text-color), 1 꼴, 2 키워드, 3 수, 4 주석
        // 여백 표식 색(RGBA8, R 이 낮은 바이트): 막대 빨강(불투명), 줄 배경 파랑 알파 0x80
        const uint32_t CODE_BAR = 0xFF0000FFu, CODE_LINE = 0x80C04020u;
        const uint8_t CODE_COLORS[5][3] ={ { 0xE0, 0xE0, 0xE0 }, { 0x60, 0xFF, 0x60 }, { 0xFF, 0x60, 0x60 }, { 0xFF, 0xFF, 0x40 }, { 0x60, 0x80, 0xFF } };

        // 열두 줄: 0 "int main() {", 1 탭 + 한글 주석, 2 긴 줄(가로 넘침), 3~11 짧은 줄
        const char* const VIEW_TEXT =
            "int main() {\n"
            "\tint a = 1; // \xED\x95\x9C\xEA\xB8\x80 \xEC\xA3\xBC\xEC\x84\x9D\n"
            "    return a + 0x7F; /* a long line that runs past the right edge of the box */\n"
            "}\nx1\nx2\nx3\nx4\nx5\nx6\nx7\nx8";

        /// 클립보드 몫·붙이기를 시험에서 읽고 넣는 하위 클래스(ui::Input 이 하는 일을 손으로).
        class ProbeArea final : public ui::TextArea {
        public:
            bool takeCopy(String* out) {
                if (!hasClipboardOut_) { return false; }
                hasClipboardOut_ = false;
                out->assign(clipboardOut_.data(), clipboardOut_.size());
                return true;
            }
            bool takePasteWanted() {
                const bool w = pasteWanted_;
                pasteWanted_ = false;
                return w;
            }
            void paste(StringView s) { pasteText(s); }
        };

        class TextAreaBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr int TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~TextAreaBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[textarea] size must be 640x360\n"); return false; }
                if (!renderer.create()) { YR_LOG("[textarea] renderer\n"); return false; }
                if (!loadDocument()) { return false; }
                registry = ui::Registry::builtin();
                registry.add("textarea", [] { return UniquePtr<ui::Element>(new ProbeArea()); });
                if (root.build(document, registry) != ui::Root::Result::OK) { YR_LOG("[textarea] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                view = static_cast<ProbeArea*>(root.find("view"));
                edit = static_cast<ProbeArea*>(root.find("edit"));
                code = static_cast<ProbeArea*>(root.find("code"));
                if (!view || !edit || !code) { YR_LOG("[textarea] no textarea\n"); return false; }
                if (code->syntax() != &ui::SYNTAX_GLSL || view->syntax() != nullptr) { YR_LOG("[textarea] syntax property\n"); return false; }
                root.update();
                if (!checkEditing()) { return false; }

                // 그림 상태: view 는 글 + 선택(포커스 없음), edit 는 긴 줄 끝 캐럿 + 조합 「한」(포커스)
                view->setProperty("text", VIEW_TEXT);
                edit->setProperty("text", "short\n\tindented line\nthe last line is long enough to scroll the box sideways: 0123456789");
                root.update();
                if (view->lineCount() != 12 || edit->lineCount() != 3) { YR_LOG("[textarea] scene lines %u %u\n", view->lineCount(), edit->lineCount()); return false; }
                // 칸·줄 자리: caretRect 로 잼(그 뒤 선택을 둠)
                view->setCaret(ui::TextPosition{ 0, 0 }, false);
                const ui::Rect c0 = view->caretRect();
                view->setCaret(ui::TextPosition{ 0, 1 }, false);
                const ui::Rect c1 = view->caretRect();
                view->setCaret(ui::TextPosition{ 1, 1 }, false);
                const ui::Rect tabEnd = view->caretRect();
                originX = c0.x;
                originY = c0.y;
                cell = c1.x - c0.x;
                lineH = c0.height;
                if (!(cell > 0) || !(lineH > 0) || tabEnd.y - c0.y != lineH || std::fabs(tabEnd.x - (c0.x + 4 * cell)) > 1e-3f) {
                    YR_LOG("[textarea] metrics cell %.2f line %.2f tab %.2f\n", cell, lineH, tabEnd.x - c0.x);
                    return false;
                }
                // 한글 「한」: 「\tint a = 1; // 」 다음 — 탭 4 + 14 칸 = 18 칸(열 15)
                view->setCaret(ui::TextPosition{ 1, 15 }, false);
                if (std::fabs(view->caretRect().x - (originX + 18 * cell)) > 1e-3f) { YR_LOG("[textarea] wide cell\n"); return false; }
                view->setCaret(ui::TextPosition{ 1, 16 }, false);
                if (std::fabs(view->caretRect().x - (originX + 20 * cell)) > 1e-3f) { YR_LOG("[textarea] wide width\n"); return false; }
                view->setCaret(ui::TextPosition{ 0, 4 }, false);
                view->setCaret(ui::TextPosition{ 1, 5 }, true);

                // 색칠: 한 번 그려 끝 상태를 채운 뒤 줄 2 머리에 「k\n/*」 붙이기(그리기가 고친 줄부터 다시 읽음)
                code->setProperty("text", CODE_TEXT);
                root.update();
                // 여백 표식(ME5): 줄 1 막대, 줄 2 배경 — 붙이기가 줄 2 머리에 들어가 줄 2 글 「x」 가 줄 3 으로 가므로 배경 표식도 줄 3 으로
                {
                    const ui::TextMark marks[2] = { { 1, CODE_BAR, 0, StringView("bar") }, { 2, 0, CODE_LINE, StringView("line") } };
                    code->setMarks(marks, 2);
                }
                root.buildDrawList(&list);
                root.setFocus(code);
                code->setCaret(ui::TextPosition{ 2, 0 }, false);
                code->paste("k\n/*");
                if (code->lineCount() != 7 || code->line(3).size() != 3) { YR_LOG("[textarea] code edit\n"); return false; }
                if (!code->markAt(1) || code->markAt(2) || !code->markAt(3) || code->markAt(3)->message != StringView("line")) {
                    YR_LOG("[textarea] code marks after paste\n");
                    return false;
                }
                code->setCaret(ui::TextPosition{ 0, 0 }, false);
                codeOrigin = code->caretRect();

                root.setFocus(edit);
                edit->setCaret(ui::TextPosition{ 2, 1000 }, false);   // 줄 끝으로 잘림 → 가로 스크롤
                const char32_t han[1] = { U'한' };
                root.compose(han, 1, 1);
                root.update();
                if (!(edit->scrollX() > 0) || edit->caret().column != 67) { YR_LOG("[textarea] edit scroll %.1f col %u\n", edit->scrollX(), edit->caret().column); return false; }
                editCaret = edit->caretRect();
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                root.update();
                root.buildDrawList(&list);
                if (frame == 1) { YR_LOG("[textarea] items %u runs %u cell %.1f line %.1f\n", list.itemCount(), list.runCount(), cell, lineH); }
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.width != 640 || img.height != 360 || img.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[textarea] f%u readback %u\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0;
                auto at = [&](int x, int y) { return px + size_t(y) * img.rowBytes + size_t(x) * 4; };
                auto near = [&](int x, int y, float r, float g, float b) {
                    const uint8_t* p = at(x, y);
                    const float e[3] = { r, g, b };
                    for (int c = 0; c < 3; ++c) {
                        if (std::abs(int(p[c]) - int(std::lround(e[c]))) > TOLERANCE) { return false; }
                    }
                    return true;
                };
                auto expect = [&](int x, int y, float r, float g, float b, const char* what) {
                    if (near(x, y, r, g, b)) { return; }
                    const uint8_t* p = at(x, y);
                    if (fails < 16) { YR_LOG("[textarea] f%u %s (%d,%d) got %u %u %u want %.0f %.0f %.0f\n", frame, what, x, y, p[0], p[1], p[2], r, g, b); }
                    ++fails;
                };
                auto blend = [](float src, float a8, float dst) { const float a = a8 / 255.0f; return src * a + dst * (1.0f - a); };
                // 잉크: 사각형 안에서 바탕(bg)과 성분 차가 40 넘는 픽셀 수와 그 x 범위의 가운데
                auto ink = [&](float x0, float y0, float x1, float y1, const float bg[3], float* centerX) {
                    uint32_t n = 0;
                    int lo = 1 << 30, hi = -1;
                    for (int y = int(std::floor(y0)); y < int(std::ceil(y1)); ++y) {
                        for (int x = int(std::floor(x0)); x < int(std::ceil(x1)); ++x) {
                            const uint8_t* p = at(x, y);
                            int d = 0;
                            for (int c = 0; c < 3; ++c) { d = yr::max(d, std::abs(int(p[c]) - int(std::lround(bg[c])))); }
                            if (d > 40) { ++n; lo = yr::min(lo, x); hi = yr::max(hi, x); }
                        }
                    }
                    if (centerX) { *centerX = n ? float(lo + hi + 1) * 0.5f : 0.0f; }
                    return n;
                };
                const float bg[3] = { float(BG[0]), float(BG[1]), float(BG[2]) };
                const float sel[3] = { blend(0x33, 0x80, BG[0]), blend(0x66, 0x80, BG[1]), blend(0xCC, 0x80, BG[2]) };
                auto cx = [&](float c) { return int(std::floor(originX + (c + 0.5f) * cell)); };
                auto cy = [&](uint32_t line) { return int(std::floor(originY + (float(line) + 0.5f) * lineH)); };

                expect(5, 5, CLEAR[0], CLEAR[1], CLEAR[2], "clear");
                expect(21, 21, BG[0], BG[1], BG[2], "view padding");
                // 선택: 줄 0 은 열 4 부터 줄 끝 + 줄바꿈 칸(12), 줄 1 은 칸 0~7(탭 0~3, 「int 」). 글자 없는 칸만 색으로 봄.
                expect(cx(12), cy(0), sel[0], sel[1], sel[2], "selection newline cell");
                expect(cx(13), cy(0), BG[0], BG[1], BG[2], "after newline cell");
                expect(cx(1), cy(1), sel[0], sel[1], sel[2], "selection tab cell");
                expect(cx(3), cy(1), sel[0], sel[1], sel[2], "selection tab cell 3");
                expect(cx(7), cy(1), sel[0], sel[1], sel[2], "selection space cell");
                expect(cx(9), cy(1), BG[0], BG[1], BG[2], "after selection space");
                expect(cx(3), cy(0), BG[0], BG[1], BG[2], "before selection space");
                // 글자 칸에 잉크, 공백 칸은 비어 있음
                const struct { float c; uint32_t line; bool inked; const char* what; } cells[] = {
                    { 0, 0, true, "ink i" }, { 1, 0, true, "ink n" }, { 3, 0, false, "no ink space" }, { 0, 3, true, "ink }" },
                    { 1, 4, true, "ink 1" }, { 1, 1, false, "no ink tab" }, { 22, 1, false, "no ink space between hangul" },
                };
                for (const auto& k : cells) {
                    const float top = originY + float(k.line) * lineH;
                    const bool selected = (k.line == 0 && k.c >= 4) || (k.line == 1 && k.c < 8);
                    const uint32_t n = ink(originX + k.c * cell, top, originX + (k.c + 1) * cell, top + lineH, selected ? sel : bg, nullptr);
                    if ((n > 0) != k.inked) {
                        if (fails < 16) { YR_LOG("[textarea] f%u %s ink %u\n", frame, k.what, n); }
                        ++fails;
                    }
                }
                // 한글 두 글자: 칸 18~19·20~21 의 가운데(잉크 범위의 가운데가 ±2)
                for (int k = 0; k < 2; ++k) {
                    const float c = 18.0f + 2.0f * float(k);
                    float center = 0;
                    const uint32_t n = ink(originX + c * cell, originY + lineH, originX + (c + 2) * cell, originY + 2 * lineH, bg, &center);
                    const float want = originX + (c + 1) * cell;
                    if (n < 10 || std::fabs(center - want) > 2.0f) {
                        if (fails < 16) { YR_LOG("[textarea] f%u hangul %d ink %u center %.2f want %.2f\n", frame, k, n, center, want); }
                        ++fails;
                    }
                }
                // view: 오른쪽 패딩(막대 6 + 패딩 4 — 상자 오른쪽 끝 4 픽셀)에 긴 줄이 새지 않음, 막대 엄지(세로 위·가로 왼쪽)
                const ui::Rect vr = view->rect();
                for (int y = cy(2) - 6; y <= cy(2) + 6; ++y) {
                    for (int x = int(vr.x + vr.width) - 4; x < int(vr.x + vr.width); ++x) { expect(x, y, BG[0], BG[1], BG[2], "view right padding"); }
                }
                const float thumb[3] = { blend(255, 0x60, BG[0]), blend(255, 0x60, BG[1]), blend(255, 0x60, BG[2]) };
                expect(int(vr.x + vr.width) - 4 - 3, int(vr.y) + 4 + 2, thumb[0], thumb[1], thumb[2], "view vertical thumb");
                expect(int(vr.x + vr.width) - 4 - 3, int(vr.y + vr.height) - 4 - 6 - 2, BG[0], BG[1], BG[2], "view vertical track");
                expect(int(originX) + 2, int(vr.y + vr.height) - 4 - 3, thumb[0], thumb[1], thumb[2], "view horizontal thumb");   // 막대는 여백 오른쪽(글 상자)부터
                // edit: 가로 스크롤됨 → 왼쪽 패딩에 글이 새지 않음, 캐럿(글 색), 조합 「한」 밑줄(조합 칸 폭의 한 줄이 모두 글 색)
                const ui::Rect er = edit->rect();
                for (int y = int(er.y) + 4; y < int(er.y + er.height) - 4 - 6; ++y) {
                    for (int x = int(er.x); x < int(er.x) + 4; ++x) { expect(x, y, BG[0], BG[1], BG[2], "edit left padding"); }
                }
                expect(int(std::floor(editCaret.x)), int(std::floor(editCaret.y + editCaret.height * 0.5f)), FG[0], FG[1], FG[2], "edit caret");
                {
                    const int x0 = int(std::ceil(editCaret.x - 2 * cell)) + 1, x1 = int(std::floor(editCaret.x)) - 1;
                    bool found = false;
                    for (int y = int(editCaret.y); y < int(editCaret.y + editCaret.height) && !found; ++y) {
                        bool all = true;
                        for (int x = x0; x < x1 && all; ++x) { all = near(x, y, FG[0], FG[1], FG[2]); }
                        found = all;
                    }
                    if (!found) {
                        if (fails < 16) { YR_LOG("[textarea] f%u composition underline\n", frame); }
                        ++fails;
                    }
                    float center = 0;
                    const uint32_t n = ink(editCaret.x - 2 * cell, editCaret.y, editCaret.x, editCaret.y + editCaret.height, bg, &center);
                    if (n < 10) {
                        if (fails < 16) { YR_LOG("[textarea] f%u composition glyph ink %u\n", frame, n); }
                        ++fails;
                    }
                }
                // code: 칸의 가장 진한 픽셀(바탕과 성분 차가 가장 큰 것)이 바탕에서 어느 색 쪽으로 섞였는지(최소 제곱 섞임 비 + 남는 차)
                {
                    const struct { uint32_t c, line, color; const char* what; } kinds[] = {
                        { 0, 0, 1, "type vec4" }, { 5, 0, 0, "text a" }, { 7, 0, 0, "operator =" }, { 9, 0, 3, "number 1.0" },
                        { 0, 1, 2, "keyword out" }, { 7, 1, 4, "line comment" },
                        { 0, 2, 0, "pasted k" }, { 0, 3, 4, "pasted /*" }, { 2, 3, 4, "x in comment" }, { 0, 4, 4, "y in comment" },
                        { 0, 5, 4, "*/ closes" }, { 3, 5, 1, "type after */" }, { 0, 6, 2, "keyword after comment" },
                    };
                    for (const auto& k : kinds) {
                        const float x0 = codeOrigin.x + float(k.c) * cell, y0 = codeOrigin.y + float(k.line) * lineH;
                        int best = -1, bx = 0, by = 0;
                        for (int y = int(std::floor(y0)); y < int(std::ceil(y0 + lineH)); ++y) {
                            for (int x = int(std::floor(x0)); x < int(std::ceil(x0 + cell)); ++x) {
                                const uint8_t* p = at(x, y);
                                int d = 0;
                                for (int c = 0; c < 3; ++c) { d = yr::max(d, std::abs(int(p[c]) - int(BG[c]))); }
                                if (d > best) { best = d; bx = x; by = y; }
                            }
                        }
                        int pick = -1;
                        float pickErr = 1e9f;
                        const uint8_t* p = at(bx, by);
                        for (int m = 0; m < 5; ++m) {
                            float dot = 0, len = 0;
                            for (int c = 0; c < 3; ++c) {
                                const float cc = float(CODE_COLORS[m][c]) - float(BG[c]);
                                dot += (float(p[c]) - float(BG[c])) * cc;
                                len += cc * cc;
                            }
                            const float a = dot / len;
                            float err = 0;
                            for (int c = 0; c < 3; ++c) { err = yr::max(err, std::fabs(float(p[c]) - (float(BG[c]) + a * (float(CODE_COLORS[m][c]) - float(BG[c]))))); }
                            if (err < pickErr) { pickErr = err; pick = m; }
                        }
                        if (best < 80 || pick != int(k.color)) {
                            if (fails < 16) { YR_LOG("[textarea] f%u code %s (%d,%d) got %u %u %u -> %d want %u\n", frame, k.what, bx, by, p[0], p[1], p[2], pick, k.color); }
                            ++fails;
                        }
                    }
                }
                // code 여백(ME5, 7 줄 → 자릿수 2, 폭 4 칸 = 막대 칸 + 두 자리 + 띄움): 줄 1 막대(빨강), 줄 0 막대 칸은 빔, 줄 번호 「1」 은
                // 둘째 자리 칸에 잉크(첫째 자리 칸·띄움 칸은 빔), 줄 3 배경(붙이기로 줄 2 에서 옮겨 옴 — 글자 없는 칸 10)
                {
                    const float gx = codeOrigin.x - 4.0f * cell;
                    auto rowY = [&](uint32_t line) { return int(std::floor(codeOrigin.y + (float(line) + 0.5f) * lineH)); };
                    expect(int(gx + 0.5f * cell), rowY(1), 0xFF, 0x00, 0x00, "gutter mark bar");
                    expect(int(gx + 0.5f * cell), rowY(0), BG[0], BG[1], BG[2], "gutter no mark");
                    expect(int(gx + 0.5f * cell), rowY(2), BG[0], BG[1], BG[2], "gutter mark moved off line 2");
                    const float a8 = float(CODE_LINE >> 24);
                    expect(int(codeOrigin.x + 10.5f * cell), rowY(3), blend(float(CODE_LINE & 0xFF), a8, BG[0]), blend(float((CODE_LINE >> 8) & 0xFF), a8, BG[1]),
                           blend(float((CODE_LINE >> 16) & 0xFF), a8, BG[2]), "mark line background");
                    expect(int(codeOrigin.x + 10.5f * cell), rowY(2), BG[0], BG[1], BG[2], "no line background on line 2");
                    const struct { float c; uint32_t line; bool inked; const char* what; } gcells[] = {
                        { 2, 0, true, "number 1" }, { 1, 0, false, "number leading cell" }, { 3, 0, false, "gutter spacing" }, { 2, 6, true, "number 7" },
                    };
                    for (const auto& k : gcells) {
                        const float top = codeOrigin.y + float(k.line) * lineH;
                        const uint32_t n = ink(gx + k.c * cell, top, gx + (k.c + 1) * cell, top + lineH, bg, nullptr);
                        if ((n > 0) != k.inked) {
                            if (fails < 16) { YR_LOG("[textarea] f%u %s ink %u\n", frame, k.what, n); }
                            ++fails;
                        }
                    }
                }
                if (fails) { YR_LOG("[textarea] f%u %u failed\n", frame, fails); }
                return fails == 0;
            }

        private:
            void press(Key k) {
                root.key(k, true);
                root.key(k, false);
            }
            void ctrl(Key k, bool shift = false) {
                root.key(Key::LEFT_CONTROL, true);
                if (shift) { root.key(Key::LEFT_SHIFT, true); }
                press(k);
                if (shift) { root.key(Key::LEFT_SHIFT, false); }
                root.key(Key::LEFT_CONTROL, false);
            }
            void type(const char* ascii) {
                for (const char* p = ascii; *p; ++p) { root.text(char32_t(*p)); }
            }
            void reset(const char* text) {
                edit->setProperty("text", text);
                root.update();
            }
            bool expectText(const char* what, const char* want) {
                if (edit->text() == StringView(want)) { return true; }
                const String got(edit->text().data(), edit->text().size());
                YR_LOG("[textarea] %s: text \"%s\" want \"%s\"\n", what, got.cStr(), want);
                return false;
            }
            bool expectCaret(const char* what, uint32_t line, uint32_t column) {
                if (edit->caret().line == line && edit->caret().column == column) { return true; }
                YR_LOG("[textarea] %s: caret (%u,%u) want (%u,%u)\n", what, edit->caret().line, edit->caret().column, line, column);
                return false;
            }

            bool checkEditing() {
                uint32_t bad = 0;
                auto ok = [&](bool v) { if (!v) { ++bad; } };
                root.setFocus(edit);
                // 처음 글: \r\n·\r 는 줄바꿈, 그 밖의 제어 문자는 버림, 탭은 남김
                reset("a\r\nb\rc\x01" "d\te");
                ok(edit->lineCount() == 3 && expectText("initial", "a\nb\ncd\te") && !edit->canUndo());
                // 타자 묶음: 「foo」 와 뒤 공백이 하나, 「bar」 가 하나 → 되돌리기 둘, 다시 하기
                reset("");
                type("foo bar");
                ok(expectText("typed", "foo bar"));
                ok(edit->undo() && expectText("undo 1", "foo "));
                ok(edit->undo() && expectText("undo 2", "") && !edit->canUndo());
                ok(edit->redo() && edit->redo() && expectText("redo", "foo bar") && !edit->canRedo());
                ctrl(Key::Z);
                ok(expectText("ctrl z", "foo "));
                ctrl(Key::Z, true);
                ok(expectText("ctrl shift z", "foo bar"));
                // 캐럿을 옮기면 묶음이 끊김
                press(Key::LEFT);
                press(Key::RIGHT);
                type("s");
                ok(edit->undo() && expectText("move breaks group", "foo bar"));
                // Enter: 들여쓰기 이어감. 들여쓰기 공백 안 Backspace 는 탭 멈춤까지.
                reset("    x");
                edit->setCaret(ui::TextPosition{ 0, 5 }, false);
                press(Key::ENTER);
                ok(expectText("enter indent", "    x\n    ") && expectCaret("enter caret", 1, 4));
                type("  ");
                press(Key::BACKSPACE);
                ok(expectText("backspace tab stop", "    x\n    ") && expectCaret("backspace caret", 1, 4));
                press(Key::BACKSPACE);
                ok(expectText("backspace tab stop 2", "    x\n"));
                press(Key::BACKSPACE);
                ok(expectText("backspace joins", "    x"));
                // Tab: 멈춤까지 공백. 여러 줄 선택이면 줄 묶음 들여쓰기·내어쓰기(되돌리기 하나).
                reset("ab");
                edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                press(Key::TAB);
                ok(expectText("tab", "a   b") && expectCaret("tab caret", 0, 4));
                reset("a\nb\nc");
                edit->setCaret(ui::TextPosition{ 0, 0 }, false);
                edit->setCaret(ui::TextPosition{ 2, 1 }, true);
                press(Key::TAB);
                ok(expectText("indent lines", "    a\n    b\n    c") && expectCaret("indent caret", 2, 5) && edit->anchor().column == 4);
                root.key(Key::LEFT_SHIFT, true);
                press(Key::TAB);
                root.key(Key::LEFT_SHIFT, false);
                ok(expectText("outdent lines", "a\nb\nc"));
                ok(edit->undo() && expectText("undo outdent", "    a\n    b\n    c"));
                ok(edit->undo() && expectText("undo indent", "a\nb\nc") && !edit->canUndo());
                // 선택이 다음 줄 머리에서 끝나면 그 줄은 빼고 들여씀
                edit->setCaret(ui::TextPosition{ 0, 0 }, false);
                edit->setCaret(ui::TextPosition{ 1, 0 }, true);
                press(Key::TAB);
                ok(expectText("indent stops before line head", "    a\nb\nc"));
                // 낱말: Ctrl+→ 는 낱말·문장 부호 묶음 끝, 줄 끝에서 다음 줄로. Ctrl+Backspace 는 앞 낱말.
                reset("foo.bar baz\nq");
                edit->setCaret(ui::TextPosition{ 0, 0 }, false);
                const uint32_t stops[5] = { 3, 4, 7, 11, 0 };
                for (uint32_t i = 0; i < 5; ++i) {
                    ctrl(Key::RIGHT);
                    ok(expectCaret("ctrl right", i == 4 ? 1 : 0, stops[i]));
                }
                ctrl(Key::LEFT);
                ok(expectCaret("ctrl left across line", 0, 11));
                ctrl(Key::LEFT);
                ok(expectCaret("ctrl left", 0, 8));
                edit->setCaret(ui::TextPosition{ 0, 11 }, false);
                ctrl(Key::BACKSPACE);
                ok(expectText("ctrl backspace", "foo.bar \nq"));
                edit->setCaret(ui::TextPosition{ 0, 0 }, false);
                ctrl(Key::DEL);
                ok(expectText("ctrl delete", ".bar \nq"));
                // Home: 들여쓰기 끝 ↔ 줄 머리, Ctrl+End·Home
                reset("  ab\ncd");
                edit->setCaret(ui::TextPosition{ 0, 4 }, false);
                press(Key::HOME);
                ok(expectCaret("home indent", 0, 2));
                press(Key::HOME);
                ok(expectCaret("home head", 0, 0));
                ctrl(Key::END);
                ok(expectCaret("ctrl end", 1, 2));
                ctrl(Key::HOME);
                ok(expectCaret("ctrl home", 0, 0));
                // 위·아래: 칸 자리 유지(넓은 글자 줄을 지나도)
                reset("\xED\x95\x9C\xEA\xB8\x80" "abc\nabcdef\nab");
                edit->setCaret(ui::TextPosition{ 1, 5 }, false);
                press(Key::UP);
                ok(expectCaret("up over wide", 0, 3));
                press(Key::DOWN);
                ok(expectCaret("down keeps cell", 1, 5));
                press(Key::DOWN);
                ok(expectCaret("down short line", 2, 2));
                press(Key::UP);
                ok(expectCaret("up keeps cell", 1, 5));
                root.key(Key::LEFT_SHIFT, true);
                press(Key::DOWN);
                root.key(Key::LEFT_SHIFT, false);
                ok(expectCaret("shift down", 2, 2) && edit->anchor().line == 1 && edit->anchor().column == 5);
                // Ctrl+D 줄 복제, Ctrl+Shift+K 줄 지우기
                reset("x\ny");
                edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                ctrl(Key::D);
                ok(expectText("duplicate", "x\nx\ny") && expectCaret("duplicate caret", 1, 1));
                ctrl(Key::K, true);
                ok(expectText("delete line", "x\ny") && expectCaret("delete line caret", 1, 1));
                edit->setCaret(ui::TextPosition{ 1, 0 }, false);
                ctrl(Key::K, true);
                ok(expectText("delete last line", "x"));
                // Ctrl+C·X 의 글(줄을 넘는 선택은 \n), Ctrl+V 는 요청만, 붙이기(\r\n → 줄)
                reset("one\ntwo");
                edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                edit->setCaret(ui::TextPosition{ 1, 2 }, true);
                String copied;
                ctrl(Key::C);
                ok(edit->takeCopy(&copied) && StringView(copied.data(), copied.size()) == StringView("ne\ntw") && expectText("copy keeps", "one\ntwo"));
                ctrl(Key::X);
                ok(edit->takeCopy(&copied) && StringView(copied.data(), copied.size()) == StringView("ne\ntw") && expectText("cut", "oo"));
                ctrl(Key::V);
                ok(edit->takePasteWanted());
                edit->paste("1\r\n2\r3");
                ok(expectText("paste", "o1\n2\n3o") && expectCaret("paste caret", 2, 1));
                ok(edit->undo() && expectText("undo paste", "oo"));
                // undo-limit: 2 면 되돌리기 둘까지, 0 이면 기록 없음
                edit->setProperty("undo-limit", "2");
                reset("");
                press(Key::ENTER);
                press(Key::ENTER);
                press(Key::ENTER);
                ok(edit->undo() && edit->undo() && !edit->canUndo() && expectText("undo limit", "\n"));
                edit->setProperty("undo-limit", "0");
                root.update();
                press(Key::ENTER);
                ok(!edit->canUndo());
                edit->setProperty("undo-limit", "1000");
                // 탭 문자(insert-spaces=false): 칸은 멈춤까지
                edit->setProperty("insert-spaces", "false");
                edit->setProperty("tab-size", "8");
                reset("ab");
                edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                press(Key::TAB);
                ok(expectText("tab char", "a\tb"));
                {
                    const float x0 = edit->caretRect().x;   // 열 2(탭 뒤) = 칸 8
                    edit->setCaret(ui::TextPosition{ 0, 0 }, false);
                    const float base = edit->caretRect().x;
                    edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                    const float one = edit->caretRect().x - base;
                    if (std::fabs(x0 - (base + 8 * one)) > 1e-3f) { YR_LOG("[textarea] tab char cells %.2f\n", (x0 - base) / one); ++bad; }
                }
                edit->setProperty("insert-spaces", "true");
                edit->setProperty("tab-size", "4");
                root.update();
                // 조합 중 Enter·글자 → 조합은 BLUR 에서 확정
                reset("");
                const char32_t ga[1] = { U'가' };
                root.compose(ga, 1, 1);
                ok(expectText("composition is not text", ""));
                root.setFocus(nullptr);
                ok(expectText("blur commits", "\xEA\xB0\x80"));
                root.setFocus(edit);
                // 여백 표식(ME5): 글을 고치면 줄을 따라가고, 줄 글이 통째로 지워지면 표식도 지움. message 는 복사본.
                {
                    reset("a\nb\nc\nd\ne");
                    char msg[3][8] = { "one", "three", "four" };
                    const ui::TextMark in[3] = { { 1, 0xFF0000FFu, 0x40000080u, StringView(msg[0]) }, { 3, 0xFF00FF00u, 0, StringView(msg[1]) },
                                                 { 4, 0, 0x40008000u, StringView(msg[2]) } };
                    edit->setMarks(in, 3);
                    std::memset(msg, 'x', sizeof(msg));   // 넘긴 글을 지워도 표식 글은 남아야 함
                    auto markIs = [&](uint32_t line, const char* want) {
                        const ui::TextMark* mk = edit->markAt(line);
                        if (want ? (mk && mk->message == StringView(want)) : !mk) { return true; }
                        YR_LOG("[textarea] mark line %u: %s want %s\n", line, mk ? "found" : "none", want ? want : "none");
                        return false;
                    };
                    ok(edit->markCount() == 3 && markIs(1, "one") && markIs(3, "three") && markIs(4, "four") && markIs(0, nullptr));
                    ok(edit->markAt(1) && edit->markAt(1)->gutterColor == 0xFF0000FFu && edit->markAt(1)->lineColor == 0x40000080u);
                    edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                    press(Key::ENTER);   // 위에 줄 하나 → 모두 한 줄 아래
                    ok(expectText("mark enter above", "a\n\nb\nc\nd\ne"));
                    ok(markIs(1, nullptr) && markIs(2, "one") && markIs(4, "three") && markIs(5, "four"));
                    edit->setCaret(ui::TextPosition{ 2, 0 }, false);
                    press(Key::ENTER);   // 표식 줄 머리에서 Enter → 글과 함께 내려감
                    ok(markIs(2, nullptr) && markIs(3, "one") && markIs(5, "three") && markIs(6, "four"));
                    edit->setCaret(ui::TextPosition{ 5, 0 }, false);
                    edit->setCaret(ui::TextPosition{ 6, 0 }, true);
                    press(Key::BACKSPACE);   // 「d\n」 지움 → three 지움, four 는 줄 5 로
                    ok(expectText("mark delete line", "a\n\n\nb\nc\ne"));
                    ok(edit->markCount() == 2 && markIs(5, "four") && markIs(3, "one"));
                    edit->setCaret(ui::TextPosition{ 0, 1 }, false);
                    edit->setCaret(ui::TextPosition{ 4, 0 }, true);
                    press(Key::BACKSPACE);   // 줄 0 끝 ~ 줄 4 머리 → one(줄 3) 지움, four 는 5 − 4 = 줄 1
                    ok(expectText("mark delete lines", "ac\ne"));
                    ok(edit->markCount() == 1 && markIs(1, "four"));
                    edit->setMarks(nullptr, 0);
                    ok(edit->markCount() == 0);
                }
                reset("");
                if (bad == 0) { YR_LOG("[textarea] editing ok\n"); }
                return bad == 0;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_textarea_yrpack, yr_gputest_textarea_yrpack_size)) {
                        YR_LOG("[textarea] attachAssetPack embed (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    static Array<uint8_t> pack;
                    const char* path = "tad/doc";
                    const size_t size = std::strlen(DOC_TEXT);
                    String chars("tad", 4);   // 묶음 이름 "tad" + NUL
                    const uint32_t pathAt = uint32_t(chars.size());
                    chars.append(path);
                    chars.pushBack('\0');
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    pack.assign(dataAt + size, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 1, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 3, 0, 1 };   // 이름 길이 3
                    PackRegion rg{ PackCodec::NONE, 0, dataAt, size, size };
                    const PackEntry e{ AssetType::UI_DOCUMENT, pathAt, uint32_t(std::strlen(path)), 0, 0, size };
                    size_t at = 0;
                    std::memcpy(pack.data() + at, &h, sizeof(h)); at += sizeof(h);
                    std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                    std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                    std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack.data() + at, chars.data(), chars.size());
                    std::memcpy(pack.data() + dataAt, DOC_TEXT, size);
                    if (!attachAssetPack(pack.data(), pack.size())) {
                        YR_LOG("[textarea] attachAssetPack doc (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(1);
#endif
                assets.addLoader<Font>();
                assets.addLoader<ui::StyleSheet>();
                assets.addLoader<ui::Document>();
                AssetReceipt<ui::Document> slot;
                assets.order<ui::Document>("tad/doc", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[textarea] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            PassGraph* node = nullptr;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Registry registry;
            ui::Root root;
            AssetRef<ui::Document> document;
            ProbeArea* view = nullptr;
            ProbeArea* edit = nullptr;
            ProbeArea* code = nullptr;
            float originX = 0, originY = 0, cell = 0, lineH = 0;
            ui::Rect editCaret{};
            ui::Rect codeOrigin{};   // code 의 (0,0) 캐럿 — 칸 자리 원점
        };
    }

    GpuTestBlock* createTextAreaBlock() { return new TextAreaBlock(); }
}
