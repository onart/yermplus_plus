// 합성 입력 자리(spec-42 IG-0, src/platform/yr_input.cpp) CPU 단위 시험. tests/unit/inputgen/build.bat 이 MSVC 로 직접 빌드합니다.
// 창 없이 입력 상태 칸 하나를 detail::inputState 로 내주고, pollEvents 의 순서(beginInputFrame → 실제 입력 → applyInjected)를 손으로 밟습니다.
//   넣기만 하면 보이지 않음(다음 pollEvents), 키 누름·뗌·같은 프레임 누름+뗌·반복(KeyInput 만, 콜백 없음), 키·문자 차례(textIndex)와 문자 거름,
//   마우스 단추·커서·휠(프레임 안 합, 다음 프레임 0), 터치(칸·번호·누름/뗌 프레임, 실제 터치와 번호가 겹쳐도 다른 칸), 조합 중 글(커서 자름)과
//   확정, 클립보드(요청 있을 때 한 번, 요청 전이면 기다림, OS 대신), 프레임 나눔, 콜백이 넣은 것은 다음 번, 실제 입력 막기(버림·켤 때 모두 떼기·
//   막힌 동안 clearComposition·끄면 다시 받음), 모르는 종류·범위 밖 터치 번호 거절, 실제와 합성이 같은 상태를 만드는지(같은 사건 열 두 상태 비교).

#include "../../../src/platform/yr_gui_internal.h"
#include "../../../src/core/yr_log.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---- 창 없이 입력 상태 칸 하나 --------------------------------------------------------------------
static detail::InputState* g_state = nullptr;
detail::InputState* detail::inputState(const Window&) { return g_state; }

/// Window 는 void* 하나라 그 자리를 창으로 봅니다(getMainWindow 와 같은 꼴). 질의는 모두 g_state 로 갑니다.
static void* g_fakeHandle = &g_fakeHandle;
static Window& win() { return *reinterpret_cast<Window*>(&g_fakeHandle); }

/// pollEvents 한 번(실제 입력 없음).
static void poll(detail::InputState& s) {
    detail::beginInputFrame();
    detail::applyInjected(s);
}

static InputEvent key(InputEvent::Kind k, Key which) { InputEvent e; e.kind = k; e.key = which; return e; }
static InputEvent text(char32_t c) { InputEvent e; e.kind = InputEvent::Kind::TEXT; e.codepoint = c; return e; }
static InputEvent mouse(InputEvent::Kind k, MouseButton b) { InputEvent e; e.kind = k; e.button = b; return e; }
static InputEvent at(InputEvent::Kind k, float x, float y) { InputEvent e; e.kind = k; e.pos = vec2(x, y); return e; }
static InputEvent touch(InputEvent::Kind k, int64_t id, float x, float y) { InputEvent e; e.kind = k; e.touchId = id; e.pos = vec2(x, y); return e; }

static bool frameTextIs(const char32_t* want) {
    size_t n = 0;
    while (want[n]) { ++n; }
    const ConstRange<char32_t> r = win().frameTextInputs();
    if (r.size() != n) { return false; }
    for (size_t i = 0; i < n; ++i) { if (r.first[i] != want[i]) { return false; } }
    return true;
}

