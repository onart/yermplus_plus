// 해석 단위 엔진 API(spec-51 JR4) 엔진 링크 단위 시험. tests/unit/scriptapi/build.bat 이 MSVC 로 직접 빌드합니다.
//   실제 구운 표(src/script/gen 의 core·time·math·log·scene — asset 은 그래픽스 앞면 함수를 실제로 부르므로 GPU 없는 이 시험에서는 빼고,
//   그 표의 컴파일은 엔진 빌드가 봄)와 빌트인 부품 등록표(StageSceneContext::registerParts)로 견본 부품 Orbit·Turn
//   원본을 ScriptCompiler 로 짓고, 장에 놓은 노드의 Entity 로 "Orbit::update"·"Turn::update" 를 불러 Transform 회전을
//   quat::rotation 과 비트까지 맞댐(getComponent → PGET, StageTransform::transform 포인터 칸 → NFIELD·PCHECK, 엔진 메서드 → NCALL).
//   Transform 없는 노드는 핸들이 비어 돌지 않음(PHAS), 엔진 표로 save → load 다시 묶기, 표의 모든 함수 줄이 연결 함수를 가졌는지
//   (생성기가 못 짓는 시그니처를 걸렀는지), 이름이 겹치지 않는지.
//   빌트인 부품 addComponent·removeComponent(JR5b-2): 붙이면 엔진 쪽에서도 붙어 있고, 떼면 곧바로 빈 핸들.
// GPU 가 없으므로 그래픽스 앞면 함수는 tests/unit/stage/fake_gfx.cpp 의 가짜가 정의합니다.

#include "../../../src/script/yr_script_compiler.h"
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

static String readFile(const char* path) {
    String s;
    FILE* f = std::fopen(path, "rb");
    if (!f) { return s; }
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) { s += StringView(buf, n); }
    std::fclose(f);
    return s;
}

/// 지운 부품·엔티티를 걷음(MarkCompact 는 update 몇 번 뒤).
static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

static bool sameBits(const void* a, const void* b, size_t bytes) { return std::memcmp(a, b, bytes) == 0; }

/// 견본 부품의 칸(원본의 선언 차례 — 컴파일러가 C++ 와 같은 배치로 둠).
struct OrbitMem {
    float speed;
    vec3 axis;
    float angle;
};
struct TurnMem {
    vec3 axis;
    float step;
    int32_t turns;
    int32_t ticks;
};

/// 훅 부르기: 칸 0 = 부품 포인터, dt, Entity(비싼 값 — 빌림 포인터 칸).
static ScriptStatus callHook(ScriptVm& vm, const ScriptModule& m, uint32_t f, void* part, float dt, const Entity* e, ScriptBudget* budget) {
    uint64_t args[3] = {};
    std::memcpy(&args[0], &part, sizeof(part));
    std::memcpy(&args[1], &dt, 4);
    std::memcpy(&args[2], &e, sizeof(e));
    return vm.call(m, f, args, sizeof(args), nullptr, ScriptLimits{}, budget);
}

static uint32_t findHook(const ScriptModule& m, const char* name) {
    const uint32_t f = m.findFunction(StringView(name, std::strlen(name)));
    if (f == ~0u) { std::printf("  no function %s\n", name); }
    CHECK(f != ~0u);
    return f;
}

namespace yr {
    extern const ScriptApiModule YRS_API_core;
    extern const ScriptApiModule YRS_API_time;
    extern const ScriptApiModule YRS_API_math;
    extern const ScriptApiModule YRS_API_log;
    extern const ScriptApiModule YRS_API_scene;
}
static const ScriptApiModule* const MODULES[] = { &YRS_API_core, &YRS_API_time, &YRS_API_math, &YRS_API_log, &YRS_API_scene };

static const ScriptApiModule* const* testModules(uint32_t* count) {
    *count = uint32_t(sizeof(MODULES) / sizeof(MODULES[0]));
    return MODULES;
}

