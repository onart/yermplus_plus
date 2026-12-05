// 입력 녹화·재생(spec-42 IG-1: src/platform/yr_input.cpp 녹화 붙잡기·restoreInputState, yr_input_record.cpp 저장·읽기,
// src/scene/yr_input_replay.cpp TL 위 재생) CPU 단위 시험. tests/unit/inputreplay/build.bat 이 MSVC 로 직접 빌드합니다.
// 창 없이 입력 상태 칸 하나를 detail::inputState 로 내주고, pollEvents 의 순서(beginInputFrame → 실제 입력 → applyInjected → 클립보드)를 손으로 밟습니다.
//   녹화: 종류마다 남김, 막힌 것·바뀌지 않은 것은 안 남김, 모두 떼기는 한 레코드(뗄 것이 없으면 없음), 클립보드는 요청이 있을 때, 프레임 번호·dt·창 크기,
//         터치 번호 접기, 멈춘 뒤 안 남김.
//   파일: 저장 → 읽기 같음, 읽기 실패 종류마다(내용 그대로).
//   재생: 같은 dt 로 프레임마다 상태 해시(질의로 본 눌림·Now·KeyInput·문자·커서·휠·터치·조합)와 콜백·클립보드 답이 녹화 때와 같음,
//         다른 dt 로 입력 차례가 같음, seek(그때까지 상태, Now 없음, 남은 주입 버림), 음수 속도 거절, load 결과(창 없음·프레임 어긋남), 길이.

#include "../../../src/platform/yr_gui_internal.h"
#include "../../../src/platform/yr_input_record.h"
#include "../../../src/scene/yr_input_replay.h"
#include "../../../src/core/yr_log.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---- 창 없이 입력 상태 칸 하나 --------------------------------------------------------------------
static detail::InputState* g_state = nullptr;
detail::InputState* detail::inputState(const Window&) { return g_state; }
void Window::getSize(int* width, int* height) const { *width = 640; *height = 360; }

static void* g_fakeHandle = &g_fakeHandle;
static Window& win() { return *reinterpret_cast<Window*>(&g_fakeHandle); }

/// 클립보드 요청이 남아 있으면 pollEvents 끝에 OS 가 답할 글(nullptr = OS 답 없음, 재생 쪽).
static const char* g_osClipboard = nullptr;

/// pollEvents 의 앞 절반(입력 프레임 넘김). 실제 입력은 이 뒤에 detail::input* 로.
static void pollBegin() { detail::beginInputFrame(); }
/// pollEvents 의 뒤 절반(합성 입력, 그다음 OS 클립보드 — pc 와 같은 차례).
static void pollEnd(detail::InputState& s) {
    detail::applyInjected(s);
    if (g_osClipboard && !s.clipboardRequests.empty()) { detail::deliverClipboard(s, g_osClipboard, std::strlen(g_osClipboard)); }
}

static InputEvent key(InputEvent::Kind k, Key which) { InputEvent e; e.kind = k; e.key = which; return e; }
static InputEvent text(char32_t c) { InputEvent e; e.kind = InputEvent::Kind::TEXT; e.codepoint = c; return e; }
static InputEvent touch(InputEvent::Kind k, int64_t id, float x, float y) { InputEvent e; e.kind = k; e.touchId = id; e.pos = vec2(x, y); return e; }

// ---- 질의로 본 상태 해시(FNV-1a). 입력 프레임 번호·터치 일련번호는 두 실행이 다르므로 넣지 않음 -------------------------------
static uint64_t g_h = 0;
static void mix(const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) { g_h = (g_h ^ b[i]) * 0x100000001B3ull; }
}
static void mixU(uint32_t v) { mix(&v, 4); }
static void mixF(float v) { mix(&v, 4); }

