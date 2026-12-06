// ECS update 프로파일(spec-45 V, src/core/yr_update_profile.h·yr_generic_update.cpp) CPU 단위 시험과 재기 비용 측정. GPU 없음, Updator::update 로 몲.
//   test_updateprofile         기록(가짜 기록·가짜 시계): EMA 산술·안 돈 tick 0·돈 tick 만의 EMA·튀는 값 1 초 칸(넘김·2 초 비면 0)·비우기·N 바꾸기,
//                              서명에서 T 이름 뽑기(MSVC·clang·gcc 꼴, struct·class 떼기), 같은 열쇠 = 같은 기록(수 함수 새로 걺), 등록 이름 덮기
//                              진짜 Manager: 프레임당·주기(따라잡기 여러 번·안 돈 tick)·NEVER(수만)·비어 사라진 Manager(기록 남음·수 0·시간 줄어듦),
//                              정렬 셋·상위 n·같으면 기록 순, 이름(등록 이름 → 타입 이름), 끔(DISABLED·쌓지 않음)·다시 켬(비움), 로그 줄
//   test_updateprofile bench   재기 비용: 작은 Manager 256 타입(각 1 개, 빈 update)·큰 Manager 1 타입(10 만 개)을 켬/끔 번갈아 tick 당 시간
// 시간은 진짜 시계라 크기 비교만(바쁜 update 가 빈 update 보다 큼 등), 산술은 가짜 기록으로 정확히 봅니다.

#include "yr_app.h"
#include "yr_generic_update.h"
#include "yr_log.h"
#include "yr_time.h"
#include "yr_update_profile.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

using yr::Context;
using yr::Duration;
using yr::Entity;
using yr::TimePoint;
using yr::UpdateProfile;
using yr::UpdateProfileEntry;
using yr::UpdateProfileReason;
using yr::UpdateProfileSort;
using yr::Updator;
using yr::detail::UpdateProfileRecord;

static long g_checks = 0;
static long g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// 가짜 시계(접기의 now)
static Duration g_now{};

#if YR_UPDATE_PROFILE   // 끈 판(build.bat off)은 BUILD_OFF 만 봄
static bool near(double a, double b, double eps) { return a > b - eps && a < b + eps; }

static void fold(int64_t stepMs = 16) { g_now += Duration::ms(stepMs); yr::detail::foldUpdateProfile(g_now); }
// 한 tick: Updator 를 돌리고 접음
static void tick(int ms = 16) { Updator::update(Duration::ms(ms)); fold(ms); }

static void spin(int64_t ns) {
    const TimePoint t0 = TimePoint::now();
    while ((TimePoint::now() - t0).nanoseconds() < ns) {}
}

static const UpdateProfileEntry* find(const UpdateProfile& p, const char* name) {
    for (const UpdateProfileEntry& e : p.entries) { if (std::strcmp(e.name, name) == 0) { return &e; } }
    return nullptr;
}

// ---------------------------------------------------------------- 가짜 기록

static void stats7(size_t* out) { out[0] = 7; out[1] = 9; out[2] = 2; }
static void stats1(size_t* out) { out[0] = 1; out[1] = 1; out[2] = 0; }

