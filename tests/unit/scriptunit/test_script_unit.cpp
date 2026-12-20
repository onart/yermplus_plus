// 해석 단위 싣기(spec-51 JR5a) 단위 시험. tests/unit/scriptunit/build.bat 이 MSVC 로 직접 빌드합니다.
//   ① 싣기: ScriptRuntime 이 원본을 컴파일해 부품을 StageRegistry 에 등록 — 칸 이름("a.b"·@old·@transient 뺌)·타입·자리(byOffset)가
//      C++ 거울 struct 와 맞음, 훅 번호.
//   ② 장: JSON 장을 놓으면 초깃값 + 덮어쓴 값(옛 이름·enum 이름·노드 참조), onReady, Updator 로 update(주기 0), 단위 메모리가
//      부품 값들의 힙 합과 같음, 장을 내리면 onDestroy 와 메모리 0.
//   ③ 두 단계 상한: 무한 루프 훅이 부름마다 STEP_LIMIT — strikes 번까지는 계속 불리고 넘으면 내림(훅 안 부름), reinstate 로 다시.
//   ④ 거부: 이름 겹침·컴파일 오류·부품 표의 없는 부품·두 번 싣기 — 아무것도 등록하지 않음.
//   ⑤ 캐시: partInfo 가 save → load 로 그대로.
//   ⑥ 핫 리로드(JR5b — 이 시험은 YR_SCRIPT_RELOAD=1 로 지음): 산 값이 칸 이름·@old 로 새 저장소에 옮겨짐(같은 타입 그대로, int↔float 바꿈,
//      enum 은 이름, 타입이 바뀐 칸은 새 초깃값), onReload 만 불림(onReady·onDestroy 안 불림), 등록 줄 주소 그대로, 빠진 부품은 죽은 줄
//      (붙이지 못함)이었다가 다음 리로드에 되살아남, 새 부품 등록, 컴파일 오류·이름 겹침이면 옛 판 그대로, 위반 셈 0, 메모리 셈 맞음.
//   ⑦ 부품 핸들(JR5b-2): 스크립트 부품 getComponent(칸 읽기·쓰기·메서드)·addComponent·removeComponent, 떼면 곧바로 빈 핸들, 훅 안에서 뗀
//      부품의 onDestroy 는 훅 끝에, 자기 부품을 뗀 뒤 자기 칸 쓰기(저장소 잡기 — ASan 빌드로 봄), 리로드 뒤 새 배치로 찾음, 죽은 부품은 빈 핸들.
//   ⑧ 원본 배달·기기 캐시(JR5c): ScriptBundle 왕복·깨진 묶음 거부(아무것도 안 더함), addBundle 이 addSource 와 같은 모듈, saveCache →
//      setCache 로 다시 실으면 컴파일 없이(fromCache) 같은 모듈 바이트·같은 부품 값, 원본 한 글자·권한 표·엔진 API 표·머리·형식·비트가
//      바뀌면 조용히 다시 컴파일.
//   ⑨ 서명(JR5d): Monocypher 가 RFC 8032 시험 1 과 같음, sign → write → read → verify 왕복, 다른 키·서명·머리·경로·글 한 바이트 변조는
//      verify 거부, add 하면 서명 빠짐, 권한 표 signers 가 있으면 서명 맞는 묶음만 실림(서명 없음·다른 키·addSource 원본은 load 거부 —
//      맞는 캐시가 있어도), 키 여럿이면 어느 것이든, signers 없으면 서명 묶음도 그냥 실림.
//   ⑩ 팩 도움 함수(JR6d): 메모리 팩(SCRIPT 셋 — 단위 묶음·깨진 묶음·서명 묶음)을 붙여 loadPackUnits — 이름은 ASCII 소문자로 팩 자리,
//      실은 수·등록, 없는 단위·깨진 묶음은 그 단위만 건너뜀(FAILURE 로그), 캐시 폴더에 <이름>.yrscache 를 쓰고 새 런타임은 그 캐시로
//      (fromCache), 캐시가 깨지면 조용히 다시 컴파일해 고쳐 씀, 빈 폴더 글이면 캐시 없이, signers 가 있으면 서명 묶음만.
//   ⑪ 권한 정책(JR 남은 것 1·3 — ScriptPolicy): 프로젝트 파일 꼴 글에서 단위별 표 — base 위에 적은 칸만 덮어씀(modules 는 allModules 끔,
//      timeMs → ns), 없는 단위·permissions 없는 단위는 modded, signed 단위만 scriptSigners 를 signers 로(그 표로 addSource 원본은 load 거부,
//      서명 묶음은 실림), 다른 칸은 무시, 틀린 꼴(모르는 칸·base·음수·폭 넘침·hex·signed 인데 키 없음·객체 아님)은 parse 실패(out 그대로).
// 엔진 API 는 core(Entity)와 이 시험의 손 모듈 probe(훅이 부른 것을 적음).

#include "../../../src/script/yr_script_runtime.h"
#include "../../../src/script/yr_script_bundle.h"
#include "../../../src/script/yr_script_policy.h"
#include "../../../src/core/yr_stage.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_log.h"
#include "../../../src/core/yr_pack_format.h"
#include "../../../src/platform/yr_file.h"
#include "../../../src/platform/yr_storage.h"

#include <monocypher/monocypher-ed25519.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

/// 지운 부품·엔티티를 걷음(MarkCompact 는 update 몇 번 뒤).
static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

// ---------------------------------------------------------------- 손 모듈 probe

namespace probe {
    Array<int32_t> readies;
    Array<int32_t> destroys;
    void ready(int32_t v) { readies.pushBack(v); }
    void destroyed(int32_t v) { destroys.pushBack(v); }
    Array<int32_t> reloads;
    void reloaded(int32_t v) { reloads.pushBack(v); }

    const ScriptApiFunction FUNCTIONS[] = {
        { "", "probe::ready", "void (int32_t)", scriptapi::Thunk<&ready>::get(), 0 },
        { "", "probe::destroyed", "void (int32_t)", scriptapi::Thunk<&destroyed>::get(), 0 },
        { "", "probe::reloaded", "void (int32_t)", scriptapi::Thunk<&reloaded>::get(), 0 },
    };
    const ScriptApiModule MODULE = { "probe", nullptr, 0, nullptr, 0, FUNCTIONS, 3 };
}

namespace yr {
    extern const ScriptApiModule YRS_API_core;
}
static const ScriptApiModule* const MODULES[] = { &YRS_API_core, &probe::MODULE };
static constexpr uint32_t MODULE_COUNT = 2;

// ---------------------------------------------------------------- 원본

static const char* const SPIN =
    "namespace t;\n"
    "use probe;\n"
    "enum Mode : uint8_t { A, B = 5, C }\n"
    "struct Inner {\n"
    "    float w = 0.5;\n"
    "    @old(\"count\") int32_t n = 2;\n"
    "}\n"
    "part Spin {\n"
    "    float speed = 2;\n"
    "    String label = \"hi\";\n"
    "    vec3 axis = { 0, 1, 0 };\n"
    "    Mode mode = B;\n"
    "    @old(\"core\") Inner inner;\n"
    "    Entity target;\n"
    "    @old(\"cnt\") int32_t ticks = 0;\n"
    "    @transient int32_t hidden = 7;\n"
    "    void update(float dt, Entity self) {\n"
    "        ticks += 1;\n"
    "        label = label + \"0123456789abcdef\";\n"
    "    }\n"
    "    void onReady(Entity self) { probe::ready(ticks + 100); }\n"
    "    void onDestroy(Entity self) { probe::destroyed(ticks); }\n"
    "}\n";

/// Spin 의 C++ 거울(선언 차례 — 컴파일러가 C++ 와 같은 배치로 둠).
enum class Mode : uint8_t { A, B = 5, C };
struct Inner {
    float w;
    int32_t n;
};
struct SpinMem {
    float speed;
    String label;
    vec3 axis;
    Mode mode;
    Inner inner;
    Entity target;
    int32_t ticks;
    int32_t hidden;
};

static const char* const BOMB =
    "namespace t;\n"
    "part Bomb {\n"
    "    int32_t spins = 0;\n"
    "    void update(float dt, Entity self) {\n"
    "        while (true) { spins += 1; }\n"
    "    }\n"
    "}\n";

/// 리로드 판 1·2·3(Keep 은 셋 다, Gone 은 1·3, Added 는 2).
static const char* const LIVE1 =
    "namespace r;\n"
    "use probe;\n"
    "enum Tone : uint8_t { Low, Mid, High }\n"
    "part Keep {\n"
    "    int32_t hp = 10;\n"
    "    float speed = 1.5;\n"
    "    int32_t level = 3;\n"
    "    float frac = -2.75;\n"
    "    uint32_t big = 4000000000;\n"
    "    String name = \"k\";\n"
    "    Tone tone = Mid;\n"
    "    vec2 pos = { 1, 2 };\n"
    "    int32_t gone = 5;\n"
    "    Entity buddy;\n"
    "    void update(float dt, Entity self) {\n"
    "        hp += 1;\n"
    "        name = name + \"0123456789abcdef\";\n"
    "    }\n"
    "    void onReady(Entity self) { probe::ready(hp); }\n"
    "    void onDestroy(Entity self) { probe::destroyed(hp); }\n"
    "}\n"
    "part Gone {\n"
    "    int32_t a = 1;\n"
    "    void onDestroy(Entity self) { probe::destroyed(-a); }\n"
    "}\n";