static void testKeys() {
    detail::InputState s;
    g_state = &s;
    int downs = 0, ups = 0;
    UniqueTicket t = win().addKeyCallback(Key::A, [&](Key, bool down) { if (down) { ++downs; } else { ++ups; } });

    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::A));
    CHECK(!win().isKeyDown(Key::A));                 // 넣기만 하면 아직
    CHECK(downs == 0);
    poll(s);
    CHECK(win().isKeyDown(Key::A));
    CHECK(win().isKeyDownNow(Key::A));
    CHECK(!win().isKeyUpNow(Key::A));
    CHECK(downs == 1);
    ConstRange<KeyInput> k = win().frameKeyInputs();
    CHECK(k.size() == 1 && k.first[0].key == Key::A && k.first[0].down && !k.first[0].repeat);

    poll(s);                                         // 아무것도 없는 프레임
    CHECK(win().isKeyDown(Key::A));
    CHECK(!win().isKeyDownNow(Key::A));
    CHECK(win().frameKeyInputs().empty());

    // 반복: KeyInput 에만, 콜백·Now 는 그대로
    win().injectInput(key(InputEvent::Kind::KEY_REPEAT, Key::A));
    poll(s);
    k = win().frameKeyInputs();
    CHECK(k.size() == 1 && k.first[0].repeat && k.first[0].down);
    CHECK(!win().isKeyDownNow(Key::A));
    CHECK(downs == 1);

    win().injectInput(key(InputEvent::Kind::KEY_UP, Key::A));
    poll(s);
    CHECK(!win().isKeyDown(Key::A));
    CHECK(win().isKeyUpNow(Key::A));
    CHECK(ups == 1);

    // 같은 프레임 누름 + 뗌: 둘 다 Now, 눌림은 아님
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::A));
    win().injectInput(key(InputEvent::Kind::KEY_UP, Key::A));
    poll(s);
    CHECK(!win().isKeyDown(Key::A));
    CHECK(win().isKeyDownNow(Key::A));
    CHECK(win().isKeyUpNow(Key::A));
    CHECK(downs == 2 && ups == 2);
    CHECK(win().frameKeyInputs().size() == 2);

    // 이미 눌린 키를 또 누르면 아무것도 안 함(실제와 같음)
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::B));
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::B));
    poll(s);
    CHECK(win().frameKeyInputs().size() == 1);
    t.reset();
    g_state = nullptr;
}

static void testTextOrder() {
    detail::InputState s;
    g_state = &s;
    String seen;
    UniqueTicket t = win().addTextCallback([&](char32_t c) { seen.pushBack(char(c)); });
    // a, Enter, (제어 문자 버림), b — 문자는 a b 둘, Enter 의 textIndex 는 1
    win().injectInput(text(U'a'));
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::ENTER));
    win().injectInput(text(char32_t(0x07)));
    win().injectInput(text(char32_t(0xD800)));
    win().injectInput(text(U'b'));
    win().injectInput(key(InputEvent::Kind::KEY_UP, Key::ENTER));
    poll(s);
    CHECK(frameTextIs(U"ab"));
    CHECK(seen == "ab");
    ConstRange<KeyInput> k = win().frameKeyInputs();
    CHECK(k.size() == 2);
    CHECK(k.size() == 2 && k.first[0].key == Key::ENTER && k.first[0].textIndex == 1);
    CHECK(k.size() == 2 && !k.first[1].down && k.first[1].textIndex == 2);
    poll(s);
    CHECK(win().frameTextInputs().empty());
    t.reset();
    g_state = nullptr;
}

static void testMouse() {
    detail::InputState s;
    g_state = &s;
    win().injectInput(at(InputEvent::Kind::CURSOR, 10, 20));
    win().injectInput(mouse(InputEvent::Kind::MOUSE_DOWN, MouseButton::RIGHT));
    win().injectInput(at(InputEvent::Kind::SCROLL, 0, 1));
    win().injectInput(at(InputEvent::Kind::SCROLL, 0.5f, 2));
    poll(s);
    CHECK(win().cursorPos().x == 10 && win().cursorPos().y == 20);
    CHECK(win().isKeyDown(MouseButton::RIGHT) && win().isKeyDownNow(MouseButton::RIGHT));
    CHECK(!win().isKeyDown(MouseButton::LEFT));
    CHECK(win().scroll().x == 0.5f && win().scroll().y == 3);
    win().injectInput(mouse(InputEvent::Kind::MOUSE_UP, MouseButton::RIGHT));
    poll(s);
    CHECK(!win().isKeyDown(MouseButton::RIGHT) && win().isKeyUpNow(MouseButton::RIGHT));
    CHECK(win().scroll().x == 0 && win().scroll().y == 0);   // 휠은 그 프레임만
    CHECK(win().cursorPos().x == 10);                        // 커서는 남음
    g_state = nullptr;
}

static int pressedCount() {
    int n = 0;
    for (const Touch& t : win().touches()) { if (t.isPressed()) { ++n; } }
    return n;
}