static void testTables() {
    std::printf("  tables\n");
    uint32_t count = 0;
    const ScriptApiModule* const* mods = testModules(&count);
    CHECK(count >= 2);
    CHECK(StringView(mods[0]->name) == "core");
    uint32_t functions = 0, noThunk = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const ScriptApiModule& m = *mods[i];
        for (uint32_t j = i + 1; j < count; ++j) { CHECK(StringView(m.name) != StringView(mods[j]->name)); }
        for (uint32_t k = 0; k < m.functionCount; ++k) {
            ++functions;
            if (!m.functions[k].thunk) {
                ++noThunk;
                std::printf("    no thunk: %s %s::%s %s\n", m.name, m.functions[k].owner, m.functions[k].name, m.functions[k].type);
            }
        }
        for (uint32_t k = 0; k < m.fieldCount; ++k) { CHECK(m.fields[k].address != nullptr); }
        for (uint32_t k = 0; k < m.typeCount; ++k) {
            const ScriptApiType& t = m.types[k];
            CHECK(t.size > 0 && t.align > 0 && (t.align & (t.align - 1)) == 0);
            CHECK(t.typeId != nullptr);
        }
    }
    std::printf("    %u modules, %u functions, %u without thunk\n", count, functions, noThunk);
    CHECK(noThunk == 0);   // 생성기가 칸 꼴에 못 드는 시그니처를 걸렀어야 함
}

static void testSamples(const StageRegistry& reg, const char* orbitPath, const char* turnPath) {
    std::printf("  samples\n");
    uint32_t count = 0;
    const ScriptApiModule* const* mods = testModules(&count);
    const ScriptApi api(mods, count, &reg);
    const String orbitText = readFile(orbitPath), turnText = readFile(turnPath);
    CHECK(orbitText.size() > 0 && turnText.size() > 0);
    ScriptCompiler sc;
    sc.setApi(&api, ScriptPermissions::modded());
    sc.addSource("orbit.yrs", orbitText.view());
    sc.addSource("turn.yrs", turnText.view());
    ScriptModule m;
    const bool ok = sc.compile(&m);
    for (const String& d : sc.diagnostics()) { std::printf("    %s\n", d.cStr()); }
    CHECK(ok);
    if (!ok) { return; }
    const uint32_t orbit = findHook(m, "Orbit::update"), turn = findHook(m, "Turn::update");
    if (orbit == ~0u || turn == ~0u) { return; }

    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "pillar", "parts": [ { "type": "Transform", "position": [1, 2, 3] } ] },
        { "key": "bare" } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity pillar = s.find(StageKey("pillar"));
        const Entity bare = s.find(StageKey("bare"));
        CHECK(pillar.isAlive() && bare.isAlive());
        const auto t = pillar.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        CHECK(t && t->transform);
        if (!t || !t->transform) { return; }
        ScriptVm vm(1 << 16);
        ScriptBudget budget;

        // Orbit: angle += speed * dt, 회전 = quat::rotation(axis, angle)
        OrbitMem o{ 1.5f, vec3(0.0f, 1.0f, 0.0f), 0.0f };
        const vec3 axis = vec3(0.3f, 0.8f, -0.2f).normal();
        o.axis = axis;
        float angle = 0.0f;
        const float dts[] = { 0.016f, 0.033f, 0.1f, 0.0f, 1.25f };
        for (float dt : dts) {
            CHECK(callHook(vm, m, orbit, &o, dt, &pillar, &budget) == ScriptStatus::OK);
            angle += o.speed * dt;
            CHECK(o.angle == angle);
            const quat want = quat::rotation(axis, angle);
            const quat got = t->transform->getLocalRotation();
            CHECK(sameBits(&got, &want, sizeof(quat)));
        }
        CHECK(budget.used == 0);
        // 위치는 그대로
        CHECK(t->transform->getLocalPosition().x == 1.0f && t->transform->getLocalPosition().z == 3.0f);

        // Transform 없는 노드: 핸들이 비어 아무것도 안 함(각도만 셈)
        const float before = o.angle;
        CHECK(callHook(vm, m, orbit, &o, 0.5f, &bare, &budget) == ScriptStatus::OK);
        CHECK(o.angle == before + o.speed * 0.5f);

        // Turn: turns 번까지만 step 씩
        TurnMem tm{ vec3(1.0f, 0.0f, 0.0f), 0.25f, 3, 0 };
        for (int i = 0; i < 6; ++i) {
            CHECK(callHook(vm, m, turn, &tm, 0.016f, &pillar, &budget) == ScriptStatus::OK);
            const int32_t ticks = i + 1 < 3 ? i + 1 : 3;
            CHECK(tm.ticks == ticks);
            const quat want = quat::rotation(tm.axis, tm.step * float(ticks));
            const quat got = t->transform->getLocalRotation();
            CHECK(sameBits(&got, &want, sizeof(quat)));
        }
        TurnMem tb{ vec3(1.0f, 0.0f, 0.0f), 0.25f, 3, 0 };
        CHECK(callHook(vm, m, turn, &tb, 0.016f, &bare, &budget) == ScriptStatus::OK);
        CHECK(tb.ticks == 0);   // 핸들 없으면 ticks 도 안 늘음

        // save → load: 엔진 표·등록표로 다시 묶어 같은 결과
        Array<uint8_t> bytes;
        CHECK(m.save(&bytes));
        ScriptModule back;
        CHECK(back.load(bytes.data(), bytes.size(), &api));
        const ScriptApi noRegistry(mods, count, nullptr);
        ScriptModule noParts;
        CHECK(!noParts.load(bytes.data(), bytes.size(), &noRegistry));   // 부품을 못 찾으면 싣지 않음
        OrbitMem o2{ 2.0f, axis, 0.0f };
        CHECK(callHook(vm, back, back.findFunction("Orbit::update"), &o2, 0.2f, &pillar, &budget) == ScriptStatus::OK);
        const quat want = quat::rotation(axis, 2.0f * 0.2f);
        const quat got = t->transform->getLocalRotation();
        CHECK(sameBits(&got, &want, sizeof(quat)));
    }
    reap();
}