static const char* const LIVE2 =
    "namespace r;\n"
    "use probe;\n"
    "enum Tone : int32_t { High = 10, Mid = 20, Low = 30 }\n"
    "part Keep {\n"
    "    @old(\"hp\") int32_t health = 0;\n"
    "    float speed = 9;\n"
    "    float level = 0;\n"
    "    int32_t frac = 0;\n"
    "    int32_t big = 0;\n"
    "    String name = \"z\";\n"
    "    Tone tone = Low;\n"
    "    vec3 pos = { 7, 8, 9 };\n"
    "    int32_t fresh = 42;\n"
    "    Entity buddy;\n"
    "    void update(float dt, Entity self) { health += 100; }\n"
    "    void onReload(Entity self) { probe::reloaded(health); }\n"
    "}\n"
    "part Added { int32_t b = 2; }\n";
static const char* const LIVE3 =
    "namespace r;\n"
    "part Keep { int32_t health = 0; }\n"
    "part Gone { int32_t a = 3; }\n";

static const StageFieldDesc* fieldOf(const StageRegistry::Part* p, const char* name) {
    if (!p) { return nullptr; }
    for (const StageFieldDesc& f : p->fields) {
        if (f.name.view() == StringView(name, std::strlen(name))) { return &f; }
    }
    return nullptr;
}
static bool hasOld(const StageFieldDesc* f, const char* name) {
    if (!f) { return false; }
    for (const String& o : f->oldNames) {
        if (o.view() == StringView(name, std::strlen(name))) { return true; }
    }
    return false;
}
static void printDiags(const ScriptUnit* u) {
    for (const String& d : u->diagnostics()) { std::printf("    %s\n", d.cStr()); }
}

// ---------------------------------------------------------------- ①② 싣기·장

static void testLoad(ScriptRuntime& rt, StageRegistry& reg) {
    std::printf("  load\n");
    ScriptUnit* u = rt.addUnit("spin", ScriptPermissions::modded());
    u->addSource("spin.yrs", SPIN);
    u->setSchedule("Spin", 0, 0, Reap::MarkCompact);
    const bool ok = rt.load(u);
    printDiags(u);
    CHECK(ok && u->loaded());
    if (!ok) { return; }
    const StageRegistry::Part* p = reg.find("Spin");
    CHECK(p != nullptr);
    if (!p) { return; }
    CHECK(p->context != nullptr && p->typeId != 0 && p->ready != nullptr && p->remove && p->each);
    // 칸: transient 은 빠지고 중첩은 "a.b", 옛 이름은 앞 × 지금·옛
    CHECK(p->fields.size() == 8);
    struct Want {
        const char* name;
        StageFieldType type;
        size_t offset;
    };
    const Want want[] = {
        { "speed", StageFieldType::FLOAT, offsetof(SpinMem, speed) },
        { "label", StageFieldType::STRING, offsetof(SpinMem, label) },
        { "axis", StageFieldType::VEC3, offsetof(SpinMem, axis) },
        { "mode", StageFieldType::ENUM, offsetof(SpinMem, mode) },
        { "inner.w", StageFieldType::FLOAT, offsetof(SpinMem, inner) + offsetof(Inner, w) },
        { "inner.n", StageFieldType::INT32, offsetof(SpinMem, inner) + offsetof(Inner, n) },
        { "target", StageFieldType::NODE_REF, offsetof(SpinMem, target) },
        { "ticks", StageFieldType::INT32, offsetof(SpinMem, ticks) },
    };
    for (const Want& w : want) {
        const StageFieldDesc* f = fieldOf(p, w.name);
        if (!f) { std::printf("    no field %s\n", w.name); }
        CHECK(f && f->type == w.type && f->byOffset && f->offset == w.offset && !f->address && f->direct());
    }
    CHECK(!fieldOf(p, "hidden"));
    CHECK(hasOld(fieldOf(p, "ticks"), "cnt"));
    CHECK(hasOld(fieldOf(p, "inner.w"), "core.w"));
    CHECK(hasOld(fieldOf(p, "inner.n"), "inner.count") && hasOld(fieldOf(p, "inner.n"), "core.n") && hasOld(fieldOf(p, "inner.n"), "core.count"));
    const StageFieldDesc* mode = fieldOf(p, "mode");
    CHECK(mode && mode->enumBytes == 1 && !mode->enumSigned && mode->enumNames.size() == 3);
    if (mode && mode->enumNames.size() == 3) {
        CHECK(StringView(mode->enumNames[1].name) == "B" && mode->enumNames[1].value == 5 && mode->enumNames[2].value == 6);
    }
    const ScriptModule& m = u->module();
    CHECK(m.partCount() == 1);
    if (m.partCount() == 1) {
        const ScriptPartInfo& pi = m.partInfo(0);
        CHECK(pi.size == sizeof(SpinMem) && pi.align == alignof(SpinMem));
        CHECK(pi.init != ~0u && pi.update != ~0u && pi.onReady != ~0u && pi.onDestroy != ~0u);
        CHECK(pi.init == m.findFunction("Spin::$init") && pi.update == m.findFunction("Spin::update"));
    }

    // 장: a 는 칸을 덮어씀(옛 이름 cnt·core.n, enum 이름, 노드 참조), b 는 초깃값 그대로
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [ { "type": "Spin", "speed": 3, "label": "yo", "mode": "C", "core.n": 9, "cnt": 4, "target": "@b" } ] },
        { "key": "b", "parts": [ { "type": "Spin" } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    probe::readies.clear();
    probe::destroys.clear();
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity a = s.find(StageKey("a"));
        const Entity b = s.find(StageKey("b"));
        CHECK(a.isAlive() && b.isAlive());
        SpinMem* pa = static_cast<SpinMem*>(p->get(p->context, a));
        SpinMem* pb = static_cast<SpinMem*>(p->get(p->context, b));
        CHECK(pa && pb);
        if (!pa || !pb) { return; }
        CHECK(pa->speed == 3.0f && pa->label.view() == "yo" && pa->mode == Mode::C && pa->inner.w == 0.5f && pa->inner.n == 9 && pa->ticks == 4);
        CHECK(pa->axis.x == 0.0f && pa->axis.y == 1.0f && pa->axis.z == 0.0f && pa->hidden == 7);
        CHECK(pa->target == b);
        CHECK(pb->speed == 2.0f && pb->label.view() == "hi" && pb->mode == Mode::B && pb->inner.n == 2 && pb->ticks == 0 && pb->hidden == 7);
        CHECK(!pb->target.isAlive());
        // onReady: 노드 순(a 먼저)
        CHECK(probe::readies.size() == 2);
        if (probe::readies.size() == 2) { CHECK(probe::readies[0] == 104 && probe::readies[1] == 100); }
        // update: 주기 0 이라 Updator 한 번마다
        for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(16)); }
        // 주소는 다음 dense 변경 전까지 — 다시 찾음
        pa = static_cast<SpinMem*>(p->get(p->context, a));
        pb = static_cast<SpinMem*>(p->get(p->context, b));
        CHECK(pa && pb && pa->ticks == 7 && pb->ticks == 3);
        if (pa) { CHECK(pa->label.size() == 2 + 16 * 3); }
        CHECK(u->strikes() == 0 && !u->demoted());
        // 단위 메모리 = 부품 값들의 힙
        int64_t heap = 0;
        if (pa && pb) { heap = m.heapBytes(m.partInfo(0).type, pa) + m.heapBytes(m.partInfo(0).type, pb); }
        CHECK(heap > 0 && u->budget().used == heap);
        if (u->budget().used != heap) { std::printf("    budget %lld, heap %lld\n", (long long)u->budget().used, (long long)heap); }
    }
    reap();
    // 장을 내리면 onDestroy(값 소멸 앞)와 메모리 0
    CHECK(probe::destroys.size() == 2);
    // 죽은 엔티티의 부품도 수거 패스 전까지는 돎(Manager 와 같음) — reap 의 첫 update 가 한 번 더 셈: 7+1·3+1
    if (probe::destroys.size() == 2) { CHECK((probe::destroys[0] == 8 && probe::destroys[1] == 4) || (probe::destroys[0] == 4 && probe::destroys[1] == 8)); }
    CHECK(u->budget().used == 0);

    // ⑤ 캐시: partInfo 가 그대로
    Array<uint8_t> bytes;
    CHECK(m.save(&bytes));
    ScriptModule back;
    CHECK(back.load(bytes.data(), bytes.size(), &rt.api()));
    CHECK(back.partCount() == m.partCount());
    if (back.partCount() == 1 && m.partCount() == 1) {
        const ScriptPartInfo& x = m.partInfo(0);
        const ScriptPartInfo& y = back.partInfo(0);
        CHECK(x.name.view() == y.name.view() && x.type == y.type && x.size == y.size && x.align == y.align && x.init == y.init &&
              x.update == y.update && x.onReady == y.onReady && x.onDestroy == y.onDestroy && x.fields.size() == y.fields.size());
        for (uint32_t k = 0; k < x.fields.size() && k < y.fields.size(); k++) {
            const ScriptPartField& f = x.fields[k];
            const ScriptPartField& g = y.fields[k];
            CHECK(f.name.view() == g.name.view() && f.offset == g.offset && f.type == g.type && f.kind == g.kind &&
                  f.oldNames.size() == g.oldNames.size() && f.enumNames.size() == g.enumNames.size());
            for (uint32_t e = 0; e < f.enumNames.size() && e < g.enumNames.size(); e++) {
                CHECK(f.enumNames[e].view() == g.enumNames[e].view() && f.enumValues[e] == g.enumValues[e]);
            }
        }
    }
}

