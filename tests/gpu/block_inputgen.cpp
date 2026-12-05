// inputgen 블록(spec-42 IG-0): 합성 입력이 실제 pollEvents → ui::Input → 입력칸(ui::TextField)까지 실제 입력처럼 가는지.
// 실제 입력은 처음부터 막고(blockRealInput — 숨김 창이어도 사람 손이 섞이지 않게), 프레임마다 다음 pollEvents 몫을 넣고 그 뒤 프레임에 봅니다.
// 각본(프레임 = 블록 update 차례 — 앞 프레임에 넣은 것이 이번 pollEvents 에 들어와 feed 로 감):
//   1 입력칸 가운데 커서·누름·뗌 → 2 포커스가 입력칸, 'a' 'b' → 3 "ab", 조합 "가"(커서 1) → 4 창·입력칸 조합 "가", 확정(조합 비움 + '가') →
//   5 "ab가", Backspace 누름·뗌 → 6 "ab", Ctrl+V(+ 클립보드 주입 "xy") → 7 요청이 나감, (다음 pollEvents 가 주입한 글로 답함) → 8 "abxy",
//   조합 "나" → 9 조합 "나", 입력칸 밖 누름 → 10 BLUR 가 조합을 확정("abxy나")하고 ui::Input 이 cancelComposition(창 조합 빔).
// 검사는 CPU(입력칸 글·포커스·창 조합)이고 그림은 지움 색뿐(글꼴 없음 — 그리지 않음). 실패는 passed() 로(종료 코드 2).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/platform/yr_file.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_root.h"

