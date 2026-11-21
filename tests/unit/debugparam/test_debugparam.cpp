// Debug Parameter 표(DEBUG_PARAM 노드, yr_debug_param.h — spec-11 M1) CPU 단위 시험. tests/unit/debugparam/build.bat 이 MSVC 로 직접 빌드합니다.
//   켠 판: 등록·get(처음 기본값, 뒤로 지금 값)·request → applyRequests 반영(한 프레임 안에서는 그대로)·set 콜백·티켓 풀림·
//          drop 의 성분 단위 접두 범위(자손까지, "a/b" 는 "a/bc" 를 안 지움)·drop 뒤 티켓 무해·다시 등록·
//          트리거(popTrigger 즉시 모드 버튼·pushTrigger 셈·requestTrigger)·키 거절 다섯(빈 경로·빈 성분·.·..·절대·드라이브)·
//          타입 어긋남(기본값·등록 값 그대로·알림 한 번)·UI 유형만 어긋남(처음 것·알림 한 번)·Ranged 는 val 만·
//          order(ORDER_KEEP·숫자로 바꿈)·revision·훑기(order → 이름, 묶음 = 자손 최소·setGroupOrder, 잎과 묶음 같은 이름)·
//          magic_enum 이름 표·범위 밖 열거형 → 숫자 입력 + 알림·String 값·콜백 안 drop·콜백 안 request 는 다음 반영.
//   끈 판(build.bat off — /DYR_DEBUG_PARAM=0): get 은 기본값, set 은 빈 티켓, popTrigger 는 false, 나머지는 아무것도 안 함.
// 훑기(children·revision)는 비공개라 이 시험이 friend 자리 DebugParamView 를 정의해 씁니다(M3 의 그 클래스와 같은 이름 — 이 실행 파일 안에만).

#include "yr_debug_param.h"
#include "yr_debug_param_enum.h"
#include "yr_log.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

[[maybe_unused]] static uint32_t alerts() { return debugAlertCount(); }

enum class Mode { FORWARD, DEFERRED, CLUSTER };
enum class Far : int { NEAR_ONE = 1000, NEAR_TWO = 2000 };

#if YR_DEBUG_PARAM

namespace yr {
    class DebugParamView {
    public:
        using Child = DebugParam::Child;
        static uint64_t revision() { return DebugParam::revision(); }
        /// "이름:order:잎L/묶음G" 를 ',' 로 이은 글.
        static String children(const Path& parent) {
            Array<DebugParam::Child> cs;
            DebugParam::children(parent, &cs);
            String out;
            for (size_t i = 0; i < cs.size(); ++i) {
                if (i > 0) { out.pushBack(','); }
                out.append(cs[i].name);
                out.pushBack(':');
                out.append(String::number(cs[i].order));
                out.pushBack(':');
                out.pushBack(cs[i].group ? 'G' : 'L');
            }
            return out;
        }
        /// 잠금(spec-27): 잠겼으면 이유, 아니면 "-".
        static String lockOf(const Path& path) {
            StringView why;
            return DebugParam::locked(path, &why) ? String(why) : String("-");
        }
        static String optionLockOf(const Path& path, int64_t value) {
            StringView why;
            return DebugParam::optionLocked(path, value, &why) ? String(why) : String("-");
        }
        static const DebugParam::Child* find(const Path& parent, StringView name, bool group, Array<DebugParam::Child>* keep) {
            DebugParam::children(parent, keep);
            for (const DebugParam::Child& c : *keep) {
                if (c.name == name && c.group == group) { return &c; }
            }
            return nullptr;
        }
    };
}

