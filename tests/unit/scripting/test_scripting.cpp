// 굽는 스크립트(spec-37 JIa) 생성 코드 시험. tests/unit/scripting/build.bat 이 생성기로 yrs/ 를 C++ 로 옮긴 뒤 이 파일과 함께 MSVC 로 짓습니다.
//   등록 칸(이름·차례·형식·힌트·옛 이름·enum 표, 칸 아님 빠짐, private 칸), C++ getComponent<T>() 가 등록과 같은 저장소(프로젝트 "parts" 표),
//   장 글 → 놓기 → 쓰기 → 다시 놓기 왕복(펼친 칸·옛 이름), 초깃값, 편집 표식 등록, 생성기를 다시 돌려도 산출이 그대로(바뀔 때만 쓰기)·틀린 원본은 1.
//   인자: <생성기 exe> <원본 폴더> <프로젝트 파일> <출력 폴더>

#include "core/yr_stage.h"
#include "game.yrs.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>

using namespace yr;

namespace yr::game {
    /// 생성 등록(game.yrs.reg.cpp — 단위 없는 꼴). 들머리 대신 시험이 부름.
    void registerHardParts(StageRegistry& registry);
}

using yrt::Shade;
using yrt::Span;
using yrt::inner::Mode;
using yrt::inner::Plain;
using yrt::inner::Probe;

static int g_checks = 0;
static int g_failed = 0;
/// YR_STOP_FIRST 가 있으면 첫 실패에서 끝냅니다(돌연변이 판정).
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 컴파일 때 확인(생성 struct 의 꼴)
static_assert(std::is_same_v<decltype(Probe::speed), float>, "꾸밈 타입(Speed = float<slider>)은 굽기 때 그냥 float");
static_assert(std::is_same_v<Probe::Speed, float>, "부품 안 using 은 생성 struct 안 using");
static_assert(std::is_same_v<decltype(Probe::mode), Mode>, "enum 칸은 enum class");
static_assert(std::is_same_v<std::underlying_type_t<Mode>, uint8_t>, "enum 밑 타입");
static_assert(std::is_same_v<std::underlying_type_t<Shade>, int16_t>, "enum 밑 타입(다른 파일)");
static_assert(std::is_same_v<decltype(Probe::range), Span>, "struct 칸은 생성 struct 값");
static_assert(std::is_same_v<decltype(yrt::Pair::who), Entity>, "Entity 칸");
static_assert(int(Mode::AUTO) == 5 && int(Shade::MID) == -1 && int(Shade::LIGHT) == 300, "enum 값(적힌 값·앞 값 + 1)");
static_assert(Probe::YRS_LAYOUT_HASH != 0 && Span::YRS_LAYOUT_HASH != yrt::Pair::YRS_LAYOUT_HASH, "배치 해시 상수");
// 프로젝트 "parts" 표: Probe = never·7·SwapPop → getComponent<Probe>() 가 그 Manager, Plain = 기본 Manager
static_assert(std::is_same_v<detail::PointerFor<Probe, 0, 0, Reap::MarkCompact, Atomic::No>, Manager<Probe, NEVER, 7, Reap::SwapPop>::Pointer>,
              "부품 표의 Manager 고르기 특수화");
static_assert(std::is_same_v<detail::PointerFor<Plain, 0, 0, Reap::MarkCompact, Atomic::No>, Manager<Plain>::Pointer>, "기본 표는 특수화 없음");

// ---------------------------------------------------------------- 도우미
static const StageFieldDesc* fieldOf(const StageRegistry::Part* p, const char* name) {
    if (!p) { return nullptr; }
    for (const StageFieldDesc& f : p->fields) {
        if (f.name == StringView(name)) { return &f; }
    }
    return nullptr;
}

static bool hasOld(const StageFieldDesc* f, const char* old) {
    if (!f) { return false; }
    for (const String& o : f->oldNames) {
        if (o == StringView(old)) { return true; }
    }
    return false;
}

static StageRecord parseOk(const char* text) {
    StageRecord r;
    uint32_t line = 0;
    const StageRecord::Result res = StageRecord::parse(text, std::strlen(text), &r, &line);
    CHECK(res == StageRecord::Result::OK);
    return r;
}

template<class T> static T& privateField(const StageRegistry::Part* p, const char* name, void* part) {
    const StageFieldDesc* f = fieldOf(p, name);
    static T dummy{};
    if (!f || !f->address) { return dummy; }
    return *static_cast<T*>(f->address(part));
}

