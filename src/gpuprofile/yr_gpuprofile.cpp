#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#include <cstdio>
#include <cstring>

// 측정 모듈 공통(spec-29 GT): 진입·켬/끔·프레임 링·이름 묶음·결과. 백엔드 쪽은 yr_gpuprofile_<백엔드>.cpp.

#if defined(_WIN32)
#   define YR_GPUPROFILE_EXPORT extern "C" __declspec(dllexport)
#else
#   define YR_GPUPROFILE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace yr::gpuprofile {
    namespace {
        // ---- 이름 묶음: 이름마다 최근 값 링(시각·ms) ----
        constexpr uint32_t MAX_NAMES = 256;
        constexpr uint32_t SAMPLES = 512;   // 이름마다 — 1 초에 이보다 많이 돌면 창이 짧아짐
        constexpr int64_t WINDOW_NS = 1000000000;

        struct NameTable {
            char name[NAME_BYTES];
            uint32_t scope;
            int64_t t[SAMPLES];
            float ms[SAMPLES];
            uint32_t head;    // 다음에 쓸 칸
            uint32_t count;
            float last;
        };

        struct State {
            GpuProfileHost host{};
            bool hostSet = false;
            bool device = false;          // 백엔드가 질의를 만듦
            uint32_t reason = uint32_t(GfxReason::NOT_IMPLEMENTED);   // 장치가 오기 전·이 백엔드는 아직
            std::atomic<bool> enabled{ false };
            FrameSlot slots[RING];
            uint32_t current = 0;         // 기록 중인 칸
            uint64_t frame = 0;
            NameTable names[MAX_NAMES];
            uint32_t nameCount = 0;
            bool warnedNodes = false, warnedScopes = false, warnedNames = false, warnedDrop = false;
        };
        State* g = nullptr;   // 진입 때 만듦(큰 표 — 정적 초기화 순서 걱정 없이)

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

        uint32_t firstQuery(uint32_t node) { return node * QUERIES_PER_NODE; }   // node = 칸 × MAX_NODES + 칸 안 번호
        NodeRecord& record(uint32_t node) { return g->slots[node / MAX_NODES].nodes[node % MAX_NODES]; }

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

        void addSample(const char* name, uint32_t scope, int64_t t, float ms) {
            NameTable* n = nameFor(name, scope);
            if(!n) return;
            n->t[n->head] = t;
            n->ms[n->head] = ms;
            n->head = (n->head + 1) % SAMPLES;
            if(n->count < SAMPLES) ++n->count;
            n->last = ms;
        }

        /// 칸 하나를 읽어 봄. 다 읽었으면(또는 늦어 버릴 것만 남았으면) true.
        bool readSlot(FrameSlot& s) {
            const uint32_t base = uint32_t(&s - g->slots) * MAX_NODES;
            const uint32_t count = s.nodeCount.load(std::memory_order_acquire);
            const bool late = g->frame - s.frame >= RING - 1;   // 다음 프레임에 이 칸을 다시 씀 — 준비 안 된 노드는 버림
            // 먼저 다 준비됐는지(늦지 않았으면 하나라도 안 되면 다음 프레임에 다시)
            uint64_t ticks[QUERIES_PER_NODE];
            if(!late) {
                for(uint32_t i = 0; i < count; ++i) {
                    const NodeRecord& r = s.nodes[i];
                    if(!r.resetRecorded || !r.begun || !r.ended) continue;
                    if(!backend::read(firstQuery(base + i), 2, ticks)) return false;
                }
            }
            for(uint32_t i = 0; i < count; ++i) {
                const NodeRecord& r = s.nodes[i];
                if(!r.resetRecorded || !r.begun || !r.ended) continue;
                const uint32_t q = firstQuery(base + i);
                if(!backend::read(q, 2, ticks)) continue;   // 늦어서 버림
                addSample(r.name, 0, s.endNs, backend::ticksToMs(ticks[0], ticks[1]));
                for(uint32_t k = 0; k < r.scopeCount && k < MAX_SCOPES; ++k) {
                    if(!r.scopeEnded[k]) continue;
                    uint64_t st[2];
                    if(!backend::read(q + 2 + 2 * k, 2, st)) continue;
                    char full[NAME_BYTES];
                    std::snprintf(full, sizeof(full), "%s/%s", r.name, r.scopeName[k]);
                    addSample(full, 1, s.endNs, backend::ticksToMs(st[0], st[1]));
                }
            }
            return true;
        }

        // ---- 함수 표 ----
        void hDeviceCreated(const GpuProfileHost* host) {
            g->host = *host;
            g->hostSet = true;
            if(g->device) backend::destroy();
            uint32_t reason = 0;
            g->device = backend::create(*host, &reason);
            g->reason = g->device ? uint32_t(GfxReason::NONE) : reason;
            for(FrameSlot& s : g->slots) { s.nodeCount.store(0); s.pending = false; }
            char line[160];
            std::snprintf(line, sizeof(line), "device %s: %s (reason %u)", host->backend ? host->backend : "?",
                          g->device ? "timestamps on" : "no timestamps", g->reason);
            log(line);
        }

        void hDeviceDestroying() {
            if(g->device) backend::destroy();
            g->device = false;
            g->reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
        }

        void hSetEnabled(bool on) { g->enabled.store(on); }

        uint32_t hOpen(void* cmd, GpuProfileKind kind, const char* name) {
            if(!g->device || !g->enabled.load(std::memory_order_relaxed)) return GPU_PROFILE_NONE;
            FrameSlot& s = g->slots[g->current];
            const uint32_t i = s.nodeCount.fetch_add(1, std::memory_order_acq_rel);
            if(i >= MAX_NODES) {
                s.nodeCount.store(MAX_NODES);
                if(!g->warnedNodes) { log("too many nodes in a frame; later nodes are not measured"); g->warnedNodes = true; }
                return GPU_PROFILE_NONE;
            }
            NodeRecord& r = s.nodes[i];
            copyName(r.name, name, kindName(kind));
            r.scopeCount = 0;
            r.begun = r.ended = false;
            for(bool& e : r.scopeEnded) e = false;
            const uint32_t node = g->current * MAX_NODES + i;
            r.resetRecorded = cmd != nullptr;
            if(cmd) backend::reset(cmd, firstQuery(node), QUERIES_PER_NODE);
            return node;
        }

        void hReset(void* cmd, uint32_t node) {
            if(!g->device || node == GPU_PROFILE_NONE) return;
            backend::reset(cmd, firstQuery(node), QUERIES_PER_NODE);
            record(node).resetRecorded = true;
        }

        void hStamp(void* cmd, uint32_t node, bool end) {
            if(!g->device || node == GPU_PROFILE_NONE) return;
            backend::write(cmd, firstQuery(node) + (end ? 1 : 0), end);
            NodeRecord& r = record(node);
            if(end) r.ended = true;
            else r.begun = true;
        }

        uint32_t hScopeBegin(void* cmd, uint32_t node, const char* name) {
            if(!g->device || node == GPU_PROFILE_NONE) return GPU_PROFILE_NONE;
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
            backend::write(cmd, firstQuery(node) + 2 + 2 * k, false);
            return k;
        }

        void hScopeEnd(void* cmd, uint32_t node, uint32_t scope) {
            if(!g->device || node == GPU_PROFILE_NONE || scope >= MAX_SCOPES) return;
            backend::write(cmd, firstQuery(node) + 3 + 2 * scope, true);
            record(node).scopeEnded[scope] = true;
        }

        void hFrameEnd() {
            if(!g->device) return;
            ++g->frame;
            FrameSlot& done = g->slots[g->current];
            if(done.nodeCount.load() > 0) {
                done.pending = true;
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
            *tiled = g->device && backend::tiled() ? 1u : 0u;
            if(!g->device) return 0;
            const int64_t now = g->host.nowNs ? g->host.nowNs() : 0;
            uint32_t n = 0;
            for(uint32_t i = 0; i < g->nameCount && n < capacity; ++i) {
                const NameTable& t = g->names[i];
                float sum = 0;
                uint32_t m = 0;
                for(uint32_t k = 0; k < t.count; ++k) {
                    const uint32_t at = (t.head + SAMPLES - 1 - k) % SAMPLES;
                    if(now - t.t[at] > WINDOW_NS) break;   // 오래된 쪽은 모두 창 밖
                    sum += t.ms[at];
                    ++m;
                }
                if(m == 0) continue;   // 최근 1 초에 돌지 않은 이름(길을 바꿈)
                GpuProfileEntry& e = out[n++];
                std::memcpy(e.name, t.name, NAME_BYTES);
                e.averageMs = sum / float(m);
                e.lastMs = t.last;
                e.samples = m;
                e.scope = t.scope;
            }
            return n;
        }
    }
}

YR_GPUPROFILE_EXPORT bool yrGpuProfileEntry(uint32_t abi, yr::GpuProfileHooks* hooks) {
    using namespace yr::gpuprofile;
    if(abi != yr::GPU_PROFILE_ABI || !hooks) return false;
    if(!g) g = new State();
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
    return true;
}
