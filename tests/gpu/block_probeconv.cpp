// probeconv 블록(spec-09b RT3d·Q8): 프로브 GI 의 기준·수렴 확인. RAY_QUERY 가 없는 백엔드는 건너뜁니다. 찍는 프레임은 마지막(LAST) 하나이고
// 판정은 모두 끝(passed)에 냅니다(--frames 1752). 프로브 노드는 블록이 정한 작은 안쪽 크기(IW × IH)로 돌리고 찍는 패스는 그것을 늘립니다
// (기준의 타일 1 이 감당할 크기 — 시험 틀 크기와 무관).
//   장면  probegi 와 같은 배치(바닥 F z = 0 · 천장 W y = 2 · 가림판 B y = −5, 방향광 +Y, 정사영 카메라 (0, 0, −5) 가 F 만 봄)에 F 알베도 0.5·
//         W 0.8·B 0, 반구 환경광 하늘 0.25·땅 0.15(새 칸 첫 값의 a1 부호를 보려고 다르게). F 에는 직접광이 없어 그림 = 간접광(프로브)뿐입니다.
//         클립맵 칸은 16(기준의 칸마다 광선을 감당할 크기, 기준·기본이 같은 칸 수 — ProbeGIOptions 의 나머지는 기본값).
//   기준  (R) 방향 16·타일 1·갱신 1·광선 64·히스테리시스 0, 부피 갱신 1·칸당 64·0 으로 튕김이 수렴한 뒤 32 프레임 평균(패스 트레이싱 아님 —
//         예산을 줄여서 생긴 오차만 잼).
//   기본  (D) 기본 옵션·기본 손잡이로 600 프레임 → 끝 20 프레임의 평균 오차(Σ|값 − 기준| / Σ 기준, G 채널)가 허용 안인지.
//   우선  D 의 401~464 프레임 광선(probeRays)을 읽어 부피 광선의 원점(칸 가운데 — 계단마다 칸 크기의 홀수 배 절반이라 계단이 갈림)으로 고른
//         칸을 셈 → 넓힌 절두체 안 칸 하나와 바깥 띠 칸 하나의 갱신 빈도 비가 outerBandRate 인지(CPU 가 같은 평면·구 판정).
//   보정  같은 프레임의 맞음(probeHits)에서 F·W·B 의 인스턴스 번호를 읽어 EXTERNAL 추적기에 줍니다.
//   팬    (P) 카메라를 프레임마다 안쪽 한 픽셀씩 +X 로 64 프레임 → 기준을 그만큼 민 것과의 오차(겹친 곳, 블록 update 와 보기 갱신의 차례를
//         몰라 s·s − 1 픽셀 중 작은 쪽)가 정지 오차에 견줘 허용 안인지(재투영 — 프로브가 월드 점에 머무는지. 값이 화면에 끌려가면
//         오차가 가장 작은 민 자리가 카메라 이동보다 작게 나옴).
//   빛    (L0·L1) 빛을 끄고 빠른 예산(갱신 1·히스테리시스 0)으로 어두운 상태에 맞춘 뒤 기본 손잡이로 빛을 켬 → 오차가 문턱 아래로 드는 첫
//         프레임 수. L1 은 켜며 집중 요청(장면 AABB, 30 프레임, 덧예산 = 상한, 히스테리시스 0.5), L2 는 같은 요청의 덧예산만(히스테리시스는
//         손잡이 그대로 — 덧예산의 값 효과)을 겁니다. 요청한 두 판이 요청 없는 판보다 빨라야 합니다(문턱 10 %).
//   무효  (I) 부피 갱신을 칸 하나로 줄이고 클립맵을 덤프(probeconv_dump.comp) → 카메라를 (8.5, −2.3) 옮긴 프레임의 덤프와 비교: 남은 칸은
//         그대로, 새로 든 칸은 바로 굵은 계단에서 그 자리를 덮는 칸 값, 마지막 계단의 새 칸은 반구 환경광 SH(칸 하나는 그 프레임에 갱신됨).
//   외부  (X) ProbeTracer::EXTERNAL(probeconv_trace.comp — 해석적 사각형 셋)로 다시 만들어 기준 손잡이 평균 → RAY_QUERY 기준과의 오차.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_scene.h"
#include "probeconv_trace_comp_yrsh.h"
#include "probeconv_dump_comp_yrsh.h"
#include "subpass_full_vert_yrsh.h"
#include "probeconv_blit_frag_yrsh.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_deque.h"

namespace yr {
    namespace {
        constexpr uint32_t IW = 160, IH = 96;   // 안쪽 크기(타일 16 이 꼭 맞음 — 격자 10 × 6)
        constexpr float ORTHO_HEIGHT = 3.0f, PIXEL = ORTHO_HEIGHT / float(IH);
        constexpr float SKY = 0.25f, GROUND = 0.15f, LIGHT = 2.0f, PI_F = 3.14159265358979f;
        constexpr uint32_t CELLS = 16;
        // 프레임 차례(머리말)
        constexpr uint32_t REF_AVG = 29, REF_END = 60;
        constexpr uint32_t DEF_START = 61, DEF_STEADY = 641, DEF_END = 660;
        constexpr uint32_t PRIO_START = 401, PRIO_END = 464;
        constexpr uint32_t PAN_START = 661, PAN_END = 724;
        constexpr uint32_t L0_SNAP = 725, L0_ON = 745, L0_END = 1044;
        constexpr uint32_t L1_SNAP = 1045, L1_ON = 1065, L1_END = 1364;
        constexpr uint32_t L2_SNAP = 1365, L2_ON = 1385, L2_END = 1684;
        constexpr uint32_t INV_START = 1685, INV_DUMP = 1690, INV_MOVE = 1691, INV_DUMP_END = 1693;
        constexpr uint32_t EXT_START = 1694, EXT_AVG = 1721, LAST = 1752;
        constexpr float MOVE_X = 8.5f, MOVE_Y = -2.3f;

