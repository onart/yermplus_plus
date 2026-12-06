// probegi 블록(spec-09b RT3b~d): 프로브 GI 의 HW ray query 추적. RAY_QUERY 가 없는 백엔드는 건너뜁니다(setAccel 의 거절은 디버그 알림이라
// 블록에서 부르지 않음). 찍는 프레임 10 은 표면(RT3b, 부피 끔), 32 는 부피 클립맵(RT3c) — 둘 다 보려면 --frames 10,32.
//   장면  "바닥" F = 평면 z = 0(법선 −Z, 카메라 쪽, 알베도 1), "천장" W = 평면 y = 2(법선 −Y, x ∈ [−20, 20], z ∈ [−20, 0], 알베도 1),
//         가림판 B = 평면 y = −5(x ∈ [−20, 0], z ∈ [−20, 0], 알베도 0). 방향광은 +Y 로 나아가(세기 2) W 의 아랫면을 비추고, B 가 x ≤ 0 쪽 W 에
//         그림자를 드리웁니다(맞은 점의 그림자 광선). 반구 환경광은 위·아래 같은 c = 0.2. 정사영 카메라((0, 0, −5), +Z, 높이 3)는 F 만 봅니다
//         (W·B 는 보기 밖·옆면). F 에는 직접광이 없고(법선 ⟂ 빛) F 자신의 맞은 점 radiance 도 0 이라, F 픽셀의 출력 = F 위 프로브의 E(−Z) / π.
//   기준  CPU 가 F 위 점에서 −Z 반구를 코사인 가중 층별 표본(200²)으로 적분: W 에 맞으면 x > 0 이면 I / π(그림자 없음) 아니면 0, B 에 맞으면 0,
//         빗나가면 c. 표본 점 15 곳(x = ±0.4·±1.2·2.0 쪽 피함, y = −1, 0, 1)에서 3×3 픽셀 평균을 상대 8 % + 0.01 로 비교하고, 그림자 쪽(x < 0)이
//         빛 쪽보다 어두운지 봅니다. 결과는 W 의 기하 법선(기하 풀)·그림자 광선·환경광 빗나감·히스테리시스 수렴·재투영(정지 카메라)을 함께 봅니다.
//   gfx   기하 풀(SceneGeometryAccess::POOL, ComputePass::copyMesh): 3 프레임에 풀을 읽어 메시 셋(추가 차례, 16 바이트 정렬)의 정점·인덱스
//         바이트와 같은지 봅니다.
//   요청  5 프레임에 덧예산 요청 하나(결과는 같은 허용 안). 실패 길은 디버그 알림이라 보지 않습니다.
//   부피  (11 프레임부터) 대표 알베도를 모두 0, W 의 대표 방출을 1 로 바꿔 튕김이 없는 방출 장면으로 두고(맞은 점 radiance = 방출, 빗나감 = c),
//         부피 갱신을 켭니다(모든 칸·칸당 광선 256·히스테리시스 0.5, 클립맵 칸 16). 섞기 문턱을 아주 크게 해 F 픽셀 = 부피 값 E(−Z) / π 입니다.
//         31 프레임에 카메라를 +X 로 1.5 옮기고(계단 0·1·2 가 칸 단위로 옮김) 갱신을 칸 하나로 줄여, 32 프레임의 값은 고리 주소로 남은 칸 값입니다.
//         기준 = CPU 가 칸 가운데마다 구면 층별 표본(80²)으로 a0 = π 평균 L·a1 = 2π 평균 Lω 를 셈 → 읽는 쪽과 같은 계단 고르기·삼선형 →
//         E = max(0, a0 + a1·n). 같은 점(카메라 밖은 뺌)을 상대 2 % + 0.003 으로 비교합니다(장이 매끈해 표면보다 좁힘).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_scene.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        // 시험 손잡이 YR_PREPASS=surface(spec-09c RT4a): 깊이 선행을 표면 판(depthSurfacePrepass, RGBA16_FLOAT — 법선 맵 적용 법선)으로.
        const bool SURFACE_PREPASS = std::getenv("YR_PREPASS") && std::strcmp(std::getenv("YR_PREPASS"), "surface") == 0;
        constexpr float AMBIENT = 0.2f, LIGHT = 2.0f, PI_F = 3.14159265358979f;
        constexpr float ORTHO_HEIGHT = 3.0f;
        constexpr uint32_t POOL_FRAME = 3, FOCUS_FRAME = 5;
        constexpr uint32_t SURFACE_FRAME = 10, VOLUME_START = 11, MOVE_FRAME = 31, VOLUME_FRAME = 32;
        constexpr uint32_t CELLS = 16;
        constexpr float EMIT = 1.0f, MOVE_X = 1.5f;

        struct LitVtx { float pos[3]; float normal[3]; float uv[2]; float tangent[4]; };

        class ProbeGIBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~ProbeGIBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (preNode) { view.removeTarget(preNode.get()); }
                if (mainNode) { view.removeTarget(mainNode.get()); }
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
                stage.unload();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64) { YR_LOG("[probegi] size must be at least 64x64\n"); return false; }
                ProbeGIOptions po;
                po.clipmapCells = CELLS;
                if (!probe.create(po)) {
                    skipped = true;
                    YR_LOG("[probegi] ProbeGI::create failed (result %u reason %u) — skipped\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    if (!Graphics::supports(GfxFeature::COMPUTE)) { GpuTest::skipped("COMPUTE"); }
                    if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }
                    return !Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D) || !Graphics::supports(GfxFeature::COMPUTE);
                }
                accel.setGeometryAccess(SceneGeometryAccess::POOL);
                if (!Graphics::supports(GfxFeature::RAY_QUERY)) {
                    skipped = true;
                    YR_LOG("[probegi] no RAY_QUERY — skipped\n");
                    GpuTest::skipped("RAY_QUERY");
                    return true;
                }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::PROBES, SURFACE_PREPASS ? BitFlags<LitExtraKind>(LitExtraKind::SURFACE_PREPASS) : BitFlags<LitExtraKind>{})) {
                    YR_LOG("[probegi] LitPipeline PROBES (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (!buildScene() || !buildPasses(node)) { return false; }
                ProbeGIBudget b;
                b.updateFraction = 1.0f;   // 기본 10 프레임 안에 수렴(0.5^9)
                b.hysteresis = 0.5f;
                b.volumeUpdateFraction = 0.0f;   // 표면 단계는 부피를 끔(클립맵 0 — 기준이 한 번 튕김)
                if (!probe.setBudget(b)) { YR_LOG("[probegi] setBudget\n"); return false; }
                node.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == POOL_FRAME && accel.geometryPool()) {
                    poolPending = true;
                    Graphics::readback(accel.geometryPool(), 0, 0, onPool, this);
                }
                if (frame == VOLUME_START) {   // 방출 장면 + 부피 켬(머리말 "부피")
                    for (uint32_t k = 0; k < 3; ++k) { items[k]->setRepresentativeColor(vec3(0, 0, 0), k == 1 ? vec3(EMIT, EMIT, EMIT) : vec3(0, 0, 0)); }
                    ProbeGIBudget b = probe.getBudget();
                    b.volumeUpdateFraction = 1.0f;
                    b.volumeRaysPerCell = 256;
                    b.volumeHysteresis = 0.5f;
                    b.blendThreshold = 1.0e6f;
                    volumeOk = probe.setBudget(b);
                }
                if (frame == MOVE_FRAME) {
                    camT->setLocalPosition(vec3(MOVE_X, 0, -5.0f));
                    ProbeGIBudget b = probe.getBudget();
                    b.volumeUpdateFraction = 1.0e-6f;   // 칸 하나(새로 든 칸이 먼저) — 남은 칸은 고리 주소로 그대로
                    volumeOk = volumeOk && probe.setBudget(b);
                }
                if (frame == FOCUS_FRAME) {
                    ProbeFocusRequest r;
                    r.shape = ProbeFocusShape::SPHERE;
                    r.a = vec3(0.5f, 0.5f, 0.0f);
                    r.radius = 1.0f;
                    r.frames = 5;
                    r.extraRays = 64 * 16;
                    focusOk = probe.requestFocus(r) && probe.focusCount() == 1;
                }
            }

            bool busy() const override { return poolPending; }
            bool passed() const override { return poolOk; }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push = int32_t(W);   // 왼쪽 절반 = 전체(두 텍스처가 같음)
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (frame != SURFACE_FRAME && frame != VOLUME_FRAME) {
                    YR_LOG("[probegi] frame %u: nothing to check (surface %u, volume %u)\n", frame, SURFACE_FRAME, VOLUME_FRAME);
                    return true;
                }
                const bool volume = frame == VOLUME_FRAME;
                const float camX = volume ? MOVE_X : 0.0f;
                if (r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[probegi] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                const float aspect = float(W) / float(H);
                const float xs[5] = { -1.2f, -0.4f, 0.4f, 1.2f, 2.0f }, ys[3] = { -1.0f, 0.0f, 1.0f };
                bool ok = true;
                float shadowSum = 0.0f, litSum = 0.0f;
                for (float wy : ys) {
                    for (float wx : xs) {
                        if (std::abs(wx - camX) > 0.5f * ORTHO_HEIGHT * aspect - 0.2f) { continue; }
                        // 월드 → 픽셀(정사영, 카메라 +Z 를 봄, 화면 오른쪽 = +X·위 = +Y)
                        const float u = 0.5f + (wx - camX) / (ORTHO_HEIGHT * aspect), v = 0.5f - wy / ORTHO_HEIGHT;
                        const uint32_t px = uint32_t(u * float(W)), py = uint32_t(v * float(H));
                        float got = 0.0f;
                        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { got += value(px + dx, py + dy, 1); }
                        got /= 9.0f;
                        const float want = volume ? expectedVolume(wx, wy, camX) : expected(wx, wy);
                        const float tol = volume ? 0.003f + 0.02f * want : 0.01f + 0.08f * want;   // 부피는 매끈한 장(옮김·주소 잘못을 잡게 좁힘)
                        const bool good = std::abs(got - want) <= tol;
                        const float mirrored = volume ? expectedVolume(-wx, wy, camX) : expected(-wx, wy);
                        YR_LOG("[probegi] frame %u world (%.1f, %.1f) pixel (%u, %u): got %.4f want %.4f (mirrored x %.4f)%s\n", frame, double(wx), double(wy),
                               px, py, double(got), double(want), double(mirrored), good ? "" : "  <-- over");
                        ok = ok && good;
                        (wx < 0 ? shadowSum : litSum) += got;
                    }
                }
                if (volume) {
                    YR_LOG("[probegi] frame %u: volume clipmap %s, budget %s\n", frame, ok ? "ok" : "WRONG", volumeOk ? "ok" : "WRONG");
                    return ok && volumeOk;
                }
                const bool contrast = shadowSum < litSum;
                YR_LOG("[probegi] frame %u: shadow side %.4f < lit side %.4f %s, focus request %s, pool %s\n", frame, double(shadowSum), double(litSum),
                       contrast ? "ok" : "WRONG", focusOk ? "ok" : "WRONG", poolOk ? "ok" : "WRONG");
                return ok && contrast && focusOk && poolOk;
            }

        private:
            /// F 위 점 (x, y, 0) 의 E(−Z) / π(머리말 "기준").
            static float expected(float x, float y) {
                constexpr int M = 200;
                double sum = 0.0;
                for (int i = 0; i < M; ++i) {
                    for (int j = 0; j < M; ++j) {
                        const double u1 = (i + 0.5) / M, u2 = (j + 0.5) / M;
                        const double r = std::sqrt(u1), phi = 2.0 * 3.141592653589793 * u2;
                        const double dx = r * std::cos(phi), dy = r * std::sin(phi), dz = -std::sqrt(1.0 - u1);
                        double L = AMBIENT;
                        if (dy > 0.0) {   // W(y = 2)
                            const double t = (2.0 - y) / dy, hx = x + t * dx, hz = t * dz;
                            if (hx >= -20.0 && hx <= 20.0 && hz >= -20.0 && hz <= 0.0) { L = hx > 0.0 ? LIGHT / 3.141592653589793 : 0.0; }
                        }
                        else if (dy < 0.0) {   // B(y = −5)
                            const double t = (-5.0 - y) / dy, hx = x + t * dx, hz = t * dz;
                            if (hx >= -20.0 && hx <= 0.0 && hz >= -20.0 && hz <= 0.0) { L = 0.0; }
                        }
                        sum += L;
                    }
                }
                return float(sum / (double(M) * M));   // 코사인 가중 표본: E = π × 평균, 출력 = E / π
            }

            /// 칸 가운데 p 의 부피 계수(머리말 "부피" — 방출 장면): 채널이 같으므로 (a0, a1) 하나.
            static void cellCoefficients(const double p[3], double out[4]) {
                constexpr int M = 80;
                double sum[4] = { 0, 0, 0, 0 };
                for (int i = 0; i < M; ++i) {
                    for (int j = 0; j < M; ++j) {
                        const double z = 1.0 - 2.0 * (i + 0.5) / M, phi = 2.0 * 3.141592653589793 * (j + 0.5) / M;
                        const double r = std::sqrt(yr::max(0.0, 1.0 - z * z));
                        const double d[3] = { r * std::cos(phi), r * std::sin(phi), z };
                        double best = 1e30, L = AMBIENT;
                        // F(z = 0, x·y ∈ [−20, 20]) · W(y = 2, x ∈ [−20, 20], z ∈ [−20, 0]) · B(y = −5, x ∈ [−20, 0], z ∈ [−20, 0])
                        if (d[2] != 0.0) {
                            const double t = -p[2] / d[2], hx = p[0] + t * d[0], hy = p[1] + t * d[1];
                            if (t > 0.0 && t < best && std::abs(hx) <= 20.0 && std::abs(hy) <= 20.0) { best = t; L = 0.0; }
                        }
                        if (d[1] != 0.0) {
                            double t = (2.0 - p[1]) / d[1], hx = p[0] + t * d[0], hz = p[2] + t * d[2];
                            if (t > 0.0 && t < best && std::abs(hx) <= 20.0 && hz >= -20.0 && hz <= 0.0) { best = t; L = EMIT; }
                            t = (-5.0 - p[1]) / d[1];
                            hx = p[0] + t * d[0];
                            hz = p[2] + t * d[2];
                            if (t > 0.0 && t < best && hx >= -20.0 && hx <= 0.0 && hz >= -20.0 && hz <= 0.0) { best = t; L = 0.0; }
                        }
                        sum[0] += L;
                        for (int k = 0; k < 3; ++k) { sum[k + 1] += L * d[k]; }
                    }
                }
                const double count = double(M) * M;
                out[0] = 3.141592653589793 * sum[0] / count;
                for (int k = 0; k < 3; ++k) { out[k + 1] = 2.0 * 3.141592653589793 * sum[k + 1] / count; }
            }

            /// F 위 점 (x, y, 0) 의 부피 E(−Z) / π(카메라 x = camX): 읽는 쪽(probe_sample.glsl)과 같은 계단 고르기·삼선형.
            static float expectedVolume(float x, float y, float camX) {
                const double X[3] = { x, y, 0.0 }, cam[3] = { camX, 0.0, -5.0 };
                ProbeGIOptions o;
                double size = o.clipmapFirstCell;
                int level = int(o.clipmapLevels) - 1;
                double chosen = size * std::ldexp(1.0, level);
                for (int l = 0; l < int(o.clipmapLevels); ++l, size *= 2.0) {
                    double far = 0.0;
                    for (int k = 0; k < 3; ++k) { far = yr::max(far, std::abs(X[k] - std::round(cam[k] / size) * size)); }
                    if (far <= (CELLS * 0.5 - 1.0) * size) { level = l; chosen = size; break; }
                }
                (void)level;
                double base[3], frac[3];
                for (int k = 0; k < 3; ++k) {
                    const double u = X[k] / chosen - 0.5;
                    base[k] = std::floor(u);
                    frac[k] = u - base[k];
                }
                double a[4] = { 0, 0, 0, 0 };
                for (int c = 0; c < 8; ++c) {
                    double w = 1.0, p[3];
                    for (int k = 0; k < 3; ++k) {
                        const int bit = (c >> k) & 1;
                        w *= bit ? frac[k] : 1.0 - frac[k];
                        p[k] = (base[k] + bit + 0.5) * chosen;
                    }
                    if (w == 0.0) { continue; }
                    double co[4];
                    cellCoefficients(p, co);
                    for (int k = 0; k < 4; ++k) { a[k] += w * co[k]; }
                }
                const double e = yr::max(0.0, a[0] - a[3]);   // n = −Z
                return float(e / 3.141592653589793);
            }

            static void onPool(const ReadbackResult& r, void* user) {
                auto* self = static_cast<ProbeGIBlock*>(user);
                self->poolPending = false;
                if (r.result != GfxResult::OK || !r.data) {
                    YR_LOG("[probegi] pool readback result %u\n", unsigned(r.result));
                    self->poolOk = false;
                    return;
                }
                const uint8_t* bytes = static_cast<const uint8_t*>(r.data);
                const uint32_t meshBytes = 4 * sizeof(LitVtx), indexOffset = meshBytes, total = indexOffset + 12;
                const uint32_t stride = (total + 15) & ~15u;
                bool ok = r.size >= size_t(stride) * 3;
                for (uint32_t m = 0; ok && m < 3; ++m) {
                    ok = std::memcmp(bytes + m * stride, self->vertices[m], meshBytes) == 0
                        && std::memcmp(bytes + m * stride + indexOffset, self->indices, 12) == 0;
                    if (!ok) { YR_LOG("[probegi] pool mesh %u differs\n", m); }
                }
                YR_LOG("[probegi] geometry pool %zu bytes, meshes %s\n", r.size, ok ? "same" : "DIFFERENT");
                self->poolOk = ok;
            }

            bool buildScene() {
                // F·W·B(꼭짓점 지정 사각형 yr:quad4 — 손 인덱스 0 2 1 · 1 2 3 과 같은 삼각형이 되게 꼭짓점 차례를 1 0 2 3 으로)·카메라는 장 파일
                // tests/gpu/stages/probegi.yrstage(spec-12 J4). 빛·환경광은 코드.
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[probegi] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                materialContext.lit = &lit;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[probegi] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/probegi.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[probegi] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto camC = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                if (!camC) { YR_LOG("[probegi] stage camera\n"); return false; }
                camT = camC->transform;
                const char* const keys[3] = { "F", "W", "B" };
                for (uint32_t k = 0; k < 3; ++k) {
                    const auto ri = stage.find(StageKey(keys[k])).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                    if (!ri || !ri->item) { YR_LOG("[probegi] stage item %s\n", keys[k]); return false; }
                    items[k] = ri->item;
                }
                // 기하 풀 검사의 기대 바이트: 장의 사각형과 같은 기본 도형(경로는 장 파일과 같음)
                const char* const paths[3] = { "yr:quad4 20 -20 0 -20 -20 0 -20 20 0 20 20 0 0 0 -1", "yr:quad4 20 2 -20 -20 2 -20 -20 2 0 20 2 0 0 -1 0",
                                               "yr:quad4 0 -5 -20 -20 -5 -20 -20 -5 0 0 -5 0 0 1 0" };
                for (uint32_t k = 0; k < 3; ++k) {
                    BuiltinShape shape;
                    Array<BuiltinShape::Vertex> sv;
                    Array<uint16_t> si;
                    if (!BuiltinShape::parse(paths[k], &shape)) { YR_LOG("[probegi] shape %u\n", k); return false; }
                    shape.build(&sv, &si);
                    static_assert(sizeof(BuiltinShape::Vertex) == sizeof(LitVtx), "48B");
                    if (sv.size() != 4 || si.size() != 6) { YR_LOG("[probegi] shape %u size\n", k); return false; }
                    std::memcpy(vertices[k], sv.data(), sizeof(vertices[k]));
                    std::memcpy(indices, si.data(), sizeof(indices));
                }
                const StageSceneContext::Stats stats = stageContext.stats();
                if (stats.itemsRegistered != 3) { YR_LOG("[probegi] stage items %u\n", stats.itemsRegistered); return false; }
                scene.setAmbient(vec3(AMBIENT, AMBIENT, AMBIENT), vec3(AMBIENT, AMBIENT, AMBIENT));
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), -0.5f * PI_F));   // 빛의 +Z(나아가는 쪽) → +Y
                light.setType(LightType::DIRECTIONAL);
                light.setIntensity(LIGHT);
                light.setColor(vec3(1, 1, 1));
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                view.addScene(&scene);
                if (!camC->applyTo(view)) { YR_LOG("[probegi] camera\n"); return false; }
                if (!accel.setScene(&scene)) { YR_LOG("[probegi] SceneAccelBuilder::setScene\n"); return false; }
                return true;
            }

            bool buildPasses(PassGraph& node) {
                RenderPassCreationOptions pre;
                pre.width = W;
                pre.height = H;
                pre.color[0].format = SURFACE_PREPASS ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                if (SURFACE_PREPASS) { YR_LOG("[probegi] prepass: surface (RGBA16_FLOAT, depthSurfacePrepass)\n"); }
                pre.color[0].sampledAfter = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass prePass = Graphics::createRenderPass(pre);
                RenderPassCreationOptions mo;
                mo.width = W;
                mo.height = H;
                mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                mo.color[0].sampledAfter = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prePass;
                RenderPass mainPass = prePass ? Graphics::createRenderPass(mo) : RenderPass();
                if (!mainPass) { YR_LOG("[probegi] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                preNode = makeUnique<PassGraph>(prePass);
                mainNode = makeUnique<PassGraph>(mainPass);
                view.setProbeGI(&probe);
                ProbeGIInput in;
                in.depth = prePass.depthTarget();
                in.normal = prePass.colorTarget(0);
                in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                if (!probe.setInput(in) || !probe.setAccel(&accel) || probe.getAccel() != &accel) { YR_LOG("[probegi] setInput / setAccel\n"); return false; }
                const ScenePass preKind = (SURFACE_PREPASS ? lit.depthSurfacePrepass() : lit.depthNormalPrepass()), mainKind = lit.opaque();
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(mainNode.get(), 0, &mainKind, 1)) {
                    YR_LOG("[probegi] view addTarget\n");
                    return false;
                }
                // 그래프: 씬 → 빌더, 선행 → ProbeGI(빌더 뒤) → 주 → 블록 타깃
                probe.setPredecessor(0, preNode.get());
                probe.setPredecessor(1, &accel);
                mainNode->setPredecessor(1, &probe);   // 키 0 은 보기(addTarget)
                node.setPredecessor(1, mainNode.get());

                ShaderModuleCreationOptions so{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                blitVs = Graphics::createShaderModule(so);
                so = { subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                PipelineCreationOptions bp;
                bp.vertexShader = &blitVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = blitVs && blitFs ? Graphics::createPipeline(bp) : Pipeline();
                const Texture result = mainPass.colorTarget(0);
                const Texture* list[2] = { &result, &result };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[probegi] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            bool skipped = false, poolPending = false, poolOk = true, focusOk = false, volumeOk = false;
            LitVtx vertices[3][4]{};
            uint16_t indices[6]{};
            Scene3D<> scene;
            View3D view;
            Transform3D<> lightT;
            RenderItem3D<>* items[3] = {};   // 장의 F·W·B
            SceneLight<> light;
            LitPipeline lit;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            Transform3D<>* camT = nullptr;
            ProbeGI probe;
            SceneAccelBuilder accel;
            UniquePtr<PassGraph> preNode, mainNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createProbeGIBlock() { return new ProbeGIBlock; }
}
