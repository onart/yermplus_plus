#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <d3d11.h>   // 형만 — 엔진이 넘긴 장치·즉시 컨텍스트의 COM 메서드로 부름(d3d11.lib 링크 없음)
#include <d3d11_1.h>   // ID3DUserDefinedAnnotation(패스 표시, ③b)
#include <cstring>

// 측정 모듈의 D3D11 쪽(spec-29 GT ②a): 즉시 컨텍스트에 TIMESTAMP(노드·구간 앞뒤)와 칸마다 TIMESTAMP_DISJOINT(칸 첫 노드에서 열고
// 프레임 끝에 닫음 — Disjoint 면 그 칸의 값을 버림), 노드마다 PIPELINE_STATISTICS. 질의 객체는 처음 쓸 때 만들고 다시 씀.
// GetData 는 기다리지 않되 내보내기는 허용(플래그 0): DONOTFLUSH 면 화면 표시가 없는 앱(gputest)에서 명령이 GPU 로 가지 않아 끝나지 않음.
// 디버그 이름(③b): 자원은 SetPrivateData(WKPDID_D3DDebugObjectName), 패스 표시는 즉시 컨텍스트의 ID3DUserDefinedAnnotation.

namespace yr::gpuprofile {
    WideName::WideName(const char* utf8) noexcept {
        const int w = utf8 && utf8[0] ? MultiByteToWideChar(CP_UTF8, 0, utf8, -1, text, int(sizeof(text) / sizeof(text[0]))) : 0;
        if(w <= 0) {   // 비었거나 넘침(넘치면 0 — 앞을 잘라 다시)
            n = 0;
            text[0] = 0;
            if(utf8 && utf8[0]) {
                const int k = MultiByteToWideChar(CP_UTF8, 0, utf8, int(std::strlen(utf8)), text, int(sizeof(text) / sizeof(text[0])) - 1);
                n = k > 0 ? uint32_t(k) : 0;
                text[n] = 0;
            }
            return;
        }
        n = uint32_t(w - 1);
    }

    namespace {
        // {429b8c22-9188-4b0c-8742-acb0bf85c200} — d3dcommon.h 의 WKPDID_D3DDebugObjectName(dxguid.lib 링크 없이)
        constexpr GUID DEBUG_OBJECT_NAME = { 0x429b8c22, 0x9188, 0x4b0c, { 0x87, 0x42, 0xac, 0xb0, 0xbf, 0x85, 0xc2, 0x00 } };

        struct D11 {
            ID3D11Device* device = nullptr;
            ID3D11DeviceContext* context = nullptr;
            ID3D11Query* ts[QUERY_COUNT] = {};
            ID3D11Query* stats[NODE_COUNT] = {};
            ID3D11Query* disjoint[RING] = {};
            ID3D11Query* drainEvent = nullptr;   // 비교 판: 이 이벤트가 끝날 때까지 CPU 가 기다림
            bool disjointOpen[RING] = {};
            bool disjointRead[RING] = {};     // 이 칸의 disjoint 결과를 읽었음
            bool disjointBad[RING] = {};      // 읽은 결과가 Disjoint
            uint64_t frequency[RING] = {};
            bool statsOk = false;
            ID3DUserDefinedAnnotation* annotation = nullptr;   // 패스 표시(③b — 없으면 이름만)
        };
        D11* d = nullptr;

        ID3D11Query* make(D3D11_QUERY type) {
            D3D11_QUERY_DESC qd{};
            qd.Query = type;
            ID3D11Query* q = nullptr;
            if(FAILED(d->device->CreateQuery(&qd, &q))) return nullptr;
            return q;
        }

        void destroy() {
            if(!d) return;
            for(ID3D11Query*& q : d->ts) if(q) { q->Release(); q = nullptr; }
            for(ID3D11Query*& q : d->stats) if(q) { q->Release(); q = nullptr; }
            for(ID3D11Query*& q : d->disjoint) if(q) { q->Release(); q = nullptr; }
            if(d->drainEvent) d->drainEvent->Release();
            if(d->annotation) d->annotation->Release();
            delete d;
            d = nullptr;
        }