static uint64_t stateHash(bool withNow) {
    g_h = 0xCBF29CE484222325ull;
    Window& w = win();
    for (size_t i = 0; i < size_t(Key::COUNT); ++i) {
        mixU(w.isKeyDown(Key(i)));
        if (withNow) { mixU(w.isKeyDownNow(Key(i)) * 2 + w.isKeyUpNow(Key(i))); }
    }
    for (size_t i = 0; i < size_t(MouseButton::COUNT); ++i) {
        mixU(w.isKeyDown(MouseButton(i)));
        if (withNow) { mixU(w.isKeyDownNow(MouseButton(i)) * 2 + w.isKeyUpNow(MouseButton(i))); }
    }
    mixF(w.cursorPos().x);
    mixF(w.cursorPos().y);
    if (withNow) {
        mixF(w.scroll().x);
        mixF(w.scroll().y);
        for (const KeyInput& k : w.frameKeyInputs()) { mixU(uint32_t(k.key)); mixU(k.down); mixU(k.textIndex); mixU(k.repeat); }
        mixU(0xFFFFu);
        for (char32_t c : w.frameTextInputs()) { mixU(uint32_t(c)); }
        mixU(0xFFFEu);
    }
    for (const Touch& t : w.touches()) {
        mixU(t.isPressed());
        if (withNow) { mixU(t.isPressedNow() * 2 + t.isUpNow()); }
        if (t.isPressed() || (withNow && t.isUpNow())) { mixF(t.pos.x); mixF(t.pos.y); }
    }
    for (char32_t c : w.composingText()) { mixU(uint32_t(c)); }
    mixU(w.composingCursor());
    return g_h;
}

// ---- 각본: 실제 입력(OS 자리)과 응용 동작(주입·클립보드 요청)이 섞인 12 프레임 -------------------------------
static const int FRAMES = 12;
static const uint64_t DTS[FRAMES] = { 16000000, 17000000, 16000000, 33000000, 16000000, 8000000, 16000000, 16000000, 25000000, 16000000, 16000000, 16000000 };

/// 프레임 f 의 실제 입력(녹화 때만 — 재생 때는 막힌 것처럼 없음).
static void realInputs(detail::InputState& s, int f) {
    switch (f) {
        case 0: detail::inputCursor(s, vec2(10, 20)); detail::inputKey(s, Key::LEFT_SHIFT, true); break;
        case 1: detail::inputKey(s, Key::A, true); detail::inputText(s, U'A'); detail::inputMouseButton(s, MouseButton::LEFT, true); break;
        case 2: detail::inputKeyRepeat(s, Key::A); detail::inputText(s, U'A'); detail::inputScroll(s, vec2(0, 1)); detail::inputScroll(s, vec2(0, 2));
                detail::inputTouch(s, 3, detail::TouchAction::DOWN, vec2(5, 5)); break;
        case 3: detail::inputKey(s, Key::A, false); detail::inputTouch(s, 3, detail::TouchAction::MOVE, vec2(6, 7));
                { const char32_t ga[] = { U'ㄱ' }; detail::inputComposition(s, ga, 1, 1); } break;
        case 4: { const char32_t ga[] = { U'가' }; detail::inputComposition(s, ga, 1, 1); }
                detail::inputMouseButton(s, MouseButton::LEFT, false); detail::inputMouseButton(s, MouseButton::LEFT, true); break;
        case 5: detail::inputComposition(s, nullptr, 0, 0); detail::inputText(s, U'가'); detail::inputTouch(s, 3, detail::TouchAction::UP, vec2(6, 7)); break;
        case 6: detail::inputKey(s, Key::B, true); detail::inputCursor(s, vec2(30, 40)); break;
        case 7: detail::inputReleaseAll(s); break;   // 포커스 잃음: Shift·B·왼쪽 단추
        case 8: detail::inputKey(s, Key::C, true); detail::inputKey(s, Key::C, false); break;   // 같은 프레임 누름+뗌
        default: break;
    }
}

struct AppLog {
    int texts = 0, keyDowns = 0, keyUps = 0;
    char clip[32] = {};
};

/// 프레임 f 의 응용 동작(pollEvents 뒤). inject 는 녹화 때만(재생 때는 녹화된 것이 들어옴).
static void appActions(int f, bool recordingRun, AppLog* log) {
    if (f == 2 && recordingRun) {
        win().injectInput(text(U'z'));
        win().injectInput(touch(InputEvent::Kind::TOUCH_DOWN, 3, 50, 60));   // 실제 터치 3 과 같은 번호(합성은 다른 칸)
    }
    if (f == 4 && recordingRun) { win().injectInput(touch(InputEvent::Kind::TOUCH_UP, 3, 51, 61)); }
    if (f == 3) {
        win().requestClipboardText([log](const char* t, size_t n) {
            const size_t m = n < sizeof(log->clip) - 1 ? n : sizeof(log->clip) - 1;
            std::memcpy(log->clip, t, m);
            log->clip[m] = 0;
        });
    }
}

