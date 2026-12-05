// 입력 ↔ 행동 트리(spec-42 IG-2: src/platform/yr_input_record.cpp InputScriptBuilder, src/scene/yr_input_behavior.h·.cpp InputScriptLeaf·
// InputBoard) CPU 단위 시험. tests/unit/inputbehavior/build.bat 이 MSVC 로 직접 빌드합니다. Updator::update 로 BT 를 몰고, 창 없이 입력 상태 칸
// 하나를 detail::inputState 로 내주며 pollEvents 의 순서(beginInputFrame → applyInjected)를 손으로 밟습니다.
//   빌더: 프레임 번호·dt, wait(0), 거절(모르는 kind·touchId 범위), tap·click·text 꼴, composition 커서 자름, build 가 앞 내용 버림·빌더 비움,
//         build(nullptr)·text(nullptr).
//   잎: 첫 tick 에 play(창 상태 덮어씀, 0 의 몫), 이후 dt 만큼, 끝에 SUCCESS → 다음 잎(뗀 뒤 안 넣음), 감시 중단·엔티티 죽음에 모두 떼기,
//       창 없음·짓기 실패는 FAILURE 이고 아무것도 안 넣음.
//   InputBoard: 바뀐 것만, 커서 첫 apply, 탭 기준·늘 때 한 번·줄면 없음, unbindAll·소멸·이동 대입이 누른 것만 뗌, 이동한 쪽은 안 뗌, 창 없으면 아무것도.

#include "../../../src/platform/yr_gui_internal.h"
#include "../../../src/platform/yr_input_record.h"
#include "yr_input_behavior.h"   // /I 로 찾음(돌연변이 때 IB_INC 의 사본이 먼저)
#include "../../../src/core/yr_update.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---- 창 없이 입력 상태 칸 하나(주 창) ----------------------------------------------------------------
static detail::InputState g_stateStore;
static detail::InputState* g_state = &g_stateStore;
static bool g_valid = true;
static void* g_fakeHandle = &g_fakeHandle;
detail::InputState* detail::inputState(const Window&) { return g_state; }
void Window::getSize(int* width, int* height) const { *width = 640; *height = 360; }
Window& Window::getMainWindow() { return *reinterpret_cast<Window*>(&g_fakeHandle); }
bool Window::isValid() const { return g_valid; }
static Window& win() { return Window::getMainWindow(); }

/// pollEvents 한 번(실제 입력 없음).
static void poll() {
    detail::beginInputFrame();
    detail::applyInjected(*g_state);
}
static size_t pending() { return g_state->injected.size(); }
static void frame(int ms) { Updator::update(Duration::ms(ms)); }
static const uint64_t MS = 1000000ull;

static InputEvent keyEvent(InputEvent::Kind k, Key which) { InputEvent e; e.kind = k; e.key = which; return e; }

static bool eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static const char* activeName(const BehaviorAgent& a) {
    return a.activeLeaf() == BehaviorTree::NONE ? "" : a.tree()->name(a.activeLeaf());
}

// ---------------------------------------------------------------- 빌더

