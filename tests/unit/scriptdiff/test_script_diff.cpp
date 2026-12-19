// 굽기 대 해석 맞대기(spec-51 JR6a). tests/unit/scriptdiff/build.bat 이 생성기로 units/diff 를 굽기 단위 diff(C++)로 구워 이 시험과 함께 짓고,
// 시험은 같은 원본을 해석 단위로 ScriptRuntime 에 실어(실제 구운 표 core·time·math·log·scene + 기록 모듈 probe 의 손 표) 두 판을 차례로
// 같은 장에 놓아 돌립니다. 프레임(16 ms)마다 장 글(Stage::write — 칸 값)과 probe 기록(부른 차례·꼬리표·값, float 는 비트)을 모으고,
// 장을 내린 뒤의 기록(onDestroy 차례)까지 두 판이 바이트로 같아야 합니다. 어긋나면 첫 프레임과 다른 줄 둘을 찍습니다.
//   인자: <units/diff 폴더>
// GPU 가 없으므로 그래픽스 앞면 함수는 tests/unit/stage/fake_gfx.cpp 의 가짜가 정의합니다.

#include "probe.h"
#include "../../../src/script/yr_script_runtime.h"
#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 기록 모듈 probe(두 판이 같은 함수를 부름)

static Array<String> g_log;

namespace probe {
    void i32(int32_t tag, int32_t v) { g_log.pushBack("i32 " + String::number(int64_t(tag)) + " " + String::number(int64_t(v))); }
    void u32(int32_t tag, uint32_t v) { g_log.pushBack("u32 " + String::number(int64_t(tag)) + " " + String::number(uint64_t(v))); }
    void f32(int32_t tag, float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        char hex[16];
        std::snprintf(hex, sizeof(hex), "%08x", bits);
        g_log.pushBack("f32 " + String::number(int64_t(tag)) + " " + hex);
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

// ---------------------------------------------------------------- 판 하나 돌리기

static constexpr int FRAMES = 60;

static const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
    { "key": "spin", "parts": [ { "type": "Transform", "position": [1, 2, 3] }, { "type": "Orbit", "speed": 1.5, "axis": [0.3, 0.8, -0.2] } ] },
    { "key": "bob", "parts": [ { "type": "Transform" }, { "type": "Bob", "height": 0.5, "period": 1.5, "shape": "TRIANGLE", "label": "up" } ] },
    { "key": "calc", "parts": [ { "type": "Arith" }, { "type": "Life", "id": 1 }, { "type": "Flow" } ] },
    { "key": "vec", "parts": [ { "type": "Vecs" }, { "type": "Strs", "name": "z" }, { "type": "Life", "id": 2 } ] },
    { "key": "bare", "parts": [ { "type": "Bob" } ] } ] })";

struct Run {
    bool ok = false;
    Array<String> frames;      // 프레임마다 장 글
    Array<String> logs;        // 프레임마다 probe 기록(이어 붙인 줄)
    String placeLog;           // 놓을 때(onReady)
    String endLog;             // 장을 내린 뒤(onDestroy)
};

static String takeLog() {
    String s;
    for (const String& l : g_log) {
        s += l;
        s += "\n";
    }
    g_log.clear();
    return s;
}

/// 지운 부품·엔티티를 걷음(MarkCompact 는 update 몇 번 뒤).
static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

static void runStage(const StageRegistry& reg, Run* out) {
    StageRecord r;
    uint32_t line = 0;
    CHECK(StageRecord::parse(STAGE_TEXT, std::strlen(STAGE_TEXT), &r, &line) == StageRecord::Result::OK);
    g_log.clear();
    {
        Stage s;
        out->ok = s.place(r, reg);
        CHECK(out->ok);
        if (!out->ok) { return; }
        out->placeLog = takeLog();
        for (int f = 0; f < FRAMES; ++f) {
            Updator::update(Duration::ms(16));
            out->frames.pushBack(s.write(reg));
            out->logs.pushBack(takeLog());
        }
    }
    reap();
    out->endLog = takeLog();
}

static void runBaked(Run* out) {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    yr::game::registerHardParts_diff(reg);
    runStage(reg, out);
}

static void runInterpreted(const Array<String>& paths, const Array<String>& texts, Run* out) {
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
    if (!loaded) { return; }
    runStage(reg, out);
}

