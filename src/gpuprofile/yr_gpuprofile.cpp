#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#include <cstdio>
#include <cstring>

// 측정 모듈 공통(spec-29 GT): 진입·켬/끔·프레임 링·이름 묶음·결과. 백엔드 쪽은 yr_gpuprofile_<백엔드>.cpp(select 가 고름).

#if defined(_WIN32)
#   define YR_GPUPROFILE_EXPORT extern "C" __declspec(dllexport)
#else
#   define YR_GPUPROFILE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace yr::gpuprofile {
    namespace {
        // ---- 이름 묶음: 이름마다 최근 값 링(시각·ms·통계) ----
        constexpr uint32_t MAX_NAMES = 256;
        constexpr uint32_t SAMPLES = 512;   // 이름마다 — 1 초에 이보다 많이 돌면 창이 짧아짐
        constexpr int64_t WINDOW_NS = 1000000000;

        struct NameTable {
            char name[NAME_BYTES];
            uint32_t scope;
            int64_t t[SAMPLES];
            float ms[SAMPLES];
            bool hasStats[SAMPLES];
            double stats[SAMPLES][STAT_COUNT];
            uint32_t head;    // 다음에 쓸 칸
            uint32_t count;
            float last;
        };

        struct State {
            GpuProfileHost host{};
            bool hostSet = false;
            const Backend* be = nullptr;  // 장치가 있고 시각 질의를 만든 백엔드
            uint32_t reason = uint32_t(GfxReason::NOT_IMPLEMENTED);   // 장치가 오기 전·이 백엔드는 아직
            uint32_t statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            std::atomic<bool> enabled{ false };
            uint32_t compare = 0;         // 비교 판(0 끔·1 프레임·2 노드)
            bool clockTried = false, clockOk = false, clockLogged = false;
            bool clockSampledThisFrame = false;   // 이 프레임에 present 앞에서 클럭을 읽고 비움
            struct ClockSample { int64_t t; float gpu, mem; } clockSamples[SAMPLES];
            uint32_t clockHead = 0, clockCount = 0;
            char clockLine[200] = {};     // 클럭 열기 로그 — 장치 전(환경 변수로 켬)이면 장치가 올 때 냄
            FrameSlot slots[RING];
            uint32_t current = 0;         // 기록 중인 칸
            uint64_t frame = 0;
            NameTable names[MAX_NAMES];
            uint32_t nameCount = 0;
            bool warnedNodes = false, warnedScopes = false, warnedNames = false, warnedDrop = false, warnedScopeBackend = false, warnedCompare = false;
        };
        State* g = nullptr;   // 진입 때 만듦(큰 표 — 정적 초기화 순서 걱정 없이)
        // 모듈이 내려갈 때(dlclose·FreeLibrary) 놓음. android 는 같은 프로세스에서 앱을 다시 켤 때마다 모듈을 다시 올려, 안 놓으면 약 8 MB 씩 쌓임(E35).
        struct StateRelease { ~StateRelease() { delete g; g = nullptr; } } stateRelease;

        void log(const char* line) {
            if(g && g->hostSet && g->host.log) g->host.log(line);
        }

        void copyName(char* dst, const char* src, const char* fallback) {
            const char* s = (src && src[0]) ? src : fallback;
            size_t n = std::strlen(s);
            if(n > NAME_BYTES - 1) {
                n = NAME_BYTES - 1;
                while(n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
            }
            std::memcpy(dst, s, n);
            dst[n] = 0;
        }

        const char* kindName(GpuProfileKind k) {
            switch(k) {
            case GpuProfileKind::PASS: return "pass";
            case GpuProfileKind::SUBPASS: return "subpass";
            case GpuProfileKind::PRESENT: return "present";
            case GpuProfileKind::COMPUTE: return "compute";
            case GpuProfileKind::TRANSFER: return "transfer";
            }
            return "node";
        }

        uint32_t firstQuery(uint32_t node) { return node * QUERIES_PER_NODE; }
        NodeRecord& record(uint32_t node) { return g->slots[node / MAX_NODES].nodes[node % MAX_NODES]; }
        bool statsOn(GpuProfileKind kind) { return g->statsReason == 0 && g->be->statsBegin && (!g->be->statsFor || g->be->statsFor(kind)); }

        NameTable* nameFor(const char* name, uint32_t scope) {
            for(uint32_t i = 0; i < g->nameCount; ++i) {
                if(g->names[i].scope == scope && std::strcmp(g->names[i].name, name) == 0) return &g->names[i];
            }
            if(g->nameCount == MAX_NAMES) {
                if(!g->warnedNames) { log("too many names; later names are dropped"); g->warnedNames = true; }
                return nullptr;
            }
            NameTable& t = g->names[g->nameCount++];
            std::memcpy(t.name, name, NAME_BYTES);
            t.scope = scope;
            t.head = t.count = 0;
            t.last = 0;
            return &t;
        }

        void addSample(const char* name, uint32_t scope, int64_t t, float ms, const uint64_t* stats) {
            NameTable* n = nameFor(name, scope);
            if(!n) return;
            n->t[n->head] = t;
            n->ms[n->head] = ms;
            n->hasStats[n->head] = stats != nullptr;
            for(uint32_t k = 0; k < STAT_COUNT; ++k) n->stats[n->head][k] = stats ? double(stats[k]) : 0.0;
            n->head = (n->head + 1) % SAMPLES;
            if(n->count < SAMPLES) ++n->count;
            n->last = ms;
        }

        // ---- 비교 판 ----
        bool compareOn() { return g->compare && g->be && g->be->drain && g->be->readSpan; }

        void warnCompare() {
            if(!g->compare || !g->be || (g->be->drain && g->be->readSpan) || g->warnedCompare) return;
            char line[160];
            std::snprintf(line, sizeof(line), "%s: compare mode is not supported; ignored", g->be->name);
            log(line);
            g->warnedCompare = true;
        }

        void sampleClock() {
            if(!g->clockOk) return;
            float gpu = 0, mem = 0;
            if(!clock::read(&gpu, &mem)) return;
            auto& c = g->clockSamples[g->clockHead];
            c.t = g->host.nowNs ? g->host.nowNs() : 0;
            c.gpu = gpu;
            c.mem = mem;
            g->clockHead = (g->clockHead + 1) % SAMPLES;
            if(g->clockCount < SAMPLES) ++g->clockCount;
        }

        enum class Span { NONE, READY, WAIT };
        /// "frame" 줄: 칸의 첫 노드 앞 자국 ~ present 가 아닌 마지막 노드 끝 자국, 통계는 그 노드들의 합(하나라도 못 읽으면 없음).
        Span frameSpan(FrameSlot& s, uint32_t base, uint32_t count, float* ms, uint64_t* sum, bool* haveStats) {
            uint32_t first = count, last = count;
            for(uint32_t i = 0; i < count; ++i) {
                const NodeRecord& r = s.nodes[i];
                if(!r.resetRecorded || !r.begun || !r.ended) continue;
                if(first == count) first = i;
                if(r.kind != GpuProfileKind::PRESENT) last = i;
            }
            if(first == count || last == count) return Span::NONE;
            if(!g->be->readSpan(firstQuery(base + first), firstQuery(base + last) + 1, ms)) return Span::WAIT;
            *haveStats = false;
            bool all = true;
            for(uint32_t k = 0; k < STAT_COUNT; ++k) sum[k] = 0;
            for(uint32_t i = first; i <= last; ++i) {
                const NodeRecord& r = s.nodes[i];
                if(!r.resetRecorded || !r.begun || !r.ended || r.kind == GpuProfileKind::PRESENT) continue;
                if(!r.stats) { all = false; continue; }
                uint64_t st[STAT_COUNT];
                if(!g->be->readStats(base + i, st)) { all = false; continue; }
                *haveStats = true;
                for(uint32_t k = 0; k < STAT_COUNT; ++k) sum[k] += st[k];
            }
            *haveStats = *haveStats && all;
            return Span::READY;
        }

        /// 칸 하나를 읽어 봄. 다 읽었으면(또는 늦어 버릴 것만 남았으면) true.
        bool readSlot(FrameSlot& s) {
            const uint32_t base = uint32_t(&s - g->slots) * MAX_NODES;
            const uint32_t count = s.nodeCount.load(std::memory_order_acquire);
            const bool late = g->frame - s.frame >= RING - 1;   // 다음 프레임에 이 칸을 다시 씀 — 준비 안 된 노드는 버림
            float ms = 0;
            uint64_t stats[STAT_COUNT];
            // 먼저 다 준비됐는지(늦지 않았으면 하나라도 안 되면 다음 프레임에 다시)
            if(!late) {
                for(uint32_t i = 0; i < count; ++i) {
                    const NodeRecord& r = s.nodes[i];
                    if(!r.resetRecorded || !r.begun || !r.ended) continue;
                    if(!g->be->readMs(firstQuery(base + i), &ms)) return false;
                    if(r.stats && !g->be->readStats(base + i, stats)) return false;
                }
                if(s.compare) {
                    float fms = 0;
                    uint64_t fsum[STAT_COUNT];
                    bool fstats = false;
                    if(frameSpan(s, base, count, &fms, fsum, &fstats) == Span::WAIT) return false;
                }
            }
            for(uint32_t i = 0; i < count; ++i) {
                const NodeRecord& r = s.nodes[i];
                if(!r.resetRecorded || !r.begun || !r.ended) continue;
                const uint32_t q = firstQuery(base + i);
                if(!g->be->readMs(q, &ms)) continue;   // 늦어서 버림(또는 disjoint)
                const bool haveStats = r.stats && g->be->readStats(base + i, stats);
                addSample(r.name, 0, s.endNs, ms, haveStats ? stats : nullptr);
                for(uint32_t k = 0; k < r.scopeCount && k < MAX_SCOPES; ++k) {
                    if(!r.scopeEnded[k]) continue;
                    float sms = 0;
                    if(!g->be->readMs(q + 2 + 2 * k, &sms)) continue;
                    char full[NAME_BYTES];
                    std::snprintf(full, sizeof(full), "%s/%s", r.name, r.scopeName[k]);
                    addSample(full, 1, s.endNs, sms, nullptr);
                }
            }
            if(s.compare) {
                float fms = 0;
                uint64_t fsum[STAT_COUNT];
                bool fstats = false;
                static const char FRAME_NAME[NAME_BYTES] = "frame";   // 이름 칸은 NAME_BYTES 를 통째로 복사함
                if(frameSpan(s, base, count, &fms, fsum, &fstats) == Span::READY) addSample(FRAME_NAME, 0, s.endNs, fms, fstats ? fsum : nullptr);
            }
            return true;
        }

        // ---- 함수 표 ----
        void hVulkanWants(GpuProfileVulkanWants* w) {
            // 통계(노드만): 정점·조각·컴퓨트 호출, 클리핑 들어간·뒤 기본 도형(서브패스는 보조 명령 버퍼 안에서 열고 닫아 이어받기 필요 없음)
            w->pipelineStatisticsQuery = 1;
            w->debugUtils = 1;   // 디버그 이름·패스 표시(③)
        }

        void hDeviceCreated(const GpuProfileHost* host) {
            g->host = *host;
            g->hostSet = true;
            if(g->be) g->be->destroy();
            g->be = nullptr;
            const Backend* be = backend::select(host->backend);
            uint32_t reason = uint32_t(GfxReason::NOT_IMPLEMENTED), statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            if(be && be->create(*host, &reason, &statsReason)) g->be = be;
            g->reason = g->be ? uint32_t(GfxReason::NONE) : reason;
            g->statsReason = g->be ? statsReason : uint32_t(GfxReason::PIPELINE_STATISTICS);
            for(FrameSlot& s : g->slots) { s.nodeCount.store(0); s.pending = false; }
            if(g->clockLine[0] && !g->clockLogged) log(g->clockLine);   // 장치 전에 연 클럭(환경 변수)
            g->clockLogged = g->clockLine[0] != 0;
            warnCompare();
            char line[200];
            std::snprintf(line, sizeof(line), "device %s: %s (reason %u), pipeline statistics %s (reason %u)", host->backend ? host->backend : "?",
                          g->be ? "timestamps on" : "no timestamps", g->reason, g->be && g->statsReason == 0 ? "on" : "off", g->statsReason);
            log(line);
        }

        void hDeviceDestroying() {
            if(g->be) g->be->destroy();
            g->be = nullptr;
            g->reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
        }

        void hSetEnabled(bool on) { g->enabled.store(on); }

        void hSetCompare(uint32_t mode) {
            g->compare = mode > 2 ? 2 : mode;
            if(g->compare && !g->clockTried) {   // 클럭 읽기는 비교 판을 처음 켤 때 한 번 엶
                g->clockTried = true;
                g->clockOk = clock::open(g->clockLine, sizeof(g->clockLine));
                if(g->hostSet) { log(g->clockLine); g->clockLogged = true; }
            }
            warnCompare();
        }

        uint32_t hClocks(float* gpuMHz, float* memoryMHz) {
            *gpuMHz = *memoryMHz = 0;
            if(!g->compare || !g->clockOk || !g->clockCount) return uint32_t(GfxReason::GPU_PROFILE_CLOCK);
            const int64_t now = g->host.nowNs ? g->host.nowNs() : 0;
            double gs = 0, ms = 0;
            uint32_t m = 0;
            for(uint32_t k = 0; k < g->clockCount; ++k) {
                const auto& c = g->clockSamples[(g->clockHead + SAMPLES - 1 - k) % SAMPLES];
                if(now - c.t > WINDOW_NS) break;
                gs += c.gpu;
                ms += c.mem;
                ++m;
            }
            if(!m) return uint32_t(GfxReason::GPU_PROFILE_CLOCK);
            *gpuMHz = float(gs / m);
            *memoryMHz = float(ms / m);
            return 0;
        }

        uint32_t hOpen(void* cmd, GpuProfileKind kind, const char* name) {
            if(!g->be || !g->enabled.load(std::memory_order_relaxed)) return GPU_PROFILE_NONE;
            FrameSlot& s = g->slots[g->current];
            const uint32_t i = s.nodeCount.fetch_add(1, std::memory_order_acq_rel);
            if(i >= MAX_NODES) {
                s.nodeCount.store(MAX_NODES);
                if(!g->warnedNodes) { log("too many nodes in a frame; later nodes are not measured"); g->warnedNodes = true; }
                return GPU_PROFILE_NONE;
            }
            NodeRecord& r = s.nodes[i];
            copyName(r.name, name, kindName(kind));
            r.kind = kind;
            r.scopeCount = 0;
            r.begun = r.ended = r.stats = false;
            for(bool& e : r.scopeEnded) e = false;
            const uint32_t node = g->current * MAX_NODES + i;
            if(cmd && compareOn()) {   // 비교 판: 프레임 첫 노드 앞, present 앞(클럭을 읽고), 노드 판이면 노드 앞마다 비움
                if(i == 0) g->be->drain(cmd);
                else if(kind == GpuProfileKind::PRESENT) {
                    sampleClock();
                    g->clockSampledThisFrame = true;
                    g->be->drain(cmd);
                }
                else if(g->compare == 2) g->be->drain(cmd);
            }
            r.resetRecorded = cmd != nullptr;
            if(cmd) g->be->reset(cmd, node);
            return node;
        }

        void hReset(void* cmd, uint32_t node) {
            if(!g->be || node == GPU_PROFILE_NONE) return;
            g->be->reset(cmd, node);
            record(node).resetRecorded = true;
        }

        void hStamp(void* cmd, uint32_t node, bool end) {
            if(!g->be || node == GPU_PROFILE_NONE) return;
            NodeRecord& r = record(node);
            if(!end) {
                g->be->write(cmd, firstQuery(node), false);
                r.begun = true;
                if(statsOn(r.kind)) {
                    g->be->statsBegin(cmd, node, r.kind);
                    r.stats = true;
                }
                return;
            }
            if(r.stats) g->be->statsEnd(cmd, node, r.kind);
            g->be->write(cmd, firstQuery(node) + 1, true);
            r.ended = true;
            if(g->be->nodeDone) g->be->nodeDone(cmd, node);
        }

        uint32_t hScopeBegin(void* cmd, uint32_t node, const char* name) {
            if(!g->be || node == GPU_PROFILE_NONE) return GPU_PROFILE_NONE;
            if(g->be->scopeReason) {   // 이 백엔드는 구간을 못 잼(패스 안 시각 없음 — GT ②c)
                if(!g->warnedScopeBackend) {
                    char line[160];
                    std::snprintf(line, sizeof(line), "%s: scopes are not measured (GfxReason %u)", g->be->name, g->be->scopeReason);
                    log(line);
                    g->warnedScopeBackend = true;
                }
                return GPU_PROFILE_NONE;
            }
            NodeRecord& r = record(node);
            if(r.scopeCount >= MAX_SCOPES) {
                if(!g->warnedScopes) {
                    char line[160];
                    std::snprintf(line, sizeof(line), "node %s: more than %u scopes; the rest are not measured (GfxReason %u)", r.name, MAX_SCOPES,
                                  uint32_t(GfxReason::GPU_PROFILE_SCOPE_FULL));
                    log(line);
                    g->warnedScopes = true;
                }
                return GPU_PROFILE_NONE;
            }
            const uint32_t k = r.scopeCount++;
            copyName(r.scopeName[k], name, "scope");
            r.scopeEnded[k] = false;
            g->be->write(cmd, firstQuery(node) + 2 + 2 * k, false);
            return k;
        }

        void hScopeEnd(void* cmd, uint32_t node, uint32_t scope) {
            if(!g->be || node == GPU_PROFILE_NONE || scope >= MAX_SCOPES) return;
            g->be->write(cmd, firstQuery(node) + 3 + 2 * scope, true);
            record(node).scopeEnded[scope] = true;
        }

        void hFrameEnd() {
            if(!g->be) return;
            ++g->frame;
            FrameSlot& done = g->slots[g->current];
            const bool cmp = compareOn();
            if(cmp && !g->clockSampledThisFrame && done.nodeCount.load() > 0) {   // present 가 없는 프레임: 끝에서 클럭을 읽고 비움
                sampleClock();
                g->be->drain(nullptr);
            }
            g->clockSampledThisFrame = false;
            if(g->be->slotDone) g->be->slotDone(g->current);
            if(done.nodeCount.load() > 0) {
                done.pending = true;
                done.compare = cmp;
                done.frame = g->frame;
                done.endNs = g->host.nowNs ? g->host.nowNs() : 0;
            }
            // 기다리는 칸을 오래된 것부터 읽음(멈추지 않음 — 준비 안 됐으면 다음 프레임에)
            for(uint32_t k = 1; k <= RING; ++k) {
                FrameSlot& s = g->slots[(g->current + k) % RING];
                if(s.pending && readSlot(s)) s.pending = false;
            }
            g->current = (g->current + 1) % RING;
            FrameSlot& next = g->slots[g->current];
            if(next.pending) {   // 늦게 읽기가 링보다 밀림 — 그 칸은 버림
                if(!g->warnedDrop) { log("results arrive later than the frame ring; dropping a frame"); g->warnedDrop = true; }
                next.pending = false;
            }
            next.nodeCount.store(0, std::memory_order_release);
        }

        uint32_t hQuery(GpuProfileEntry* out, uint32_t capacity, uint32_t* reason, uint32_t* tiled) {
            *reason = g->reason;
            *tiled = g->be && g->be->tiled ? 1u : 0u;
            if(!g->be) return 0;
            const int64_t now = g->host.nowNs ? g->host.nowNs() : 0;
            uint32_t n = 0;
            for(uint32_t i = 0; i < g->nameCount && n < capacity; ++i) {
                const NameTable& t = g->names[i];
                float sum = 0;
                double stat[STAT_COUNT] = {};
                uint32_t m = 0, sm = 0;
                for(uint32_t k = 0; k < t.count; ++k) {
                    const uint32_t at = (t.head + SAMPLES - 1 - k) % SAMPLES;
                    if(now - t.t[at] > WINDOW_NS) break;   // 오래된 쪽은 모두 창 밖
                    sum += t.ms[at];
                    ++m;
                    if(t.hasStats[at]) {
                        for(uint32_t j = 0; j < STAT_COUNT; ++j) stat[j] += t.stats[at][j];
                        ++sm;
                    }
                }
                if(m == 0) continue;   // 최근 1 초에 돌지 않은 이름(길을 바꿈)
                GpuProfileEntry& e = out[n++];
                e = GpuProfileEntry{};
                std::memcpy(e.name, t.name, NAME_BYTES);
                e.averageMs = sum / float(m);
                e.lastMs = t.last;
                e.samples = m;
                e.scope = t.scope;
                if(t.scope) e.statsReason = uint32_t(GfxReason::GPU_PROFILE_SCOPE_STATS);
                else if(sm == 0) e.statsReason = g->statsReason ? g->statsReason : uint32_t(GfxReason::PIPELINE_STATISTICS);
                else {
                    e.vertexInvocations = stat[0] / sm;
                    e.fragmentInvocations = stat[1] / sm;
                    e.computeInvocations = stat[2] / sm;
                    e.clippingInputPrimitives = stat[3] / sm;
                    e.clippingOutputPrimitives = stat[4] / sm;
                }
            }
            return n;
        }
    }
}