// ---------------------------------------------------------------- ③ 두 단계 상한

static void testDemote(ScriptRuntime& rt, StageRegistry& reg) {
    std::printf("  demote\n");
    ScriptPermissions perm = ScriptPermissions::modded();
    perm.limits.steps = 1000;
    perm.strikes = 3;
    ScriptUnit* u = rt.addUnit("bomb", perm);
    u->addSource("bomb.yrs", BOMB);
    const bool ok = rt.load(u);
    printDiags(u);
    CHECK(ok);
    if (!ok) { return; }
    const StageRegistry::Part* p = reg.find("Bomb");
    CHECK(p && !p->ready);   // onReady 없음
    if (!p) { return; }
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "Bomb" } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity x = s.find(StageKey("x"));
        const auto spins = [&]() {
            const int32_t* v = static_cast<const int32_t*>(p->get(p->context, x));
            return v ? *v : -1;
        };
        CHECK(spins() == 0);
        int32_t last = 0;
        for (uint32_t i = 1; i <= 3; ++i) {
            Updator::update(Duration::ms(16));
            CHECK(spins() > last);   // 중단돼도 반쯤 바뀐 칸은 남음
            last = spins();
            CHECK(u->strikes() == i && !u->demoted());
        }
        Updator::update(Duration::ms(16));
        CHECK(u->strikes() == 4 && u->demoted());
        last = spins();
        Updator::update(Duration::ms(16));
        Updator::update(Duration::ms(16));
        CHECK(spins() == last && u->strikes() == 4);   // 내림 — 훅 안 부름
        u->reinstate();
        CHECK(!u->demoted() && u->strikes() == 0);
        Updator::update(Duration::ms(16));
        CHECK(spins() > last && u->strikes() == 1);
        // 리로드는 위반 셈을 0 으로, 값은 옮김
        last = spins();
        CHECK(rt.reload(u) && u->strikes() == 0 && !u->demoted() && spins() == last);
    }
    reap();
    CHECK(u->budget().used == 0);
}

// ---------------------------------------------------------------- ⑥ 핫 리로드

template <class T>
static T at(const StageRegistry::Part* p, const Entity& e, const char* field) {
    T v{};
    const StageFieldDesc* f = fieldOf(p, field);
    void* part = p ? p->get(p->context, e) : nullptr;
    if (f && part) { std::memcpy(static_cast<void*>(&v), static_cast<const char*>(part) + f->offset, sizeof(T)); }
    return v;
}
static const String* textAt(const StageRegistry::Part* p, const Entity& e, const char* field) {
    const StageFieldDesc* f = fieldOf(p, field);
    void* part = p ? p->get(p->context, e) : nullptr;
    return f && part ? reinterpret_cast<const String*>(static_cast<const char*>(part) + f->offset) : nullptr;
}
static const Entity* entityAt(const StageRegistry::Part* p, const Entity& e, const char* field) {
    const StageFieldDesc* f = fieldOf(p, field);
    void* part = p ? p->get(p->context, e) : nullptr;
    return f && part ? reinterpret_cast<const Entity*>(static_cast<const char*>(part) + f->offset) : nullptr;
}
static int64_t heapOf(const ScriptUnit* u, const StageRegistry::Part* p, const Entity* es, uint32_t n) {
    const ScriptModule& m = u->module();
    int64_t sum = 0;
    for (uint32_t i = 0; i < m.partCount(); i++) {
        if (m.partInfo(i).name.view() != p->name.view()) { continue; }
        for (uint32_t k = 0; k < n; k++) {
            void* part = p->get(p->context, es[k]);
            if (part) { sum += m.heapBytes(m.partInfo(i).type, part); }
        }
    }
    return sum;
}

/// 엔티티 여럿 중 하나만 상한에 걸림(spec-57 JO4b — update 한 번을 VM 한 번으로 돌아도 훅마다 부르던 때와 같아야 함).
static const char* const MIXED =
    "namespace t;\n"
    "part Mixed {\n"
    "    int32_t n = 1;\n"
    "    int32_t ticks = 0;\n"
    "    void update(float dt, Entity self) {\n"
    "        int32_t i = 0;\n"
    "        while (i < n) { i += 1; }\n"
    "        ticks += 1;\n"
    "    }\n"
    "}\n";

static void testDemoteMany(ScriptRuntime& rt, StageRegistry& reg) {
    std::printf("  demote many\n");
    ScriptPermissions perm = ScriptPermissions::modded();
    perm.limits.steps = 1000;
    perm.strikes = 1;
    ScriptUnit* u = rt.addUnit("mixed", perm);
    u->addSource("mixed.yrs", MIXED);
    const bool ok = rt.load(u);
    printDiags(u);
    CHECK(ok);
    if (!ok) { return; }
    const StageRegistry::Part* p = reg.find("Mixed");
    CHECK(p != nullptr);
    if (!p) { return; }
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Mixed" } ] },
        { "key": "b", "parts": [ { "type": "Mixed", "n": 100000 } ] }, { "key": "c", "parts": [ { "type": "Mixed", "n": 5 } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity a = s.find(StageKey("a")), b = s.find(StageKey("b")), c = s.find(StageKey("c"));
        // 첫 update: b 만 멈춤(위반 1), 앞뒤 a·c 는 돎 — 멈춘 뒤에도 차례가 이어짐
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(p, a, "ticks") == 1 && at<int32_t>(p, b, "ticks") == 0 && at<int32_t>(p, c, "ticks") == 1);
        CHECK(u->strikes() == 1 && !u->demoted());
        // 둘째: b 가 또 멈춰 내림(strikes 1 을 넘음) — 그 뒤 c 는 안 부름, a 는 앞이라 돎
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(p, a, "ticks") == 2 && at<int32_t>(p, b, "ticks") == 0 && at<int32_t>(p, c, "ticks") == 1);
        CHECK(u->strikes() == 2 && u->demoted());
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(p, a, "ticks") == 2 && at<int32_t>(p, c, "ticks") == 1);
    }
    reap();
    CHECK(u->budget().used == 0);
}