        struct LitVtx { float pos[3]; float normal[3]; float uv[2]; float tangent[4]; };

        float halfToFloat(uint16_t h) {
            const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
            const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
            return s ? -v : v;
        }

        class ProbeConvBlock final : public GpuTestBlock, public PassRecorder {
            /// EXTERNAL 추적기(머리말 "외부"): ProbeGI 가 추적 자리에서 부름.
            struct Tracer final : ComputeRecorder {
                ProbeConvBlock* block = nullptr;
                void record(ComputePass& pass) override { block->recordTracer(pass); }
            };
            /// 클립맵 덤프 노드의 기록 콜백.
            struct Dumper final : ComputeRecorder {
                ProbeConvBlock* block = nullptr;
                void record(ComputePass& pass) override { block->recordDump(pass); }
            };
            enum Kind : uint32_t { IMAGE, RAYS, HITS, DUMP };
            struct Pending {
                ProbeConvBlock* self;
                Kind kind;
                uint32_t frame;
                uint32_t volumeStart;   // RAYS·HITS: 부피 광선 첫 칸
                vec3 centers[4];        // DUMP: 그때 계단 가운데
            };
            struct Dump {
                uint32_t frame;
                vec3 centers[4];
                Array<float> v;   // 12 × n³ × 4
            };

        public:
            ~ProbeConvBlock() override {
                if (target) { target->setRecorder(nullptr); }
                dumpNode.setRecorder(nullptr);
                if (preNode) { view.removeTarget(preNode.get()); }
                if (mainNode) { view.removeTarget(mainNode.get()); }
                probe.setTracerRecorder(nullptr);
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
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
                if (!Graphics::supports(GfxFeature::RAY_QUERY) || !Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) {
                    skipped = true;
                    YR_LOG("[probeconv] no RAY_QUERY / STORAGE_TEXTURE_3D — skipped\n");
                    if (!Graphics::supports(GfxFeature::RAY_QUERY)) { GpuTest::skipped("RAY_QUERY"); }
                    if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }
                    return true;
                }
                if (!probe.create(referenceOptions(ProbeTracer::RAY_QUERY))) { YR_LOG("[probeconv] ProbeGI::create (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                accel.setGeometryAccess(SceneGeometryAccess::POOL);
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::PROBES)) {
                    YR_LOG("[probeconv] LitPipeline PROBES (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (!buildScene() || !buildPasses(node) || !buildShaders()) { return false; }
                if (!probe.setBudget(referenceBudget())) { YR_LOG("[probeconv] setBudget\n"); return false; }
                tracer.block = this;
                dumper.block = this;
                dumpNode.setRecorder(&dumper);
                node.setRecorder(this);
                refSum.assign(size_t(IW) * IH, 0.0);
                extSum.assign(size_t(IW) * IH, 0.0);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                current = frame;
                bool ok = true;
                if (frame == DEF_START) {
                    ProbeGIOptions o;
                    o.clipmapCells = CELLS;
                    ok = probe.create(o) && probe.setBudget(defaultBudget());
                }
                if (frame >= PAN_START && frame <= PAN_END) { cam.setLocalPosition(vec3(float(frame - PAN_START + 1) * PIXEL, 0, -5.0f)); }
                if (frame == L0_SNAP || frame == L1_SNAP || frame == L2_SNAP) {
                    cam.setLocalPosition(vec3(0, 0, -5.0f));
                    light.setIntensity(0.0f);
                    ok = probe.setBudget(snapBudget());
                }
                if (frame == L0_ON || frame == L1_ON || frame == L2_ON) {
                    light.setIntensity(LIGHT);
                    ok = probe.setBudget(defaultBudget());
                    if (frame == L1_ON || frame == L2_ON) {   // L2 는 덧예산만(히스테리시스는 손잡이 그대로)
                        ProbeFocusRequest r;
                        r.shape = ProbeFocusShape::AABB;
                        r.a = vec3(-10.0f, -6.0f, -10.0f);
                        r.b = vec3(10.0f, 3.0f, 1.0f);
                        r.frames = 30;
                        r.extraRays = defaultBudget().focusRayLimit;
                        r.hysteresis = frame == L1_ON ? 0.5f : -1.0f;
                        ok = probe.requestFocus(r);
                    }
                }
                if (frame == INV_START) {
                    ProbeGIBudget b = defaultBudget();
                    b.volumeUpdateFraction = 1.0e-6f;   // 칸 하나(새로 든 칸이 먼저)
                    ok = probe.setBudget(b);
                }
                if (frame == INV_MOVE) { cam.setLocalPosition(vec3(MOVE_X, MOVE_Y, -5.0f)); }
                if (frame == EXT_START) {
                    cam.setLocalPosition(vec3(0, 0, -5.0f));
                    probe.setTracerRecorder(&tracer);
                    ok = probe.create(referenceOptions(ProbeTracer::EXTERNAL)) && probe.setBudget(referenceBudget());
                }
                if (!ok) { YR_LOG("[probeconv] frame %u: budget / create failed\n", frame); stepsOk = false; }
                mainNode->copyColorAfter(0, image);
            }

            bool busy() const override { return pending > 0; }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                // 이 노드 앞(선행)의 이번 프레임 일을 읽음
                request(IMAGE, image);
                const ProbeGIBudget& b = probe.getBudget();
                const uint32_t volumeSlots = b.volumeUpdateFraction > 0.0f
                    ? uint32_t(std::ceil(double(CELLS * CELLS * CELLS * 4) * b.volumeUpdateFraction)) : 0u;
                const uint32_t volumeStart = probe.rayCount() - volumeSlots * b.volumeRaysPerCell;
                if (current >= PRIO_START && current <= PRIO_END) {
                    request(RAYS, CopyTarget(), &probe.probeRays(), uint64_t(probe.rayCount()) * 32, volumeStart);
                    if (current == PRIO_START) { request(HITS, CopyTarget(), &probe.probeHits(), uint64_t(probe.rayCount()) * 32, volumeStart); }
                }
                if (current >= INV_DUMP && current <= INV_DUMP_END && dumpBuffer) {
                    request(DUMP, CopyTarget(), &dumpBuffer, 0);
                }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push[4] = { int32_t(IW), int32_t(IH), int32_t(W), int32_t(H) };
                d.push = push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                YR_LOG("[probeconv] frame %u captured (%ux%u, judged at the end)\n", frame, r.width, r.height);
                return r.result == GfxResult::OK;
            }

