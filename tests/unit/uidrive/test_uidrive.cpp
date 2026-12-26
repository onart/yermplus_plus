// UI 를 위치 없이 조작하기(UI_DRIVE 노드, yr_ui_drive.h — spec-66 UD1) CPU 단위 시험. tests/unit/uidrive/build.bat 이 MSVC 로 직접 빌드합니다.
//   켠 판: 까닭 값마다 하나씩(canDrive 가 같은 답 + 아무것도 안 바꿈)·성분마다 사람 입력(포커스·키·글)과 이벤트 종류·차례·값 견주기·
//          출처와 번호(겹친 조작·사람 입력 뒤 되돌아옴)·사용자 성분 onDrive·핸들러가 성분을 버림·스크롤 밖·모달 아래·다른 루트의 모달·대상이 따로인 루트.
//   끈 판(build.bat off, /DYR_UI_DRIVE=0): 늘 NOT_BUILT, 켜도 꺼진 채, 사람 입력은 그대로.
//   AUTO 판(autodebug·autorelease): 정의를 안 주고 NDEBUG 로만 — EXPECT_BUILT 와 맞는지.
// GPU·창은 없습니다: 아래 가짜가 링크만 채웁니다(글꼴이 없어 글 크기는 0, 자리는 문서의 width·height 로).

#include "core/yr_gfx.h"
#include "core/yr_shared_ptr.h"
#include "platform/yr_gui.h"
#include "ui/yr_ui_components.h"
#include "ui/yr_ui_document.h"
#include "ui/yr_ui_input.h"
#include "ui/yr_ui_registry.h"
#include "ui/yr_ui_root.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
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
using ui::DriveResult;
using ui::EventType;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

/// 받은 이벤트를 "CHANGE:1 SUBMIT " 꼴로 적음(그 성분이 낸 것만 — 안쪽 단추의 CLICK 은 뺌).
struct Record {
    String log;
    int driven = 0, user = 0;
    uint32_t tag = 0;
    void watch(ui::Element* e) {
        e->setEventHandler([this](ui::Element& self, const ui::Event& ev) {
            const char* name = ev.type == EventType::CLICK ? "CLICK" : ev.type == EventType::CHANGE ? "CHANGE" : ev.type == EventType::SUBMIT ? "SUBMIT"
                : ev.type == EventType::CLOSE ? "CLOSE" : nullptr;
            if (!name || ev.target != &self) { return false; }
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s:%g ", name, double(ev.value));
            log += buf;
            if (ev.source == ui::EventSource::DRIVE) { ++driven; }
            else { ++user; }
            tag = ev.driveTag;
            return false;
        });
    }
    String take() {
        String out = std::move(log);
        log.clear();
        return out;
    }
};

static const char DOC[] =
    "<ui><panel id='top' layout='column' hit='pass' width='400' height='400'>"
    "<button id='b' width='40' height='10' focusable='true'/><check id='c' width='10' height='10'/>"
    "<slider id='s' width='100' height='10' min='0' max='10' step='1' value='5'/><number id='n' width='50' height='10' min='0' max='10' step='1' value='5'/>"
    "<dropdown id='d' width='50' height='10'><option>a</option><option>b</option><option>x</option></dropdown>"
    "<tabs id='t' width='100' height='30'><panel tab-title='x'><button id='in-x'/></panel><panel tab-title='y'><button id='in-y'/></panel></tabs>"
    "<tree id='r' width='50' height='40'/><menu id='m'/><input id='i' width='50' height='10'/><textarea id='a' width='50' height='20'/>"
    "<window id='w' width='80' height='40' title='q' closable='true' collapsible='true'/><window id='plain' width='80' height='40'/>"
    "<scroll id='list' width='50' height='20'><panel width='10' height='200'/><button id='far' width='40' height='10'/></scroll>"
    "<panel id='box'><button id='boxed' width='10' height='10'/></panel><panel id='modal'><button id='ok' width='10' height='10'/></panel>"
    "</panel></ui>";

