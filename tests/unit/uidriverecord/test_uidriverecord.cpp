// UI 조작의 녹화·재생(UI_DRIVE_RECORD 노드, yr_ui_drive_record.h — spec-66 UD2) CPU 단위 시험. tests/unit/uidriverecord/build.bat 이 MSVC 로 직접 빌드합니다.
//   켠 판: 성분마다 사람 입력 → 남는 줄(합치기·부품·id 없음과 겹침·record="false"·창 옮기기·drive 로 한 것), 녹화 → JSON → 다른 크기·배치에서 재생 →
//          같은 상태, 재생의 기다림·제한 시간·바로 실패·밀림·두 루트와 모달·핸들러 안 멈춤, JSON 의 틀린 꼴과 자리.
//   끈 판(build.bat off): 모두 아무 일도 안 함.
// GPU·창은 가짜입니다(unit/uidrive 와 같은 꼴).

#include "core/yr_gfx.h"
#include "core/yr_shared_ptr.h"
#include "platform/yr_gui.h"
#include "ui/yr_ui_components.h"
#include "ui/yr_ui_document.h"
#include "ui/yr_ui_drive_record.h"
#include "ui/yr_ui_input.h"
#include "ui/yr_ui_registry.h"
#include "ui/yr_ui_root.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace yr {
    void Texture::disposeValue() {}
    void Mesh::disposeValue() {}
    void Sampler::disposeValue() {}
    uint32_t formatBytes(TextureFormat) { return 0; }
    uint32_t formatBlockWidth(TextureFormat) { return 1; }
    uint32_t formatBlockHeight(TextureFormat) { return 1; }
    bool isDepthFormat(TextureFormat) { return false; }
    Texture Graphics::createTexture(const TextureCreationOptions&) { return Texture(); }
    bool Graphics::supportsFormat(TextureFormat, FormatUsage, uint32_t) { return false; }
    uint32_t Texture::width() const { return 0; }
    uint32_t Texture::height() const { return 0; }

#ifndef NDEBUG
    namespace detail {
        bool onGfxTickThread() noexcept { return true; }
        void alertOffTickThread(const char*) {}
    }
#endif

    bool Touch::isPressed() const { return false; }
    bool Touch::isUpNow() const { return false; }
    bool Window::isKeyDown(MouseButton) const { return false; }
    bool Window::isKeyDownNow(MouseButton) const { return false; }
    bool Window::isKeyUpNow(MouseButton) const { return false; }
    ConstRange<char32_t> Window::composingText() const { return {}; }
    ConstRange<char32_t> Window::frameTextInputs() const { return {}; }
    ConstRange<KeyInput> Window::frameKeyInputs() const { return {}; }
    ConstRange<Touch> Window::touches() const { return {}; }
    vec2 Window::cursorPos() const { return vec2{ 0, 0 }; }
    vec2 Window::scroll() const { return vec2{ 0, 0 }; }
    uint32_t Window::composingCursor() const { return 0; }
    void Window::cancelComposition() {}
    void Window::hideSoftKeyboard() {}
    void Window::showSoftKeyboard() {}
    void Window::requestClipboardText(Function<void(const char*, size_t)>) {}
    void Window::setClipboardText(const char*) {}
    void Window::setTextCaret(vec2, vec2) {}
    void Window::setTextContext(const char32_t*, size_t, uint32_t, uint32_t) {}
}

using namespace yr;
using ui::DriveCommand;
using ui::DriveRecorder;
using ui::DriveRecording;
using ui::DriveReplay;
using ui::DriveResult;
using ui::EventType;
using State = ui::DriveReplay::State;
using Load = ui::DriveRecording::LoadResult;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static const uint64_t MS = 1000000;