static void testBuilder() {
    InputScriptBuilder b;
    b.wait(0);                                     // 아무것도
    b.tap(Key::A);                                 // 프레임 0: 누름·뗌
    b.wait(10 * MS);
    b.click(vec2(5, 6), MouseButton::RIGHT);       // 프레임 1: 커서·누름·뗌
    const char32_t hi[2] = { U'h', U'i' };
    b.text(hi, 2);                                 // 프레임 1: TEXT 둘
    b.text(nullptr, 3);                            // 아무것도
    InputEvent bad;
    bad.kind = InputEvent::Kind::TOUCH_DOWN;
    bad.touchId = int64_t(1) << 62;
    b.input(bad);                                  // 거절(범위 밖)
    bad.touchId = -1;
    b.input(bad);                                  // 거절(음수)
    bad.kind = InputEvent::Kind(200);
    b.input(bad);                                  // 거절(모르는 kind)
    InputEvent t;
    t.kind = InputEvent::Kind::TOUCH_DOWN;
    t.touchId = (int64_t(1) << 62) - 1;
    t.pos = vec2(1, 2);
    b.input(t);                                    // 받음(경계)
    b.wait(7 * MS);
    const char32_t ga[1] = { U'가' };
    b.composition(ga, 1, 5);                       // 프레임 2: 커서 1 로 자름
    b.clipboard("xy", 2);
    b.clipboard(nullptr, 4);                       // 빈 글
    b.releaseAll();

    InputRecording rec;
    rec.width = 9;
    rec.seed = 77;
    rec.chars.pushBack(U'z');
    b.build(nullptr);                              // 아무것도(빌더 그대로)
    b.build(&rec);
    CHECK(rec.width == 0 && rec.height == 0 && rec.seed == 0);
    CHECK(rec.records.size() == 12);
    CHECK(rec.frameDts.size() == 2 && rec.frameDts[0] == 10 * MS && rec.frameDts[1] == 7 * MS);
    if (rec.records.size() == 12) {
        const uint32_t frames[12] = { 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2 };
        for (uint32_t i = 0; i < 12; ++i) { CHECK(rec.records[i].frame == frames[i]); }
        const InputRecord* r = rec.records.data();
        CHECK(r[0].type == InputRecord::Type::EVENT && r[0].event.kind == InputEvent::Kind::KEY_DOWN && r[0].event.key == Key::A);
        CHECK(r[1].event.kind == InputEvent::Kind::KEY_UP && r[1].event.key == Key::A);
        CHECK(r[2].event.kind == InputEvent::Kind::CURSOR && r[2].event.pos.x == 5.0f && r[2].event.pos.y == 6.0f);
        CHECK(r[3].event.kind == InputEvent::Kind::MOUSE_DOWN && r[3].event.button == MouseButton::RIGHT);
        CHECK(r[4].event.kind == InputEvent::Kind::MOUSE_UP && r[4].event.button == MouseButton::RIGHT);
        CHECK(r[5].event.kind == InputEvent::Kind::TEXT && r[5].event.codepoint == U'h');
        CHECK(r[6].event.kind == InputEvent::Kind::TEXT && r[6].event.codepoint == U'i');
        CHECK(r[7].event.kind == InputEvent::Kind::TOUCH_DOWN && r[7].event.touchId == (int64_t(1) << 62) - 1);
        CHECK(r[8].type == InputRecord::Type::COMPOSITION && r[8].textStart == 0 && r[8].textSize == 1 && r[8].cursor == 1);
        CHECK(r[9].type == InputRecord::Type::CLIPBOARD && r[9].textStart == 0 && r[9].textSize == 2);
        CHECK(r[10].type == InputRecord::Type::CLIPBOARD && r[10].textStart == 2 && r[10].textSize == 0);
        CHECK(r[11].type == InputRecord::Type::RELEASE_ALL);
    }
    CHECK(rec.chars.size() == 1 && rec.chars[0] == U'가');
    CHECK(rec.utf8.size() == 2 && rec.utf8[0] == 'x' && rec.utf8[1] == 'y');

    // 저장 → 읽기로 녹화와 같은 꼴임을 봄(범위 검사 통과)
    Array<uint8_t> bytes;
    rec.save(&bytes);
    InputRecording back;
    CHECK(back.load(bytes.data(), bytes.size()) == InputRecording::LoadResult::OK);
    CHECK(back.records.size() == 12);

    // 빌더는 비었음
    InputRecording again;
    again.frameDts.pushBack(1);
    b.build(&again);
    CHECK(again.records.empty() && again.frameDts.empty() && again.chars.empty() && again.utf8.empty());
}

// ---------------------------------------------------------------- 각본 재생 잎

/// 0: 탭 SPACE, 20 ms: W 누름, 40 ms: W 뗌(길이 40 ms).
static InputRecording g_walk;
/// 길이 0: 탭 E 만.
static InputRecording g_instant;
/// 프레임 번호가 프레임 수를 넘음 → load TIMELINE.
static InputRecording g_broken;

