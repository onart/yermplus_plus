// lineaffine 블록(SI, 컷 간 모프 요구 [2] 아핀 퇴화 시험): 원본 B 가 A 의 아핀 변환일 때 채우기 방식마다 장 (uA, vA, uB, vB) 가 아핀 관계를
// 지키는지 봅니다. 찍는 패스는 비움 — 판정은 장 버퍼 읽기.
//   장면  512², A = 직사각형 격자(x 128 ~ 384, y 160 ~ 352, 칸 32 px, 빨강 칸 (1, 1)·초록 칸 (6, 4)), B = A 를 T(x, y) = (x + 0.5·(y − 256), y)
//         로 전단한 평행사변형(사용자 첨부 그림과 같은 값을 코드에서 그림 — 그림 파일 없음). 바깥은 투명.
//   사이 그림  M_t = I + t·(T − I) — 평행사변형 M_t(직사각형). 정답 장: uvA = M_t⁻¹(x) = (x − 0.5·t·(y − 256), y), uvB = T(uvA).
//   시드  두 꼴 모두 정확한 값(위치 반올림 오차 없이 방식 차이만 보게):
//         LineFill   — M_t(직사각형) 꼭짓점 넷의 닫힌 선, 값 (꼭짓점, T·꼭짓점)(변 위 값은 선형이라 정확).
//         SeedFill   — 사이 그림 안쪽 픽셀 중 4 이웃에 바깥이 있는 한 픽셀 고리, 값은 그 픽셀 중심의 정답 (uvA, uvB). 마스크는 따로 준 버퍼.
//   판    LineFill 사이클 3·16, SeedFill TOPK_JFA·NEIGHBOR_GATHER·NORMALIZED_CONV(가우시안·Franke–Little·pull-push) × t 0.25·0.5 = 14 판.
//         SeedFill 정답 A(CPU)는 뺌 — B 가 A 와 8.8e-8 까지 같음(SI 통보 4), 선 꼴 시드에서 A 의 격자 검색이 느림.
//   지표(사이 그림 안 픽셀)
//     (a) |uvB − T·uvA| 평균·최대(px) — 가중치 합 1 이면 가중치와 무관하게 0.
//     (b) 격자선 휨 |uvA − M_t⁻¹(x)| 평균·최대(px) — 선형 정밀이 없는 방식(IDW·JFA·컨볼루션)은 휘는 것이 정상. 안쪽 앞 차분 det J 로
//         뒤집힘(det < −1e-6)과 납작함(|det| ≤ 1e-6 — 값이 판판한 자리, 장이 한 점으로 모임)을 따로 셈(A·B 합).
//     (c) uvA 가 직사각형 밖·uvB 가 평행사변형 밖인 픽셀 수(여유 1e-3 px).
//     (d) 사이 그림 밖(정답 uvA 가 직사각형에서 1 px 넘게 밖) 픽셀 중 장이 원본의 불투명한 곳을 가리키는 수 — 덮개가 없을 때 새는 양(기록만).
//     고스팅  칸 속(읽은 uvA 가 격자선에서 2.5 px 넘게 떨어진 곳 — B 는 점 표본 래스터라 칸 가장자리는 A 와 다름)에서 쌍선형 A(uvA)·B(uvB) 의 성분 최대 차 ×255 평균·최대, 마커 칸 속에서 8 넘는 수.
//   검사(틀리면 실패)  모든 판: 유한, (a) 최대 < 0.01 px, (c) 0. LineFill 사이클 16: (b) 최대 < 0.05 px.
//                      LineFill 사이클 3 은 유한만 — 덜 수렴하면 T 의 평행이동(상수항)이 장에 덜 실린다는 가정을 재는 판(기록만).
// 프레임 1 에 계산, 프레임 2 의 update 에서 읽기를 요청 — 찍을 프레임 3 이상(--frames 3).
// GfxFeature::COMPUTE·STORAGE_BUFFER 가 없는 백엔드(GLES 3.0·WebGL2)는 LineFill 의 create 가 false 인지 보고 skipped 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/scene/yr_line_fill_gpu.h"
#include "../../src/scene/yr_seed_fill_gpu.h"

