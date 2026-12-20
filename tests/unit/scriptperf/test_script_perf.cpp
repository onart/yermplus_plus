// 굽기 대 해석 속도(spec-51 JR6e — 목표 없이 배수만 기록). tests/unit/scriptperf/build.bat 이 unit/scriptdiff 의 말뭉치(units/diff)를
// 생성기로 굽기 단위 diff(C++)로 구워 이 시험과 함께 짓고, 시험은 같은 원본을 해석 단위로 ScriptRuntime 에 실어 두 판을 잽니다.
// 부품마다(Orbit·Bob·Arith·Flow·Vecs·Strs·Life) 엔티티 N 개(Transform + 그 부품, 칸은 기본값)를 놓고 Updator::update(16 ms) 한 번의 시간을
// 프레임마다 재어 중앙값 → 판(round) 일곱의 중앙값. 굽기·해석을 판마다 번갈아 돌림(열·주파수 쏠림을 나눔). 표: 엔티티 하나당 ns 와 해석/굽기 배수,
// 끝에 배수의 기하 평균. 검사는 놓기·싣기가 되고 시간이 0 보다 큰지만(배수에 문턱 없음).
//   인자: <units/diff 폴더>   환경: YR_PERF_N(엔티티 수, 기본 2000), YR_PERF_ROUNDS(기본 7), YR_PERF_OPS(계수 파일, 아래),
//         YR_PERF_ONLY(쉼표로 이은 부품 이름 — 그 부품만 잼, 고치는 동안 어림용)
// 분해(spec-57 JO0): 해석 쪽에만 빈 update 훅 부품 Empty(메모리 원본 — scriptdiff·scriptfuzz 말뭉치는 그대로)를 더해 훅 고정비를 잼.
// 같은 소스를 YR_SCRIPT_OPSTATS=1 로 지은 계수 exe 는 시간 대신 부품마다 엔티티·update 하나당 실행 명령 수와 op 빈도 상위를 내고
// YR_PERF_OPS 파일에 "부품 명령수 부름수" 줄로 씀. 시간 exe 는 그 파일이 있으면 표에 열을 더함: 훅(Empty 의 해석 ns), 몸 = 해석 − 훅,
// 명령/엔티티, 몸 ns/명령.
// probe 는 scriptdiff 의 모듈 모양 그대로, 기록 대신 합만 셈(글 만들기를 재지 않게).

#include "probe.h"
#include "../../../src/script/yr_script_runtime.h"
#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_time.h"
#include "../../../src/core/yr_log.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); } } while (0)

static volatile uint64_t g_sink = 0;

namespace probe {
    void i32(int32_t tag, int32_t v) { g_sink = g_sink + uint64_t(tag) + uint64_t(uint32_t(v)); }
    void u32(int32_t tag, uint32_t v) { g_sink = g_sink + uint64_t(tag) + v; }
    void f32(int32_t tag, float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        g_sink = g_sink + uint64_t(tag) + bits;
    }

    const ScriptApiFunction FUNCTIONS[] = {
        { "", "probe::i32", "void (int32_t, int32_t)", scriptapi::Thunk<&i32>::get(), 0 },
        { "", "probe::u32", "void (int32_t, uint32_t)", scriptapi::Thunk<&u32>::get(), 0 },
        { "", "probe::f32", "void (int32_t, float)", scriptapi::Thunk<&f32>::get(), 0 },
    };
    const ScriptApiModule MODULE = { "probe", nullptr, 0, nullptr, 0, FUNCTIONS, 3 };
}

namespace yr {
    extern const ScriptApiModule YRS_API_core;
    extern const ScriptApiModule YRS_API_time;
    extern const ScriptApiModule YRS_API_math;
    extern const ScriptApiModule YRS_API_log;
    extern const ScriptApiModule YRS_API_scene;
}
static const ScriptApiModule* const MODULES[] = { &YRS_API_core, &YRS_API_time, &YRS_API_math, &YRS_API_log, &YRS_API_scene, &probe::MODULE };
static constexpr uint32_t MODULE_COUNT = uint32_t(sizeof(MODULES) / sizeof(MODULES[0]));

namespace yr::game {
    /// 생성 등록(굽기 단위 diff — diff.yrs.reg.cpp).
    void registerHardParts_diff(StageRegistry& registry);
}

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