static void attachCallbacks(AppLog* log, UniqueTicket* t1, UniqueTicket* t2) {
    *t1 = win().addTextCallback([log](char32_t) { ++log->texts; });
    *t2 = win().addKeyCallback(Key::A, [log](Key, bool down) { if (down) { ++log->keyDowns; } else { ++log->keyUps; } });
}

/// 각본을 녹화합니다. hashes[f] = 프레임 f 의 pollEvents 뒤 상태.
static void recordScript(InputRecording* rec, uint64_t* hashes, AppLog* log) {
    detail::InputState s;
    g_state = &s;
    UniqueTicket t1, t2;
    attachCallbacks(log, &t1, &t2);
    rec->clear();
    rec->seed = 0x1234567890ABCDEFull;
    win().startInputRecording(rec);
    g_osClipboard = "os-clip";
    for (int f = 0; f < FRAMES; ++f) {
        pollBegin();
        realInputs(s, f);
        pollEnd(s);
        hashes[f] = stateHash(true);
        appActions(f, true, log);
        win().endInputFrame(DTS[f]);
    }
    win().stopInputRecording();
    g_osClipboard = nullptr;
    t1.reset();
    t2.reset();
    g_state = nullptr;
}

static void testRecordKinds() {
    detail::InputState s;
    g_state = &s;
    InputRecording rec;
    CHECK(!win().isInputRecording());
    win().endInputFrame(5);                       // 녹화 아님: 아무것도
    win().startInputRecording(&rec);
    CHECK(win().isInputRecording());
    CHECK(rec.width == 640 && rec.height == 360);

    pollBegin();
    detail::inputKey(s, Key::A, true);
    detail::inputKey(s, Key::A, true);            // 이미 눌림: 안 남김
    detail::inputCursor(s, vec2(1, 2));
    detail::inputCursor(s, vec2(1, 2));           // 같은 자리: 안 남김
    detail::inputScroll(s, vec2(0, 0));           // 0: 안 남김
    detail::inputMouseButton(s, MouseButton::RIGHT, false);   // 안 눌린 것 뗌: 안 남김
    detail::inputText(s, 0x08);                   // 거른 문자: 안 남김
    const char32_t ab[] = { U'a', U'b' };
    detail::inputComposition(s, ab, 2, 5);        // 커서는 잘려 2
    detail::inputComposition(s, ab, 2, 2);        // 같음: 안 남김
    detail::inputTouch(s, 9, detail::TouchAction::MOVE, vec2(0, 0));   // 모르는 터치 이동: 안 남김
    pollEnd(s);
    CHECK(rec.records.size() == 3);
    CHECK(rec.records.size() == 3 && rec.records[0].type == InputRecord::Type::EVENT && rec.records[0].event.kind == InputEvent::Kind::KEY_DOWN
          && rec.records[0].event.key == Key::A && rec.records[0].frame == 0);
    CHECK(rec.records.size() == 3 && rec.records[1].event.kind == InputEvent::Kind::CURSOR && rec.records[1].event.pos.y == 2.0f);
    CHECK(rec.records.size() == 3 && rec.records[2].type == InputRecord::Type::COMPOSITION && rec.records[2].textSize == 2 && rec.records[2].cursor == 2
          && rec.chars.size() == 2 && rec.chars[rec.records[2].textStart + 1] == U'b');
    win().endInputFrame(1000);
    CHECK(rec.frameDts.size() == 1 && rec.frameDts[0] == 1000);

    // 막힌 실제 입력은 안 남기고, 합성은 남김(켤 때 모두 떼기는 한 레코드 + 조합 비우기)
    win().blockRealInput(true);
    win().injectInput(key(InputEvent::Kind::KEY_DOWN, Key::B));
    pollBegin();
    detail::inputKey(s, Key::C, true);
    detail::inputText(s, U'x');
    pollEnd(s);
    CHECK(rec.records.size() == 6);
    CHECK(rec.records.size() == 6 && rec.records[3].type == InputRecord::Type::RELEASE_ALL && rec.records[3].frame == 1);
    CHECK(rec.records.size() == 6 && rec.records[4].type == InputRecord::Type::COMPOSITION && rec.records[4].textSize == 0);
    CHECK(rec.records.size() == 6 && rec.records[5].event.kind == InputEvent::Kind::KEY_DOWN && rec.records[5].event.key == Key::B);
    win().blockRealInput(false);
    win().endInputFrame(2000);

    // 모두 떼기: 뗄 것이 있으면 한 레코드(안쪽 KEY_UP 없음), 없으면 없음
    pollBegin();
    detail::inputReleaseAll(s);
    detail::inputReleaseAll(s);
    pollEnd(s);
    CHECK(rec.records.size() == 7 && rec.records[6].type == InputRecord::Type::RELEASE_ALL && rec.records[6].frame == 2);

    // 터치 번호 접기(실제 5 → 5, 합성 5 → 2^61 + 5: 재생에서도 다른 터치), 반복·휠·단추·문자
    win().injectInput(touch(InputEvent::Kind::TOUCH_DOWN, 5, 1, 1));
    pollBegin();
    detail::inputTouch(s, 5, detail::TouchAction::DOWN, vec2(2, 2));
    detail::inputKeyRepeat(s, Key::D);
    detail::inputScroll(s, vec2(0.5f, 0));
    detail::inputMouseButton(s, MouseButton::MIDDLE, true);
    detail::inputText(s, U'q');
    pollEnd(s);
    CHECK(rec.records.size() == 13);
    CHECK(rec.records.size() == 13 && rec.records[7].event.kind == InputEvent::Kind::TOUCH_DOWN && rec.records[7].event.touchId == 5);
    CHECK(rec.records.size() == 13 && rec.records[8].event.kind == InputEvent::Kind::KEY_REPEAT && rec.records[8].event.key == Key::D);
    CHECK(rec.records.size() == 13 && rec.records[9].event.kind == InputEvent::Kind::SCROLL && rec.records[9].event.pos.x == 0.5f);
    CHECK(rec.records.size() == 13 && rec.records[10].event.kind == InputEvent::Kind::MOUSE_DOWN && rec.records[10].event.button == MouseButton::MIDDLE);
    CHECK(rec.records.size() == 13 && rec.records[11].event.kind == InputEvent::Kind::TEXT && rec.records[11].event.codepoint == U'q');
    CHECK(rec.records.size() == 13 && rec.records[12].event.kind == InputEvent::Kind::TOUCH_DOWN
          && rec.records[12].event.touchId == (int64_t(1) << 61) + 5 && rec.records[12].event.pos.x == 1.0f);

    // 클립보드: 요청 없이 답하면 안 남김, 요청이 있으면 글과 함께
    detail::deliverClipboard(s, "nope", 4);
    CHECK(rec.records.size() == 13);
    win().requestClipboardText([](const char*, size_t) {});
    detail::deliverClipboard(s, "hi", 2);
    CHECK(rec.records.size() == 14 && rec.records[13].type == InputRecord::Type::CLIPBOARD && rec.records[13].textSize == 2
          && rec.utf8.size() == 2 && rec.utf8[1] == 'i');

    win().stopInputRecording();
    CHECK(!win().isInputRecording());
    pollBegin();
    detail::inputKey(s, Key::E, true);
    pollEnd(s);
    win().endInputFrame(3000);
    CHECK(rec.records.size() == 14 && rec.frameDts.size() == 2);

    // 이어 쓰기: 다시 시작하면 프레임 번호가 이어짐
    win().startInputRecording(&rec);
    pollBegin();
    detail::inputKey(s, Key::E, false);
    pollEnd(s);
    CHECK(rec.records.size() == 15 && rec.records[14].frame == 2);
    win().stopInputRecording();
    g_state = nullptr;
}

