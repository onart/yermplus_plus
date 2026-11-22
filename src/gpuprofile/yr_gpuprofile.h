#ifndef YR_GPUPROFILE_H_
#define YR_GPUPROFILE_H_

// 측정 모듈 yr_gpuprofile 안쪽(spec-29 GT). 엔진에 링크하지 않고 경계 꼴(yr_gpu_profile_abi.h)만 봅니다.
//   공통(yr_gpuprofile.cpp)   진입·켬/끔·프레임 링·노드 자리·이름 묶음(1 초 창)·결과
//   백엔드(yr_gpuprofile_<백엔드>.cpp)   원래 핸들로 시각 질의를 만들고·쓰고·읽음
// 자리: 프레임 링 RING 칸 × 칸마다 노드 MAX_NODES 개 × 노드마다 질의 QUERIES_PER_NODE 개(앞·뒤 + 구간 MAX_SCOPES 쌍).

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
    inline constexpr uint32_t NAME_BYTES = 64;

    /// 한 프레임에 잡은 노드 하나. 기록 스레드가 자기 노드 칸만 씀(open 이 원자적으로 나눔).
    struct NodeRecord {
        char name[NAME_BYTES];
        uint32_t scopeCount;
        bool resetRecorded;       // 질의를 비우는 명령을 기록함(안 비운 질의는 읽지 않음)
        bool begun, ended;        // 노드 앞뒤 자국을 기록함
        bool scopeEnded[MAX_SCOPES];
        char scopeName[MAX_SCOPES][NAME_BYTES];
    };

    struct FrameSlot {
        std::atomic<uint32_t> nodeCount{ 0 };
        NodeRecord nodes[MAX_NODES];
        bool pending = false;     // 기록을 마치고 읽기를 기다림
        uint64_t frame = 0;       // 몇 번째 프레임(늦은 정도를 봄)
        int64_t endNs = 0;        // 그 프레임을 마친 시각(1 초 창에 씀)
    };

    /// 백엔드 함수(링크된 백엔드 하나가 정의 — ① Vulkan).
    namespace backend {
        /// 장치가 생김. 시각 질의를 만들 수 있으면 true, 아니면 *reason(GfxReason 값)을 채우고 false.
        bool create(const GpuProfileHost& host, uint32_t* reason);
        void destroy();
        void reset(void* cmd, uint32_t firstQuery, uint32_t count);
        void write(void* cmd, uint32_t query, bool end);
        /// [first, first + count) 를 기다리지 않고 읽음. 다 준비되면 out 에 틱 값을 쓰고 true.
        bool read(uint32_t first, uint32_t count, uint64_t* out);
        /// 틱 두 값의 차를 ms 로(유효 비트 마스크·주기).
        float ticksToMs(uint64_t begin, uint64_t end);
        bool tiled();
    }
}

#endif // YR_GPUPROFILE_H_
