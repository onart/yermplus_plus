#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <d3d12.h>   // 형만 — 엔진이 넘긴 장치·큐의 COM 메서드로 부름(d3d12.lib 링크 없음)
#include <cstring>

// 측정 모듈의 D3D12 쪽(spec-29 GT ②a): TIMESTAMP 질의 힙(링 전체)·PIPELINE_STATISTICS 질의 힙(노드마다), 늘 매핑한 readback 버퍼 하나.
// 노드 뒤 자국 다음(렌더 패스 밖 — 엔진이 close 뒤에 뒤 자국을 찍음)에 그 노드가 쓴 질의만 resolve. 준비 판정: 노드를 열 때 CPU 가 자리를
// 0 으로 비우고, GPU 가 resolve 한 시각이 0 이 아니면 끝남(통계는 같은 노드의 뒤 시각과 함께 resolve 되므로 그것으로 봄).
// 디버그 이름(③b): 자원은 ID3D12Object::SetName, 패스 표시는 명령 목록 BeginEvent/EndEvent(메타 0 = UTF-16 문자열 — PIX 꼴).

namespace yr::gpuprofile {
    namespace {
        constexpr uint64_t STATS_BYTES = sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
        constexpr uint64_t TS_BYTES = uint64_t(QUERY_COUNT) * 8;

        struct D12 {
            ID3D12Device* device = nullptr;
            bool enhancedBarriers = false;   // 비교 판: 전역 장벽(ID3D12GraphicsCommandList7::Barrier)
            void (*log)(const char*) = nullptr;   // 엔진 로그(비교 판 알림)
            ID3D12QueryHeap* ts = nullptr;
            ID3D12QueryHeap* stats = nullptr;
            ID3D12Resource* readback = nullptr;
            uint8_t* mapped = nullptr;
            uint64_t frequency = 0;
            std::atomic<uint8_t> used[NODE_COUNT];     // 노드마다 쓴 시각 질의 수(앞 0·뒤 1·구간 2..)의 끝 — resolve 범위
            bool statsOn[NODE_COUNT] = {};
        };
        D12* d = nullptr;

        void destroy() {
            if(!d) return;
            if(d->readback) { d->readback->Unmap(0, nullptr); d->readback->Release(); }
            if(d->ts) d->ts->Release();
            if(d->stats) d->stats->Release();
            delete d;
            d = nullptr;
        }

        uint64_t* tsAt(uint32_t q) { return reinterpret_cast<uint64_t*>(d->mapped + uint64_t(q) * 8); }
        D3D12_QUERY_DATA_PIPELINE_STATISTICS* statsAt(uint32_t node) {
            return reinterpret_cast<D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(d->mapped + TS_BYTES + uint64_t(node) * STATS_BYTES);
        }

        bool create(const GpuProfileHost& host, uint32_t* reason, uint32_t* statsReason) {
            destroy();
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            if(!host.d3d12Device || !host.d3d12Queue) {
                *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
                return false;
            }
            d = new D12();
            d->device = static_cast<ID3D12Device*>(host.d3d12Device);
            UINT64 f = 0;
            if(FAILED(static_cast<ID3D12CommandQueue*>(host.d3d12Queue)->GetTimestampFrequency(&f)) || f == 0) {
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            d->frequency = f;
            D3D12_QUERY_HEAP_DESC hd{};
            hd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            hd.Count = QUERY_COUNT;
            if(FAILED(d->device->CreateQueryHeap(&hd, IID_PPV_ARGS(&d->ts)))) {
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            D3D12_HEAP_PROPERTIES hp{};
            hp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rd.Width = TS_BYTES + uint64_t(NODE_COUNT) * STATS_BYTES;
            rd.Height = 1;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.SampleDesc.Count = 1;
            rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if(FAILED(d->device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&d->readback))) ||
               FAILED(d->readback->Map(0, nullptr, reinterpret_cast<void**>(&d->mapped)))) {
                if(d->readback) { d->readback->Release(); d->readback = nullptr; }
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            std::memset(d->mapped, 0, size_t(rd.Width));
            for(auto& u : d->used) u.store(0);
            hd.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
            hd.Count = NODE_COUNT;
            if(SUCCEEDED(d->device->CreateQueryHeap(&hd, IID_PPV_ARGS(&d->stats)))) *statsReason = 0;
            else d->stats = nullptr;
            D3D12_FEATURE_DATA_D3D12_OPTIONS12 o12{};
            d->log = host.log;
            d->enhancedBarriers = SUCCEEDED(d->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &o12, sizeof(o12))) && o12.EnhancedBarriersSupported;
            *reason = 0;
            return true;
        }

        void reset(void*, uint32_t node) {
            std::memset(tsAt(node * QUERIES_PER_NODE), 0, size_t(QUERIES_PER_NODE) * 8);   // 0 = 아직(GPU 가 resolve 하면 채움)
            d->used[node].store(0);
            d->statsOn[node] = false;
        }