// ---------------------------------------------------------------- 등록 칸
static void testRegistry(const StageRegistry& reg) {
    const StageRegistry::Part* p = reg.find("Probe");
    CHECK(p != nullptr);
    if (!p) { return; }
    CHECK(p->typeId == typeId<Probe>() && reg.find<Probe>() == p);
    CHECK(p->layoutHash == Probe::YRS_LAYOUT_HASH);
    // 차례 그대로, struct 칸은 끝 칸으로 펼침, 칸 아님(phase·pair.scratch)은 빠짐, private(secret·range.shade)은 칸
    const char* const names[] = { "speed", "on", "count", "mask", "v2", "v3", "tint", "q", "label", "note", "mode", "plain", "typed",
                                  "range.lo", "range.hi", "range.shade", "pair.a.lo", "pair.a.hi", "pair.a.shade", "pair.who", "target", "secret" };
    CHECK(p->fields.size() == sizeof(names) / sizeof(names[0]));
    for (size_t i = 0; i < p->fields.size() && i < sizeof(names) / sizeof(names[0]); ++i) {
        CHECK(p->fields[i].name == StringView(names[i]));
    }
    CHECK(!fieldOf(p, "phase") && !fieldOf(p, "pair.scratch"));
    // 형식
    CHECK(fieldOf(p, "speed")->type == StageFieldType::FLOAT && fieldOf(p, "on")->type == StageFieldType::BOOL);
    CHECK(fieldOf(p, "count")->type == StageFieldType::INT32 && fieldOf(p, "mask")->type == StageFieldType::UINT32);
    CHECK(fieldOf(p, "v2")->type == StageFieldType::VEC2 && fieldOf(p, "v3")->type == StageFieldType::VEC3);
    CHECK(fieldOf(p, "tint")->type == StageFieldType::VEC4 && fieldOf(p, "q")->type == StageFieldType::QUAT);
    CHECK(fieldOf(p, "label")->type == StageFieldType::STRING && fieldOf(p, "mode")->type == StageFieldType::ENUM);
    CHECK(fieldOf(p, "range.lo")->type == StageFieldType::FLOAT && fieldOf(p, "range.shade")->type == StageFieldType::ENUM);
    CHECK(fieldOf(p, "pair.who")->type == StageFieldType::NODE_REF && fieldOf(p, "target")->type == StageFieldType::NODE_REF);
    CHECK(fieldOf(p, "secret")->type == StageFieldType::INT32);
    // 힌트(타입이 담은 것 — using·그 자리·다른 파일의 맨 위 using)
    const StageFieldDesc* speed = fieldOf(p, "speed");
    CHECK(speed->hint.kind == UiHintKind::SLIDER && speed->hint.min == -1.0f && speed->hint.max == 10.0f && speed->hint.step == 0.0f);
    const StageFieldDesc* lo = fieldOf(p, "range.lo");
    CHECK(lo->hint.kind == UiHintKind::SLIDER && lo->hint.min == 0.0f && lo->hint.max == 1.0f && lo->hint.step == 0.01f);
    CHECK(fieldOf(p, "tint")->hint.kind == UiHintKind::COLOR && fieldOf(p, "note")->hint.kind == UiHintKind::TEXT);
    CHECK(fieldOf(p, "mode")->hint.kind == UiHintKind::DROPDOWN && fieldOf(p, "typed")->hint.kind == UiHintKind::INPUT);
    CHECK(fieldOf(p, "plain")->hint.kind == UiHintKind::DEFAULT && fieldOf(p, "on")->hint.kind == UiHintKind::DEFAULT);
    // 옛 이름: 바깥(r) × 안쪽(min) 짝, 여럿
    CHECK(lo->oldNames.size() == 3 && hasOld(lo, "range.min") && hasOld(lo, "r.lo") && hasOld(lo, "r.min"));
    CHECK(fieldOf(p, "range.hi")->oldNames.size() == 1 && hasOld(fieldOf(p, "range.hi"), "r.hi"));
    CHECK(fieldOf(p, "pair.a.lo")->oldNames.size() == 1 && hasOld(fieldOf(p, "pair.a.lo"), "pair.a.min"));
    CHECK(fieldOf(p, "secret")->oldNames.size() == 2 && hasOld(fieldOf(p, "secret"), "hidden") && hasOld(fieldOf(p, "secret"), "h2"));
    CHECK(fieldOf(p, "speed")->oldNames.empty());
    // enum 표(이름·값·밑 타입 크기·부호)
    const StageFieldDesc* mode = fieldOf(p, "mode");
    CHECK(mode->enumBytes == 1 && !mode->enumSigned && mode->enumNames.size() == 3);
    if (mode->enumNames.size() == 3) {
        CHECK(std::strcmp(mode->enumNames[0].name, "OFF") == 0 && mode->enumNames[0].value == 0);
        CHECK(std::strcmp(mode->enumNames[1].name, "ON") == 0 && mode->enumNames[1].value == 4);
        CHECK(std::strcmp(mode->enumNames[2].name, "AUTO") == 0 && mode->enumNames[2].value == 5);
    }
    const StageFieldDesc* shade = fieldOf(p, "range.shade");
    CHECK(shade->enumBytes == 2 && shade->enumSigned && shade->enumNames.size() == 3);
    if (shade->enumNames.size() == 3) { CHECK(shade->enumNames[0].value == -2 && shade->enumNames[2].value == 300); }

    const StageRegistry::Part* plain = reg.find("Plain");
    CHECK(plain && plain->typeId == typeId<Plain>() && plain->layoutHash == Plain::YRS_LAYOUT_HASH && plain->fields.size() == 1);
}