static bool sameRecording(const InputRecording& a, const InputRecording& b) {
    if (a.width != b.width || a.height != b.height || a.seed != b.seed) { return false; }
    if (a.records.size() != b.records.size() || a.chars.size() != b.chars.size() || a.utf8.size() != b.utf8.size()
        || a.frameDts.size() != b.frameDts.size()) { return false; }
    for (size_t i = 0; i < a.records.size(); ++i) {
        const InputRecord& x = a.records[i];
        const InputRecord& y = b.records[i];
        if (x.type != y.type || x.event.kind != y.event.kind || x.event.key != y.event.key || x.event.button != y.event.button
            || x.event.touchId != y.event.touchId || x.event.pos.x != y.event.pos.x || x.event.pos.y != y.event.pos.y
            || x.event.codepoint != y.event.codepoint || x.textStart != y.textStart || x.textSize != y.textSize || x.cursor != y.cursor
            || x.frame != y.frame) { return false; }
    }
    for (size_t i = 0; i < a.chars.size(); ++i) { if (a.chars[i] != b.chars[i]) { return false; } }
    for (size_t i = 0; i < a.utf8.size(); ++i) { if (a.utf8[i] != b.utf8[i]) { return false; } }
    for (size_t i = 0; i < a.frameDts.size(); ++i) { if (a.frameDts[i] != b.frameDts[i]) { return false; } }
    return true;
}

