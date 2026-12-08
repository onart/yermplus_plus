#ifndef YR_LINE_WARP_COVER_H_
#define YR_LINE_WARP_COVER_H_

// 비틀어 섞기 덮개(spec-47b MK1): 사이 그림의 영역 경계 고리(닫힌 폴리라인)로 픽셀마다 「이 픽셀을 덮는 영역」 비트를 만드는 컴퓨트 노드
// LineWarpCover, 그리고 굽힌 커널(WarpKernel)을 LineFill 단위·덮개 영역·섞기 칸으로 펴는 lineWarpBuild.
//
//   영역   영역 r(0 ~ 31)의 안 = 그 영역 경계 고리들의 짝홀 규칙(고리가 여럿이면 겹친 곳은 구멍). 픽셀은 중심 (x + 0.5, y + 0.5) 로 판정.
//          닫힘 표시와 상관없이 고리는 늘 닫힌 것으로 셉니다(끝 → 처음 선분을 더함).
//   차례   (record) 덮개 비우기 → 선분마다 자기가 가로지르는 픽셀 행(반열림)에 교차 오른쪽 첫 픽셀로 비트 atomicXor → 행마다 왼쪽부터 XOR 누적.
//          셈은 선분 × 걸친 행 + 픽셀(행마다 한 스레드).
//   결과   output(): 픽셀마다 uint(비트 r = 영역 r 이 덮음), 행 우선 i = y × width + x. 섞기(LineWarpBlend)가 켜진 가장 높은 비트의 칸을 씁니다 —
//          영역을 뒤 → 앞 차례로 비트 0, 1, … 에 두면 가장 앞 영역이 덮음(spec-47b 축 1).
//   경계   덮개는 픽셀마다 이진이라 영역 가장자리에 계단이 남습니다(MK1 — 부드러운 가장자리는 나중).
//   메모리 픽셀 × 4 + 선분 용량 × 32 바이트.
//   노드   이 노드를 섞기 노드 앞에 윗단이 겁니다. 고리가 바뀌면(사이 그림이라 t 가 바뀌어도) 그 프레임 tick 에서 setInput 을 다시 부릅니다.
//   스레드 tick 스레드 전용(record 는 기록 콜백).
//
// 펴기(lineWarpBuild): 키 둘(활성 키 a·b)과 t 로 굽힌 커널의 선을 사이 그림 자리(Σ 선형)·값 (a 점, b 점)의 LineFillVertex 로 펴고,
//   영역(z 오름차순)마다 LineFill 단위 하나 + 덮개 영역 하나(그 영역의 BOUNDARY 선), 바깥 커널이 있으면 맨 끝 단위(덮개 영역 없음 — 바탕 칸).
//   단위의 선은 BOUNDARY 를 앞에 모아 둡니다(덮개 영역이 그 앞부분). 영역이 32 개를 넘으면 false.

#include "yr_line_fill_gpu.h"
#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>

namespace yr {

    struct WarpKernel;

    struct LineWarpCoverInput {
        uint32_t width = 0;
        uint32_t height = 0;
        /// x·y 만 씁니다.
        const LineFillVertex* vertices = nullptr;
        uint32_t vertexCount = 0;
        const LineFillLine* lines = nullptr;
        uint32_t lineCount = 0;
        /// 영역 r 의 경계 고리 = lines[regions[r].firstLine ..). regionCount ≤ LineWarpCover::MAX_REGIONS.
        const LineFillUnit* regions = nullptr;
        uint32_t regionCount = 0;
    };

    /// 덮개 노드(머리말). 복사·이동하지 않습니다.
    class LineWarpCover final : public ComputeGraph, ComputeRecorder {
    public:
        static constexpr uint32_t MAX_REGIONS = 32;

        LineWarpCover();
        ~LineWarpCover() override;
        LineWarpCover(const LineWarpCover&) = delete;
        LineWarpCover& operator=(const LineWarpCover&) = delete;

        /// 셰이더·파이프라인을 만듭니다. 이미 만들었으면 true, 기능 없음(COMPUTE·STORAGE_BUFFER)이면 false(알리지 않음). 실패면 알린 뒤 false.
        bool create();
        bool isCreated() const noexcept { return created; }

        /// 이번 프레임의 고리(머리말). 너비·높이가 0 이면 자원을 놓습니다(true). 만들기 전·입력이 맞지 않으면(크기 65535 초과, 널, 선·영역 구간이
        /// 입력 밖, 영역 수 초과, 좌표가 유한하지 않음) 알린 뒤 false 이고 돌지 않습니다. 자원을 만들지 못하면 false(Graphics::lastResult).
        bool setInput(const LineWarpCoverInput& input);
        /// 결과(머리말 「결과」). 입력이 없으면 빈 핸들. 크기가 바뀌면 핸들이 바뀝니다.
        const StorageBuffer& output() const noexcept { return cover; }
        uint64_t memorySize() const noexcept;

    private:
        void record(ComputePass& pass) override;

        ShaderModule clearShader, crossShader, scanShader;
        ComputePipeline clearPipeline, crossPipeline, scanPipeline;
        StorageBuffer cover;         // 픽셀마다 uint
        StorageBuffer segments;      // CPU 가 올림(선분마다 vec4 끝 + uvec4 정보)
        ShaderResourceSet clearCover, crossSegments, crossCover, scanCover;
        Array<uint32_t> staging;     // 선분마다 8 칸(끝 float 4 의 비트 + 정보 uint 4)
        uint32_t width = 0, height = 0, segmentCapacity = 0, segmentCount = 0;
        bool created = false;
        bool running = false;
    };

    /// lineWarpBuild 의 결과(머리말 「펴기」).
    struct LineWarpBuild {
        Array<LineFillVertex> vertices;
        Array<LineFillLine> lines;
        Array<LineFillUnit> units;          ///< LineFill 단위(영역 z 차례, 바깥이 있으면 맨 끝)
        Array<LineFillUnit> coverRegions;   ///< 덮개 영역 r = 단위 r 의 BOUNDARY 선
        int32_t baseSlot = -1;              ///< 섞기의 바탕 칸(바깥 단위 번호, 없으면 −1 = 항등)
    };

    /// 굽힌 커널 → LineFill·덮개·섞기 입력(머리말 「펴기」). keyA·keyB 가 키 범위 밖이거나 같거나, 영역이 MAX_REGIONS 를 넘거나, t 가 [0, 1] 밖이면
    /// 알린 뒤 false(out 은 비움).
    bool lineWarpBuild(const WarpKernel& kernel, uint32_t keyA, uint32_t keyB, float t, LineWarpBuild* out);
}

#endif // YR_LINE_WARP_COVER_H_