static void testRecordMath() {
    using yr::detail::registerUpdateProfile;
    UpdateProfileRecord* a = registerUpdateProfile("fake::A", "const char *__cdecl yr::detail::typeNameSig<struct Fake::A>(void)", 1001, 0, 5, &stats7);
    CHECK(a && a->typeName == "Fake::A" && a->periodMS == 0 && a->priority == 5);
    // 기본 N = 60(α = 2/61): 씨 1000 뒤 0 을 넣으면 1000·(1 − 2/61)
    a->acc = 1000; a->runs = 1; fold();
    a->acc = 0; a->runs = 0; fold();
    CHECK(near(a->time, 1000.0 * (1.0 - 2.0 / 61.0), 1e-9));
    yr::detail::resetUpdateProfile();
    Context::setUpdateProfileSpan(3);   // α = 0.5
    // 같은 열쇠 = 같은 기록, 수 함수는 새로
    CHECK(registerUpdateProfile("fake::A", "x", 1001, 0, 5, &stats1) == a && a->stats == &stats1 && a->typeName == "Fake::A");
    a->stats = &stats7;
    // 이름 뽑기: clang·gcc 꼴, class 떼기, 모르는 꼴은 통째
    CHECK(registerUpdateProfile("fake::B", "const char *yr::detail::typeNameSig() [T = Foo<int>]", 1002, 10, 0, nullptr)->typeName == "Foo<int>");
    CHECK(registerUpdateProfile("fake::C", "const char* yr::detail::typeNameSig() [with T = ns::Bar; X = int]", 1003, 0, 0, nullptr)->typeName == "ns::Bar");
    CHECK(registerUpdateProfile("fake::D", "const char *__cdecl yr::detail::typeNameSig<class Q>(void)", 1004, 0, 0, nullptr)->typeName == "Q");
    CHECK(registerUpdateProfile("fake::E", "weird", 1005, 0, 0, nullptr)->typeName == "weird");
    CHECK(registerUpdateProfile("fake::F", "const char* yr::detail::typeNameSig() [with T = Semi; X = int", 1006, 0, 0, nullptr)->typeName == "Semi");   // ']' 없이 ';' 만

    // 첫 접기는 값 그대로(씨), 뒤로는 α = 0.5
    a->acc = 1000; a->runs = 1; fold();
    CHECK(near(a->time, 1000, 1e-9) && near(a->runTime, 1000, 1e-9) && near(a->runsPerTick, 1, 1e-9));
    a->acc = 3000; a->runs = 2; fold();
    CHECK(near(a->time, 2000, 1e-9) && near(a->runTime, 2000, 1e-9) && near(a->runsPerTick, 1.5, 1e-9));
    CHECK(a->acc == 0 && a->runs == 0);   // 접으면 비움
    // 안 돈 tick: time 은 0 을 넣어 줄고, runTime 은 그대로
    fold();
    CHECK(near(a->time, 1000, 1e-9) && near(a->runTime, 2000, 1e-9) && near(a->runsPerTick, 0.75, 1e-9));

    // 질의 줄: 이름·주기·우선순위·수·시간 반올림
    UpdateProfile p = Context::updateProfile(UpdateProfileSort::TIME);
    CHECK(p.reason == UpdateProfileReason::NONE);
    const UpdateProfileEntry* ea = find(p, "Fake::A");
    CHECK(ea && ea->time == Duration::ns(1000) && ea->runTime == Duration::ns(2000) && ea->live == 7 && ea->slots == 9 && ea->tombs == 2 && ea->priority == 5);
    CHECK(ea && near(ea->runsPerTick, 0.75, 1e-6));
    CHECK(ea && ea->peak == Duration::ns(3000));
    const UpdateProfileEntry* eb = find(p, "Foo<int>");
    CHECK(eb && eb->live == 0 && eb->periodMS == 10 && eb->time == Duration::zero());   // 수 함수 없음 → 0

    // 등록 이름이 타입 이름을 덮음(같은 typeId 는 나중 것)
    yr::detail::nameUpdateProfile(1001, "PartA");
    yr::detail::nameUpdateProfile(1001, "PartA2");
    p = Context::updateProfile();
    CHECK(find(p, "PartA2") && !find(p, "Fake::A") && !find(p, "PartA"));
    // 첫 칸이 아닌 이름도 덮이고, 사전순으로 앞서는 이름으로도 바뀜
    yr::detail::nameUpdateProfile(1005, "ZZ");
    yr::detail::nameUpdateProfile(1005, "AA");
    p = Context::updateProfile();
    CHECK(find(p, "AA") && !find(p, "ZZ") && !find(p, "weird"));

    // 튀는 값: 1 초 칸 두 개(지금·지난). 3000 은 지금 칸
    // 칸 시작 = 첫 접기(16 ms). 경계는 정확히 1 초·2 초.
    a->acc = 500; fold(600);             // 632 ms 째 — 같은 칸
    CHECK(a->peakCur == 3000 && a->peakPrev == 0);
    a->acc = 400; fold(367);             // 999 ms 째 — 아직 같은 칸
    CHECK(a->peakCur == 3000 && a->peakPrev == 0);
    a->acc = 70; fold(1);                // 정확히 1 초 — 넘김: 지난 칸 = 3000, 지금 칸 = 이번 tick(70)
    CHECK(a->peakPrev == 3000 && a->peakCur == 70);
    CHECK(Context::updateProfile().entries.size() > 0 && find(Context::updateProfile(), "PartA2")->peak == Duration::ns(3000));
    a->acc = 100; fold(1000);            // 1 초 더 — 넘김(2 초 안 됨): 지난 칸 = 70
    CHECK(a->peakPrev == 70 && a->peakCur == 100);
    a->acc = 50; fold(2000);             // 정확히 2 초 비었음 — 지난 칸 0(100 아님)
    CHECK(a->peakPrev == 0 && a->peakCur == 50);
    fold(1000);                          // 넘김, 이번 tick 0 — 지금 칸 0
    CHECK(a->peakPrev == 50 && a->peakCur == 0);

    // N 바꾸기: N = 1 → α = 1(마지막 값 그대로)
    Context::setUpdateProfileSpan(1);
    a->acc = 7777; a->runs = 1; fold();
    CHECK(near(a->time, 7777, 1e-9) && near(a->runTime, 7777, 1e-9));
    Context::setUpdateProfileSpan(0);    // 0 은 1 로
    a->acc = 11; a->runs = 1; fold();
    CHECK(near(a->time, 11, 1e-9));

    // 비우기: 쌓던 것도 비우고, 다음 접기가 다시 씨(시간·튀는 값 칸 시작 모두)
    a->acc = 5; a->runs = 2;
    yr::detail::resetUpdateProfile();
    CHECK(!a->seeded && a->time == 0 && a->peakCur == 0 && a->peakPrev == 0 && a->acc == 0 && a->runs == 0);
    Context::setUpdateProfileSpan(3);
    a->acc = 40; a->runs = 0; fold();
    CHECK(near(a->time, 40, 1e-9) && !a->runSeeded && a->runTime == 0);
    a->acc = 0; fold(999);               // 칸 시작이 방금 접기 — 999 ms 째는 같은 칸
    CHECK(a->peakCur == 40 && a->peakPrev == 0);

    // 정렬: TIME_PER_COUNT 는 live 0 이면 time 그대로, 같으면 기록 순
    for (UpdateProfileRecord* r : yr::detail::updateProfileRecords()) { r->time = 0; }
    a->time = 70;                                                                // live 7 → 10 / 개
    yr::detail::updateProfileRecords()[1]->time = 20;                            // Foo<int>, live 0 → 20
    p = Context::updateProfile(UpdateProfileSort::TIME_PER_COUNT);
    CHECK(p.entries.size() >= 2 && std::strcmp(p.entries[0].name, "Foo<int>") == 0 && std::strcmp(p.entries[1].name, "PartA2") == 0);
    p = Context::updateProfile(UpdateProfileSort::TIME, 1);
    CHECK(p.entries.size() == 1 && std::strcmp(p.entries[0].name, "PartA2") == 0);
    p = Context::updateProfile(UpdateProfileSort::COUNT);
    CHECK(std::strcmp(p.entries[0].name, "PartA2") == 0);
    // 같은 값(모두 0 인 나머지)은 기록 순: ns::Bar(1003) 이 Q(1004) 앞
    size_t iBar = 99, iQ = 99;
    for (size_t i = 0; i < p.entries.size(); ++i) {
        if (std::strcmp(p.entries[i].name, "ns::Bar") == 0) { iBar = i; }
        if (std::strcmp(p.entries[i].name, "Q") == 0) { iQ = i; }
    }
    CHECK(iBar < iQ && iQ < p.entries.size());

    // 로그 수치: us 로 소수 둘째 자리(time·runTime·peak)
    a->time = 2500000; a->runTime = 1500000; a->peakCur = 4500000; a->peakPrev = 0; a->runsPerTick = 1;
    struct Last { static void f(yr::LogLevel, const char* line, size_t, void* user) {
        if (std::strstr(line, "PartA2")) { std::snprintf(static_cast<char*>(user), 256, "%s", line); }
    } };
    char line[256] = {};
    void* prevUser = nullptr;
    yr::LogSink prev = yr::setLogSink(&Last::f, line, &prevUser);
    Context::logUpdateProfile(UpdateProfileSort::TIME, 1);
    yr::setLogSink(prev, prevUser);
    CHECK(std::strstr(line, " 2500.00 ") && std::strstr(line, " 1500.00 ") && std::strstr(line, " 4500.00 ") && std::strstr(line, "7/9/2") && std::strstr(line, " frame  5  PartA2"));
    yr::detail::resetUpdateProfile();
    a->stats = nullptr;   // 뒤 시험의 COUNT 정렬에 끼지 않게
}