static void testReload(ScriptRuntime& rt, StageRegistry& reg) {
    std::printf("  reload\n");
    ScriptUnit* u = rt.addUnit("live", ScriptPermissions::modded());
    CHECK(!rt.reload(u));   // 싣기 전
    CHECK(!rt.reload(nullptr));
    u->addSource("live.yrs", LIVE1);
    const bool ok = rt.load(u);
    printDiags(u);
    CHECK(ok);
    if (!ok) { return; }
    const StageRegistry::Part* keep = reg.find("Keep");
    const StageRegistry::Part* gone = reg.find("Gone");
    CHECK(keep && gone && !reg.find("Added"));
    if (!keep || !gone) { return; }
    const size_t lines = reg.partCount();
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [ { "type": "Keep", "hp": 50, "tone": "High", "buddy": "@b" } ] },
        { "key": "b", "parts": [ { "type": "Keep" } ] },
        { "key": "c", "parts": [ { "type": "Gone" } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    probe::readies.clear();
    probe::destroys.clear();
    probe::reloads.clear();
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity a = s.find(StageKey("a"));
        const Entity b = s.find(StageKey("b"));
        const Entity c = s.find(StageKey("c"));
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(keep, a, "hp") == 51 && at<int32_t>(keep, b, "hp") == 11);
        CHECK(probe::readies.size() == 2);
        const Entity ab[2] = { a, b };
        CHECK(u->budget().used == heapOf(u, keep, ab, 2) && u->budget().used > 0);
        const void* oldContext = keep->context;

        // 판 2
        u->clearSources();
        u->addSource("live.yrs", LIVE2);
        const bool re = rt.reload(u);
        printDiags(u);
        CHECK(re);
        CHECK(reg.find("Keep") == keep && reg.find("Gone") == gone && keep->context != oldContext);
        CHECK(reg.find("Added") != nullptr && reg.partCount() == lines + 1);
        // 수명 훅: onReload 만(옮긴 값으로)
        CHECK(probe::readies.size() == 2 && probe::destroys.empty());
        CHECK(probe::reloads.size() == 2);
        if (probe::reloads.size() == 2) {
            CHECK((probe::reloads[0] == 51 && probe::reloads[1] == 11) || (probe::reloads[0] == 11 && probe::reloads[1] == 51));
        }
        // 칸 옮기기
        CHECK(fieldOf(keep, "health") && hasOld(fieldOf(keep, "health"), "hp") && !fieldOf(keep, "gone") && fieldOf(keep, "fresh"));
        CHECK(at<int32_t>(keep, a, "health") == 51 && at<int32_t>(keep, b, "health") == 11);   // @old
        CHECK(at<float>(keep, a, "speed") == 1.5f);                                             // 같은 타입
        CHECK(at<float>(keep, a, "level") == 3.0f);                                             // int → float
        CHECK(at<int32_t>(keep, a, "frac") == -2);                                              // float → int: 0 쪽 자름
        CHECK(at<uint32_t>(keep, a, "big") == 4000000000u);                                     // u32 → i32: 32비트 그대로
        const String* name = textAt(keep, a, "name");
        CHECK(name && name->view() == StringView("k0123456789abcdef"));
        CHECK(at<int32_t>(keep, a, "tone") == 10 && at<int32_t>(keep, b, "tone") == 20);         // enum 이름(High·Mid), 값·밑 타입 바뀜
        CHECK(at<vec3>(keep, a, "pos").x == 7.0f && at<vec3>(keep, a, "pos").z == 9.0f);        // vec2 → vec3: 새 초깃값
        CHECK(at<int32_t>(keep, a, "fresh") == 42);
        const Entity* ba = entityAt(keep, a, "buddy");
        const Entity* bb = entityAt(keep, b, "buddy");
        CHECK(ba && bb && *ba == b && !bb->isAlive());
        CHECK(u->budget().used == heapOf(u, keep, ab, 2) && u->budget().used > 0);
        if (u->budget().used != heapOf(u, keep, ab, 2)) {
            std::printf("    budget %lld, heap %lld\n", (long long)u->budget().used, (long long)heapOf(u, keep, ab, 2));
        }
        // 새 판의 update
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(keep, a, "health") == 151);
        // 죽은 부품: 값은 onDestroy 없이 부서짐, 줄은 남되 붙이지 못함
        CHECK(gone->get(gone->context, c) == nullptr && gone->add(gone->context, c) == nullptr && gone->fields.empty());
        {
            StageRecord r2;
            const char* t2 = R"({ "stage": 1, "nodes": [ { "key": "d", "parts": [ { "type": "Gone" } ] } ] })";
            CHECK(StageRecord::parse(t2, std::strlen(t2), &r2, &line) == StageRecord::Result::OK);
            Stage s2;
            s2.place(r2, reg);
            CHECK(s2.failures() == 1);
        }

        // 컴파일 오류: 옛 판(판 2) 그대로
        const void* ctx2 = keep->context;
        u->clearSources();
        u->addSource("live.yrs", "namespace r;\npart Keep { int32_t health = ; }\n");
        CHECK(!rt.reload(u) && !u->diagnostics().empty());
        CHECK(keep->context == ctx2 && at<int32_t>(keep, a, "health") == 151);
        // 남의 부품 이름(Spin): 옛 판 그대로
        u->clearSources();
        u->addSource("live.yrs", "namespace r;\npart Keep { int32_t health = 0; }\npart Spin { int32_t x = 0; }\n");
        CHECK(!rt.reload(u) && keep->context == ctx2);
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(keep, a, "health") == 251);

        // 판 3: Gone 되살아남(같은 줄), Added 는 죽음
        const StageRegistry::Part* added = reg.find("Added");
        u->clearSources();
        u->addSource("live.yrs", LIVE3);
        CHECK(rt.reload(u));
        printDiags(u);
        CHECK(reg.find("Gone") == gone && reg.find("Added") == added && reg.partCount() == lines + 1);
        CHECK(gone->get(gone->context, c) == nullptr);   // 죽을 때 값은 사라짐
        void* g = gone->add(gone->context, c);
        CHECK(g && *static_cast<const int32_t*>(g) == 3);
        CHECK(added && added->add(added->context, c) == nullptr);
        CHECK(at<int32_t>(keep, a, "health") == 251 && probe::reloads.size() == 2);   // 판 3 은 onReload 없음
        CHECK(probe::destroys.empty());
    }
    reap();
    CHECK(probe::destroys.empty());   // 판 3 은 onDestroy 없음
    CHECK(u->budget().used == 0);
}

// ---------------------------------------------------------------- ⑦ 부품 핸들

static const char* const HANDLES =
    "namespace h;\n"
    "use probe;\n"
    "part Hp {\n"
    "    int32_t v = 5;\n"
    "    String tag = \"hp\";\n"
    "    void hit(int32_t d) { v -= d; }\n"
    "    void onDestroy(Entity self) { probe::destroyed(v); }\n"
    "}\n"
    "part Shield { int32_t armor = 3; }\n"
    "part Boss {\n"
    "    int32_t phase = 0;\n"
    "    void update(float dt, Entity self) {\n"
    "        phase += 1;\n"
    "        auto h = self.getComponent<Hp>();\n"
    "        if (h) {\n"
    "            h.v -= 1;\n"
    "            h.hit(1);\n"
    "            h.tag = h.tag + \"0123456789abcdef\";\n"
    "        }\n"
    "        if (phase == 1) {\n"
    "            auto s = self.addComponent<Shield>();\n"
    "            s.armor += 10;\n"
    "        }\n"
    "        if (phase == 2) {\n"
    "            self.removeComponent<Hp>();\n"
    "            if (self.getComponent<Hp>()) { probe::ready(1); } else { probe::ready(0); }\n"
    "        }\n"
    "        if (phase == 3) {\n"
    "            self.removeComponent<Boss>();\n"
    "            phase = 100;\n"
    "            probe::ready(phase);\n"
    "        }\n"
    "    }\n"
    "    void onDestroy(Entity self) { probe::destroyed(0 - phase); }\n"
    "}\n";
static const char* const PAIR1 =
    "namespace q;\n"
    "part A {\n"
    "    int32_t seen = 0;\n"
    "    void update(float dt, Entity self) {\n"
    "        auto b = self.getComponent<B>();\n"
    "        if (b) { b.k += 1; } else { seen += 1; }\n"
    "    }\n"
    "}\n"
    "part B { int32_t k = 0; }\n";
static const char* const PAIR2 =
    "namespace q;\n"
    "part A {\n"
    "    int32_t seen = 0;\n"
    "    void update(float dt, Entity self) {\n"
    "        auto b = self.getComponent<B>();\n"
    "        if (b) { b.k += 10; } else { seen += 1; }\n"
    "    }\n"
    "}\n"
    "part B {\n"
    "    int32_t pad = 9;\n"
    "    int32_t k = 0;\n"
    "}\n";
static const char* const PAIR3 =
    "namespace q;\n"
    "part A {\n"
    "    int32_t seen = 0;\n"
    "    void update(float dt, Entity self) { seen += 1; }\n"
    "}\n";