static void testSaveLoad() {
    InputRecording rec;
    uint64_t hashes[FRAMES];
    AppLog log;
    recordScript(&rec, hashes, &log);
    CHECK(rec.records.size() > 20 && rec.frameDts.size() == size_t(FRAMES) && rec.chars.size() == 2 && rec.utf8.size() == 7);

    Array<uint8_t> bytes;
    rec.save(&bytes);
    CHECK(bytes.size() == 40 + rec.records.size() * 44 + rec.chars.size() * 4 + rec.utf8.size() + rec.frameDts.size() * 8);
    InputRecording back;
    CHECK(back.load(bytes.data(), bytes.size()) == InputRecording::LoadResult::OK);
    CHECK(sameRecording(rec, back));
    rec.save(nullptr);   // 아무것도

    // 실패: 내용 그대로
    InputRecording keep;
    keep.seed = 77;
    keep.frameDts.pushBack(5);
    auto expect = [&](const Array<uint8_t>& b, InputRecording::LoadResult want) {
        const InputRecording::LoadResult got = keep.load(b.data(), b.size());
        CHECK(got == want);
        CHECK(keep.seed == 77 && keep.frameDts.size() == 1 && keep.records.empty());
    };
    CHECK(keep.load(nullptr, 0) == InputRecording::LoadResult::TRUNCATED);
    Array<uint8_t> b;
    b.assign(bytes.data(), 39);
    expect(b, InputRecording::LoadResult::TRUNCATED);
    b.assign(bytes.data(), bytes.size() - 1);
    expect(b, InputRecording::LoadResult::TRUNCATED);
    b.assign(bytes.data(), bytes.size());
    b.pushBack(0);
    expect(b, InputRecording::LoadResult::TRUNCATED);
    b.assign(bytes.data(), bytes.size());
    b[0] ^= 1;
    expect(b, InputRecording::LoadResult::MAGIC);
    b.assign(bytes.data(), bytes.size());
    b[4] = 2;
    expect(b, InputRecording::LoadResult::VERSION);

    // 레코드 칸 망가뜨리기: 첫 레코드는 40 바이트 뒤(type 0, kind 1, button 2, key 4, touchId 8, ... frame 40)
    const size_t r0 = 40;
    size_t keyRec = 0, touchRec = 0, mouseRec = 0, compRec = 0, clipRec = 0;
    for (size_t i = 0; i < rec.records.size(); ++i) {
        const InputRecord& r = rec.records[i];
        if (r.type == InputRecord::Type::EVENT && r.event.kind == InputEvent::Kind::KEY_DOWN && !keyRec) { keyRec = i + 1; }
        if (r.type == InputRecord::Type::EVENT && r.event.kind == InputEvent::Kind::TOUCH_DOWN && !touchRec) { touchRec = i + 1; }
        if (r.type == InputRecord::Type::EVENT && r.event.kind == InputEvent::Kind::MOUSE_DOWN && !mouseRec) { mouseRec = i + 1; }
        if (r.type == InputRecord::Type::COMPOSITION && r.textSize && !compRec) { compRec = i + 1; }
        if (r.type == InputRecord::Type::CLIPBOARD && !clipRec) { clipRec = i + 1; }
    }
    CHECK(keyRec && touchRec && mouseRec && compRec && clipRec);
    auto at = [&](size_t rec1, size_t off) { return r0 + (rec1 - 1) * 44 + off; };
    b.assign(bytes.data(), bytes.size()); b[at(1, 0)] = 4;                       expect(b, InputRecording::LoadResult::RANGE);   // 종류
    b.assign(bytes.data(), bytes.size()); b[at(keyRec, 1)] = 11;                 expect(b, InputRecording::LoadResult::RANGE);   // 사건 종류
    b.assign(bytes.data(), bytes.size()); b[at(keyRec, 4)] = uint8_t(Key::COUNT); b[at(keyRec, 5)] = uint8_t(uint16_t(Key::COUNT) >> 8);
    expect(b, InputRecording::LoadResult::RANGE);                                                                                 // 키
    b.assign(bytes.data(), bytes.size()); b[at(mouseRec, 2)] = uint8_t(MouseButton::COUNT); expect(b, InputRecording::LoadResult::RANGE);
    b.assign(bytes.data(), bytes.size()); b[at(touchRec, 15)] = 0x40;            expect(b, InputRecording::LoadResult::RANGE);   // 터치 번호 2^62
    b.assign(bytes.data(), bytes.size()); b[at(touchRec, 15)] = 0x80;            expect(b, InputRecording::LoadResult::RANGE);   // 음수
    b.assign(bytes.data(), bytes.size()); b[at(compRec, 32)] = 3;                expect(b, InputRecording::LoadResult::RANGE);   // 글자 풀 밖
    b.assign(bytes.data(), bytes.size()); b[at(clipRec, 32)] = 8;                expect(b, InputRecording::LoadResult::RANGE);   // utf8 풀 밖
    b.assign(bytes.data(), bytes.size()); b[at(rec.records.size(), 40)] = uint8_t(FRAMES + 1); expect(b, InputRecording::LoadResult::RANGE);   // 프레임 수 밖
    b.assign(bytes.data(), bytes.size()); b[at(2, 40)] = 0; b[at(1, 40)] = 1;
    CHECK(rec.records[0].frame == 0 && rec.records[1].frame == 0);
    expect(b, InputRecording::LoadResult::RANGE);                                                                                 // 프레임이 거꾸로
    // 경계: 프레임 수와 같은 프레임(마지막 endInputFrame 뒤)은 됨, 글자 풀 끝까지는 됨
    b.assign(bytes.data(), bytes.size()); b[at(rec.records.size(), 40)] = uint8_t(FRAMES);
    CHECK(back.load(b.data(), b.size()) == InputRecording::LoadResult::OK);

    rec.clear();
    CHECK(rec.records.empty() && rec.chars.empty() && rec.utf8.empty() && rec.frameDts.empty() && rec.seed == 0 && rec.width == 0);
}