static void testTouch() {
    detail::InputState s;
    g_state = &s;
    // 실제 터치(플랫폼 번호 0)와 합성 터치(번호 0)가 겹치지 않음
    detail::beginInputFrame();
    detail::inputTouch(s, 0, detail::TouchAction::DOWN, vec2(1, 1));
    win().injectInput(touch(InputEvent::Kind::TOUCH_DOWN, 0, 5, 6));
    detail::applyInjected(s);
    CHECK(pressedCount() == 2);
    const Touch* synth = nullptr;
    for (const Touch& t : win().touches()) { if (t.isPressed() && t.pos.x == 5) { synth = &t; } }
    CHECK(synth != nullptr);
    CHECK(synth && synth->isPressedNow());
    const int64_t id = synth ? synth->id : -1;

    win().injectInput(touch(InputEvent::Kind::TOUCH_MOVE, 0, 7, 8));
    poll(s);
    CHECK(synth && synth->pos.x == 7 && synth->pos.y == 8 && synth->id == id && !synth->isPressedNow());
    win().injectInput(touch(InputEvent::Kind::TOUCH_UP, 0, 9, 9));
    poll(s);
    CHECK(synth && synth->isUpNow() && !synth->isPressed());
    CHECK(pressedCount() == 1);                                 // 실제 터치는 그대로
    // 모르는 번호의 이동·떼기는 무시
    win().injectInput(touch(InputEvent::Kind::TOUCH_MOVE, 3, 1, 1));
    win().injectInput(touch(InputEvent::Kind::TOUCH_UP, 3, 1, 1));
    poll(s);
    CHECK(pressedCount() == 1);
    g_state = nullptr;
}

static bool composingIs(const char32_t* want, uint32_t cursor) {
    size_t n = 0;
    while (want[n]) { ++n; }
    const ConstRange<char32_t> r = win().composingText();
    if (r.size() != n || win().composingCursor() != cursor) { return false; }
    for (size_t i = 0; i < n; ++i) { if (r.first[i] != want[i]) { return false; } }
    return true;
}

static void testComposition() {
    detail::InputState s;
    g_state = &s;
    const char32_t ga[] = { U'가' };
    const char32_t gak[] = { U'가', U'ㄱ' };
    win().injectComposition(ga, 1, 1);
    poll(s);
    CHECK(composingIs(U"가", 1));
    poll(s);
    CHECK(composingIs(U"가", 1));                     // 조합은 프레임과 무관하게 이어짐
    win().injectComposition(gak, 2, 99);              // 커서는 크기로 자름
    poll(s);
    CHECK(composingIs(U"가ㄱ", 2));
    // 확정: 조합을 비우고 문자
    win().injectComposition(nullptr, 0, 0);
    win().injectInput(text(U'각'));
    poll(s);
    CHECK(win().composingText().empty());
    CHECK(frameTextIs(U"각"));
    // 한 프레임 안의 조합 둘은 뒤의 것
    win().injectComposition(ga, 1, 0);
    win().injectComposition(gak, 2, 1);
    poll(s);
    CHECK(composingIs(U"가ㄱ", 1));
    g_state = nullptr;
}

static void testClipboard() {
    detail::InputState s;
    g_state = &s;
    String got;
    int calls = 0;
    // 요청 전에 넣은 글은 요청을 기다림
    win().injectClipboard("xyz", 3);
    poll(s);
    CHECK(calls == 0);
    win().requestClipboardText([&](const char* p, size_t n) { got = String(p, n); ++calls; });
    poll(s);
    CHECK(calls == 1 && got == "xyz");
    CHECK(s.clipboardRequests.empty());               // OS 읽기로 가지 않음
    // 한 번뿐: 다음 요청은 OS 쪽으로 남음
    win().requestClipboardText([&](const char* p, size_t n) { got = String(p, n); ++calls; });
    poll(s);
    CHECK(calls == 1 && s.clipboardRequests.size() == 1);
    // 다시 넣으면 바꿈(뒤의 것)
    win().injectClipboard("a", 1);
    win().injectClipboard("bc", 2);
    poll(s);
    CHECK(calls == 2 && got == "bc");
    g_state = nullptr;
}

static void testFrameBreak() {
    detail::InputState s;
    g_state = &s;
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::X));
    win().injectFrameBreak();
    win().injectFrameBreak();                          // 빈 프레임 하나
    win().injectInput(key(InputEvent::Kind::KEY_UP, Key::X));
    win().injectInput(text(U'q'));
    poll(s);
    CHECK(win().isKeyDownNow(Key::X) && !win().isKeyUpNow(Key::X));
    poll(s);
    CHECK(win().isKeyDown(Key::X) && win().frameKeyInputs().empty());
    poll(s);
    CHECK(!win().isKeyDown(Key::X) && win().isKeyUpNow(Key::X) && frameTextIs(U"q"));
    CHECK(s.injected.empty() && s.injectedHead == 0);   // 다 비움
    // 나눔이 끝에 있으면 다음 프레임은 비고 줄도 빔
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::Y));
    win().injectFrameBreak();
    poll(s);
    CHECK(win().isKeyDownNow(Key::Y));
    CHECK(s.injected.empty());
    g_state = nullptr;
}