struct Walk : InputScriptLeaf<&g_walk> {};
struct Instant : InputScriptLeaf<&g_instant> {};
struct Broken : InputScriptLeaf<&g_broken> {};
struct Idle {
    BehaviorStatus tick(uint64_t, const Entity&) { return BehaviorStatus::RUNNING; }
};

static BlackboardSlot<bool> g_stop;
static bool stopSet(const Entity&, const Blackboard& b) { return b.get(g_stop); }

static void buildScripts() {
    InputScriptBuilder b;
    b.tap(Key::SPACE);
    b.wait(20 * MS);
    b.input(keyEvent(InputEvent::Kind::KEY_DOWN, Key::W));
    b.wait(20 * MS);
    b.input(keyEvent(InputEvent::Kind::KEY_UP, Key::W));
    b.build(&g_walk);
    b.tap(Key::E);
    b.build(&g_instant);
    b.tap(Key::E);
    b.build(&g_broken);
    g_broken.records[0].frame = 3;
}

/// 순차{ script, idle }. W 가 눌린 채로 끝까지 가서 SUCCESS.
static void testLeafSuccess() {
    BehaviorTreeBuilder b;
    b.sequence();
    b.leaf<Walk>("walk");
    b.leaf<Idle>("idle");
    b.end();
    BehaviorTree tree;
    CHECK(b.build(&tree));

    // 시작 전 Q 를 누른 채 → play 가 창 상태를 빈 것으로 덮음
    win().injectInput(keyEvent(InputEvent::Kind::KEY_DOWN, Key::Q));
    poll();
    CHECK(win().isKeyDown(Key::Q));

    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    CHECK(eq(activeName(*agent), "walk") && pending() == 0);   // onEnter 없음 — 첫 tick 에 지음

    frame(10);   // tick 1: play(0 의 몫 = 탭 SPACE)
    CHECK(!win().isKeyDown(Key::Q));
    CHECK(pending() == 2);
    poll();
    CHECK(win().frameKeyInputs().size() == 2 && !win().isKeyDown(Key::SPACE));
    frame(10);   // t = 10
    CHECK(pending() == 0);
    poll();
    frame(10);   // t = 20: W 누름
    poll();
    CHECK(win().isKeyDown(Key::W) && win().isKeyDownNow(Key::W));
    frame(10);   // t = 30
    poll();
    CHECK(win().isKeyDown(Key::W) && eq(activeName(*agent), "walk"));
    frame(10);   // t = 40: W 뗌, 끝 → SUCCESS → idle
    CHECK(eq(activeName(*agent), "idle") && agent->lastTransition().status == BehaviorStatus::SUCCESS);
    CHECK(pending() == 1);   // 마지막 몫만(모두 떼기 없음)
    poll();
    CHECK(!win().isKeyDown(Key::W) && win().isKeyUpNow(Key::W));
    frame(10);
    CHECK(pending() == 0);
    poll();

    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
    CHECK(pending() == 0);
}

/// 길이 0 각본: 첫 tick 에 SUCCESS.
static void testLeafInstant() {
    BehaviorTreeBuilder b;
    b.sequence();
    b.leaf<Instant>("instant");
    b.leaf<Idle>("idle");
    b.end();
    BehaviorTree tree;
    CHECK(b.build(&tree));
    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    frame(5);
    CHECK(eq(activeName(*agent), "idle") && agent->lastTransition().status == BehaviorStatus::SUCCESS);
    CHECK(pending() == 2);
    poll();
    CHECK(win().frameKeyInputs().size() == 2);
    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
}

