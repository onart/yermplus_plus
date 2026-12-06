#ifndef YR_SEED_FILL_H_
#define YR_SEED_FILL_H_

// 산재 시드 보간(spec-47 SI): 그림의 시드 픽셀(정점, 값 = 1 ~ 4 채널 벡터)에서 빈 픽셀까지 연속 보간값을 채웁니다. 삼각분할은 쓰지 않습니다.
//
//   기준 식(modified Shepard, 축 1)
//          f(x) = Σ wᵢ vᵢ / Σ wᵢ,   wᵢ = ((R − dᵢ)₊ / (R·dᵢ))²,   dᵢ = |x − pᵢ|(픽셀 중심 사이 거리)
//          i 는 x 에서 가까운 시드 k 개, R = R(x) = d₍ₖ₊₁₎(x)(k+1 번째 시드까지 거리). k 번째와 k+1 번째가 자리를 바꾸는 선에서
//          빠지는 시드의 가중치가 0 이라 f 가 연속입니다.
//   차례   거리 제곱(정수), 같으면 시드 번호(스캔 차례: y 다음 x)로 가까운 차례를 정합니다. 합하는 차례도 이 차례라 같은 입력이면
//          방식이 달라도(격자 검색·브루트포스) 비트까지 같습니다.
//   시드   마스크 > maskThreshold 인 픽셀(축 3). 마스크는 SeedFillInput::mask(따로 준 배열)가 있으면 그것, 없으면 픽셀의 maskChannel 번째 값.
//          값이 0 벡터인 시드도 됩니다. 시드 픽셀의 결과는 원래 값 그대로입니다(d = 0 특이점).
//   폴백   (축 2) 시드가 k+1 개보다 적으면 모든 시드를 쓰고 R = (가장 먼 시드 거리) × fallbackRadiusScale(> 1 이라 가중치가 모두 양수).
//          시드가 하나면 그 값, 없으면 defaultValue. Σw = 0(가까운 k 개가 모두 R 과 같은 거리 — 격자 배치의 대칭점 등, 측도 0)이면
//          그 k 개의 산술 평균 [가정: 그 점에서 f 는 방향마다 극한이 달라 연속으로 정할 값이 없음 — 대칭인 평균을 고름].
//   결과   가중치 ≥ 0, 합 1 이라 늘 시드 값의 볼록 껍질 안입니다.
//
// 방식(SeedFillMethod): REFERENCE 는 CPU 정답(seedFillReference), 나머지는 GPU compute(SeedFill, yr_seed_fill_gpu.h).
// 이 헤더와 yr_seed_fill.cpp 는 그래픽스를 넣지 않습니다(CPU 만 쓰는 쪽 — 단위 시험·도구).

#include <cstdint>

namespace yr {
    enum class SeedFillMethod : uint8_t { REFERENCE, TOPK_JFA, NEIGHBOR_GATHER, NORMALIZED_CONV };
    enum class SeedFillKernel : uint8_t { GAUSSIAN, FRANKE_LITTLE, PULL_PUSH };
    /// JFA 단계 차례(TOPK_JFA·NEIGHBOR_GATHER). 단계 폭은 2^⌈log2 max(너비, 높이)⌉ / 2 부터 반씩 1 까지(JFA).
    /// JFA_PLUS_1 = 끝에 폭 1 한 번 더, ONE_PLUS_JFA = 폭 1 을 먼저 한 번, JFA_PLUS_2 = 끝에 폭 2·1 을 더.
    enum class SeedFillJfaPasses : uint8_t { JFA, JFA_PLUS_1, ONE_PLUS_JFA, JFA_PLUS_2 };

    /// 입력 그림(float32). 픽셀 (x, y) 의 첫 값은 pixels[(y·width + x)·pixelStride], 속성은 그 앞 channels 개입니다.
    struct SeedFillInput {
        static constexpr uint32_t MAX_CHANNELS = 4;
        /// 따로 준 마스크가 없을 때 마스크로 읽는 픽셀 안 번호가 없음을 뜻함(아래 maskChannel).
        static constexpr uint32_t NO_MASK_CHANNEL = 0xFFFFFFFFu;