namespace yr::gpuprofile {
    namespace {
        // ---- 디버그 이름(③): 측정 켬/끔과 무관하게 백엔드로 넘김 ----
        void hLabelBegin(void* cmd, const char* name) {
            if(g->be && g->be->labelBegin) g->be->labelBegin(cmd, name ? name : "");
        }
        void hLabelEnd(void* cmd) {
            if(g->be && g->be->labelEnd) g->be->labelEnd(cmd);
        }
        void hObjectName(GpuDebugObjectType type, uint64_t handle, const char* name) {
            if(handle && g->be && g->be->objectName) g->be->objectName(type, handle, name ? name : "");
        }
        uint32_t hDebugNamesReason() {
            if(!g->be) return g->reason ? g->reason : uint32_t(GfxReason::NOT_IMPLEMENTED);
            if(!g->be->namesReason || !g->be->objectName) return uint32_t(GfxReason::GPU_DEBUG_NAMES);
            return g->be->namesReason();
        }
    }
}

YR_GPUPROFILE_EXPORT bool yrGpuProfileEntry(uint32_t abi, yr::GpuProfileHooks* hooks) {
    using namespace yr::gpuprofile;
    if(abi != yr::GPU_PROFILE_ABI || !hooks) return false;
    if(!g) g = new State();
    hooks->vulkanWants = hVulkanWants;
    hooks->deviceCreated = hDeviceCreated;
    hooks->deviceDestroying = hDeviceDestroying;
    hooks->setEnabled = hSetEnabled;
    hooks->open = hOpen;
    hooks->reset = hReset;
    hooks->stamp = hStamp;
    hooks->scopeBegin = hScopeBegin;
    hooks->scopeEnd = hScopeEnd;
    hooks->frameEnd = hFrameEnd;
    hooks->query = hQuery;
    hooks->labelBegin = hLabelBegin;
    hooks->labelEnd = hLabelEnd;
    hooks->objectName = hObjectName;
    hooks->debugNamesReason = hDebugNamesReason;
    hooks->setCompare = hSetCompare;
    hooks->clocks = hClocks;
    return true;
}