struct Scene {
    AssetRef<ui::Document> doc = makeShared<ui::Document, true>();
    ui::Root root;
    explicit Scene(const char* text, float size = 400, const ui::Registry& registry = ui::Registry::builtin()) {
        uint32_t line = 0;
        CHECK(uint32_t(ui::Document::parse(text, std::strlen(text), const_cast<ui::Document*>(doc.get()), &line)) == 0);
        root.setTarget(ui::Rect{ 0, 0, size, size });
        CHECK(root.build(doc, registry) == ui::Root::Result::OK);
        root.update();
        root.update();
    }
    template <typename T> T& get(const char* id) {
        T* e = dynamic_cast<T*>(root.find(id));
        if (!e) {
            std::printf("FAIL no element %s\n", id);
            std::_Exit(1);
        }
        return *e;
    }
    void confirm(ui::Element* e) {
        if (!e) {
            ++g_failed;
            std::printf("FAIL confirm: no element\n");
            return;
        }
        root.setFocus(e);
        root.navigate(ui::Navigation::CONFIRM);
        root.update();
    }
    void confirm(const char* id) { confirm(root.find(id)); }
    void type(const char* id, const char32_t* s) {
        root.setFocus(root.find(id));
        for (; *s; ++s) { root.text(*s); }
    }
    vec2 at(ui::Element* e, float x, float y) { return vec2{ e->rect().x + x, e->rect().y + y }; }
};

[[maybe_unused]] static ui::Element* byClass(ui::Element* e, StringView name, int skip = 0) {
    struct Walk {
        StringView name;
        int skip;
        ui::Element* go(ui::Element* at) {
            if (at->hasClass(name) && skip-- == 0) { return at; }
            for (size_t i = 0; i < at->childCount(); ++i) {
                if (ui::Element* f = go(at->child(i))) { return f; }
            }
            return nullptr;
        }
    } walk{ name, skip };
    return walk.go(e);
}

#if YR_UI_DRIVE

static const char DOC[] =
    "<ui><panel layout='column' hit='pass' width='400' height='400'>"
    "<button id='b' width='40' height='10' focusable='true'/><check id='c' width='10' height='10'/>"
    "<slider id='s' width='100' height='10' min='0' max='10' step='1' value='5'/><number id='n' width='50' height='10' min='0' max='100' step='1' value='5'/>"
    "<dropdown id='d' width='50' height='10'><option>a</option><option>b</option><option>c</option></dropdown>"
    "<tabs id='t' width='100' height='30'><panel tab-title='x'/><panel tab-title='y'><button id='in-y' width='5' height='5'/></panel></tabs>"
    "<tree id='r' width='50' height='40'/><menu id='m'/><input id='i' width='50' height='10'/><textarea id='a' width='50' height='20'/>"
    "<window id='w' width='80' height='40' title='q' closable='true' collapsible='true' movable='true'/>"
    "<panel id='modal'><button id='ok' width='10' height='10'/></panel>"
    "</panel></ui>";

/// 같은 id, 다른 차례·크기·배치. b 는 스크롤 밖.
static const char OTHER[] =
    "<ui><panel layout='row' hit='pass'>"
    "<window id='w' width='30' height='20' title='q' closable='true' collapsible='true'/><textarea id='a' width='30' height='10'/><input id='i' width='20' height='5'/>"
    "<menu id='m'/><tree id='r' width='20' height='10'/><tabs id='t' width='30' height='20'><panel tab-title='x'/><panel tab-title='y'><button id='in-y'/></panel></tabs>"
    "<dropdown id='d' width='20' height='5'><option>a</option><option>b</option><option>c</option></dropdown>"
    "<number id='n' width='20' height='5' min='0' max='100' step='1' value='5'/><slider id='s' width='30' height='5' min='0' max='10' step='1' value='5'/>"
    "<check id='c' width='5' height='5'/><scroll width='20' height='10'><panel width='5' height='100'/><button id='b' width='10' height='5'/></scroll>"
    "</panel></ui>";

/// 레코드를 "250 volume number 0.3" 꼴로.
static String line(const ui::DriveRecord& r) {
    static const char* const NAMES[] = { "press", "number", "checked", "select", "text", "submit", "collapsed", "close" };
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%u %s %s", unsigned(r.timeNs / MS), r.id.cStr(), NAMES[uint32_t(r.action)]);
    String out(buf);
    buf[0] = 0;
    if (r.action == ui::DriveAction::SET_NUMBER) { std::snprintf(buf, sizeof(buf), " %g", double(r.number)); }
    else if (r.action == ui::DriveAction::SELECT) { std::snprintf(buf, sizeof(buf), " %u", r.index); }
    else if (r.action == ui::DriveAction::SET_CHECKED || r.action == ui::DriveAction::SET_COLLAPSED) { std::snprintf(buf, sizeof(buf), " %d", r.on ? 1 : 0); }
    out += buf;
    if (r.action == ui::DriveAction::SET_TEXT) {
        out += " ";
        out += r.text.view();
    }
    return out;
}