        bool create(const GpuProfileHost& host, uint32_t* reason, uint32_t* statsReason) {
            destroy();
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            if(!host.d3d11Device || !host.d3d11Context) {
                *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
                return false;
            }
            d = new D11();
            d->device = static_cast<ID3D11Device*>(host.d3d11Device);
            d->context = static_cast<ID3D11DeviceContext*>(host.d3d11Context);
            // 시각·disjoint 질의를 하나씩 만들어 봄(못 만들면 없음)
            ID3D11Query* probe = make(D3D11_QUERY_TIMESTAMP_DISJOINT);
            if(!probe) {
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            d->disjoint[0] = probe;
            if(ID3D11Query* s = make(D3D11_QUERY_PIPELINE_STATISTICS)) {
                d->stats[0] = s;
                d->statsOk = true;
                *statsReason = 0;
            }
            void* a = nullptr;
            if(SUCCEEDED(d->context->QueryInterface(__uuidof(ID3DUserDefinedAnnotation), &a))) d->annotation = static_cast<ID3DUserDefinedAnnotation*>(a);
            *reason = 0;
            return true;
        }

        void labelBegin(void*, const char* name) {
            if(!d->annotation) return;
            const WideName w(name);
            d->annotation->BeginEvent(w.str());
        }
        void labelEnd(void*) { if(d->annotation) d->annotation->EndEvent(); }

        /// handle 은 ID3D11DeviceChild*(자원·뷰·상태·셰이더 모두) — 종류는 보지 않음.
        void objectName(GpuDebugObjectType, uint64_t handle, const char* name) {
            auto child = reinterpret_cast<ID3D11DeviceChild*>(uintptr_t(handle));
            child->SetPrivateData(DEBUG_OBJECT_NAME, 0, nullptr);   // 바꿀 때 지난 값을 지워야 디버그 층이 경고하지 않음
            child->SetPrivateData(DEBUG_OBJECT_NAME, UINT(std::strlen(name)), name);
        }
        uint32_t namesReason() { return 0; }

        void reset(void*, uint32_t node) {
            const uint32_t slot = node / MAX_NODES;
            if(!d->disjointOpen[slot]) {   // 칸 첫 노드: disjoint 열기
                if(!d->disjoint[slot]) d->disjoint[slot] = make(D3D11_QUERY_TIMESTAMP_DISJOINT);
                if(d->disjoint[slot]) {
                    d->context->Begin(d->disjoint[slot]);
                    d->disjointOpen[slot] = true;
                    d->disjointRead[slot] = d->disjointBad[slot] = false;
                }
            }
        }

        void write(void*, uint32_t query, bool) {
            if(!d->ts[query]) d->ts[query] = make(D3D11_QUERY_TIMESTAMP);
            if(d->ts[query]) d->context->End(d->ts[query]);
        }

        void statsBegin(void*, uint32_t node, GpuProfileKind) {
            if(!d->stats[node]) d->stats[node] = make(D3D11_QUERY_PIPELINE_STATISTICS);
            if(d->stats[node]) d->context->Begin(d->stats[node]);
        }
        void statsEnd(void*, uint32_t node, GpuProfileKind) {
            if(d->stats[node]) d->context->End(d->stats[node]);
        }

        void slotDone(uint32_t slot) {
            if(d->disjointOpen[slot]) {
                d->context->End(d->disjoint[slot]);
                d->disjointOpen[slot] = false;
            }
        }

        bool slotFrequency(uint32_t slot, uint64_t* f) {
            if(d->disjointOpen[slot] || !d->disjoint[slot]) return false;
            if(!d->disjointRead[slot]) {
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
                if(d->context->GetData(d->disjoint[slot], &dj, sizeof(dj), 0) != S_OK) return false;
                d->disjointRead[slot] = true;
                d->disjointBad[slot] = dj.Disjoint == TRUE || dj.Frequency == 0;
                d->frequency[slot] = dj.Frequency;
            }
            if(d->disjointBad[slot]) return false;   // 그 칸의 값은 버림
            *f = d->frequency[slot];
            return true;
        }

        bool readSpan(uint32_t begin, uint32_t end, float* ms) {
            uint64_t f = 0;
            if(!slotFrequency(begin / QUERIES_PER_FRAME, &f)) return false;
            uint64_t a = 0, b = 0;
            if(!d->ts[begin] || !d->ts[end]) return false;
            if(d->context->GetData(d->ts[begin], &a, sizeof(a), 0) != S_OK) return false;
            if(d->context->GetData(d->ts[end], &b, sizeof(b), 0) != S_OK) return false;
            *ms = float(double(b - a) * 1000.0 / double(f));
            return true;
        }

        bool readMs(uint32_t first, float* ms) { return readSpan(first, first + 1, ms); }

        /// 비교 판: 이벤트 질의를 내고 GPU 가 거기까지 끝낼 때까지 CPU 가 기다림(GetData 플래그 0 — 내보내기 허용). cmd 는 보지 않음(즉시 컨텍스트).
        void drain(void*) {
            if(!d->drainEvent) d->drainEvent = make(D3D11_QUERY_EVENT);
            if(!d->drainEvent) return;
            d->context->End(d->drainEvent);
            BOOL done = FALSE;
            while(d->context->GetData(d->drainEvent, &done, sizeof(done), 0) != S_OK) {}
        }

        bool readStats(uint32_t node, uint64_t out[STAT_COUNT]) {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS ps{};
            if(!d->stats[node] || d->context->GetData(d->stats[node], &ps, sizeof(ps), 0) != S_OK) return false;
            out[0] = ps.VSInvocations;
            out[1] = ps.PSInvocations;
            out[2] = ps.CSInvocations;
            out[3] = ps.CInvocations;
            out[4] = ps.CPrimitives;
            return true;
        }

        bool statsFor(GpuProfileKind) { return d && d->statsOk; }
    }

    extern const Backend D3D11_BACKEND;
    const Backend D3D11_BACKEND = { "d3d11", create, destroy, reset, write, statsBegin, statsEnd, nullptr, slotDone, readMs, readStats, statsFor, false, 0,
                                    labelBegin, labelEnd, objectName, namesReason, drain, readSpan };
}