/// 처음 다른 줄을 찍음.
static void showFirstDifference(const char* what, int frame, const String& a, const String& b) {
    size_t i = 0, lineStart = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) {
        if (a[i] == '\n') { lineStart = i + 1; }
        ++i;
    }
    const auto lineOf = [&](const String& s) {
        size_t e = lineStart;
        while (e < s.size() && s[e] != '\n') { ++e; }
        return String(StringView(s.data() + lineStart, e - lineStart));
    };
    std::printf("  %s differs at frame %d:\n    baked:       %s\n    interpreted: %s\n", what, frame, lineOf(a).cStr(), lineOf(b).cStr());
}

static void compare(const Run& baked, const Run& interp) {
    CHECK(baked.ok && interp.ok);
    if (!baked.ok || !interp.ok) { return; }
    // YR_DIFF_DUMP=<폴더>: 두 판의 전부를 baked.txt·interpreted.txt 로(어긋남 살피기)
    if (const char* dir = std::getenv("YR_DIFF_DUMP")) {
        const Run* runs[2] = { &baked, &interp };
        const char* names[2] = { "baked.txt", "interpreted.txt" };
        for (int r = 0; r < 2; ++r) {
            String path = String(dir) + "/" + names[r];
            FILE* f = std::fopen(path.cStr(), "wb");
            if (!f) { continue; }
            std::fprintf(f, "== place\n%s", runs[r]->placeLog.cStr());
            for (size_t k = 0; k < runs[r]->frames.size(); ++k) {
                std::fprintf(f, "== frame %zu\n%s== stage\n%s\n", k, runs[r]->logs[k].cStr(), runs[r]->frames[k].cStr());
            }
            std::fprintf(f, "== end\n%s", runs[r]->endLog.cStr());
            std::fclose(f);
        }
    }
    CHECK(baked.frames.size() == size_t(FRAMES) && interp.frames.size() == size_t(FRAMES));
    if (baked.placeLog != interp.placeLog.view()) { showFirstDifference("place log", -1, baked.placeLog, interp.placeLog); }
    CHECK(baked.placeLog == interp.placeLog.view());
    bool stageSame = true, logSame = true;
    for (int f = 0; f < FRAMES; ++f) {
        if (stageSame && baked.frames[f] != interp.frames[f].view()) {
            showFirstDifference("stage", f, baked.frames[f], interp.frames[f]);
            stageSame = false;
        }
        if (logSame && baked.logs[f] != interp.logs[f].view()) {
            showFirstDifference("probe log", f, baked.logs[f], interp.logs[f]);
            logSame = false;
        }
    }
    CHECK(stageSame);
    CHECK(logSame);
    if (baked.endLog != interp.endLog.view()) { showFirstDifference("destroy log", FRAMES, baked.endLog, interp.endLog); }
    CHECK(baked.endLog == interp.endLog.view());
    // 시험이 헛돌지 않게: 값이 실제로 움직였고 훅이 불렸음
    CHECK(baked.frames[0] != baked.frames[FRAMES - 1].view());
    CHECK(baked.placeLog.size() > 0 && baked.endLog.size() > 0);
    size_t lines = 0;
    for (const String& l : baked.logs) {
        for (char c : l) { lines += c == '\n'; }
    }
    std::printf("    %d frames, %zu probe lines, stage text %zu bytes\n", FRAMES, lines, baked.frames[FRAMES - 1].size());
    CHECK(lines > size_t(FRAMES) * 15);
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("unit/scriptdiff\n");
    if (argc < 2) {
        std::printf("usage: test_script_diff <units/diff>\n");
        return 2;
    }
    // 원본(파일 이름 차례)
    namespace fs = std::filesystem;
    Array<String> paths, texts;
    std::error_code ec;
    Array<String> names;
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
    for (const String& n : names) {
        FILE* f = std::fopen((fs::u8path(argv[1]) / fs::u8path(n.cStr())).u8string().c_str(), "rb");
        String s;
        if (f) {
            char buf[4096];
            size_t k;
            while ((k = std::fread(buf, 1, sizeof(buf), f)) > 0) { s += StringView(buf, k); }
            std::fclose(f);
        }
        CHECK(s.size() > 0);
        paths.pushBack(n.clone());
        texts.pushBack(static_cast<String&&>(s));
    }
    CHECK(names.size() >= 7);
    std::printf("  %zu sources\n", names.size());
    Run baked, interp;
    std::printf("  baked\n");
    runBaked(&baked);
    std::printf("  interpreted\n");
    runInterpreted(paths, texts, &interp);
    std::printf("  compare\n");
    compare(baked, interp);
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
