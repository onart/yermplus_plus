// GPU 측정 모듈 공통(src/gpuprofile/yr_gpuprofile.cpp, spec-29 GT ①) 단위 시험. 백엔드는 이 파일의 가짜(질의 칸 배열 + 「GPU 끝남」 단추)이고
// 시계도 가짜입니다. 모듈은 진입(yrGpuProfileEntry)이 채운 함수 표로만 부릅니다(엔진이 부르는 그대로).
//   링·늦게 읽기(멈추지 않음)·늦은 칸 버림·이름 묶기·이름 없는 노드 자리표·1 초 창·구간(칸 참)·안 비운 자리 읽지 않음·켬/끔·이유 값·노드 넘침,
//   구간을 못 재는 백엔드(②c — scopeReason: 구간 줄·자국 없이 노드만, 한 번 알림),
//   비교 판(FRAME: 첫 노드 앞·present 앞(없으면 프레임 끝)에서 비움·"frame" 줄은 present 를 뺀 범위·통계 합, NODES: 노드 앞마다도 비움,
//   클럭: 비교 판일 때 뒤 비움 직전에 읽어 1 초 창 평균, 못 읽거나 끄면 GPU_PROFILE_CLOCK, 못 비우는 백엔드는 무시 + 한 번 알림).

#include "../../../src/gpuprofile/yr_gpuprofile.h"
#include "../../../src/core/yr_gfx_resource.h"

#include <cstdio>
#include <cstring>

extern "C" bool yrGpuProfileEntry(uint32_t abi, yr::GpuProfileHooks* hooks);

namespace {
    int fails = 0, checks = 0;
    void check(bool ok, const char* what, int line) {
        ++checks;
        if(!ok) {
            ++fails;
            std::printf("FAIL line %d: %s\n", line, what);
        }
    }
#define CHECK(x) check((x), #x, __LINE__)

    // ---- 가짜 시계·백엔드 ----
    int64_t clockNs = 0;
    int64_t fakeNow() { return clockNs; }
    int scopeReasonLogs = 0;      // 「scopes are not measured」 알림 수
    int compareLogs = 0;          // 「compare mode is not supported」 알림 수
    void fakeLog(const char* line) {
        std::printf("  [module] %s\n", line);
        if(std::strstr(line, "scopes are not measured")) ++scopeReasonLogs;
        if(std::strstr(line, "compare mode is not supported")) ++compareLogs;
    }
    // 가짜 클럭(비교 판)
    bool clockOpenOk = true;
    int clockOpens = 0, clockReads = 0;
    float clockGpu = 0, clockMem = 0;

    using namespace yr::gpuprofile;
    struct FakeGpu {
        bool createOk = true;
        uint32_t createReason = 0;
        bool statsOk = true;          // 통계 질의를 만듦
        bool inherited = false;       // 서브패스 통계(Vulkan inheritedQueries 같은 것)
        bool statsOpen[NODE_COUNT];
        bool statsWritten[NODE_COUNT];
        uint64_t value[QUERY_COUNT];
        bool written[QUERY_COUNT];    // 기록됨(아직 GPU 가 안 끝냈을 수 있음)
        bool available[QUERY_COUNT];  // GPU 가 끝냄
        bool resetDone[QUERY_COUNT];
        uint64_t tick = 0;            // 다음 쓰기에 찍을 값
        int drains = 0;               // 비교 판 비움 수
        int drainsNull = 0;           // 그중 프레임 끝(cmd 없음)
        int readsOfUnreset = 0;       // 비우지 않은 칸을 읽으려 함(실제면 검증 오류)
        int writes = 0;
        void clear() { std::memset(this, 0, sizeof(*this)); createOk = true; statsOk = true; }
        void finish() {               // 지금까지 기록한 것을 GPU 가 다 끝냄
            for(uint32_t i = 0; i < QUERY_COUNT; ++i) if(written[i]) available[i] = true;
        }
        void finishNode(uint32_t node) {   // 노드 하나의 자리만 끝냄
            for(uint32_t i = node * QUERIES_PER_NODE; i < (node + 1) * QUERIES_PER_NODE; ++i) if(written[i]) available[i] = true;
        }
    };
    FakeGpu gpu;
}

