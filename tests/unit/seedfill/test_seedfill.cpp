// 산재 시드 보간 CPU 정답(spec-47 SI, src/scene/yr_seed_fill.cpp 의 seedFillReference·seedFillCountSeeds) 단위 시험. GPU 없음.
// 본 것: 시드 픽셀 비트 일치, 볼록 껍질(시드 값 = 단위 벡터 → 결과가 곧 묶은 가중치), 격자 검색 = 브루트포스(비트), 따로 짠 정답(정렬 전부)과
// 식 값, 손 셈 한 점, 폴백(시드 0·1·k 이하), Σw = 0 대칭점 = 산술 평균, 마스크(배열·채널·문턱·0 벡터 시드), 거절(out 그대로),
// 참고 시간(2048², 밀도 0.1/5/50%, 균일).
#include "../../../src/scene/yr_seed_fill.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

using namespace yr;

namespace {
    int failures = 0;
    int checks = 0;

    void expect(bool ok, const char* what) {
        ++checks;
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    struct Rng {
        uint64_t s;
        uint64_t next() { s += 0x9E3779B97F4A7C15ull; uint64_t z = s; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }
        double unit() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }
    };

    enum class Layout { UNIFORM, CLUSTER, LINES };

    /// RGBA 그림: 알파 1 = 시드. 값은 [0, 1) 난수(또는 onehot 이면 시드 번호 % 4 의 단위 벡터).
    std::vector<float> makeImage(uint32_t W, uint32_t H, double density, Layout layout, uint64_t seed, bool onehot) {
        std::vector<float> img(size_t(W) * H * 4, 0.0f);
        Rng r{ seed };
        auto mark = [&](uint32_t x, uint32_t y) {
            if (x >= W || y >= H) { return; }
            float* p = &img[(size_t(y) * W + x) * 4];
            p[3] = 1.0f;
        };
        const size_t target = size_t(double(W) * H * density + 0.5);
        if (layout == Layout::UNIFORM) {
            for (size_t i = 0; i < size_t(W) * H; ++i) { if (r.unit() < density) { mark(uint32_t(i % W), uint32_t(i / W)); } }
        }
        else if (layout == Layout::CLUSTER) {
            // 뭉치 몇 개 둘레에 가우시안으로.
            const uint32_t clusters = 6;
            double cx[clusters], cy[clusters];
            for (uint32_t c = 0; c < clusters; ++c) { cx[c] = r.unit() * W; cy[c] = r.unit() * H; }
            const double sigma = 0.08 * (W < H ? W : H) + 1.0;
            for (size_t i = 0; i < target * 2 + 1; ++i) {
                const uint32_t c = uint32_t(r.next() % clusters);
                const double u1 = r.unit() + 1e-12, u2 = r.unit();
                const double g = std::sqrt(-2.0 * std::log(u1));
                mark(uint32_t(cx[c] + sigma * g * std::cos(6.283185307 * u2)), uint32_t(cy[c] + sigma * g * std::sin(6.283185307 * u2)));
            }
        }
        else {
            // 무작위 선분 위의 점(윤곽·능선 꼴).
            for (size_t i = 0; i < target + 1;) {
                const double x0 = r.unit() * W, y0 = r.unit() * H, x1 = r.unit() * W, y1 = r.unit() * H;
                const double len = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) + 1.0;
                for (double t = 0; t <= 1.0 && i < target + 1; t += 1.0 / len, ++i) { mark(uint32_t(x0 + (x1 - x0) * t), uint32_t(y0 + (y1 - y0) * t)); }
            }
        }
        uint32_t id = 0;
        for (size_t p = 0; p < size_t(W) * H; ++p) {
            float* v = &img[p * 4];
            if (v[3] > 0.5f) {
                if (onehot) { v[id % 3] = 1.0f; }   // 3 채널 단위 벡터
                else { v[0] = float(r.unit()); v[1] = float(r.unit()); v[2] = float(r.unit()); }
                ++id;
            }
            else { v[0] = float(r.unit()) * 9.0f; v[1] = -3.0f; v[2] = 7.0f; }   // 시드 아닌 픽셀의 값은 무시돼야 함
        }
        return img;
    }

    SeedFillInput inputOf(const std::vector<float>& img, uint32_t W, uint32_t H) {
        SeedFillInput in;
        in.width = W;
        in.height = H;
        in.pixels = img.data();
        in.pixelStride = 4;
        in.channels = 3;
        in.maskChannel = 3;
        return in;
    }

    /// 따로 짠 정답: 모든 시드를 (거리 제곱, 번호)로 정렬해 식을 그대로.
    void oracle(const SeedFillInput& in, const SeedFillParams& prm, std::vector<double>* out) {
        const uint32_t W = in.width, H = in.height, C = in.channels;
        std::vector<uint32_t> sx, sy;
        for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
            const size_t p = size_t(y) * W + x;
            const float m = in.mask ? in.mask[p] : in.pixels[p * in.pixelStride + in.maskChannel];
            if (m > in.maskThreshold) { sx.push_back(x); sy.push_back(y); }
        }
        const size_t N = sx.size();
        out->assign(size_t(W) * H * C, 0.0);
        for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
            const size_t p = size_t(y) * W + x;
            double* o = &(*out)[p * C];
            if (N == 0) { for (uint32_t c = 0; c < C; ++c) { o[c] = prm.defaultValue[c]; } continue; }
            std::vector<std::pair<uint64_t, uint32_t>> d;
            bool self = false;
            for (uint32_t i = 0; i < N; ++i) {
                const int64_t dx = int64_t(sx[i]) - x, dy = int64_t(sy[i]) - y;
                if (dx == 0 && dy == 0) { self = true; }
                d.push_back({ uint64_t(dx * dx + dy * dy), i });
            }
            if (self) { for (uint32_t c = 0; c < C; ++c) { o[c] = in.pixels[p * in.pixelStride + c]; } continue; }
            // 앞 need 칸만 선택 정렬(<algorithm> 안 씀). (거리 제곱, 번호) 쌍의 사전 차례.
            const size_t need = N < size_t(prm.k) + 1 ? N : size_t(prm.k) + 1;
            for (size_t i = 0; i < need; ++i) {
                size_t m = i;
                for (size_t j = i + 1; j < d.size(); ++j) { if (d[j] < d[m]) { m = j; } }
                const auto t = d[i]; d[i] = d[m]; d[m] = t;
            }
            const bool fb = N <= prm.k;
            const size_t used = fb ? N : prm.k;
            const double R = fb ? std::sqrt(double(d[N - 1].first)) * prm.fallbackRadiusScale : std::sqrt(double(d[prm.k].first));
            double ws = 0, acc[4] = { 0, 0, 0, 0 };
            for (size_t j = 0; j < used; ++j) {
                const double dd = std::sqrt(double(d[j].first));
                const double w = dd < R ? ((R - dd) / (R * dd)) * ((R - dd) / (R * dd)) : 0.0;
                const float* v = in.pixels + (size_t(sy[d[j].second]) * W + sx[d[j].second]) * in.pixelStride;
                for (uint32_t c = 0; c < C; ++c) { acc[c] += w * v[c]; }
                ws += w;
            }
            if (ws > 0) { for (uint32_t c = 0; c < C; ++c) { o[c] = acc[c] / ws; } }
            else {
                for (size_t j = 0; j < used; ++j) {
                    const float* v = in.pixels + (size_t(sy[d[j].second]) * W + sx[d[j].second]) * in.pixelStride;
                    for (uint32_t c = 0; c < C; ++c) { o[c] += v[c] / double(used); }
                }
            }
        }
    }
}

