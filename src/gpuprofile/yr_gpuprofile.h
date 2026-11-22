#ifndef YR_GPUPROFILE_H_
#define YR_GPUPROFILE_H_

// 측정 모듈 yr_gpuprofile 안쪽(spec-29 GT). 엔진에 링크하지 않고 경계 꼴(yr_gpu_profile_abi.h)만 봅니다.
//   공통(yr_gpuprofile.cpp)   진입·켬/끔·프레임 링·노드 자리·이름 묶음(1 초 창)·결과
//   백엔드(yr_gpuprofile_<백엔드>.cpp)   원래 핸들로 시각·통계 질의를 만들고·쓰고·읽음. backend::select 가 host->backend 로 고름
//                                       (yr_gpuprofile_select.cpp — 단위 시험은 가짜를 고름)
// 자리: 프레임 링 RING 칸 × 칸마다 노드 MAX_NODES 개 × 노드마다 시각 질의 QUERIES_PER_NODE 개(앞·뒤 + 구간 MAX_SCOPES 쌍)
//       + 노드마다 통계 질의 하나(노드 번호 그대로).

#include <atomic>
#include <cstdint>
#include "../core/yr_gpu_profile_abi.h"

namespace yr::gpuprofile {

    inline constexpr uint32_t RING = 4;                       // 프레임 링(늦게 읽기 — FRAMES_IN_FLIGHT 보다 넉넉히)
    inline constexpr uint32_t MAX_NODES = 512;                // 한 프레임 노드 수
    inline constexpr uint32_t MAX_SCOPES = 7;                 // 한 노드의 구간 수
    inline constexpr uint32_t QUERIES_PER_NODE = 2 + 2 * MAX_SCOPES;
    inline constexpr uint32_t QUERIES_PER_FRAME = MAX_NODES * QUERIES_PER_NODE;
    inline constexpr uint32_t QUERY_COUNT = RING * QUERIES_PER_FRAME;
    inline constexpr uint32_t NODE_COUNT = RING * MAX_NODES;  // 통계 질의 수(노드 번호 = 통계 질의 번호)
    inline constexpr uint32_t NAME_BYTES = 64;
    inline constexpr uint32_t STAT_COUNT = 5;                 // 정점·조각·컴퓨트 호출, 클리핑 들어간·뒤 기본 도형

    /// 한 프레임에 잡은 노드 하나. 기록 스레드가 자기 노드 칸만 씀(open 이 원자적으로 나눔).
    struct NodeRecord {
        char name[NAME_BYTES];
        GpuProfileKind kind;
        uint32_t scopeCount;
        bool resetRecorded;       // 질의를 비우는 명령을 기록함(안 비운 질의는 읽지 않음)
        bool begun, ended;        // 노드 앞뒤 자국을 기록함
        bool stats;               // 통계 질의를 열고 닫음
        bool scopeEnded[MAX_SCOPES];
        char scopeName[MAX_SCOPES][NAME_BYTES];
    };

    struct FrameSlot {
        std::atomic<uint32_t> nodeCount{ 0 };
        NodeRecord nodes[MAX_NODES];
        bool pending = false;     // 기록을 마치고 읽기를 기다림
        bool compare = false;     // 비교 판으로 기록함 — "frame" 줄을 만듦
        uint64_t frame = 0;       // 몇 번째 프레임(늦은 정도를 봄)
        int64_t endNs = 0;        // 그 프레임을 마친 시각(1 초 창에 씀)
    };

