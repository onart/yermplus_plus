#ifndef YR_LINE_FILL_GPU_H_
#define YR_LINE_FILL_GPU_H_

// 선 입력 조화 채우기 GPU 판(SI-H2·H3): LineFill 노드가 컴퓨트 멀티그리드로 yr_line_fill.h 의 식(Shortley–Weller 변 잘림 + 열린 끝 테이퍼)을 풉니다.
// 식·좌표·세기는 yr_line_fill.h 머리말. 준고급 GfxFeature::COMPUTE·STORAGE_BUFFER 가 있어야 합니다(Vulkan·D3D11·D3D12·GL·WebGPU —
// GLES3·WebGL2 는 create 가 false).
//
//   입력   setInput: CPU 의 선 목록(LineFillInput)을 프레임마다 받아 선분 표(선분마다 64 바이트: 양 끝 좌표·선 길이 자리·닫힘·양 끝 값)를
//          저장 버퍼에 올립니다. 길이 0 인 선분은 뺍니다. 선분은 65535 개 이하.
//   수준   정점 중심: 수준 l + 1 의 점 I 는 수준 l 의 점 2I, 너비·높이 (n + 1) / 2 씩 모두 3 이하가 될 때까지. 선을 자르고 식을 짜는 것은
//          수준 0 만이고, 거친 수준 연산자는 Pᵀ·A·P(Galerkin, 9 점 대칭)이며 넘김 P 는 연산자 의존 보간(BoxMG, Dendy)입니다.
//          SI-H3 에서 수준마다 다시 짜던 꼴(재이산화)이 거친 수준에서 획이 사라지면 발산해(그림 가장자리 6 px 안 획: 사이클마다 ×3)
//          바꿈. 원형 비교(256², 장면 넷)에서 수렴률 0.14 ~ 0.19 — 재이산화 0.22 ~ 0.35(발산 장면 3.2)·쌍선형 Galerkin 0.47 ~ 0.58.
//   차례   (record) 수준 0 잘림 열쇠 비우기 → 선분마다 자르기(atomicMin 열쇠) → 픽셀마다 짜기(5 점 계수·우변 — 열쇠의 선분에서 θ·β·값을
//          다시 셈) → 수준마다 넘김 무게 → 거친 연산자 → 첫 추정(COARSE: 우변을 가장 거친 수준까지 내려 풀고 수준마다 올려 놓음 +
//          가우스–자이델 START_SWEEPS 번 / PREVIOUS: 앞 프레임 해) → V 사이클 cycles 번(내려가며 GS — 수준 0 레드블랙 smoothSteps 번,
//          거친 수준 4 색 COARSE_SMOOTH_STEPS 번 — + 무게 잔차 내림 Pᵀ, 올라오며 P 로 더함 + 색 거꾸로 GS) → 결과로 옮김.
//          SMALL_PIXELS 이하인 거친 수준부터 가장 거친 수준(GS COARSE_SWEEPS 번)까지는 작업 묶음 하나가 한 디스패치에서 풂(수준마다
//          디스패치·배리어를 걸면 그 몫이 셈보다 큼). 한 수준(3×3 이하)이면 그 수준을 묶음 하나 공유 메모리 GS 로.
//          선이 그림의 변을 하나도 세기 > 0 으로 자르지 않으면(CPU 가 setInput 에서 같은 교차를 훑어 판정) 결과를 기본값으로만 채웁니다.
//   중심   setInput 이 채널마다 꼭짓점 값의 평균 m 을 빼고 올려 풀고, 결과로 옮길 때 m 을 더합니다. 멀티그리드는 채널마다 같은 선형 연산이라
//          덜 수렴한 결과가 값의 선형 변환과는 맞물리지만 상수항(평행이동)은 덜 실음 — 값끼리 아핀 관계(예: uvB = T·uvA)인 장에서 사이클이
//          적을 때 그 관계가 깨짐(gpu/lineaffine: 사이클 3 에서 0.33 px). 꼭짓점 평균은 아핀 변환과 맞물려(평균의 T = T 의 평균) 빼면 상수항이
//          없어져 관계가 사이클 수와 무관하게 지켜집니다. PREVIOUS 는 앞 결과에서 이번 m 을 빼 첫 추정으로 씀.
//   단위   (spec-47b MK1) setInput 에 단위(LineFillUnit — 선 번호 구간)를 주면 한 프레임에 단위마다 따로 풉니다(단위 차례로 위 「차례」 전체 —
//          중심·잘림 판정도 단위마다). 열쇠·계수·해·무게는 단위가 돌려 쓰고 결과만 단위마다 칸 하나. 단위를 주지 않으면 모든 선이 단위 하나.
//          한 선이 여러 단위에 들어가도 됨(선분이 단위마다 따로 올라감). 선분 수 상한은 단위를 모두 더한 수.
//   결과   output(): 단위 칸 slotCount() 개를 잇댄 저장 버퍼 — 칸 u 는 픽셀 u × 너비 × 높이 부터, 픽셀마다 vec4(앞 channels 성분이 값,
//          남는 성분은 꼭짓점 값 0 의 조화 채우기 — 기본값만 채울 때는 기본값).
//   메모리 픽셀(모든 수준 합 ≈ 4/3 × 픽셀) × (계수 64 + 해 16 + 무게 16) + 수준 0 픽셀 × (열쇠 ≤ 16 + 결과 16 × 단위 수) + 선분 용량 × 64.
//   성능   SI-H3(RTX 4070 SUPER vulkan, 1024², 장면 셋): 차리기 ≈ 1.0 ms, COARSE 첫 추정 ≈ 0.8 ms, 사이클 ≈ 1.56 ms —
//          COARSE + 4 사이클 ≈ 8.0 ms(기준 대비 최대 오차 1e-3 ~ 3e-3), PREVIOUS + 1 사이클 ≈ 2.5 ms.
//   노드   이 노드(ComputeGraph)를 결과를 읽는 노드 앞에 윗단이 겁니다. 선이 바뀌면 그 프레임 tick 에서 setInput 을 다시 부릅니다(크기가
//          같으면 버퍼를 그대로 둠 — PREVIOUS 가 앞 해를 씀).
//   스레드 tick 스레드 전용(record 는 기록 콜백).