static void testAttach(const StageRegistry& reg) {
    std::printf("  attach\n");
    uint32_t count = 0;
    const ScriptApiModule* const* mods = testModules(&count);
    const ScriptApi api(mods, count, &reg);
    ScriptCompiler sc;
    sc.setApi(&api, ScriptPermissions::modded());
    sc.addSource("put.yrs",
                 "namespace a;\n"
                 "use scene;\n"
                 "part Put {\n"
                 "    int32_t seen = 0;\n"
                 "    void update(float dt, Entity self) {\n"
                 "        auto t = self.addComponent<yr::StageTransform>();\n"
                 "        if (t) { seen += 1; }\n"
                 "        if (self.getComponent<yr::StageTransform>()) { seen += 10; }\n"
                 "        self.removeComponent<yr::StageTransform>();\n"
                 "        if (self.getComponent<yr::StageTransform>()) { seen += 100; }\n"
                 "        if (t) { seen += 1000; }\n"
                 "    }\n"
                 "    void keep(Entity self) { self.addComponent<yr::StageTransform>(); }\n"
                 "}\n");
    ScriptModule m;
    const bool ok = sc.compile(&m);
    for (const String& d : sc.diagnostics()) { std::printf("    %s\n", d.cStr()); }
    CHECK(ok);
    if (!ok) { return; }
    const uint32_t put = findHook(m, "Put::update"), keep = findHook(m, "Put::keep");
    if (put == ~0u || keep == ~0u) { return; }
    StageRecord r;
    uint32_t line = 0;
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "bare" } ] })";
    CHECK(StageRecord::parse(text, std::strlen(text), &r, &line) == StageRecord::Result::OK);
    {
        Stage s;
        CHECK(s.place(r, reg));
        const Entity bare = s.find(StageKey("bare"));
        CHECK(!bare.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>());
        ScriptVm vm(1 << 16);
        ScriptBudget budget;
        int32_t seen = 0;
        CHECK(callHook(vm, m, put, &seen, 0.016f, &bare, &budget) == ScriptStatus::OK);
        CHECK(seen == 11);   // 붙임 + 꺼냄, 뗀 뒤 빈 핸들(핸들은 쓸 때마다 찾음)
        CHECK(!bare.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>());
        uint64_t args[2] = {};
        int32_t* ps = &seen;
        const Entity* pe = &bare;
        std::memcpy(&args[0], &ps, sizeof(ps));
        std::memcpy(&args[1], &pe, sizeof(pe));
        CHECK(vm.call(m, keep, args, sizeof(args), nullptr, ScriptLimits{}, &budget) == ScriptStatus::OK);
        CHECK(bare.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>());   // 엔진 쪽에서도 붙어 있음
        CHECK(budget.used == 0);
    }
    reap();
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("unit/scriptapi\n");
    if (argc < 3) {
        std::printf("usage: test_script_api <orbit.yrs> <turn.yrs>\n");
        return 2;
    }
    testTables();
    {
        Scene3D<> scene;
        StageSceneContext ctx(&scene);
        StageRegistry reg;
        CHECK(ctx.registerParts<TestMaterial>(reg));
        testSamples(reg, argv[1], argv[2]);
        testAttach(reg);
        reap();
    }
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