/// 선택{ 순차{ 조건(stop, 감시), idle "react" }, walk }. W 를 누른 채 중단 → 모두 떼기.
static void testLeafAbort(bool byDeath) {
    BehaviorTreeBuilder b;
    g_stop = b.slot<bool>("stop");
    b.selector();
    b.sequence();
    b.condition(&stopSet, "stop?", g_stop);
    b.leaf<Idle>("react");
    b.end();
    b.leaf<Walk>("walk");
    b.end();
    BehaviorTree tree;
    CHECK(b.build(&tree));

    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    CHECK(eq(activeName(*agent), "walk"));
    for (int i = 0; i < 3; ++i) { frame(10); poll(); }   // t = 20: W 누름
    CHECK(win().isKeyDown(Key::W));

    if (byDeath) {
        e.destroy();
        for (int i = 0; i < 3; ++i) { frame(1); }
    } else {
        agent->blackboard().set(g_stop, true);
        frame(10);
        CHECK(eq(activeName(*agent), "react") && agent->lastTransition().status == BehaviorStatus::ABORTED);
    }
    poll();
    CHECK(!win().isKeyDown(Key::W) && win().isKeyUpNow(Key::W));
    for (int i = 0; i < 3; ++i) { frame(10); }   // 각본의 W 뗌(t = 40)은 나오지 않음
    CHECK(pending() == 0);
    poll();
    if (!byDeath) {
        e.destroy();
        for (int i = 0; i < 3; ++i) { frame(1); }
    }
    CHECK(pending() == 0);
}

/// 창 없음·짓기 실패: FAILURE, 아무것도 안 넣음(떼일 때 모두 떼기도 없음).
static void testLeafFailure() {
    for (int which = 0; which < 2; ++which) {
        BehaviorTreeBuilder b;
        b.selector();
        if (which == 0) { b.leaf<Walk>("script"); }
        else { b.leaf<Broken>("script"); }
        b.leaf<Idle>("idle");
        b.end();
        BehaviorTree tree;
        CHECK(b.build(&tree));

        win().injectInput(keyEvent(InputEvent::Kind::KEY_DOWN, Key::Q));
        poll();
        if (which == 0) { g_valid = false; }
        Entity e;
        auto agent = e.addComponent<BehaviorAgent>();
        agent->start(e, &tree);
        frame(10);
        g_valid = true;
        CHECK(eq(activeName(*agent), "idle") && agent->lastTransition().status == BehaviorStatus::FAILURE);
        CHECK(pending() == 0);
        poll();
        CHECK(win().isKeyDown(Key::Q));   // 창 상태도 덮지 않음
        win().injectInput(keyEvent(InputEvent::Kind::KEY_UP, Key::Q));
        poll();
        e.destroy();
        for (int i = 0; i < 3; ++i) { frame(1); }
    }
}

// ---------------------------------------------------------------- InputBoard