namespace yr::gpuprofile {
    namespace {
        bool fCreate(const GpuProfileHost&, uint32_t* reason, uint32_t* statsReason) {
            *reason = gpu.createOk ? 0 : gpu.createReason;
            *statsReason = gpu.statsOk ? 0 : uint32_t(GfxReason::PIPELINE_STATISTICS);
            return gpu.createOk;
        }
        void fDestroy() {}
        void fReset(void*, uint32_t node) {
            for(uint32_t i = node * QUERIES_PER_NODE; i < (node + 1) * QUERIES_PER_NODE; ++i) { gpu.written[i] = gpu.available[i] = false; gpu.resetDone[i] = true; }
            gpu.statsWritten[node] = false;
        }
        void fWrite(void*, uint32_t q, bool) {
            gpu.value[q] = gpu.tick;
            gpu.written[q] = true;
            ++gpu.writes;
        }
        void fStatsBegin(void*, uint32_t node, GpuProfileKind) { gpu.statsOpen[node] = true; }
        void fStatsEnd(void*, uint32_t node, GpuProfileKind) {
            if(gpu.statsOpen[node]) gpu.statsWritten[node] = true;
            gpu.statsOpen[node] = false;
        }
        bool fReadMs(uint32_t first, float* ms) {
            for(uint32_t i = first; i < first + 2; ++i) {
                if(!gpu.resetDone[i]) ++gpu.readsOfUnreset;
                if(!gpu.available[i]) return false;
            }
            *ms = float(gpu.value[first + 1] - gpu.value[first]);   // 틱 = 1 ms
            return true;
        }
        bool fReadStats(uint32_t node, uint64_t out[STAT_COUNT]) {
            if(!gpu.statsWritten[node] || !gpu.available[node * QUERIES_PER_NODE]) return false;
            for(uint32_t k = 0; k < STAT_COUNT; ++k) out[k] = (k + 1) * 100;   // 100·200·300·400·500
            return true;
        }
        bool fStatsFor(GpuProfileKind kind) { return kind != GpuProfileKind::SUBPASS || gpu.inherited; }
        bool fReadSpan(uint32_t begin, uint32_t end, float* ms) {
            for(uint32_t i : { begin, end }) {
                if(!gpu.resetDone[i]) ++gpu.readsOfUnreset;
                if(!gpu.available[i]) return false;
            }
            *ms = float(gpu.value[end] - gpu.value[begin]);
            return true;
        }
        void fDrain(void* cmd) { ++gpu.drains; if(!cmd) ++gpu.drainsNull; }
        const Backend FAKE = { "fake", fCreate, fDestroy, fReset, fWrite, fStatsBegin, fStatsEnd, nullptr, nullptr, fReadMs, fReadStats, fStatsFor, false, 0, nullptr, nullptr, nullptr, nullptr,
                               fDrain, fReadSpan };
        /// 구간을 못 재는 백엔드(WebGPU·WebGL 꼴 — GT ②c). 나머지는 FAKE 와 같음.
        const Backend FAKE_NO_SCOPES = { "fake_noscope", fCreate, fDestroy, fReset, fWrite, fStatsBegin, fStatsEnd, nullptr, nullptr, fReadMs, fReadStats,
                                         fStatsFor, false, uint32_t(GfxReason::GPU_PROFILE_SCOPE_IN_PASS), nullptr, nullptr, nullptr, nullptr };
    }
    namespace clock {
        bool open(char* line, uint32_t size) {
            ++clockOpens;
            std::snprintf(line, size, "clock: fake %s", clockOpenOk ? "on" : "off");
            return clockOpenOk;
        }
        bool read(float* g, float* m) {
            ++clockReads;
            *g = clockGpu;
            *m = clockMem;
            return true;
        }
    }
    namespace backend {
        const Backend* select(const char* name) {
            if(name && std::strcmp(name, "fake") == 0) return &FAKE;
            if(name && std::strcmp(name, "fake_noscope") == 0) return &FAKE_NO_SCOPES;
            return nullptr;
        }
    }
}

namespace {
    yr::GpuProfileHooks h;
    void* const CMD = reinterpret_cast<void*>(0x10);

