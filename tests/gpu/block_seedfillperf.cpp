// seedfillperf 블록(spec-47 SI 축 8): 산재 시드 보간 측정 — 통과 기준 없는 실측입니다(screenperf 꼴). Release + YERM_GPU_PROFILE=ON 에서 돌립니다.
//   장면  한 변 512·1024·2048(정사각) × 밀도 0.1·5·50 % × 배치 균일·뭉침·선 꼴 = 27(X Rng 고정 씨앗 0x51f00d00 + 장면 번호).
//   값 장 둘(사용자 2026-12-06 "둘 다")
//         noise   시드마다 독립 난수(세 채널, [0,1]·[0,1]·[−2,2]) — 근사 오차(B·C)를 재기 좋음.
//         smooth  매끄러운 가짜 깊이 면 셋을 시드 자리에서 뜬 값(u = x / 변, v = y / 변 — 해상도와 무관한 모양):
//                   c0 = 0.5 + 0.3 sin(2π(1.3u + 0.2)) cos(2π·0.9v) + 0.15 exp(−((u − 0.6)² + (v − 0.4)²) / 0.02)
//                   c1 = 0.5 + 0.5 sin(2π(3u + 2v)),  c2 = uv + 0.2 cos(2π·5u) sin(2πv)
//                 원래 장 대비 복원 오차도 잼(A 포함).
//   방식  topk(TOPK_JFA) · gather(NEIGHBOR_GATHER) · gauss·fl·pullpush(NORMALIZED_CONV 커널 셋), k 4, 나머지 기본값.
//   CPU   A(seedFillReference, 격자 버킷, 단일 스레드) noise 장 세 번의 중앙값 ms. 1-NN 라벨은 k 1 · 값 = 시드 번호인 A 로 구함.
//   GPU   방식마다 노드 "seedfill" 하나만 걸고 WARM 프레임 데움 뒤 MEAS 프레임 동안 Context::gpuProfile() 의 그 줄 마지막 값 → 중앙값·최소·최대.
//         창 없는 계산이라 vsync 해당 없음. 그 뒤 noise 결과 읽기 → smooth 로 갈아 SETTLE 프레임 뒤 읽기.
//   지표  (채널 0 ~ 2 의 최대 절댓값 차를 픽셀 오차로)
//         A 대비 평균·99 %·최대·같음(1e-5) 비율 — B·C 는 근사 오차, D 는 모델 차이.
//         smooth 의 원래 장 대비 평균·99 %·최대(시드 아닌 픽셀).
//         깊이 관찰(채널 0, 안쪽 픽셀): 기울기 크기 평균(중앙 차분), 라플라시안 제곱 평균.
//         경계 연속성: 1-NN 라벨이 다른 가로·세로 이웃 쌍마다 (|Δ방식| − |ΔA|) 평균·최대(|Δ| 는 채널 최대), 그 쌍의 |ΔA| 평균.
//   줄    [seedfillperf] A<TAB>… 장면마다, [seedfillperf] M<TAB>… 방식·장마다(머리 줄 [seedfillperf] H 가 칸 이름). 끝에 done·frame.
//   그림  환경 YR_SEEDFILLPERF_DUMP=<폴더> 면 한 변 1024 균일 세 밀도의 채널 0 을 float32 날 파일로(시드·A·원래 장·방식) — 저장소 밖에서 그림으로.
//   찍을 프레임 5000(끝나면 노드를 떼고 빈 프레임). 그 전에 끝나지 않으면 실패(passed).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/math/yr_random.h"
#include "../../src/scene/yr_seed_fill_gpu.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr uint32_t SIDES[3] = { 512, 1024, 2048 };
        constexpr double DENSITIES[3] = { 0.001, 0.05, 0.5 };
        constexpr const char* LAYOUT_NAMES[3] = { "uniform", "cluster", "lines" };
        constexpr uint32_t SCENES = 27, METHODS = 5, WARM = 8, MEAS = 10, SETTLE = 2, CPU_RUNS = 3;
        constexpr const char* METHOD_NAMES[METHODS] = { "topk", "gather", "gauss", "fl", "pullpush" };
        constexpr const char* FIELD_NAMES[2] = { "noise", "smooth" };
        constexpr double TWO_PI = 6.283185307179586;

        enum class Stage : uint8_t { SCENE, METHOD, WARMING, MEASURING, READ_NOISE, SETTLING, READ_SMOOTH, DONE, FAILED };

        class SeedFillPerfBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            ~SeedFillPerfBlock() override {
                if (target) { target->setPredecessor(0, nullptr); }
            }

            bool setup(PassGraph& t) override {
                target = &t;
                if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    GpuTest::skipped("COMPUTE");
                    stage = Stage::DONE;
                    return true;
                }
                for (uint32_t m = 0; m < METHODS; ++m) {
                    fills[m].reset(new SeedFill);
                    if (!fills[m]->create(m == 0 ? SeedFillMethod::TOPK_JFA : m == 1 ? SeedFillMethod::NEIGHBOR_GATHER : SeedFillMethod::NORMALIZED_CONV)) {
                        YR_LOG("[seedfillperf] create %s failed\n", METHOD_NAMES[m]);
                        return false;
                    }
                    fills[m]->setDebugName("seedfill");
                }
                dumpDir = std::getenv("YR_SEEDFILLPERF_DUMP");
                Context::setGpuProfile(true);
                YR_LOG("[seedfillperf] H\tA\tside\tdensity\tlayout\tseeds\tcpu_ms_median\tcpu_ms_runs\tA_noise_grad\tA_noise_lap\tA_smooth_grad\tA_smooth_lap\ttrue_grad\ttrue_lap\tA_true_mean\tA_true_p99\tA_true_max\n");
                YR_LOG("[seedfillperf] H\tM\tside\tdensity\tlayout\tmethod\tfield\tseeds\tgpu_ms_median\tgpu_ms_min\tgpu_ms_max\tgpu_n\tmemory_bytes\terr_mean\terr_p99\terr_max\texact_pct\ttrue_mean\ttrue_p99\ttrue_max\tgrad\tlap\tbnd_mean\tbnd_max\tbnd_ref_mean\tbnd_pairs\n");
                return true;
            }

            void update(uint32_t frame) override {
                if (stage == Stage::DONE || stage == Stage::FAILED) { return; }
                if (stage == Stage::SCENE) {
                    if (scene == SCENES) {
                        target->setPredecessor(0, nullptr);
                        stage = Stage::DONE;
                        YR_LOG("[seedfillperf] done at frame %u\n", frame);
                        return;
                    }
                    if (!buildScene()) { stage = Stage::FAILED; return; }
                    method = 0;
                    stage = Stage::METHOD;
                }
                if (stage == Stage::METHOD) {
                    if (!fills[method]->setSource(sources[0], params[method])) {
                        YR_LOG("[seedfillperf] setSource %s failed (result %u reason %u)\n", METHOD_NAMES[method], unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        stage = Stage::FAILED;
                        return;
                    }
                    target->setPredecessor(0, fills[method].get());
                    counter = 0;
                    timeCount = 0;
                    profileReason = GfxReason::NONE;
                    stage = Stage::WARMING;
                    return;
                }
                if (stage == Stage::WARMING) {
                    if (++counter >= WARM) { counter = 0; stage = Stage::MEASURING; }
                    return;
                }
                if (stage == Stage::MEASURING) {
                    GpuProfile p = Context::gpuProfile();
                    profileReason = p.reason;
                    for (const GpuProfileEntry& e : p.entries) {
                        if (e.scope == 0 && e.samples > 0 && std::strcmp(e.name, "seedfill") == 0) { times[timeCount++] = e.lastMs; break; }
                    }
                    if (++counter < MEAS) { return; }
                    field = 0;
                    ++pending;
                    Graphics::readback(fills[method]->output(), 0, uint64_t(side) * side * 16, onRead, this);
                    stage = Stage::READ_NOISE;
                    return;
                }
                if (stage == Stage::READ_NOISE) {
                    if (pending > 0) { return; }
                    if (!fills[method]->setSource(sources[1], params[method])) { YR_LOG("[seedfillperf] setSource smooth failed\n"); stage = Stage::FAILED; return; }
                    counter = 0;
                    stage = Stage::SETTLING;
                    return;
                }
                if (stage == Stage::SETTLING) {
                    if (++counter < SETTLE) { return; }
                    field = 1;
                    ++pending;
                    Graphics::readback(fills[method]->output(), 0, uint64_t(side) * side * 16, onRead, this);
                    stage = Stage::READ_SMOOTH;
                    return;
                }
                if (stage == Stage::READ_SMOOTH) {
                    if (pending > 0) { return; }
                    target->setPredecessor(0, nullptr);
                    SeedFillSource none;
                    fills[method]->setSource(none, params[method]);
                    if (++method < METHODS) { stage = Stage::METHOD; return; }
                    ++scene;
                    stage = Stage::SCENE;
                }
            }

            bool busy() const override { return pending > 0; }

            bool check(uint32_t, const ReadbackResult&) override { return true; }

            bool passed() const override {
                if (stage != Stage::DONE) { YR_LOG("[seedfillperf] FAIL: not finished (stage %u, scene %u, method %u) — raise --frames\n", unsigned(stage), scene, method); }
                return stage == Stage::DONE && readFailures == 0;
            }

        private:
            bool buildScene() {
                const uint32_t si = scene / 9, di = (scene / 3) % 3, li = scene % 3;
                side = SIDES[si];
                density = DENSITIES[di];
                layout = li;
                const uint32_t W = side, H = side;
                const size_t n = size_t(W) * H;
                Rng rng(0x51f00d00ull + scene);
                isSeed.resize(n);
                for (size_t p = 0; p < n; ++p) { isSeed[p] = 0; }
                const size_t want = size_t(double(n) * density + 0.5);
                if (li == 0) {
                    for (size_t p = 0; p < n; ++p) { isSeed[p] = rng.nextDouble01() < density ? 1 : 0; }
                }
                else if (li == 1) {
                    double cx[6], cy[6];
                    for (int j = 0; j < 6; ++j) { cx[j] = rng.nextDouble01() * W; cy[j] = rng.nextDouble01() * H; }
                    const double sigma = 0.08 * W + 1.0;
                    for (size_t i = 0; i < want * 2 + 1; ++i) {
                        const uint32_t j = rng.below(6);
                        const double g = std::sqrt(-2.0 * std::log(rng.nextDouble01() + 1e-12)), a = TWO_PI * rng.nextDouble01();
                        const double x = cx[j] + sigma * g * std::cos(a), y = cy[j] + sigma * g * std::sin(a);
                        if (x >= 0 && y >= 0 && x < W && y < H) { isSeed[size_t(uint32_t(y)) * W + uint32_t(x)] = 1; }
                    }
                }
                else {
                    for (size_t i = 0; i < want + 1;) {
                        const double x0 = rng.nextDouble01() * W, y0 = rng.nextDouble01() * H, x1 = rng.nextDouble01() * W, y1 = rng.nextDouble01() * H;
                        const double len = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) + 1.0;
                        for (double t = 0; t <= 1.0 && i < want + 1; t += 1.0 / len, ++i) {
                            isSeed[size_t(uint32_t(y0 + (y1 - y0) * t)) * W + uint32_t(x0 + (x1 - x0) * t)] = 1;
                        }
                    }
                }
                // 값 장 둘 + 원래 장(smooth) + 라벨 입력(값 = 시드 번호)
                pixels[0].resize(n * 4);
                pixels[1].resize(n * 4);
                truth.resize(n * 3);
                Array<float> labelIn;
                labelIn.resize(n * 2);
                seeds = 0;
                for (size_t p = 0; p < n; ++p) {
                    const double u = double(p % W) / W, v = double(p / W) / H;
                    float* t = &truth[p * 3];
                    t[0] = float(0.5 + 0.3 * std::sin(TWO_PI * (1.3 * u + 0.2)) * std::cos(TWO_PI * 0.9 * v) + 0.15 * std::exp(-((u - 0.6) * (u - 0.6) + (v - 0.4) * (v - 0.4)) / 0.02));
                    t[1] = float(0.5 + 0.5 * std::sin(TWO_PI * (3.0 * u + 2.0 * v)));
                    t[2] = float(u * v + 0.2 * std::cos(TWO_PI * 5.0 * u) * std::sin(TWO_PI * v));
                    float* a = &pixels[0][p * 4];
                    float* b = &pixels[1][p * 4];
                    if (isSeed[p]) {
                        a[0] = float(rng.nextDouble01()); a[1] = float(rng.nextDouble01()); a[2] = float(rng.nextDouble01()) * 4.0f - 2.0f; a[3] = 1.0f;
                        b[0] = t[0]; b[1] = t[1]; b[2] = t[2]; b[3] = 1.0f;
                        labelIn[p * 2] = float(seeds);
                        labelIn[p * 2 + 1] = 1.0f;
                        ++seeds;
                    }
                    else {
                        a[0] = 9.0f; a[1] = -3.0f; a[2] = 7.0f; a[3] = 0.0f;
                        b[0] = 9.0f; b[1] = -3.0f; b[2] = 7.0f; b[3] = 0.0f;
                        labelIn[p * 2] = 0.0f;
                        labelIn[p * 2 + 1] = 0.0f;
                    }
                }
                for (uint32_t m = 0; m < METHODS; ++m) {
                    params[m] = SeedFillParams();
                    params[m].kernel = m == 3 ? SeedFillKernel::FRANKE_LITTLE : m == 4 ? SeedFillKernel::PULL_PUSH : SeedFillKernel::GAUSSIAN;
                }
                // A: noise 세 번(시간), smooth 한 번, 라벨(k 1) 한 번
                SeedFillInput in;
                in.width = W;
                in.height = H;
                in.pixelStride = 4;
                in.channels = 4;
                in.maskChannel = 3;
                double runs[CPU_RUNS];
                reference[0].resize(n * 4);
                reference[1].resize(n * 4);
                for (uint32_t r = 0; r < CPU_RUNS; ++r) {
                    in.pixels = pixels[0].data();
                    const TimePoint t0 = TimePoint::now();
                    if (!seedFillReference(in, params[0], reference[0].data())) { YR_LOG("[seedfillperf] reference refused\n"); return false; }
                    runs[r] = (TimePoint::now() - t0).seconds() * 1000.0;
                }
                in.pixels = pixels[1].data();
                if (!seedFillReference(in, params[0], reference[1].data())) { YR_LOG("[seedfillperf] reference refused\n"); return false; }
                Array<float> labelOut;
                labelOut.resize(n);
                SeedFillInput li1 = in;
                li1.pixels = labelIn.data();
                li1.pixelStride = 2;
                li1.channels = 1;
                li1.maskChannel = 1;
                SeedFillParams p1;
                p1.k = 1;
                if (!seedFillReference(li1, p1, labelOut.data())) { YR_LOG("[seedfillperf] label reference refused\n"); return false; }
                label.resize(n);
                for (size_t p = 0; p < n; ++p) { label[p] = uint32_t(labelOut[p]); }
                double sorted[CPU_RUNS];
                for (uint32_t r = 0; r < CPU_RUNS; ++r) { sorted[r] = runs[r]; }
                yr::sort(sorted, sorted + CPU_RUNS);
                // A·원래 장의 깊이 관찰과 A 의 복원 오차
                double grad[3] = {}, lap[3] = {};
                const float* fieldsA[3] = { reference[0].data(), reference[1].data(), truth.data() };
                const uint32_t strideA[3] = { 4, 4, 3 };
                for (int f = 0; f < 3; ++f) {
                    double gs = 0.0, ls = 0.0;
                    for (uint32_t y = 1; y + 1 < H; ++y) {
                        for (uint32_t x = 1; x + 1 < W; ++x) {
                            const size_t p = size_t(y) * W + x;
                            const float* q = fieldsA[f];
                            const uint32_t s = strideA[f];
                            const double c = q[p * s], l = q[(p - 1) * s], r = q[(p + 1) * s], u = q[(p - W) * s], d = q[(p + W) * s];
                            gs += std::sqrt(0.25 * ((r - l) * (r - l) + (d - u) * (d - u)));
                            ls += (l + r + u + d - 4.0 * c) * (l + r + u + d - 4.0 * c);
                        }
                    }
                    const double inner = double(W - 2) * double(H - 2);
                    grad[f] = gs / inner;
                    lap[f] = ls / inner;
                }
                Array<float> errs;
                double tSum = 0.0, tMax = 0.0;
                for (size_t p = 0; p < n; ++p) {
                    if (isSeed[p]) { continue; }
                    double e = 0.0;
                    for (int c = 0; c < 3; ++c) {
                        const double d = std::fabs(double(reference[1][p * 4 + c]) - double(truth[p * 3 + c]));
                        e = d > e ? d : e;
                    }
                    tSum += e;
                    tMax = e > tMax ? e : tMax;
                    errs.pushBack(float(e));
                }
                double tP99 = 0.0;
                if (errs.size() > 0) {
                    float* nth = errs.data() + size_t(double(errs.size() - 1) * 0.99);
                    yr::nthElement(errs.data(), nth, errs.data() + errs.size());
                    tP99 = *nth;
                }
                YR_LOG("[seedfillperf] A\t%u\t%g\t%s\t%u\t%.2f\t%.2f/%.2f/%.2f\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\n", side, density * 100.0, LAYOUT_NAMES[li], seeds,
                       sorted[CPU_RUNS / 2], runs[0], runs[1], runs[2], grad[0], lap[0], grad[1], lap[1], grad[2], lap[2], errs.size() ? tSum / double(errs.size()) : 0.0, tP99, tMax);
                if (dumpDir && side == 1024 && li == 0) {
                    Array<float> plane;
                    plane.resize(n);
                    for (size_t p = 0; p < n; ++p) { plane[p] = isSeed[p] ? 1.0f : 0.0f; }
                    writeDump("seeds", plane.data());
                    for (size_t p = 0; p < n; ++p) { plane[p] = truth[p * 3]; }
                    writeDump("true", plane.data());
                    for (int f = 0; f < 2; ++f) {
                        for (size_t p = 0; p < n; ++p) { plane[p] = reference[f][p * 4]; }
                        char name[32];
                        std::snprintf(name, sizeof(name), "A_%s", FIELD_NAMES[f]);
                        writeDump(name, plane.data());
                    }
                }
                // GPU 입력
                for (int f = 0; f < 2; ++f) {
                    StorageBufferCreationOptions bo;
                    bo.size = uint32_t(n * 16);
                    bo.initialData = pixels[f].data();
                    buffers[f] = Graphics::createStorageBuffer(bo);
                    if (!buffers[f]) { YR_LOG("[seedfillperf] pixel buffer (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    sources[f] = SeedFillSource();
                    sources[f].width = W;
                    sources[f].height = H;
                    sources[f].pixels = &buffers[f];
                }
                return true;
            }

            void writeDump(const char* name, const float* plane) const {
                char path[512];
                std::snprintf(path, sizeof(path), "%s/d%g_%s.f32", dumpDir, density * 100.0, name);
                FILE* f = std::fopen(path, "wb");
                if (!f) { YR_LOG("[seedfillperf] dump %s: open failed\n", path); return; }
                std::fwrite(plane, sizeof(float), size_t(side) * side, f);
                std::fclose(f);
            }

            static void onRead(const ReadbackResult& rr, void* user) {
                SeedFillPerfBlock* self = static_cast<SeedFillPerfBlock*>(user);
                --self->pending;
                const uint32_t W = self->side, H = self->side, f = self->field;
                const size_t n = size_t(W) * H;
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    YR_LOG("[seedfillperf] readback failed (result %u size %zu)\n", unsigned(rr.result), rr.size);
                    ++self->readFailures;
                    return;
                }
                const float* got = static_cast<const float*>(rr.data);
                const float* ref = self->reference[f].data();
                // A 대비 오차
                Array<float> errs;
                errs.resize(n);
                double eSum = 0.0, eMax = 0.0;
                uint32_t exact = 0;
                for (size_t p = 0; p < n; ++p) {
                    double e = 0.0;
                    for (int c = 0; c < 3; ++c) {
                        const double d = std::fabs(double(got[p * 4 + c]) - double(ref[p * 4 + c]));
                        e = d > e ? d : e;
                    }
                    if (!(e == e)) { e = 1e30; }
                    errs[p] = float(e);
                    eSum += e;
                    eMax = e > eMax ? e : eMax;
                    if (e <= 1e-5) { ++exact; }
                }
                float* nth = errs.data() + size_t(double(n - 1) * 0.99);
                yr::nthElement(errs.data(), nth, errs.data() + n);
                const double eP99 = *nth;
                // 원래 장 대비(smooth)
                double tSum = 0.0, tMax = 0.0, tP99 = 0.0;
                if (f == 1) {
                    size_t count = 0;
                    for (size_t p = 0; p < n; ++p) {
                        if (self->isSeed[p]) { continue; }
                        double e = 0.0;
                        for (int c = 0; c < 3; ++c) {
                            const double d = std::fabs(double(got[p * 4 + c]) - double(self->truth[p * 3 + c]));
                            e = d > e ? d : e;
                        }
                        tSum += e;
                        tMax = e > tMax ? e : tMax;
                        errs[count++] = float(e);
                    }
                    if (count > 0) {
                        float* t99 = errs.data() + size_t(double(count - 1) * 0.99);
                        yr::nthElement(errs.data(), t99, errs.data() + count);
                        tP99 = *t99;
                        tSum /= double(count);
                    }
                }
                // 깊이 관찰(채널 0)
                double gs = 0.0, ls = 0.0;
                for (uint32_t y = 1; y + 1 < H; ++y) {
                    for (uint32_t x = 1; x + 1 < W; ++x) {
                        const size_t p = size_t(y) * W + x;
                        const double c = got[p * 4], l = got[(p - 1) * 4], r = got[(p + 1) * 4], u = got[(p - W) * 4], d = got[(p + W) * 4];
                        gs += std::sqrt(0.25 * ((r - l) * (r - l) + (d - u) * (d - u)));
                        ls += (l + r + u + d - 4.0 * c) * (l + r + u + d - 4.0 * c);
                    }
                }
                const double inner = double(W - 2) * double(H - 2);
                // 경계 연속성: 1-NN 라벨이 다른 가로·세로 이웃 쌍
                double bSum = 0.0, bMax = -1e30, bRef = 0.0;
                size_t pairs = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const size_t p = size_t(y) * W + x;
                        for (int dir = 0; dir < 2; ++dir) {
                            if (dir == 0 && x + 1 >= W) { continue; }
                            if (dir == 1 && y + 1 >= H) { continue; }
                            const size_t q = dir == 0 ? p + 1 : p + W;
                            if (self->label[p] == self->label[q]) { continue; }
                            double dm = 0.0, da = 0.0;
                            for (int c = 0; c < 3; ++c) {
                                const double a = std::fabs(double(got[p * 4 + c]) - double(got[q * 4 + c]));
                                const double b = std::fabs(double(ref[p * 4 + c]) - double(ref[q * 4 + c]));
                                dm = a > dm ? a : dm;
                                da = b > da ? b : da;
                            }
                            bSum += dm - da;
                            bMax = dm - da > bMax ? dm - da : bMax;
                            bRef += da;
                            ++pairs;
                        }
                    }
                }
                // GPU 시간(noise 때 잰 것)
                float sorted[MEAS];
                for (uint32_t i = 0; i < self->timeCount; ++i) { sorted[i] = self->times[i]; }
                yr::sort(sorted, sorted + self->timeCount);
                const uint32_t tc = self->timeCount;
                if (tc == 0 && f == 0) { YR_LOG("[seedfillperf] %s: no GPU time (profile reason %u)\n", METHOD_NAMES[self->method], unsigned(self->profileReason)); }
                YR_LOG("[seedfillperf] M\t%u\t%g\t%s\t%s\t%s\t%u\t%.4f\t%.4f\t%.4f\t%u\t%llu\t%.6g\t%.6g\t%.6g\t%.2f\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%zu\n",
                       W, self->density * 100.0, LAYOUT_NAMES[self->layout], METHOD_NAMES[self->method], FIELD_NAMES[f], self->seeds,
                       tc ? sorted[tc / 2] : 0.0f, tc ? sorted[0] : 0.0f, tc ? sorted[tc - 1] : 0.0f, tc, (unsigned long long)self->fills[self->method]->memorySize(),
                       eSum / double(n), eP99, eMax, 100.0 * double(exact) / double(n), tSum, tP99, tMax, gs / inner, ls / inner,
                       pairs ? bSum / double(pairs) : 0.0, pairs ? bMax : 0.0, pairs ? bRef / double(pairs) : 0.0, pairs);
                if (self->dumpDir && W == 1024 && self->layout == 0) {
                    Array<float> plane;
                    plane.resize(n);
                    for (size_t p = 0; p < n; ++p) { plane[p] = got[p * 4]; }
                    char name[32];
                    std::snprintf(name, sizeof(name), "%s_%s", METHOD_NAMES[self->method], FIELD_NAMES[f]);
                    self->writeDump(name, plane.data());
                }
            }

            PassGraph* target = nullptr;
            UniquePtr<SeedFill> fills[METHODS];
            SeedFillParams params[METHODS];
            StorageBuffer buffers[2];
            SeedFillSource sources[2];
            Array<float> pixels[2], reference[2], truth;
            Array<uint8_t> isSeed;
            Array<uint32_t> label;
            const char* dumpDir = nullptr;
            Stage stage = Stage::SCENE;
            uint32_t scene = 0, method = 0, field = 0, counter = 0, side = 0, layout = 0, seeds = 0;
            double density = 0.0;
            float times[MEAS] = {};
            uint32_t timeCount = 0, pending = 0, readFailures = 0;
            GfxReason profileReason = GfxReason::NONE;
        };
    }

    GpuTestBlock* createSeedFillPerfBlock() { return new SeedFillPerfBlock; }
}