static void testReplaySame() {
    InputRecording rec;
    uint64_t recHash[FRAMES];
    AppLog recLog;
    recordScript(&rec, recHash, &recLog);
    CHECK(recLog.texts == 4 && recLog.keyDowns == 1 && recLog.keyUps == 1 && std::strcmp(recLog.clip, "os-clip") == 0);

    detail::InputState s;
    g_state = &s;
    AppLog log;
    UniqueTicket t1, t2;
    attachCallbacks(&log, &t1, &t2);
    // 재생 전 상태가 무엇이든 play 가 비움
    detail::inputKey(s, Key::Z, true);
    InputReplay rp;
    CHECK(rp.length() == 0 && rp.time() == 0);
    CHECK(rp.load(rec, &win()) == InputReplay::Result::OK);
    uint64_t total = 0;
    for (int f = 0; f < FRAMES; ++f) { total += DTS[f]; }
    CHECK(rp.length() == total);
    win().blockRealInput(true);
    rp.play();
    bool allSame = true;
    for (int f = 0; f < FRAMES; ++f) {
        pollBegin();
        detail::inputKey(s, Key::Q, true);   // 막힌 실제 입력(섞이지 않음)
        pollEnd(s);
        const uint64_t h = stateHash(true);
        if (h != recHash[f]) { std::printf("  frame %d differs\n", f); allSame = false; }
        appActions(f, false, &log);
        rp.update(DTS[f]);
    }
    CHECK(allSame);
    CHECK(rp.finished());
    CHECK(rp.time() == total);
    CHECK(log.texts == recLog.texts && log.keyDowns == recLog.keyDowns && log.keyUps == recLog.keyUps);
    CHECK(std::strcmp(log.clip, "os-clip") == 0);   // OS 가 아니라 녹화한 답
    win().blockRealInput(false);
    t1.reset();
    t2.reset();
    g_state = nullptr;
}

