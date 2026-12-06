#ifndef YR_SEED_FILL_GPU_H_
#define YR_SEED_FILL_GPU_H_

// 산재 시드 보간 GPU 판(spec-47 SI): SeedFill 노드가 컴퓨트로 B(TOPK_JFA)·C(NEIGHBOR_GATHER)·D(NORMALIZED_CONV)를 짓습니다. 식·차례·폴백은 yr_seed_fill.h 머리말.
// 준고급 GfxFeature::COMPUTE·STORAGE_BUFFER 가 있어야 합니다(Vulkan·D3D11·D3D12·GL·WebGPU — GLES3·WebGL2 는 create 가 false).
//
//   입력   SeedFillSource: 픽셀마다 vec4(float32 넷, 앞 성분이 속성 — 남는 성분도 함께 보간됨)인 저장 버퍼, 시드 판정은 따로 준 마스크
//          버퍼(픽셀당 float)나 픽셀 값의 maskChannel 번째 성분 > maskThreshold. 한 변은 16384 이하(거리 제곱이 uint 에 듦).
//   결과   output(): 픽셀마다 vec4 인 쓰는 저장 버퍼. 다음 노드에서 읽거나 Graphics::readback 으로 받습니다.
//   방식   TOPK_JFA         시드 심기 → JFA 단계(SeedFillParams::jfaPasses, 목록 칸 k + 1) → 가중 합. 목록 버퍼 둘을 번갈아 씀.
//          NEIGHBOR_GATHER  시드 심기 → 1-NN JFA 단계(칸 하나) → 자기와 3×3 이웃의 라벨을 k + 1 칸 목록으로 → 가중 합.
//          목록 칸은 시드 번호(시드 픽셀의 y·너비 + x)이고 (거리 제곱, 번호) 차례라 후보가 같으면 CPU 정답과 같은 차례로 합합니다.
//          NORMALIZED_CONV  바탕 채우기 → pull(1×1 까지, 맨 위 = 시드 수) → push → 커널(SeedFillParams::kernel: 가우시안 가로·세로 /
//                           Franke–Little 정사각 창 / pull-push 그대로). 커널 크기는 GPU 가 시드 수에서 셈(CPU 왕복 없음).
//                           셰이더마다 세트 0 ~ 2 만(WebGPU 는 push 상수가 그룹 3): 따로 준 마스크면 바탕 채우기가 두 패스, 가우시안은
//                           pull-push 결과를 먼저 쓰고 세로 패스가 가중이 넉넉한 곳만 덮어씀.
//   메모리 목록: TOPK_JFA 는 2 × 픽셀 × (k + 1) × 4 바이트, NEIGHBOR_GATHER 는 픽셀 × (2 + k + 1) × 4. 결과 픽셀 × 16.
//          NORMALIZED_CONV 는 피라미드 값·정보(각 ≈ 4/3 × 픽셀 × 16) + 가우시안 가로 합(픽셀 × 16) + 결과.
//   노드   이 노드(ComputeGraph)를 입력을 쓴 노드 뒤, 결과를 읽는 노드 앞에 윗단이 겁니다. 입력·크기·매개변수가 바뀌면 setSource 를 다시
//          부릅니다(크기·k 가 같으면 버퍼를 그대로 두고 세트만 다시 만듦).
//   스레드 tick 스레드 전용(record 는 기록 콜백).

#include "yr_seed_fill.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>

namespace yr {
    /// GPU 입력(머리말 "입력").
    struct SeedFillSource {
        uint32_t width = 0;
        uint32_t height = 0;
        /// 픽셀마다 vec4(16 바이트), width·height 개. 읽기만 합니다.
        const StorageBuffer* pixels = nullptr;
        /// 픽셀마다 float 하나(있으면 maskChannel 대신).
        const StorageBuffer* mask = nullptr;
        /// 마스크로 읽을 성분(0 ~ 3, mask 가 없을 때).
        uint32_t maskChannel = 3;
        float maskThreshold = 0.5f;
    };

    /// 산재 시드 보간 노드(머리말). 복사·이동하지 않습니다.
    class SeedFill final : public ComputeGraph, ComputeRecorder {
    public:
        static constexpr uint32_t MAX_SIDE = 16384;

        SeedFill();
        ~SeedFill() override;
        SeedFill(const SeedFill&) = delete;
        SeedFill& operator=(const SeedFill&) = delete;

        /// 방식의 셰이더·파이프라인을 만듭니다(TOPK_JFA·NEIGHBOR_GATHER·NORMALIZED_CONV — 커널 셋 모두). 이미 같은 방식이면 true, 다른 방식·REFERENCE·기능 없음이면 알린 뒤
        /// false(기능 없음은 알리지 않음 — Graphics::supports 로 먼저 물을 일). 실패면 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create(SeedFillMethod method);
        bool isCreated() const noexcept { return created; }
        SeedFillMethod method() const noexcept { return fillMethod; }