    yr::GpuProfileHost host() {
        yr::GpuProfileHost x;
        x.log = fakeLog;
        x.nowNs = fakeNow;
        x.framesInFlight = 2;
        x.backend = "fake";
        return x;
    }

    /// 노드 하나를 begin(tick a) → end(tick b) 로 기록.
    uint32_t node(yr::GpuProfileKind kind, const char* name, uint64_t a, uint64_t b) {
        const uint32_t n = h.open(CMD, kind, name);
        if(n == yr::GPU_PROFILE_NONE) return n;
        gpu.tick = a; h.stamp(CMD, n, false);
        gpu.tick = b; h.stamp(CMD, n, true);
        return n;
    }

    struct Result {
        yr::GpuProfileEntry e[64];
        uint32_t n = 0, reason = 0, tiled = 0;
        const yr::GpuProfileEntry* find(const char* name) const {
            for(uint32_t i = 0; i < n; ++i) if(std::strcmp(e[i].name, name) == 0) return &e[i];
            return nullptr;
        }
    };
    Result query() { Result r; r.n = h.query(r.e, 64, &r.reason, &r.tiled); return r; }

    void frame() { clockNs += 16000000; h.frameEnd(); }

    void fresh() {
        gpu.clear();
        clockNs = 1000000000;
        h.deviceDestroying();
        const yr::GpuProfileHost x = host();
        h.deviceCreated(&x);
        h.setEnabled(true);
        // 앞 시험의 이름이 1 초 창에서 빠지게 시계를 넉넉히 미룸
        clockNs += 5000000000ll;
    }
}