static void testBoard() {
    BehaviorTreeBuilder b;
    BlackboardSlot<bool> fire = b.slot<bool>("fire");
    BlackboardSlot<bool> aim = b.slot<bool>("aim");
    BlackboardSlot<float> x = b.slot<float>("x");
    BlackboardSlot<float> y = b.slot<float>("y");
    BlackboardSlot<int32_t> jumps = b.slot<int32_t>("jumps");
    b.leaf<Idle>("idle");
    BehaviorTree tree;
    CHECK(b.build(&tree));
    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    Blackboard& bb = agent->blackboard();

    {
        InputBoard board;
        board.bindKey(fire, Key::SPACE);
        board.bindButton(aim, MouseButton::RIGHT);
        board.bindCursor(x, y);
        board.bindTap(jumps, Key::W);
        bb.set(x, 3.0f);
        bb.set(y, 4.0f);
        bb.set(jumps, 5);
        board.apply(bb);                 // 커서만(누름 false 그대로, 탭은 기준 5)
        CHECK(pending() == 1);
        poll();
        CHECK(win().cursorPos().x == 3.0f && win().cursorPos().y == 4.0f && win().frameKeyInputs().empty());
        board.apply(bb);                 // 바뀐 것 없음
        CHECK(pending() == 0);

        bb.set(fire, true);
        bb.set(aim, true);
        board.apply(bb);
        CHECK(pending() == 2);
        poll();
        CHECK(win().isKeyDown(Key::SPACE) && win().isKeyDown(MouseButton::RIGHT));
        board.apply(bb);
        CHECK(pending() == 0);

        bb.set(jumps, 7);                // +2 라도 탭 한 번
        board.apply(bb);
        CHECK(pending() == 2);
        poll();
        CHECK(win().frameKeyInputs().size() == 2 && !win().isKeyDown(Key::W));
        bb.set(jumps, 6);                // 줄면 없음(기준은 6 으로)
        board.apply(bb);
        CHECK(pending() == 0);
        bb.set(jumps, 7);
        board.apply(bb);
        CHECK(pending() == 2);
        poll();

        bb.set(x, 8.0f);
        board.apply(bb);
        CHECK(pending() == 1);
        poll();
        CHECK(win().cursorPos().x == 8.0f && win().cursorPos().y == 4.0f);

        bb.set(aim, false);
        board.apply(bb);
        CHECK(pending() == 1);
        poll();
        CHECK(win().isKeyDown(Key::SPACE) && !win().isKeyDown(MouseButton::RIGHT));

        // 창 없으면 아무것도(눌림 기억도 그대로 — 창이 돌아오면 그때 넣음)
        g_valid = false;
        bb.set(fire, false);
        board.apply(bb);
        g_valid = true;
        CHECK(pending() == 0);
        board.apply(bb);
        CHECK(pending() == 1);
        poll();
        CHECK(!win().isKeyDown(Key::SPACE));
        bb.set(fire, true);
        board.apply(bb);
        poll();
        CHECK(win().isKeyDown(Key::SPACE));

        board.unbindAll();               // 누른 SPACE 만 뗌
        CHECK(pending() == 1);
        poll();
        CHECK(!win().isKeyDown(Key::SPACE));
        bb.set(fire, false);
        bb.set(jumps, 20);
        board.apply(bb);                 // 묶기 없음
        CHECK(pending() == 0);
    }
    CHECK(pending() == 0);               // 소멸: 누른 것 없음

    {
        InputBoard zero;                 // 첫 apply 는 (0, 0) 이라도 커서를 넣음
        zero.bindCursor(x, y);
        bb.set(x, 0.0f);
        bb.set(y, 0.0f);
        zero.apply(bb);
        CHECK(pending() == 1);
        poll();
        CHECK(win().cursorPos().x == 0.0f && win().cursorPos().y == 0.0f);
    }

    bb.set(fire, true);
    bb.set(aim, true);
    {
        InputBoard a;
        a.bindKey(fire, Key::SPACE);
        a.apply(bb);
        poll();
        CHECK(win().isKeyDown(Key::SPACE));
        {
            InputBoard moved(static_cast<InputBoard&&>(a));
            CHECK(pending() == 0);
            InputBoard c;
            c.bindButton(aim, MouseButton::LEFT);
            c.apply(bb);
            poll();
            CHECK(win().isKeyDown(MouseButton::LEFT));
            c = static_cast<InputBoard&&>(moved);   // c 가 누른 LEFT 를 뗌, SPACE 는 c 로
            CHECK(pending() == 1);
            poll();
            CHECK(!win().isKeyDown(MouseButton::LEFT) && win().isKeyDown(Key::SPACE));
        }                                        // c 소멸: SPACE 뗌, moved 는 빔
        CHECK(pending() == 1);
        poll();
        CHECK(!win().isKeyDown(Key::SPACE));
        a.apply(bb);                             // 옮겨 간 쪽은 묶기 없음
        CHECK(pending() == 0);
    }
    CHECK(pending() == 0);

    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
}

int main() {
    poll();
    testBuilder();
    buildScripts();
    testLeafSuccess();
    testLeafInstant();
    testLeafAbort(false);
    testLeafAbort(true);
    testLeafFailure();
    testBoard();
    std::printf("%d/%d checks passed\n", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
