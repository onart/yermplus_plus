// linewarp 블록(SI-H4): 선 채우기 장으로 두 원본을 비틀어 섞기(LineWarpBlend, yr_line_warp_blend.h)를 CPU 표본과 견줍니다. 찍는 패스는 비움 —
// 판정은 장 버퍼 읽기 + 출력 색 타깃 복사 읽기.
//   원본  A 80×64·B 72×90 RGBA8_UNORM(픽셀마다 다른 값 — 쌍선형이 드러나게).
//   장    LineFill(4 채널 = uA, vA, uB, vB, 사이클 16)이 경우의 선에서 채움. 판정은 GPU 가 실제로 쓴 장(읽어 옴)으로 CPU 표본을 셈 — 채우기 오차는
//         linefill 블록 몫이고 여기는 비틀기·섞기만 봅니다.
//   경우  affine64x48(테두리 사각형, 값 = 아핀 둘, t 0, UNORM), key96x80(테두리 + 안의 원 — 원본마다 다른 원·타원으로, t 0.5, UNORM),
//         key_srgb(같은 장면 t 0.25, 출력 RGBA8_SRGB), odd75x53_f16(크기 홀수, t 1, RGBA16_FLOAT), mirror64x48(B 를 좌우로 뒤집음 — 접힘, t 0.5).
//   검사(틀리면 실패)  출력 = mix(A(uvA), B(uvB), t)(CPU 쌍선형 + 가장자리 붙음)의 성분 최대 차 ≤ 문턱(UNORM·f16 2.5/255, sRGB 는 선형으로 풀어
//                      4/255 — 하드웨어 쌍선형 무게의 고정소수 + 출력 양자화), 접힘(lineWarpCountFolds): affine 은 A·B 모두 픽셀의 1 % 이하,
//                      mirror 는 A 1 % 이하·B 50 % 이상(나머지 경우는 로그만).
// 프레임 1 부터 매 프레임 같은 입력으로 돎. 프레임 2 의 update 에서 색 복사를 걸고, 프레임 3 의 update 에서 읽기를 요청 — 찍을 프레임 4 이상(--frames 4).
// GfxFeature::COMPUTE·STORAGE_BUFFER 가 없는 백엔드(GLES 3.0·WebGL2)는 create 가 false 인지 보고 skipped 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/scene/yr_line_fill_gpu.h"
#include "../../src/scene/yr_line_warp_blend.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        enum class Scene : uint8_t { AFFINE, KEY, MIRROR };
        enum class FoldExpect : uint8_t { LOG, NONE, MIRROR_B };

        struct Case {
            const char* name;
            uint32_t width, height;
            Scene scene;
            float t;
            TextureFormat format;
            FoldExpect folds;
        };

        constexpr Case CASES[] = {
            { "affine64x48", 64, 48, Scene::AFFINE, 0.0f, TextureFormat::RGBA8_UNORM, FoldExpect::NONE },
            { "key96x80", 96, 80, Scene::KEY, 0.5f, TextureFormat::RGBA8_UNORM, FoldExpect::LOG },
            { "key_srgb", 96, 80, Scene::KEY, 0.25f, TextureFormat::RGBA8_SRGB, FoldExpect::LOG },
            { "odd75x53_f16", 75, 53, Scene::KEY, 1.0f, TextureFormat::RGBA16_FLOAT, FoldExpect::LOG },
            { "mirror64x48", 64, 48, Scene::MIRROR, 0.5f, TextureFormat::RGBA8_UNORM, FoldExpect::MIRROR_B },
        };
        constexpr uint32_t CASE_COUNT = sizeof(CASES) / sizeof(CASES[0]);
        constexpr uint32_t AW = 80, AH = 64, BW = 72, BH = 90;

        class LineWarpBlock final : public GpuTestBlock {
            struct Run {
                LineWarpBlock* self = nullptr;
                uint32_t index = 0;
                Array<LineFillVertex> vertices;
                Array<LineFillLine> lines;
                UniquePtr<LineFill> fill;
                UniquePtr<LineWarpBlend> warp;
                CopyTarget copy;
                Array<float> field;    // 읽어 온 장(픽셀당 4)
                Array<float> color;    // 읽어 온 출력(픽셀당 4, 부호화 그대로 0 ~ 1 — sRGB 는 부호화된 값)
                bool fieldRead = false, colorRead = false;
            };

        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            ~LineWarpBlock() override {
                if (target) { for (uint32_t i = 0; i < CASE_COUNT; ++i) { target->setPredecessor(int(i), nullptr); } }
            }

            bool setup(PassGraph& t) override {
                target = &t;
                if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    LineWarpBlend probe;
                    const bool refused = !Graphics::supports(GfxFeature::STORAGE_BUFFER) ? !probe.create() : true;
                    YR_LOG("[linewarp] no COMPUTE/STORAGE_BUFFER: create %s\n", refused ? "refused" : "MADE");
                    GpuTest::skipped("COMPUTE");
                    skipped = true;
                    return refused;
                }
                // 원본(머리말 「원본」).
                sourceA = Array<uint8_t>(size_t(AW) * AH * 4);
                for (uint32_t y = 0; y < AH; ++y) for (uint32_t x = 0; x < AW; ++x) {
                    uint8_t* p = &sourceA[(size_t(y) * AW + x) * 4];
                    p[0] = uint8_t((x * 29 + y * 7) & 255u);
                    p[1] = uint8_t((x * 5 + y * 31) & 255u);
                    p[2] = uint8_t((((x >> 2) + (y >> 2)) & 1u) ? 230 : 30);
                    p[3] = 255;
                }
                sourceB = Array<uint8_t>(size_t(BW) * BH * 4);
                for (uint32_t y = 0; y < BH; ++y) for (uint32_t x = 0; x < BW; ++x) {
                    uint8_t* p = &sourceB[(size_t(y) * BW + x) * 4];
                    p[0] = uint8_t((y * 23 + x * 3) & 255u);
                    p[1] = uint8_t((x * x + y) & 255u);
                    p[2] = uint8_t((x * y) & 255u);
                    p[3] = 200;
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = AW;
                to.height = AH;
                to.data = sourceA.data();
                textureA = Graphics::createTexture(to);
                to.width = BW;
                to.height = BH;
                to.data = sourceB.data();
                textureB = Graphics::createTexture(to);
                if (!textureA || !textureB) { YR_LOG("[linewarp] source textures (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                runs.resize(CASE_COUNT);
                for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                    if (!makeRun(i)) { return false; }
                    target->setPredecessor(int(i), runs[i].warp.get());
                }
                YR_LOG("[linewarp] %u cases\n", CASE_COUNT);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == 2) {
                    for (uint32_t i = 0; i < CASE_COUNT; ++i) { runs[i].warp->passNode()->copyColorAfter(0, runs[i].copy); }
                }
                if (frame != 3) { return; }
                for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                    Run& r = runs[i];
                    pending += 2;
                    Graphics::readback(r.fill->output(), 0, uint64_t(CASES[i].width) * CASES[i].height * 16, onField, &r);
                    Graphics::readback(r.copy, onColor, &r);
                }
                requested = true;
            }

            bool busy() const override { return pending > 0; }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (skipped) { return true; }
                if (!requested) { YR_LOG("[linewarp] capture frame must be 4 or later (got %u)\n", frame); return false; }
                uint32_t wrong = 0, judged = 0;
                for (uint32_t i = 0; i < CASE_COUNT; ++i) {
                    Run& r = runs[i];
                    if (!r.fieldRead || !r.colorRead) { ++wrong; continue; }
                    ++judged;
                    if (!judge(r)) { ++wrong; }
                }
                YR_LOG("[linewarp] frame %u: cases judged %u of %u, wrong %u\n", frame, judged, CASE_COUNT, wrong);
                return wrong == 0;
            }

        private:
            static void addLine(Run& r, const float (*pts)[6], uint32_t count, bool closed) {
                LineFillLine line;
                line.first = uint32_t(r.vertices.size());
                line.count = count;
                line.closed = closed;
                for (uint32_t j = 0; j < count; ++j) {
                    LineFillVertex v;
                    v.x = pts[j][0];
                    v.y = pts[j][1];
                    for (int k = 0; k < 4; ++k) { v.value[k] = pts[j][2 + k]; }
                    r.vertices.pushBack(v);
                }
                r.lines.pushBack(line);
            }

            bool makeRun(uint32_t index) {
                const Case& c = CASES[index];
                Run& r = runs[index];
                r.self = this;
                r.index = index;
                const float W = float(c.width), H = float(c.height);
                // 테두리 사각형(픽셀 0 과 1 사이 — 변을 자름).
                const float bx[4] = { 1.0f, W - 1.0f, W - 1.0f, 1.0f };
                const float by[4] = { 1.0f, 1.0f, H - 1.0f, H - 1.0f };
                float border[4][6];
                for (int j = 0; j < 4; ++j) {
                    const float x = bx[j], y = by[j];
                    border[j][0] = x;
                    border[j][1] = y;
                    if (c.scene == Scene::KEY) {
                        border[j][2] = x * float(AW) / W;
                        border[j][3] = y * float(AH) / H;
                        border[j][4] = x * float(BW) / W;
                        border[j][5] = y * float(BH) / H;
                    }
                    else {
                        border[j][2] = 0.2f + x * (float(AW) / W) * 0.9f;
                        border[j][3] = 0.5f + y * (float(AH) / H) * 0.9f;
                        border[j][4] = c.scene == Scene::MIRROR ? 70.0f - x : 3.0f + 0.8f * x + 0.2f * y;
                        border[j][5] = c.scene == Scene::MIRROR ? 2.0f + 1.5f * y : 2.0f + 0.1f * x + 1.5f * y;
                    }
                }
                addLine(r, border, 4, true);
                if (c.scene == Scene::KEY) {
                    // 안의 원: 출력의 원 → A 의 다른 원·B 의 기운 타원 위 같은 각(+0.3).
                    constexpr uint32_t N = 48;
                    float circle[N][6];
                    const float rr = 0.25f * (W < H ? W : H);
                    const float ra = 0.2f * float(AW < AH ? AW : AH);
                    for (uint32_t j = 0; j < N; ++j) {
                        const float a = 6.2831853f * float(j) / float(N);
                        circle[j][0] = 0.45f * W + rr * std::cos(a);
                        circle[j][1] = 0.5f * H + rr * std::sin(a);
                        circle[j][2] = 0.55f * float(AW) + ra * std::cos(a);
                        circle[j][3] = 0.45f * float(AH) + ra * std::sin(a);
                        circle[j][4] = 0.4f * float(BW) + 0.2f * float(BW) * std::cos(a + 0.3f);
                        circle[j][5] = 0.55f * float(BH) + 0.15f * float(BH) * std::sin(a + 0.3f);
                    }
                    addLine(r, circle, N, true);
                }
                LineFillInput in;
                in.width = c.width;
                in.height = c.height;
                in.channels = 4;
                in.vertices = r.vertices.data();
                in.vertexCount = uint32_t(r.vertices.size());
                in.lines = r.lines.data();
                in.lineCount = uint32_t(r.lines.size());
                LineFillParams params;
                params.cycles = 16;
                r.fill.reset(new LineFill);
                if (!r.fill->create() || !r.fill->setInput(in, params)) {
                    YR_LOG("[linewarp] %s: LineFill (result %u reason %u)\n", c.name, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                r.warp.reset(new LineWarpBlend);
                LineWarpBlendInput wi;
                wi.field = r.fill->output();
                wi.width = c.width;
                wi.height = c.height;
                wi.a = textureA;
                wi.b = textureB;
                wi.format = c.format;
                if (!r.warp->create() || !r.warp->setInput(wi)) {
                    YR_LOG("[linewarp] %s: LineWarpBlend (result %u reason %u)\n", c.name, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                r.warp->setBlend(c.t);
                r.warp->setPredecessor(0, r.fill.get());
                r.copy = Graphics::createColorCopyTarget(r.warp->renderPass(), 0, CopyTargetKind::BUFFER);
                if (!r.copy) { YR_LOG("[linewarp] %s: copy target (result %u)\n", c.name, unsigned(Graphics::lastResult())); return false; }
                return true;
            }

            // CPU 쌍선형(가장자리 붙음), 원본 픽셀 연속 좌표 (u, v), 0 ~ 1.
            static void sample(const Array<uint8_t>& src, uint32_t w, uint32_t h, float u, float v, float* out) {
                const float sx = u - 0.5f, sy = v - 0.5f;
                const float fx0 = std::floor(sx), fy0 = std::floor(sy);
                const float fx = sx - fx0, fy = sy - fy0;
                const int x0 = int(fx0), y0 = int(fy0);
                int xs[2] = { x0, x0 + 1 }, ys[2] = { y0, y0 + 1 };
                for (int k = 0; k < 2; ++k) {
                    xs[k] = xs[k] < 0 ? 0 : xs[k] >= int(w) ? int(w) - 1 : xs[k];
                    ys[k] = ys[k] < 0 ? 0 : ys[k] >= int(h) ? int(h) - 1 : ys[k];
                }
                for (int ch = 0; ch < 4; ++ch) {
                    const float t00 = src[(size_t(ys[0]) * w + xs[0]) * 4 + ch], t10 = src[(size_t(ys[0]) * w + xs[1]) * 4 + ch];
                    const float t01 = src[(size_t(ys[1]) * w + xs[0]) * 4 + ch], t11 = src[(size_t(ys[1]) * w + xs[1]) * 4 + ch];
                    const float top = t00 + (t10 - t00) * fx, bottom = t01 + (t11 - t01) * fx;
                    out[ch] = (top + (bottom - top) * fy) / 255.0f;
                }
            }

            static float srgbDecode(float e) { return e <= 0.04045f ? e / 12.92f : std::pow((e + 0.055f) / 1.055f, 2.4f); }

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            bool judge(Run& r) {
                const Case& c = CASES[r.index];
                const bool srgb = c.format == TextureFormat::RGBA8_SRGB;
                const float limit = (srgb ? 4.0f : 2.5f) / 255.0f;
                const size_t n = size_t(c.width) * c.height;
                uint32_t nonFinite = 0;
                float errMax = 0.0f;
                double errSum = 0.0;
                size_t worst = 0;
                for (size_t p = 0; p < n; ++p) {
                    const float* f = &r.field[p * 4];
                    if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2]) || !std::isfinite(f[3])) { ++nonFinite; continue; }
                    float a[4], b[4];
                    sample(sourceA, AW, AH, f[0], f[1], a);
                    sample(sourceB, BW, BH, f[2], f[3], b);
                    float pe = 0.0f;
                    for (int ch = 0; ch < 4; ++ch) {
                        const float want = a[ch] + (b[ch] - a[ch]) * c.t;
                        float got = r.color[p * 4 + ch];
                        if (srgb && ch < 3) { got = srgbDecode(got); }
                        const float d = std::fabs(got - want);
                        pe = d > pe ? d : pe;
                    }
                    if (pe > errMax) { errMax = pe; worst = p; }
                    errSum += pe;
                }
                const char* dumpDir = std::getenv("YR_LINEWARP_DUMP");   // 진단: 출력·장을 <dir>/<경우>.bin 으로(너비·높이 uint32, 색 float 4, 장 float 4)
                if (dumpDir) {
                    char path[512];
                    std::snprintf(path, sizeof(path), "%s/%s.bin", dumpDir, c.name);
                    FILE* fp = std::fopen(path, "wb");
                    if (fp) {
                        const uint32_t wh[2] = { c.width, c.height };
                        std::fwrite(wh, 4, 2, fp);
                        std::fwrite(r.color.data(), 16, n, fp);
                        std::fwrite(r.field.data(), 16, n, fp);
                        std::fclose(fp);
                    }
                    if (r.index == 0) {
                        std::snprintf(path, sizeof(path), "%s/sources.bin", dumpDir);
                        fp = std::fopen(path, "wb");
                        if (fp) {
                            std::fwrite(sourceA.data(), 1, sourceA.size(), fp);
                            std::fwrite(sourceB.data(), 1, sourceB.size(), fp);
                            std::fclose(fp);
                        }
                    }
                }
                uint32_t foldsA = 0, foldsB = 0;
                lineWarpCountFolds(r.field.data(), c.width, c.height, &foldsA, &foldsB);
                const uint32_t onePercent = uint32_t(n / 100), half = uint32_t(n / 2);
                bool foldsOk = true;
                if (c.folds == FoldExpect::NONE) { foldsOk = foldsA <= onePercent && foldsB <= onePercent; }
                else if (c.folds == FoldExpect::MIRROR_B) { foldsOk = foldsA <= onePercent && foldsB >= half; }
                const bool ok = nonFinite == 0 && errMax <= limit && foldsOk;
                YR_LOG("[linewarp] %-13s %3ux%-3u t %.2f fmt %u | err mean %.3g max %.3g (x255 %.2f) at (%zu, %zu) limit x255 %.1f | folds A %u B %u of %zu%s | nonfinite %u %s\n",
                       c.name, c.width, c.height, c.t, unsigned(c.format), errSum / double(n), errMax, errMax * 255.0f, worst % c.width, worst / c.width, limit * 255.0f,
                       foldsA, foldsB, n, c.folds == FoldExpect::LOG ? "" : foldsOk ? " (ok)" : " (WRONG)", nonFinite, ok ? "ok" : "WRONG");
                return ok;
            }

            static void onField(const ReadbackResult& rr, void* user) {
                Run& r = *static_cast<Run*>(user);
                --r.self->pending;
                const Case& c = CASES[r.index];
                const size_t n = size_t(c.width) * c.height;
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    YR_LOG("[linewarp] %s: field readback failed (result %u size %zu)\n", c.name, unsigned(rr.result), rr.size);
                    return;
                }
                r.field = Array<float>(n * 4);
                std::memcpy(r.field.data(), rr.data, n * 16);
                r.fieldRead = true;
            }

            static void onColor(const ReadbackResult& rr, void* user) {
                Run& r = *static_cast<Run*>(user);
                --r.self->pending;
                const Case& c = CASES[r.index];
                if (rr.result != GfxResult::OK || !rr.data || rr.width != c.width || rr.height != c.height || rr.format != c.format) {
                    YR_LOG("[linewarp] %s: color readback failed (result %u %ux%u format %u)\n", c.name, unsigned(rr.result), rr.width, rr.height, unsigned(rr.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(rr.data);
                r.color = Array<float>(size_t(c.width) * c.height * 4);
                const bool f16 = c.format == TextureFormat::RGBA16_FLOAT;
                for (uint32_t y = 0; y < c.height; ++y) for (uint32_t x = 0; x < c.width; ++x) for (int ch = 0; ch < 4; ++ch) {
                    const uint8_t* q = p + size_t(y) * rr.rowBytes + size_t(x) * (f16 ? 8 : 4) + ch * (f16 ? 2 : 1);
                    r.color[(size_t(y) * c.width + x) * 4 + ch] = f16 ? half(q) : float(*q) / 255.0f;
                }
                r.colorRead = true;
            }

            PassGraph* target = nullptr;
            Array<Run> runs;
            Array<uint8_t> sourceA, sourceB;
            Texture textureA, textureB;
            uint32_t pending = 0;
            bool requested = false, skipped = false;
        };
    }

    GpuTestBlock* createLineWarpBlock() { return new LineWarpBlock; }
}
