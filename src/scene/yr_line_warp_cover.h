#ifndef YR_LINE_WARP_COVER_H_
#define YR_LINE_WARP_COVER_H_

// 비틀어 섞기 덮개(spec-47b MK1·MK2): 사이 그림의 영역 경계 고리(닫힌 폴리라인)로 픽셀마다 「이 픽셀을 덮는 영역」 비트를 만들고(MK1), 섞기
// 무게를 정할 가림 덮개(MK2 — 넓이 없음 짝 폐선 비트, 야코비안 믿음)를 만드는 컴퓨트 노드 LineWarpCover, 그리고 굽힌 커널(WarpKernel)을 LineFill
// 단위·덮개 입력·섞기 칸으로 펴는 lineWarpBuild.
//
//   영역   영역 r(0 ~ 30)의 안 = 그 영역 경계 고리들의 짝홀 규칙(고리가 여럿이면 겹친 곳은 구멍). 픽셀은 중심 (x + 0.5, y + 0.5) 로 판정.
//          닫힘 표시와 상관없이 고리는 늘 닫힌 것으로 셉니다(끝 → 처음 선분을 더함). 섞기는 켜진 가장 높은 비트 r 의 칸 r 을, 비트가 없으면
//          바탕 칸을 고릅니다 — 영역을 뒤 → 앞 차례로 비트 0, 1, … 에 두면 가장 앞 영역이 덮음(spec-47b 축 1). 칸은 32 개까지(영역 ≤ 31 + 바깥).
//   납작   (MK2 ①, spec-47b 축 4) 넓이 없음 짝의 사이 폐선(LineWarpCoverFlat)도 같은 짝홀 규칙으로 찍되, 칸 s 의 비트를 면 1(A 쪽이 납작 —
//          섞기 B 100%) 또는 면 2(B 쪽이 납작 — A 100%)에 둡니다. 섞기는 고른 칸의 비트만 봅니다(앞 영역이 덮은 자리에 뒤 영역의 폐선이 새지 않음).
//          문턱·흐림 없음.
//   믿음   (MK2 ②) 장(field)을 주면 픽셀마다 고른 칸 s 의 장에서 앞 차분 야코비안 det J_A·det J_B 로 c = smoothstep(0, 문턱_s, det) 을 구하고
//          가우시안(σ = 흐림_s px, 가로·세로)으로 흐립니다. 섞기 B 무게 w = t·cB / ((1 − t)·cA + t·cB)(분모 ≤ 1e-4 면 t). 장을 안 주거나 칸이
//          항등이면 c = 1(w = t). σ 는 픽셀마다 자기 칸 값(영역 경계를 건너 섞임).
//   차례   (record) 면 비우기(0 ~ 2 = 0, 3·4 = 1) → 선분마다 자기가 가로지르는 픽셀 행(반열림)에 교차 오른쪽 첫 픽셀로 비트 atomicXor → 행마다
//          왼쪽부터 XOR 누적(면 0 ~ 2) → (장이 있으면) 야코비안 믿음 → 가로 흐림 → 세로 흐림.
//   결과   output(): 면 PLANES 개를 잇댄 uint 버퍼 — 면 p 는 p × width × height 부터, 행 우선 i = y × width + x. 면 0 = 영역 비트, 1 = A 납작
//          비트(칸마다), 2 = B 납작 비트, 3·4 = 믿음 cA·cB(float 비트), 5·6 = 흐림 사이 값. 앞 width × height 개만 읽으면 MK1 의 영역 비트와 같음.
//   경계   덮개는 픽셀마다 이진이라 영역 가장자리에 계단이 남습니다(부드러운 가장자리는 나중).
//   메모리 픽셀 × 4 × PLANES + 선분 용량 × 32 + 칸 32 × 16 바이트.
//   노드   이 노드를 섞기 노드 앞에 윗단이 겁니다. 장을 주면 장을 만드는 노드(LineFill)를 이 노드의 선행으로도 겁니다. 고리가 바뀌면(사이 그림이라
//          t 가 바뀌어도) 그 프레임 tick 에서 setInput 을 다시 부릅니다.
//   스레드 tick 스레드 전용(record 는 기록 콜백).
//
// 펴기(lineWarpBuild): 키 둘(활성 키 a·b)과 t 로 굽힌 커널의 선을 사이 그림 자리(Σ 선형)·값 (a 점, b 점)의 LineFillVertex 로 펴고,
//   영역(z 오름차순)마다 LineFill 단위 하나 + 덮개 영역 하나(그 영역의 BOUNDARY 선), 바깥 커널이 있으면 맨 끝 단위(덮개 영역 없음 — 바탕 칸).
//   단위의 선은 BOUNDARY 를 앞에 모아 둡니다(덮개 영역이 그 앞부분). 선의 flatKeys 에 a 만 있으면 그 단위 칸의 A 납작 폐선, b 만 있으면 B 납작
//   폐선(둘 다면 넣지 않음 — 사이 폐선도 넓이가 없음). 칸 문턱·흐림은 단위 blend → 전역 blend → 기본값(DEFAULT_THRESHOLD·DEFAULT_BLUR).
//   영역이 MAX_REGIONS 를 넘으면 false.

#include "yr_line_fill_gpu.h"
#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>

namespace yr {

    struct WarpKernel;