// ---------------------------------------------------------------- 진짜 Manager

struct Busy {   // 프레임당, 원소마다 20 us
    void update(size_t, const Entity&) { spin(20000); }
};
struct Light {  // 프레임당, 빈 update
    int n = 0;
    void update(size_t, const Entity&) { ++n; }
};
struct Slow {   // 10 ms 주기
    int n = 0;
    void update(size_t, const Entity&) { ++n; spin(5000); }
};
struct Tag {};  // update 없음, NEVER

static void testManagers() {
    Context::setUpdateProfileSpan(3);   // α = 0.5
    Entity b1, b2, l1, s1, t1, t2;
    b1.addComponent<Busy>();
    b2.addComponent<Busy>();
    l1.addComponent<Light>();
    s1.addComponent<Slow, 10>();
    t1.addComponent<Tag, yr::NEVER>();
    t2.addComponent<Tag, yr::NEVER>();
    tick(16);   // 등록 tick(Ticker 는 다음 프레임부터 — 첫 주기 실행은 now + period)
    tick(16);
    UpdateProfile p = Context::updateProfile();
    const UpdateProfileEntry* eb = find(p, "Busy");
    const UpdateProfileEntry* el = find(p, "Light");
    const UpdateProfileEntry* es = find(p, "Slow");
    const UpdateProfileEntry* et = find(p, "Tag");
    CHECK(eb && el && es && et);
    if (!(eb && el && es && et)) { return; }
    CHECK(eb->live == 2 && eb->slots == 2 && eb->tombs == 0 && eb->periodMS == 0);
    CHECK(eb->time >= Duration::us(40) && eb->time > el->time);            // 20 us × 2 이상
    CHECK(near(eb->runsPerTick, 1, 1e-6) && near(el->runsPerTick, 1, 1e-6));
    CHECK(et->live == 2 && et->periodMS == yr::NEVER && et->time == Duration::zero() && et->runsPerTick == 0);
    CHECK(es->periodMS == 10);
    CHECK(std::strcmp(p.entries[0].name, "Busy") == 0);                    // TIME 첫 줄
    CHECK(eb->peak >= Duration::us(40));

    // 주기: 한 tick 에 50 ms → 다섯 번(따라잡기), 1 ms tick 은 대개 0 번
    yr::detail::resetUpdateProfile();
    tick(50);
    p = Context::updateProfile();
    es = find(p, "Slow");
    CHECK(es && near(es->runsPerTick, 5, 1e-6) && es->time >= Duration::us(25) && es->runTime == es->time);
    const Duration fiveRuns = es ? es->time : Duration{};
    tick(1);   // 앞 tick 이 마감에 맞춰 끝나 1 ms 안에는 안 돎
    p = Context::updateProfile();
    es = find(p, "Slow");
    CHECK(es && near(es->runsPerTick, 2.5, 1e-6) && es->runTime == fiveRuns && es->time < fiveRuns);

    // 이름: 등록 이름이 덮음(typeId<T>), 다시 등록하면 나중 이름
    yr::detail::nameUpdateProfile(yr::typeId<Light>(), "LightPartOld");
    yr::detail::nameUpdateProfile(yr::typeId<Light>(), "LightPart");
    p = Context::updateProfile();
    CHECK(find(p, "LightPart") && !find(p, "Light"));

    // COUNT: Busy·Tag(2) 가 Light·Slow(1) 앞
    p = Context::updateProfile(UpdateProfileSort::COUNT);
    CHECK(p.entries.size() >= 4 && p.entries[0].live == 2 && p.entries[1].live == 2);

    // 끔: DISABLED, 쌓지 않음. 다시 켬: 비우고 새로
    Context::setUpdateProfile(false);
    p = Context::updateProfile();
    CHECK(p.reason == UpdateProfileReason::DISABLED && p.entries.empty());
    Updator::update(Duration::ms(16));   // 꺼진 동안 엔진은 접지도 않음
    bool clean = true;
    for (UpdateProfileRecord* r : yr::detail::updateProfileRecords()) { if (r->acc || r->runs) { clean = false; } }
    CHECK(clean);
    Context::setUpdateProfile(true);
    bool reset = true;
    for (UpdateProfileRecord* r : yr::detail::updateProfileRecords()) { if (r->seeded || r->time != 0) { reset = false; } }
    CHECK(reset);
    Context::setUpdateProfile(true);     // 켠 채 다시 켜면 비우지 않음
    tick(16);
    p = Context::updateProfile();
    eb = find(p, "Busy");
    CHECK(eb && eb->time >= Duration::us(40));
    Context::setUpdateProfile(true);
    CHECK(find(Context::updateProfile(), "Busy")->time >= Duration::us(40));

    // 로그: 머리 줄 + 줄마다(상위 2)
    struct Sink { static void f(yr::LogLevel, const char* line, size_t n, void* user) {
        int* c = static_cast<int*>(user);
        if (n >= 14 && std::strncmp(line, "update profile", 14) == 0) { c[0]++; }
        if (std::strstr(line, " Busy")) { c[1]++; }
        c[2]++;
    } };
    int counts[3] = { 0, 0, 0 };
    void* prevUser = nullptr;
    yr::LogSink prev = yr::setLogSink(&Sink::f, counts, &prevUser);
    Context::logUpdateProfile(UpdateProfileSort::TIME, 2);
    Context::setUpdateProfile(false);
    Context::logUpdateProfile();
    Context::setUpdateProfile(true);
    yr::setLogSink(prev, prevUser);
    CHECK(counts[0] == 2 && counts[1] == 1 && counts[2] == 4);   // 머리 2(하나는 「none (DISABLED)」)·Busy 줄·다른 줄 하나

    // 비어 사라진 Manager: 기록은 남고 수 0, 시간은 0 을 넣어 줄어듦
    b1.destroy();
    b2.destroy();
    tick(16);   // 수거 패스가 떼고 Manager 가 사라짐
    const Duration before = find(Context::updateProfile(), "Busy")->time;
    tick(16);
    p = Context::updateProfile();
    eb = find(p, "Busy");
    CHECK(eb && eb->live == 0 && eb->slots == 0 && eb->time < before && eb->time > Duration::zero());
    CHECK(!yr::Manager<Busy>::stats().exists);   // Manager 는 사라졌고 기록만 남음
    // 다시 붙이면 같은 기록
    Entity b3;
    b3.addComponent<Busy>();
    tick(16);
    tick(16);
    p = Context::updateProfile();
    size_t busyRows = 0;
    for (const UpdateProfileEntry& e : p.entries) { if (std::strcmp(e.name, "Busy") == 0) { ++busyRows; } }
    CHECK(busyRows == 1 && find(p, "Busy")->live == 1);

    b3.destroy(); l1.destroy(); s1.destroy(); t1.destroy(); t2.destroy();
    tick(16);
}