static void testInjectFromCallback() {
    detail::InputState s;
    g_state = &s;
    int zDowns = 0;
    UniqueTicket ta = win().addKeyCallback(Key::A, [&](Key, bool down) {
        if (down) { win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::Z)); }   // 넣기가 줄을 옮겨도 안전해야 함
    });
    UniqueTicket tz = win().addKeyCallback(Key::Z, [&](Key, bool down) { if (down) { ++zDowns; } });
    for (int i = 0; i < 40; ++i) { win().injectInput(key(InputEvent::Kind::KEY_UP, Key::C)); }   // 줄을 키워 둠
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::A));
    poll(s);
    CHECK(win().isKeyDown(Key::A));
    CHECK(zDowns == 0 && !win().isKeyDown(Key::Z));   // 콜백이 넣은 것은 다음 번
    poll(s);
    CHECK(zDowns == 1 && win().isKeyDownNow(Key::Z));
    ta.reset();
    tz.reset();
    g_state = nullptr;
}

static void testBlock() {
    detail::InputState s;
    g_state = &s;
    int ups = 0;
    UniqueTicket t = win().addKeyCallback(Key::S, [&](Key, bool down) { if (!down) { ++ups; } });
    // 실제로 S 를 누르고 조합 중
    detail::beginInputFrame();
    detail::inputKey(s, Key::S, true);
    const char32_t ga[] = { U'가' };
    detail::inputComposition(s, ga, 1, 1);
    detail::applyInjected(s);
    CHECK(win().isKeyDown(Key::S) && !win().isRealInputBlocked());

    win().blockRealInput(true);
    CHECK(win().isRealInputBlocked());
    CHECK(win().isKeyDown(Key::S));                    // 떼기는 다음 pollEvents 에서(콜백이 그 안에서 불리도록)
    detail::beginInputFrame();
    detail::inputKey(s, Key::D, true);                 // 실제 입력: 버림
    detail::inputText(s, U'r');
    detail::inputCursor(s, vec2(99, 99));
    detail::inputScroll(s, vec2(0, 1));
    detail::inputMouseButton(s, MouseButton::LEFT, true);
    detail::inputTouch(s, 4, detail::TouchAction::DOWN, vec2(1, 1));
    detail::inputKeyRepeat(s, Key::S);
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::F));   // 합성: 들어감
    detail::applyInjected(s);
    CHECK(!win().isKeyDown(Key::S) && win().isKeyUpNow(Key::S) && ups == 1);   // 켤 때 모두 뗌
    CHECK(win().composingText().empty());                                       // 조합도 비움
    CHECK(!win().isKeyDown(Key::D));
    CHECK(win().frameTextInputs().empty());
    CHECK(win().cursorPos().x != 99);
    CHECK(win().scroll().y == 0);
    CHECK(!win().isKeyDown(MouseButton::LEFT));
    CHECK(pressedCount() == 0);
    CHECK(win().isKeyDown(Key::F));
    ConstRange<KeyInput> k = win().frameKeyInputs();
    CHECK(k.size() == 2);                              // S 뗌(켤 때) + F 누름, 반복은 버림

    // 막힌 동안: 실제 조합·일괄 떼기는 버리고, 응용이 부른 clearComposition 은 됨
    win().injectComposition(ga, 1, 1);
    poll(s);
    CHECK(composingIs(U"가", 1));
    detail::inputComposition(s, nullptr, 0, 0);
    CHECK(composingIs(U"가", 1));
    detail::inputReleaseAll(s);
    CHECK(win().isKeyDown(Key::F));
    detail::clearComposition(s);
    CHECK(win().composingText().empty());

    // 다시 켜도 뗌을 또 하지 않음(이미 켜짐)
    win().blockRealInput(true);
    poll(s);
    CHECK(win().isKeyDown(Key::F));

    // 끄면 실제 입력을 다시 받음, 합성으로 누른 키는 그대로
    win().blockRealInput(false);
    detail::beginInputFrame();
    detail::inputKey(s, Key::D, true);
    detail::applyInjected(s);
    CHECK(win().isKeyDown(Key::D) && win().isKeyDown(Key::F));
    // 켰다 바로 끄면 뗌도 없음
    win().blockRealInput(true);
    win().blockRealInput(false);
    poll(s);
    CHECK(win().isKeyDown(Key::D));
    t.reset();
    g_state = nullptr;
}