            bool passed() const override {
                if (skipped) { return true; }
                return const_cast<ProbeConvBlock*>(this)->judge();
            }

        private:
            static ProbeGIOptions referenceOptions(ProbeTracer t) {
                ProbeGIOptions o;
                o.directions = 16;
                o.clipmapCells = CELLS;
                o.tracer = t;
                return o;
            }
            static ProbeGIBudget referenceBudget() {
                ProbeGIBudget b;
                b.tileSize = 1;
                b.updateFraction = 1.0f;
                b.raysPerProbe = 64;
                b.hysteresis = 0.0f;
                b.volumeUpdateFraction = 1.0f;
                b.volumeRaysPerCell = 64;
                b.volumeHysteresis = 0.0f;
                return b;
            }
            static ProbeGIBudget defaultBudget() { return ProbeGIBudget{}; }
            static ProbeGIBudget snapBudget() {
                ProbeGIBudget b;
                b.updateFraction = 1.0f;
                b.hysteresis = 0.0f;
                b.volumeUpdateFraction = 1.0f;
                b.volumeHysteresis = 0.0f;
                return b;
            }

            /// 읽기 하나(요청마다 칸 하나 — deque 라 칸 주소가 그대로이고 콜백의 user 로 씀).
            void request(Kind kind, const CopyTarget& copy, const StorageBuffer* buffer = nullptr, uint64_t size = 0, uint32_t volumeStart = 0) {
                slots.pushBack(Pending{ this, kind, current, volumeStart, {} });
                Pending& p = slots.back();
                for (uint32_t l = 0; l < 4; ++l) { p.centers[l] = probe.clipmapCenter(l); }
                ++pending;
                if (buffer) { Graphics::readback(*buffer, 0, size, onReadback, &p); }
                else { Graphics::readback(copy, onReadback, &p); }
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                const Pending& p = *static_cast<const Pending*>(user);
                p.self->take(p, r);
            }

            void take(const Pending& p, const ReadbackResult& r) {
                --pending;
                if (r.result != GfxResult::OK || !r.data) {
                    YR_LOG("[probeconv] readback kind %u frame %u result %u\n", unsigned(p.kind), p.frame, unsigned(r.result));
                    readOk = false;
                    return;
                }
                if (p.kind == IMAGE) { takeImage(p.frame, r); }
                else if (p.kind == RAYS) { takeRays(p, r); }
                else if (p.kind == HITS) { takeHits(p, r); }
                else { takeDump(p, r); }
            }

            void takeImage(uint32_t frame, const ReadbackResult& r) {
                if (r.width != IW || r.height != IH || r.format != TextureFormat::RGBA16_FLOAT) { readOk = false; return; }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                Array<float> g(size_t(IW) * IH);
                for (size_t i = 0; i < g.size(); ++i) {
                    uint16_t h; std::memcpy(&h, p + i * 8 + 2, 2);
                    g[i] = halfToFloat(h);
                }
                if (frame >= REF_AVG && frame <= REF_END) { for (size_t i = 0; i < g.size(); ++i) { refSum[i] += g[i]; } ++refCount; }
                if (frame >= EXT_AVG && frame <= LAST) { for (size_t i = 0; i < g.size(); ++i) { extSum[i] += g[i]; } ++extCount; }
                if (frame == REF_END) { refImage.assign(refSum.size(), 0.0f); for (size_t i = 0; i < g.size(); ++i) { refImage[i] = float(refSum[i] / refCount); } }
                if (refImage.empty() || frame < DEF_START || frame >= EXT_START) { return; }
                if (frame >= PAN_START && frame <= PAN_END) {
                    const int s = int(frame - PAN_START + 1);
                    panError.pushBack(yr::min(shiftedError(g, s), shiftedError(g, s - 1)));
                    if (frame == PAN_END) {   // 값이 화면에 끌려가면 오차가 가장 작은 민 자리가 s 보다 작음(지연)
                        int bestShift = 0;
                        for (int k = 0; k <= s; ++k) { if (shiftedError(g, k) < shiftedError(g, bestShift)) { bestShift = k; } }
                        YR_LOG("[probeconv] pan end: camera moved %d px, least error at %d px shift (%.4f)\n", s, bestShift, double(shiftedError(g, bestShift)));
                    }
                    return;
                }
                errors.pushBack({ frame, shiftedError(g, 0) });
            }

            /// 그림 g(카메라를 안쪽 s 픽셀 +X 로 민 것)와 기준의 겹친 곳 오차 Σ|g − 기준| / Σ 기준.
            float shiftedError(const Array<float>& g, int s) const {
                double diff = 0.0, sum = 0.0;
                for (uint32_t y = 0; y < IH; ++y) {
                    for (int x = yr::max(0, -s); x < int(IW) && x + s < int(IW); ++x) {
                        const float ref = refImage[size_t(y) * IW + size_t(x + s)];
                        diff += std::abs(g[size_t(y) * IW + x] - ref);
                        sum += ref;
                    }
                }
                return sum > 0.0 ? float(diff / sum) : 1.0f;
            }