static void testHandles(ScriptRuntime& rt, StageRegistry& reg) {
    std::printf("  handles\n");
    ScriptUnit* u = rt.addUnit("hand", ScriptPermissions::modded());
    u->addSource("hand.yrs", HANDLES);
    const bool ok = rt.load(u);
    printDiags(u);
    CHECK(ok);
    if (!ok) { return; }
    const StageRegistry::Part* hp = reg.find("Hp");
    const StageRegistry::Part* shield = reg.find("Shield");
    const StageRegistry::Part* boss = reg.find("Boss");
    CHECK(hp && shield && boss);
    if (!hp || !shield || !boss) { return; }
    // 캐시: 스크립트 부품 줄은 이름만(안 묶인 채로 실림 — 단위가 묶음)
    {
        Array<uint8_t> bytes;
        CHECK(u->module().save(&bytes));
        ScriptModule back;
        CHECK(back.load(bytes.data(), bytes.size(), &rt.api()));
        CHECK(back.partRefCount() == u->module().partRefCount() && back.partRefCount() == 3);
        for (uint32_t i = 0; i < back.partRefCount() && i < u->module().partRefCount(); i++) {
            CHECK(back.partRefModule(i).empty() && back.partRefName(i) == u->module().partRefName(i));
        }
    }
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "Hp" }, { "type": "Boss" } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    probe::readies.clear();
    probe::destroys.clear();
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity x = s.find(StageKey("x"));
        // 1: 꺼내 칸 쓰기·메서드(5 - 1 - 1), 붙이기 + 핸들로 쓰기
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(hp, x, "v") == 3 && at<int32_t>(boss, x, "phase") == 1);
        const String* tag = textAt(hp, x, "tag");
        CHECK(tag && tag->size() == 2 + 16);
        CHECK(at<int32_t>(shield, x, "armor") == 13);
        CHECK(u->strikes() == 0);
        // 2: 떼면 곧바로 빈 핸들, onDestroy 는 훅 끝(그 사이 v 는 1)
        Updator::update(Duration::ms(16));
        CHECK(hp->get(hp->context, x) == nullptr);
        CHECK(probe::readies.size() == 1 && probe::readies[0] == 0);
        CHECK(probe::destroys.size() == 1);
        if (probe::destroys.size() == 1) { CHECK(probe::destroys[0] == 1); }
        // 3: 자기 부품을 떼고 자기 칸을 씀 — 값은 훅 끝까지 그 자리, onDestroy 는 훅 끝(phase 100)
        Updator::update(Duration::ms(16));
        CHECK(boss->get(boss->context, x) == nullptr);
        CHECK(probe::readies.size() == 2);
        if (probe::readies.size() == 2) { CHECK(probe::readies[1] == 100); }
        CHECK(probe::destroys.size() == 2);
        if (probe::destroys.size() == 2) { CHECK(probe::destroys[1] == -100); }
        Updator::update(Duration::ms(16));
        CHECK(probe::readies.size() == 2 && u->strikes() == 0);
        CHECK(at<int32_t>(shield, x, "armor") == 13);
    }
    reap();
    CHECK(probe::destroys.size() == 2);
    CHECK(u->budget().used == 0);

    // 리로드 뒤 핸들: 새 배치(k 앞에 pad)로 찾음, 빠진 부품은 빈 핸들
    ScriptUnit* w = rt.addUnit("pair", ScriptPermissions::modded());
    w->addSource("pair.yrs", PAIR1);
    CHECK(rt.load(w));
    printDiags(w);
    const StageRegistry::Part* pa = reg.find("A");
    const StageRegistry::Part* pb = reg.find("B");
    CHECK(pa && pb);
    if (!pa || !pb) { return; }
    const char* t2 = R"({ "stage": 1, "nodes": [ { "key": "y", "parts": [ { "type": "A" }, { "type": "B" } ] } ] })";
    StageRecord r2;
    CHECK(StageRecord::parse(t2, std::strlen(t2), &r2, &line) == StageRecord::Result::OK);
    {
        Stage s;
        CHECK(s.place(r2, reg));
        const Entity y = s.find(StageKey("y"));
        Updator::update(Duration::ms(16));
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(pb, y, "k") == 2 && at<int32_t>(pa, y, "seen") == 0);
        w->clearSources();
        w->addSource("pair.yrs", PAIR2);
        CHECK(rt.reload(w));
        printDiags(w);
        CHECK(fieldOf(pb, "k") && fieldOf(pb, "k")->offset == 4);
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(pb, y, "k") == 12 && at<int32_t>(pb, y, "pad") == 9);
        w->clearSources();
        w->addSource("pair.yrs", PAIR3);
        CHECK(rt.reload(w));
        CHECK(pb->get(pb->context, y) == nullptr);
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(pa, y, "seen") == 1 && w->strikes() == 0);
        // 판 2 로 되돌림: B 줄이 되살아나고(값은 없음) A 의 핸들이 다시 찾음
        w->clearSources();
        w->addSource("pair.yrs", PAIR2);
        CHECK(rt.reload(w));
        CHECK(pb->add(pb->context, y) != nullptr);
        Updator::update(Duration::ms(16));
        CHECK(at<int32_t>(pb, y, "k") == 10 && at<int32_t>(pa, y, "seen") == 1);
    }
    reap();
    CHECK(w->budget().used == 0);
}

// ---------------------------------------------------------------- ④ 거부

static void testRejects(ScriptRuntime& rt, StageRegistry& reg) {
    std::printf("  rejects\n");
    const size_t parts = reg.partCount();
    const auto contains = [](const ScriptUnit* u, const char* what) {
        for (const String& d : u->diagnostics()) {
            if (d.view().contains(StringView(what, std::strlen(what)))) { return true; }
        }
        return false;
    };
    // 이름 겹침(Spin 은 이미 실음) — 같은 원본에 든 새 부품도 등록되지 않음
    ScriptUnit* dup = rt.addUnit("dup", ScriptPermissions::modded());
    dup->addSource("dup.yrs", "namespace d;\npart Fresh { int32_t a = 1; }\npart Spin { int32_t b = 2; }\n");
    CHECK(!rt.load(dup) && !dup->loaded() && contains(dup, "이미 등록"));
    CHECK(!reg.find("Fresh"));
    // 컴파일 오류
    ScriptUnit* bad = rt.addUnit("bad", ScriptPermissions::modded());
    bad->addSource("bad.yrs", "namespace b;\npart Broken { int32_t a = ; }\n");
    CHECK(!rt.load(bad) && !bad->diagnostics().empty() && contains(bad, "bad.yrs"));
    // 부품 표의 없는 부품
    ScriptUnit* sched = rt.addUnit("sched", ScriptPermissions::modded());
    sched->addSource("s.yrs", "namespace s;\npart Here { int32_t a = 1; }\n");
    sched->setSchedule("Nowhere", 0, 0, Reap::MarkCompact);
    CHECK(!rt.load(sched) && contains(sched, "Nowhere"));
    CHECK(!reg.find("Here"));
    // 두 번 싣기
    ScriptUnit* twice = rt.addUnit("twice", ScriptPermissions::modded());
    twice->addSource("w.yrs", "namespace w;\npart Once { int32_t a = 1; }\n");
    CHECK(rt.load(twice) && !rt.load(twice));
    CHECK(reg.partCount() == parts + 1 && reg.find("Once"));
    CHECK(!rt.load(nullptr));
}

// ---------------------------------------------------------------- 배달·캐시(JR5c)

static const char* const COUNT =
    "namespace c;\n"
    "part Count {\n"
    "    int32_t n = 3;\n"
    "    String tag = \"t\";\n"
    "    void update(float dt, Entity self) { n += 2; }\n"
    "}\n";

/// 따로 된 등록표·런타임에 단위 하나를 싣고(묶음·캐시를 줄 수 있음) 그 모듈 바이트·캐시·장의 Count.n 을 돌려줌.
struct Delivered {
    bool loaded = false;
    bool fromCache = false;
    Array<uint8_t> module;
    Array<uint8_t> cache;
    int32_t n = -1;
    uint64_t sourceHash = 0;
};
static Delivered deliver(const Array<uint8_t>& bundle, const Array<uint8_t>* cache, const ScriptPermissions& perms, const ScriptApiModule* const* mods, uint32_t count) {
    Delivered d;
    StageRegistry reg;
    ScriptRuntime rt(reg, mods, count);
    ScriptUnit* u = rt.addUnit("count", perms);
    CHECK(u->addBundle(bundle.data(), bundle.size()));
    if (cache) { u->setCache(cache->data(), cache->size()); }
    d.loaded = rt.load(u);
    printDiags(u);
    if (!d.loaded) { return d; }
    d.fromCache = u->fromCache();
    d.sourceHash = u->module().sourceHash();
    CHECK(u->module().save(&d.module));
    CHECK(u->saveCache(&d.cache));
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Count" } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    {
        Stage s;
        CHECK(s.place(r, reg));
        const StageRegistry::Part* p = reg.find("Count");
        const Entity a = s.find(StageKey("a"));
        const int32_t* v = p ? static_cast<const int32_t*>(p->get(p->context, a)) : nullptr;
        CHECK(v != nullptr);
        if (v) { d.n = *v; }
    }
    reap();
    return d;
}