struct Scene {
    AssetRef<ui::Document> doc = makeShared<ui::Document, true>();
    ui::Root root;
    explicit Scene(const char* text = DOC, const ui::Registry& registry = ui::Registry::builtin()) {
        uint32_t line = 0;
        const auto parsed = ui::Document::parse(text, std::strlen(text), const_cast<ui::Document*>(doc.get()), &line);
        CHECK(uint32_t(parsed) == 0);
        root.setTarget(ui::Rect{ 0, 0, 400, 400 });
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
    /// 사람: 포커스를 두고 확인 키(단추면 CLICK).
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
    void type(const char32_t* s) {
        for (; *s; ++s) { root.text(*s); }
    }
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

static_assert(sizeof(ui::Event) <= 128, "Event size");

#if YR_UI_DRIVE

/// canDrive 와 drive 가 같은 까닭을 내고, 이벤트가 없는지.
#define REFUSED(scene, id, command, reason) do { \
        CHECK((scene).root.canDrive(id, command) == (reason)); \
        CHECK((scene).root.drive(id, command) == (reason)); \
    } while (0)

static void testReasons() {
    Scene s;
    Record rec;
    for (const char* id : { "b", "c", "s", "n", "d", "t", "r", "i", "a", "w", "plain", "far", "boxed", "ok" }) { rec.watch(s.root.find(id)); }
    const DriveCommand press = DriveCommand::press();

    CHECK(!ui::driveEnabled());
    REFUSED(s, "b", press, DriveResult::TURNED_OFF);
    ui::setDriveEnabled(true);
    CHECK(ui::driveEnabled());
    CHECK(s.root.canDrive("b", press) == DriveResult::OK);
    CHECK(rec.log.empty());   // 질의는 이벤트 없음

    REFUSED(s, "none", press, DriveResult::NOT_FOUND);
    CHECK(s.root.drive(static_cast<ui::Element*>(nullptr), press) == DriveResult::NOT_FOUND);
    {
        Scene other;
        CHECK(s.root.drive(other.root.find("b"), press) == DriveResult::NOT_FOUND);
    }

    // 숨음: 자기·조상의 visible, 투명도, hit
    ui::Element* boxed = s.root.find("boxed");
    ui::Element* box = s.root.find("box");
    CHECK(s.root.canDrive("boxed", press) == DriveResult::OK);
    boxed->setProperty("visible", "false");
    REFUSED(s, "boxed", press, DriveResult::HIDDEN);   // update 를 부르지 않아도
    boxed->setProperty("visible", "true");
    box->setProperty("visible", "false");
    REFUSED(s, "boxed", press, DriveResult::HIDDEN);
    box->setProperty("visible", "true");
    box->setProperty("opacity", "0");
    REFUSED(s, "boxed", press, DriveResult::HIDDEN);
    box->setProperty("opacity", "1");
    box->setProperty("hit", "none");
    REFUSED(s, "boxed", press, DriveResult::HIDDEN);
    box->setProperty("hit", "pass");
    boxed->setProperty("hit", "pass");
    REFUSED(s, "boxed", press, DriveResult::HIDDEN);
    boxed->setProperty("hit", "self");
    CHECK(s.root.canDrive("boxed", press) == DriveResult::OK);
    REFUSED(s, "in-y", press, DriveResult::HIDDEN);   // 고르지 않은 탭
    CHECK(s.root.canDrive("in-x", press) == DriveResult::OK);

    // 꺼짐
    s.root.find("b")->setProperty("enabled", "false");
    REFUSED(s, "b", press, DriveResult::DISABLED);
    s.root.find("b")->setProperty("enabled", "true");
    s.get<ui::Dropdown>("d").setOptionEnabled(2, false);
    REFUSED(s, "d", DriveCommand::select(2), DriveResult::DISABLED);

    // 모르는 동작
    REFUSED(s, "b", DriveCommand::setNumber(1), DriveResult::UNSUPPORTED);
    REFUSED(s, "s", press, DriveResult::UNSUPPORTED);
    REFUSED(s, "a", DriveCommand::submit(), DriveResult::UNSUPPORTED);
    REFUSED(s, "plain", DriveCommand::close(), DriveResult::UNSUPPORTED);
    REFUSED(s, "plain", DriveCommand::setCollapsed(true), DriveResult::UNSUPPORTED);
    REFUSED(s, "w", DriveCommand::select(0), DriveResult::UNSUPPORTED);

    // 값
    REFUSED(s, "s", DriveCommand::setNumber(std::numeric_limits<float>::quiet_NaN()), DriveResult::BAD_VALUE);
    REFUSED(s, "n", DriveCommand::setNumber(std::numeric_limits<float>::infinity()), DriveResult::BAD_VALUE);
    REFUSED(s, "d", DriveCommand::select(3), DriveResult::BAD_VALUE);
    REFUSED(s, "t", DriveCommand::select(2), DriveResult::BAD_VALUE);
    REFUSED(s, "r", DriveCommand::select(0), DriveResult::BAD_VALUE);

    // 조합 중
    for (const char* id : { "i", "a" }) {
        s.root.setFocus(s.root.find(id));
        const char32_t comp[] = { U'\uD55C' };
        s.root.compose(comp, 1, 1);
        REFUSED(s, id, DriveCommand::setText("x"), DriveResult::COMPOSING);
        if (id[0] == 'i') { REFUSED(s, id, DriveCommand::submit(), DriveResult::COMPOSING); }
        s.root.compose(nullptr, 0, 0);
        CHECK(s.root.canDrive(id, DriveCommand::setText("x")) == DriveResult::OK);
    }
    s.root.setFocus(nullptr);
    CHECK(rec.log.empty());

    // 막는 층: 아래는 막히고 층 안은 됨. 안 막는 층은 안 막음. 숨은 층도.
    ui::Element* modal = s.root.find("modal");
    s.root.pushLayer(modal, true);
    REFUSED(s, "b", press, DriveResult::BLOCKED);
    CHECK(s.root.drive("ok", press) == DriveResult::OK);
    modal->setProperty("visible", "false");
    CHECK(s.root.canDrive("b", press) == DriveResult::OK);
    modal->setProperty("visible", "true");
    s.root.popLayer(modal);
    s.root.pushLayer(modal, false);
    CHECK(s.root.canDrive("b", press) == DriveResult::OK);
    s.root.pushLayer(box, true);
    REFUSED(s, "ok", press, DriveResult::BLOCKED);   // 층 위의 층
    CHECK(s.root.canDrive("boxed", press) == DriveResult::OK);
    s.root.popLayer(box);
    s.root.popLayer(modal);
    CHECK(rec.take() == "CLICK:0 ");

    // 처리 중
    DriveResult inner = DriveResult::OK, innerCan = DriveResult::OK;
    s.root.find("b")->setEventHandler([&](ui::Element&, const ui::Event& ev) {
        if (ev.type != EventType::CLICK) { return false; }
        inner = s.root.drive("c", press);
        innerCan = s.root.canDrive("c", press);
        return true;
    });
    CHECK(s.root.drive("b", press) == DriveResult::OK);
    CHECK(inner == DriveResult::BUSY && innerCan == DriveResult::BUSY);
    CHECK(rec.log.empty());

    // 스크롤 밖 단추: 사람은 못 누르지만 됨
    const ui::Rect far = s.root.find("far")->rect(), list = s.root.find("list")->rect();
    CHECK(far.width > 0 && far.y >= list.y + list.height);
    CHECK(s.root.drive("far", press) == DriveResult::OK);
    CHECK(rec.take() == "CLICK:0 ");
    ui::setDriveEnabled(false);
}

/// 두 장면: 하나는 사람 입력, 하나는 조작. 이벤트가 같아야 함.
struct Twin {
    Scene human, drive;
    Record h, d;
    explicit Twin(const char* id) {
        h.watch(human.root.find(id));
        d.watch(drive.root.find(id));
    }
    void same(const char* id, const DriveCommand& c, const char* expected) {
        CHECK(drive.root.drive(id, c, 7) == DriveResult::OK);
        const String a = h.take(), b = d.take();
        if (!(a == b) || !(a == expected)) { std::printf("  %s: user [%s] drive [%s] expected [%s]\n", id, a.cStr(), b.cStr(), expected); }
        CHECK(a == b);
        CHECK(a == expected);
        CHECK(d.user == 0 && h.driven == 0);
        if (d.driven > 0) { CHECK(d.tag == 7 && h.tag == 0); }
    }
};

static void testComponents() {
    ui::setDriveEnabled(true);
    {
        Twin p("b");
        // 사람은 포인터로도
        const ui::Rect r = p.human.root.find("b")->rect();
        const vec2 at{ r.x + 5, r.y + 5 };
        p.human.root.pointerDown(-1, at);
        p.human.root.pointerUp(-1, at);
        p.same("b", DriveCommand::press(), "CLICK:0 ");
        CHECK(p.drive.root.focus() == nullptr);   // 포커스를 안 옮김
    }
    {
        Twin p("c");
        p.human.confirm(p.human.root.find("c"));
        p.same("c", DriveCommand::press(), "CHANGE:1 ");
        CHECK(p.drive.get<ui::Check>("c").checked());
        p.human.confirm(p.human.root.find("c"));
        p.same("c", DriveCommand::setChecked(false), "CHANGE:0 ");
        p.same("c", DriveCommand::setChecked(false), "");   // 그대로면 없음
    }
    {
        Twin p("s");
        p.human.root.setFocus(p.human.root.find("s"));
        p.human.root.navigate(ui::Navigation::RIGHT);
        p.same("s", DriveCommand::setNumber(6.2f), "CHANGE:6 ");   // step 에 맞춤
        p.same("s", DriveCommand::setNumber(6), "");
        CHECK(p.drive.root.drive("s", DriveCommand::setNumber(99)) == DriveResult::OK);
        CHECK(p.d.take() == "CHANGE:10 ");
        // 직접 입력 중: 치던 글을 버림
        ui::Slider& sl = p.drive.get<ui::Slider>("s");
        sl.setProperty("value-edit", "true");
        p.drive.confirm(&sl);
        CHECK(sl.hasClass("editing"));
        p.drive.type(U"3");
        CHECK(p.drive.root.drive("s", DriveCommand::setNumber(4)) == DriveResult::OK);
        CHECK(p.d.take() == "CHANGE:4 ");
        CHECK(sl.value() == 4 && !sl.hasClass("editing") && p.drive.root.focus() == &sl);
    }
    {
        Twin p("n");
        // 사람: 끌지 않고 누르면 입력칸이 뜸
        const auto edit = [](Scene& s) {
            const ui::Rect r = s.root.find("n")->rect();
            s.root.pointerDown(-1, vec2{ r.x + 5, r.y + 5 });
            s.root.pointerUp(-1, vec2{ r.x + 5, r.y + 5 });
            CHECK(dynamic_cast<ui::TextField*>(s.root.focus()) != nullptr);
        };
        for (int i = 0; i < 2; ++i) {   // 두 번째는 같은 값 → SUBMIT 만
            edit(p.human);
            if (ui::TextField* f = dynamic_cast<ui::TextField*>(p.human.root.focus())) { f->setText("8"); }
            p.human.root.key(Key::ENTER, true);
            p.same("n", DriveCommand::setNumber(8), i == 0 ? "CHANGE:8 SUBMIT:0 " : "SUBMIT:0 ");
        }
        edit(p.drive);
        CHECK(p.drive.root.drive("n", DriveCommand::setNumber(-5)) == DriveResult::OK);
        CHECK(p.d.take() == "CHANGE:0 SUBMIT:0 ");
        CHECK(p.drive.root.focus() == p.drive.root.find("n"));
    }
    {
        Twin p("d");
        p.human.confirm(p.human.root.find("d"));
        p.human.confirm(byClass(p.human.root.top(), "dropdown-item", 1));
        p.same("d", DriveCommand::select(1), "CHANGE:1 ");
        CHECK(p.drive.get<ui::Dropdown>("d").selected() == 1 && p.drive.root.layerCount() == 0);
        // 펼쳐 둔 채: 자기 목록에 막히지 않고 닫힘. 남의 것은 막힘.
        p.human.confirm(p.human.root.find("d"));
        p.human.confirm(byClass(p.human.root.top(), "dropdown-item", 0));
        p.drive.confirm(p.drive.root.find("d"));
        CHECK(p.drive.root.layerCount() == 1);
        REFUSED(p.drive, "b", DriveCommand::press(), DriveResult::BLOCKED);
        p.same("d", DriveCommand::select(0), "CHANGE:0 ");
        CHECK(p.drive.root.layerCount() == 0 && p.drive.root.focus() == p.drive.root.find("d"));
        p.drive.confirm(p.drive.root.find("d"));
        p.same("d", DriveCommand::select(0), "");   // 같은 항목: 닫기만
        CHECK(p.drive.root.layerCount() == 0);
    }
    {
        Twin p("t");
        p.human.confirm(byClass(p.human.root.find("t"), "tab", 1));
        p.same("t", DriveCommand::select(1), "CHANGE:1 ");
        p.same("t", DriveCommand::select(1), "");
        p.drive.root.update();
        CHECK(p.drive.root.canDrive("in-y", DriveCommand::press()) == DriveResult::OK);
        CHECK(p.drive.root.canDrive("in-x", DriveCommand::press()) == DriveResult::HIDDEN);
        byClass(p.drive.root.find("t"), "tab", 0)->setProperty("enabled", "false");
        REFUSED(p.drive, "t", DriveCommand::select(0), DriveResult::DISABLED);
    }
    {
        Twin p("r");
        for (Scene* s : { &p.human, &p.drive }) {
            ui::TreeView& t = s->get<ui::TreeView>("r");
            const uint32_t a = t.addItem(ui::TreeView::NONE, "a");
            t.addItem(a, "a1");
            s->root.update();
        }
        const ui::Rect tr = p.human.root.find("r")->rect();
        p.human.root.pointerDown(-1, vec2{ tr.x + 30, tr.y + 5 });
        p.human.root.pointerUp(-1, vec2{ tr.x + 30, tr.y + 5 });
        p.same("r", DriveCommand::select(0), "CHANGE:0 ");
        CHECK(p.drive.root.drive("r", DriveCommand::select(1)) == DriveResult::OK);   // 접힌 항목
        CHECK(p.d.take() == "CHANGE:1 " && !p.drive.get<ui::TreeView>("r").expanded(0));
        p.drive.get<ui::TreeView>("r").removeItem(1);
        REFUSED(p.drive, "r", DriveCommand::select(1), DriveResult::BAD_VALUE);
    }
    {
        Twin p("m");
        REFUSED(p.drive, "m", DriveCommand::select(0), DriveResult::HIDDEN);
        Array<String> items;
        for (const char* t : { "x", "y", "z" }) { items.pushBack(String(t)); }
        for (Scene* s : { &p.human, &p.drive }) {
            s->get<ui::ContextMenu>("m").open(vec2{ 5, 5 }, items);
            s->root.update();
        }
        ui::ContextMenu& m = p.drive.get<ui::ContextMenu>("m");
        m.setItemEnabled(2, false);
        REFUSED(p.drive, "m", DriveCommand::select(2), DriveResult::DISABLED);
        REFUSED(p.drive, "m", DriveCommand::select(3), DriveResult::BAD_VALUE);
        CHECK(m.isOpen());
        p.human.confirm(byClass(p.human.root.find("m"), "menu-item", 1));
        p.same("m", DriveCommand::select(1), "CHANGE:1 ");
        CHECK(!m.isOpen());
        items.popBack();
        m.open(vec2{ 5, 5 }, items);
        REFUSED(p.drive, "m", DriveCommand::select(2), DriveResult::BAD_VALUE);   // 남겨 둔 항목 단추
    }
    {
        Twin p("i");
        p.human.root.setFocus(p.human.root.find("i"));
        p.human.type(U"x");
        p.same("i", DriveCommand::setText("x"), "CHANGE:0 ");
        p.same("i", DriveCommand::setText("x"), "");
        p.human.root.key(Key::ENTER, true);
        p.same("i", DriveCommand::submit(), "SUBMIT:0 ");
        CHECK(p.drive.root.drive("i", DriveCommand::setText("a\nb\tc\x01" "d")) == DriveResult::OK);
        CHECK(p.drive.get<ui::TextField>("i").text() == "a b cd");
        CHECK(p.d.take() == "CHANGE:0 ");
        CHECK(p.drive.root.drive("i", DriveCommand::setText("")) == DriveResult::OK);
        CHECK(p.drive.get<ui::TextField>("i").text().empty() && p.d.take() == "CHANGE:0 ");
    }
    {
        Twin p("a");
        p.human.root.setFocus(p.human.root.find("a"));
        p.human.type(U"y");
        p.same("a", DriveCommand::setText("y"), "CHANGE:0 ");
        p.same("a", DriveCommand::setText("y"), "");
        ui::TextArea& a = p.drive.get<ui::TextArea>("a");
        CHECK(p.drive.root.drive("a", DriveCommand::setText("one\n\ttwo\n")) == DriveResult::OK);
        CHECK(a.text() == "one\n\ttwo\n" && p.d.take() == "CHANGE:0 ");
        CHECK(p.drive.root.drive("a", DriveCommand::setText("one\n\ttwo\n")) == DriveResult::OK);
        CHECK(p.d.take().empty());
        CHECK(p.drive.root.drive("a", DriveCommand::setText("one\n\ttwo")) == DriveResult::OK);   // 끝 줄바꿈 하나 다름
        CHECK(a.text() == "one\n\ttwo" && p.d.take() == "CHANGE:0 ");
        a.undo();
        CHECK(a.text() == "one\n\ttwo\n");
        a.undo();
        CHECK(a.text() == "y");   // 한 번에 하나
    }
    {
        Twin p("w");
        p.human.confirm(byClass(p.human.root.find("w"), "window-collapse"));
        p.same("w", DriveCommand::setCollapsed(true), "CHANGE:0 ");
        CHECK(p.drive.get<ui::FloatingWindow>("w").collapsed());
        p.same("w", DriveCommand::setCollapsed(true), "");
        p.human.confirm(byClass(p.human.root.find("w"), "window-close"));
        p.same("w", DriveCommand::close(), "CLOSE:0 ");
    }
    ui::setDriveEnabled(false);
}

/// 사용자 성분: 수를 받고, 누르기는 안쪽 단추에 넘김.
class Gauge : public ui::Element {
public:
    float value = 0;
    DriveResult onDrive(const DriveCommand& command, bool execute) override {
        if (command.action == ui::DriveAction::PRESS) {
            return execute ? root()->drive(child(0), command, 999) : root()->canDrive(child(0), command);
        }
        if (command.action != ui::DriveAction::SET_NUMBER) { return Element::onDrive(command, execute); }
        if (!execute) { return DriveResult::OK; }
        value = command.number;
        ui::Event ev;
        ev.type = EventType::CHANGE;
        ev.value = value;
        ev.source = ui::EventSource::USER;   // 채워도 루트가 덮어씀
        ev.driveTag = 1;
        emit(ev);
        return DriveResult::OK;
    }
};

static void testSourceAndCustom() {
    ui::setDriveEnabled(true);
    ui::Registry registry = ui::Registry::builtin();
    registry.add("gauge", []() -> UniquePtr<ui::Element> { return makeUnique<Gauge>(); });
    Scene s("<ui><panel layout='column' hit='pass'><gauge id='g' hit='self' width='10' height='10'><button id='inner'/></gauge><button id='gone'/><button id='b'/></panel></ui>", registry);
    Record g, inner, b;
    g.watch(s.root.find("g"));
    inner.watch(s.root.find("inner"));
    b.watch(s.root.find("b"));
    CHECK(s.root.canDrive("g", DriveCommand::setNumber(3)) == DriveResult::OK && s.get<Gauge>("g").value == 0);
    CHECK(s.root.drive("g", DriveCommand::setNumber(3), 42) == DriveResult::OK);
    CHECK(g.take() == "CHANGE:3 " && g.driven == 1 && g.tag == 42);
    REFUSED(s, "g", DriveCommand::close(), DriveResult::UNSUPPORTED);
    // 겹친 조작: 번호는 바깥 것
    CHECK(s.root.canDrive("g", DriveCommand::press()) == DriveResult::OK);
    CHECK(s.root.drive("g", DriveCommand::press(), 5) == DriveResult::OK);
    CHECK(inner.take() == "CLICK:0 " && inner.driven == 1 && inner.tag == 5);
    // 끝나면 사람 것으로 돌아옴
    s.confirm(s.root.find("b"));
    CHECK(b.take() == "CLICK:0 " && b.user == 1 && b.driven == 0 && b.tag == 0);
    // 핸들러가 자기 성분을 버림
    int clicks = 0;
    s.root.find("gone")->setEventHandler([&](ui::Element& self, const ui::Event& ev) {
        if (ev.type != EventType::CLICK) { return false; }
        ++clicks;
        self.parent()->removeChild(&self);
        return true;
    });
    CHECK(s.root.drive("gone", DriveCommand::press()) == DriveResult::OK && clicks == 1);
    CHECK(s.root.drive("gone", DriveCommand::press()) == DriveResult::NOT_FOUND && clicks == 1);
    s.root.update();
    ui::setDriveEnabled(false);
}

static void testInput() {
    ui::setDriveEnabled(true);
    const DriveCommand press = DriveCommand::press();
    Scene low, high;
    Record l, h;
    l.watch(low.root.find("b"));
    h.watch(high.root.find("b"));
    ui::Input input;
    CHECK(input.drive("b", press) == DriveResult::NOT_FOUND);
    input.add(&high.root);
    input.add(&low.root);
    high.root.setLayer(1);
    // 겹친 id 는 위 루트의 것. 최상위가 hit=pass 면 안 막음
    CHECK(input.drive("b", press, 3) == DriveResult::OK);
    CHECK(h.take() == "CLICK:0 " && h.tag == 3 && l.log.empty());
    CHECK(input.drive(low.root.find("b"), press) == DriveResult::OK);
    CHECK(l.take() == "CLICK:0 ");
    // 위 루트의 모달: Input 은 막힘, Root 는 자기 것만 봄, 위 루트의 층 안은 됨
    ui::Element* modal = high.root.find("modal");
    high.root.pushLayer(modal, true);
    CHECK(input.canDrive(low.root.find("b"), press) == DriveResult::BLOCKED);
    CHECK(input.drive(low.root.find("b"), press) == DriveResult::BLOCKED && l.log.empty());
    CHECK(low.root.canDrive("b", press) == DriveResult::OK);
    CHECK(input.canDrive("ok", press) == DriveResult::OK);
    high.root.popLayer(modal);
    // 아래 루트의 모달은 위 루트를 안 막음
    low.root.pushLayer(low.root.find("modal"), true);
    CHECK(input.canDrive("b", press) == DriveResult::OK);
    low.root.popLayer(low.root.find("modal"));
    // 최상위가 hit=self 인 위 루트: 다 덮으면 막고, 일부만 덮거나 숨으면 안 막음
    ui::Element* top = high.root.top();
    top->setProperty("hit", "self");
    CHECK(input.canDrive(low.root.find("b"), press) == DriveResult::BLOCKED);
    high.root.setTarget(ui::Rect{ 0, 0, 200, 400 });
    CHECK(input.canDrive(low.root.find("b"), press) == DriveResult::OK);
    high.root.setTarget(ui::Rect{ 0, 0, 400, 400 });
    top->setProperty("visible", "false");
    CHECK(input.canDrive(low.root.find("b"), press) == DriveResult::OK);
    top->setProperty("visible", "true");
    // 같은 층이면 나중에 넣은 것(low)이 위
    high.root.setLayer(0);
    CHECK(input.canDrive(low.root.find("b"), press) == DriveResult::OK);
    CHECK(input.drive("b", press) == DriveResult::OK && l.take() == "CLICK:0 " && h.log.empty());
    // 넣지 않은 루트(렌더 타깃에 그리는 루트): Input 은 모르고 Root 로는 됨
    Scene screen;
    screen.root.setTarget(ui::Rect{ 0, 0, 64, 32 });
    Record sc;
    sc.watch(screen.root.find("b"));
    CHECK(input.drive(screen.root.find("b"), press) == DriveResult::NOT_FOUND);
    CHECK(screen.root.drive("b", press) == DriveResult::OK && sc.take() == "CLICK:0 ");
    // 한 루트의 핸들러에서 다른 루트는 됨(번호는 그 호출의 것)
    DriveResult other = DriveResult::BUSY;
    low.root.find("b")->setEventHandler([&](ui::Element&, const ui::Event& ev) {
        if (ev.type == EventType::CLICK) { other = screen.root.drive("b", press, 8); }
        return true;
    });
    CHECK(low.root.drive("b", press, 6) == DriveResult::OK && other == DriveResult::OK && sc.take() == "CLICK:0 " && sc.tag == 8);
    ui::setDriveEnabled(false);
    CHECK(input.drive("b", press) == DriveResult::TURNED_OFF);
}

int main() {
#if defined(EXPECT_BUILT)
    CHECK(EXPECT_BUILT == 1);
#endif
    testReasons();
    testComponents();
    testSourceAndCustom();
    testInput();
    std::printf("uidrive: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

#else

/// 끈 판에서도 onDrive 를 채운 사용자 성분과 부르는 코드는 지어져야 함.
class Gauge : public ui::Element {
public:
    DriveResult onDrive(const DriveCommand&, bool) override { return DriveResult::OK; }
};

int main() {
#if defined(EXPECT_BUILT)
    CHECK(EXPECT_BUILT == 0);
#endif
    Scene s;
    Record b, d;
    b.watch(s.root.find("b"));
    d.watch(s.root.find("d"));
    ui::Input input;
    input.add(&s.root);
    ui::setDriveEnabled(true);
    CHECK(!ui::driveEnabled());
    const DriveCommand press = DriveCommand::press();
    CHECK(s.root.drive("b", press) == DriveResult::NOT_BUILT && s.root.canDrive("b", press) == DriveResult::NOT_BUILT);
    CHECK(s.root.drive("none", press) == DriveResult::NOT_BUILT);
    CHECK(input.drive("b", press) == DriveResult::NOT_BUILT && input.canDrive(s.root.find("b"), press) == DriveResult::NOT_BUILT);
    CHECK(b.log.empty());
    s.confirm(s.root.find("b"));
    CHECK(b.take() == "CLICK:0 " && b.user == 1 && b.tag == 0);
    s.confirm(s.root.find("d"));
    s.confirm(byClass(s.root.top(), "dropdown-item", 1));
    CHECK(d.take() == "CHANGE:1 ");
    Gauge g;
    CHECK(g.onDrive(press, false) == DriveResult::OK);
    std::printf("uidrive(off): %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

#endif
