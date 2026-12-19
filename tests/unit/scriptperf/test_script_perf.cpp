// 굽기 대 해석 속도(spec-51 JR6e — 목표 없이 배수만 기록). tests/unit/scriptperf/build.bat 이 unit/scriptdiff 의 말뭉치(units/diff)를
// 생성기로 굽기 단위 diff(C++)로 구워 이 시험과 함께 짓고, 시험은 같은 원본을 해석 단위로 ScriptRuntime 에 실어 두 판을 잽니다.
// 부품마다(Orbit·Bob·Arith·Flow·Vecs·Strs·Life) 엔티티 N 개(Transform + 그 부품, 칸은 기본값)를 놓고 Updator::update(16 ms) 한 번의 시간을
// 프레임마다 재어 중앙값 → 판(round) 일곱의 중앙값. 굽기·해석을 판마다 번갈아 돌림(열·주파수 쏠림을 나눔). 표: 엔티티 하나당 ns 와 해석/굽기 배수,
// 끝에 배수의 기하 평균. 검사는 놓기·싣기가 되고 시간이 0 보다 큰지만(배수에 문턱 없음).
//   인자: <units/diff 폴더>   환경: YR_PERF_N(엔티티 수, 기본 2000), YR_PERF_ROUNDS(기본 7)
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
static const char* const PARTS[] = { "Orbit", "Bob", "Arith", "Flow", "Vecs", "Strs", "Life" };
static constexpr int PART_COUNT = int(sizeof(PARTS) / sizeof(PARTS[0]));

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
        for (int f = 0; f < FRAMES; ++f) {
            const TimePoint t0 = TimePoint::now();
            Updator::update(Duration::ms(16));
            times.pushBack((TimePoint::now() - t0).nanoseconds());
        }
        med = medianOf(times);
    }
    reap();
    return med;
}

static int64_t runBaked(const String& text) {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    yr::game::registerHardParts_diff(reg);
    return measureStage(reg, text);
}

static int64_t runInterpreted(const Array<String>& paths, const Array<String>& texts, const String& text) {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
    ScriptUnit* u = rt.addUnit("diff", ScriptPermissions::delivered());
    for (uint32_t i = 0; i < paths.size(); ++i) { u->addSource(paths[i].view(), texts[i].view()); }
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
    std::printf("  %zu sources, %d entities per part, %d rounds x %d frames (median of medians)\n", names.size(), n, rounds, FRAMES);
    std::printf("  %-6s %14s %14s %9s\n", "part", "baked ns/ent", "interp ns/ent", "ratio");
    double logSum = 0;
    int logCount = 0;
    for (int p = 0; p < PART_COUNT; ++p) {
        String text = "{ \"stage\": 1, \"nodes\": [";
        for (int i = 0; i < n; ++i) {
            if (i) { text += ","; }
            text += "{ \"key\": \"n" + String::number(int64_t(i)) + "\", \"parts\": [ { \"type\": \"Transform\" }, { \"type\": \"" + PARTS[p] + "\" } ] }";
        }
        text += "] }";
        Array<int64_t> baked, interp;
        for (int r = 0; r < rounds; ++r) {
            const int64_t b = runBaked(text);
            const int64_t s = runInterpreted(paths, texts, text);
            CHECK(b > 0 && s > 0);
            if (b > 0) { baked.pushBack(b); }
            if (s > 0) { interp.pushBack(s); }
        }
        const double bn = double(medianOf(baked)) / n;
        const double sn = double(medianOf(interp)) / n;
        const double ratio = bn > 0 ? sn / bn : 0;
        if (ratio > 0) {
            logSum += std::log(ratio);
            ++logCount;
        }
        std::printf("  %-6s %14.1f %14.1f %8.2fx\n", PARTS[p], bn, sn, ratio);
    }
    std::printf("  geomean ratio %.2fx\n", logCount ? std::exp(logSum / logCount) : 0.0);
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