static void testGetAndRequest() {
    CHECK(DebugParam::get<bool, UiCheck>("g/on", true) == true);
    CHECK(DebugParam::get<bool, UiCheck>("g/on", false) == true);   // 이미 있으면 지금 값(기본값 무시)
    DebugParam::request<bool>("g/on", false);
    CHECK(DebugParam::get<bool, UiCheck>("g/on", true) == true);    // 반영 전에는 그대로
    DebugParam::applyRequests();
    CHECK(DebugParam::get<bool, UiCheck>("g/on", true) == false);

    // 수·벡터·색·문자열.
    CHECK(DebugParam::get<int32_t, UiInput>("g/count", 3) == 3);
    DebugParam::request<int32_t>("g/count", -7);
    DebugParam::applyRequests();
    CHECK(DebugParam::get<int32_t, UiInput>("g/count", 3) == -7);
    const vec4 c = DebugParam::get<vec4, UiColor>("g/tint", vec4(1, 0.5f, 0.25f, 1));
    CHECK(c.x == 1 && c.y == 0.5f && c.z == 0.25f && c.w == 1);
    const String s = DebugParam::get<String, UiText>("g/name", String("a long default string over sso"));
    CHECK(s == StringView("a long default string over sso"));
    DebugParam::request<String>("g/name", String("b"));
    DebugParam::applyRequests();
    CHECK(DebugParam::get<String, UiText>("g/name", String("x")) == StringView("b"));

    // Ranged: 처음 min·max·step 을 따르고 바꾸기는 val 만.
    Ranged<float> r = DebugParam::get<Ranged<float>, UiSlider>("g/radius", { 0, 4, 1, 0.1f });
    CHECK(r.min == 0 && r.max == 4 && r.val == 1 && r.step == 0.1f);
    DebugParam::request<Ranged<float>>("g/radius", { -100, 100, 2.5f, 9 });
    DebugParam::applyRequests();
    r = DebugParam::get<Ranged<float>, UiSlider>("g/radius", { 5, 6, 5, 1 });
    CHECK(r.min == 0 && r.max == 4 && r.val == 2.5f && r.step == 0.1f);

    // 없는 경로 바꾸기는 무해하게 버림.
    const uint32_t a0 = alerts();
    DebugParam::request<int32_t>("g/nobody", 1);
    DebugParam::applyRequests();
    CHECK(alerts() == a0);
}

static void testCallbacks() {
    int calls = 0;
    float last = 0;
    UniqueTicket t = DebugParam::set<float, UiInput>("cb/x", 1.0f, [&](const float& v) {
        ++calls;
        last = v;
    });
    CHECK(calls == 0);   // 등록만으로는 부르지 않음
    CHECK(DebugParam::get<float, UiInput>("cb/x", 0.0f) == 1.0f);
    DebugParam::request<float>("cb/x", 2.0f);
    CHECK(calls == 0);
    DebugParam::applyRequests();
    CHECK(calls == 1 && last == 2.0f);

    // 이미 있는 경로에 set: 콜백만 더함(값 그대로).
    int calls2 = 0;
    UniqueTicket t2 = DebugParam::set<float, UiInput>("cb/x", 9.0f, [&](const float&) { ++calls2; });
    CHECK(DebugParam::get<float, UiInput>("cb/x", 0.0f) == 2.0f);
    DebugParam::request<float>("cb/x", 3.0f);
    DebugParam::applyRequests();
    CHECK(calls == 2 && calls2 == 1 && last == 3.0f);

    // 티켓이 사라지면 풀림.
    t2.reset();
    DebugParam::request<float>("cb/x", 4.0f);
    DebugParam::applyRequests();
    CHECK(calls == 3 && calls2 == 1);

    // 콜백 안의 request 는 다음 반영으로.
    int inner = 0;
    UniqueTicket t3 = DebugParam::set<int32_t, UiInput>("cb/chain", 0, [&](const int32_t& v) {
        ++inner;
        if (v < 3) { DebugParam::request<int32_t>("cb/chain", v + 1); }
    });
    DebugParam::request<int32_t>("cb/chain", 1);
    DebugParam::applyRequests();
    CHECK(inner == 1 && DebugParam::get<int32_t, UiInput>("cb/chain", 0) == 1);
    DebugParam::applyRequests();
    CHECK(inner == 2 && DebugParam::get<int32_t, UiInput>("cb/chain", 0) == 2);
    DebugParam::applyRequests();
    DebugParam::applyRequests();
    CHECK(inner == 3 && DebugParam::get<int32_t, UiInput>("cb/chain", 0) == 3);
    CHECK(calls == 3);   // 다른 경로(cb/x)의 콜백은 불리지 않음

    // 콜백이 자기 경로를 drop: 뒤 콜백은 불리지 않고 망가지지 않음.
    int a = 0, b = 0;
    UniqueTicket ta = DebugParam::set<int32_t, UiInput>("cb/self", 0, [&](const int32_t&) {
        ++a;
        DebugParam::drop("cb/self");
    });
    UniqueTicket tb = DebugParam::set<int32_t, UiInput>("cb/self", 0, [&](const int32_t&) { ++b; });
    DebugParam::request<int32_t>("cb/self", 5);
    DebugParam::applyRequests();
    CHECK(a == 1 && b == 0);
    CHECK(DebugParam::get<int32_t, UiInput>("cb/self", 7) == 7);   // 지워져 다시 등록됨
    ta.reset();
    tb.reset();
    t.reset();
    t3.reset();

    // 키를 거절하면 빈 티켓.
    const uint32_t a0 = alerts();
    UniqueTicket bad = DebugParam::set<float, UiInput>("cb//x", 0.0f, [](const float&) {});
    CHECK(alerts() == a0 + 1);
    CHECK(!bad);
}