        uint32_t width = 0;
        uint32_t height = 0;
        const float* pixels = nullptr;
        /// 픽셀 하나의 float 수(channels 이상). 예: RGB 속성 + 알파 마스크면 4.
        uint32_t pixelStride = 4;
        /// 속성 채널 수(1 ~ MAX_CHANNELS).
        uint32_t channels = 3;
        /// 마스크로 읽을 픽셀 안 번호(pixelStride 미만). 기본은 RGBA 의 알파. mask 를 주면 쓰지 않습니다.
        uint32_t maskChannel = 3;
        /// width·height 개의 마스크(있으면 maskChannel 대신).
        const float* mask = nullptr;
        /// 마스크가 이보다 크면 시드.
        float maskThreshold = 0.5f;
    };

    struct SeedFillParams {
        static constexpr uint32_t MAX_K = 8;

        /// 쓰는 가까운 시드 수(1 ~ MAX_K). R 은 k+1 번째 시드 거리.
        uint32_t k = 4;
        /// 시드가 k+1 개보다 적을 때 R = 가장 먼 시드 거리 × 이 값(1 보다 커야 함 — 1 이면 가장 먼 시드의 가중치가 0).
        float fallbackRadiusScale = 2.0f;
        /// 시드가 없을 때 채울 값(앞 channels 개).
        float defaultValue[SeedFillInput::MAX_CHANNELS] = { 0.0f, 0.0f, 0.0f, 0.0f };
        /// JFA 단계 차례(GPU 의 TOPK_JFA·NEIGHBOR_GATHER 만).
        SeedFillJfaPasses jfaPasses = SeedFillJfaPasses::JFA_PLUS_1;
        // NORMALIZED_CONV(D, 축 7): f = (K ∗ (mask·v)) / (K ∗ mask), 시드는 원래 값. s = √(픽셀 수 / 시드 수)(평균 시드 간격).
        //   GAUSSIAN      분리 가우시안 σ = sigmaScale·s(|d| ≤ ⌈3σ⌉). K ∗ mask < minWeight(커널 꼭대기 1 기준)면 pull-push 값.
        //   FRANKE_LITTLE ((R − d)₊ / (R·d))², R = radiusScale·s 고정(분리 불가 — 픽셀당 O(R²)). R 안에 시드가 없으면 pull-push 값.
        //   PULL_PUSH     Gortler 꼴 밉 피라미드: 2×2 가중 평균으로 1×1 까지 올리고(가중 min(1, Σ)), 쌍선형으로 내리며 빈 곳을 메움.
        SeedFillKernel kernel = SeedFillKernel::GAUSSIAN;
        float sigmaScale = 1.0f;
        float radiusScale = 2.0f;
        float minWeight = 1e-6f;
    };

    /// 입력에서 시드를 세어 돌려줍니다(마스크 판정만). 입력이 맞지 않으면 0.
    uint32_t seedFillCountSeeds(const SeedFillInput& in) noexcept;

    /// CPU 정답(SeedFillMethod::REFERENCE). out 은 width·height·channels 개(픽셀마다 channels 개 붙여서)를 씁니다. 값이 맞지 않거나(크기 0,
    /// 채널·k·stride·maskChannel 범위, fallbackRadiusScale ≤ 1, 널, 한 변 65535 초과) 알린 뒤 false 이고 out 을 건드리지 않습니다.
    /// 가까운 시드는 격자 버킷으로 찾습니다(결과는 브루트포스와 같음). bruteForce 면 픽셀마다 모든 시드를 봅니다(검증용, 시드 수 × 픽셀 수).
    bool seedFillReference(const SeedFillInput& in, const SeedFillParams& params, float* out, bool bruteForce = false) noexcept;
}

#endif // YR_SEED_FILL_H_
