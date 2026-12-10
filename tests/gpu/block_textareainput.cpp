// textareainput 블록(spec-48 ME3, spec-42 IG): 합성 입력이 실제 pollEvents → ui::Input → 여러 줄 편집기(ui::TextArea)까지 실제 입력처럼 가는지.
// 실제 입력은 처음부터 막습니다(blockRealInput). 글꼴은 textarea 블록과 같은 EMBED 팩(gputest_textarea.yrpack — fonts/ta_mono.fontbake·
// fonts/ta_kr.fontbake)이고, 누를 자리는 setup 에서
// caretRect 로 잽니다. OS 클립보드에는 쓰지 않습니다(복사·잘라내기는 textarea 블록이 CPU 로 봄 — 여기서는 주입한 클립보드로 붙이기만).
// 각본(프레임 = 블록 update 차례 — 앞 프레임에 넣은 것이 이번 pollEvents 에 들어와 feed 로 감), 처음 글 "foo bar\nbaz":
//   1 (0,2) 자리 누름·뗌 → 2 포커스·캐럿 (0,2), 'X' 'Y' Enter '1' → 3 "foXY\n1o bar\nbaz", 조합 「한」 → 4 창·편집기 조합, 확정(조합 비움 + 「한」) →
//   5 "foXY\n1한o bar\nbaz", Ctrl+Z(「1한」 한 묶음) → 6 "foXY\no bar\nbaz", (1,3) 누름 → 7 캐럿 (1,3), 다시 누름(다음 프레임 —
//   한 프레임의 누름·뗌 둘은 하나로 보임) (+ Shift 누름) → 8 낱말 「bar」 선택, (2,1) 누름·Shift 뗌 → 9 선택 (1,2)~(2,1), (0,0) 누름 →
//   10 캐럿 (0,0), (2,2) 로 끌기(프레임마다 — 한 프레임의 커서 이동은 마지막 하나로 보임) → 11 선택 (0,0)~(2,2), 뗌 → 12 선택 그대로,
//   Ctrl+V(+ 주입 "p\r\nq") → 13 요청만 → 14 "p\nqz", Tab → 15 "p\nq   z", 여백(줄 번호 칸, ME5) 줄 0 누름·뗌 → 16 줄 0 선택 (0,0)~(1,0),
//   여백 줄 1 누름 → 17 (1,0)~(1,5)(끝 줄은 줄 끝까지), 여백 줄 0 으로 끌기 → 18 줄 단위로 넓힘 (1,5)~(0,0), 뗌 → 19 그대로,
//   편집기 밖 누름 → 20 포커스 잃음·글 그대로·실제 입력 막음 유지.
// 검사는 CPU(편집기 글·캐럿·선택·포커스·창 조합)이고 그림은 지움 색과 편집기(대조는 testrec). 실패는 passed() 로(종료 코드 2).
#include "yr_gputest.h"
#include "yr_gputest_textarea_yrpack.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/platform/yr_file.h"
#include "../../src/font/yr_font.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        const uint8_t CLEAR[3] = { 16, 24, 40 };

        const char* const DOC_TEXT =
            "<ui reference=\"640 360\">\n"
            "  <panel id=\"box\" width=\"640\" height=\"360\">\n"   // 편집기 밖 누름이 받을 곳(inputgen 과 같은 꼴)
            "  <textarea id=\"area\" font=\"ta/mono ta/kr\" font-mode=\"bitmap\" font-size=\"16\" text-color=\"#e0e0e0\" background=\"#202830\"\n"
            "            width=\"300\" height=\"120\" padding=\"4\" margin=\"20 0 0 20\" focusable=\"true\" text=\"foo bar&#10;baz\"/>\n"
            "  </panel>\n"
            "</ui>\n";

        class TextAreaInputBlock final : public GpuTestBlock, public PassRecorder {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~TextAreaInputBlock() override {
                if (node) { node->setRecorder(nullptr); }
                Window& w = Window::getMainWindow();
                if (w.isValid()) { w.blockRealInput(false); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[textareainput] size must be 640x360\n"); return false; }
                if (!renderer.create()) { YR_LOG("[textareainput] renderer\n"); return false; }
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[textareainput] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                area = static_cast<ui::TextArea*>(root.find("area"));
                if (!area) { YR_LOG("[textareainput] no area\n"); return false; }
                root.update();
                if (area->text() != StringView("foo bar\nbaz")) { YR_LOG("[textareainput] initial text\n"); return false; }
                // 누를 자리: 글 자리 (줄, 열) 의 캐럿 왼쪽 + 0.2 칸, 줄 가운데
                area->setCaret(ui::TextPosition{ 0, 0 }, false);
                const ui::Rect a = area->caretRect();
                area->setCaret(ui::TextPosition{ 0, 1 }, false);
                cell = area->caretRect().x - a.x;
                originX = a.x;
                originY = a.y;
                lineH = a.height;
                area->setCaret(ui::TextPosition{ 0, 0 }, false);
                if (!(cell > 0) || !(lineH > 0)) { YR_LOG("[textareainput] metrics\n"); return false; }
                input.add(&root);
                Window::getMainWindow().blockRealInput(true);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                Window& w = Window::getMainWindow();
                root.update();
                input.feed(w);
                root.update();
                root.buildDrawList(&list);
                if (done || failed) { return; }
                if (frame == 1) {
                    if (root.focus() == area) { fail(frame, "focused before click"); return; }
                    click(w, 0, 2);
                }
                else if (frame == 2) {
                    if (root.focus() != area) { fail(frame, "click did not focus"); return; }
                    if (!expectSelection(frame, 0, 2, 0, 2)) { return; }
                    w.injectInput(text(U'X'));
                    w.injectInput(text(U'Y'));
                    tap(w, Key::ENTER);
                    w.injectInput(text(U'1'));
                }
                else if (frame == 3) {
                    if (!expectText(frame, "foXY\n1o bar\nbaz") || !expectSelection(frame, 1, 1, 1, 1)) { return; }
                    const char32_t han[] = { U'한' };
                    w.injectComposition(han, 1, 1);
                }
                else if (frame == 4) {
                    const ConstRange<char32_t> c = w.composingText();
                    if (c.size() != 1 || c.first[0] != U'한') { fail(frame, "window composition"); return; }
                    if (!expectText(frame, "foXY\n1o bar\nbaz")) { return; }   // 조합은 확정 글이 아님
                    w.injectComposition(nullptr, 0, 0);
                    w.injectInput(text(U'한'));
                }
                else if (frame == 5) {
                    if (!w.composingText().empty()) { fail(frame, "composition not cleared"); return; }
                    if (!expectText(frame, "foXY\n1\xED\x95\x9Co bar\nbaz")) { return; }
                    w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::LEFT_CONTROL));
                    tap(w, Key::Z);
                    w.injectInput(key(InputEvent::Kind::KEY_UP, Key::LEFT_CONTROL));
                }
                else if (frame == 6) {
                    if (!expectText(frame, "foXY\no bar\nbaz") || !expectSelection(frame, 1, 0, 1, 0)) { return; }
                    click(w, 1, 3);
                }
                else if (frame == 7) {
                    if (!expectSelection(frame, 1, 3, 1, 3)) { return; }
                    click(w, 1, 3);   // 두 번째 누름은 다음 프레임에(한 프레임의 누름·뗌은 하나로 보임)
                    // Shift 는 다음 누름보다 한 프레임 먼저(ui::Input 은 한 프레임 안에서 누름을 키보다 먼저 줌 — 실제 손도 Shift 를 먼저 누름)
                    w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::LEFT_SHIFT));
                }
                else if (frame == 8) {
                    if (!expectSelection(frame, 1, 2, 1, 5)) { return; }
                    click(w, 2, 1);
                    w.injectInput(key(InputEvent::Kind::KEY_UP, Key::LEFT_SHIFT));
                }
                else if (frame == 9) {
                    if (!expectSelection(frame, 1, 2, 2, 1)) { return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, spot(0, 0)));
                    w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                }
                else if (frame == 10) {   // 끌기는 프레임마다(한 프레임의 커서 이동은 마지막 자리 하나로 보임)
                    if (!expectSelection(frame, 0, 0, 0, 0)) { return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, spot(2, 2)));
                }
                else if (frame == 11) {
                    if (!expectSelection(frame, 0, 0, 2, 2)) { return; }
                    w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                }
                else if (frame == 12) {
                    if (!expectSelection(frame, 0, 0, 2, 2)) { return; }
                    w.injectClipboard("p\r\nq", 4);
                    w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::LEFT_CONTROL));
                    tap(w, Key::V);
                    w.injectInput(key(InputEvent::Kind::KEY_UP, Key::LEFT_CONTROL));
                }
                else if (frame == 13) {
                    if (!expectText(frame, "foXY\no bar\nbaz")) { return; }   // 붙이기 요청만 나감(글은 다음 pollEvents 에)
                }
                else if (frame == 14) {
                    if (!expectText(frame, "p\nqz") || !expectSelection(frame, 1, 1, 1, 1)) { return; }
                    tap(w, Key::TAB);
                }
                else if (frame == 15) {
                    if (!expectText(frame, "p\nq   z") || !expectSelection(frame, 1, 4, 1, 4)) { return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, gutter(0)));
                    w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                    w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                }
                else if (frame == 16) {
                    if (!expectSelection(frame, 0, 0, 1, 0)) { return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, gutter(1)));
                    w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                }
                else if (frame == 17) {
                    if (!expectSelection(frame, 1, 0, 1, 5)) { return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, gutter(0)));
                }
                else if (frame == 18) {
                    if (!expectSelection(frame, 1, 5, 0, 0)) { return; }
                    w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                }
                else if (frame == 19) {
                    if (!expectSelection(frame, 1, 5, 0, 0) || !expectText(frame, "p\nq   z")) { return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, vec2(600, 340)));
                    w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                    w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                }
                else if (frame == 20) {
                    if (root.focus() == area) { fail(frame, "area kept focus"); return; }
                    if (!expectText(frame, "p\nq   z")) { return; }
                    if (!w.isRealInputBlocked()) { fail(frame, "block lost"); return; }
                    done = true;
                    YR_LOG("[textareainput] script done\n");
                }
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            bool busy() const override { return !done && !failed; }
            bool passed() const override { return done && !failed; }

        private:
            static InputEvent at(InputEvent::Kind k, vec2 p) { InputEvent e; e.kind = k; e.pos = p; return e; }
            static InputEvent button(InputEvent::Kind k) { InputEvent e; e.kind = k; e.button = MouseButton::LEFT; return e; }
            static InputEvent text(char32_t c) { InputEvent e; e.kind = InputEvent::Kind::TEXT; e.codepoint = c; return e; }
            static InputEvent key(InputEvent::Kind k, Key which) { InputEvent e; e.kind = k; e.key = which; return e; }

            /// 글 자리 (줄, 열) 의 왼쪽 경계 + 0.2 칸, 줄 가운데(처음 글의 왼쪽 맞춤 — 가로 스크롤 없음, ASCII 만).
            vec2 spot(uint32_t line, uint32_t column) const {
                return vec2(originX + (float(column) + 0.2f) * cell, originY + (float(line) + 0.5f) * lineH);
            }
            /// 여백(줄 번호 칸) 안 줄 line 의 가운데 — 글 상자 왼쪽에서 1.5 칸 왼쪽.
            vec2 gutter(uint32_t line) const { return vec2(originX - 1.5f * cell, originY + (float(line) + 0.5f) * lineH); }
            void click(Window& w, uint32_t line, uint32_t column) {
                w.injectInput(at(InputEvent::Kind::CURSOR, spot(line, column)));
                w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                w.injectInput(button(InputEvent::Kind::MOUSE_UP));
            }
            void tap(Window& w, Key k) {
                w.injectInput(key(InputEvent::Kind::KEY_DOWN, k));
                w.injectInput(key(InputEvent::Kind::KEY_UP, k));
            }

            void fail(uint32_t frame, const char* what) {
                YR_LOG("[textareainput] f%u %s\n", frame, what);
                failed = true;
            }

            bool expectText(uint32_t frame, const char* want) {
                if (area->text() == StringView(want)) { return true; }
                const String got(area->text().data(), area->text().size());
                YR_LOG("[textareainput] f%u text \"%s\" want \"%s\"\n", frame, got.cStr(), want);
                failed = true;
                return false;
            }

            bool expectSelection(uint32_t frame, uint32_t anchorLine, uint32_t anchorColumn, uint32_t caretLine, uint32_t caretColumn) {
                const ui::TextPosition a = area->anchor(), c = area->caret();
                if (a.line == anchorLine && a.column == anchorColumn && c.line == caretLine && c.column == caretColumn) { return true; }
                YR_LOG("[textareainput] f%u anchor (%u,%u) caret (%u,%u) want (%u,%u) (%u,%u)\n", frame, a.line, a.column, c.line, c.column,
                       anchorLine, anchorColumn, caretLine, caretColumn);
                failed = true;
                return false;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_textarea_yrpack, yr_gputest_textarea_yrpack_size)) {
                        YR_LOG("[textareainput] attachAssetPack embed (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    static Array<uint8_t> pack;
                    const char* path = "tai/doc";
                    const size_t size = std::strlen(DOC_TEXT);
                    String chars("tai", 4);   // 묶음 이름 "tai" + NUL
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
                        YR_LOG("[textareainput] attachAssetPack doc (reason %u)\n", unsigned(lastAssetReason()));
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
                assets.order<ui::Document>("tai/doc", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[textareainput] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            PassGraph* node = nullptr;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Root root;
            ui::Input input;
            AssetRef<ui::Document> document;
            ui::TextArea* area = nullptr;
            float originX = 0, originY = 0, cell = 0, lineH = 0;
            bool done = false, failed = false;
        };
    }

    GpuTestBlock* createTextAreaInputBlock() { return new TextAreaInputBlock(); }
}