            /// 부피 광선의 원점 → 계단(칸 크기 0.5·2^l 의 홀수 배 절반)·칸.
            static int levelOf(const float o[3], int32_t k[3]) {
                for (int l = 0; l < 4; ++l) {
                    const float s = 0.5f * float(1 << l);
                    bool all = true;
                    for (int a = 0; a < 3; ++a) {
                        const float u = o[a] / s - 0.5f;
                        k[a] = int32_t(std::floor(u + 0.5f));
                        all = all && u == float(k[a]);
                    }
                    if (all) { return l; }
                }
                return -1;
            }

            /// 넓힌 절두체 안(머리말 "우선" — 정사영 카메라 (0, 0, −5), 옆 평면 넷 |x| ≤ 반너비 × k, |y| ≤ 반높이 × k, 구 반지름 0.866 × 칸).
            static bool insideFrustum(const float c[3], float size) {
                const float k = 1.0f + 2.0f * ProbeGIBudget{}.frustumMargin, r = 0.8660254f * size;
                const float halfW = 0.5f * ORTHO_HEIGHT * float(IW) / float(IH), halfH = 0.5f * ORTHO_HEIGHT;
                return std::abs(c[0]) <= halfW * k + r && std::abs(c[1]) <= halfH * k + r;
            }

            void takeRays(const Pending& p, const ReadbackResult& r) {
                const float* f = static_cast<const float*>(r.data);
                const uint32_t total = uint32_t(r.size / 32), Rv = defaultBudget().volumeRaysPerCell;
                for (uint32_t i = p.volumeStart; i + Rv <= total; i += Rv) {
                    const float* ray = f + size_t(i) * 8;
                    if (ray[7] < 0.0f) { continue; }
                    int32_t k[3];
                    const int l = levelOf(ray, k);
                    if (l < 0) { ++prioUnknown; continue; }
                    (insideFrustum(ray, 0.5f * float(1 << l)) ? prioIn : prioOut) += 1;
                }
                ++prioFrames;
                if (p.frame == PRIO_START) {
                    calibRays.assign(f, r.size / 4);
                    calibrate();
                }
            }

            /// 같은 프레임의 광선·맞음이 다 오면 F·W·B 의 인스턴스 번호를 읽음(머리말 "보정").
            void calibrate() {
                if (calibRays.empty() || calibHits.empty()) { return; }
                const size_t total = yr::min(calibRays.size(), calibHits.size()) / 8;
                for (size_t i = 0; i < total; ++i) {
                    const uint32_t inst = calibHits[i * 8 + 1];
                    if (inst == 0xFFFFFFFFu) { continue; }
                    float t; std::memcpy(&t, &calibHits[i * 8], 4);
                    const float* ray = calibRays.data() + i * 8;
                    if (ray[7] < 0.0f) { continue; }
                    const float py = ray[1] + t * ray[5], pz = ray[2] + t * ray[6];
                    const bool onF = std::abs(pz) < 1e-2f, onW = std::abs(py - 2.0f) < 1e-2f, onB = std::abs(py + 5.0f) < 1e-2f;
                    if (int(onF) + int(onW) + int(onB) != 1) { continue; }   // 변·모서리 가까이는 가르지 않음
                    const int which = onF ? 0 : onW ? 1 : 2;
                    if (which < 0) { continue; }
                    if (instanceIds[which] == 0xFFFFFFFFu) { instanceIds[which] = inst; }
                    else if (instanceIds[which] != inst) { calibOk = false; }
                }
                YR_LOG("[probeconv] instance ids F %u W %u B %u%s\n", instanceIds[0], instanceIds[1], instanceIds[2], calibOk ? "" : " (INCONSISTENT)");
            }

            void takeHits(const Pending& p, const ReadbackResult& r) {
                (void)p;
                const uint32_t* h = static_cast<const uint32_t*>(r.data);
                calibHits.assign(h, r.size / 4);
                calibrate();
            }

            void takeDump(const Pending& p, const ReadbackResult& r) {
                Dump d;
                d.frame = p.frame;
                for (uint32_t l = 0; l < 4; ++l) { d.centers[l] = p.centers[l]; }
                d.v.resize(r.size / 4);
                std::memcpy(d.v.data(), r.data, r.size);
                dumps.pushBack(std::move(d));
            }

            void recordTracer(ComputePass& pass) {
                const StorageBuffer& rays = probe.probeRays();
                const StorageBuffer& hits = probe.probeHits();
                if (rays.get() != tracedRays.get() || hits.get() != tracedHits.get()) {   // 손잡이로 버퍼가 바뀌면 세트를 다시(record 는 tick 스레드)
                    const StorageBuffer* w[1] = { &hits };
                    const StorageBuffer* rd[1] = { &rays };
                    ShaderResourceSetCreationOptions so;
                    so.shader = &traceShader;
                    so.set = 0;
                    so.storageBuffers = w; so.storageBufferCount = 1;
                    traceSets[0] = Graphics::createShaderResourceSet(so);
                    so.set = 1;
                    so.storageBuffers = rd;
                    traceSets[1] = Graphics::createShaderResourceSet(so);
                    tracedRays = rays;
                    tracedHits = hits;
                    if (!traceSets[0] || !traceSets[1]) { YR_LOG("[probeconv] tracer sets (result %u)\n", unsigned(Graphics::lastResult())); externalOk = false; return; }
                }
                const uint32_t total = probe.rayCount(), groups = yr::max((total + 63) / 64, 1u);
                const uint32_t columnsX = yr::min(groups, 65535u), rowsY = (groups + columnsX - 1) / columnsX;
                const uint32_t push[8] = { total, columnsX * 64, 0, 0, instanceIds[0], instanceIds[1], instanceIds[2], 0 };
                pass.bindPipeline(tracePipe);
                pass.bindSet(0, traceSets[0]);
                pass.bindSet(1, traceSets[1]);
                pass.push(push, sizeof(push));
                pass.dispatch(columnsX, rowsY);
                ++externalRuns;
            }

