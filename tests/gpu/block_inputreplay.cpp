// inputreplay 블록(spec-42 IG-1): 실제 pollEvents 를 지나는 입력을 녹화하고, 새 UI 에 재생해 프레임마다 같은 결과가 나오는지.
// 실제 입력은 처음부터 막습니다(blockRealInput — 숨김 창이어도 사람 손이 섞이지 않게).
// 1 단계(녹화, 프레임 1~10): setup 에서 녹화를 시작하고, inputgen 과 같은 각본(클릭 포커스·문자·조합·확정·백스페이스·Ctrl+V 와 주입 클립보드·
//   조합·밖 클릭)을 합성 입력으로 첫 UI(rootA)에 넣으며, 프레임마다 dt 16 ms 로 endInputFrame. 프레임마다 입력칸 글·포커스·창 조합을 적음.
// 2 단계(재생, 프레임 11~20): 10 의 끝에 녹화를 멈추고 같은 문서로 지은 둘째 UI(rootB)에 InputReplay 로 재생(play 는 녹화를 시작한 자리와 같은
//   pollEvents 앞). 프레임 10+k 의 결과가 녹화 프레임 k 와 같아야 하고, 끝 글은 "abxy나". 클립보드 답은 OS 가 아니라 녹화한 "xy".
// 검사는 CPU 이고 그림은 지움 색뿐. 실패는 passed() 로(종료 코드 2).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_input_record.h"
#include "../../src/scene/yr_input_replay.h"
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

        constexpr uint32_t SCRIPT_FRAMES = 10;
        constexpr uint64_t DT_NS = 16000000;

        /// 한 프레임 뒤의 보이는 결과.
        struct Seen {
            String text;
            bool focused = false;
            uint32_t composing = 0;   // 창 조합 글자 수
            char32_t firstComposing = 0;
        };

        class InputReplayBlock final : public GpuTestBlock {
        public:
            ~InputReplayBlock() override {
                Window& w = Window::getMainWindow();
                if (w.isValid()) {
                    w.stopInputRecording();
                    w.blockRealInput(false);
                }
            }

            bool setup(PassGraph& target) override {
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[inputreplay] size must be 640x360\n"); return false; }
                if (!loadDocument()) { return false; }
                if (rootA.build(document) != ui::Root::Result::OK || rootB.build(document) != ui::Root::Result::OK) { YR_LOG("[inputreplay] build\n"); return false; }
                rootA.setTarget(ui::Rect{ 0, 0, 640, 360 });
                rootB.setTarget(ui::Rect{ 0, 0, 640, 360 });
                fieldA = static_cast<ui::TextField*>(rootA.find("field"));
                fieldB = static_cast<ui::TextField*>(rootB.find("field"));
                if (!fieldA || !fieldB) { YR_LOG("[inputreplay] no field\n"); return false; }
                inputA.add(&rootA);
                inputB.add(&rootB);
                Window& w = Window::getMainWindow();
                w.blockRealInput(true);
                recording.seed = 42;
                w.startInputRecording(&recording);   // 첫 pollEvents 앞
                return true;
            }

            void update(uint32_t frame) override {
                Window& w = Window::getMainWindow();
                if (done || failed) { return; }
                if (frame <= SCRIPT_FRAMES) {
                    rootA.update();
                    inputA.feed(w);
                    seenA[frame] = look(w, *fieldA, rootA);
                    script(w, frame);
                    w.endInputFrame(DT_NS);
                    if (frame == SCRIPT_FRAMES) {
                        w.stopInputRecording();
                        if (w.isInputRecording()) { fail(frame, "still recording"); return; }
                        if (seenA[frame].text != StringView("abxy\xEB\x82\x98")) { fail(frame, "script result"); return; }
                        if (recording.frameDts.size() != SCRIPT_FRAMES || recording.records.empty() || recording.width != 640) {
                            fail(frame, "recording shape");
                            return;
                        }
                        // 저장 → 읽기 왕복한 것으로 재생
                        Array<uint8_t> bytes;
                        recording.save(&bytes);
                        if (loaded.load(bytes.data(), bytes.size()) != InputRecording::LoadResult::OK || loaded.seed != 42) { fail(frame, "load"); return; }
                        if (replay.load(loaded, &w) != InputReplay::Result::OK) { fail(frame, "replay load"); return; }
                        if (replay.length() != SCRIPT_FRAMES * DT_NS) { fail(frame, "replay length"); return; }
                        replay.play();
                    }
                    return;
                }
                const uint32_t k = frame - SCRIPT_FRAMES;   // 재생 프레임(녹화 프레임 k 와 같아야 함)
                rootB.update();
                inputB.feed(w);
                const Seen b = look(w, *fieldB, rootB);
                const Seen& a = seenA[k];
                if (!(StringView(b.text.data(), b.text.size()) == StringView(a.text.data(), a.text.size())) || b.focused != a.focused || b.composing != a.composing
                    || b.firstComposing != a.firstComposing) {
                    YR_LOG("[inputreplay] f%u (recorded f%u) text \"%s\" want \"%s\" focus %d/%d composing %u/%u\n", frame, k, b.text.cStr(), a.text.cStr(),
                           int(b.focused), int(a.focused), b.composing, a.composing);
                    failed = true;
                    return;
                }
                if (k == SCRIPT_FRAMES) {
                    replay.update(DT_NS);
                    if (!replay.finished()) { fail(frame, "replay not finished"); return; }
                    done = true;
                    YR_LOG("[inputreplay] replay matched %u frames, %u records\n", SCRIPT_FRAMES, uint32_t(recording.records.size()));
                    return;
                }
                replay.update(DT_NS);
            }

            bool busy() const override { return !done && !failed; }
            bool passed() const override { return done && !failed; }

        private:
            static InputEvent at(InputEvent::Kind k, vec2 p) { InputEvent e; e.kind = k; e.pos = p; return e; }
            static InputEvent button(InputEvent::Kind k) { InputEvent e; e.kind = k; e.button = MouseButton::LEFT; return e; }
            static InputEvent text(char32_t c) { InputEvent e; e.kind = InputEvent::Kind::TEXT; e.codepoint = c; return e; }
            static InputEvent key(InputEvent::Kind k, Key which) { InputEvent e; e.kind = k; e.key = which; return e; }

            static Seen look(const Window& w, const ui::TextField& f, ui::Root& r) {
                Seen s;
                s.text = String(f.text().data(), f.text().size());
                s.focused = r.focus() == &f;
                const ConstRange<char32_t> c = w.composingText();
                s.composing = uint32_t(c.size());
                s.firstComposing = c.empty() ? 0 : c.first[0];
                return s;
            }

            /// 녹화 단계 프레임 f 의 응용 동작(다음 pollEvents 몫).
            void script(Window& w, uint32_t f) {
                const ui::Rect r = fieldA->rect();
                const vec2 inside(r.x + r.width * 0.5f, r.y + r.height * 0.5f);
                switch (f) {
                    case 1:
                        w.injectInput(at(InputEvent::Kind::CURSOR, inside));
                        w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                        w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                        break;
                    case 2:
                        w.injectInput(text(U'a'));
                        w.injectInput(text(U'b'));
                        break;
                    case 3: { const char32_t ga[] = { U'가' }; w.injectComposition(ga, 1, 1); } break;
                    case 4:
                        w.injectComposition(nullptr, 0, 0);
                        w.injectInput(text(U'가'));
                        break;
                    case 5:
                        w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::BACKSPACE));
                        w.injectInput(key(InputEvent::Kind::KEY_UP, Key::BACKSPACE));
                        break;
                    case 6:
                        w.injectClipboard("xy", 2);
                        w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::LEFT_CONTROL));
                        w.injectInput(key(InputEvent::Kind::KEY_DOWN, Key::V));
                        w.injectInput(key(InputEvent::Kind::KEY_UP, Key::V));
                        w.injectInput(key(InputEvent::Kind::KEY_UP, Key::LEFT_CONTROL));
                        break;
                    case 8: { const char32_t na[] = { U'나' }; w.injectComposition(na, 1, 1); } break;
                    case 9:
                        w.injectInput(at(InputEvent::Kind::CURSOR, vec2(600, 340)));
                        w.injectInput(button(InputEvent::Kind::MOUSE_DOWN));
                        w.injectInput(button(InputEvent::Kind::MOUSE_UP));
                        break;
                    default: break;
                }
            }

            void fail(uint32_t frame, const char* what) {
                YR_LOG("[inputreplay] f%u %s\n", frame, what);
                failed = true;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    static Array<uint8_t> pack;
                    const char* path = "ir/menu";
                    const size_t size = std::strlen(DOC_TEXT);
                    String chars("ir", 3);   // 묶음 이름 "ir" + NUL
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
                        YR_LOG("[inputreplay] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                assets.order<ui::Document>("ir/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[inputreplay] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            ui::Root rootA, rootB;
            ui::Input inputA, inputB;
            AssetRef<ui::Document> document;
            ui::TextField* fieldA = nullptr;
            ui::TextField* fieldB = nullptr;
            InputRecording recording, loaded;
            InputReplay replay;
            Seen seenA[SCRIPT_FRAMES + 1];
            bool done = false, failed = false;
        };
    }

    GpuTestBlock* createInputReplayBlock() { return new InputReplayBlock(); }
}