static constexpr int WARM = 5;
static constexpr int FRAMES = 30;
static const char* const PARTS[] = { "Orbit", "Bob", "Arith", "Flow", "Vecs", "Strs", "Life", "Empty" };
static constexpr int PART_COUNT = int(sizeof(PARTS) / sizeof(PARTS[0]));
/// 해석 쪽에만 있는 부품(마지막 — 배수·기하 평균에서 빠짐).
static constexpr int EMPTY_PART = PART_COUNT - 1;
static const char EMPTY_SOURCE[] = "namespace perf;\npart Empty {\n    void update(float dt, Entity self) {}\n}\n";

#if YR_SCRIPT_OPSTATS
/// 마지막 measureStage 의 잰 프레임 동안 센 것.
static ScriptOpStats g_stats = {};
#endif

static void sortTimes(Array<int64_t>& t) {
    for (size_t i = 1; i < t.size(); ++i) {
        for (size_t j = i; j > 0 && t[j] < t[j - 1]; --j) {
            const int64_t x = t[j];
            t[j] = t[j - 1];
            t[j - 1] = x;
        }
    }
}

static int64_t medianOf(Array<int64_t>& t) {
    sortTimes(t);
    return t.empty() ? 0 : t[t.size() / 2];
}

static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

/// 장 하나를 놓고 프레임 시간 중앙값(ns). 놓지 못하면 -1.
static int64_t measureStage(const StageRegistry& reg, const String& text) {
    StageRecord r;
    uint32_t line = 0;
    if (StageRecord::parse(text.cStr(), text.size(), &r, &line) != StageRecord::Result::OK) { return -1; }
    int64_t med = -1;
    {
        Stage s;
        if (!s.place(r, reg)) { return -1; }
        for (int i = 0; i < WARM; ++i) { Updator::update(Duration::ms(16)); }
        Array<int64_t> times;
#if YR_SCRIPT_OPSTATS
        std::memset(&scriptOpStats(), 0, sizeof(ScriptOpStats));
#endif
        for (int f = 0; f < FRAMES; ++f) {
            const TimePoint t0 = TimePoint::now();
            Updator::update(Duration::ms(16));
            times.pushBack((TimePoint::now() - t0).nanoseconds());
        }
#if YR_SCRIPT_OPSTATS
        g_stats = scriptOpStats();
#endif
        med = medianOf(times);
    }
    reap();
    return med;
}

#if !YR_SCRIPT_OPSTATS
static int64_t runBaked(const String& text) {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    yr::game::registerHardParts_diff(reg);
    return measureStage(reg, text);
}
#endif