static void testDrop() {
    int fired = 0;
    UniqueTicket t = DebugParam::set<int32_t, UiInput>("d/a/b", 1, [&](const int32_t&) { ++fired; });
    DebugParam::get<int32_t, UiInput>("d/a/b/c", 2);
    DebugParam::get<int32_t, UiInput>("d/a/b/c/d", 3);
    DebugParam::get<int32_t, UiInput>("d/a/bc", 4);
    DebugParam::get<int32_t, UiInput>("d/a/b!", 5);
    DebugParam::get<int32_t, UiInput>("d/a", 6);
    DebugParam::setGroupOrder("d/a/b", -5);
    const uint64_t rev = DebugParamView::revision();
    DebugParam::drop("d/a/b");
    CHECK(DebugParamView::revision() > rev);
    // 남은 것은 값 그대로, 지운 것은 다시 등록되어 새 기본값.
    CHECK(DebugParam::get<int32_t, UiInput>("d/a/bc", 0) == 4);
    CHECK(DebugParam::get<int32_t, UiInput>("d/a/b!", 0) == 5);
    CHECK(DebugParam::get<int32_t, UiInput>("d/a", 0) == 6);
    CHECK(DebugParamView::children("d/a") == "b!:0:L,bc:0:L");
    CHECK(DebugParam::get<int32_t, UiInput>("d/a/b/c", 20) == 20);
    // 지운 묶음의 우선도(-5)도 함께 지워져 다시 생긴 묶음은 자손 최소(0).
    CHECK(DebugParamView::children("d/a") == "b:0:G,b!:0:L,bc:0:L");
    // drop 된 콜백은 다시 등록된 같은 경로에도 불리지 않음, 티켓은 지워도 무해.
    DebugParam::get<int32_t, UiInput>("d/a/b", 10);
    DebugParam::request<int32_t>("d/a/b", 11);
    DebugParam::applyRequests();
    CHECK(fired == 0 && DebugParam::get<int32_t, UiInput>("d/a/b", 0) == 11);
    t.reset();
    // 없는 경로 drop 은 무해, 바뀌지 않으면 revision 그대로.
    const uint64_t rev2 = DebugParamView::revision();
    DebugParam::drop("d/zzz");
    CHECK(DebugParamView::revision() == rev2);
    DebugParam::drop("d");
    CHECK(DebugParamView::children("d").empty());
}

static void testTriggers() {
    CHECK(!DebugParam::popTrigger("t/rebuild", 3));   // 처음엔 버튼 등록 + false
    CHECK(!DebugParam::popTrigger("t/rebuild"));
    DebugParam::requestTrigger("t/rebuild");
    DebugParam::requestTrigger("t/rebuild");
    CHECK(!DebugParam::popTrigger("t/rebuild"));       // 반영 전
    DebugParam::applyRequests();
    CHECK(DebugParam::popTrigger("t/rebuild"));
    CHECK(DebugParam::popTrigger("t/rebuild"));
    CHECK(!DebugParam::popTrigger("t/rebuild"));
    // pushTrigger: 등록 안 됐으면 order 0 트리거로 만들고 셈 1.
    DebugParam::pushTrigger("t/count");
    DebugParam::pushTrigger("t/count");
    CHECK(DebugParam::popTrigger("t/count", 9));        // 있으면 그 order 로 바뀜
    CHECK(DebugParam::popTrigger("t/count"));
    CHECK(!DebugParam::popTrigger("t/count"));
    CHECK(DebugParamView::children("t") == "rebuild:3:L,count:9:L");
    // 트리거가 아닌 경로에 트리거: 타입 어긋남.
    DebugParam::get<int32_t, UiInput>("t/value", 1);
    const uint32_t a0 = alerts();
    CHECK(!DebugParam::popTrigger("t/value"));
    CHECK(alerts() == a0 + 1);
    DebugParam::requestTrigger("t/value");
    DebugParam::applyRequests();
    CHECK(alerts() == a0 + 2);
    CHECK(DebugParam::get<int32_t, UiInput>("t/value", 0) == 1);
    DebugParam::drop("t");
}

