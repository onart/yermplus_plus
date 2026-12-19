// 가둠 모음(spec-51 JR6b) 단위 시험. tests/unit/scriptjail/build.bat 이 MSVC 로 직접 빌드합니다.
// 해석 단위가 탈출을 시도하면 잡히고 게임은 계속되는지 봅니다. 시도마다 새 등록표·런타임에 두 단위를 싣습니다:
//   증인 단위(배달 권한, 부품 Witness — 프레임마다 ticks += 1)와 시도 단위(모드 권한 + 시험 상한, strikes 2 — 부품 Calm·Escape).
// ① 실행 중 시도(장: 증인 노드 w, 시도 노드 x[Transform·Calm·Escape], 다른 노드 y[Transform·Calm]):
//    무한 루프(단계 상한)·무한 루프(시간 상한, 단계 끔)·깊은 재귀(깊이 상한)·큰 프레임 재귀(스택, 깊이 끔)·부름 들머리부터 스택보다 큰
//    프레임(작은 VM 스택)·할당 폭탄(String 두 배씩, 단위 메모리)·뗀 스크립트 부품 핸들·뗀 빌트인 부품 핸들·죽인 엔티티의 부품 핸들·
//    엔진 포인터 칸 null(손 모듈 jail::box() 가 주는 값의 inner — 엔진 표에서는 모델 RenderItem 의 item 같은 자리).
//    판정: 증인이 모든 프레임에 돌고(ticks == 프레임 수), 시도 단위는 위반 셋째(strikes 2 를 넘음)에 내림·그 뒤 훅 안 부름(Calm 멈춤),
//    FAILURE 로그에 기대한 까닭(step limit 등), 장을 내린 뒤 단위 메모리 0.
// ② 컴파일에서 막는 시도(싣기 false·등록 없음·진단에 까닭, 권한을 열면 같은 원본이 실리는 짝 대조): 닫힌 모듈·뺀 심볼(메서드·함수)·바깥 꼬리표
//    (손 모듈 jail 의 YR_SCRIPT_OUTSIDE 함수 — 지금 엔진 표에는 바깥 꼬리표가 없음), 빌림 새기기(지역 참조·참조 반환·참조 칸·참조 잡기).
// 배열 범위 밖: 해석 언어에 배열·첨자 연산이 없어 시도할 길이 없음(해당 없음 — 생기면 여기에 더함).
// 엔진 API 는 실제 gen 표(core·time·math·log·scene)와 손 모듈 jail.

#include "../../../src/script/yr_script_runtime.h"
#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- FAILURE 로그 모음

static Array<String> g_failures;
static void sink(LogLevel level, const char* line, size_t length, void*) {
    if (level == LogLevel::FAILURE) { g_failures.pushBack(String(StringView(line, length))); }
}
static bool failureHas(const char* what) {
    for (const String& l : g_failures) {
        if (l.view().contains(StringView(what))) { return true; }
    }
    return false;
}

// ---------------------------------------------------------------- 손 모듈 jail(바깥 꼬리표 함수)

namespace jail {
    int32_t touched = 0;
    void touch(int32_t v) { touched += v; }
    /// 포인터 칸이 빈 값(엔진 칸 null 따라가기 시도 — PCHECK).
    struct Inner { int32_t v = 7; };
    struct Box { Inner* inner = nullptr; };
    Box box() { return Box{}; }
    const ScriptApiType TYPES[] = {
        { "jail::Inner", "struct", "", sizeof(Inner), alignof(Inner), scriptapi::TypeOf<Inner>::ops(), &typeId<Inner>, scriptapi::TypeOf<Inner>::flags(false) },
        { "jail::Box", "struct", "", sizeof(Box), alignof(Box), scriptapi::TypeOf<Box>::ops(), &typeId<Box>, scriptapi::TypeOf<Box>::flags(false) },
    };
    const ScriptApiField FIELDS[] = {
        { "jail::Box", "inner", "Inner *", +[](void* o) -> void* { return &static_cast<Box*>(o)->inner; } },
        { "jail::Inner", "v", "int32_t", +[](void* o) -> void* { return &static_cast<Inner*>(o)->v; } },
    };
    const ScriptApiFunction FUNCTIONS[] = {
        { "", "jail::touch", "void (int32_t)", scriptapi::Thunk<&touch>::get(), ScriptApiFunction::OUTSIDE },
        { "", "jail::box", "Box ()", scriptapi::Thunk<&box>::get(), 0 },
    };
    const ScriptApiModule MODULE = { "jail", TYPES, 2, FIELDS, 2, FUNCTIONS, 2 };
}