#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        const char* const DOC_TEXT =
            "<ui reference=\"640 360\">\n"
            "  <panel id=\"box\" width=\"640\" height=\"360\">\n"
            "    <input id=\"field\" width=\"200\" height=\"24\" margin=\"20\" focusable=\"true\" background=\"#383838\"/>\n"
            "  </panel>\n"
            "</ui>\n";

        class InputGenBlock final : public GpuTestBlock {
        public:
            ~InputGenBlock() override {
                Window& w = Window::getMainWindow();
                if (w.isValid()) { w.blockRealInput(false); }
            }

            bool setup(PassGraph& target) override {
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[inputgen] size must be 640x360\n"); return false; }
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[inputgen] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                field = static_cast<ui::TextField*>(root.find("field"));
                if (!field) { YR_LOG("[inputgen] no field\n"); return false; }
                input.add(&root);
                Window::getMainWindow().blockRealInput(true);
                return true;
            }

            void update(uint32_t frame) override {
                Window& w = Window::getMainWindow();
                root.update();
                input.feed(w);
                if (done || failed) { return; }
                const ui::Rect r = field->rect();
                const vec2 inside(r.x + r.width * 0.5f, r.y + r.height * 0.5f);
                if (frame == 1) {
                    if (r.width <= 0 || r.height <= 0) { fail(frame, "field not placed"); return; }
                    if (root.focus() == field) { fail(frame, "focused before click"); return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, inside));
                    w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                    w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                }
                else if (frame == 2) {
                    if (root.focus() != field) { fail(frame, "click did not focus the field"); return; }
                    if (!w.isKeyUpNow(MouseButton::LEFT) || !w.isKeyDownNow(MouseButton::LEFT)) { fail(frame, "click not seen by queries"); return; }
                    w.injectInput(text(U'a'));
                    w.injectInput(text(U'b'));
                }
                else if (frame == 3) {
                    if (!expectText(frame, "ab")) { return; }
                    const char32_t ga[] = { U'가' };
                    w.injectComposition(ga, 1, 1);
                }
                else if (frame == 4) {
                    const ConstRange<char32_t> c = w.composingText();
                    if (c.size() != 1 || c.first[0] != U'가' || w.composingCursor() != 1) { fail(frame, "window composition"); return; }
                    if (!expectText(frame, "ab")) { return; }   // 조합은 확정 글이 아님
                    w.injectComposition(nullptr, 0, 0);
                    w.injectInput(text(U'가'));
                }
                else if (frame == 5) {
                    if (!w.composingText().empty()) { fail(frame, "composition not cleared"); return; }
                    if (!expectText(frame, "ab\xEA\xB0\x80")) { return; }
                    w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::BACKSPACE));
                    w.injectInput(key(InputEvent::Kind::KEY_UP, Key::BACKSPACE));
                }
                else if (frame == 6) {
                    if (!expectText(frame, "ab")) { return; }
                    w.injectClipboard("xy", 2);
                    w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::LEFT_CONTROL));
                    w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::V));
                    w.injectInput(key(InputEvent::Kind::KEY_UP, Key::V));
                    w.injectInput(key(InputEvent::Kind::KEY_UP, Key::LEFT_CONTROL));
                }
                else if (frame == 7) {
                    if (!expectText(frame, "ab")) { return; }   // 붙이기 요청만 나감(글은 다음 pollEvents 에)
                }
                else if (frame == 8) {
                    if (!expectText(frame, "abxy")) { return; }
                    const char32_t na[] = { U'나' };
                    w.injectComposition(na, 1, 1);
                }
                else if (frame == 9) {
                    if (w.composingText().size() != 1) { fail(frame, "second composition"); return; }
                    w.injectInput(at(InputEvent::Kind::CURSOR, vec2(600, 340)));
                    w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                    w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                }
                else if (frame == 10) {
                    if (root.focus() == field) { fail(frame, "field kept focus"); return; }
                    if (!expectText(frame, "abxy\xEB\x82\x98")) { return; }
                    if (!w.composingText().empty()) { fail(frame, "cancelComposition not called"); return; }
                    if (!w.isRealInputBlocked()) { fail(frame, "block lost"); return; }
                    done = true;
                    YR_LOG("[inputgen] script done\n");
                }
            }

            bool busy() const override { return !done && !failed; }
            bool passed() const override { return done && !failed; }

        private:
            static InputEvent at(InputEvent::Kind k, vec2 p) { InputEvent e; e.kind = k; e.pos = p; return e; }
            static InputEvent button(InputEvent::Kind k) { InputEvent e; e.kind = k; e.button = MouseButton::LEFT; return e; }
            static InputEvent text(char32_t c) { InputEvent e; e.kind = InputEvent::Kind::TEXT; e.codepoint = c; return e; }
            static InputEvent key(InputEvent::Kind k, Key which) { InputEvent e; e.kind = k; e.key = which; return e; }

            void fail(uint32_t frame, const char* what) {
                YR_LOG("[inputgen] f%u %s\n", frame, what);
                failed = true;
            }

            bool expectText(uint32_t frame, const char* want) {
                if (field->text() == StringView(want)) { return true; }
                const String got(field->text().data(), field->text().size());
                YR_LOG("[inputgen] f%u text \"%s\" want \"%s\"\n", frame, got.cStr(), want);
                failed = true;
                return false;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    static Array<uint8_t> pack;
                    const char* path = "ig/menu";
                    const size_t size = std::strlen(DOC_TEXT);
                    String chars("ig", 3);   // 묶음 이름 "ig" + NUL
                    const uint32_t pathAt = uint32_t(chars.size());
                    chars.append(path);
                    chars.pushBack('\0');
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    pack.assign(dataAt + size, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 1, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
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
                        YR_LOG("[inputgen] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(1);
#endif
                assets.addLoader<ui::StyleSheet>();
                assets.addLoader<ui::Document>();
                AssetReceipt<ui::Document> slot;
                assets.order<ui::Document>("ig/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[inputgen] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            ui::Root root;
            ui::Input input;
            AssetRef<ui::Document> document;
            ui::TextField* field = nullptr;
            bool done = false, failed = false;
        };
    }

    GpuTestBlock* createInputGenBlock() { return new InputGenBlock(); }
}