static void testRejectAndMismatch() {
    const char* bad[] = { "", "a//b", "a/", "./a", "a/../b", "/a", "C:/a", "C:a", "a\\\\b" };
    for (const char* k : bad) {
        const uint32_t a0 = alerts();
        CHECK(DebugParam::get<int32_t, UiInput>(k, 42) == 42);
        CHECK(alerts() == a0 + 1);
        DebugParam::drop(k);
        CHECK(alerts() == a0 + 2);
    }

    // 다른 타입: 기본값, 등록 값 그대로, 알림은 첫 번만.
    DebugParam::get<int32_t, UiInput>("m/v", 5);
    uint32_t a0 = alerts();
    CHECK(DebugParam::get<float, UiInput>("m/v", 1.5f) == 1.5f);
    CHECK(DebugParam::get<float, UiInput>("m/v", 2.5f) == 2.5f);
    CHECK(alerts() == a0 + 1);
    CHECK(DebugParam::get<int32_t, UiInput>("m/v", 0) == 5);
    DebugParam::request<float>("m/v", 3.0f);
    DebugParam::applyRequests();
    CHECK(alerts() == a0 + 2);
    CHECK(DebugParam::get<int32_t, UiInput>("m/v", 0) == 5);

    // UI 유형만 다름: 처음 것, 알림 첫 번만, 값은 같이 씀.
    DebugParam::get<Ranged<int32_t>, UiSlider>("m/k", { 0, 10, 3, 1 });
    a0 = alerts();
    DebugParam::get<int32_t, UiInput>("m/k", 0);   // 타입부터 다름(Ranged 와 int) → 타입 어긋남
    CHECK(alerts() == a0 + 1);
    DebugParam::get<float, UiInput>("m/f", 1.0f);
    a0 = alerts();
    DebugParam::get<float, UiInput>("m/f", 1.0f);
    CHECK(alerts() == a0);
    DebugParam::get<vec4, UiColor>("m/c", vec4(0.0f));
    CHECK(DebugParam::get<vec4, UiInput>("m/c", vec4(1.0f)).x == 0);
    CHECK(DebugParam::get<vec4, UiInput>("m/c", vec4(1.0f)).x == 0);
    CHECK(alerts() == a0 + 1);
    DebugParam::drop("m");
}

static void testOrder() {
    DebugParam::get<int32_t, UiInput>("o/b", 0);
    DebugParam::get<int32_t, UiInput>("o/a", 0);
    DebugParam::get<int32_t, UiInput>("o/c", 0, -1);
    DebugParam::get<int32_t, UiInput>("o/g/x", 0, 4);
    DebugParam::get<int32_t, UiInput>("o/g/y/z", 0, 2);
    DebugParam::get<int32_t, UiInput>("o/h/x", 0, 1);
    CHECK(DebugParamView::children("o") == "c:-1:L,a:0:L,b:0:L,h:1:G,g:2:G");
    CHECK(DebugParamView::children("o/g") == "y:2:G,x:4:L");
    // ORDER_KEEP 은 그대로, 숫자는 바꿈(revision 늘어남).
    uint64_t rev = DebugParamView::revision();
    DebugParam::get<int32_t, UiInput>("o/a", 0);
    CHECK(DebugParamView::revision() == rev);
    DebugParam::get<int32_t, UiInput>("o/a", 0, 0);
    CHECK(DebugParamView::revision() == rev);
    DebugParam::get<int32_t, UiInput>("o/a", 0, 10);
    CHECK(DebugParamView::revision() == rev + 1);
    CHECK(DebugParamView::children("o") == "c:-1:L,b:0:L,h:1:G,g:2:G,a:10:L");
    // 묶음 우선도를 정하면 자손 최소 대신 그 값.
    DebugParam::setGroupOrder("o/g", -9);
    CHECK(DebugParamView::children("o") == "g:-9:G,c:-1:L,b:0:L,h:1:G,a:10:L");
    rev = DebugParamView::revision();
    DebugParam::setGroupOrder("o/g", -9);
    CHECK(DebugParamView::revision() == rev);
    const uint32_t a0 = alerts();
    DebugParam::setGroupOrder("o/g", DebugParam::ORDER_KEEP);
    CHECK(alerts() == a0 + 1);
    // 같은 이름의 잎과 묶음: 둘 다, 같은 order 면 잎이 앞.
    DebugParam::get<int32_t, UiInput>("o/h", 0, 1);
    CHECK(DebugParamView::children("o") == "g:-9:G,c:-1:L,b:0:L,h:1:L,h:1:G,a:10:L");
    // 맨 위 훑기.
    CHECK(DebugParamView::children("").view().find("o:") != StringView::NPOS);
    // 잎의 기술·값.
    Array<DebugParamView::Child> keep;
    const DebugParamView::Child* leaf = DebugParamView::find("o", "c", false, &keep);
    CHECK(leaf && leaf->desc && leaf->desc->kind == UiHintKind::INPUT && leaf->desc->type == typeId<int32_t>() && *static_cast<const int32_t*>(leaf->value) == 0);
    DebugParam::drop("o");
}