int main() {
    // ① ② ③ 무작위 판: 크기·밀도·배치·k 를 돌며 격자 = 브루트포스(비트), 따로 짠 정답과 1e-5, 시드 비트 일치, 볼록 껍질.
    {
        const uint32_t sizes[][2] = { { 64, 64 }, { 97, 53 }, { 128, 128 } };
        const double densities[] = { 0.001, 0.05, 0.5 };
        const Layout layouts[] = { Layout::UNIFORM, Layout::CLUSTER, Layout::LINES };
        uint64_t seed = 1;
        for (auto& sz : sizes) for (double dens : densities) for (Layout lay : layouts) for (uint32_t k = 1; k <= SeedFillParams::MAX_K; ++k) {
            const bool onehot = (seed % 2) == 0;
            const uint32_t W = sz[0], H = sz[1];
            std::vector<float> img = makeImage(W, H, dens, lay, seed++, onehot);
            const SeedFillInput in = inputOf(img, W, H);
            SeedFillParams prm;
            prm.k = k;
            std::vector<float> grid(size_t(W) * H * 3, -1.0f), brute(size_t(W) * H * 3, -2.0f);
            char what[160];
            std::snprintf(what, sizeof(what), "%ux%u d=%.3f lay=%d k=%u", W, H, dens, int(lay), k);
            const bool okG = seedFillReference(in, prm, grid.data());
            const bool okB = seedFillReference(in, prm, brute.data(), true);
            expect(okG && okB, what);
            expect(std::memcmp(grid.data(), brute.data(), grid.size() * sizeof(float)) == 0, "격자 = 브루트포스(비트)");
            // 따로 짠 정답(시드 전부를 훑는 선택 정렬)은 느려 64² 판에서만.
            if (W * H <= 64u * 64u) {
                std::vector<double> ref;
                oracle(in, prm, &ref);
                double maxErr = 0;
                for (size_t i = 0; i < grid.size(); ++i) { const double e = std::fabs(double(grid[i]) - ref[i]); if (e > maxErr) { maxErr = e; } }
                if (maxErr > 1e-5) { std::printf("  %s maxErr %g\n", what, maxErr); }
                expect(maxErr <= 1e-5, "따로 짠 정답과 같음");
            }
            const bool anySeed = seedFillCountSeeds(in) > 0;   // 시드 0 개면 defaultValue(⑤에서 봄) — 껍질 검사 밖
            float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };   // 시드 값의 채널별 범위
            for (size_t p = 0; p < size_t(W) * H; ++p) {
                if (img[p * 4 + 3] > 0.5f) { for (int c = 0; c < 3; ++c) { if (img[p * 4 + c] < lo[c]) { lo[c] = img[p * 4 + c]; } if (img[p * 4 + c] > hi[c]) { hi[c] = img[p * 4 + c]; } } }
            }
            bool seedExact = true, hull = true;
            for (size_t p = 0; p < size_t(W) * H; ++p) {
                const float* v = &img[p * 4];
                const float* o = &grid[p * 3];
                if (v[3] > 0.5f) { seedExact = seedExact && o[0] == v[0] && o[1] == v[1] && o[2] == v[2]; }
                if (!anySeed) {}
                else if (onehot) {
                    hull = hull && o[0] >= 0.0f && o[1] >= 0.0f && o[2] >= 0.0f && std::fabs(o[0] + o[1] + o[2] - 1.0f) <= 1e-5f;
                }
                else {
                    for (int c = 0; c < 3; ++c) { hull = hull && o[c] >= lo[c] && o[c] <= hi[c]; }
                }
            }
            expect(seedExact, "시드 픽셀 = 원래 값(비트)");
            if (!hull) { std::printf("  %s onehot=%d\n", what, int(onehot)); }
            expect(hull, "볼록 껍질(가중치 ≥ 0, 합 1)");
        }
    }

    // ④ 손 셈: 11×1, 시드 x=0(0)·x=4(1)·x=10(5), k=2(N = k+1 이라 기준 식).
    {
        std::vector<float> img(11 * 4, 0.0f);
        img[0 * 4 + 0] = 0.0f; img[0 * 4 + 3] = 1.0f;
        img[4 * 4 + 0] = 1.0f; img[4 * 4 + 3] = 1.0f;
        img[10 * 4 + 0] = 5.0f; img[10 * 4 + 3] = 1.0f;
        SeedFillInput in = inputOf(img, 11, 1);
        in.channels = 1;
        SeedFillParams prm;
        prm.k = 2;
        float out[11];
        expect(seedFillReference(in, prm, out), "손 셈 판");
        // x=2: d = 2, 2, 8 → R = 8, 두 가중치 같음 → 0.5.
        expect(std::fabs(out[2] - 0.5f) <= 1e-6f, "x=2 → 0.5");
        // x=1: d = 1(0), 3(1), 9 → w = (8/9)², (6/27)².
        const double w0 = (8.0 / 9.0) * (8.0 / 9.0), w1 = (6.0 / 27.0) * (6.0 / 27.0);
        expect(std::fabs(out[1] - float(w1 / (w0 + w1))) <= 1e-6f, "x=1 식 값");
        // x=7: d = 3(1), 3(5), 7(0) → R = 7, 같은 가중치 → 3.
        expect(std::fabs(out[7] - 3.0f) <= 1e-6f, "x=7 → 3");
        expect(out[0] == 0.0f && out[4] == 1.0f && out[10] == 5.0f, "시드 그대로");
    }

    // ⑤ 폴백: 시드 0 → defaultValue, 1 → 상수, k 이하 → 모두 + R = 최원 × 배수.
    {
        std::vector<float> img(8 * 8 * 4, 0.0f);
        SeedFillInput in = inputOf(img, 8, 8);
        SeedFillParams prm;
        prm.defaultValue[0] = 0.25f; prm.defaultValue[1] = -1.0f; prm.defaultValue[2] = 3.0f;
        std::vector<float> out(8 * 8 * 3, 9.0f);
        expect(seedFillCountSeeds(in) == 0, "시드 0 개 셈");
        expect(seedFillReference(in, prm, out.data()), "시드 0 개");
        bool all = true;
        for (size_t p = 0; p < 64; ++p) { all = all && out[p * 3] == 0.25f && out[p * 3 + 1] == -1.0f && out[p * 3 + 2] == 3.0f; }
        expect(all, "시드 0 개 → defaultValue");

        img[(3 * 8 + 5) * 4 + 0] = 0.7f; img[(3 * 8 + 5) * 4 + 1] = 0.1f; img[(3 * 8 + 5) * 4 + 2] = 0.2f; img[(3 * 8 + 5) * 4 + 3] = 1.0f;
        expect(seedFillReference(in, prm, out.data()), "시드 1 개");
        all = true;
        for (size_t p = 0; p < 64; ++p) { all = all && out[p * 3] == 0.7f && out[p * 3 + 1] == 0.1f && out[p * 3 + 2] == 0.2f; }
        expect(all, "시드 1 개 → 상수");

        // 시드 3 개, k = 4: 폴백. 따로 짠 정답과 견줌(R = 최원 × 2), 배수 3 이면 값이 달라야 함.
        img[(0 * 8 + 0) * 4 + 0] = 1.0f; img[(0 * 8 + 0) * 4 + 3] = 1.0f;
        img[(7 * 8 + 7) * 4 + 2] = 1.0f; img[(7 * 8 + 7) * 4 + 3] = 1.0f;
        std::vector<double> ref;
        oracle(in, prm, &ref);
        expect(seedFillReference(in, prm, out.data()), "시드 3 개");
        double maxErr = 0;
        for (size_t i = 0; i < out.size(); ++i) { const double e = std::fabs(out[i] - ref[i]); if (e > maxErr) { maxErr = e; } }
        expect(maxErr <= 1e-6, "폴백 = 따로 짠 정답");
        std::vector<float> out3(out.size());
        SeedFillParams prm3 = prm;
        prm3.fallbackRadiusScale = 3.0f;
        expect(seedFillReference(in, prm3, out3.data()) && std::memcmp(out.data(), out3.data(), out.size() * sizeof(float)) != 0, "배수가 결과를 바꿈");
        // 가장 먼 시드도 가중치 > 0: (0,0) 픽셀 이웃 (1,0) 값에 (7,7) 시드 성분(채널 2)이 들어감.
        expect(out[(0 * 8 + 1) * 3 + 2] > 0.0f, "폴백에서 가장 먼 시드도 기여");
    }

    // ⑥ Σw = 0: 3×3 의 네 귀퉁이 시드, k = 3 → 가운데는 네 거리가 모두 √2 = R → 번호 차례 앞 셋의 평균.
    {
        std::vector<float> img(9 * 4, 0.0f);
        const uint32_t corners[4] = { 0, 2, 6, 8 };
        const float vals[4] = { 1.0f, 2.0f, 4.0f, 8.0f };
        for (int i = 0; i < 4; ++i) { img[corners[i] * 4] = vals[i]; img[corners[i] * 4 + 3] = 1.0f; }
        SeedFillInput in = inputOf(img, 3, 3);
        in.channels = 1;
        SeedFillParams prm;
        prm.k = 3;
        float out[9];
        expect(seedFillReference(in, prm, out), "대칭점 판");
        expect(std::fabs(out[4] - (1.0f + 2.0f + 4.0f) / 3.0f) <= 1e-6f, "Σw = 0 → 앞 k 개 평균");
        // (1,0): d = 1(1), 1(2), √5(4), √5(8), k = 3 → R = √5, 세 번째 가중치 0 → (1+2)/2.
        expect(std::fabs(out[1] - 1.5f) <= 1e-6f, "R 과 같은 거리 시드는 가중치 0");
    }

    // ⑦ 마스크: 따로 준 배열, 다른 채널, 문턱, 0 벡터 시드.
    {
        std::vector<float> img(4 * 1 * 2, 0.0f);   // stride 2: 값 하나 + 마스크 하나
        img[0 * 2 + 0] = 0.0f; img[0 * 2 + 1] = 0.9f;   // 값 0 인 시드
        img[3 * 2 + 0] = 6.0f; img[3 * 2 + 1] = 0.6f;
        img[1 * 2 + 0] = 100.0f; img[1 * 2 + 1] = 0.5f;   // 문턱과 같음 → 시드 아님
        SeedFillInput in;
        in.width = 4; in.height = 1; in.pixels = img.data(); in.pixelStride = 2; in.channels = 1; in.maskChannel = 1;
        SeedFillParams prm;
        prm.k = 1;
        float out[4];
        expect(seedFillCountSeeds(in) == 2, "마스크 채널·문턱(같으면 아님)");
        expect(seedFillReference(in, prm, out), "마스크 채널 판");
        expect(out[0] == 0.0f && out[3] == 6.0f, "0 벡터 시드도 그대로");
        expect(out[1] >= 0.0f && out[1] <= 6.0f && out[1] != 100.0f, "시드 아닌 픽셀 값은 안 씀");
        // 따로 준 마스크가 채널보다 앞섬.
        const float mask[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
        in.mask = mask;
        expect(seedFillCountSeeds(in) == 1, "따로 준 마스크");
        expect(seedFillReference(in, prm, out) && out[0] == 100.0f && out[3] == 100.0f, "따로 준 마스크로 시드 하나 → 상수");
        in.mask = nullptr;
        in.maskThreshold = 0.7f;
        expect(seedFillCountSeeds(in) == 1, "문턱 바꿈");
    }

    // ⑧ 거절: out 을 건드리지 않음.
    {
        std::vector<float> img(4 * 4 * 4, 0.0f);
        img[3] = 1.0f;
        float out[4 * 4 * 4];
        for (float& v : out) { v = 42.0f; }
        SeedFillInput in = inputOf(img, 4, 4);
        SeedFillParams prm;
        auto untouched = [&]() { for (float v : out) { if (v != 42.0f) { return false; } } return true; };
        SeedFillInput bad = in; bad.width = 0;
        expect(!seedFillReference(bad, prm, out) && untouched(), "폭 0");
        bad = in; bad.pixels = nullptr;
        expect(!seedFillReference(bad, prm, out) && untouched(), "pixels 널");
        bad = in; bad.channels = 0;
        expect(!seedFillReference(bad, prm, out) && untouched(), "채널 0");
        bad = in; bad.channels = 5; bad.pixelStride = 5;
        expect(!seedFillReference(bad, prm, out) && untouched(), "채널 5");
        bad = in; bad.pixelStride = 2;
        expect(!seedFillReference(bad, prm, out) && untouched(), "stride < 채널");
        bad = in; bad.maskChannel = 4;
        expect(!seedFillReference(bad, prm, out) && untouched(), "maskChannel 범위 밖");
        bad = in; bad.maskChannel = SeedFillInput::NO_MASK_CHANNEL;
        expect(!seedFillReference(bad, prm, out) && untouched(), "마스크 없음");
        bad = in; bad.width = 70000;
        expect(!seedFillReference(bad, prm, out) && untouched(), "한 변 65535 초과");
        expect(!seedFillReference(in, prm, nullptr), "out 널");
        SeedFillParams bp = prm; bp.k = 0;
        expect(!seedFillReference(in, bp, out) && untouched(), "k 0");
        bp = prm; bp.k = SeedFillParams::MAX_K + 1;
        expect(!seedFillReference(in, bp, out) && untouched(), "k 넘침");
        bp = prm; bp.fallbackRadiusScale = 1.0f;
        expect(!seedFillReference(in, bp, out) && untouched(), "배수 1");
        bp = prm; bp.fallbackRadiusScale = NAN;
        expect(!seedFillReference(in, bp, out) && untouched(), "배수 NaN");
        bp = prm; bp.fallbackRadiusScale = INFINITY;
        expect(!seedFillReference(in, bp, out) && untouched(), "배수 무한");
        bad = in; bad.width = 0;
        expect(seedFillCountSeeds(bad) == 0, "셈도 거절");
    }

    // ⑨ 참고 시간(검사 아님): 2048², 균일, k = 4. ASan 판은 건너뜀.
#if defined(__SANITIZE_ADDRESS__)
    if (false) {
#else
    if (failures == 0) {
#endif
        const double densities[] = { 0.001, 0.05, 0.5 };
        for (double dens : densities) {
            const uint32_t W = 2048, H = 2048;
            std::vector<float> img = makeImage(W, H, dens, Layout::UNIFORM, 777, false);
            const SeedFillInput in = inputOf(img, W, H);
            SeedFillParams prm;
            std::vector<float> out(size_t(W) * H * 3);
            const auto t0 = std::chrono::steady_clock::now();
            seedFillReference(in, prm, out.data());
            const auto t1 = std::chrono::steady_clock::now();
            std::printf("  time 2048^2 density %.1f%% seeds %u: %.1f ms\n", dens * 100.0, seedFillCountSeeds(in),
                        std::chrono::duration<double, std::milli>(t1 - t0).count());
        }
    }

    if (failures) { std::printf("seedfill: %d failure(s) / %d checks\n", failures, checks); return 1; }
    std::printf("seedfill: all %d checks passed\n", checks);
    return 0;
}