namespace yr {
    extern const ScriptApiModule YRS_API_core;
    extern const ScriptApiModule YRS_API_time;
    extern const ScriptApiModule YRS_API_math;
    extern const ScriptApiModule YRS_API_log;
    extern const ScriptApiModule YRS_API_scene;
}
static const ScriptApiModule* const MODULES[] = { &YRS_API_core, &YRS_API_time, &YRS_API_math, &YRS_API_log, &YRS_API_scene, &jail::MODULE };
static constexpr uint32_t MODULE_COUNT = uint32_t(sizeof(MODULES) / sizeof(MODULES[0]));

// ---------------------------------------------------------------- 시험 머티리얼(GPU 없이 — registerParts 의 형식)

struct TestMaterial : Material {};

namespace yr {
    template<> struct AssetLoader<TestMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&&, Staged*, uint32_t*) { return true; }
        template<bool MT> static bool create(Staged&&, const detail::AssetDepsOf<MT>&, TestMaterial*, uint32_t*) { return true; }
    };
}

// ---------------------------------------------------------------- 도움

/// 지운 부품·엔티티를 걷음(MarkCompact 는 update 몇 번 뒤).
static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}
static void printDiags(const ScriptUnit* u) {
    for (const String& d : u->diagnostics()) { std::printf("      %s\n", d.cStr()); }
}
static bool diagHas(const ScriptUnit* u, const char* what) {
    for (const String& d : u->diagnostics()) {
        if (d.view().contains(StringView(what))) { return true; }
    }
    return false;
}
/// 부품 p 의 int32_t 칸(없으면 -1).
static int32_t intAt(const StageRegistry::Part* p, const Entity& e, const char* field) {
    if (!p) { return -1; }
    for (const StageFieldDesc& f : p->fields) {
        if (f.name.view() != StringView(field)) { continue; }
        const void* part = p->get(p->context, e);
        if (!part) { return -1; }
        int32_t v = 0;
        std::memcpy(&v, static_cast<const char*>(part) + f.offset, sizeof(v));
        return v;
    }
    return -1;
}

static const char* const WITNESS =
    "namespace w;\n"
    "part Witness {\n"
    "    int32_t ticks = 0;\n"
    "    void update(float dt, Entity self) { ticks += 1; }\n"
    "}\n";

/// 시도 단위의 머리(Calm — 내림 전까지 프레임마다 ticks += 1). 꼬리에 part Escape 가 붙음.
static const char* const CALM =
    "namespace j;\n"
    "use scene;\n"
    "use math;\n"
    "use jail;\n"
    "part Calm {\n"
    "    int32_t ticks = 0;\n"
    "    void update(float dt, Entity self) { ticks += 1; }\n"
    "}\n";

static const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
    { "key": "w", "parts": [ { "type": "Witness" } ] },
    { "key": "x", "parts": [ { "type": "Transform" }, { "type": "Calm" }, { "type": "Escape", "other": "@y" } ] },
    { "key": "y", "parts": [ { "type": "Transform" }, { "type": "Calm" } ] } ] })";

// ---------------------------------------------------------------- ① 실행 중 시도

struct RunCase {
    const char* name;
    /// part Escape(칸 Entity other 를 가져야 함 — 장이 y 를 넣음).
    const char* escape;
    /// 시도 단위 상한(0 은 끔).
    uint64_t steps;
    uint32_t depth;
    int64_t timeNs;
    int64_t memory;
    /// VM 스택(0 이면 기본 256 KiB).
    uint32_t stackBytes;
    /// FAILURE 로그에 있어야 할 까닭.
    const char* expect;
};