static void testEnum() {
    CHECK(DebugParam::get<Mode, UiDropdown>("e/mode", Mode::DEFERRED) == Mode::DEFERRED);
    Array<DebugParamView::Child> keep;
    const DebugParamView::Child* c = DebugParamView::find("e", "mode", false, &keep);
    CHECK(c && c->desc->kind == UiHintKind::DROPDOWN && c->desc->enumCount == 3);
    CHECK(c && StringView(c->desc->enumNames[1].name, c->desc->enumNames[1].length) == "DEFERRED" && c->desc->enumNames[2].value == 2);
    CHECK(c && c->desc->ops->enumGet(c->value) == 1);
    DebugParam::request<Mode>("e/mode", Mode::CLUSTER);
    DebugParam::applyRequests();
    CHECK(DebugParam::get<Mode, UiDropdown>("e/mode", Mode::FORWARD) == Mode::CLUSTER);
    // 범위 밖(magic_enum 기본 -128~128): 숫자 입력으로 내리고 알림 한 번, 뒤 부름은 알림 없음.
    const uint32_t a0 = alerts();
    CHECK(DebugParam::get<Far, UiDropdown>("e/far", Far::NEAR_TWO) == Far::NEAR_TWO);
    CHECK(alerts() == a0 + 1);
    CHECK(DebugParam::get<Far, UiDropdown>("e/far", Far::NEAR_ONE) == Far::NEAR_TWO);
    CHECK(alerts() == a0 + 1);
    c = DebugParamView::find("e", "far", false, &keep);
    CHECK(c && c->desc->kind == UiHintKind::INPUT);
    DebugParam::drop("e");
}