    /// 넓이 없음 짝의 사이 폐선 하나(머리말 「납작」).
    struct LineWarpCoverFlat {
        /// 고리(lines 번호).
        uint32_t line = 0;
        /// 그 고리가 속한 칸(LineFill 단위 번호, < LineWarpCover::MAX_SLOTS).
        uint32_t slot = 0;
        /// true = A 쪽이 납작(안은 B 100%), false = B 쪽이 납작(안은 A 100%).
        bool flatA = true;
    };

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
        /// 넓이 없음 짝 폐선(머리말 「납작」).
        const LineWarpCoverFlat* flats = nullptr;
        uint32_t flatCount = 0;
        /// 장(LineFill::output — 칸 slots 개, 머리말 「믿음」). 비면 믿음은 1.
        StorageBuffer field;
        /// 장의 칸 수(field 가 있으면 1 ~ MAX_SLOTS).
        uint32_t slots = 0;
        /// 영역 비트가 없는 픽셀의 칸(섞기의 baseSlot 과 같게), 음수 = 항등.
        int32_t baseSlot = -1;
        /// 칸마다 문턱·흐림(σ px, ≥ 0) — slots 개. 널이면 DEFAULT_THRESHOLD·DEFAULT_BLUR.
        const float* threshold = nullptr;
        const float* blur = nullptr;
    };

    /// 덮개 노드(머리말). 복사·이동하지 않습니다.
    class LineWarpCover final : public ComputeGraph, ComputeRecorder {
    public:
        static constexpr uint32_t MAX_SLOTS = 32;
        static constexpr uint32_t MAX_REGIONS = MAX_SLOTS - 1;
        /// 결과 버퍼의 면 수(머리말 「결과」).
        static constexpr uint32_t PLANES = 7;
        /// spec-47b 축 4 ② 기본값(손 앱 슬라이더가 바꿈).
        static constexpr float DEFAULT_THRESHOLD = 0.25f;
        static constexpr float DEFAULT_BLUR = 1.5f;

        LineWarpCover();
        ~LineWarpCover() override;
        LineWarpCover(const LineWarpCover&) = delete;
        LineWarpCover& operator=(const LineWarpCover&) = delete;

        /// 셰이더·파이프라인을 만듭니다. 이미 만들었으면 true, 기능 없음(COMPUTE·STORAGE_BUFFER)이면 false(알리지 않음). 실패면 알린 뒤 false.
        bool create();
        bool isCreated() const noexcept { return created; }

        /// 이번 프레임의 고리·장(머리말). 너비·높이가 0 이면 자원을 놓습니다(true). 만들기 전·입력이 맞지 않으면(크기 65535 초과, 널, 선·영역 구간이
        /// 입력 밖, 영역·칸 수 초과, 폐선의 선·칸이 범위 밖, 좌표·문턱·흐림이 유한하지 않거나 음수) 알린 뒤 false 이고 돌지 않습니다. 자원을 만들지
        /// 못하면 false(Graphics::lastResult).
        bool setInput(const LineWarpCoverInput& input);
        /// 결과(머리말 「결과」). 입력이 없으면 빈 핸들. 크기가 바뀌면 핸들이 바뀝니다.
        const StorageBuffer& output() const noexcept { return cover; }
        uint64_t memorySize() const noexcept;

    private:
        void record(ComputePass& pass) override;

        ShaderModule clearShader, crossShader, scanShader, jacobianShader, blurShader;
        ComputePipeline clearPipeline, crossPipeline, scanPipeline, jacobianPipeline, blurPipeline;
        StorageBuffer cover;         // 면 PLANES 개
        StorageBuffer segments;      // CPU 가 올림(선분마다 vec4 끝 + uvec4 정보)
        StorageBuffer slotParams;    // CPU 가 올림(칸마다 vec4: 문턱, σ)
        StorageBuffer field;         // 입력의 장(믿음)
        ShaderResourceSet clearCover, crossSegments, crossCover, scanCover;
        ShaderResourceSet jacobianField, jacobianCover, jacobianParams, blurCover, blurParams;
        Array<uint32_t> staging;     // 선분마다 8 칸(끝 float 4 의 비트 + 정보 uint 4)
        uint32_t width = 0, height = 0, segmentCapacity = 0, segmentCount = 0, slots = 0;
        int32_t baseSlot = -1;
        bool created = false;
        bool running = false;
    };

    /// lineWarpBuild 의 결과(머리말 「펴기」).
    struct LineWarpBuild {
        Array<LineFillVertex> vertices;
        Array<LineFillLine> lines;
        Array<LineFillUnit> units;          ///< LineFill 단위(영역 z 차례, 바깥이 있으면 맨 끝)
        Array<LineFillUnit> coverRegions;   ///< 덮개 영역 r = 단위 r 의 BOUNDARY 선
        Array<LineWarpCoverFlat> flats;     ///< 넓이 없음 짝 폐선
        Array<float> threshold;             ///< 칸(단위)마다 문턱
        Array<float> blur;                  ///< 칸(단위)마다 흐림 σ px
        int32_t baseSlot = -1;              ///< 섞기·덮개의 바탕 칸(바깥 단위 번호, 없으면 −1 = 항등)
    };

    /// 굽힌 커널 → LineFill·덮개·섞기 입력(머리말 「펴기」). keyA·keyB 가 키 범위 밖이거나 같거나, 영역이 MAX_REGIONS 를 넘거나, t 가 [0, 1] 밖이면
    /// 알린 뒤 false(out 은 비움).
    bool lineWarpBuild(const WarpKernel& kernel, uint32_t keyA, uint32_t keyB, float t, LineWarpBuild* out);
}

#endif // YR_LINE_WARP_COVER_H_