#include "yr_line_fill.h"
#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>

namespace yr {
    /// 선 입력 조화 채우기 노드(머리말). 복사·이동하지 않습니다.
    /// 단위 하나(머리말 「단위」): 입력의 선 lines[firstLine .. firstLine + lineCount).
    struct LineFillUnit {
        uint32_t firstLine = 0;
        uint32_t lineCount = 0;
    };

    class LineFill final : public ComputeGraph, ComputeRecorder {
    public:
        static constexpr uint32_t MAX_SEGMENTS = 65535;
        /// 단위 수 상한(머리말 「단위」).
        static constexpr uint32_t MAX_UNITS = 64;
        static constexpr uint32_t MAX_CYCLES = 64;
        static constexpr uint32_t MAX_SMOOTH_STEPS = 16;
        /// 가장 거친 수준(3×3 이하)의 GS 횟수.
        static constexpr uint32_t COARSE_SWEEPS = 64;
        /// COARSE 첫 추정에서 수준마다 올린 뒤 GS 횟수(SI-H3 측정: 2 ~ 8 이 오차에 거의 차이 없음 — 가장 싼 1).
        static constexpr uint32_t START_SWEEPS = 1;
        /// 거친 수준(1 이상)에서 내려갈 때·올라올 때 4 색 GS 횟수(SI-H3 측정: 1 이면 사이클 수렴이 크게 나빠짐).
        static constexpr uint32_t COARSE_SMOOTH_STEPS = 2;
        /// 이 픽셀 수 이하인 거친 수준부터는 작업 묶음 하나가 한 디스패치에서 풂(line_fill_small.comp).
        static constexpr uint32_t SMALL_PIXELS = 4096;

        LineFill();
        ~LineFill() override;
        LineFill(const LineFill&) = delete;
        LineFill& operator=(const LineFill&) = delete;

        /// 셰이더·파이프라인을 만듭니다. 이미 만들었으면 true, 기능 없음이면 false(알리지 않음 — Graphics::supports 로 먼저 물을 일).
        /// 실패면 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return created; }