// 잠금(spec-27): UI 몫 — 표 값·request 는 그대로, 등록된 경로만, 다시 부르면 이유 바꿈, drop 이 풂.
static void testLock() {
    const uint32_t a0 = alerts();
    DebugParam::lock("k/none", "x");                      // 등록 안 됨: 알림, 아무것도 안 함
    CHECK(alerts() == a0 + 1);
    CHECK(DebugParamView::lockOf("k/none") == StringView("-"));
    CHECK(DebugParam::get<bool, UiCheck>("k/on", false) == false);
    CHECK(DebugParamView::lockOf("k/on") == StringView("-"));
    DebugParam::lock("k/on", "needs RAY_QUERY");
    CHECK(DebugParamView::lockOf("k/on") == StringView("needs RAY_QUERY"));
    DebugParam::lock("k/on", "API_VERSION");             // 이유 바꿈
    CHECK(DebugParamView::lockOf("k/on") == StringView("API_VERSION"));
    DebugParam::request<bool>("k/on", true);             // 잠겨도 표는 받음(잠금은 UI 몫)
    DebugParam::applyRequests();
    CHECK(DebugParam::get<bool, UiCheck>("k/on", false) == true);
    DebugParam::unlock("k/on");
    CHECK(DebugParamView::lockOf("k/on") == StringView("-"));
    DebugParam::unlock("k/none");                         // 없는 경로 풀기: 조용히
    CHECK(alerts() == a0 + 1);
    // 값 하나 잠금
    CHECK(DebugParam::get<Mode, UiDropdown>("k/mode", Mode::FORWARD) == Mode::FORWARD);
    DebugParam::lockOption("k/mode", Mode::CLUSTER, "STORAGE_BUFFER");
    DebugParam::lockOption("k/mode", Mode::DEFERRED, "a");
    DebugParam::lockOption("k/mode", Mode::DEFERRED, "b");   // 같은 값 다시: 이유 바꿈(둘째 칸이 생기지 않음)
    CHECK(DebugParamView::optionLockOf("k/mode", int64_t(Mode::CLUSTER)) == StringView("STORAGE_BUFFER"));
    CHECK(DebugParamView::optionLockOf("k/mode", int64_t(Mode::DEFERRED)) == StringView("b"));
    CHECK(DebugParamView::optionLockOf("k/mode", int64_t(Mode::FORWARD)) == StringView("-"));
    CHECK(DebugParamView::lockOf("k/mode") == StringView("-"));   // 값 잠금은 통째 잠금이 아님
    DebugParam::unlockOption("k/mode", Mode::DEFERRED);
    CHECK(DebugParamView::optionLockOf("k/mode", int64_t(Mode::DEFERRED)) == StringView("-"));
    CHECK(DebugParamView::optionLockOf("k/mode", int64_t(Mode::CLUSTER)) == StringView("STORAGE_BUFFER"));
    DebugParam::lockOption("k/on", Mode::CLUSTER, "x");      // 열거형 항목이 아님: 알림
    CHECK(alerts() == a0 + 2);
    DebugParam::lockOption("k/nope", Mode::CLUSTER, "x");    // 등록 안 됨: 알림
    CHECK(alerts() == a0 + 3);
    // 통째 잠금이 이유 글을 복사해 듦(부른 쪽 글이 사라져도)
    {
        String tmp("temporary");
        DebugParam::lock("k/mode", tmp.view());
        tmp.assign("changed");
    }
    CHECK(DebugParamView::lockOf("k/mode") == StringView("temporary"));
    // drop 이 잠금도 지움(다시 등록하면 잠금 없음)
    DebugParam::drop("k");
    CHECK(DebugParam::get<Mode, UiDropdown>("k/mode", Mode::FORWARD) == Mode::FORWARD);
    CHECK(DebugParamView::lockOf("k/mode") == StringView("-"));
    CHECK(DebugParamView::optionLockOf("k/mode", int64_t(Mode::CLUSTER)) == StringView("-"));
    DebugParam::drop("k");
}

int main() {
    testGetAndRequest();
    testCallbacks();
    testDrop();
    testTriggers();
    testRejectAndMismatch();
    testOrder();
    testEnum();
    testLock();
    DebugParam::drop("g");
    DebugParam::drop("cb");
    std::printf("debugparam: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#else

int main() {
    // 끈 판: 표 없이 인라인.
    CHECK(DebugParam::get<int32_t, UiInput>("x/a", 3) == 3);
    DebugParam::request<int32_t>("x/a", 9);
    DebugParam::applyRequests();
    CHECK(DebugParam::get<int32_t, UiInput>("x/a", 3) == 3);
    CHECK(DebugParam::get<String, UiText>("x/s", String("d")) == StringView("d"));
    CHECK(DebugParam::get<Mode, UiDropdown>("x/m", Mode::CLUSTER) == Mode::CLUSTER);
    CHECK(DebugParam::get<Ranged<float>, UiSlider>("x/r", { 0, 1, 0.5f, 0 }).val == 0.5f);
    int calls = 0;
    UniqueTicket t = DebugParam::set<float, UiInput>("x/f", 1.0f, [&](const float&) { ++calls; });
    CHECK(!t);
    DebugParam::request<float>("x/f", 2.0f);
    DebugParam::applyRequests();
    CHECK(calls == 0);
    DebugParam::pushTrigger("x/t");
    DebugParam::requestTrigger("x/t");
    DebugParam::applyRequests();
    CHECK(!DebugParam::popTrigger("x/t"));
    DebugParam::lock("x/a", "r");
    DebugParam::unlock("x/a");
    DebugParam::lockOption("x/m", Mode::CLUSTER, "r");
    DebugParam::unlockOption("x/m", Mode::CLUSTER);
    DebugParam::drop("x");
    DebugParam::setGroupOrder("x", 1);
    std::printf("debugparam(off): %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#endif