static bool lines(const DriveRecording& rec, std::initializer_list<const char*> expected) {
    bool same = rec.records.size() == expected.size();
    size_t i = 0;
    for (const char* e : expected) {
        same = same && i < rec.records.size() && line(rec.records[i]) == e;
        ++i;
    }
    if (!same) {
        for (const ui::DriveRecord& r : rec.records) { std::printf("  got [%s]\n", line(r).cStr()); }
    }
    return same;
}

static void addTree(Scene& s) {
    ui::TreeView& t = s.get<ui::TreeView>("r");
    t.addItem(ui::TreeView::NONE, "a");
    t.addItem(ui::TreeView::NONE, "b");
    s.root.update();
}

static void openMenu(Scene& s) {
    Array<String> items;
    for (const char* t : { "x", "y", "z" }) { items.pushBack(String(t)); }
    s.get<ui::ContextMenu>("m").open(vec2{ 5, 5 }, items);
    s.root.update();
}

/// 사람이 성분마다 한 번씩. 한 동작에 10 ms.
static void perform(Scene& s, DriveRecorder& rec) {
    const uint64_t dt = 10 * MS;
    s.confirm("b");
    rec.update(dt);                                             // 10
    s.confirm("c");
    rec.update(dt);                                             // 20
    ui::Element* sl = s.root.find("s");
    s.root.setFocus(sl);
    s.root.navigate(ui::Navigation::RIGHT);                     // 6, 7 은 같은 프레임 → 하나
    s.root.navigate(ui::Navigation::RIGHT);
    rec.update(dt);                                             // 30
    s.root.navigate(ui::Navigation::RIGHT);                     // 다음 프레임 → 하나 더
    rec.update(dt);                                             // 40
    ui::Element* n = s.root.find("n");
    s.root.pointerDown(-1, s.at(n, 5, 5));
    s.root.pointerMove(-1, s.at(n, 25, 5));
    rec.update(dt);                                             // 50
    s.root.pointerMove(-1, s.at(n, 35, 5));
    s.root.pointerUp(-1, s.at(n, 35, 5));
    rec.update(dt);                                             // 60
    s.confirm("d");
    s.confirm(byClass(s.root.top(), "dropdown-item", 2));
    rec.update(dt);                                             // 70
    s.confirm(byClass(s.root.find("t"), "tab", 1));
    s.root.update();
    s.confirm("in-y");
    rec.update(dt);                                             // 80
    ui::Element* tree = s.root.find("r");
    s.root.pointerDown(-1, s.at(tree, 30, 25));
    s.root.pointerUp(-1, s.at(tree, 30, 25));
    rec.update(dt);                                             // 90
    s.type("i", U"\uD55C");
    rec.update(dt);                                             // 100
    s.type("i", U"\"b");
    s.root.key(Key::ENTER, true);
    rec.update(dt);                                             // 110
    s.type("a", U"p");
    s.root.key(Key::ENTER, true);                               // 글 편집기의 Enter 는 줄바꿈
    s.root.text(U'q');
    rec.update(dt);                                             // 120
    s.confirm(byClass(s.root.find("w"), "window-collapse"));
    s.confirm(byClass(s.root.find("w"), "window-close"));
    rec.update(dt);                                             // 130
}