        /// 입력과 매개변수(머리말 "입력"). pixels 가 없으면 자원을 놓고 돌지 않습니다(true). 만들기 전·값이 맞지 않으면 알린 뒤 false.
        /// 자원을 만들지 못하면 false(Graphics::lastResult·lastReason, 돌지 않음).
        bool setSource(const SeedFillSource& source, const SeedFillParams& params);
        /// 결과 버퍼(입력이 없으면 빈 핸들). 자원을 새로 만들면 핸들이 바뀝니다.
        const StorageBuffer& output() const noexcept { return result; }
        /// 이번 입력의 JFA 단계 수(시험·측정용).
        uint32_t jfaStepCount() const noexcept { return stepCount; }
        /// 들고 있는 GPU 버퍼 바이트 합(목록 + 결과, 측정용).
        uint64_t memorySize() const noexcept;

    private:
        void record(ComputePass& pass) override;

        SeedFillMethod fillMethod = SeedFillMethod::TOPK_JFA;
        ShaderModule initShader, initMaskShader, jfaShader, gatherShader, resolveShader;
        ComputePipeline initPipeline, initMaskPipeline, jfaPipeline, gatherPipeline, resolvePipeline;
        // 자원(setSource)
        uint32_t width = 0, height = 0, k = 0, jfaCap = 0;
        SeedFillParams fillParams;
        uint32_t maskChannel = 3;
        float maskThreshold = 0.5f;
        bool maskBuffer = false;
        StorageBuffer lists[2];      // JFA 목록 둘(번갈아), 칸 jfaCap
        StorageBuffer gathered;      // NEIGHBOR_GATHER 의 k + 1 칸 목록
        StorageBuffer result;
        ShaderResourceSet initSource;        // 세트 0: 픽셀
        ShaderResourceSet initMask;          // 세트 2: 따로 준 마스크(있을 때)
        ShaderResourceSet initTarget;        // 세트 1: lists[0]
        ShaderResourceSet jfaRead[2];        // 세트 0: lists[i]
        ShaderResourceSet jfaWrite[2];       // 세트 1: lists[i]
        ShaderResourceSet gatherRead[2];     // 세트 0: lists[i](1-NN)
        ShaderResourceSet gatherWrite;       // 세트 1: gathered
        ShaderResourceSet resolvePixels;     // 세트 0
        ShaderResourceSet resolveList[2];    // 세트 1: lists[i] 또는 gathered(NEIGHBOR_GATHER 는 [0] 만)
        ShaderResourceSet resolveResult;     // 세트 2
        // NORMALIZED_CONV
        static constexpr uint32_t MAX_LEVELS = 16;   // 16384 → 1 은 15 수준
        ShaderModule convInitShader, convInitMaskShader, convValuesShader, pullShader, pushShader, gaussHShader, gaussVShader, convOutShader;
        ComputePipeline convInitPipeline, convInitMaskPipeline, convValuesPipeline, pullPipeline, pushPipeline, gaussHPipeline, gaussVPipeline, convOutPipeline;
        StorageBuffer pyramidValues, pyramidInfo, gaussSum;
        uint32_t levelWidth[MAX_LEVELS] = {}, levelHeight[MAX_LEVELS] = {}, levelOffset[MAX_LEVELS] = {};
        uint32_t levelCount = 0;
        // 세트는 셰이더마다 0 ~ 2(WebGPU 는 push 상수가 그룹 3). 따로 준 마스크면 바탕 채우기가 두 패스(convInitMask·convInitInfo → convValues*).
        ShaderResourceSet convInitPixels, convInitValues, convInitInfo, convInitMask;
        ShaderResourceSet convValuesPixels, convValuesValues, convValuesInfo;
        ShaderResourceSet pullValues, pullInfo;                                         // 세트 0·1(push 도 같은 배치 — pushValues·pushInfo)
        ShaderResourceSet pushValues, pushInfo;
        ShaderResourceSet gaussHValues, gaussHInfo, gaussHSum;                          // 세트 0 ~ 2
        ShaderResourceSet gaussVSum, gaussVInfo, gaussVResult;                          // 세트 0 ~ 2(결과는 conv_out 이 먼저 채움)
        ShaderResourceSet outValues, outInfo, outResult;                                // 세트 0 ~ 2
        bool created = false;
        uint32_t steps[40] = {};
        uint32_t stepCount = 0;
        bool running = false;
    };
}

#endif // YR_SEED_FILL_GPU_H_
