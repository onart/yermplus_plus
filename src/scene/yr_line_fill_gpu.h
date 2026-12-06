#ifndef YR_LINE_FILL_GPU_H_
#define YR_LINE_FILL_GPU_H_

// 선 입력 조화 채우기 GPU 판(SI-H2): LineFill 노드가 컴퓨트 멀티그리드로 yr_line_fill.h 의 식(Shortley–Weller 변 잘림 + 열린 끝 테이퍼)을 풉니다.
// 식·좌표·세기는 yr_line_fill.h 머리말. 준고급 GfxFeature::COMPUTE·STORAGE_BUFFER 가 있어야 합니다(Vulkan·D3D11·D3D12·GL·WebGPU —
// GLES3·WebGL2 는 create 가 false).
//
//   입력   setInput: CPU 의 선 목록(LineFillInput)을 프레임마다 받아 선분 표(선분마다 64 바이트: 양 끝 좌표·선 길이 자리·닫힘·양 끝 값)를
//          저장 버퍼에 올립니다. 길이 0 인 선분은 뺍니다. 선분은 65535 개 이하.
//   수준   0 = 원본 크기, 반씩(올림) 너비·높이가 모두 2 이하가 될 때까지. 수준 l 의 좌표 = 고운 좌표 / 2^l. 수준마다 선을 다시 잘라 식을 다시
//          짭니다(재이산화 — 끝 세기 β 는 고운 픽셀 길이로 재어 수준과 무관). 원형(SI-H2) 비교에서 뭉침 Galerkin(수렴률 0.93 ~ 0.99)보다
//          훨씬 빨라(0.31 ~ 0.39) 고른 꼴.
//   차례   (record) 수준마다 잘림 열쇠 비우기 → 선분마다 자르기(atomicMin 열쇠) → 픽셀마다 짜기(계수·우변 — 열쇠의 선분에서 θ·β·값을 다시
//          셈) → 첫 추정(COARSE: 가장 거친 수준 풀이 후 수준마다 쌍선형 올림·놓음 + 가우스–자이델 4 번 / PREVIOUS: 앞 프레임 해) →
//          V 사이클 cycles 번(내려가며 레드블랙 GS smoothSteps 번 + 잔차 합 내림, 가장 거친 수준은 묶음 하나 공유 메모리 GS
//          COARSE_SWEEPS 번, 올라오며 쌍선형 올림·더함 + GS smoothSteps 번) → 결과로 옮김.
//          선이 그림의 변을 하나도 세기 > 0 으로 자르지 않으면(CPU 가 setInput 에서 같은 교차를 훑어 판정) 결과를 기본값으로만 채웁니다.
//   결과   output(): 픽셀마다 vec4(앞 channels 성분이 값, 남는 성분은 꼭짓점 값 0 의 조화 채우기 — 기본값만 채울 때는 기본값)인 저장 버퍼.
//   메모리 픽셀(모든 수준 합 ≈ 4/3 × 픽셀) × (계수 32 + 해 16 + 열쇠 ≤ 16) + 결과 픽셀 × 16 + 선분 용량 × 64.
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
    class LineFill final : public ComputeGraph, ComputeRecorder {
    public:
        static constexpr uint32_t MAX_SEGMENTS = 65535;
        static constexpr uint32_t MAX_CYCLES = 64;
        static constexpr uint32_t MAX_SMOOTH_STEPS = 16;
        /// 가장 거친 수준(2×2 이하)의 GS 횟수.
        static constexpr uint32_t COARSE_SWEEPS = 64;
        /// COARSE 첫 추정에서 수준마다 올린 뒤 GS 횟수.
        static constexpr uint32_t START_SWEEPS = 4;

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
        bool setInput(const LineFillInput& input, const LineFillParams& params);
        /// 결과 버퍼(입력이 없으면 빈 핸들). 크기가 바뀌면 핸들이 바뀝니다.
        const StorageBuffer& output() const noexcept { return result; }
        /// 수준 수(시험·측정용).
        uint32_t levelCount() const noexcept { return levels; }
        /// 들고 있는 GPU 버퍼 바이트 합(측정용).
        uint64_t memorySize() const noexcept;

    private:
        void record(ComputePass& pass) override;

        static constexpr uint32_t MAX_LEVELS = 20;
        ShaderModule clearShader, cutShader, assembleShader, smoothShader, restrictShader, prolongShader, coarseShader, copyShader;
        ComputePipeline clearPipeline, cutPipeline, assemblePipeline, smoothPipeline, restrictPipeline, prolongPipeline, coarsePipeline, copyPipeline;
        // 자원(setInput)
        uint32_t width = 0, height = 0, levels = 0;
        uint32_t levelWidth[MAX_LEVELS] = {}, levelHeight[MAX_LEVELS] = {}, pixelOffset[MAX_LEVELS] = {}, keyOffset[MAX_LEVELS] = {};
        uint32_t totalPixels = 0, totalKeys = 0, segmentCapacity = 0, segmentCount = 0;
        StorageBuffer segments;      // CPU 가 올림(fixed = false)
        StorageBuffer keys, coeff, solution, result;
        Array<float> staging;        // 선분 표(선분마다 float 16)
        // 세트(셰이더마다 0 ~ 2 — WebGPU 는 push 상수가 그룹 3)
        ShaderResourceSet clearKeys;
        ShaderResourceSet cutSegments, cutKeys;
        ShaderResourceSet assembleSegments, assembleKeys, assembleCoeff;
        ShaderResourceSet smoothCoeff, smoothSolution;
        ShaderResourceSet restrictCoeff, restrictSolution;
        ShaderResourceSet prolongSolution;
        ShaderResourceSet coarseCoeff, coarseSolution;
        ShaderResourceSet copySolution, copyResult;
        LineFillParams fillParams;
        bool created = false;
        bool running = false;
        bool constrained = false;    // 세기 > 0 인 잘림이 수준 0 에 있음
        bool previousValid = false;  // 수준 0 해가 앞 프레임 것(PREVIOUS 에 씀)
    };
}

#endif // YR_LINE_FILL_GPU_H_