#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        enum class Kind : uint8_t { LINE3, LINE16, TOPK, GATHER, GAUSS, FL, PULLPUSH };
        constexpr const char* KIND_NAMES[] = { "line_c3", "line_c16", "topk", "gather", "gauss", "fl", "pullpush" };
        constexpr uint32_t KIND_COUNT = 7;
        constexpr float TS[] = { 0.25f, 0.5f };
        constexpr uint32_t T_COUNT = 2;
        constexpr uint32_t RUN_COUNT = KIND_COUNT * T_COUNT;
        constexpr uint32_t S = 512;                                   // 장면 한 변
        constexpr float X0 = 128.0f, X1 = 384.0f, Y0 = 160.0f, Y1 = 352.0f, CELL = 32.0f, SHEAR = 0.5f, YC = 256.0f;

        class LineAffineBlock final : public GpuTestBlock {
            struct Run {
                LineAffineBlock* self = nullptr;
                Kind kind = Kind::LINE3;
                float t = 0.0f;
                Array<LineFillVertex> vertices;
                Array<LineFillLine> lines;
                Array<float> pixels, mask;
                StorageBuffer pixelBuffer, maskBuffer;
                UniquePtr<LineFill> line;
                UniquePtr<SeedFill> seed;
                uint32_t seeds = 0;
                bool judged = false, ok = false;
            };

        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            ~LineAffineBlock() override {
                if (target) { for (uint32_t i = 0; i < RUN_COUNT; ++i) { target->setPredecessor(int(i), nullptr); } }
            }

            bool setup(PassGraph& t) override {
                target = &t;
                if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    LineFill probe;
                    const bool refused = !probe.create();
                    YR_LOG("[lineaffine] no COMPUTE/STORAGE_BUFFER: create %s\n", refused ? "refused" : "MADE");
                    GpuTest::skipped("COMPUTE");
                    skipped = true;
                    return refused;
                }
                // 원본 두 장(CPU 표본용 — 장면 머리말).
                imageA = Array<uint8_t>(size_t(S) * S * 4);
                imageB = Array<uint8_t>(size_t(S) * S * 4);
                for (uint32_t y = 0; y < S; ++y) for (uint32_t x = 0; x < S; ++x) {
                    const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                    sceneColor(px, py, &imageA[(size_t(y) * S + x) * 4]);
                    sceneColor(px - SHEAR * (py - YC), py, &imageB[(size_t(y) * S + x) * 4]);
                }
                runs.resize(RUN_COUNT);
                for (uint32_t i = 0; i < RUN_COUNT; ++i) {
                    if (!makeRun(i)) { return false; }
                    Run& r = runs[i];
                    if (r.line) { target->setPredecessor(int(i), r.line.get()); }
                    else { target->setPredecessor(int(i), r.seed.get()); }
                }
                YR_LOG("[lineaffine] %u runs (%u methods x %u t), %ux%u\n", RUN_COUNT, KIND_COUNT, T_COUNT, S, S);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped || frame != 2) { return; }
                for (uint32_t i = 0; i < RUN_COUNT; ++i) {
                    Run& r = runs[i];
                    ++pending;
                    const StorageBuffer& out = r.line ? r.line->output() : r.seed->output();
                    Graphics::readback(out, 0, uint64_t(S) * S * 16, onRead, &r);
                }
                requested = true;
            }

            bool busy() const override { return pending > 0; }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (skipped) { return true; }
                if (!requested) { YR_LOG("[lineaffine] capture frame must be 3 or later (got %u)\n", frame); return false; }
                uint32_t judged = 0, wrong = 0;
                for (uint32_t i = 0; i < RUN_COUNT; ++i) {
                    if (runs[i].judged) { ++judged; }
                    if (!runs[i].judged || !runs[i].ok) { ++wrong; }
                }
                YR_LOG("[lineaffine] frame %u: runs judged %u of %u, wrong %u\n", frame, judged, RUN_COUNT, wrong);
                return wrong == 0;
            }

        private:
            // 장면 색(A 의 연속 좌표 (u, v) — 픽셀 중심 x + 0.5). 직사각형 밖은 투명, 격자선(거리 0.75 px 안)은 어두운 색.
            static void sceneColor(float u, float v, uint8_t* out) {
                if (u < X0 || u > X1 || v < Y0 || v > Y1) { out[0] = out[1] = out[2] = out[3] = 0; return; }
                const float gu = (u - X0) / CELL, gv = (v - Y0) / CELL;
                const float du = std::fabs(gu - std::round(gu)) * CELL, dv = std::fabs(gv - std::round(gv)) * CELL;
                int cx = int(std::floor(gu)), cy = int(std::floor(gv));
                cx = cx > 7 ? 7 : cx;
                cy = cy > 5 ? 5 : cy;
                uint8_t c[3] = { 235, 238, 245 };
                if ((cx + cy) & 1) { c[0] = 200; c[1] = 210; c[2] = 230; }
                if (cx == 1 && cy == 1) { c[0] = 220; c[1] = 50; c[2] = 50; }
                if (cx == 6 && cy == 4) { c[0] = 40; c[1] = 170; c[2] = 80; }
                if (du < 0.75f || dv < 0.75f) { c[0] = 30; c[1] = 30; c[2] = 50; }
                out[0] = c[0]; out[1] = c[1]; out[2] = c[2]; out[3] = 255;
            }

            // 사이 그림 픽셀 중심 (x, y) 의 정답 uvA(M_t⁻¹).
            static void trueA(float t, float x, float y, float* uv) { uv[0] = x - t * SHEAR * (y - YC); uv[1] = y; }
            static bool insideRect(float u, float v, float slack) { return u >= X0 - slack && u <= X1 + slack && v >= Y0 - slack && v <= Y1 + slack; }

            bool makeRun(uint32_t index) {
                Run& r = runs[index];
                r.self = this;
                r.kind = Kind(index / T_COUNT);
                r.t = TS[index % T_COUNT];
                const char* name = KIND_NAMES[uint32_t(r.kind)];
                if (r.kind == Kind::LINE3 || r.kind == Kind::LINE16) {
                    const float cu[4] = { X0, X1, X1, X0 }, cv[4] = { Y0, Y0, Y1, Y1 };
                    LineFillLine l;
                    l.first = 0;
                    l.count = 4;
                    l.closed = true;
                    for (int j = 0; j < 4; ++j) {
                        LineFillVertex v;
                        v.x = cu[j] + r.t * SHEAR * (cv[j] - YC);
                        v.y = cv[j];
                        v.value[0] = cu[j];
                        v.value[1] = cv[j];
                        v.value[2] = cu[j] + SHEAR * (cv[j] - YC);
                        v.value[3] = cv[j];
                        r.vertices.pushBack(v);
                    }
                    r.lines.pushBack(l);
                    LineFillInput in;
                    in.width = S;
                    in.height = S;
                    in.channels = 4;
                    in.vertices = r.vertices.data();
                    in.vertexCount = uint32_t(r.vertices.size());
                    in.lines = r.lines.data();
                    in.lineCount = uint32_t(r.lines.size());
                    LineFillParams p;
                    p.cycles = r.kind == Kind::LINE3 ? 3 : 16;
                    r.line.reset(new LineFill);
                    if (!r.line->create() || !r.line->setInput(in, p)) {
                        YR_LOG("[lineaffine] %s t %.2f: LineFill (result %u reason %u)\n", name, r.t, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                    return true;
                }
                // SeedFill: 사이 그림 안쪽 한 픽셀 고리(머리말 「시드」).
                const size_t n = size_t(S) * S;
                r.pixels.resize(n * 4, 0.0f);
                r.mask.resize(n, 0.0f);
                for (uint32_t y = 0; y < S; ++y) for (uint32_t x = 0; x < S; ++x) {
                    float uv[2];
                    trueA(r.t, float(x) + 0.5f, float(y) + 0.5f, uv);
                    if (!insideRect(uv[0], uv[1], 0.0f)) { continue; }
                    bool ring = x == 0 || y == 0 || x + 1 == S || y + 1 == S;
                    const int nx[4] = { -1, 1, 0, 0 }, ny[4] = { 0, 0, -1, 1 };
                    for (int k = 0; k < 4 && !ring; ++k) {
                        float q[2];
                        trueA(r.t, float(int(x) + nx[k]) + 0.5f, float(int(y) + ny[k]) + 0.5f, q);
                        ring = !insideRect(q[0], q[1], 0.0f);
                    }
                    if (!ring) { continue; }
                    float* v = &r.pixels[(size_t(y) * S + x) * 4];
                    v[0] = uv[0];
                    v[1] = uv[1];
                    v[2] = uv[0] + SHEAR * (uv[1] - YC);
                    v[3] = uv[1];
                    r.mask[size_t(y) * S + x] = 1.0f;
                    ++r.seeds;
                }
                StorageBufferCreationOptions bo;
                bo.size = uint32_t(n * 16);
                bo.initialData = r.pixels.data();
                r.pixelBuffer = Graphics::createStorageBuffer(bo);
                bo.size = uint32_t(n * 4);
                bo.initialData = r.mask.data();
                r.maskBuffer = Graphics::createStorageBuffer(bo);
                SeedFillMethod method = SeedFillMethod::TOPK_JFA;
                SeedFillParams prm;
                if (r.kind == Kind::GATHER) { method = SeedFillMethod::NEIGHBOR_GATHER; }
                else if (r.kind == Kind::GAUSS) { method = SeedFillMethod::NORMALIZED_CONV; prm.kernel = SeedFillKernel::GAUSSIAN; }
                else if (r.kind == Kind::FL) { method = SeedFillMethod::NORMALIZED_CONV; prm.kernel = SeedFillKernel::FRANKE_LITTLE; }
                else if (r.kind == Kind::PULLPUSH) { method = SeedFillMethod::NORMALIZED_CONV; prm.kernel = SeedFillKernel::PULL_PUSH; }
                SeedFillSource src;
                src.width = S;
                src.height = S;
                src.pixels = &r.pixelBuffer;
                src.mask = &r.maskBuffer;
                r.seed.reset(new SeedFill);
                if (!r.pixelBuffer || !r.maskBuffer || !r.seed->create(method) || !r.seed->setSource(src, prm)) {
                    YR_LOG("[lineaffine] %s t %.2f: SeedFill (result %u reason %u)\n", name, r.t, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                return true;
            }

            // CPU 쌍선형(가장자리 붙음), 원본 픽셀 연속 좌표 (u, v), 0 ~ 255.
            static void sample(const Array<uint8_t>& src, float u, float v, float* out) {
                const float sx = u - 0.5f, sy = v - 0.5f;
                const float fx0 = std::floor(sx), fy0 = std::floor(sy);
                const float fx = sx - fx0, fy = sy - fy0;
                int xs[2] = { int(fx0), int(fx0) + 1 }, ys[2] = { int(fy0), int(fy0) + 1 };
                for (int k = 0; k < 2; ++k) {
                    xs[k] = xs[k] < 0 ? 0 : xs[k] >= int(S) ? int(S) - 1 : xs[k];
                    ys[k] = ys[k] < 0 ? 0 : ys[k] >= int(S) ? int(S) - 1 : ys[k];
                }
                for (int ch = 0; ch < 4; ++ch) {
                    const float t00 = src[(size_t(ys[0]) * S + xs[0]) * 4 + ch], t10 = src[(size_t(ys[0]) * S + xs[1]) * 4 + ch];
                    const float t01 = src[(size_t(ys[1]) * S + xs[0]) * 4 + ch], t11 = src[(size_t(ys[1]) * S + xs[1]) * 4 + ch];
                    const float top = t00 + (t10 - t00) * fx, bottom = t01 + (t11 - t01) * fx;
                    out[ch] = top + (bottom - top) * fy;
                }
            }

            static void onRead(const ReadbackResult& rr, void* user) {
                Run& r = *static_cast<Run*>(user);
                LineAffineBlock& b = *r.self;
                --b.pending;
                const char* name = KIND_NAMES[uint32_t(r.kind)];
                const size_t n = size_t(S) * S;
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    YR_LOG("[lineaffine] %s t %.2f: readback failed (result %u size %zu)\n", name, r.t, unsigned(rr.result), rr.size);
                    return;
                }
                const float* f = static_cast<const float*>(rr.data);
                uint32_t nonFinite = 0, inside = 0, outA = 0, outB = 0, inverted = 0, flat = 0, outside = 0, leak = 0, cells = 0, markerPx = 0, markerSplit = 0;
                double aSum = 0.0, aMax = 0.0, bSum = 0.0, bMax = 0.0, gSum = 0.0, gMax = 0.0;
                for (uint32_t y = 0; y < S; ++y) for (uint32_t x = 0; x < S; ++x) {
                    const size_t p = size_t(y) * S + x;
                    const float* g = f + p * 4;
                    if (!std::isfinite(g[0]) || !std::isfinite(g[1]) || !std::isfinite(g[2]) || !std::isfinite(g[3])) { ++nonFinite; continue; }
                    float uv[2];
                    trueA(r.t, float(x) + 0.5f, float(y) + 0.5f, uv);
                    if (!insideRect(uv[0], uv[1], 0.0f)) {
                        if (insideRect(uv[0], uv[1], 1.0f)) { continue; }   // 테두리 1 px 띠는 (d) 에서 뺌
                        ++outside;
                        float ca[4], cb[4];
                        sample(b.imageA, g[0], g[1], ca);
                        sample(b.imageB, g[2], g[3], cb);
                        if (ca[3] > 0.0f || cb[3] > 0.0f) { ++leak; }
                        continue;
                    }
                    ++inside;
                    // (a) |uvB − T·uvA|
                    const double ex = double(g[2]) - (double(g[0]) + SHEAR * (double(g[1]) - YC)), ey = double(g[3]) - double(g[1]);
                    const double ea = std::sqrt(ex * ex + ey * ey);
                    aSum += ea;
                    aMax = ea > aMax ? ea : aMax;
                    // (b) 휨
                    const double bx = double(g[0]) - uv[0], by = double(g[1]) - uv[1];
                    const double eb = std::sqrt(bx * bx + by * by);
                    bSum += eb;
                    bMax = eb > bMax ? eb : bMax;
                    // (c) 볼록 껍질
                    constexpr float EPS = 1e-3f;
                    if (!insideRect(g[0], g[1], EPS)) { ++outA; }
                    if (!insideRect(g[2] - SHEAR * (g[3] - YC), g[3], EPS)) { ++outB; }
                    // 접힘(오른쪽·아래 이웃도 안쪽일 때)
                    if (x + 1 < S && y + 1 < S) {
                        float ur[2], ud[2];
                        trueA(r.t, float(x) + 1.5f, float(y) + 0.5f, ur);
                        trueA(r.t, float(x) + 0.5f, float(y) + 1.5f, ud);
                        if (insideRect(ur[0], ur[1], 0.0f) && insideRect(ud[0], ud[1], 0.0f)) {
                            const float* gr = g + 4;
                            const float* gd = g + size_t(S) * 4;
                            for (int k = 0; k < 2; ++k) {
                                const float ux = gr[2 * k] - g[2 * k], vx = gr[2 * k + 1] - g[2 * k + 1];
                                const float uy = gd[2 * k] - g[2 * k], vy = gd[2 * k + 1] - g[2 * k + 1];
                                const float det = ux * vy - uy * vx;
                                if (det < -1e-6f) { ++inverted; }
                                else if (det <= 1e-6f) { ++flat; }
                            }
                        }
                    }
                    // 고스팅(읽은 uvA 가 칸 속일 때 — 휨과 섞이지 않게 정답이 아닌 읽은 값으로 가림)
                    const float gu = (g[0] - X0) / CELL, gv = (g[1] - Y0) / CELL;
                    const float du = std::fabs(gu - std::round(gu)) * CELL, dv = std::fabs(gv - std::round(gv)) * CELL;
                    if (du > 2.5f && dv > 2.5f) {
                        float ca[4], cb[4];
                        sample(b.imageA, g[0], g[1], ca);
                        sample(b.imageB, g[2], g[3], cb);
                        float d = 0.0f;
                        for (int ch = 0; ch < 4; ++ch) { const float e = std::fabs(ca[ch] - cb[ch]); d = e > d ? e : d; }
                        ++cells;
                        gSum += d;
                        gMax = d > gMax ? d : gMax;
                        const int cx = int(std::floor(gu)), cy = int(std::floor(gv));
                        if ((cx == 1 && cy == 1) || (cx == 6 && cy == 4)) {
                            ++markerPx;
                            if (d > 8.0f) { ++markerSplit; }
                        }
                    }
                }
                const bool line = r.kind == Kind::LINE3 || r.kind == Kind::LINE16;
                bool ok = nonFinite == 0;
                if (r.kind != Kind::LINE3) { ok = ok && aMax < 0.01 && outA == 0 && outB == 0; }
                if (r.kind == Kind::LINE16) { ok = ok && bMax < 0.05; }
                r.judged = true;
                r.ok = ok;
                YR_LOG("[lineaffine] %-8s t %.2f %s %5u | (a) mean %.3g max %.3g | (b) mean %.3g max %.3g folds inv %u flat %u | (c) A %u B %u of %u | (d) leak %u of %u | ghost mean %.3g max %.3g marker %u/%u | nonfinite %u %s\n",
                       KIND_NAMES[uint32_t(r.kind)], r.t, line ? "cycles" : "seeds ", line ? (r.kind == Kind::LINE3 ? 3u : 16u) : r.seeds,
                       aSum / double(inside ? inside : 1), aMax, bSum / double(inside ? inside : 1), bMax, inverted, flat, outA, outB, inside,
                       leak, outside, gSum / double(cells ? cells : 1), gMax, markerSplit, markerPx, nonFinite,
                       r.kind == Kind::LINE3 ? (ok ? "ok (record only)" : "WRONG") : ok ? "ok" : "WRONG");
            }

            PassGraph* target = nullptr;
            Array<Run> runs;
            Array<uint8_t> imageA, imageB;
            uint32_t pending = 0;
            bool requested = false, skipped = false;
        };
    }

    GpuTestBlock* createLineAffineBlock() { return new LineAffineBlock; }
}