static void testRecord() {
    Scene s(DOC);
    addTree(s);
    DriveRecording out;
    DriveRecorder rec;
    CHECK(rec.add(&s.root, "main") && !rec.add(&s.root, "again"));
    s.confirm("b");   // 시작 전
    CHECK(rec.start(&out) && rec.recording());
    CHECK(!ui::driveEnabled());   // 녹화는 런타임 스위치와 상관없음
    perform(s, rec);
    rec.stop();
    s.confirm("b");   // 멈춘 뒤
    CHECK(!rec.recording() && out.lengthNs == 130 * MS && rec.skipped() == 0);
    const float number = s.get<ui::NumberField>("n").value();
    char num[32];
    std::snprintf(num, sizeof(num), "50 n number %g", double(number));
    CHECK(number > 5);
    CHECK(lines(out, { "0 b press", "10 c checked 1", "20 s number 7", "30 s number 8", num, "60 d select 2", "70 t select 1", "70 in-y press",
        "80 r select 1", "100 i text \uD55C\"b", "100 i submit", "110 a text p\nq", "120 w collapsed 1", "120 w close" }));
    for (const ui::DriveRecord& r : out.records) { CHECK(r.root == "main"); }

    // 왕복: JSON → 다른 크기와 배치 → 같은 상태
    const String json = out.save();
    DriveRecording read;
    CHECK(read.load(json.view()) == Load::OK && read.save() == json.view() && read.records.size() == out.records.size() && read.lengthNs == out.lengthNs);
    for (float size : { 400.0f, 90.0f }) {
        Scene o(OTHER, size);
        addTree(o);
        int clicks = 0, submits = 0, closes = 0, wrong = 0;
        for (const char* id : { "b", "in-y", "i", "w", "s", "n" }) {
            o.root.find(id)->setEventHandler([&](ui::Element& self, const ui::Event& ev) {
                if (ev.target != &self) { return false; }
                clicks += ev.type == EventType::CLICK;
                submits += ev.type == EventType::SUBMIT;
                closes += ev.type == EventType::CLOSE;
                if (ev.type == EventType::CLICK || ev.type == EventType::CHANGE) { wrong += ev.source != ui::EventSource::DRIVE || ev.driveTag != 77; }
                return false;
            });
        }
        ui::setDriveEnabled(true);
        DriveReplay replay;
        replay.add(&o.root, "main");
        CHECK(replay.state() == State::IDLE && replay.play(read, 77) && replay.state() == State::PLAYING && clicks == 0);
        int frames = 0;
        while (replay.state() == State::PLAYING || replay.state() == State::WAITING) {
            replay.update(10 * MS);
            o.root.update();
            if (++frames > 100) { break; }
        }
        ui::setDriveEnabled(false);
        CHECK(replay.state() == State::FINISHED && replay.failedIndex() == 0xFFFFFFFFu && replay.failedResult() == DriveResult::OK);
        CHECK(frames <= 15);   // 탭 안 단추를 한 프레임쯤 기다릴 수 있음
        CHECK(clicks == 2 && submits == 2 && closes == 1 && wrong == 0);
        CHECK(o.get<ui::Check>("c").checked() && o.get<ui::Slider>("s").value() == 8 && o.get<ui::NumberField>("n").value() == number);
        CHECK(o.get<ui::Dropdown>("d").selected() == 2 && o.get<ui::TabGroup>("t").selected() == 1 && o.get<ui::TreeView>("r").selected() == 1);
        CHECK(o.get<ui::TextField>("i").text() == "\uD55C\"b" && o.get<ui::TextArea>("a").text() == "p\nq" && o.get<ui::FloatingWindow>("w").collapsed());
    }
}