/// 프레임마다 KeyInput·문자를 이어 붙인 열(차례만 — 어느 프레임인지는 뺌).
static void appendOrder(Array<uint32_t>* out) {
    for (const KeyInput& k : win().frameKeyInputs()) { out->pushBack(uint32_t(k.key) * 4 + k.down * 2 + k.repeat); }
    for (char32_t c : win().frameTextInputs()) { out->pushBack(0x100000u + uint32_t(c)); }
}

static void testReplayOtherDt() {
    InputRecording rec;
    uint64_t recHash[FRAMES];
    AppLog recLog;
    // 녹화 쪽 차례
    Array<uint32_t> want;
    {
        detail::InputState s;
        g_state = &s;
        UniqueTicket t1, t2;
        attachCallbacks(&recLog, &t1, &t2);
        rec.clear();
        win().startInputRecording(&rec);
        g_osClipboard = "os-clip";
        for (int f = 0; f < FRAMES; ++f) {
            pollBegin();
            realInputs(s, f);
            pollEnd(s);
            recHash[f] = stateHash(true);
            appendOrder(&want);
            appActions(f, true, &recLog);
            win().endInputFrame(DTS[f]);
        }
        win().stopInputRecording();
        g_osClipboard = nullptr;
        g_state = nullptr;
    }
    // 고르게 10 ms 로 재생(프레임 나눔은 달라도 차례는 같음), 끝나고 남은 상태도 같음
    detail::InputState s;
    g_state = &s;
    InputReplay rp;
    CHECK(rp.load(rec, &win()) == InputReplay::Result::OK);
    rp.play();
    Array<uint32_t> got;
    int frames = 0;
    while (frames < 1000) {
        pollBegin();
        pollEnd(s);
        appendOrder(&got);
        if (rp.finished() && s.injected.empty()) { break; }
        rp.update(10000000);
        ++frames;
    }
    CHECK(frames > FRAMES);
    bool same = got.size() == want.size();
    for (size_t i = 0; same && i < got.size(); ++i) { same = got[i] == want[i]; }
    CHECK(same);
    (void)recHash;
    g_state = nullptr;
}

static void testSeek() {
    InputRecording rec;
    uint64_t recHash[FRAMES];
    AppLog recLog;
    // 녹화하면서 프레임마다 Now 없는 해시도
    uint64_t held[FRAMES];
    {
        detail::InputState s;
        g_state = &s;
        rec.clear();
        win().startInputRecording(&rec);
        g_osClipboard = "os-clip";
        for (int f = 0; f < FRAMES; ++f) {
            pollBegin();
            realInputs(s, f);
            pollEnd(s);
            recHash[f] = stateHash(true);
            held[f] = stateHash(false);
            appActions(f, true, &recLog);
            win().endInputFrame(DTS[f]);
        }
        win().stopInputRecording();
        g_osClipboard = nullptr;
        g_state = nullptr;
    }
    detail::InputState s;
    g_state = &s;
    int texts = 0;
    UniqueTicket t = win().addTextCallback([&texts](char32_t) { ++texts; });
    InputReplay rp;
    rp.seek(5);                                   // load 전: 아무것도
    CHECK(rp.load(rec, &win()) == InputReplay::Result::OK);
    rp.play();
    pollBegin();
    pollEnd(s);
    // 프레임 f 의 시작 시각으로 가면 프레임 f 까지의 입력이 들어간 상태(그 프레임 pollEvents 뒤와 같은 눌림)
    uint64_t start = 0;
    bool allSame = true, anyNow = false;
    for (int f = 0; f < FRAMES; ++f) {
        win().injectInput(text(U'!'));            // seek 가 버려야 함
        rp.seek(start);
        if (stateHash(false) != held[f]) { std::printf("  seek frame %d differs\n", f); allSame = false; }
        for (size_t k = 0; k < size_t(Key::COUNT); ++k) { anyNow = anyNow || win().isKeyDownNow(Key(k)) || win().isKeyUpNow(Key(k)); }
        anyNow = anyNow || !win().frameKeyInputs().empty() || !win().frameTextInputs().empty() || win().scroll().y != 0.0f;
        start += DTS[f];
    }
    CHECK(allSame);
    CHECK(!anyNow);
    const int before = texts;
    pollBegin();
    pollEnd(s);
    CHECK(texts == before);                       // 버린 '!' 는 안 옴(seek 의 덮어쓰기는 콜백 없음)
    CHECK(texts == 0);
    // seek 뒤 이어 재생: 마지막 프레임 시작에서 마지막 dt 로 가면 끝
    CHECK(!rp.finished());
    rp.update(DTS[FRAMES - 1]);
    CHECK(rp.finished());
    // 길이 너머로 seek: 전부
    rp.seek(~0ull);
    CHECK(rp.time() == rp.length());
    CHECK(stateHash(false) == held[FRAMES - 1]);

    // restoreInputState 직접: 0 개 = 빈 상태, 너무 큰 수 = 전부
    win().restoreInputState(rec, 0);
    detail::InputState empty;
    detail::InputState* keep = g_state;
    g_state = &empty;
    const uint64_t emptyHash = stateHash(true);
    g_state = keep;
    CHECK(stateHash(true) == emptyHash);
    win().restoreInputState(rec, 1000000);
    CHECK(stateHash(false) == held[FRAMES - 1]);
    t.reset();
    g_state = nullptr;
    (void)recHash;
}

