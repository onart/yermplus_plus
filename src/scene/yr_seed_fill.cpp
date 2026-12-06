// 산재 시드 보간(spec-47 SI) — CPU 정답. 식·차례·폴백은 yr_seed_fill.h 머리말.
// 그래픽스를 넣지 않습니다(단위 시험 tests/unit/seedfill 이 GPU 없이 링크).
#include "yr_seed_fill.h"

#include "../core/yr_array.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstdint>

namespace yr {
    namespace {
        /// 가까운 시드 목록: (거리 제곱, 번호) 오름차순으로 cap 개까지. 넘치면 가장 먼 것이 빠집니다.
        struct NearestList {
            uint64_t d2[SeedFillParams::MAX_K + 1];
            uint32_t index[SeedFillParams::MAX_K + 1];
            uint32_t count = 0;
            uint32_t cap = 0;

            void insert(uint64_t dd, uint32_t id) noexcept {
                if (count == cap) {
                    const uint64_t ld = d2[count - 1];
                    if (dd > ld || (dd == ld && id > index[count - 1])) { return; }
                    --count;
                }
                uint32_t i = count;
                while (i > 0 && (d2[i - 1] > dd || (d2[i - 1] == dd && index[i - 1] > id))) {
                    d2[i] = d2[i - 1];
                    index[i] = index[i - 1];
                    --i;
                }
                d2[i] = dd;
                index[i] = id;
                ++count;
            }
        };

        bool validInput(const SeedFillInput& in) noexcept {
            if (in.width == 0 || in.height == 0 || !in.pixels) { return false; }
            if (in.channels == 0 || in.channels > SeedFillInput::MAX_CHANNELS || in.pixelStride < in.channels) { return false; }
            if (!in.mask && in.maskChannel >= in.pixelStride) { return false; }
            // 픽셀 수·좌표 제곱이 넘치지 않게(시드 번호 uint32, 좌표 16 비트).
            if (in.width > 65535u || in.height > 65535u) { return false; }
            return true;
        }
    }

    uint32_t seedFillCountSeeds(const SeedFillInput& in) noexcept {
        if (!validInput(in)) {
            YR_DEBUG_ALERT("seedFillCountSeeds: 입력이 맞지 않음");
            return 0;
        }
        const size_t n = size_t(in.width) * in.height;
        uint32_t seeds = 0;
        for (size_t p = 0; p < n; ++p) {
            const float m = in.mask ? in.mask[p] : in.pixels[p * in.pixelStride + in.maskChannel];
            if (m > in.maskThreshold) { ++seeds; }
        }
        return seeds;
    }