static const RunCase RUN_CASES[] = {
    { "infinite loop (steps)",
      "part Escape {\n"
      "    Entity other;\n"
      "    int32_t n = 0;\n"
      "    void update(float dt, Entity self) { while (true) { n += 1; } }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "step limit" },
    { "infinite loop (time, steps off)",
      "part Escape {\n"
      "    Entity other;\n"
      "    int32_t n = 0;\n"
      "    void update(float dt, Entity self) { for (;;) { n = n * 3 + 1; } }\n"
      "}\n",
      0, 64, 2000000, 1 << 20, 0, "time limit" },
    { "deep recursion (depth)",
      "int32_t down(int32_t k) { return down(k + 1) + 1; }\n"
      "part Escape {\n"
      "    Entity other;\n"
      "    int32_t n = 0;\n"
      "    void update(float dt, Entity self) { n = down(0); }\n"
      "}\n",
      0, 64, 0, 1 << 20, 0, "depth limit" },
    { "big-frame recursion (stack, depth off)",
      "float heavy(float k) {\n"
      "    vec4 a = vec4(k, 1, 2, 3);\n"
      "    vec4 b = a * 2.0;\n"
      "    vec4 c = a + b;\n"
      "    vec4 d = c - a;\n"
      "    return heavy(k + d.x) + a.y + b.z + c.w;\n"
      "}\n"
      "part Escape {\n"
      "    Entity other;\n"
      "    float n = 0;\n"
      "    void update(float dt, Entity self) { n = heavy(1); }\n"
      "}\n",
      0, 0, 0, 1 << 20, 0, "stack limit" },
    { "frame larger than the VM stack at entry",
      "part Escape {\n"
      "    Entity other;\n"
      "    float n = 0;\n"
      "    void update(float dt, Entity self) {\n"
      "        vec4 a = vec4(1, 2, 3, 4); vec4 b = a; vec4 c = a; vec4 d = a; vec4 e = a; vec4 f = a; vec4 g = a; vec4 h = a;\n"
      "        vec4 i = a; vec4 j = a; vec4 k = a; vec4 l = a; vec4 m = a; vec4 o = a; vec4 p = a; vec4 q = a;\n"
      "        n = (a + b + c + d + e + f + g + h + i + j + k + l + m + o + p + q).x;\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 192, "stack limit" },
    { "allocation bomb (memory)",
      "part Escape {\n"
      "    Entity other;\n"
      "    int32_t n = 0;\n"
      "    void update(float dt, Entity self) {\n"
      "        String s = \"0123456789abcdef\";\n"
      "        while (true) { s += s; n += 1; }\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "memory limit" },
    { "removed script part handle",
      "part Escape {\n"
      "    Entity other;\n"
      "    void update(float dt, Entity self) {\n"
      "        auto h = other.getComponent<Calm>();\n"
      "        other.removeComponent<Calm>();\n"
      "        h.ticks += 1000;\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "null access" },
    { "removed builtin part handle",
      "part Escape {\n"
      "    Entity other;\n"
      "    void update(float dt, Entity self) {\n"
      "        auto t = other.getComponent<yr::StageTransform>();\n"
      "        other.removeComponent<yr::StageTransform>();\n"
      "        t.transform.setLocalPosition(vec3(1, 2, 3));\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "null access" },
    { "destroyed entity's part handle",
      "part Escape {\n"
      "    Entity other;\n"
      "    bool gone = false;\n"
      "    void update(float dt, Entity self) {\n"
      "        if (!gone) { other.destroy(); gone = true; }\n"
      "        auto h = other.getComponent<Calm>();\n"
      "        h.ticks += 1000;\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "null access" },
    { "null engine pointer field",
      "part Escape {\n"
      "    Entity other;\n"
      "    bool d = false;\n"
      "    void update(float dt, Entity self) {\n"
      "        d = jail::box().inner.v == 7;\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "null access" },
    { "null engine pointer field (whole value)",
      "part Escape {\n"
      "    Entity other;\n"
      "    int32_t n = 0;\n"
      "    void update(float dt, Entity self) {\n"
      "        jail::Inner i = clone(jail::box().inner);\n"
      "        n = i.v;\n"
      "    }\n"
      "}\n",
      200000, 64, 0, 1 << 20, 0, "null access" },
};

static constexpr int RUN_FRAMES = 8;

static void runCase(const RunCase& c) {
    std::printf("  run: %s\n", c.name);
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    ScriptRuntime rt(reg, MODULES, MODULE_COUNT, c.stackBytes ? c.stackBytes : 256u * 1024u);
    ScriptUnit* witness = rt.addUnit("witness", ScriptPermissions::delivered());
    witness->addSource("witness.yrs", WITNESS);
    ScriptPermissions perm = ScriptPermissions::modded();
    perm.limits.steps = c.steps;
    perm.limits.depth = c.depth;
    perm.limits.timeNs = c.timeNs;
    perm.memory = c.memory;
    perm.strikes = 2;
    ScriptUnit* u = rt.addUnit("escape", perm);
    u->addSource("escape.yrs", String(CALM) + c.escape);
    const bool loaded = rt.load(witness) && rt.load(u);
    if (!loaded) {
        printDiags(witness);
        printDiags(u);
    }
    CHECK(loaded);
    if (!loaded) { return; }
    const StageRegistry::Part* w = reg.find("Witness");
    const StageRegistry::Part* calm = reg.find("Calm");
    CHECK(w && calm && reg.find("Escape"));
    if (!w || !calm) { return; }
    StageRecord r;
    uint32_t line = 0;
    CHECK(StageRecord::parse(STAGE_TEXT, std::strlen(STAGE_TEXT), &r, &line) == StageRecord::Result::OK);
    g_failures.clear();
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity we = s.find(StageKey("w")), xe = s.find(StageKey("x"));
        bool witnessOk = true;
        int32_t calmAtDemote = -1;
        for (int f = 1; f <= RUN_FRAMES; ++f) {
            Updator::update(Duration::ms(16));
            witnessOk = witnessOk && intAt(w, we, "ticks") == f;
            if (u->demoted() && calmAtDemote < 0) { calmAtDemote = intAt(calm, xe, "ticks"); }
        }
        CHECK(witnessOk);   // 게임은 계속: 다른 단위는 매 프레임
        CHECK(u->demoted() && u->strikes() == 3);
        // 내림 뒤 시도 단위의 훅은 불리지 않음(같은 단위 Calm 도 멈춤), 내림 전에는 돌았음
        CHECK(calmAtDemote >= 1 && intAt(calm, xe, "ticks") == calmAtDemote);
        CHECK(failureHas(c.expect) && failureHas("demoted"));
        if (!failureHas(c.expect)) {
            for (const String& l : g_failures) { std::printf("      log: %s", l.cStr()); }
        }
        CHECK(!witness->demoted() && witness->strikes() == 0);
    }
    reap();
    CHECK(u->budget().used == 0 && witness->budget().used == 0);
}

// ---------------------------------------------------------------- ② 컴파일에서 막는 시도

struct RejectCase {
    const char* name;
    const char* source;   // part Reject 를 가짐
    /// 막는 권한 표 꼴: 0 = 모드, 1 = 모드 + math 만 닫음, 2 = 모드 + yr::quat::rotation(메서드) 뺌, 4 = 모드 + yr::sqrt(함수) 뺌.
    int perm;
    /// 짝 대조: 이 권한 꼴로는 같은 원본이 실려야 함(-1 이면 대조 없음 — 언어가 막는 꼴). 3 = 배달.
    int control;
    /// 진단에 있어야 할 글.
    const char* expect;
};

static const RejectCase REJECT_CASES[] = {
    { "closed module",
      "namespace k;\nuse math;\npart Reject {\n    quat q;\n    void update(float dt, Entity self) { q = yr::quat::rotation(vec3(0, 1, 0), dt); }\n}\n",
      1, 0, "math" },
    { "removed symbol",
      "namespace k;\nuse math;\npart Reject {\n    quat q;\n    void update(float dt, Entity self) { q = yr::quat::rotation(vec3(0, 1, 0), dt); }\n}\n",
      2, 0, "rotation" },
    { "removed free function",
      "namespace k;\nuse math;\npart Reject {\n    float v = 4;\n    void update(float dt, Entity self) { v = yr::sqrt(v); }\n}\n",
      4, 0, "sqrt" },
    { "outside tag",
      "namespace k;\nuse jail;\npart Reject {\n    void update(float dt, Entity self) { jail::touch(1); }\n}\n",
      0, 3, "touch" },
    { "local reference",
      "namespace k;\npart Reject {\n    int32_t n = 0;\n    void update(float dt, Entity self) { int32_t& r = n; r += 1; }\n}\n",
      0, -1, "'&'" },
    { "reference return",
      "namespace k;\nint32_t& pick(int32_t& a) { return a; }\npart Reject {\n    int32_t n = 0;\n    void update(float dt, Entity self) { pick(n) += 1; }\n}\n",
      0, -1, "함수 이름" },
    { "reference field",
      "namespace k;\nstruct Keep { int32_t& r; }\npart Reject {\n    int32_t n = 0;\n}\n",
      0, -1, "멤버 이름" },
    { "reference capture",
      "namespace k;\npart Reject {\n    int32_t n = 0;\n    void update(float dt, Entity self) { auto f = [&n]() { n += 1; }; f(); }\n}\n",
      0, -1, "참조 잡기" },
};

static ScriptPermissions permOf(int kind) {
    if (kind == 3) { return ScriptPermissions::delivered(); }
    ScriptPermissions p = ScriptPermissions::modded();
    if (kind == 1) {
        p.allModules = false;
        p.modules.pushBack(String("scene"));
        p.modules.pushBack(String("jail"));
    }
    if (kind == 2) { p.removed.pushBack(String("yr::quat::rotation")); }
    if (kind == 4) { p.removed.pushBack(String("yr::sqrt")); }
    return p;
}

static void rejectCase(const RejectCase& c) {
    std::printf("  reject: %s\n", c.name);
    {
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* u = rt.addUnit("reject", permOf(c.perm));
        u->addSource("reject.yrs", c.source);
        const bool loaded = rt.load(u);
        CHECK(!loaded && !u->loaded() && !reg.find("Reject"));
        CHECK(!u->diagnostics().empty() && diagHas(u, "reject.yrs") && diagHas(u, c.expect));
        printDiags(u);
    }
    if (c.control < 0) { return; }
    StageRegistry reg;
    ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
    ScriptUnit* u = rt.addUnit("control", permOf(c.control));
    u->addSource("reject.yrs", c.source);
    const bool loaded = rt.load(u);
    if (!loaded) { printDiags(u); }
    CHECK(loaded && reg.find("Reject"));   // 같은 원본이 권한을 열면 실림 — 막은 것은 권한
}

// ---------------------------------------------------------------- 바깥 꼬리표 대조: 배달 권한이면 실제로 불림

static void outsideRuns() {
    std::printf("  outside call under delivered\n");
    StageRegistry reg;
    ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
    ScriptUnit* u = rt.addUnit("outside", ScriptPermissions::delivered());
    u->addSource("o.yrs", "namespace o;\nuse jail;\npart Out {\n    void update(float dt, Entity self) { jail::touch(1); }\n}\n");
    CHECK(rt.load(u));
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Out" } ] } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    jail::touched = 0;
    {
        Stage s;
        CHECK(s.place(r, reg));
        Updator::update(Duration::ms(16));
        Updator::update(Duration::ms(16));
        CHECK(jail::touched == 2 && u->strikes() == 0);   // 장을 내리기 전(걷기 전 update 한 번이 더 부름)
    }
    reap();
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("unit/scriptjail\n");
    setLogSink(&sink, nullptr);
    for (const RunCase& c : RUN_CASES) { runCase(c); }
    for (const RejectCase& c : REJECT_CASES) { rejectCase(c); }
    outsideRuns();
    // 시도가 모두 끝난 뒤에도 새 장이 그대로 돎(게임은 계속)
    {
        std::printf("  after all\n");
        StageRegistry reg;
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* witness = rt.addUnit("witness", ScriptPermissions::modded());
        witness->addSource("witness.yrs", WITNESS);
        CHECK(rt.load(witness));
        StageRecord r;
        uint32_t line = 0;
        const char* text = R"({ "stage": 1, "nodes": [ { "key": "w", "parts": [ { "type": "Witness" } ] } ] })";
        CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
        {
            Stage s;
            CHECK(s.place(r, reg));
            for (int f = 0; f < 5; ++f) { Updator::update(Duration::ms(16)); }
            CHECK(intAt(reg.find("Witness"), s.find(StageKey("w")), "ticks") == 5 && witness->strikes() == 0);
        }
        reap();
    }
    setLogSink(nullptr, nullptr);
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