static int64_t runInterpreted(const Array<String>& paths, const Array<String>& texts, const String& text) {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
    ScriptUnit* u = rt.addUnit("diff", ScriptPermissions::delivered());
    for (uint32_t i = 0; i < paths.size(); ++i) { u->addSource(paths[i].view(), texts[i].view()); }
    u->addSource("perf_empty.yrs", StringView(EMPTY_SOURCE, sizeof(EMPTY_SOURCE) - 1));
    const bool loaded = rt.load(u);
    for (const String& d : u->diagnostics()) { std::printf("    %s\n", d.cStr()); }
    CHECK(loaded);
    if (!loaded) { return -1; }
    return measureStage(reg, text);
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("unit/scriptperf\n");
    if (argc < 2) {
        std::printf("usage: test_script_perf <units/diff>\n");
        return 2;
    }
    const char* envN = std::getenv("YR_PERF_N");
    const char* envR = std::getenv("YR_PERF_ROUNDS");
    const int n = envN ? std::atoi(envN) : 2000;
    const int rounds = envR ? std::atoi(envR) : 7;
    // 원본(파일 이름 차례 — scriptdiff 와 같게)
    namespace fs = std::filesystem;
    Array<String> paths, texts, names;
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(fs::u8path(argv[1]), ec)) {
        if (e.path().extension() == ".yrs") { names.pushBack(String(e.path().filename().u8string().c_str())); }
    }
    for (size_t i = 1; i < names.size(); ++i) {
        for (size_t j = i; j > 0 && std::strcmp(names[j].cStr(), names[j - 1].cStr()) < 0; --j) {
            String t = static_cast<String&&>(names[j]);
            names[j] = static_cast<String&&>(names[j - 1]);
            names[j - 1] = static_cast<String&&>(t);
        }
    }
    for (const String& nm : names) {
        FILE* f = std::fopen((fs::u8path(argv[1]) / fs::u8path(nm.cStr())).u8string().c_str(), "rb");
        String s;
        if (f) {
            char buf[4096];
            size_t k;
            while ((k = std::fread(buf, 1, sizeof(buf), f)) > 0) { s += StringView(buf, k); }
            std::fclose(f);
        }
        CHECK(s.size() > 0);
        paths.pushBack(nm.clone());
        texts.pushBack(static_cast<String&&>(s));
    }
    CHECK(names.size() >= 7);
    std::printf("  %zu sources (+ Empty), %d entities per part, %d rounds x %d frames (median of medians)\n", names.size(), n, rounds, FRAMES);
    String stageText[PART_COUNT];
    for (int p = 0; p < PART_COUNT; ++p) {
        String& text = stageText[p];
        text = "{ \"stage\": 1, \"nodes\": [";
        for (int i = 0; i < n; ++i) {
            if (i) { text += ","; }
            text += "{ \"key\": \"n" + String::number(int64_t(i)) + "\", \"parts\": [ { \"type\": \"Transform\" }, { \"type\": \"" + PARTS[p] + "\" } ] }";
        }
        text += "] }";
    }
    const char* opsPath = std::getenv("YR_PERF_OPS");
    const char* only = std::getenv("YR_PERF_ONLY");
    bool measured[PART_COUNT];
    for (int p = 0; p < PART_COUNT; ++p) {
        measured[p] = !only;
        for (const char* c = only; c && *c;) {
            const char* end = std::strchr(c, ',');
            const size_t len = end ? size_t(end - c) : std::strlen(c);
            if (len == std::strlen(PARTS[p]) && std::strncmp(c, PARTS[p], len) == 0) { measured[p] = true; }
            c = end ? end + 1 : c + len;
        }
    }
#if YR_SCRIPT_OPSTATS
    // 계수 exe: 해석만 한 판, 시간은 보지 않음.
    FILE* out = opsPath ? std::fopen(opsPath, "wb") : nullptr;
    const char* pcsPath = std::getenv("YR_PERF_PCS");
    FILE* pcsOut = pcsPath ? std::fopen(pcsPath, "wb") : nullptr;
    CHECK(!opsPath || out);
    static uint64_t total[size_t(ScriptOpcode::COUNT_)] = {};
    const double perUpdate = double(n) * FRAMES;
    for (int p = 0; p < PART_COUNT; ++p) {
        if (!measured[p]) { continue; }
        const int64_t s = runInterpreted(paths, texts, stageText[p]);
        CHECK(s > 0);
        uint64_t sum = 0;
        for (size_t k = 0; k < size_t(ScriptOpcode::COUNT_); ++k) {
            sum += g_stats.ops[k];
            total[k] += g_stats.ops[k];
        }
        std::printf("  %-6s %9.1f ops/update  %6.2f calls/update  top:", PARTS[p], double(sum) / perUpdate, double(g_stats.calls) / perUpdate);
        bool used[size_t(ScriptOpcode::COUNT_)] = {};
        for (int t = 0; t < 8; ++t) {
            size_t best = ~size_t(0);
            for (size_t k = 0; k < size_t(ScriptOpcode::COUNT_); ++k) {
                if (!used[k] && g_stats.ops[k] && (best == ~size_t(0) || g_stats.ops[k] > g_stats.ops[best])) { best = k; }
            }
            if (best == ~size_t(0)) { break; }
            used[best] = true;
            std::printf(" %s %.1f", scriptOpcodeName(ScriptOpcode(best)), double(g_stats.ops[best]) / perUpdate);
        }
        std::printf("\n");
        if (out) { std::fprintf(out, "%s %.3f %.3f\n", PARTS[p], double(sum) / perUpdate, double(g_stats.calls) / perUpdate); }
        // 자리별 실행 수(YR_PERF_PCS): 부품 함수 코드 열쇠 pc op a b c 실행수 — 합칠 꼴 몫 재기(JO3)
        if (pcsOut) {
            CHECK(!g_stats.pcFull);
            for (const ScriptPcStat& st : g_stats.pcs) {
                if (!st.code) { continue; }
                std::fprintf(pcsOut, "%s %u %p %u %s %u %u %u %llu\n", PARTS[p], st.func, st.code, st.pc, scriptOpcodeName(ScriptOpcode(st.op.op)),
                             st.op.a, st.op.b, st.op.c, (unsigned long long)st.hits);
            }
        }
    }
    if (out) { std::fclose(out); }
    if (pcsOut) { std::fclose(pcsOut); }
    uint64_t all = 0;
    for (size_t k = 0; k < size_t(ScriptOpcode::COUNT_); ++k) { all += total[k]; }
    std::printf("  all parts, op share (top 24):\n");
    bool used[size_t(ScriptOpcode::COUNT_)] = {};
    for (int t = 0; t < 24 && all; ++t) {
        size_t best = ~size_t(0);
        for (size_t k = 0; k < size_t(ScriptOpcode::COUNT_); ++k) {
            if (!used[k] && total[k] && (best == ~size_t(0) || total[k] > total[best])) { best = k; }
        }
        if (best == ~size_t(0)) { break; }
        used[best] = true;
        std::printf("    %-12s %6.2f%%\n", scriptOpcodeName(ScriptOpcode(best)), 100.0 * double(total[best]) / double(all));
    }