static void testDelivery() {
    std::printf("  delivery\n");
    // 묶음 왕복(빈 묶음도)
    ScriptBundle b;
    Array<uint8_t> bytes;
    b.write(&bytes);
    ScriptBundle back;
    CHECK(bytes.size() == 16 && back.read(bytes.data(), bytes.size()) && back.fileCount() == 0);
    b.add("a/count.yrs", COUNT);
    b.add("b.yrs", "namespace c;\nstruct Extra { int32_t q = 1; }\n");
    b.write(&bytes);
    CHECK(back.read(bytes.data(), bytes.size()) && back.fileCount() == 2);
    if (back.fileCount() == 2) {
        CHECK(back.path(0) == "a/count.yrs" && back.text(0) == StringView(COUNT) && back.path(1) == "b.yrs");
    }
    // 깨진 묶음: 아무것도 더하지 않음
    {
        const auto broken = [&](const char* what, Array<uint8_t> v) {
            ScriptBundle x;
            String why;
            const bool ok = x.read(v.data(), v.size(), &why);
            if (ok) { std::printf("    accepted broken bundle: %s\n", what); }
            CHECK(!ok && x.fileCount() == 0 && !why.empty());
        };
        const auto edited = [&](size_t at, uint8_t value) { Array<uint8_t> v = bytes.clone(); v[at] = value; return v; };
        broken("magic", edited(0, 0));
        broken("version", edited(4, 2));
        broken("count up", edited(8, 3));
        broken("signature size", edited(12, 1));
        broken("path length 0", edited(16, 0));
        broken("path NUL", edited(24, 0));
        broken("text NUL", edited(24 + 11, 0));
        Array<uint8_t> cut = bytes.clone();
        cut.popBack();
        broken("cut", static_cast<Array<uint8_t>&&>(cut));
        Array<uint8_t> extra = bytes.clone();
        extra.pushBack(0);
        broken("trailing", static_cast<Array<uint8_t>&&>(extra));
        Array<uint8_t> shortHead = bytes.clone();
        shortHead.resize(10);
        broken("short head", static_cast<Array<uint8_t>&&>(shortHead));
        ScriptBundle dup;
        dup.add("x.yrs", "a");
        dup.add("x.yrs", "b");
        Array<uint8_t> d;
        dup.write(&d);
        broken("duplicate path", static_cast<Array<uint8_t>&&>(d));
        // addBundle 이 거부하면 원본이 안 들어감(이어 load 가 빈 원본으로 — 부품 없음)
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* u = rt.addUnit("broken", ScriptPermissions::modded());
        Array<uint8_t> e = edited(8, 3);
        CHECK(!u->addBundle(e.data(), e.size()) && !u->diagnostics().empty());
        CHECK(rt.load(u) && u->module().partCount() == 0 && !reg.find("Count"));
    }
    // addBundle == addSource
    Array<uint8_t> one;
    {
        ScriptBundle c;
        c.add("count.yrs", COUNT);
        c.write(&one);
    }
    const ScriptPermissions modded = ScriptPermissions::modded();
    const Delivered first = deliver(one, nullptr, modded, MODULES, MODULE_COUNT);
    CHECK(first.loaded && !first.fromCache && first.n == 3 && !first.cache.empty());
    {
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* u = rt.addUnit("count", modded);
        u->addSource("count.yrs", COUNT);
        CHECK(rt.load(u) && u->module().sourceHash() == first.sourceHash);
        Array<uint8_t> m;
        CHECK(u->module().save(&m) && m.size() == first.module.size() && std::memcmp(m.data(), first.module.data(), m.size()) == 0);
        CHECK(!u->fromCache());
        Array<uint8_t> none;
        ScriptUnit* empty = rt.addUnit("none", modded);
        CHECK(!empty->saveCache(&none) && none.empty());   // 싣지 않은 단위
    }
    // 캐시로 다시: 컴파일 없이 같은 모듈·같은 값
    const Delivered again = deliver(one, &first.cache, modded, MODULES, MODULE_COUNT);
    CHECK(again.loaded && again.fromCache && again.n == 3);
    CHECK(again.module.size() == first.module.size() && std::memcmp(again.module.data(), first.module.data(), first.module.size()) == 0);
    CHECK(again.cache.size() == first.cache.size() && std::memcmp(again.cache.data(), first.cache.data(), first.cache.size()) == 0);
    // 열쇠가 어긋나면 조용히 다시 컴파일(같은 결과)
    const auto recompiles = [&](const char* what, const Array<uint8_t>& bundle, const Array<uint8_t>& cache, const ScriptPermissions& perms,
                                const ScriptApiModule* const* mods, uint32_t count) {
        const Delivered d = deliver(bundle, &cache, perms, mods, count);
        if (d.fromCache) { std::printf("    cache used though %s\n", what); }
        CHECK(d.loaded && !d.fromCache && d.n == 3);
    };
    {
        ScriptBundle c;
        String text(COUNT);
        text += " ";
        c.add("count.yrs", text.view());
        Array<uint8_t> changed;
        c.write(&changed);
        recompiles("source changed", changed, first.cache, modded, MODULES, MODULE_COUNT);
        ScriptBundle r;
        r.add("other.yrs", COUNT);
        r.write(&changed);
        recompiles("path changed", changed, first.cache, modded, MODULES, MODULE_COUNT);
    }
    {
        ScriptPermissions narrower = modded.clone();
        narrower.removed.pushBack(String("probe::ready"));
        recompiles("removed symbol", one, first.cache, narrower, MODULES, MODULE_COUNT);
        // 뺀 심볼 수는 같고 이름만 다름(다른 것을 뺀 권한으로 지은 캐시)
        ScriptPermissions other = modded.clone();
        other.removed.pushBack(String("probe::destroyed"));
        const Delivered withOther = deliver(one, nullptr, other, MODULES, MODULE_COUNT);
        CHECK(withOther.loaded && !withOther.cache.empty());
        recompiles("other removed symbol", one, withOther.cache, narrower, MODULES, MODULE_COUNT);
        const Delivered sameOther = deliver(one, &withOther.cache, other, MODULES, MODULE_COUNT);
        CHECK(sameOther.loaded && sameOther.fromCache);
        ScriptPermissions outside = modded.clone();
        outside.outside = true;
        recompiles("outside tag", one, first.cache, outside, MODULES, MODULE_COUNT);
        ScriptPermissions some = modded.clone();
        some.allModules = false;
        some.modules.pushBack(String("core"));
        some.modules.pushBack(String("probe"));
        recompiles("module list", one, first.cache, some, MODULES, MODULE_COUNT);
        // 상한은 열쇠에 들지 않음
        ScriptPermissions limits = modded.clone();
        limits.limits.steps = 5;
        limits.strikes = 9;
        const Delivered d = deliver(one, &first.cache, limits, MODULES, MODULE_COUNT);
        CHECK(d.loaded && d.fromCache);
    }
    recompiles("api table", one, first.cache, modded, MODULES, 1);
    {
        ScriptApiModule probe2 = probe::MODULE;
        probe2.functionCount = 2;
        const ScriptApiModule* const mods2[] = { MODULES[0], &probe2 };
        recompiles("api function", one, first.cache, modded, mods2, 2);
        const ScriptApi a(MODULES, MODULE_COUNT, nullptr), b2(mods2, 2, nullptr), c2(MODULES, MODULE_COUNT, nullptr);
        CHECK(a.fingerprint() != b2.fingerprint() && a.fingerprint() == c2.fingerprint());
    }
    const auto edited = [&](size_t at) { Array<uint8_t> v = first.cache.clone(); v[at] ^= 0x10; return v; };
    recompiles("magic", one, edited(0), modded, MODULES, MODULE_COUNT);
    recompiles("format", one, edited(4), modded, MODULES, MODULE_COUNT);
    recompiles("key", one, edited(8), modded, MODULES, MODULE_COUNT);
    for (size_t at = 16; at < first.cache.size(); at += 37) { recompiles("module byte", one, edited(at), modded, MODULES, MODULE_COUNT); }
    Array<uint8_t> head = first.cache.clone();
    head.resize(16);
    recompiles("head only", one, head, modded, MODULES, MODULE_COUNT);
    Array<uint8_t> nothing;
    recompiles("empty", one, nothing, modded, MODULES, MODULE_COUNT);
}

static void hexBytes(const char* hex, uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        std::sscanf(hex + i * 2, "%2x", &v);
        out[i] = uint8_t(v);
    }
}

