// seedfill 블록(spec-47 SI): GPU 산재 시드 보간(SeedFill, yr_seed_fill_gpu.h)을 CPU 정답(seedFillReference)과 견줍니다. 찍는 패스는 비움 —
// 판정은 결과 버퍼 읽기(Graphics::readback).
//   판    환경 YR_SEEDFILL = topk(기본, TOPK_JFA) | gather(NEIGHBOR_GATHER) | gauss·fl·pullpush(NORMALIZED_CONV 의 커널 셋).
//   경우  256² 균일 0.1·5·50 %, 뭉침·선 꼴 5 %(k 4), k 8 단위 벡터 값(볼록 껍질), k 1, 따로 준 마스크 버퍼 97×53(픽셀 w 는 잡음),
//         시드 셋(k 이하 — 폴백), 시드 없음(기본값), JFA 차례 셋(JFA·1+JFA·JFA+2). 값은 X Rng 고정 씨앗.
//   검사(틀리면 실패)  시드 픽셀 = 입력(비트), 모두 유한, 볼록 껍질(단위 벡터 경우 성분 ≥ 0·합 1, 그 밖은 채널마다 시드 값 범위 안), 시드 없음 = 기본값.
//   기록(판정 아님)    A 대비 오차 평균·최대, A 와 같은(1e-5 안) 픽셀 비율 — B·C 는 근사 오차, D 는 모델 차이. 측정 표는 따로(spec-47 축 8).
// 프레임 1 에 계산, 프레임 2 의 update 에서 읽기를 요청 — 찍을 프레임 3 이상(--frames 3).
// GfxFeature::COMPUTE·STORAGE_BUFFER 가 없는 백엔드(GLES 3.0·WebGL2)는 create 가 false 인지 보고 skipped 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/math/yr_random.h"
#include "../../src/scene/yr_seed_fill_gpu.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        enum class Layout : uint8_t { UNIFORM, CLUSTER, LINES, FEW, NONE };

        struct Case {
            const char* name;
            uint32_t width, height;
            double density;
            Layout layout;
            uint32_t k;
            SeedFillJfaPasses passes;
            bool onehot;
            bool maskBuffer;
        };

        constexpr Case CASES[] = {
            { "uniform0.1", 256, 256, 0.001, Layout::UNIFORM, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "uniform5", 256, 256, 0.05, Layout::UNIFORM, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "uniform50", 256, 256, 0.5, Layout::UNIFORM, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "cluster5", 256, 256, 0.05, Layout::CLUSTER, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "lines5", 256, 256, 0.05, Layout::LINES, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "onehot-k8", 256, 256, 0.05, Layout::UNIFORM, 8, SeedFillJfaPasses::JFA_PLUS_1, true, false },
            { "k1", 256, 256, 0.05, Layout::UNIFORM, 1, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "maskbuf97x53", 97, 53, 0.05, Layout::UNIFORM, 4, SeedFillJfaPasses::JFA_PLUS_1, false, true },
            { "few3", 64, 48, 0.0, Layout::FEW, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "none", 32, 32, 0.0, Layout::NONE, 4, SeedFillJfaPasses::JFA_PLUS_1, false, false },
            { "jfa", 256, 256, 0.05, Layout::UNIFORM, 4, SeedFillJfaPasses::JFA, false, false },
            { "1+jfa", 256, 256, 0.05, Layout::UNIFORM, 4, SeedFillJfaPasses::ONE_PLUS_JFA, false, false },
            { "jfa+2", 256, 256, 0.05, Layout::UNIFORM, 4, SeedFillJfaPasses::JFA_PLUS_2, false, false },
        };
        constexpr uint32_t CASE_COUNT = sizeof(CASES) / sizeof(CASES[0]);
        constexpr float DEFAULT_VALUE[4] = { 0.25f, -1.0f, 3.0f, 0.5f };

        class SeedFillBlock final : public GpuTestBlock {
            struct Run {
                SeedFillBlock* self = nullptr;
                uint32_t index = 0;
                Array<float> pixels;      // 픽셀당 4
                Array<float> mask;        // maskBuffer 경우만
                Array<float> expected;    // CPU 정답, 픽셀당 4
                StorageBuffer pixelBuffer, maskBufferHandle;
                UniquePtr<SeedFill> fill;
                uint32_t seeds = 0;
            };

        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            ~SeedFillBlock() override {
                if (target) { for (uint32_t i = 0; i < CASE_COUNT; ++i) { target->setPredecessor(int(i), nullptr); } }
            }

            bool setup(PassGraph& t) override {
                target = &t;
                const char* env = std::getenv("YR_SEEDFILL");
                method = SeedFillMethod::TOPK_JFA;
                kernel = SeedFillKernel::GAUSSIAN;
                if (env && std::strcmp(env, "gather") == 0) { method = SeedFillMethod::NEIGHBOR_GATHER; }
                else if (env && std::strcmp(env, "gauss") == 0) { method = SeedFillMethod::NORMALIZED_CONV; }
                else if (env && std::strcmp(env, "fl") == 0) { method = SeedFillMethod::NORMALIZED_CONV; kernel = SeedFillKernel::FRANKE_LITTLE; }
                else if (env && std::strcmp(env, "pullpush") == 0) { method = SeedFillMethod::NORMALIZED_CONV; kernel = SeedFillKernel::PULL_PUSH; }
                else if (env && std::strcmp(env, "topk") != 0) { YR_LOG("[seedfill] YR_SEEDFILL must be topk, gather, gauss, fl or pullpush (got %s)\n", env); return false; }
                if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    SeedFill probe;
                    const bool refused = !probe.create(method);
                    YR_LOG("[seedfill] no COMPUTE/STORAGE_BUFFER: create %s\n", refused ? "refused" : "MADE");
                    GpuTest::skipped("COMPUTE");
                    skipped = true;
                    return refused;
                }
                runs.resize(CASE_COUNT);
                for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                    if (!makeRun(i)) { return false; }
                    target->setPredecessor(int(i), runs[i].fill.get());
                }
                YR_LOG("[seedfill] method %s, %u cases\n", method == SeedFillMethod::TOPK_JFA ? "TOPK_JFA" : method == SeedFillMethod::NEIGHBOR_GATHER ? "NEIGHBOR_GATHER" : kernel == SeedFillKernel::GAUSSIAN ? "CONV/GAUSSIAN" : kernel == SeedFillKernel::FRANKE_LITTLE ? "CONV/FRANKE_LITTLE" : "CONV/PULL_PUSH", CASE_COUNT);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped || frame != 2) { return; }
                for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                    Run& r = runs[i];
                    ++pending;
                    Graphics::readback(r.fill->output(), 0, uint64_t(CASES[i].width) * CASES[i].height * 16, onRead, &r);
                }
                requested = true;
            }

            bool busy() const override { return pending > 0; }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (skipped) { return true; }
                if (!requested) { YR_LOG("[seedfill] capture frame must be 3 or later (got %u)\n", frame); return false; }
                YR_LOG("[seedfill] frame %u: cases read %u of %u, wrong %u\n", frame, readCases, CASE_COUNT, wrongCases);
                return readCases == CASE_COUNT && wrongCases == 0;
            }

        private:
            bool makeRun(uint32_t index) {
                const Case& c = CASES[index];
                Run& r = runs[index];
                r.self = this;
                r.index = index;
                const uint32_t W = c.width, H = c.height;
                const size_t n = size_t(W) * H;
                r.pixels.resize(n * 4, 0.0f);
                Rng rng(0x5eedf111ull + index);
                Array<uint8_t> seed;
                seed.resize(n, 0);
                const size_t want = size_t(double(n) * c.density + 0.5);
                if (c.layout == Layout::UNIFORM) {
                    for (size_t p = 0; p < n; ++p) { seed[p] = rng.nextDouble01() < c.density ? 1 : 0; }
                }
                else if (c.layout == Layout::CLUSTER) {
                    double cx[6], cy[6];
                    for (int j = 0; j < 6; ++j) { cx[j] = rng.nextDouble01() * W; cy[j] = rng.nextDouble01() * H; }
                    const double sigma = 0.08 * (W < H ? W : H) + 1.0;
                    for (size_t i = 0; i < want * 2 + 1; ++i) {
                        const uint32_t j = rng.below(6);
                        const double g = std::sqrt(-2.0 * std::log(rng.nextDouble01() + 1e-12)), a = 6.283185307 * rng.nextDouble01();
                        const double x = cx[j] + sigma * g * std::cos(a), y = cy[j] + sigma * g * std::sin(a);
                        if (x >= 0 && y >= 0 && x < W && y < H) { seed[size_t(uint32_t(y)) * W + uint32_t(x)] = 1; }
                    }
                }
                else if (c.layout == Layout::LINES) {
                    for (size_t i = 0; i < want + 1;) {
                        const double x0 = rng.nextDouble01() * W, y0 = rng.nextDouble01() * H, x1 = rng.nextDouble01() * W, y1 = rng.nextDouble01() * H;
                        const double len = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) + 1.0;
                        for (double t = 0; t <= 1.0 && i < want + 1; t += 1.0 / len, ++i) {
                            seed[size_t(uint32_t(y0 + (y1 - y0) * t)) * W + uint32_t(x0 + (x1 - x0) * t)] = 1;
                        }
                    }
                }
                else if (c.layout == Layout::FEW) {
                    seed[size_t(5) * W + 7] = 1;
                    seed[size_t(40) * W + 60] = 1;
                    seed[size_t(20) * W + 30] = 1;
                }
                if (c.maskBuffer) { r.mask.resize(n, 0.0f); }
                uint32_t id = 0;
                for (size_t p = 0; p < n; ++p) {
                    float* v = &r.pixels[p * 4];
                    if (seed[p]) {
                        if (c.onehot) { v[id % 3] = 1.0f; v[3] = 1.0f; }
                        else { v[0] = float(rng.nextDouble01()); v[1] = float(rng.nextDouble01()); v[2] = float(rng.nextDouble01()) * 4.0f - 2.0f; v[3] = 1.0f; }
                        ++id;
                    }
                    else { v[0] = 9.0f; v[1] = -3.0f; v[2] = 7.0f; v[3] = 0.0f; }   // 시드 아닌 픽셀 값은 무시돼야 함
                    if (c.maskBuffer) {
                        r.mask[p] = seed[p] ? 1.0f : 0.0f;
                        v[3] = float(rng.nextDouble01());                     // 성분 마스크로 읽으면 틀림
                    }
                }
                r.seeds = id;

                SeedFillParams prm;
                prm.k = c.k;
                prm.jfaPasses = c.passes;
                prm.kernel = kernel;
                for (int j = 0; j < 4; ++j) { prm.defaultValue[j] = DEFAULT_VALUE[j]; }
                SeedFillInput in;
                in.width = W;
                in.height = H;
                in.pixels = r.pixels.data();
                in.pixelStride = 4;
                in.channels = 4;
                in.maskChannel = 3;
                in.mask = c.maskBuffer ? r.mask.data() : nullptr;
                r.expected.resize(n * 4);
                if (!seedFillReference(in, prm, r.expected.data())) { YR_LOG("[seedfill] %s: CPU reference refused\n", c.name); return false; }

                StorageBufferCreationOptions bo;
                bo.size = uint32_t(n * 16);
                bo.initialData = r.pixels.data();
                r.pixelBuffer = Graphics::createStorageBuffer(bo);
                if (c.maskBuffer) {
                    bo.size = uint32_t(n * 4);
                    bo.initialData = r.mask.data();
                    r.maskBufferHandle = Graphics::createStorageBuffer(bo);
                }
                r.fill.reset(new SeedFill);
                SeedFillSource src;
                src.width = W;
                src.height = H;
                src.pixels = &r.pixelBuffer;
                src.mask = c.maskBuffer ? &r.maskBufferHandle : nullptr;
                src.maskChannel = 3;
                if (!r.pixelBuffer || (c.maskBuffer && !r.maskBufferHandle) || !r.fill->create(method) || !r.fill->setSource(src, prm)) {
                    YR_LOG("[seedfill] %s: GPU setup failed (result %u reason %u)\n", c.name, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                return true;
            }

            static void onRead(const ReadbackResult& rr, void* user) {
                Run& r = *static_cast<Run*>(user);
                SeedFillBlock* self = r.self;
                --self->pending;
                ++self->readCases;
                const Case& c = CASES[r.index];
                const size_t n = size_t(c.width) * c.height;
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    YR_LOG("[seedfill] %s: readback failed (result %u size %zu)\n", c.name, unsigned(rr.result), rr.size);
                    ++self->wrongCases;
                    return;
                }
                const float* got = static_cast<const float*>(rr.data);
                float lo[4] = { 1e30f, 1e30f, 1e30f, 1e30f }, hi[4] = { -1e30f, -1e30f, -1e30f, -1e30f };
                for (size_t p = 0; p < n; ++p) {
                    const bool isSeed = c.maskBuffer ? r.mask[p] > 0.5f : r.pixels[p * 4 + 3] > 0.5f;
                    if (!isSeed) { continue; }
                    for (int j = 0; j < 4; ++j) {
                        const float v = r.pixels[p * 4 + j];
                        lo[j] = v < lo[j] ? v : lo[j];
                        hi[j] = v > hi[j] ? v : hi[j];
                    }
                }
                uint32_t seedWrong = 0, nonFinite = 0, hullWrong = 0, defaultWrong = 0, exact = 0;
                double errSum = 0.0, errMax = 0.0;
                for (size_t p = 0; p < n; ++p) {
                    const float* g = got + p * 4;
                    const float* e = &r.expected[p * 4];
                    const bool isSeed = c.maskBuffer ? r.mask[p] > 0.5f : r.pixels[p * 4 + 3] > 0.5f;
                    bool finite = true;
                    for (int j = 0; j < 4; ++j) { finite = finite && std::isfinite(g[j]); }
                    if (!finite) { ++nonFinite; continue; }
                    if (isSeed && std::memcmp(g, &r.pixels[p * 4], 16) != 0) { ++seedWrong; }
                    if (r.seeds == 0) {
                        if (std::memcmp(g, DEFAULT_VALUE, 16) != 0) { ++defaultWrong; }
                    }
                    else if (c.onehot) {
                        if (g[0] < -1e-6f || g[1] < -1e-6f || g[2] < -1e-6f || std::fabs(g[0] + g[1] + g[2] - 1.0f) > 1e-5f) { ++hullWrong; }
                    }
                    else {
                        for (int j = 0; j < 3; ++j) {
                            const float slack = 1e-6f * (std::fabs(lo[j]) + std::fabs(hi[j]) + 1.0f);
                            if (g[j] < lo[j] - slack || g[j] > hi[j] + slack) { ++hullWrong; break; }
                        }
                    }
                    double pe = 0.0;
                    for (int j = 0; j < 3; ++j) {
                        const double d = std::fabs(double(g[j]) - double(e[j]));
                        pe = d > pe ? d : pe;
                    }
                    errSum += pe;
                    errMax = pe > errMax ? pe : errMax;
                    if (pe <= 1e-5) { ++exact; }
                }
                const bool ok = seedWrong == 0 && nonFinite == 0 && hullWrong == 0 && defaultWrong == 0;
                if (!ok) { ++self->wrongCases; }
                YR_LOG("[seedfill] %-12s %3ux%-3u seeds %6u k %u steps %2u | err mean %.3g max %.3g exact %.2f%% | seed %u nonfinite %u hull %u default %u %s\n",
                       c.name, c.width, c.height, r.seeds, c.k, r.fill->jfaStepCount(), errSum / double(n), errMax, 100.0 * double(exact) / double(n),
                       seedWrong, nonFinite, hullWrong, defaultWrong, ok ? "ok" : "WRONG");
            }

            PassGraph* target = nullptr;
            SeedFillMethod method = SeedFillMethod::TOPK_JFA;
            SeedFillKernel kernel = SeedFillKernel::GAUSSIAN;
            Array<Run> runs;
            uint32_t pending = 0, readCases = 0, wrongCases = 0;
            bool requested = false, skipped = false;
        };
    }

    GpuTestBlock* createSeedFillBlock() { return new SeedFillBlock; }
}