#else
    // 계수 파일(있으면): 부품마다 update 하나당 명령 수.
    double opsOf[PART_COUNT] = {};
    bool haveOps = false;
    if (opsPath) {
        if (FILE* f = std::fopen(opsPath, "rb")) {
            char name[64];
            double ops = 0, calls = 0;
            while (std::fscanf(f, "%63s %lf %lf", name, &ops, &calls) == 3) {
                for (int p = 0; p < PART_COUNT; ++p) {
                    if (std::strcmp(name, PARTS[p]) == 0) {
                        opsOf[p] = ops;
                        haveOps = true;
                    }
                }
            }
            std::fclose(f);
        }
    }
    double interpOf[PART_COUNT] = {}, bakedOf[PART_COUNT] = {};
    double logSum = 0;
    int logCount = 0;
    for (int p = 0; p < PART_COUNT; ++p) {
        if (!measured[p]) { continue; }
        Array<int64_t> baked, interp;
        for (int r = 0; r < rounds; ++r) {
            const int64_t b = p == EMPTY_PART ? 1 : runBaked(stageText[p]);
            const int64_t s = runInterpreted(paths, texts, stageText[p]);
            CHECK(b > 0 && s > 0);
            if (b > 0) { baked.pushBack(b); }
            if (s > 0) { interp.pushBack(s); }
        }
        bakedOf[p] = p == EMPTY_PART ? 0 : double(medianOf(baked)) / n;
        interpOf[p] = double(medianOf(interp)) / n;
        const double ratio = bakedOf[p] > 0 ? interpOf[p] / bakedOf[p] : 0;
        if (ratio > 0) {
            logSum += std::log(ratio);
            ++logCount;
        }
    }
    const double hook = interpOf[EMPTY_PART];
    std::printf("  %-6s %14s %14s %9s %9s %9s %9s %9s\n", "part", "baked ns/ent", "interp ns/ent", "ratio", "hook ns", "body ns", "ops/ent", "ns/op");
    for (int p = 0; p < PART_COUNT; ++p) {
        if (!measured[p]) { continue; }
        const double ratio = bakedOf[p] > 0 ? interpOf[p] / bakedOf[p] : 0;
        const double body = p == EMPTY_PART ? interpOf[p] : interpOf[p] - hook;
        if (p == EMPTY_PART) { std::printf("  %-6s %14s %14.1f %9s %9.1f %9s", PARTS[p], "-", interpOf[p], "-", hook, "-"); }
        else { std::printf("  %-6s %14.1f %14.1f %8.2fx %9.1f %9.1f", PARTS[p], bakedOf[p], interpOf[p], ratio, hook, body); }
        if (haveOps && opsOf[p] > 0) { std::printf(" %9.1f %9.2f\n", opsOf[p], body / opsOf[p]); }
        else { std::printf(" %9s %9s\n", "-", "-"); }
    }
    std::printf("  geomean ratio %.2fx\n", logCount ? std::exp(logSum / logCount) : 0.0);
#endif
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