// ---------------------------------------------------------------- 장 왕복
static const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
    { "key": "a", "parts": [ { "type": "Probe", "speed": 3.5, "on": false, "count": 5, "mask": 9, "v2": [3, 4], "v3": [5, 6, 7],
        "tint": [0.1, 0.2, 0.3, 0.4], "q": [0, 1, 0, 0], "label": "x", "note": "n", "mode": "AUTO", "plain": "ON", "typed": 8,
        "r.min": 0.5, "range.hi": 0.9, "range.shade": "LIGHT", "pair.a.min": 0.125, "pair.a.hi": 0.375, "pair.a.shade": "DARK",
        "pair.who": "@b", "target": "@b", "hidden": 42 } ] },
    { "key": "b", "parts": [ { "type": "Plain", "x": 6 } ] },
    { "key": "c", "parts": [ { "type": "Probe" } ] }
] })";

static void checkPlaced(const Stage& s, const StageRegistry& reg) {
    const StageRegistry::Part* p = reg.find("Probe");
    const Entity b = s.find(StageKey("b"));
    auto a = s.find(StageKey("a")).getComponent<Probe>();   // 생성 헤더의 Manager 고르기 → 등록과 같은 저장소
    CHECK(a);
    if (a) {
        CHECK(a->speed == 3.5f && !a->on && a->count == 5 && a->mask == 9u);
        CHECK(a->v2.x == 3 && a->v2.y == 4 && a->v3.z == 7 && a->tint.x == 0.1f && a->tint.w == 0.4f && a->q.y == 1 && a->q.w == 0);
        CHECK(a->label == "x" && a->note == "n" && a->mode == Mode::AUTO && a->plain == Mode::ON && a->typed == 8.0f);
        CHECK(a->range.lo == 0.5f && a->range.hi == 0.9f);   // 옛 이름 r.min → range.lo
        CHECK(privateField<Shade>(p, "range.shade", a.operator->()) == Shade::LIGHT);
        CHECK(a->pair.a.lo == 0.125f && a->pair.a.hi == 0.375f && privateField<Shade>(p, "pair.a.shade", a.operator->()) == Shade::DARK);
        CHECK(a->pair.who == b && a->target == b && b.isAlive());
        CHECK(privateField<int32_t>(p, "secret", a.operator->()) == 42);   // 옛 이름 hidden → secret
        CHECK(a->phase == 0.5f && a->pair.scratch == 9);                     // 칸 아님은 초깃값 그대로
    }
    auto c = s.find(StageKey("c")).getComponent<Probe>();
    CHECK(c);
    if (c) {   // 초깃값(스크립트 선언 그대로)
        CHECK(c->speed == 1.5f && c->on && c->count == -3 && c->mask == 7u && c->v2.y == 2 && c->v3.x == 1);
        CHECK(c->tint.x == 1 && c->tint.y == 0.5f && c->tint.z == 0.25f && c->tint.w == 1 && c->q.w == 1);
        CHECK(c->label == "a \"b\"" && c->note.empty() && c->mode == Mode::ON && c->plain == Mode::OFF && c->typed == 2.0f);
        CHECK(c->range.lo == 0.25f && c->range.hi == 0.75f && privateField<Shade>(p, "range.shade", c.operator->()) == Shade::MID);
        CHECK(!c->target.isAlive() && !c->pair.who.isAlive());
        CHECK(privateField<int32_t>(p, "secret", c.operator->()) == 11);
    }
    auto plain = b.getComponent<Plain>();
    CHECK(plain && plain->x == 6.0f);
}