static void testSigning() {
    std::printf("  signing\n");
    // Monocypher 는 받은 그대로(RFC 8032 7.1 시험 1: 빈 메시지)
    {
        uint8_t seed[32], pub[32], expect[32], secret[64], sig[64], expectSig[64];
        hexBytes("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed, 32);
        hexBytes("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", expect, 32);
        hexBytes("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", expectSig, 64);
        uint8_t s2[32];
        std::memcpy(s2, seed, 32);
        crypto_ed25519_key_pair(secret, pub, s2);
        CHECK(std::memcmp(pub, expect, 32) == 0);
        crypto_ed25519_sign(sig, secret, nullptr, 0);
        CHECK(std::memcmp(sig, expectSig, 64) == 0);
        CHECK(crypto_ed25519_check(sig, pub, nullptr, 0) == 0);
        ScriptKey k;
        std::memcpy(k.bytes, expect, 32);
        CHECK(ScriptBundle::publicKey(seed) == k);
    }
    uint8_t seedA[32], seedB[32];
    for (uint32_t i = 0; i < 32; i++) { seedA[i] = uint8_t(i * 7 + 1); seedB[i] = uint8_t(255 - i); }
    const ScriptKey keyA = ScriptBundle::publicKey(seedA), keyB = ScriptBundle::publicKey(seedB);
    CHECK(!(keyA == keyB));
    ScriptBundle b;
    b.add("count.yrs", COUNT);
    CHECK(!b.isSigned() && !b.verify(keyA));
    Array<uint8_t> plain;
    b.write(&plain);
    b.sign(seedA);
    CHECK(b.isSigned() && b.verify(keyA) && !b.verify(keyB));
    Array<uint8_t> signedBytes;
    b.write(&signedBytes);
    CHECK(signedBytes.size() == plain.size() + ScriptBundle::SIGNATURE_SIZE);
    CHECK(signedBytes[12] == ScriptBundle::SIGNATURE_SIZE && signedBytes[13] == 0);
    {
        ScriptBundle back;
        CHECK(back.read(signedBytes.data(), signedBytes.size()) && back.isSigned() && back.verify(keyA) && !back.verify(keyB));
        Array<uint8_t> again;
        back.write(&again);
        CHECK(again.size() == signedBytes.size() && std::memcmp(again.data(), signedBytes.data(), again.size()) == 0);
        back.add("more.yrs", "");
        CHECK(!back.isSigned() && !back.verify(keyA));   // 더하면 서명 빠짐
        ScriptBundle p2;
        CHECK(p2.read(plain.data(), plain.size()) && !p2.isSigned());
        p2.sign(seedB);
        CHECK(p2.verify(keyB));
        p2.clear();
        CHECK(!p2.isSigned());
    }
    // 한 바이트 변조: 읽히면 verify 가 거부(머리 magic·판·개수는 읽기에서 걸림)
    {
        uint32_t tried = 0;
        for (size_t at = 0; at < signedBytes.size(); at++) {
            if (at < 12) { continue; }
            Array<uint8_t> v = signedBytes.clone();
            v[at] ^= 0x01;
            ScriptBundle x;
            if (x.read(v.data(), v.size())) {
                tried++;
                if (x.verify(keyA)) { std::printf("    tampered byte %u still verifies\n", unsigned(at)); }
                CHECK(!x.verify(keyA));
            }
        }
        CHECK(tried > 64);   // 경로·글·서명 바이트는 읽힘
        // 서명 칸 32(크기가 틀림)·서명 잘림
        Array<uint8_t> half = signedBytes.clone();
        half[12] = 32;
        half.resize(half.size() - 32);
        ScriptBundle x;
        CHECK(!x.read(half.data(), half.size()) && !x.isSigned());
        Array<uint8_t> cut = signedBytes.clone();
        cut.popBack();
        CHECK(!x.read(cut.data(), cut.size()));
    }
    // 권한 표 signers
    const auto loads = [&](const char* what, const Array<uint8_t>& bundle, const ScriptPermissions& perms, bool bundleOk, bool loadOk) {
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* u = rt.addUnit("count", perms);
        const bool added = u->addBundle(bundle.data(), bundle.size());
        if (added != bundleOk) { std::printf("    %s: addBundle %d\n", what, int(added)); }
        CHECK(added == bundleOk);
        if (!added) { CHECK(!u->diagnostics().empty()); }
        const bool loaded = added && rt.load(u);
        if (loaded != loadOk) { std::printf("    %s: load %d\n", what, int(loaded)); printDiags(u); }
        CHECK(loaded == loadOk);
        CHECK(loadOk == (reg.find("Count") != nullptr));
        reap();
    };
    ScriptPermissions needA = ScriptPermissions::modded();
    needA.signers.pushBack(keyA);
    ScriptPermissions needAB = needA.clone();
    needAB.signers.pushBack(keyB);
    CHECK(needAB.signers.size() == 2 && needAB.signers[0] == keyA && needAB.signers[1] == keyB);
    Array<uint8_t> signedB;
    {
        ScriptBundle c;
        c.add("count.yrs", COUNT);
        c.sign(seedB);
        c.write(&signedB);
    }
    loads("signed A, need A", signedBytes, needA, true, true);
    loads("unsigned, need A", plain, needA, false, false);
    loads("signed B, need A", signedB, needA, false, false);
    loads("signed B, need A or B", signedB, needAB, true, true);
    loads("signed A, no signers", signedBytes, ScriptPermissions::modded(), true, true);
    loads("unsigned, no signers", plain, ScriptPermissions::modded(), true, true);
    // 서명 필수 단위의 addSource 원본은 load 거부(서명 묶음과 섞여도, 맞는 캐시가 있어도)
    const Delivered good = deliver(signedBytes, nullptr, needA, MODULES, MODULE_COUNT);
    CHECK(good.loaded && good.n == 3 && !good.cache.empty());
    const Delivered cached = deliver(signedBytes, &good.cache, needA, MODULES, MODULE_COUNT);
    CHECK(cached.loaded && cached.fromCache);
    {
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* u = rt.addUnit("count", needA);
        u->addSource("count.yrs", COUNT);
        u->setCache(good.cache.data(), good.cache.size());
        CHECK(!rt.load(u) && !u->diagnostics().empty() && !reg.find("Count"));
        ScriptUnit* mixed = rt.addUnit("mixed", needA);
        CHECK(mixed->addBundle(signedBytes.data(), signedBytes.size()));
        mixed->addSource("extra.yrs", "");
        CHECK(!rt.load(mixed) && !reg.find("Count"));
        reap();
    }
}

// ---------------------------------------------------------------- ⑩ 팩 도움 함수

static Array<String> g_packLog;
static void packSink(LogLevel level, const char* line, size_t length, void*) {
    if (level == LogLevel::FAILURE) { g_packLog.pushBack(String(StringView(line, length))); }
}
static bool packLogHas(const char* what) {
    for (const String& l : g_packLog) { if (l.view().contains(StringView(what))) { return true; } }
    return false;
}

/// 메모리 팩(Export 의 writeScriptPack 과 같은 꼴 — 묶음 하나·영역 하나·압축 없음). attachAssetPack 이 복사하지 않아 프로그램 끝까지 둠.
static Array<uint8_t> g_pack;

static void testPackUnits() {
    std::printf("  pack units\n");
    uint8_t seed[ScriptBundle::SEED_SIZE];
    for (uint32_t i = 0; i < ScriptBundle::SEED_SIZE; i++) { seed[i] = uint8_t(i * 11 + 3); }
    struct Item { const char* path; Array<uint8_t> bytes; };
    Item items[3];   // 경로 차례(팩 표는 경로 차례여야 붙음)
    {
        ScriptBundle b;
        b.add("count.yrs", COUNT);
        items[1].path = "scripts/mods.yrscript";
        b.write(&items[1].bytes);
        items[0].path = "scripts/broken.yrscript";
        for (uint32_t i = 0; i < 24; i++) { items[0].bytes.pushBack(uint8_t(i * 37)); }
        ScriptBundle s;
        s.add("signed.yrs", "namespace sg;\npart Signed {\n    int32_t k = 1;\n}\n");
        s.sign(seed);
        items[2].path = "scripts/signed.yrscript";
        s.write(&items[2].bytes);
    }
    Array<uint8_t> paths, region;
    const char bundleName[] = "scripts";
    for (size_t i = 0; i < sizeof(bundleName); i++) { paths.pushBack(uint8_t(bundleName[i])); }
    PackEntry entries[3] = {};
    for (uint32_t i = 0; i < 3; i++) {
        entries[i].type = AssetType::SCRIPT;
        entries[i].pathOffset = uint32_t(paths.size());
        entries[i].pathLength = uint32_t(std::strlen(items[i].path));
        while (region.size() % 8) { region.pushBack(0); }
        entries[i].offset = region.size();
        entries[i].size = items[i].bytes.size();
        for (const char* c = items[i].path; *c; c++) { paths.pushBack(uint8_t(*c)); }
        paths.pushBack(0);
        for (uint8_t v : items[i].bytes) { region.pushBack(v); }
    }
    PackFileHeader h{};
    h.magic = PACK_FILE_MAGIC;
    h.version = PACK_FILE_VERSION;
    h.bundleCount = 1;
    h.regionCount = 1;
    h.entryCount = 3;
    h.pathBytes = uint32_t(paths.size());
    const size_t tableEnd = sizeof(h) + sizeof(PackBundle) + sizeof(PackRegion) + sizeof(entries) + paths.size();
    const size_t regionOffset = (tableEnd + 7) & ~size_t(7);
    h.fileSize = regionOffset + region.size();
    const PackBundle pb{ 0, uint32_t(sizeof(bundleName) - 1), 0, 1 };
    PackRegion pr{};
    pr.codec = PackCodec::NONE;
    pr.offset = regionOffset;
    pr.storedSize = region.size();
    pr.rawSize = region.size();
    g_pack.assign(size_t(h.fileSize), 0);
    uint8_t* w = g_pack.data();
    std::memcpy(w, &h, sizeof(h)); w += sizeof(h);
    std::memcpy(w, &pb, sizeof(pb)); w += sizeof(pb);
    std::memcpy(w, &pr, sizeof(pr)); w += sizeof(pr);
    std::memcpy(w, entries, sizeof(entries)); w += sizeof(entries);
    std::memcpy(w, paths.data(), paths.size());
    std::memcpy(g_pack.data() + regionOffset, region.data(), region.size());
    CHECK(attachAssetPack(g_pack.data(), g_pack.size()));

    // 캐시 폴더: 이 시험만의 자리(임시 폴더 아래, 끝에 / — 앱은 storageFolder(CACHE) 를 줌). writeFileAtomic 은 폴더를 만들지 않아 시험이 만듦.
    std::error_code ec;
    const std::filesystem::path cacheFolder = std::filesystem::temp_directory_path(ec) / "yr_scriptunit_pack";
    std::filesystem::remove_all(cacheFolder, ec);
    std::filesystem::create_directories(cacheFolder, ec);
    const String cacheDir = String(cacheFolder.generic_u8string().c_str()) + "/";
    const String cacheFile = cacheDir + "mods.yrscache";
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(packSink, nullptr, &prevUser);
    const ScriptPermissions mods = ScriptPermissions::modded();
    ScriptPermissions needSigned = ScriptPermissions::modded();
    needSigned.signers.pushBack(ScriptBundle::publicKey(seed));

    // 첫 싣기: Mods(대문자 → 팩 자리 소문자)는 실리고 캐시를 씀, 없는 단위·깨진 묶음은 그 단위만 건너뜀
    {
        g_packLog.clear();
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        const ScriptPackUnit units[] = { { "missing", &mods }, { "Mods", &mods }, { "broken", &mods } };
        CHECK(rt.loadPackUnits(units, 3, cacheDir.view()) == 1);
        CHECK(reg.find("Count") != nullptr && rt.unitCount() == 3);
        CHECK(rt.unitCount() == 3 && rt.unitAt(1)->loaded() && !rt.unitAt(1)->fromCache() && !rt.unitAt(0)->loaded() && !rt.unitAt(2)->loaded());
        CHECK(packLogHas("'missing': not in the attached packs (scripts/missing.yrscript)") && packLogHas("'broken':"));
        Array<uint8_t> cache;
        CHECK(readFile(cacheFile.cStr(), &cache) && !cache.empty());
        reap();
    }
    // 새 런타임: 캐시로(컴파일 없이)
    {
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        const ScriptPackUnit units[] = { { "mods", &mods } };
        CHECK(rt.loadPackUnits(units, 1, cacheDir.view()) == 1 && rt.unitAt(0)->fromCache() && reg.find("Count"));
        reap();
    }
    // 깨진 캐시: 조용히 다시 컴파일하고 고쳐 씀
    {
        Array<uint8_t> cache;
        CHECK(readFile(cacheFile.cStr(), &cache) && cache.size() > 40);
        if (cache.size() > 40) { cache[40] ^= 0x5a; }
        CHECK(writeFileAtomic(cacheFile.cStr(), cache.data(), cache.size()));
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        const ScriptPackUnit units[] = { { "mods", &mods } };
        CHECK(rt.loadPackUnits(units, 1, cacheDir.view()) == 1 && !rt.unitAt(0)->fromCache());
        StageRegistry reg2;
        ScriptRuntime rt2(reg2, MODULES, MODULE_COUNT);
        CHECK(rt2.loadPackUnits(units, 1, cacheDir.view()) == 1 && rt2.unitAt(0)->fromCache());
        reap();
    }
    // 빈 폴더 글: 캐시 없이(파일을 읽거나 쓰지 않음)
    {
        CHECK(removeFile(cacheFile.cStr()));
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        const ScriptPackUnit units[] = { { "mods", &mods } };
        CHECK(rt.loadPackUnits(units, 1) == 1 && !rt.unitAt(0)->fromCache());
        Array<uint8_t> none;
        CHECK(!readFile(cacheFile.cStr(), &none));
        reap();
    }
    // signers: 서명 없는 mods 는 거부, 서명 맞는 signed 는 실림
    {
        g_packLog.clear();
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        const ScriptPackUnit units[] = { { "mods", &needSigned }, { "signed", &needSigned } };
        CHECK(rt.loadPackUnits(units, 2) == 1 && !reg.find("Count") && reg.find("Signed"));
        CHECK(packLogHas("'mods':"));
        reap();
    }
    setLogSink(prev, prevUser);
    std::filesystem::remove_all(cacheFolder, ec);
}

// ---------------------------------------------------------------- ⑪ 권한 정책
static void testPolicy() {
    std::printf("policy\n");
    // 시험 키: RFC 8032 시험 1 의 공개 키
    const char* KEY = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
    const String text = String(R"({"version": 1, "name": "x", "units": {
        "mods":  { "folder": "mods", "mode": "interpreted", "permissions": { "steps": 500, "depth": 7, "timeMs": 3, "memory": 4096, "strikes": 2, "removed": ["yr::log"] } },
        "event": { "folder": "event", "mode": "interpreted", "permissions": { "base": "delivered", "signed": true, "modules": ["math", "time"] } },
        "plain": { "folder": "plain", "mode": "interpreted" },
        "hard":  { "folder": "code", "mode": "hard", "refs": ["engine"] } },
      "parts": { "Spin": { "period": 0 } },
      "scriptSigners": [")") + KEY + R"(", ")" + "D75A980182B10AB7D54BFED3C964073A0EE172F3DAA62325AF021A68F707511A" + R"("] })";
    ScriptPolicy policy;
    String error;
    CHECK(ScriptPolicy::parse(text.view(), &policy, &error));
    if (!error.empty()) { std::printf("  %s\n", error.cStr()); }
    CHECK(policy.signers().size() == 2 && policy.signers()[0] == policy.signers()[1] && policy.signers()[0].bytes[0] == 0xd7 && policy.signers()[0].bytes[31] == 0x1a);
    const ScriptPermissions modded = ScriptPermissions::modded();
    const ScriptPermissions mods = policy.permissionsFor("mods");
    CHECK(mods.allModules && !mods.outside && mods.limits.steps == 500 && mods.limits.depth == 7 && mods.limits.timeNs == 3000000 && mods.memory == 4096 && mods.strikes == 2);
    CHECK(mods.removed.size() == 1 && mods.removed[0].view() == "yr::log" && mods.signers.empty());
    const ScriptPermissions event = policy.permissionsFor("event");
    CHECK(!event.allModules && event.modules.size() == 2 && event.moduleOpen("math") && !event.moduleOpen("scene") && event.outside);
    CHECK(event.limits.steps == 0 && event.memory == 0 && event.strikes == 0 && event.signers.size() == 2);
    for (const char* name : { "plain", "hard", "missing" }) {
        const ScriptPermissions q = policy.permissionsFor(name);
        CHECK(q.allModules == modded.allModules && q.outside == modded.outside && q.limits.steps == modded.limits.steps && q.limits.depth == modded.limits.depth
              && q.memory == modded.memory && q.strikes == modded.strikes && q.signers.empty() && q.removed.empty());
    }
    // signed 표: addSource 원본은 거부, 서명 묶음은 실림
    {
        uint8_t seed[32];
        hexBytes("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed, 32);
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        const char* SRC = "namespace pc;\npart PolicyCount {\n    int32_t n = 0;\n    void update(float dt, Entity self) { n += 1; }\n}\n";
        ScriptUnit* raw = rt.addUnit("event", event);
        raw->addSource("count.yrs", SRC);
        CHECK(!rt.load(raw) && !reg.find("PolicyCount"));
        ScriptBundle b;
        b.add("count.yrs", SRC);
        b.sign(seed);
        Array<uint8_t> bytes;
        b.write(&bytes);
        ScriptUnit* signedUnit = rt.addUnit("event", policy.permissionsFor("event"));
        CHECK(signedUnit->addBundle(bytes.data(), bytes.size()));
        CHECK(rt.load(signedUnit) && reg.find("PolicyCount"));
        printDiags(signedUnit);
        reap();
    }
    // 다른 칸·빈 글 꼴
    CHECK(ScriptPolicy::parse("{}", &policy, &error) && policy.signers().empty() && policy.permissionsFor("mods").limits.steps == modded.limits.steps);
    // 틀린 꼴: out 은 그대로
    CHECK(ScriptPolicy::parse(text.view(), &policy, &error));
    const char* BAD[] = {
        "[]",
        "{ broken",
        R"({"units": []})",
        R"({"units": {"a": {"permissions": 3}}})",
        R"({"units": {"a": {"permissions": {"base": "god"}}}})",
        R"({"units": {"a": {"permissions": {"stepz": 1}}}})",
        R"({"units": {"a": {"permissions": {"steps": -1}}}})",
        R"({"units": {"a": {"permissions": {"steps": 1.5}}}})",
        R"({"units": {"a": {"permissions": {"depth": 4294967296}}}})",
        R"({"units": {"a": {"permissions": {"timeMs": 9223372036855}}}})",
        R"({"units": {"a": {"permissions": {"outside": 1}}}})",
        R"({"units": {"a": {"permissions": {"modules": "math"}}}})",
        R"({"units": {"a": {"permissions": {"removed": [""]}}}})",
        R"({"units": {"a": {"permissions": {"signed": true}}}})",
        R"({"scriptSigners": "d75a"})",
        R"({"scriptSigners": ["d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f70751"]})",
        R"({"scriptSigners": ["g75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"]})",
    };
    for (const char* bad : BAD) {
        error.clear();
        CHECK(!ScriptPolicy::parse(bad, &policy, &error) && !error.empty());
        CHECK(policy.signers().size() == 2 && policy.permissionsFor("mods").limits.steps == 500);
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("unit/scriptunit\n");
    {
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        testLoad(rt, reg);
        testDemote(rt, reg);
        testDemoteMany(rt, reg);
        testRejects(rt, reg);
        testReload(rt, reg);
        testHandles(rt, reg);
        reap();
    }
    testDelivery();
    testSigning();
    testPackUnits();
    testPolicy();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