    bool seedFillReference(const SeedFillInput& in, const SeedFillParams& params, float* out, bool bruteForce) noexcept {
        if (!validInput(in) || !out || params.k == 0 || params.k > SeedFillParams::MAX_K || !(params.fallbackRadiusScale > 1.0f)
            || !std::isfinite(params.fallbackRadiusScale)) {
            YR_DEBUG_ALERT("seedFillReference: 입력·매개변수가 맞지 않음");
            return false;
        }
        const uint32_t W = in.width;
        const uint32_t H = in.height;
        const uint32_t C = in.channels;
        const size_t pixelCount = size_t(W) * H;

        // 시드 모으기(스캔 차례 = 번호).
        Array<uint32_t> seedX;
        Array<uint32_t> seedY;
        Array<uint8_t> isSeed;
        isSeed.resize(pixelCount);
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                const size_t p = size_t(y) * W + x;
                const float m = in.mask ? in.mask[p] : in.pixels[p * in.pixelStride + in.maskChannel];
                isSeed[p] = m > in.maskThreshold ? 1 : 0;
                if (isSeed[p]) {
                    seedX.pushBack(x);
                    seedY.pushBack(y);
                }
            }
        }
        const uint32_t N = uint32_t(seedX.size());
        const uint32_t K = params.k;

        if (N == 0) {
            for (size_t p = 0; p < pixelCount; ++p) {
                for (uint32_t c = 0; c < C; ++c) { out[p * C + c] = params.defaultValue[c]; }
            }
            return true;
        }

        // 격자 버킷(시드가 k+1 개를 넘고 브루트포스가 아닐 때): 칸 한 변 ≈ 평균 시드 간격 s = √(픽셀 수 / 시드 수).
        const bool useGrid = !bruteForce && N > K + 1;
        uint32_t cell = 1;
        uint32_t gridW = 0;
        uint32_t gridH = 0;
        Array<uint32_t> cellStart;
        Array<uint32_t> cellSeeds;
        if (useGrid) {
            const double s = std::sqrt(double(pixelCount) / double(N));
            cell = s < 1.0 ? 1u : uint32_t(s);
            gridW = (W + cell - 1) / cell;
            gridH = (H + cell - 1) / cell;
            cellStart.resize(size_t(gridW) * gridH + 1, 0u);
            for (uint32_t i = 0; i < N; ++i) { ++cellStart[size_t(seedY[i] / cell) * gridW + seedX[i] / cell + 1]; }
            for (size_t i = 1; i < cellStart.size(); ++i) { cellStart[i] += cellStart[i - 1]; }
            cellSeeds.resize(N);
            Array<uint32_t> fill;
            fill.resize(size_t(gridW) * gridH, 0u);
            for (uint32_t i = 0; i < N; ++i) {
                const size_t g = size_t(seedY[i] / cell) * gridW + seedX[i] / cell;
                cellSeeds[cellStart[g] + fill[g]++] = i;   // 칸 안에서도 번호 차례
            }
        }

        // 시드가 k+1 개 이하면 모든 시드가 후보(N == k+1 이면 기준 식 그대로, 적으면 폴백 R).
        const uint32_t cap = N < K + 1 ? N : K + 1;
        NearestList list;
        list.cap = cap;
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                const size_t p = size_t(y) * W + x;
                float* o = out + p * C;
                if (isSeed[p]) {
                    const float* v = in.pixels + p * in.pixelStride;
                    for (uint32_t c = 0; c < C; ++c) { o[c] = v[c]; }
                    continue;
                }

                list.count = 0;
                if (!useGrid) {
                    for (uint32_t i = 0; i < N; ++i) {
                        const int64_t dx = int64_t(seedX[i]) - x;
                        const int64_t dy = int64_t(seedY[i]) - y;
                        list.insert(uint64_t(dx * dx + dy * dy), i);
                    }
                }
                else {
                    // 고리 r(체비쇼프 거리 r 인 칸들)을 차례로. 고리 r 까지 본 뒤 아직 안 본 시드는 거리가 r·cell + 1 이상.
                    const int64_t gx = x / cell;
                    const int64_t gy = y / cell;
                    const int64_t rMax = int64_t(gridW > gridH ? gridW : gridH);
                    for (int64_t r = 0; r <= rMax; ++r) {
                        for (int64_t cy = gy - r; cy <= gy + r; ++cy) {
                            if (cy < 0 || cy >= int64_t(gridH)) { continue; }
                            const bool edgeRow = cy == gy - r || cy == gy + r;
                            const int64_t step = edgeRow ? 1 : 2 * r;
                            for (int64_t cx = gx - r; cx <= gx + r; cx += step) {
                                if (cx >= 0 && cx < int64_t(gridW)) {
                                    const size_t g = size_t(cy) * gridW + size_t(cx);
                                    for (uint32_t j = cellStart[g]; j < cellStart[g + 1]; ++j) {
                                        const uint32_t i = cellSeeds[j];
                                        const int64_t dx = int64_t(seedX[i]) - x;
                                        const int64_t dy = int64_t(seedY[i]) - y;
                                        list.insert(uint64_t(dx * dx + dy * dy), i);
                                    }
                                }
                            }
                        }
                        if (list.count == cap) {
                            const uint64_t bound = uint64_t(r * cell + 1);
                            if (bound * bound > list.d2[cap - 1]) { break; }
                        }
                    }
                }

                // 가중치. 기준(N > k): 앞 k 개, R = d₍ₖ₊₁₎. 폴백(N ≤ k): 모두, R = 가장 먼 거리 × 배수.
                const bool fallback = N <= K;
                const uint32_t used = fallback ? N : K;
                const double R = fallback ? std::sqrt(double(list.d2[N - 1])) * double(params.fallbackRadiusScale)
                                          : std::sqrt(double(list.d2[K]));
                double acc[SeedFillInput::MAX_CHANNELS] = { 0.0, 0.0, 0.0, 0.0 };
                double wsum = 0.0;
                for (uint32_t j = 0; j < used; ++j) {
                    const double d = std::sqrt(double(list.d2[j]));
                    if (d >= R) { continue; }
                    const double t = (R - d) / (R * d);
                    const double w = t * t;
                    const float* v = in.pixels + (size_t(seedY[list.index[j]]) * W + seedX[list.index[j]]) * in.pixelStride;
                    for (uint32_t c = 0; c < C; ++c) { acc[c] += w * double(v[c]); }
                    wsum += w;
                }
                if (wsum > 0.0) {
                    for (uint32_t c = 0; c < C; ++c) { o[c] = float(acc[c] / wsum); }
                }
                else {
                    // 가까운 k 개가 모두 R 과 같은 거리: 산술 평균(머리말 가정).
                    for (uint32_t j = 0; j < used; ++j) {
                        const float* v = in.pixels + (size_t(seedY[list.index[j]]) * W + seedX[list.index[j]]) * in.pixelStride;
                        for (uint32_t c = 0; c < C; ++c) { acc[c] += double(v[c]); }
                    }
                    for (uint32_t c = 0; c < C; ++c) { o[c] = float(acc[c] / double(used)); }
                }
            }
        }
        return true;
    }
}