static void testStageRoundtrip(const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(STAGE_TEXT), reg));
    CHECK(s.state() == Stage::State::READY && s.failures() == 0);
    checkPlaced(s, reg);
    // 쓰기: 지금 이름으로(옛 이름 없음), 칸 아님 없음
    const String written = s.write(reg);
    CHECK(written.view().contains("\"range.lo\"") && written.view().contains("\"secret\"") && written.view().contains("\"pair.a.shade\""));
    CHECK(!written.view().contains("\"r.min\"") && !written.view().contains("\"hidden\"") && !written.view().contains("phase") &&
          !written.view().contains("scratch"));
    Stage again;
    CHECK(again.place(parseOk(written.cStr()), reg));
    CHECK(again.failures() == 0);
    checkPlaced(again, reg);
    CHECK(again.write(reg) == written.view());
    // 칸 아님은 장 파일에서 모르는 칸(그 칸만 버리고 셈)
    Stage t;
    CHECK(t.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "z", "parts": [ { "type": "Probe", "phase": 9 } ] } ] })"), reg));
    CHECK(t.failures() == 1);
    auto z = t.find(StageKey("z")).getComponent<Probe>();
    CHECK(z && z->phase == 0.5f);
}

// ---------------------------------------------------------------- 생성기 다시 돌리기
static int runTool(const std::string& command) {
    std::fflush(stdout);
    // cmd.exe 는 바깥 따옴표 한 겹을 벗김
    return std::system(("\"" + command + "\"").c_str());
}

static void testRegenerate(const char* tool, const char* root, const char* project, const char* out) {
    namespace fs = std::filesystem;
    const fs::path header = fs::u8path(out) / "parts" / "probe.yrs.h";
    const fs::path stamp = fs::u8path(out) / "yrs.stamp";
    std::error_code ec;
    const auto headerBefore = fs::last_write_time(header, ec);
    CHECK(!ec);
    const auto stampBefore = fs::last_write_time(stamp, ec);
    const std::string args = std::string("\"") + tool + "\" --root \"" + root + "\" --out \"" + out + "\" --stamp \"" + stamp.u8string() +
                             "\" --project \"" + project + "\" parts/shapes.yrs parts/probe.yrs";
    CHECK(runTool(args) == 0);
    CHECK(fs::last_write_time(header, ec) == headerBefore);   // 같은 내용은 다시 쓰지 않음
    CHECK(fs::last_write_time(stamp, ec) != stampBefore);     // 표지는 늘 새로
    // 틀린 원본: 1 로 끝나고 산출을 만들지 않음
    const fs::path bad = fs::u8path(out).parent_path() / "bad";
    fs::create_directories(bad / "src", ec);
    {
        std::ofstream f(bad / "src" / "x.yrs", std::ios::binary);
        f << "part X { Missing m; }\n";
    }
    fs::remove_all(bad / "out", ec);
    const std::string badArgs = std::string("\"") + tool + "\" --root \"" + (bad / "src").u8string() + "\" --out \"" + (bad / "out").u8string() +
                                "\" --stamp \"" + (bad / "out" / "yrs.stamp").u8string() + "\" x.yrs";
    CHECK(runTool(badArgs) == 1);
    CHECK(!fs::exists(bad / "out" / "game.yrs.h", ec) && !fs::exists(bad / "out" / "yrs.stamp", ec));
}

int main(int argc, char** argv) {
    if (argc != 5) {
        std::printf("usage: test_scripting <generator> <root> <project> <out>\n");
        return 2;
    }
    StageRegistry reg;
    game::registerHardParts(reg);
    testRegistry(reg);
    testStageRoundtrip(reg);
    {
        // 편집 표식(툴) 등록도 됨
        StageRegistry editing;
        editing.setEditing(true);
        game::registerHardParts(editing);
        CHECK(editing.find("Probe") && editing.find("Plain") && editing.find("Probe")->fields.size() == reg.find("Probe")->fields.size());
    }
    testRegenerate(argv[1], argv[2], argv[3], argv[4]);
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