/// 사용자 성분: 눌러서 값 하나 올림.
class Gauge : public ui::Element {
public:
    int value = 0;
    void bump() {
        ++value;
        ui::Event ev;
        ev.type = EventType::CHANGE;
        ev.value = float(value);
        emit(ev);
    }
    bool onEvent(const ui::Event& ev) override {
        if (ev.type != EventType::NAVIGATE) { return false; }
        bump();
        return true;
    }
    bool onRecord(const ui::Event& ev, DriveCommand* command) const override {
        if (ev.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::setNumber(float(value));
        return true;
    }
};

static void testRecordRules() {
    ui::Registry registry = ui::Registry::builtin();
    registry.add("gauge", []() -> UniquePtr<ui::Element> { return makeUnique<Gauge>(); });
    Scene s("<ui><panel id='top' layout='column' hit='pass' width='400' height='400'><button id='x'/><button class='anon'/><check class='anon2'/><gauge id='g'/>"
        "<panel record='false'><input id='secret'/><button class='anon3'/></panel><input id='password' record='false'/><input id='i'/><input id='j'/>"
        "<number id='n' width='50' height='10' min='0' max='100' step='1' value='5'/><slider id='s' min='0' max='10' step='1' value='5' value-edit='true'/>"
        "<window id='w' width='80' height='40' title='q' collapsible='true' movable='true' resizable='true'/></panel></ui>", 400, registry);
    DriveRecording out;
    DriveRecorder rec;
    CHECK(rec.add(&s.root, ""));
    CHECK(rec.start(&out));

    // id 로 못 찾는 것은 세고, 가린 것은 세지도 않음
    s.confirm(byClass(s.root.top(), "anon"));
    s.confirm(byClass(s.root.top(), "anon2"));
    CHECK(out.records.empty() && rec.skipped() == 2);
    s.type("secret", U"k");
    s.type("password", U"k");
    s.confirm(byClass(s.root.top(), "anon3"));
    CHECK(out.records.empty() && rec.skipped() == 2);

    // drive 로 한 것은 안 적음
    ui::setDriveEnabled(true);
    CHECK(s.root.drive("x", DriveCommand::press()) == DriveResult::OK);
    ui::setDriveEnabled(false);
    CHECK(out.records.empty());

    // 사용자 성분
    s.confirm("g");
    CHECK(lines(out, { "0 g number 1" }));

    // 글 합치기는 다른 성분·확정에서 끊김
    CHECK(rec.start(&out) && out.records.empty() && rec.skipped() == 0);
    s.type("i", U"ab");
    rec.update(5 * MS);
    s.type("i", U"c");
    s.type("j", U"d");
    s.type("i", U"e");
    CHECK(lines(out, { "5 i text abc", "5 j text d", "5 i text abce" }));

    // 숫자 칸: 끌기 한 번에 하나, 확정 뒤 새 끌기는 새 줄. 직접 입력의 안쪽 칸은 안 셈
    CHECK(rec.start(&out));
    ui::Element* n = s.root.find("n");
    for (int i = 0; i < 2; ++i) {
        s.root.pointerDown(-1, s.at(n, 5, 5));
        s.root.pointerMove(-1, s.at(n, 25, 5));
        s.root.pointerMove(-1, s.at(n, 30, 5));
        s.root.pointerUp(-1, s.at(n, 30, 5));
        rec.update(MS);
    }
    CHECK(out.records.size() == 2 && out.records[0].number > 5 && out.records[1].number > out.records[0].number);
    CHECK(rec.start(&out));
    s.confirm("s");
    if (ui::TextField* f = dynamic_cast<ui::TextField*>(s.root.focus())) { f->setText(""); }
    s.root.text(U'3');
    s.root.key(Key::ENTER, true);
    CHECK(lines(out, { "0 s number 3" }) && rec.skipped() == 0);

    // 창 옮기기의 CHANGE 는 안 적음
    CHECK(rec.start(&out));
    int moves = 0;
    s.root.find("w")->setEventHandler([&](ui::Element& self, const ui::Event& ev) {
        moves += ev.type == EventType::CHANGE && ev.target == &self;
        return false;
    });
    ui::FloatingWindow& w = s.get<ui::FloatingWindow>("w");
    ui::Element* bar = byClass(&w, "window-bar");
    bar->setProperty("height", "10");
    s.root.update();
    s.root.pointerDown(-1, s.at(bar, 20, 5));
    s.root.pointerMove(-1, s.at(bar, 40, 25));
    s.root.pointerUp(-1, s.at(bar, 40, 25));
    CHECK(moves == 1 && out.records.empty());
    s.root.update();
    s.confirm(byClass(&w, "window-collapse"));
    CHECK(moves == 2 && lines(out, { "0 w collapsed 1" }));

    // 핸들러보다 먼저 적힘, 핸들러 안에서 멈춰도 됨
    CHECK(rec.start(&out));
    size_t seen = 0;
    s.root.find("x")->setEventHandler([&](ui::Element&, const ui::Event& ev) {
        if (ev.type == EventType::CLICK) {
            seen = out.records.size();
            rec.stop();
        }
        return false;
    });
    s.confirm("x");
    CHECK(seen == 1 && !rec.recording());

    // 겹친 id: 앞 것만
    Scene dup("<ui><panel hit='pass'><button id='x' class='first'/><button id='x' class='second'/></panel></ui>");
    DriveRecorder rec2;
    CHECK(!rec2.start(nullptr) && rec2.add(&dup.root, "d") && rec2.start(&out));
    dup.confirm(byClass(dup.root.top(), "second"));
    CHECK(rec2.skipped() == 1 && out.records.empty());
    dup.confirm(byClass(dup.root.top(), "first"));
    CHECK(out.records.size() == 1);

    // 이름 겹침·떼기·수명(루트 먼저, 녹화기 먼저)
    CHECK(!rec2.add(&s.root, "z") && !rec2.add(nullptr, "z"));
    {
        Scene gone("<ui><button id='q'/></ui>");
        CHECK(!rec2.add(&gone.root, "d") && rec2.add(&gone.root, "gone"));
    }
    CHECK(rec2.start(&out));
    dup.confirm("x");
    CHECK(out.records.size() == 1);
    rec2.remove(&dup.root);
    dup.confirm("x");
    CHECK(out.records.size() == 1);
    {
        DriveRecorder shortLived;
        CHECK(shortLived.add(&dup.root, "d"));
    }
    dup.confirm("x");
    CHECK(rec2.add(&dup.root, "d"));
}

static DriveRecording script(const char* text) {
    DriveRecording rec;
    size_t at = 0;
    const Load r = rec.load(text, &at);
    if (r != Load::OK) { std::printf("  script load %u at %zu\n", unsigned(r), at); }
    CHECK(r == Load::OK);
    return rec;
}

static void testReplay() {
    ui::setDriveEnabled(true);
    Scene s(DOC), top(DOC);
    String log;
    const auto watch = [&log](Scene& scene, const char* id, const char* name) {
        scene.root.find(id)->setEventHandler([&log, name](ui::Element& self, const ui::Event& ev) {
            if (ev.target == &self && (ev.type == EventType::CLICK || ev.type == EventType::CHANGE)) { log += name; }
            return false;
        });
    };
    watch(s, "b", "b");
    watch(s, "c", "c");
    watch(top, "b", "B");
    watch(top, "ok", "K");
    const DriveRecording two = script("{\"yermUiDrive\":1,\"length\":50,\"records\":["
        "{\"t\":10,\"root\":\"m\",\"id\":\"b\",\"do\":\"press\"}, // comment\n {\"t\":30,\"root\":\"m\",\"id\":\"c\",\"do\":\"checked\",\"value\":true}]}");

    // 시각: update 는 지금까지의 것을 하고 나서 나아감
    DriveReplay r;
    r.add(&s.root, "m");
    CHECK(r.play(two));
    r.update(10 * MS);
    CHECK(log.empty());
    r.update(10 * MS);   // 시각 10 의 것
    CHECK(log == "b" && r.index() == 1);
    r.update(10 * MS);   // 20
    CHECK(log == "b");
    r.update(10 * MS);   // 30
    CHECK(log == "bc" && r.state() == State::PLAYING);
    r.update(10 * MS);
    CHECK(r.state() == State::FINISHED);
    r.update(10 * MS);
    CHECK(log == "bc");
    // 큰 dt: 밀린 것을 한 번에 차례로
    s.get<ui::Check>("c").setChecked(false);
    log.clear();
    r.play(two);
    r.update(100 * MS);
    r.update(0);
    CHECK(log == "bc" && r.state() == State::FINISHED);

    // 기다림: 숨은 동안 시각이 멈추고 뒤도 밀림
    s.get<ui::Check>("c").setChecked(false);
    log.clear();
    s.root.find("b")->setProperty("visible", "false");
    r.play(two);
    for (int i = 0; i < 6; ++i) { r.update(10 * MS); }
    CHECK(log.empty() && r.state() == State::WAITING && r.index() == 0);
    s.root.find("b")->setProperty("visible", "true");
    r.update(10 * MS);
    CHECK(log == "b" && r.state() == State::PLAYING);
    r.update(10 * MS);
    CHECK(log == "b");
    r.update(10 * MS);
    CHECK(log == "bc");

    // 제한 시간
    s.root.find("b")->setProperty("enabled", "false");
    r.setTimeout(30 * MS);
    r.play(two);
    int updates = 0;
    while (r.state() != State::FAILED && updates < 100) {
        r.update(10 * MS);
        ++updates;
    }
    CHECK(updates == 5 && r.failedIndex() == 0 && r.failedResult() == DriveResult::DISABLED);
    r.setTimeout(0);
    r.play(two);
    r.update(10 * MS);
    r.update(10 * MS);
    CHECK(r.state() == State::FAILED && r.failedResult() == DriveResult::DISABLED);
    s.root.find("b")->setProperty("enabled", "true");
    r.setTimeout(5000 * MS);

    // 바로 실패
    struct Case { const char* text; DriveResult result; };
    const Case cases[] = {
        { "{\"yermUiDrive\":1,\"records\":[{\"t\":0,\"root\":\"m\",\"id\":\"b\",\"do\":\"submit\"}]}", DriveResult::UNSUPPORTED },
        { "{\"yermUiDrive\":1,\"records\":[{\"t\":0,\"root\":\"m\",\"id\":\"d\",\"do\":\"select\",\"value\":9}]}", DriveResult::BAD_VALUE },
    };
    for (const Case& c : cases) {
        const DriveRecording rec = script(c.text);
        r.play(rec);
        r.update(MS);
        CHECK(r.state() == State::FAILED && r.failedIndex() == 0 && r.failedResult() == c.result);
    }
    ui::setDriveEnabled(false);
    r.play(two);
    r.update(10 * MS);
    r.update(10 * MS);
    CHECK(r.state() == State::FAILED && r.failedResult() == DriveResult::TURNED_OFF);
    ui::setDriveEnabled(true);

    // 두 루트와 모달: Input 을 주면 위 루트의 모달에 막혀 기다림. Input 에 없는 루트는 바로
    const DriveRecording both = script("{\"yermUiDrive\":1,\"records\":["
        "{\"t\":0,\"root\":\"top\",\"id\":\"ok\",\"do\":\"press\"},{\"t\":0,\"root\":\"m\",\"id\":\"b\",\"do\":\"press\"},{\"t\":0,\"root\":\"top\",\"id\":\"b\",\"do\":\"press\"}]}");
    ui::Input input;
    input.add(&s.root);
    input.add(&top.root);
    top.root.pushLayer(top.root.find("modal"), true);
    r.setInput(&input);
    r.add(&top.root, "top");
    log.clear();
    r.play(both);
    r.update(MS);
    CHECK(log == "K" && r.state() == State::WAITING && r.index() == 1);
    top.root.popLayer(top.root.find("modal"));
    r.update(MS);
    CHECK(log == "KbB" && r.state() == State::FINISHED);
    input.remove(&s.root);
    log.clear();
    r.play(both);
    r.update(MS);
    CHECK(log == "KbB");
    // 뗀 루트는 기다림, 다시 이으면 됨
    r.remove(&s.root);
    log.clear();
    r.play(both);
    r.update(MS);
    CHECK(log == "K" && r.state() == State::WAITING);
    r.add(&s.root, "m");
    r.update(MS);
    CHECK(log == "KbB");

    // 핸들러 안: 멈춤 / 다시 시작 / update 겹침 / 재생 중인 루트를 조작
    int presses = 0;
    DriveResult inner = DriveResult::OK;
    s.root.find("b")->setEventHandler([&](ui::Element&, const ui::Event& ev) {
        if (ev.type != EventType::CLICK) { return false; }
        inner = s.root.drive("c", DriveCommand::press());
        r.update(1000 * MS);
        if (++presses == 1) { r.stop(); }
        else if (presses == 2) { r.play(two); }
        return true;
    });
    r.play(two);
    r.update(10 * MS);
    r.update(10 * MS);
    CHECK(presses == 1 && r.state() == State::IDLE && inner == DriveResult::BUSY);
    r.update(10 * MS);
    CHECK(presses == 1);
    r.play(two);
    r.update(10 * MS);
    r.update(10 * MS);
    CHECK(presses == 2 && r.state() == State::PLAYING && r.index() == 0);
    r.update(10 * MS);
    r.update(10 * MS);
    CHECK(presses == 3 && r.index() == 1);

    // 메뉴: 앱이 열어 줄 때까지 기다림
    const DriveRecording menu = script("{\"yermUiDrive\":1,\"records\":[{\"t\":0,\"root\":\"m\",\"id\":\"m\",\"do\":\"select\",\"value\":1}]}");
    r.play(menu);
    r.update(MS);
    CHECK(r.state() == State::WAITING);
    openMenu(s);
    r.update(MS);
    CHECK(r.state() == State::FINISHED && !s.get<ui::ContextMenu>("m").isOpen());
    // 빈 녹화
    DriveRecording empty;
    r.play(empty);
    r.update(MS);
    CHECK(r.state() == State::FINISHED);
    ui::setDriveEnabled(false);
}

static void testJson() {
    DriveRecording rec = script("{\"yermUiDrive\":1,\"length\":1,\"records\":[{\"t\":1.5,\"id\":\"s\",\"do\":\"number\",\"value\":0.3,\"note\":\"ignored\"},"
        "{\"t\":16.666667,\"id\":\"w\",\"do\":\"collapsed\",\"value\":false},{\"t\":20,\"id\":\"i\",\"do\":\"text\",\"value\":\"a\\n\\u0000b\"}]}");
    CHECK(rec.records.size() == 3 && rec.records[0].timeNs == 1500000 && rec.records[0].number == 0.3f && rec.records[0].root.empty());
    CHECK(rec.records[1].timeNs == 16666667 && !rec.records[1].on && rec.records[2].text.size() == 4 && rec.lengthNs == 20 * MS);
    const String text = rec.save();
    CHECK(std::strstr(text.cStr(), "\"value\":0.3}") != nullptr && std::strstr(text.cStr(), "\"t\":16.666667,") != nullptr && std::strstr(text.cStr(), "\"root\"") == nullptr);
    DriveRecording again;
    CHECK(again.load(text.view()) == Load::OK && again.save() == text.view() && again.records[1].timeNs == 16666667 && again.records[2].text.size() == 4);

    // 틀린 꼴: 까닭·자리, 내용은 그대로
#define R(...) "{\"yermUiDrive\":1,\"records\":[{\"t\":5,\"id\":\"ok\",\"do\":\"press\"}," __VA_ARGS__ "]}"
    struct Case { const char* text; Load result; size_t at; };
    const Case cases[] = {
        { "", Load::SYNTAX, 0 },
        { "{\"yermUiDrive\":1,", Load::SYNTAX, 0 },
        { "[]", Load::FORMAT, 0 },
        { "{\"records\":[]}", Load::FORMAT, 0 },
        { "{\"yermUiDrive\":2,\"records\":[]}", Load::FORMAT, 0 },
        { "{\"yermUiDrive\":1}", Load::FORMAT, 0 },
        { "{\"yermUiDrive\":1,\"length\":-1,\"records\":[]}", Load::FORMAT, 0 },
        { R("7"), Load::RECORD, 1 },
        { R("{\"t\":4,\"id\":\"b\",\"do\":\"press\"}"), Load::RECORD, 1 },
        { R("{\"id\":\"b\",\"do\":\"press\"}"), Load::RECORD, 1 },
        { R("{\"t\":1e300,\"id\":\"b\",\"do\":\"press\"}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"do\":\"press\"}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"push\"}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"root\":3,\"do\":\"press\"}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"number\"}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"number\",\"value\":\"3\"}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"number\",\"value\":1e300}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"select\",\"value\":-1}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"select\",\"value\":4294967296}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"checked\",\"value\":1}"), Load::RECORD, 1 },
        { R("{\"t\":6,\"id\":\"b\",\"do\":\"text\",\"value\":1}"), Load::RECORD, 1 },
    };
#undef R
    for (const Case& c : cases) {
        size_t at = 0;
        const Load got = again.load(c.text, &at);
        if (got != c.result) { std::printf("  %s -> %u\n", c.text, unsigned(got)); }
        CHECK(got == c.result && (c.result != Load::RECORD || at == c.at));
    }
    CHECK(again.save() == text.view());
    again.clear();
    CHECK(again.records.empty() && again.lengthNs == 0 && again.load(again.save().view()) == Load::OK);
}

int main() {
#if defined(EXPECT_BUILT)
    CHECK(EXPECT_BUILT == 1);
#endif
    testRecord();
    testRecordRules();
    testReplay();
    testJson();
    std::printf("uidriverecord: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

#else

int main() {
    Scene s("<ui><button id='b'/></ui>");
    DriveRecording rec;
    DriveRecorder recorder;
    DriveReplay replay;
    CHECK(!recorder.add(&s.root, "m") && !recorder.start(&rec) && !recorder.recording());
    recorder.update(MS);
    s.confirm("b");
    recorder.stop();
    recorder.remove(&s.root);
    CHECK(rec.records.empty() && rec.save().empty() && rec.load("{\"yermUiDrive\":1,\"records\":[]}") == Load::NOT_BUILT);
    ui::setDriveEnabled(true);
    replay.add(&s.root, "m");
    CHECK(!replay.play(rec) && replay.state() == State::IDLE);
    replay.update(MS);
    replay.stop();
    CHECK(replay.state() == State::IDLE);
    std::printf("uidriverecord(off): %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

#endif
