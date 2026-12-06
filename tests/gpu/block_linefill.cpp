// linefill 블록(SI-H2): GPU 선 입력 조화 채우기(LineFill, yr_line_fill_gpu.h)를 CPU 정답(lineFillReference)과 견줍니다. 찍는 패스는 비움 —
// 판정은 결과 버퍼 읽기(Graphics::readback).
//   경우  원 둘(닫힘)·획·꺾은선(열림) 장면 128²(2 채널, 사이클 4)·251×163(크기 홀수, 1.6 배)·128² 사이클 16(정답 수렴),
//         선형 값 육각형 + 획(3 채널, 사이클 16 — 획과 가장자리 사이 얇은 주머니가 느리게 수렴), 1 채널(꼭짓점의 남는 성분은 잡값 — 결과 성분 1 ~ 3 은 0 이어야 함), 2×2·5×3(수준 하나·둘),
//         선 없음·그림 밖 선(기본값), PREVIOUS(프레임 1 은 COARSE, 프레임 2 부터 선을 (1.3, −0.7) 옮겨 앞 해에서 사이클 2).
//   검사(틀리면 실패)  모두 유한, 최대 원리(채널마다 꼭짓점 값 범위 안, 여유 1e-5 × 범위), 기본값 경우 = 기본값(비트),
//                      쓰지 않는 성분 = 0, CPU 정답 대비 최대 오차 ≤ 경우마다 문턱(사이클 4 는 원형 SI-H2 의 수렴 + 여유 — 값은 SI-H3 에서 다시 잼).
// 프레임 1 에 계산, 프레임 2 의 update 에서 PREVIOUS 경우 선을 옮기고, 프레임 3 의 update 에서 읽기를 요청 — 찍을 프레임 4 이상(--frames 4).
// 노드는 같은 입력으로 매 프레임 다시 돌므로(PREVIOUS 는 앞 해에서 이어감) 읽기가 어느 프레임 뒤에 잡혀도 판정이 같습니다.
// GfxFeature::COMPUTE·STORAGE_BUFFER 가 없는 백엔드(GLES 3.0·WebGL2)는 create 가 false 인지 보고 skipped 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/scene/yr_line_fill_gpu.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        enum class Scene : uint8_t { CIRCLES, LINEAR, TINY, NONE, OUTSIDE };

        struct Case {
            const char* name;
            uint32_t width, height;
            Scene scene;
            float scale;          // CIRCLES: 128 기준 장면의 배율
            uint32_t channels;
            uint32_t cycles;
            bool previous;        // 프레임 2 부터 옮긴 선 + PREVIOUS
            double tolerance;     // CPU 정답 대비 최대 오차 문턱
        };

        constexpr Case CASES[] = {
            { "circles128", 128, 128, Scene::CIRCLES, 1.0f, 2, 4, false, 1e-2 },
            { "odd251x163", 251, 163, Scene::CIRCLES, 1.6f, 2, 4, false, 1e-2 },
            { "converge128", 128, 128, Scene::CIRCLES, 1.0f, 2, 16, false, 2e-4 },
            { "linear96x80", 96, 80, Scene::LINEAR, 1.0f, 3, 16, false, 2e-4 },   // 획과 오른쪽 가장자리 사이 얇은 주머니는 수렴이 느림(사이클 6 에 9.5e-3 — SI-H3 얇은 띠 장면)
            { "channel1", 64, 64, Scene::CIRCLES, 0.5f, 1, 6, false, 5e-3 },
            { "tiny2x2", 2, 2, Scene::TINY, 1.0f, 1, 2, false, 1e-5 },
            { "tiny5x3", 5, 3, Scene::TINY, 1.0f, 1, 8, false, 1e-4 },
            { "none", 40, 30, Scene::NONE, 1.0f, 2, 4, false, 0.0 },
            { "outside", 40, 30, Scene::OUTSIDE, 1.0f, 2, 4, false, 0.0 },
            { "previous128", 128, 128, Scene::CIRCLES, 1.0f, 2, 2, true, 1e-2 },
        };
        constexpr uint32_t CASE_COUNT = sizeof(CASES) / sizeof(CASES[0]);
        constexpr float DEFAULT_VALUE[4] = { 0.25f, -1.0f, 3.0f, 0.5f };

        class LineFillBlock final : public GpuTestBlock {
            struct Run {
                LineFillBlock* self = nullptr;
                uint32_t index = 0;
                Array<LineFillVertex> vertices;
                Array<LineFillLine> lines;
                Array<float> expected;    // CPU 정답, 픽셀당 channels
                LineFillParams params;
                UniquePtr<LineFill> fill;
                bool defaultOnly = false;
                float lo[4] = { 0, 0, 0, 0 }, hi[4] = { 0, 0, 0, 0 };
            };

        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            ~LineFillBlock() override {
                if (target) { for (uint32_t i = 0; i < CASE_COUNT; ++i) { target->setPredecessor(int(i), nullptr); } }
            }

            bool setup(PassGraph& t) override {
                target = &t;
                if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    LineFill probe;
                    const bool refused = !probe.create();
                    YR_LOG("[linefill] no COMPUTE/STORAGE_BUFFER: create %s\n", refused ? "refused" : "MADE");
                    GpuTest::skipped("COMPUTE");
                    skipped = true;
                    return refused;
                }
                runs.resize(CASE_COUNT);
                for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                    if (!makeRun(i, 0.0f, 0.0f, false)) { return false; }
                    target->setPredecessor(int(i), runs[i].fill.get());
                }
                YR_LOG("[linefill] %u cases\n", CASE_COUNT);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == 2) {
                    for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                        if (CASES[i].previous && !makeRun(i, 1.3f, -0.7f, true)) { ++wrongCases; }
                    }
                }
                if (frame != 3) { return; }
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
                if (!requested) { YR_LOG("[linefill] capture frame must be 4 or later (got %u)\n", frame); return false; }
                YR_LOG("[linefill] frame %u: cases read %u of %u, wrong %u\n", frame, readCases, CASE_COUNT, wrongCases);
                return readCases == CASE_COUNT && wrongCases == 0;
            }

        private:
            // 경우의 선을 짓고(옮김 dx·dy) CPU 정답을 셈. again 이면 노드는 두고 입력만 바꿈(PREVIOUS).
            bool makeRun(uint32_t index, float dx, float dy, bool again) {
                const Case& c = CASES[index];
                Run& r = runs[index];
                r.self = this;
                r.index = index;
                r.vertices.clear();
                r.lines.clear();
                const float s = c.scale;
                if (c.scene == Scene::CIRCLES) {
                    // 원형(SI-H2 mg.py)의 장면: 원 둘(닫힘, 둘레를 따라 바뀌는 값), 원 곁의 획, 꺾은선(열림). 채널 1 = 위치에 따른 다른 값.
                    struct Circle { float cx, cy, r; uint32_t n; };
                    const Circle circles[2] = { { 52.0f, 50.0f, 30.0f, 96 }, { 100.0f, 95.0f, 12.0f, 48 } };
                    for (int k = 0; k < 2; ++k) {
                        LineFillLine line;
                        line.first = uint32_t(r.vertices.size());
                        line.count = uint32_t(float(circles[k].n) * s);
                        line.closed = true;
                        for (uint32_t j = 0; j < line.count; ++j) {
                            const float a = 6.2831853f * float(j) / float(line.count);
                            LineFillVertex v;
                            v.x = (circles[k].cx + circles[k].r * std::cos(a)) * s + dx;
                            v.y = (circles[k].cy + circles[k].r * std::sin(a)) * s + dy;
                            v.value[0] = 0.5f + 0.3f * std::sin(2.0f * a) + 0.1f * std::cos(5.0f * a);
                            v.value[1] = 0.01f * v.x - 0.4f;
                            v.value[2] = 77.0f;    // 1·2 채널 경우의 잡값(channels 밖)
                            v.value[3] = -55.0f;
                            r.vertices.pushBack(v);
                        }
                        r.lines.pushBack(line);
                    }
                    const float open[2][3][3] = { { { 85.0f, 20.0f, 1.0f }, { 84.0f, 80.0f, 0.9f }, { 0, 0, 0 } },
                                                  { { 10.0f, 110.0f, 0.1f }, { 60.0f, 100.0f, 0.7f }, { 120.0f, 118.0f, 0.3f } } };
                    const uint32_t openCount[2] = { 2, 3 };
                    for (int k = 0; k < 2; ++k) {
                        LineFillLine line;
                        line.first = uint32_t(r.vertices.size());
                        line.count = openCount[k];
                        for (uint32_t j = 0; j < line.count; ++j) {
                            LineFillVertex v;
                            v.x = open[k][j][0] * s + dx;
                            v.y = open[k][j][1] * s + dy;
                            v.value[0] = open[k][j][2];
                            v.value[1] = 0.01f * v.x - 0.4f;
                            v.value[2] = 77.0f;
                            v.value[3] = -55.0f;
                            r.vertices.pushBack(v);
                        }
                        r.lines.pushBack(line);
                    }
                }
                else if (c.scene == Scene::LINEAR) {
                    // 육각형(닫힘, 값 = 위치의 1 차 함수 셋)과 그 밖 획.
                    LineFillLine hex;
                    hex.count = 6;
                    hex.closed = true;
                    for (uint32_t j = 0; j < 6; ++j) {
                        const float a = 6.2831853f * float(j) / 6.0f + 0.2f;
                        LineFillVertex v;
                        v.x = 45.0f + 28.0f * std::cos(a);
                        v.y = 40.0f + 26.0f * std::sin(a);
                        v.value[0] = 0.01f * v.x + 0.02f * v.y + 0.3f;
                        v.value[1] = -0.015f * v.x + 0.005f * v.y;
                        v.value[2] = 2.0f - 0.01f * v.y;
                        r.vertices.pushBack(v);
                    }
                    r.lines.pushBack(hex);
                    LineFillLine stroke;
                    stroke.first = 6;
                    stroke.count = 2;
                    const float pts[2][2] = { { 85.5f, 5.25f }, { 90.0f, 74.0f } };
                    for (uint32_t j = 0; j < 2; ++j) {
                        LineFillVertex v;
                        v.x = pts[j][0];
                        v.y = pts[j][1];
                        v.value[0] = 0.01f * v.x + 0.02f * v.y + 0.3f;
                        v.value[1] = -0.015f * v.x + 0.005f * v.y;
                        v.value[2] = 2.0f - 0.01f * v.y;
                        r.vertices.pushBack(v);
                    }
                    r.lines.pushBack(stroke);
                }
                else if (c.scene == Scene::TINY) {
                    // 그림을 비스듬히 가로지르는 닫힌 삼각형(값 셋).
                    const float pts[3][3] = { { -0.3f, 0.2f, 0.0f }, { float(c.width) + 0.4f, 0.9f, 1.0f }, { 1.1f, float(c.height) + 0.3f, 0.5f } };
                    LineFillLine tri;
                    tri.count = 3;
                    tri.closed = true;
                    for (uint32_t j = 0; j < 3; ++j) {
                        LineFillVertex v;
                        v.x = pts[j][0];
                        v.y = pts[j][1];
                        v.value[0] = pts[j][2];
                        r.vertices.pushBack(v);
                    }
                    r.lines.pushBack(tri);
                }
                else if (c.scene == Scene::OUTSIDE) {
                    // 그림 밖(오른쪽 아래)의 닫힌 사각형·열린 획 — 변을 하나도 자르지 않음.
                    const float pts[6][2] = { { 50.0f, 40.0f }, { 60.0f, 40.0f }, { 60.0f, 50.0f }, { 50.0f, 50.0f }, { -10.0f, -5.0f }, { 45.0f, -2.0f } };
                    for (uint32_t j = 0; j < 6; ++j) {
                        LineFillVertex v;
                        v.x = pts[j][0];
                        v.y = pts[j][1];
                        v.value[0] = 0.7f;
                        v.value[1] = 0.2f;
                        r.vertices.pushBack(v);
                    }
                    LineFillLine box;
                    box.count = 4;
                    box.closed = true;
                    r.lines.pushBack(box);
                    LineFillLine stroke;
                    stroke.first = 4;
                    stroke.count = 2;
                    r.lines.pushBack(stroke);
                }
                r.defaultOnly = c.scene == Scene::NONE || c.scene == Scene::OUTSIDE;
                for (uint32_t ch = 0; ch < 4; ++ch) { r.lo[ch] = 1e30f; r.hi[ch] = -1e30f; }
                for (size_t j = 0; j < r.vertices.size(); ++j) {
                    for (uint32_t ch = 0; ch < c.channels; ++ch) {
                        const float v = r.vertices[j].value[ch];
                        r.lo[ch] = v < r.lo[ch] ? v : r.lo[ch];
                        r.hi[ch] = v > r.hi[ch] ? v : r.hi[ch];
                    }
                }

                LineFillInput in;
                in.width = c.width;
                in.height = c.height;
                in.channels = c.channels;
                in.vertices = r.vertices.data();
                in.vertexCount = uint32_t(r.vertices.size());
                in.lines = r.lines.data();
                in.lineCount = uint32_t(r.lines.size());
                r.params = LineFillParams();
                for (int j = 0; j < 4; ++j) { r.params.defaultValue[j] = DEFAULT_VALUE[j]; }
                r.params.cycles = c.cycles;
                const char* cyclesEnv = std::getenv("YR_LINEFILL_CYCLES");   // 진단: 모든 경우의 사이클 수를 바꿈(문턱은 그대로)
                if (cyclesEnv) { r.params.cycles = uint32_t(std::atoi(cyclesEnv)); }
                r.params.start = again ? LineFillStart::PREVIOUS : LineFillStart::COARSE;
                r.expected.resize(size_t(c.width) * c.height * c.channels);
                if (!lineFillReference(in, r.params, r.expected.data())) { YR_LOG("[linefill] %s: CPU reference refused\n", c.name); return false; }
                if (!again) {
                    r.fill.reset(new LineFill);
                    if (!r.fill->create()) {
                        YR_LOG("[linefill] %s: create failed (result %u reason %u)\n", c.name, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                }
                if (!r.fill->setInput(in, r.params)) {
                    YR_LOG("[linefill] %s: setInput failed (result %u reason %u)\n", c.name, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                return true;
            }

            static void onRead(const ReadbackResult& rr, void* user) {
                Run& r = *static_cast<Run*>(user);
                LineFillBlock* self = r.self;
                --self->pending;
                ++self->readCases;
                const Case& c = CASES[r.index];
                const size_t n = size_t(c.width) * c.height;
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    YR_LOG("[linefill] %s: readback failed (result %u size %zu)\n", c.name, unsigned(rr.result), rr.size);
                    ++self->wrongCases;
                    return;
                }
                const float* got = static_cast<const float*>(rr.data);
                uint32_t nonFinite = 0, outside = 0, defaultWrong = 0, unusedWrong = 0;
                double errMax = 0.0, errSum = 0.0;
                size_t worstPixel = 0;
                uint32_t worstChannel = 0;
                for (size_t p = 0; p < n; ++p) {
                    const float* g = got + p * 4;
                    bool finite = true;
                    for (int j = 0; j < 4; ++j) { finite = finite && std::isfinite(g[j]); }
                    if (!finite) { ++nonFinite; continue; }
                    if (r.defaultOnly) {
                        if (std::memcmp(g, DEFAULT_VALUE, 16) != 0) { ++defaultWrong; }
                        continue;
                    }
                    for (uint32_t ch = c.channels; ch < 4; ++ch) { if (g[ch] != 0.0f) { ++unusedWrong; break; } }
                    double pe = 0.0;
                    for (uint32_t ch = 0; ch < c.channels; ++ch) {
                        const float slack = 1e-5f * (r.hi[ch] - r.lo[ch]) + 1e-6f;
                        if (g[ch] < r.lo[ch] - slack || g[ch] > r.hi[ch] + slack) { ++outside; }
                        const double d = std::fabs(double(g[ch]) - double(r.expected[p * c.channels + ch]));
                        if (d > pe) { pe = d; if (d > errMax) { worstPixel = p; worstChannel = ch; } }
                    }
                    errMax = pe > errMax ? pe : errMax;
                    errSum += pe;
                }
                const bool ok = nonFinite == 0 && outside == 0 && defaultWrong == 0 && unusedWrong == 0 && errMax <= c.tolerance;
                if (!ok) { ++self->wrongCases; }
                YR_LOG("[linefill] %-12s %3ux%-3u ch %u levels %2u cycles %2u%s | err mean %.3g max %.3g at (%zu, %zu) ch %u (limit %.3g) | nonfinite %u outside %u default %u unused %u %s\n",
                       c.name, c.width, c.height, c.channels, r.fill->levelCount(), c.cycles, c.previous ? " prev" : "", errSum / double(n), errMax, worstPixel % c.width, worstPixel / c.width, worstChannel, c.tolerance,
                       nonFinite, outside, defaultWrong, unusedWrong, ok ? "ok" : "WRONG");
            }

            PassGraph* target = nullptr;
            Array<Run> runs;
            uint32_t pending = 0, readCases = 0, wrongCases = 0;
            bool requested = false, skipped = false;
        };
    }

    GpuTestBlock* createLineFillBlock() { return new LineFillBlock; }
}