static void testReject() {
    detail::InputState s;
    g_state = &s;
    const uint32_t alerts = debugAlertCount();
    InputEvent bad;
    bad.kind = InputEvent::Kind(200);
    win().injectInput(bad);
    win().injectInput(touch(InputEvent::Kind::TOUCH_DOWN, -1, 0, 0));
    win().injectInput(touch(InputEvent::Kind::TOUCH_DOWN, int64_t(1) << 62, 0, 0));
    CHECK(s.injected.empty());
    CHECK(debugAlertCount() == alerts + 3);
    win().injectInput(touch(InputEvent::Kind::TOUCH_DOWN, (int64_t(1) << 62) - 1, 0, 0));   // 끝은 됨
    CHECK(s.injected.size() == 1);
    g_state = nullptr;
}

/// 같은 사건 열을 실제 길(input*)과 합성 길(inject → applyInjected)로 넣어 두 상태가 같은지.
static void testSameAsReal() {
    detail::InputState real, synth;
    struct Step { int kind; Key key; char32_t c; };
    const Step steps[] = {
        { 0, Key::W, 0 }, { 2, Key::A, U'w' }, { 1, Key::W, 0 }, { 0, Key::LEFT_SHIFT, 0 }, { 0, Key::Q, 0 }, { 2, Key::A, U'Q' },
        { 3, Key::Q, 0 }, { 1, Key::Q, 0 }, { 1, Key::LEFT_SHIFT, 0 }, { 0, Key::ENTER, 0 }, { 1, Key::ENTER, 0 },
    };
    String realLog, synthLog;
    g_state = &real;
    UniqueTicket rt = win().addTextCallback([&](char32_t c) { realLog.pushBack(char(c)); });
    g_state = &synth;
    UniqueTicket st = win().addTextCallback([&](char32_t c) { synthLog.pushBack(char(c)); });
    for (int frame = 0; frame < 3; ++frame) {
        detail::beginInputFrame();
        for (const Step& p : steps) {
            if (p.kind == 0) { detail::inputKey(real, p.key, true); }
            else if (p.kind == 1) { detail::inputKey(real, p.key, false); }
            else if (p.kind == 2) { detail::inputText(real, p.c); }
            else if (p.kind == 3) { detail::inputKeyRepeat(real, p.key); }
            g_state = &synth;
            if (p.kind == 0) { win().injectInput(key(InputEvent::Kind::KEY_DOWN, p.key)); }
            else if (p.kind == 1) { win().injectInput(key(InputEvent::Kind::KEY_UP, p.key)); }
            else if (p.kind == 2) { win().injectInput(text(p.c)); }
            else if (p.kind == 3) { win().injectInput(key(InputEvent::Kind::KEY_REPEAT, p.key)); }
        }
        detail::applyInjected(real);
        detail::applyInjected(synth);
        bool same = real.frameKeys.size() == synth.frameKeys.size() && real.frameText.size() == synth.frameText.size();
        for (size_t i = 0; same && i < real.frameKeys.size(); ++i) {
            const KeyInput& a = real.frameKeys[i];
            const KeyInput& b = synth.frameKeys[i];
            same = a.key == b.key && a.down == b.down && a.textIndex == b.textIndex && a.repeat == b.repeat;
        }
        for (size_t i = 0; same && i < real.frameText.size(); ++i) { same = real.frameText[i] == synth.frameText[i]; }
        for (size_t i = 0; same && i < size_t(Key::COUNT); ++i) {
            same = real.keys[i].frame == synth.keys[i].frame && real.keys[i].count == synth.keys[i].count;
        }
        CHECK(same);
    }
    CHECK(realLog == synthLog && realLog.size() == 6);
    g_state = &real;
    rt.reset();
    g_state = &synth;
    st.reset();
    g_state = nullptr;
}

int main() {
    testKeys();
    testTextOrder();
    testMouse();
    testTouch();
    testComposition();
    testClipboard();
    testFrameBreak();
    testInjectFromCallback();
    testBlock();
    testReject();
    testSameAsReal();
    std::printf("inputgen: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