    /// 백엔드 함수 표. 노드 번호 node = 칸 × MAX_NODES + 칸 안 번호, 시각 질의 번호 = node × QUERIES_PER_NODE + k.
    struct Backend {
        const char* name;
        /// 장치가 생김. 시각 질의를 만들 수 있으면 true, 아니면 *reason(GfxReason 값). *statsReason 은 통계가 없으면 그 까닭(있으면 0).
        bool (*create)(const GpuProfileHost& host, uint32_t* reason, uint32_t* statsReason);
        void (*destroy)();
        /// 노드 자리를 비움(렌더 패스 밖). 칸의 첫 노드면 칸 시작도(D3D11 disjoint).
        void (*reset)(void* cmd, uint32_t node);
        /// 시각 질의 하나를 씀(end 면 앞선 일이 끝난 뒤).
        void (*write)(void* cmd, uint32_t query, bool end);
        /// 노드 통계 열기·닫기(통계가 있을 때만 부름). kind 는 서브패스 판정에 씀.
        void (*statsBegin)(void* cmd, uint32_t node, GpuProfileKind kind);
        void (*statsEnd)(void* cmd, uint32_t node, GpuProfileKind kind);
        /// 노드 뒤 자국 다음(렌더 패스 밖이 아닐 수 있음 — 서브패스): 읽기 준비(D3D12 resolve). 없어도 됨.
        void (*nodeDone)(void* cmd, uint32_t node);
        /// 칸 하나의 기록이 끝남(tick, 프레임 끝). D3D11 disjoint 닫기. 없어도 됨.
        void (*slotDone)(uint32_t slot);
        /// 앞뒤 두 시각 질의(first, first + 1)를 기다리지 않고 읽어 ms 로. 준비 안 됐거나 버릴 값(disjoint)이면 false.
        bool (*readMs)(uint32_t first, float* ms);
        /// 노드 통계를 기다리지 않고 읽음. 준비 안 됐으면 false.
        bool (*readStats)(uint32_t node, uint64_t out[STAT_COUNT]);
        /// 이 노드 종류는 통계를 잴 수 있나(Vulkan 서브패스 = inheritedQueries).
        bool (*statsFor)(GpuProfileKind kind);
        bool tiled;
        /// 0 이면 구간을 잼. 아니면 그 까닭(GfxReason 값 — WebGPU·WebGL 은 GPU_PROFILE_SCOPE_IN_PASS): 구간 줄을 만들지 않고 한 번 로그.
        uint32_t scopeReason;
        // ---- 디버그 이름(③): 없으면 그 백엔드는 GPU_DEBUG_NAMES ----
        /// 패스 표시 시작·끝(cmd 는 자국과 같음).
        void (*labelBegin)(void* cmd, const char* name);
        void (*labelEnd)(void* cmd);
        /// 원래 핸들 하나에 이름.
        void (*objectName)(GpuDebugObjectType type, uint64_t handle, const char* name);
        /// create 뒤 디버그 이름을 할 수 있으면 0, 아니면 GfxReason 값(장치에 확장이 없음 등).
        uint32_t (*namesReason)();
        // ---- 비교 판(ABI 6): 둘 다 있어야 비교 판이 돎 ----
        /// GPU 를 비움 — 앞서 낸 일이 끝난 뒤에 다음 일이 시작되게(D3D11·GL 은 CPU 가 기다림, Vulkan·D3D12 는 명령 안 전역 장벽).
        /// cmd 는 노드 open 의 것(렌더 패스 밖), nullptr 이면 프레임 끝(즉시 백엔드만 뜻이 있음).
        void (*drain)(void* cmd);
        /// 같은 칸의 두 시각 질의(다른 노드의 것이어도 됨)를 기다리지 않고 읽어 ms 로("frame" 줄). 준비 안 됐거나 버릴 값이면 false.
        bool (*readSpan)(uint32_t begin, uint32_t end, float* ms);
    };

    /// GPU 클럭 읽기(비교 판 — yr_gpuprofile_clock.cpp: win NVIDIA NVML, 그 밖은 없음; 단위 시험은 가짜).
    namespace clock {
        /// 처음 한 번. 되면 true. line 에 로그 한 줄(장치 이름이나 못 하는 까닭).
        bool open(char* line, uint32_t size);
        /// 코어·메모리 현재 클럭(MHz). 못 읽으면 false.
        bool read(float* gpuMHz, float* memoryMHz);
    }

#if defined(_WIN32)
    /// D3D 디버그 이름·패스 표시용 UTF-8 → UTF-16(널 끝, 127 글자까지 — 넘으면 자름). yr_gpuprofile_d3d11.cpp 에 정의(D3D11·D3D12 가 씀).
    class WideName {
    public:
        explicit WideName(const char* utf8) noexcept;
        const wchar_t* str() const noexcept { return text; }
        /// 널 끝을 뺀 글자 수.
        uint32_t length() const noexcept { return n; }
    private:
        wchar_t text[128];
        uint32_t n = 0;
    };
#endif

    namespace backend {
        /// host->backend 이름으로 백엔드를 고름(없으면 nullptr — 그 백엔드는 아직).
        const Backend* select(const char* backendName);
    }
}

#endif // YR_GPUPROFILE_H_