        /// 이번 프레임의 선과 매개변수(머리말 "입력"). 너비·높이가 0 이면 자원을 놓고 돌지 않습니다(true). 만들기 전·입력이 맞지 않으면
        /// (yr_line_fill.h 의 lineFillRasterize 조건 + cycles·smoothSteps·start 범위 + 선분 수) 알린 뒤 false 이고 돌지 않습니다.
        /// 자원을 만들지 못하면 false(Graphics::lastResult·lastReason, 돌지 않음).
        /// units·unitCount(머리말 「단위」): unitCount = 0 이면 모든 선이 단위 하나. 단위의 선 구간이 입력 밖이거나 unitCount > MAX_UNITS 면
        /// 알린 뒤 false.
        bool setInput(const LineFillInput& input, const LineFillParams& params, const LineFillUnit* units = nullptr, uint32_t unitCount = 0);
        /// 결과 버퍼(입력이 없으면 빈 핸들). 크기가 바뀌면 핸들이 바뀝니다.
        const StorageBuffer& output() const noexcept { return result; }
        /// 결과 칸 수(단위 수, 입력이 없으면 0).
        uint32_t slotCount() const noexcept { return result ? slots : 0; }
        /// 수준 수(시험·측정용).
        uint32_t levelCount() const noexcept { return levels; }
        /// 들고 있는 GPU 버퍼 바이트 합(측정용).
        uint64_t memorySize() const noexcept;

    private:
        void record(ComputePass& pass) override;

        static constexpr uint32_t MAX_LEVELS = 20;
        ShaderModule clearShader, cutShader, assembleShader, smoothShader, restrictShader, prolongShader, coarseShader, copyShader, weightsShader, galerkinShader, smallShader;
        ComputePipeline clearPipeline, cutPipeline, assemblePipeline, smoothPipeline, restrictPipeline, prolongPipeline, coarsePipeline, copyPipeline,
                        weightsPipeline, galerkinPipeline, smallPipeline;
        // 자원(setInput)
        uint32_t width = 0, height = 0, levels = 0;
        uint32_t levelWidth[MAX_LEVELS] = {}, levelHeight[MAX_LEVELS] = {}, pixelOffset[MAX_LEVELS] = {};
        uint32_t smallLevel = 0;     // 작은 수준 묶음이 맡는 첫 수준(수준이 둘 이상일 때 1 이상)
        uint32_t totalPixels = 0, totalKeys = 0, segmentCapacity = 0, segmentCount = 0;
        uint32_t slots = 0;          // 결과 칸 수(단위 수)
        uint32_t unitSegmentFirst[MAX_UNITS] = {}, unitSegmentCount[MAX_UNITS] = {};
        StorageBuffer segments;      // CPU 가 올림(fixed = false)
        StorageBuffer keys, coeff, solution, weights, result;   // weights: 넘김 무게(수준 픽셀 시작과 같은 자리)
        Array<float> staging;        // 선분 표(선분마다 float 16)
        // 세트(셰이더마다 0 ~ 2 — WebGPU 는 push 상수가 그룹 3)
        ShaderResourceSet clearKeys;
        ShaderResourceSet cutSegments, cutKeys;
        ShaderResourceSet assembleSegments, assembleKeys, assembleCoeff;
        ShaderResourceSet smoothCoeff, smoothSolution;
        ShaderResourceSet restrictCoeff, restrictSolution, restrictWeights;
        ShaderResourceSet prolongSolution, prolongWeights;
        ShaderResourceSet weightsCoeff, weightsOut;
        ShaderResourceSet galerkinCoeff, galerkinWeights;
        ShaderResourceSet smallCoeff, smallSolution, smallWeights;
        ShaderResourceSet coarseCoeff, coarseSolution;
        ShaderResourceSet copySolution, copyResult;
        ShaderResourceSet copyBackResult, copyBackSolution;   // PREVIOUS: 결과 − 중심 → 수준 0 해
        LineFillParams fillParams;
        float center[MAX_UNITS][LineFillVertex::MAX_CHANNELS] = {};   // 단위마다 머리말 「중심」
        bool created = false;
        bool running = false;
        bool constrained[MAX_UNITS] = {};   // 단위마다 세기 > 0 인 잘림이 수준 0 에 있음
        uint32_t restores = 0;       // 지난 실행 때의 detail::deviceRestoreCount
        bool previousValid = false;  // 수준 0 해가 앞 프레임 것(PREVIOUS 에 씀)
    };
}

#endif // YR_LINE_FILL_GPU_H_