#endif

// ---------------------------------------------------------------- 재기 비용

template<int N> struct Tiny {
    int n = 0;
    void update(size_t, const Entity&) { ++n; }
};
struct Big {
    uint32_t n = 0;
    void update(size_t, const Entity&) { ++n; }
};

template<int... I> static void addTiny(Entity* es, std::integer_sequence<int, I...>) {
    ((void)es[I].addComponent<Tiny<I>>(), ...);
}

static double measure(bool on, int ticks) {
    Context::setUpdateProfile(on);
    const TimePoint t0 = TimePoint::now();
    for (int i = 0; i < ticks; ++i) {
        Updator::update(Duration::ms(16));
#if YR_UPDATE_PROFILE   // bench 는 켠 판(build.bat bench)
        if (on) { g_now += Duration::ms(16); yr::detail::foldUpdateProfile(g_now); }
#endif
    }
    return double((TimePoint::now() - t0).nanoseconds()) / ticks;
}

static void bench(bool big) {
    constexpr int TINY = 256;
    static Entity tiny[TINY];
    static Entity* bigs = nullptr;
    const int BIG = 100000;
    if (big) {
        bigs = new Entity[BIG];
        for (int i = 0; i < BIG; ++i) { bigs[i].addComponent<Big>(); }
    }
    else { addTiny(tiny, std::make_integer_sequence<int, TINY>{}); }
    Updator::update(Duration::ms(16));   // Ticker 들이 다음 프레임부터
    Updator::update(Duration::ms(16));
    const int ticks = big ? 200 : 2000;
    double sumOn = 0, sumOff = 0, minOn = 1e30, minOff = 1e30;
    const int rounds = 10;
    for (int r = 0; r < rounds; ++r) {   // 켬/끔 번갈아(끔 먼저·켬 먼저도 번갈아)
        const bool onFirst = (r & 1) != 0;
        const double a = measure(onFirst, ticks);
        const double b = measure(!onFirst, ticks);
        const double on = onFirst ? a : b, off = onFirst ? b : a;
        sumOn += on; sumOff += off;
        if (on < minOn) { minOn = on; }
        if (off < minOff) { minOff = off; }
    }
    Context::setUpdateProfile(true);
    const int managers = big ? 1 : TINY;
    std::printf("bench %s: %d Manager × %d 개, tick 당 평균 켬 %.0f ns 끔 %.0f ns (차 %.0f ns, Manager 당 %.1f ns) / 최소 켬 %.0f 끔 %.0f (차 %.0f ns, Manager 당 %.1f ns)\n",
                big ? "big" : "tiny", managers, big ? BIG : 1, sumOn / rounds, sumOff / rounds, (sumOn - sumOff) / rounds,
                (sumOn - sumOff) / rounds / managers, minOn, minOff, minOn - minOff, (minOn - minOff) / managers);
    if (big) {
        for (int i = 0; i < BIG; ++i) { bigs[i].destroy(); }
        Updator::update(Duration::ms(16));
        delete[] bigs;
        bigs = nullptr;
    }
    else {
        for (int i = 0; i < TINY; ++i) { tiny[i].destroy(); }
        Updator::update(Duration::ms(16));
    }
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "bench") == 0) {
        bench(false);
        bench(true);
        yr::ManagerManager::finalize();
        Updator::finalize();
        return 0;
    }
#if YR_UPDATE_PROFILE
    testRecordMath();
    testManagers();
    yr::ManagerManager::finalize();
    CHECK(yr::detail::updateProfileRecords().empty());   // 종료가 기록을 놓음
    CHECK(Context::updateProfile().reason == UpdateProfileReason::DISABLED);   // 그리고 스위치를 끔
#else
    CHECK(Context::updateProfile().reason == UpdateProfileReason::BUILD_OFF);
    yr::ManagerManager::finalize();
#endif
    Updator::finalize();
    std::printf("%s: %ld checks, %ld failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