        void write(void* cmd, uint32_t query, bool) {
            static_cast<ID3D12GraphicsCommandList*>(cmd)->EndQuery(d->ts, D3D12_QUERY_TYPE_TIMESTAMP, query);
            const uint32_t node = query / QUERIES_PER_NODE;
            const uint8_t n = uint8_t(query % QUERIES_PER_NODE + 1);
            uint8_t cur = d->used[node].load();
            while(cur < n && !d->used[node].compare_exchange_weak(cur, n)) {}
        }

        void statsBegin(void* cmd, uint32_t node, GpuProfileKind) {
            static_cast<ID3D12GraphicsCommandList*>(cmd)->BeginQuery(d->stats, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, node);
            d->statsOn[node] = true;
        }
        void statsEnd(void* cmd, uint32_t node, GpuProfileKind) {
            static_cast<ID3D12GraphicsCommandList*>(cmd)->EndQuery(d->stats, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, node);
        }

        void nodeDone(void* cmd, uint32_t node) {
            auto list = static_cast<ID3D12GraphicsCommandList*>(cmd);
            const uint32_t first = node * QUERIES_PER_NODE;
            const uint32_t count = d->used[node].load();
            if(count) list->ResolveQueryData(d->ts, D3D12_QUERY_TYPE_TIMESTAMP, first, count, d->readback, uint64_t(first) * 8);
            if(d->statsOn[node]) {
                list->ResolveQueryData(d->stats, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, node, 1, d->readback, TS_BYTES + uint64_t(node) * STATS_BYTES);
            }
        }

        bool readSpan(uint32_t begin, uint32_t end, float* ms) {
            const uint64_t a = *tsAt(begin), b = *tsAt(end);
            if(a == 0 || b == 0) return false;
            *ms = float(double(b - a) * 1000.0 / double(d->frequency));
            return true;
        }

        bool readMs(uint32_t first, float* ms) { return readSpan(first, first + 1, ms); }

        /// 비교 판: 전역 장벽(SYNC_ALL → SYNC_ALL) — 장치가 enhanced barriers 를 못 하면 아무것도 안 함(그때 "frame" 은 앞 일과 겹칠 수 있음, 한 번 로그).
        void drain(void* cmd) {
            if(!cmd) return;
            if(!d->enhancedBarriers) {
                static bool warned = false;
                if(!warned && d->log) { d->log("d3d12: no enhanced barriers; compare drains are skipped"); warned = true; }
                return;
            }
            ID3D12GraphicsCommandList7* l7 = nullptr;
            if(FAILED(static_cast<ID3D12GraphicsCommandList*>(cmd)->QueryInterface(__uuidof(ID3D12GraphicsCommandList7), reinterpret_cast<void**>(&l7)))) return;
            D3D12_GLOBAL_BARRIER gb{};
            gb.SyncBefore = D3D12_BARRIER_SYNC_ALL;
            gb.SyncAfter = D3D12_BARRIER_SYNC_ALL;
            gb.AccessBefore = D3D12_BARRIER_ACCESS_COMMON;
            gb.AccessAfter = D3D12_BARRIER_ACCESS_COMMON;
            D3D12_BARRIER_GROUP group{};
            group.Type = D3D12_BARRIER_TYPE_GLOBAL;
            group.NumBarriers = 1;
            group.pGlobalBarriers = &gb;
            l7->Barrier(1, &group);
            l7->Release();
        }

        bool readStats(uint32_t node, uint64_t out[STAT_COUNT]) {
            if(*tsAt(node * QUERIES_PER_NODE + 1) == 0) return false;   // 같은 목록의 뒤 시각과 함께 resolve 됨
            const D3D12_QUERY_DATA_PIPELINE_STATISTICS& ps = *statsAt(node);
            out[0] = ps.VSInvocations;
            out[1] = ps.PSInvocations;
            out[2] = ps.CSInvocations;
            out[3] = ps.CInvocations;
            out[4] = ps.CPrimitives;
            return true;
        }

        bool statsFor(GpuProfileKind) { return d && d->stats; }
    }

    namespace {
        void labelBegin(void* cmd, const char* name) {
            const WideName w(name);
            static_cast<ID3D12GraphicsCommandList*>(cmd)->BeginEvent(0, w.str(), UINT((w.length() + 1) * sizeof(wchar_t)));
        }
        void labelEnd(void* cmd) { static_cast<ID3D12GraphicsCommandList*>(cmd)->EndEvent(); }
        /// handle 은 ID3D12Object*(리소스·PSO 등).
        void objectName(GpuDebugObjectType, uint64_t handle, const char* name) {
            const WideName w(name);
            reinterpret_cast<ID3D12Object*>(uintptr_t(handle))->SetName(w.str());
        }
        uint32_t namesReason() { return 0; }
    }

    extern const Backend D3D12_BACKEND;
    const Backend D3D12_BACKEND = { "d3d12", create, destroy, reset, write, statsBegin, statsEnd, nodeDone, nullptr, readMs, readStats, statsFor, false, 0,
                                    labelBegin, labelEnd, objectName, namesReason, drain, readSpan };
}