int main() {
    // ---- 진입 ----
    CHECK(!yrGpuProfileEntry(yr::GPU_PROFILE_ABI + 1, &h));
    CHECK(yrGpuProfileEntry(yr::GPU_PROFILE_ABI, &h));
    CHECK(h.open && h.reset && h.stamp && h.scopeBegin && h.scopeEnd && h.frameEnd && h.query && h.deviceCreated && h.deviceDestroying && h.setEnabled);
    CHECK(h.labelBegin && h.labelEnd && h.objectName && h.debugNamesReason);
    CHECK(h.setCompare && h.clocks);

    // ---- 장치 전: 이 백엔드 아직(NOT_IMPLEMENTED), 자리 없음 ----
    {
        const Result r = query();
        CHECK(r.n == 0 && r.reason == uint32_t(yr::GfxReason::NOT_IMPLEMENTED));
        CHECK(h.open(CMD, yr::GpuProfileKind::PASS, "x") == yr::GPU_PROFILE_NONE);
    }
    // ---- 장치가 시각 질의를 못 함: 이유 그대로, 자리 없음 ----
    {
        gpu.clear();
        gpu.createOk = false;
        gpu.createReason = uint32_t(yr::GfxReason::TIMESTAMP_QUERY);
        const yr::GpuProfileHost x = host();
        h.deviceCreated(&x);
        h.setEnabled(true);
        CHECK(query().reason == uint32_t(yr::GfxReason::TIMESTAMP_QUERY));
        CHECK(h.open(CMD, yr::GpuProfileKind::PASS, "x") == yr::GPU_PROFILE_NONE);
    }
    // ---- 디버그 이름(③): 백엔드가 이름 칸이 없으면 GPU_DEBUG_NAMES, 장치가 시각 질의를 못 해 백엔드가 없으면 그 까닭 ----
    {
        CHECK(h.debugNamesReason() == uint32_t(yr::GfxReason::TIMESTAMP_QUERY));   // 바로 앞: 장치가 시각 질의를 못 함
        fresh();
        CHECK(h.debugNamesReason() == uint32_t(yr::GfxReason::GPU_DEBUG_NAMES));
        h.labelBegin(CMD, "x");   // 칸이 없는 백엔드: 아무것도 안 함
        h.labelEnd(CMD);
        h.objectName(yr::GpuDebugObjectType::BUFFER, 1, "x");
        CHECK(gpu.writes == 0);
    }
    // ---- 꺼짐: 자국 없음 ----
    {
        fresh();
        h.setEnabled(false);
        CHECK(h.open(CMD, yr::GpuProfileKind::PASS, "x") == yr::GPU_PROFILE_NONE);
        CHECK(gpu.writes == 0);
        h.setEnabled(true);
        CHECK(query().reason == 0);
    }
    // ---- 늦게 읽기: GPU 가 안 끝났으면 기다리지 않고 비어 있음, 끝나면 다음 프레임에 들어옴 ----
    {
        fresh();
        node(yr::GpuProfileKind::PASS, "shadow", 100, 103);
        frame();
        CHECK(query().n == 0);   // 아직 GPU 가 안 끝냄 — 멈추지 않고 빈 결과
        gpu.finish();
        frame();
        const Result r = query();
        const yr::GpuProfileEntry* e = r.find("shadow");
        CHECK(e && e->samples == 1 && e->lastMs == 3.0f && e->averageMs == 3.0f && e->scope == 0);
        CHECK(gpu.readsOfUnreset == 0);
    }
    // ---- 이름 묶기: 같은 이름 둘은 한 줄(평균), 이름 없는 노드는 종류 자리표 ----
    {
        fresh();
        node(yr::GpuProfileKind::PASS, "lit", 0, 2);
        node(yr::GpuProfileKind::PASS, "lit", 10, 14);
        node(yr::GpuProfileKind::PRESENT, "", 20, 21);
        node(yr::GpuProfileKind::COMPUTE, nullptr, 30, 35);
        gpu.finish();
        frame();
        const Result r = query();
        const yr::GpuProfileEntry* lit = r.find("lit");
        CHECK(lit && lit->samples == 2 && lit->averageMs == 3.0f && lit->lastMs == 4.0f);
        CHECK(r.find("present") && r.find("present")->lastMs == 1.0f);
        CHECK(r.find("compute") && r.find("compute")->lastMs == 5.0f);
    }
    // ---- 통계(②a): 노드 줄에 평균, 구간 줄은 GPU_PROFILE_SCOPE_STATS, 서브패스는 이어받기가 없으면 PIPELINE_STATISTICS ----
    {
        fresh();
        const uint32_t n = h.open(CMD, yr::GpuProfileKind::PASS, "geo");
        gpu.tick = 0; h.stamp(CMD, n, false);
        gpu.tick = 1; const uint32_t sc = h.scopeBegin(CMD, n, "part");
        gpu.tick = 2; h.scopeEnd(CMD, n, sc);
        gpu.tick = 3; h.stamp(CMD, n, true);
        node(yr::GpuProfileKind::SUBPASS, "sub", 0, 1);
        gpu.finish();
        frame();
        const Result r = query();
        const yr::GpuProfileEntry* geo = r.find("geo");
        CHECK(geo && geo->statsReason == 0 && geo->vertexInvocations == 100.0 && geo->fragmentInvocations == 200.0 && geo->computeInvocations == 300.0 &&
              geo->clippingInputPrimitives == 400.0 && geo->clippingOutputPrimitives == 500.0);
        const yr::GpuProfileEntry* part = r.find("geo/part");
        CHECK(part && part->statsReason == uint32_t(yr::GfxReason::GPU_PROFILE_SCOPE_STATS) && part->vertexInvocations == 0);
        const yr::GpuProfileEntry* sub = r.find("sub");
        CHECK(sub && sub->statsReason == uint32_t(yr::GfxReason::PIPELINE_STATISTICS));
        CHECK(!gpu.statsOpen[n]);   // 노드 끝에서 닫음
    }
    // ---- 통계 질의를 못 만드는 장치: 시간은 있고 통계 줄은 PIPELINE_STATISTICS ----
    {
        gpu.clear();
        gpu.statsOk = false;
        clockNs += 5000000000ll;
        h.deviceDestroying();
        const yr::GpuProfileHost x = host();
        h.deviceCreated(&x);
        h.setEnabled(true);
        node(yr::GpuProfileKind::PASS, "nostat", 0, 2);
        gpu.finish();
        frame();
        const Result r = query();
        const yr::GpuProfileEntry* e = r.find("nostat");
        CHECK(e && e->lastMs == 2.0f && e->statsReason == uint32_t(yr::GfxReason::PIPELINE_STATISTICS));
        for(uint32_t k = 0; k < NODE_COUNT; ++k) if(gpu.statsWritten[k]) { CHECK(!"stats written without stats"); break; }
    }
    // ---- 구간: "<노드>/<구간>", 칸이 차면 GPU_PROFILE_NONE ----
    {
        fresh();
        const uint32_t n = h.open(CMD, yr::GpuProfileKind::PASS, "ui");
        gpu.tick = 0; h.stamp(CMD, n, false);
        uint32_t s[MAX_SCOPES + 1];
        for(uint32_t k = 0; k <= MAX_SCOPES; ++k) {
            char nm[8];
            std::snprintf(nm, sizeof(nm), "s%u", k);
            gpu.tick = 10 * k; s[k] = h.scopeBegin(CMD, n, nm);
            gpu.tick = 10 * k + k + 1; if(s[k] != yr::GPU_PROFILE_NONE) h.scopeEnd(CMD, n, s[k]);
        }
        CHECK(s[MAX_SCOPES] == yr::GPU_PROFILE_NONE);
        for(uint32_t k = 0; k < MAX_SCOPES; ++k) CHECK(s[k] == k);
        gpu.tick = 100; h.stamp(CMD, n, true);
        gpu.finish();
        frame();
        const Result r = query();
        CHECK(r.find("ui") && r.find("ui")->lastMs == 100.0f);
        const yr::GpuProfileEntry* s2 = r.find("ui/s2");
        CHECK(s2 && s2->scope == 1 && s2->lastMs == 3.0f);
        CHECK(!r.find("ui/s7"));
    }
    // ---- 안 비운 자리(사슬 서브패스를 잡고 닫지 못함)는 읽지 않음, 뒤에 비우면 읽음 ----
    {
        fresh();
        const uint32_t a = h.open(nullptr, yr::GpuProfileKind::SUBPASS, "lost");   // 비우기 없음
        gpu.tick = 1; h.stamp(CMD, a, false);
        gpu.tick = 2; h.stamp(CMD, a, true);
        const uint32_t b = h.open(nullptr, yr::GpuProfileKind::SUBPASS, "gbuffer");
        h.reset(CMD, b);
        gpu.tick = 5; h.stamp(CMD, b, false);
        gpu.tick = 9; h.stamp(CMD, b, true);
        gpu.finish();
        frame();
        const Result r = query();
        CHECK(!r.find("lost"));
        CHECK(r.find("gbuffer") && r.find("gbuffer")->lastMs == 4.0f);
        CHECK(gpu.readsOfUnreset == 0);
    }
    // ---- 늦은 칸 버림: GPU 가 링보다 밀리면 그 프레임은 버리고 멈추지 않음 ----
    {
        fresh();
        node(yr::GpuProfileKind::PASS, "slow", 0, 7);
        for(uint32_t k = 0; k < RING + 1; ++k) frame();   // 한 번도 안 끝냄
        CHECK(!query().find("slow"));
        node(yr::GpuProfileKind::PASS, "fast", 0, 1);
        gpu.finish();
        frame();
        CHECK(query().find("fast") != nullptr);
    }
    // ---- 한 프레임에 끝난 노드와 안 끝난 노드가 섞임: 늦어지면 끝난 것만 들고 프레임은 버리지 않음 ----
    {
        fresh();
        const uint32_t ready = node(yr::GpuProfileKind::PASS, "ready", 0, 6);
        node(yr::GpuProfileKind::PASS, "stuck", 0, 9);
        gpu.finishNode(ready);
        for(uint32_t k = 0; k < RING; ++k) frame();   // 칸을 다시 쓰기 직전(링 한 바퀴)에 늦음으로 읽음
        const Result r = query();
        CHECK(r.find("ready") && r.find("ready")->lastMs == 6.0f);
        CHECK(!r.find("stuck"));
    }
    // ---- 노드 이름이 구간 줄 이름과 같아도 노드·구간은 다른 줄 ----
    {
        fresh();
        node(yr::GpuProfileKind::PASS, "ui/s", 0, 2);
        const uint32_t n = h.open(CMD, yr::GpuProfileKind::PASS, "ui");
        gpu.tick = 0; h.stamp(CMD, n, false);
        gpu.tick = 1; const uint32_t sc = h.scopeBegin(CMD, n, "s");
        gpu.tick = 6; h.scopeEnd(CMD, n, sc);
        gpu.tick = 7; h.stamp(CMD, n, true);
        gpu.finish();
        frame();
        const Result r = query();
        uint32_t nodeLines = 0, scopeLines = 0;
        for(uint32_t i = 0; i < r.n; ++i) {
            if(std::strcmp(r.e[i].name, "ui/s") != 0) continue;
            if(r.e[i].scope) { ++scopeLines; CHECK(r.e[i].lastMs == 5.0f); }
            else { ++nodeLines; CHECK(r.e[i].lastMs == 2.0f); }
        }
        CHECK(nodeLines == 1 && scopeLines == 1);
    }
    // ---- 1 초 창: 지난 값은 빠짐, 최근 1 초의 평균 ----
    {
        fresh();
        for(uint64_t k = 0; k < 3; ++k) {
            node(yr::GpuProfileKind::PASS, "win", 0, 2 + k);   // 2, 3, 4 ms
            gpu.finish();
            frame();
        }
        const Result r = query();
        const yr::GpuProfileEntry* e = r.find("win");
        CHECK(e && e->samples == 3 && e->averageMs == 3.0f);
        clockNs += 2000000000ll;
        CHECK(!query().find("win"));
    }
    // ---- 노드 넘침 ----
    {
        fresh();
        uint32_t last = 0;
        for(uint32_t k = 0; k <= MAX_NODES; ++k) last = h.open(CMD, yr::GpuProfileKind::PASS, "many");
        CHECK(last == yr::GPU_PROFILE_NONE);
        frame();
        CHECK(h.open(CMD, yr::GpuProfileKind::PASS, "after") != yr::GPU_PROFILE_NONE);   // 다음 프레임은 다시
    }
    // ---- 구간을 못 재는 백엔드(②c): 구간은 자리·자국 없이 GPU_PROFILE_NONE, 알림은 한 번, 노드 줄은 그대로 ----
    {
        gpu.clear();
        clockNs = 1000000000;
        h.deviceDestroying();
        yr::GpuProfileHost x = host();
        x.backend = "fake_noscope";
        h.deviceCreated(&x);
        h.setEnabled(true);
        clockNs += 5000000000ll;
        scopeReasonLogs = 0;
        for(uint32_t f = 0; f < 2; ++f) {
            const uint32_t n = h.open(CMD, yr::GpuProfileKind::PASS, "ns");
            CHECK(n != yr::GPU_PROFILE_NONE);
            gpu.tick = 1; h.stamp(CMD, n, false);
            const int before = gpu.writes;
            const uint32_t sc = h.scopeBegin(CMD, n, "part");
            CHECK(sc == yr::GPU_PROFILE_NONE);
            CHECK(gpu.writes == before);   // 구간 자국을 쓰지 않음
            gpu.tick = 4; h.stamp(CMD, n, true);
            gpu.finish();
            frame();
        }
        frame();
        CHECK(scopeReasonLogs == 1);
        const Result r = query();
        const yr::GpuProfileEntry* e = r.find("ns");
        CHECK(e && e->scope == 0 && e->lastMs == 3.0f);
        CHECK(!r.find("ns/part"));   // 이 노드의 구간 줄 없음(앞 시험들의 구간 이름은 시계를 되돌려 창에 남으므로 이 노드 것만 봄)
    }
    // ---- 비교 판 FRAME: 첫 노드 앞·present 앞에서 비움, "frame" = 첫 노드 앞 ~ present 아닌 마지막 노드 끝, 통계 합, 클럭 ----
    {
        fresh();
        clockNs += 20000000000ll;   // fresh 가 시계를 되돌려 앞 시험의 표본이 창에 남지 않게
        float cg = 0, cm = 0;
        CHECK(h.clocks(&cg, &cm) == uint32_t(yr::GfxReason::GPU_PROFILE_CLOCK) && cg == 0);   // 비교 판 아님
        clockGpu = 2500;
        clockMem = 10500;
        h.setCompare(1);
        CHECK(clockOpens == 1);
        node(yr::GpuProfileKind::PASS, "ca", 10, 12);    // 첫 노드: 앞에서 비움
        node(yr::GpuProfileKind::PASS, "cb", 14, 19);    // FRAME 은 비우지 않음
        CHECK(gpu.drains == 1);
        node(yr::GpuProfileKind::PRESENT, "cp", 20, 25);   // present 앞에서 클럭 읽고 비움
        CHECK(gpu.drains == 2 && clockReads == 1);
        gpu.finish();
        frame();
        CHECK(gpu.drains == 2 && gpu.drainsNull == 0);   // present 가 있었으니 프레임 끝에서 또 비우지 않음
        frame();
        const Result r = query();
        const yr::GpuProfileEntry* f = r.find("frame");
        CHECK(f && f->lastMs == 9.0f && f->scope == 0);   // 10 ~ 19(present 빼고)
        CHECK(f && f->statsReason == 0 && f->vertexInvocations == 200.0 && f->clippingOutputPrimitives == 1000.0);   // 노드 둘의 합(present 뺌)
        CHECK(r.find("ca") && r.find("cb") && r.find("cp"));   // 노드 줄은 그대로
        CHECK(h.clocks(&cg, &cm) == 0 && cg == 2500.0f && cm == 10500.0f);
        CHECK(gpu.readsOfUnreset == 0);
    }
    // ---- present 가 없는 프레임: 프레임 끝에서 클럭 읽고 비움(cmd 없음), "frame" 은 마지막 노드까지 ----
    {
        clockNs += 5000000000ll;
        const int reads = clockReads;
        node(yr::GpuProfileKind::PASS, "na", 0, 4);
        gpu.finish();
        frame();
        CHECK(gpu.drainsNull == 1 && clockReads == reads + 1);
        frame();
        const Result r = query();
        const yr::GpuProfileEntry* f = r.find("frame");
        CHECK(f && f->lastMs == 4.0f);
        // 클럭 평균: 창 안 표본 둘(1000·3000 → 2000)
        clockNs += 5000000000ll;
        clockGpu = 1000;
        clockMem = 400;
        node(yr::GpuProfileKind::PASS, "k1", 0, 1);
        frame();
        clockGpu = 3000;
        clockMem = 800;
        node(yr::GpuProfileKind::PASS, "k2", 0, 1);
        frame();
        float cg = 0, cm = 0;
        CHECK(h.clocks(&cg, &cm) == 0 && cg == 2000.0f && cm == 600.0f);
    }
    // ---- 비교 판 NODES: 노드 앞마다 비움 ----
    {
        clockNs += 5000000000ll;
        h.setCompare(2);
        const int before = gpu.drains;
        node(yr::GpuProfileKind::PASS, "n1", 0, 1);
        node(yr::GpuProfileKind::PASS, "n2", 1, 3);
        node(yr::GpuProfileKind::PASS, "n3", 3, 6);
        CHECK(gpu.drains == before + 3);
        gpu.finish();
        frame();
        frame();
        {
            const Result r = query();
            CHECK(r.find("frame") && r.find("frame")->lastMs == 6.0f);
        }
        h.setCompare(0);
        float cg = 1, cm = 1;
        CHECK(h.clocks(&cg, &cm) == uint32_t(yr::GfxReason::GPU_PROFILE_CLOCK) && cg == 0 && cm == 0);   // 끄면 없음
        const int d = gpu.drains;
        node(yr::GpuProfileKind::PASS, "off", 0, 1);
        frame();
        CHECK(gpu.drains == d);   // 끄면 비우지 않음
        CHECK(clockOpens == 1);   // 클럭은 처음 한 번만 엶
    }
    // ---- 못 비우는 백엔드: 무시 + 한 번 알림, 비우지 않고 "frame" 없음 ----
    {
        gpu.clear();
        clockNs = 1000000000;
        h.deviceDestroying();
        yr::GpuProfileHost x = host();
        x.backend = "fake_noscope";
        h.deviceCreated(&x);
        h.setEnabled(true);
        clockNs += 90000000000ll;   // 앞 시험들의 "frame" 표본이 창에 남지 않게
        compareLogs = 0;
        h.setCompare(1);
        h.setCompare(1);
        CHECK(compareLogs == 1);
        node(yr::GpuProfileKind::PASS, "nc", 0, 2);
        gpu.finish();
        frame();
        frame();
        CHECK(gpu.drains == 0 && !query().find("frame") && query().find("nc"));
        h.setCompare(0);
    }

    h.deviceDestroying();
    std::printf("gpuprofile: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