            void recordDump(ComputePass& pass) {
                if (current < INV_DUMP || current > INV_DUMP_END) { return; }
                bool same = static_cast<bool>(dumpSet);
                for (uint32_t i = 0; i < 12 && same; ++i) { same = probe.clipmapSH(i).get() == dumped[i].get(); }
                if (!same) {
                    const Texture* t[12];
                    for (uint32_t i = 0; i < 12; ++i) { dumped[i] = probe.clipmapSH(i); t[i] = &dumped[i]; }
                    ShaderResourceSetCreationOptions so;
                    so.shader = &dumpShader;
                    so.set = 0;
                    so.textures = t; so.textureCount = 12;
                    dumpSet = Graphics::createShaderResourceSet(so);
                    if (!dumpSet) { YR_LOG("[probeconv] dump set (result %u)\n", unsigned(Graphics::lastResult())); return; }
                }
                const uint32_t push[4] = { CELLS, 12, 0, 0 };
                pass.bindPipeline(dumpPipe);
                pass.bindSet(0, dumpSet);
                pass.bindSet(1, dumpOutSet);
                pass.push(push, sizeof(push));
                pass.dispatch(CELLS / 8, CELLS / 8, CELLS * 12);
            }

            bool judge();

            bool buildScene() {
                const float quads[3][4][3] = {
                    { { -20, -20, 0 }, { 20, -20, 0 }, { -20, 20, 0 }, { 20, 20, 0 } },     // F
                    { { -20, 2, -20 }, { 20, 2, -20 }, { -20, 2, 0 }, { 20, 2, 0 } },       // W
                    { { -20, -5, -20 }, { 0, -5, -20 }, { -20, -5, 0 }, { 0, -5, 0 } },     // B
                };
                const float normals[3][3] = { { 0, 0, -1 }, { 0, -1, 0 }, { 0, 1, 0 } };
                const float albedo[3] = { 0.5f, 0.8f, 0.0f };
                const uint16_t idx[6] = { 0, 2, 1, 1, 2, 3 };
                for (uint32_t k = 0; k < 3; ++k) {
                    LitVtx v[4]{};
                    for (int i = 0; i < 4; ++i) {
                        std::memcpy(v[i].pos, quads[k][i], sizeof(v[i].pos));
                        std::memcpy(v[i].normal, normals[k], sizeof(v[i].normal));
                        v[i].uv[0] = float(i & 1);
                        v[i].uv[1] = float(i >> 1);
                    }
                    MeshCreationOptions mc;
                    mc.vertices = v; mc.vertexCount = 4; mc.vertexStride = sizeof(LitVtx);
                    mc.indices = idx; mc.indexCount = 6; mc.indexSize = 2;
                    meshes[k] = Graphics::createMesh(mc);
                    if (!meshes[k]) { YR_LOG("[probeconv] mesh %u\n", k); return false; }
                    mats[k].create(lit, LitMode::SOLID);
                    mats[k].setBaseColor(vec4(albedo[k], albedo[k], albedo[k], 1));
                    mats[k].setDoubleSided(true);
                    float lo[3], hi[3];
                    for (int a = 0; a < 3; ++a) {
                        lo[a] = yr::min(quads[k][0][a], quads[k][3][a]) - 0.01f;
                        hi[a] = yr::max(quads[k][0][a], quads[k][3][a]) + 0.01f;
                    }
                    items[k].setLocalAABB(AABB3D(vec4(lo[0], lo[1], lo[2], 0), vec4(hi[0], hi[1], hi[2], 0)));
                    items[k].setMaterial(&mats[k]);
                    items[k].setRepresentativeColor(vec3(albedo[k], albedo[k], albedo[k]), vec3(0, 0, 0));
                    SceneGeometry g; g.mesh = meshes[k]; g.count = 6;
                    items[k].setGeometry(g);
                    items[k].source.attachTo(&itemT);
                    scene.add(&items[k]);
                }
                scene.setAmbient(vec3(SKY, SKY, SKY), vec3(GROUND, GROUND, GROUND));
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), -0.5f * PI_F));   // 빛의 +Z(나아가는 쪽) → +Y
                light.setType(LightType::DIRECTIONAL);
                light.setIntensity(LIGHT);
                light.setColor(vec3(1, 1, 1));
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                cam.setLocalPosition(vec3(0, 0, -5.0f));
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setOrthographic(ORTHO_HEIGHT, 0.1f, 100.0f);
                if (!accel.setScene(&scene)) { YR_LOG("[probeconv] SceneAccelBuilder::setScene\n"); return false; }
                return true;
            }

            bool buildPasses(PassGraph& node) {
                RenderPassCreationOptions pre;
                pre.width = IW;
                pre.height = IH;
                pre.color[0].format = TextureFormat::RG16_FLOAT;
                pre.color[0].sampledAfter = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass prePass = Graphics::createRenderPass(pre);
                RenderPassCreationOptions mo;
                mo.width = IW;
                mo.height = IH;
                mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                mo.color[0].sampledAfter = true;
                mo.color[0].copySource = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prePass;
                RenderPass mainPass = prePass ? Graphics::createRenderPass(mo) : RenderPass();
                if (!mainPass) { YR_LOG("[probeconv] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                image = Graphics::createColorCopyTarget(mainPass, 0, CopyTargetKind::BUFFER);
                if (!image) { YR_LOG("[probeconv] copy target (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                preNode = makeUnique<PassGraph>(prePass);
                mainNode = makeUnique<PassGraph>(mainPass);
                view.setProbeGI(&probe);
                ProbeGIInput in;
                in.depth = prePass.depthTarget();
                in.normal = prePass.colorTarget(0);
                in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                if (!probe.setInput(in) || !probe.setAccel(&accel)) { YR_LOG("[probeconv] setInput / setAccel\n"); return false; }
                const ScenePass preKind = lit.depthNormalPrepass(), mainKind = lit.opaque();
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(mainNode.get(), 0, &mainKind, 1)) {
                    YR_LOG("[probeconv] view addTarget\n");
                    return false;
                }
                // 그래프: 씬 → 빌더, 선행 → ProbeGI(빌더 뒤) → 주 → 덤프 → 블록 타깃
                probe.setPredecessor(0, preNode.get());
                probe.setPredecessor(1, &accel);
                mainNode->setPredecessor(1, &probe);
                dumpNode.setPredecessor(0, mainNode.get());
                node.setPredecessor(1, &dumpNode);

                ShaderModuleCreationOptions so{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                blitVs = Graphics::createShaderModule(so);
                so = { probeconv_blit_frag_yrsh, probeconv_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                PipelineCreationOptions bp;
                bp.vertexShader = &blitVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = blitVs && blitFs ? Graphics::createPipeline(bp) : Pipeline();
                const Texture result = mainPass.colorTarget(0);
                const Texture* list[1] = { &result };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 1;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[probeconv] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }

            bool buildShaders() {
                ShaderModuleCreationOptions to{ probeconv_trace_comp_yrsh, probeconv_trace_comp_yrsh_size };
                traceShader = Graphics::createShaderModule(to);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &traceShader;
                tracePipe = traceShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                ShaderModuleCreationOptions dm{ probeconv_dump_comp_yrsh, probeconv_dump_comp_yrsh_size };
                dumpShader = Graphics::createShaderModule(dm);
                cp.computeShader = &dumpShader;
                dumpPipe = dumpShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                StorageBufferCreationOptions bo;
                bo.size = 12 * CELLS * CELLS * CELLS * 16;
                bo.writable = true;
                dumpBuffer = Graphics::createStorageBuffer(bo);
                const StorageBuffer* out[1] = { &dumpBuffer };
                ShaderResourceSetCreationOptions so;
                so.shader = &dumpShader;
                so.set = 1;
                so.storageBuffers = out; so.storageBufferCount = 1;
                dumpOutSet = dumpPipe && dumpBuffer ? Graphics::createShaderResourceSet(so) : ShaderResourceSet();
                if (!tracePipe || !dumpOutSet) { YR_LOG("[probeconv] test shaders (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                return true;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, current = 0;
            bool skipped = false, stepsOk = true, readOk = true, calibOk = true, externalOk = true;
            uint32_t pending = 0;
            Deque<Pending, DequeLayout::CHUNKED> slots;
            // 결과
            Array<double> refSum, extSum;
            uint32_t refCount = 0, extCount = 0;
            Array<float> refImage;
            struct FrameError { uint32_t frame; float error; };
            Array<FrameError> errors;
            Array<float> panError;
            uint64_t prioIn = 0, prioOut = 0, prioUnknown = 0;
            uint32_t prioFrames = 0;
            Array<float> calibRays;
            Array<uint32_t> calibHits;
            uint32_t instanceIds[3] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            uint32_t externalRuns = 0;
            Array<Dump> dumps;
            // 장면·노드
            Scene3D<> scene;
            View3D view;
            Transform3D<> cam, itemT, lightT;
            RenderItem3D<> items[3];
            SceneLight<> light;
            Mesh meshes[3];
            LitPipeline lit;
            LitMaterial mats[3];
            ProbeGI probe;
            SceneAccelBuilder accel;
            UniquePtr<PassGraph> preNode, mainNode;
            ComputeGraph dumpNode;
            Tracer tracer;
            Dumper dumper;
            CopyTarget image;
            ShaderModule blitVs, blitFs, traceShader, dumpShader;
            Pipeline blit;
            ShaderResourceSet blitSet, traceSets[2], dumpSet, dumpOutSet;
            ComputePipeline tracePipe, dumpPipe;
            StorageBuffer tracedRays, tracedHits, dumpBuffer;
            Texture dumped[12];
        };

        // 허용(머리말 — 첫 측정을 보고 넉넉히 둔 값, 보고 참고)
        constexpr float TOL_DEFAULT = 0.10f;     // 기본 손잡이 정지 오차
        constexpr float TOL_PRIORITY = 0.10f;    // 바깥/안 빈도 비의 상대 차
        constexpr float TOL_EXTERNAL = 0.03f;    // EXTERNAL 평균 vs RAY_QUERY 기준

        bool ProbeConvBlock::judge() {
            bool ok = stepsOk && readOk;
            if (!stepsOk || !readOk) { YR_LOG("[probeconv] steps %s, readbacks %s\n", stepsOk ? "ok" : "WRONG", readOk ? "ok" : "WRONG"); }
            if (refCount != REF_END - REF_AVG + 1 || refImage.empty()) { YR_LOG("[probeconv] reference frames %u\n", refCount); return false; }
            double refMean = 0.0;
            for (float v : refImage) { refMean += v; }
            refMean /= double(refImage.size());
            YR_LOG("[probeconv] reference: %u frames averaged, mean %.5f (center %.5f)\n", refCount, refMean, double(refImage[size_t(IH / 2) * IW + IW / 2]));

            auto meanError = [&](uint32_t from, uint32_t to) {
                double sum = 0.0; uint32_t n = 0;
                for (const FrameError& e : errors) { if (e.frame >= from && e.frame <= to) { sum += e.error; ++n; } }
                return n ? float(sum / n) : 1.0f;
            };
            // 기본
            const float steady = meanError(DEF_STEADY, DEF_END);
            for (uint32_t f = DEF_START; f <= DEF_END; f += 60) { YR_LOG("[probeconv] default frame %u..%u: error %.4f\n", f, f + 59, double(meanError(f, f + 59))); }
            const bool defaultOk = steady <= TOL_DEFAULT;
            YR_LOG("[probeconv] default knobs steady error %.4f (allow %.2f) %s\n", double(steady), double(TOL_DEFAULT), defaultOk ? "ok" : "WRONG");
            ok = ok && defaultOk;

            // 우선(계단마다 모든 칸을 같은 판정으로 셈)
            uint64_t cellsIn = 0, cellsOut = 0;
            for (int l = 0; l < 4; ++l) {
                const float size = 0.5f * float(1 << l);
                const float cam[3] = { 0.0f, 0.0f, -5.0f };
                int32_t lo[3];
                for (int a = 0; a < 3; ++a) { lo[a] = int32_t(std::floor(cam[a] / size)) - int32_t(CELLS / 2); }
                for (uint32_t z = 0; z < CELLS; ++z) for (uint32_t y = 0; y < CELLS; ++y) for (uint32_t x = 0; x < CELLS; ++x) {
                    const float c[3] = { (float(lo[0] + int32_t(x)) + 0.5f) * size, (float(lo[1] + int32_t(y)) + 0.5f) * size, (float(lo[2] + int32_t(z)) + 0.5f) * size };
                    (insideFrustum(c, size) ? cellsIn : cellsOut) += 1;
                }
            }
            const double freqIn = cellsIn ? double(prioIn) / double(cellsIn) : 0.0, freqOut = cellsOut ? double(prioOut) / double(cellsOut) : 0.0;
            const double rate = freqIn > 0.0 ? freqOut / freqIn : 0.0, want = std::floor(ProbeGIBudget{}.outerBandRate * 256.0f) / 256.0;
            const bool prioOk = prioFrames == PRIO_END - PRIO_START + 1 && prioUnknown == 0 && std::abs(rate - want) <= TOL_PRIORITY * want;
            YR_LOG("[probeconv] priority: %u frames, cells in %llu out %llu, picked in %llu out %llu (unknown %llu), per-cell rate out/in %.4f want %.4f %s\n",
                   prioFrames, (unsigned long long)cellsIn, (unsigned long long)cellsOut, (unsigned long long)prioIn, (unsigned long long)prioOut,
                   (unsigned long long)prioUnknown, rate, want, prioOk ? "ok" : "WRONG");
            ok = ok && prioOk;

            // 팬
            float panMax = 0.0f, panLate = 0.0f;
            for (size_t i = 0; i < panError.size(); ++i) {
                panMax = yr::max(panMax, panError[i]);
                if (i + 16 >= panError.size()) { panLate += panError[i] / 16.0f; }
            }
            const float panAllow = 1.5f * steady + 0.02f;
            const bool panOk = panError.size() == PAN_END - PAN_START + 1 && panLate <= panAllow;
            YR_LOG("[probeconv] pan: %zu frames, max error %.4f, last 16 mean %.4f (allow 1.5 x steady + 0.02 = %.4f) %s\n", panError.size(), double(panMax),
                   double(panLate), double(panAllow), panOk ? "ok" : "WRONG");
            ok = ok && panOk;

            // 빛 켬
            const float reach = 0.10f;   // 눈에 띄는 차가 사라지는 정도(정지 오차 ~2 % 의 다섯 배쯤)
            auto reachFrames = [&](uint32_t on, uint32_t end) -> int {
                for (const FrameError& e : errors) { if (e.frame >= on && e.frame <= end && e.error <= reach) { return int(e.frame - on); } }
                return -1;
            };
            for (uint32_t f = L0_ON; f < L0_ON + 300; f += 10) {
                YR_LOG("[probeconv] light on +%u: no focus %.4f, focus %.4f, extra rays only %.4f\n", f - L0_ON, double(meanError(f, f)),
                       double(meanError(f - L0_ON + L1_ON, f - L0_ON + L1_ON)), double(meanError(f - L0_ON + L2_ON, f - L0_ON + L2_ON)));
            }
            const int noFocus = reachFrames(L0_ON, L0_END), withFocus = reachFrames(L1_ON, L1_END), extraOnly = reachFrames(L2_ON, L2_END);
            const bool focusOk = noFocus >= 0 && withFocus >= 0 && extraOnly >= 0 && withFocus < noFocus && extraOnly < noFocus;
            YR_LOG("[probeconv] light on: frames to error <= %.4f: no focus %d, focus (extra + hysteresis 0.5) %d, extra rays only %d %s\n", double(reach),
                   noFocus, withFocus, extraOnly, focusOk ? "ok" : "WRONG");
            ok = ok && focusOk;

            // 무효
            bool invOk = false;
            for (size_t d = 0; d + 1 < dumps.size(); ++d) {
                const Dump& A = dumps[d];
                const Dump& B = dumps[d + 1];
                if (B.frame != A.frame + 1) { continue; }
                bool moved = false;
                for (int l = 0; l < 4; ++l) { moved = moved || A.centers[l].x != B.centers[l].x || A.centers[l].y != B.centers[l].y || A.centers[l].z != B.centers[l].z; }
                if (!moved) { continue; }
                const uint32_t n = CELLS, per = n * n * n;
                if (A.v.size() < size_t(12) * per * 4 || B.v.size() < size_t(12) * per * 4) { break; }
                auto pmod = [](int32_t a, int32_t m) { return ((a % m) + m) % m; };
                const float a0 = PI_F * (SKY + GROUND) * 0.5f, a1y = PI_F * (SKY - GROUND) * 0.5f;
                uint32_t kept = 0, keptBad = 0, fresh[4] = { 0, 0, 0, 0 }, coarse = 0, ambient = 0, freshBad = 0;
                int32_t loA[4][3], loB[4][3];
                for (int l = 0; l < 4; ++l) {
                    const float size = 0.5f * float(1 << l);
                    const vec3 ca = A.centers[l], cb = B.centers[l];
                    const float va[3] = { ca.x, ca.y, ca.z }, vb[3] = { cb.x, cb.y, cb.z };
                    for (int a = 0; a < 3; ++a) {
                        loA[l][a] = int32_t(std::lround(va[a] / size)) - int32_t(n / 2);
                        loB[l][a] = int32_t(std::lround(vb[a] / size)) - int32_t(n / 2);
                    }
                }
                for (int l = 0; l < 4; ++l) {
                    for (uint32_t z = 0; z < n; ++z) for (uint32_t y = 0; y < n; ++y) for (uint32_t x = 0; x < n; ++x) {
                        const int32_t t[3] = { int32_t(x), int32_t(y), int32_t(z) };
                        int32_t kA[3], kB[3];
                        bool same = true;
                        for (int a = 0; a < 3; ++a) {
                            kA[a] = loA[l][a] + pmod(t[a] - pmod(loA[l][a], int32_t(n)), int32_t(n));
                            kB[a] = loB[l][a] + pmod(t[a] - pmod(loB[l][a], int32_t(n)), int32_t(n));
                            same = same && kA[a] == kB[a];
                        }
                        const size_t idx = (size_t(z) * n + y) * n + x;
                        bool cellBad = false;
                        if (same) {
                            ++kept;
                            for (int c = 0; c < 3; ++c) for (int k = 0; k < 4; ++k) {
                                const size_t o = ((size_t(l) * 3 + c) * per + idx) * 4 + k;
                                cellBad = cellBad || A.v[o] != B.v[o];
                            }
                            keptBad += cellBad ? 1 : 0;
                            continue;
                        }
                        ++fresh[l];
                        // 바로 굵은 계단에서 이 칸 가운데를 덮는 칸(바닥 나눗셈), 없으면 반구 환경광
                        bool useCoarse = l + 1 < 4;
                        size_t cidx = 0;
                        if (useCoarse) {
                            int32_t T[3];
                            for (int a = 0; a < 3; ++a) {
                                const int32_t K = kB[a] >= 0 ? kB[a] / 2 : -((-kB[a] + 1) / 2);
                                useCoarse = useCoarse && K >= loB[l + 1][a] && K < loB[l + 1][a] + int32_t(n);
                                T[a] = pmod(K, int32_t(n));
                            }
                            cidx = (size_t(T[2]) * n + T[1]) * n + T[0];
                        }
                        (useCoarse ? coarse : ambient) += 1;
                        for (int c = 0; c < 3; ++c) for (int k = 0; k < 4; ++k) {
                            const float got = B.v[((size_t(l) * 3 + c) * per + idx) * 4 + k];
                            const float want = useCoarse ? B.v[((size_t(l + 1) * 3 + c) * per + cidx) * 4 + k] : k == 0 ? a0 : k == 2 ? a1y : 0.0f;
                            cellBad = cellBad || std::abs(got - want) > (useCoarse ? 0.0f : 1e-3f * std::abs(want) + 1e-4f);
                        }
                        freshBad += cellBad ? 1 : 0;
                    }
                }
                invOk = keptBad == 0 && freshBad <= 1 && fresh[0] > 0 && fresh[3] > 0 && coarse > 0 && ambient > 0;
                YR_LOG("[probeconv] invalidation frames %u->%u: kept %u (changed %u), new per level %u %u %u %u (from coarse %u, ambient %u), new not matching %u (allow 1 - updated) %s\n",
                       A.frame, B.frame, kept, keptBad, fresh[0], fresh[1], fresh[2], fresh[3], coarse, ambient, freshBad, invOk ? "ok" : "WRONG");
                break;
            }
            if (!invOk) { YR_LOG("[probeconv] invalidation: %zu dumps\n", dumps.size()); }
            ok = ok && invOk;

            // 외부
            double extDiff = 0.0, refTotal = 0.0;
            for (size_t i = 0; i < refImage.size() && extCount; ++i) {
                extDiff += std::abs(extSum[i] / extCount - refImage[i]);
                refTotal += refImage[i];
            }
            const float extError = refTotal > 0.0 ? float(extDiff / refTotal) : 1.0f;
            const bool extOk = externalOk && calibOk && externalRuns > 0 && extCount == LAST - EXT_AVG + 1 && instanceIds[0] != 0xFFFFFFFFu
                && instanceIds[1] != 0xFFFFFFFFu && instanceIds[2] != 0xFFFFFFFFu && extError <= TOL_EXTERNAL;
            YR_LOG("[probeconv] external tracer: %u runs, %u frames averaged, error vs ray query reference %.4f (allow %.2f) %s\n", externalRuns, extCount,
                   double(extError), double(TOL_EXTERNAL), extOk ? "ok" : "WRONG");
            ok = ok && extOk;
            YR_LOG("[probeconv] memory %llu bytes (external reference knobs), rays per frame %u\n", (unsigned long long)probe.memorySize(), probe.rayCount());
            return ok;
        }
    }

    GpuTestBlock* createProbeConvBlock() { return new ProbeConvBlock; }
}