static void testReplayEdges() {
    detail::InputState s;
    g_state = &s;
    InputRecording rec;
    InputReplay rp;
    CHECK(rp.load(rec, nullptr) == InputReplay::Result::NO_WINDOW);
    CHECK(rp.length() == 0);
    // 빈 녹화: 길이 1
    CHECK(rp.load(rec, &win()) == InputReplay::Result::OK);
    CHECK(rp.length() == 1);
    CHECK(!rp.finished());
    rp.play();
    CHECK(rp.finished());   // 길이 0 은 play 에서 끝
    rp.update(1);
    CHECK(rp.finished());

    // 프레임이 거꾸로·frameDts 너머: 짓지 못함, 앞의 것도 버림
    InputRecord r;
    r.type = InputRecord::Type::RELEASE_ALL;
    r.frame = 1;
    rec.records.pushBack(r);
    rec.frameDts.pushBack(10);
    CHECK(rp.load(rec, &win()) == InputReplay::Result::OK);
    CHECK(rp.length() == 10);
    r.frame = 0;
    rec.records.pushBack(r);
    CHECK(rp.load(rec, &win()) == InputReplay::Result::TIMELINE);
    CHECK(rp.length() == 0);
    rec.records[1].frame = 2;
    CHECK(rp.load(rec, &win()) == InputReplay::Result::TIMELINE);
    rec.records[1].frame = 1;
    CHECK(rp.load(rec, &win()) == InputReplay::Result::OK);

    // 음수 속도 거절(알림), 2 배 속도는 됨
    const uint32_t alerts = debugAlertCount();
    rp.setSpeed(-TimelinePlayer::SPEED_ONE);
    CHECK(debugAlertCount() == alerts + 1);
    rp.play();
    rp.update(4);
    CHECK(rp.time() == 4);                        // 속도는 그대로 1 배
    rp.setSpeed(2 * TimelinePlayer::SPEED_ONE);
    rp.update(3);
    CHECK(rp.time() == 10 && rp.finished());
    rp.pause();
    rp.seek(2);
    rp.update(5);
    CHECK(rp.time() == 2);
    rp.resume();
    rp.update(1);
    CHECK(rp.time() == 4);

    // 끝 시각(길이)에 놓인 레코드(마지막 endInputFrame 뒤)도 나옴: RELEASE_ALL 이 키를 뗌
    detail::inputKey(s, Key::K, true);
    rp.setSpeed(TimelinePlayer::SPEED_ONE);
    rp.play();                                    // 빈 상태로 덮어씀
    CHECK(!win().isKeyDown(Key::K));
    detail::inputKey(s, Key::K, true);
    rp.update(10);
    pollBegin();
    pollEnd(s);
    CHECK(!win().isKeyDown(Key::K));
    g_state = nullptr;
}

int main() {
    testRecordKinds();
    testSaveLoad();
    testReplaySame();
    testReplayOtherDt();
    testSeek();
    testReplayEdges();
    std::printf("inputreplay: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
