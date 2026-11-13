// rtmaskperf 블록(spec-09d RTD-c·축 7 측정): 직접광 그림자 판별 프레임 시간·프레임당 광선 수·메모리. 시간은 통과 기준 없는 실측이고
// (probeperf 꼴), 광선 수는 미리 거름 검사가 있습니다. 해상도는 시험 틀 --size(1080p 측정은 --size 1920x1080, Release 로 잼).
//   판    YR_RTMASKPERF_MODE = map(LitShadowMode::SHADOW_MAP) | inline(RAY_QUERY — 방향광만 광선, 스폿은 그림자 맵) | mask(RAY_MASK, 기본).
//         LitPipeline 셋이면 패스 종류 상한(SCENE_PASS_MAX)을 넘어 한 실행에 판 하나입니다.
//         판별 아틀라스 노드 갈래(spec-09d 축 5): map·inline 은 ShadowAtlas 노드(아틀라스 4096² — 방향광 캐스케이드 2048² + 스폿 칸 512² 31 개)를
//         만들어 주 패스의 선행으로 걸고, mask 는 아틀라스·그림자 보기를 만들지 않습니다(마스크 판은 그림자 종류가 없음 — 머티리얼이 아틀라스
//         깊이 조리법을 받지 않고 조명이 아틀라스를 읽지 않음). mask 그래프는 깊이·법선 선행 → RayShadowMask(빌더 뒤) → 주 패스.
//   장면  바닥(y = 0, 100 × 100) + 상자 YR_RTMASKPERF_SCATTER(기본 2000)개(x ∈ [−30, 30], z ∈ [0, 60], STATIC), 방향광 하나 + 스폿 31 개
//         (8 × 4 격자, 높이 6, 아래를 봄, 범위 30·바깥 각 1.3 — 화면 대부분에 여러 스폿이 닿는 무거운 쪽). 빛 수 1 = 방향광만, 8 = 방향광 + 스폿 7, 32 = 모두(구성마다 씬에 넣고 빼며, 아틀라스 칸도 같이).
//         모든 빛에 광선 그림자 표시.
//   구성  빛 1·8·32 마다 map·inline 은 하나, mask 는 FULL·HALF·QUARTER 셋. mask 는 미리 거름 검사 둘을 덧붙임:
//         dark       빛 32, 모든 빛 세기 0 → 광선 0 이어야 함.
//         unflagged  빛 32, 광선 그림자 표시 모두 끔 → 광선 0 이어야 함.
//         model      빛 32, 표시는 방향광 + 짝수 번 스폿만(15 개 표시 끔 — 묶기가 빛 번호에 맞아야 함), FULL. CPU 기준 모형
//                    (tests/unit/raymask/yr_raymask_model.h, spec-09d 축 7 "CPU 단위 시험")이 엔진 깊이·법선 선행의 리드백(깊이 D32·
//                    법선 팔면체 RG16F)과 블록 빛 값으로 센 광선 수 = 세기 판 카운터(|차| ≤ 모형 / 1000 + 16 — 경계의 float 차).
//         그 밖의 mask 구성은 광선 ≤ 마스크 텍셀 × 빛 수, 빛 1 은 광선 > 0.
//   시간  구성마다 PHASE 프레임: 앞 WARM 은 빼고(자원·아틀라스 첫 그림) TIMED 프레임의 벽시계(probeperf 와 같음 — GPU 타임스탬프는 엔진에
//         없음, 처리량 = 구간 끝 1×1 자기 읽기 콜백 시각 − 시작 시각 / 프레임 수, 읽기 한 번 지연이 덤으로 붙음). 그 뒤 세기를 켜고
//         (RayShadowMask::setRayCounting) 이어진 두 프레임 앞에서 누적 카운터를 읽어 차 = 한 프레임의 광선 수(시간 구간에는 세기 꺼짐).
//         inline 의 광선 수는 조명 셰이더 안이라 세지 않습니다(— 로 냄).
//   찍을 프레임은 구성 수 × PHASE 뒤(시작 로그가 알림). 결과는 끝(passed)에 YR_LOG 로 냅니다.
// RAY_QUERY 가 없는 백엔드는 inline·mask 를 건너뜁니다(map 은 돎).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ray_shadow_mask.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/math/yr_projection.h"
#include "../unit/raymask/yr_raymask_model.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        constexpr uint32_t WARM = 20, TIMED = 120, PHASE = WARM + TIMED + 4;
        constexpr uint32_t SPOTS = 31, ATLAS = 4096, CASCADE = 2048, CELL = 512;

        struct Vtx { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };

        enum class Mode { MAP, INLINE, MASK };
        enum class Cull { NONE, DARK, UNFLAGGED, MODEL };

        class RtMaskPerfBlock final : public GpuTestBlock {
            struct Config {
                char name[24];
                uint32_t lights;
                RayShadowMaskResolution resolution;
                Cull cull;
                std::chrono::steady_clock::time_point start;
                double msPerFrame = 0;
                uint32_t counter[2] = { 0, 0 };
                uint32_t counted = 0;     // 읽은 카운터 수(2 면 광선 수가 있음)
                uint32_t texels = 0;      // 마스크 텍셀 수
                uint64_t bytes = 0;       // 마스크 노드 또는 아틀라스
                uint64_t modelRays = 0;   // model 구성: CPU 모형이 센 광선
                bool modeled = false;
                bool done = false;
            };
            struct Own { RtMaskPerfBlock* self; uint32_t config; int slot; };   // slot −1 = 시간, 0·1 = 카운터, 2 = 깊이, 3 = 법선(model)

        public:
            ~RtMaskPerfBlock() override {
                if (preNode) { view.removeTarget(preNode.get()); }
                if (mainNode) { view.removeTarget(mainNode.get()); }
                view.setRayShadowMask(nullptr);
                mask.setAccel(nullptr);
                atlas.clearTarget();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                const char* m = std::getenv("YR_RTMASKPERF_MODE");
                mode = !m || !m[0] || std::strcmp(m, "mask") == 0 ? Mode::MASK : std::strcmp(m, "inline") == 0 ? Mode::INLINE
                     : std::strcmp(m, "map") == 0 ? Mode::MAP : Mode(255);
                if (mode != Mode::MAP && mode != Mode::INLINE && mode != Mode::MASK) { YR_LOG("[rtmaskperf] bad YR_RTMASKPERF_MODE \"%s\" (map·inline·mask)\n", m); return false; }
                if (mode != Mode::MAP && !Graphics::supports(GfxFeature::RAY_QUERY)) {
                    skipped = true;
                    YR_LOG("[rtmaskperf] no RAY_QUERY — %s skipped\n", modeName());
                    return true;
                }
                const char* sc = std::getenv("YR_RTMASKPERF_SCATTER");
                scatter = sc && sc[0] ? uint32_t(std::strtoul(sc, nullptr, 10)) : 2000u;
                const uint32_t counts[3] = { 1, 8, 32 };
                const RayShadowMaskResolution res[3] = { RayShadowMaskResolution::FULL, RayShadowMaskResolution::HALF, RayShadowMaskResolution::QUARTER };
                const char* resName[3] = { "full", "half", "quarter" };
                for (uint32_t c : counts) {
                    for (uint32_t r = 0; r < (mode == Mode::MASK ? 3u : 1u); ++r) {
                        Config k{};
                        std::snprintf(k.name, sizeof(k.name), mode == Mode::MASK ? "L%u %s" : "L%u", c, resName[r]);
                        k.lights = c;
                        k.resolution = res[r];
                        k.cull = Cull::NONE;
                        configs.push_back(k);
                    }
                }
                if (mode == Mode::MASK) {
                    for (Cull cull : { Cull::DARK, Cull::UNFLAGGED, Cull::MODEL }) {
                        Config k{};
                        std::snprintf(k.name, sizeof(k.name), cull == Cull::DARK ? "L32 dark" : cull == Cull::UNFLAGGED ? "L32 unflagged" : "L32 model");
                        k.lights = 32;
                        k.resolution = RayShadowMaskResolution::FULL;
                        k.cull = cull;
                        configs.push_back(k);
                    }
                }
                const LitShadowMode shadowMode = mode == Mode::MAP ? LitShadowMode::SHADOW_MAP : mode == Mode::INLINE ? LitShadowMode::RAY_QUERY : LitShadowMode::RAY_MASK;
                if (!lit.create(LitOutput::HDR, shadowMode)) {
                    YR_LOG("[rtmaskperf] LitPipeline %s (result %u reason %u)\n", modeName(), unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (mode == Mode::MASK && !mask.create()) { YR_LOG("[rtmaskperf] RayShadowMask::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!buildScene() || !buildPasses()) { return false; }
                if (mode != Mode::MASK && (!buildAtlas() || !shadowSlots())) { return false; }
                own.resize(configs.size() * 5);
                YR_LOG("[rtmaskperf] %s %ux%u, %u boxes, configs %zu (capture after frame %zu)\n", modeName(), W, H, scatter, configs.size(),
                       configs.size() * PHASE);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped || frame == 0) { return; }
                const auto now = std::chrono::steady_clock::now();
                const uint32_t n = uint32_t(configs.size());
                const uint32_t p = (frame - 1) / PHASE, in = (frame - 1) % PHASE;
                if (in == 0 && p < n) { apply(configs[p]); }
                if (in == WARM && p < n) { configs[p].start = now; }
                if (in == WARM + TIMED - 1 && p < n) { mainNode->copyColorAfter(0, tiny, 0, 0); }
                if (in == WARM + TIMED && p < n) {
                    own[p * 5] = { this, p, -1 };
                    ++pending;
                    Graphics::readback(tiny, onOwn, &own[p * 5]);
                    if (mode == Mode::MASK && !mask.setRayCounting(true)) { YR_LOG("[rtmaskperf] setRayCounting\n"); failed = true; }
                    if (configs[p].cull == Cull::MODEL) {   // 이 프레임의 깊이·법선 선행(장면이 멈춰 있어 카운터 프레임과 같음)
                        preNode->copyDepthAfter(depthCopy);
                        preNode->copyColorAfter(0, normalCopy, 0, 0);
                    }
                }
                if (in == WARM + TIMED + 1 && p < n && configs[p].cull == Cull::MODEL) {
                    for (int slot = 2; slot < 4; ++slot) {
                        own[p * 5 + 1 + slot] = { this, p, slot };
                        ++pending;
                        Graphics::readback(slot == 2 ? depthCopy : normalCopy, onOwn, &own[p * 5 + 1 + slot]);
                    }
                }
                if (mode == Mode::MASK && (in == WARM + TIMED + 2 || in == WARM + TIMED + 3) && p < n) {
                    const int slot = int(in - (WARM + TIMED + 2));
                    own[p * 5 + 1 + slot] = { this, p, slot };
                    ++pending;
                    Graphics::readback(mask.rayCounter(), 0, 4, onOwn, &own[p * 5 + 1 + slot]);
                    if (slot == 1) {
                        configs[p].texels = mask.maskWidth() * mask.maskHeight();
                        configs[p].bytes = mask.memorySize();
                    }
                }
            }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (skipped) { return true; }
                if (frame <= configs.size() * PHASE) { YR_LOG("[rtmaskperf] capture frame must be after %zu (got %u)\n", configs.size() * PHASE, frame); return false; }
                return true;
            }
            bool busy() const override { return pending > 0; }
            bool passed() const override {
                if (skipped) { return true; }
                YR_LOG("[rtmaskperf] %s %s %ux%u %u boxes  config  ms/frame  rays/frame  rays/texel  MB\n", backendName(), modeName(), W, H, scatter);
                bool all = !failed;
                for (const Config& c : configs) {
                    const double mb = double(mode == Mode::MASK ? c.bytes : uint64_t(ATLAS) * ATLAS * 4) / (1024.0 * 1024.0);
                    if (mode != Mode::MASK) {
                        YR_LOG("[rtmaskperf] %-14s  %8.3f  %10s  %10s  %8.2f\n", c.name, c.msPerFrame, "-", "-", mb);
                        all = all && c.done;
                        continue;
                    }
                    const uint32_t rays = c.counter[1] - c.counter[0];   // 2³² 에서 돎(차는 한 프레임)
                    YR_LOG("[rtmaskperf] %-14s  %8.3f  %10u  %10.3f  %8.2f\n", c.name, c.msPerFrame, rays, c.texels ? double(rays) / double(c.texels) : 0.0, mb);
                    bool ok = c.done && c.counted == 2 && c.texels > 0;
                    if (ok && (c.cull == Cull::DARK || c.cull == Cull::UNFLAGGED) && rays != 0) { YR_LOG("[rtmaskperf] %s: culled config shot %u rays (want 0)\n", c.name, rays); ok = false; }
                    if (ok && uint64_t(rays) > uint64_t(c.texels) * c.lights) { YR_LOG("[rtmaskperf] %s: rays %u > texels × lights\n", c.name, rays); ok = false; }
                    if (ok && c.cull == Cull::NONE && rays == 0) { YR_LOG("[rtmaskperf] %s: no rays\n", c.name); ok = false; }
                    if (ok && c.cull == Cull::MODEL) {
                        const uint64_t g = rays, m = c.modelRays, diff = g > m ? g - m : m - g;
                        YR_LOG("[rtmaskperf] %s: CPU model %llu rays, GPU %u (|diff| %llu)\n", c.name, (unsigned long long)m, rays, (unsigned long long)diff);
                        if (!c.modeled || diff > m / 1000 + 16 || m == 0) { YR_LOG("[rtmaskperf] %s: GPU rays do not match the CPU model\n", c.name); ok = false; }
                    }
                    all = all && ok;
                }
                if (mode != Mode::MASK) { YR_LOG("[rtmaskperf] atlas %ux%u D32 (cascade %u², %u spot cells %u²)\n", ATLAS, ATLAS, CASCADE, SPOTS, CELL); }
                YR_LOG("[rtmaskperf] accel %.2f MB\n", double(accel.memorySize()) / (1024.0 * 1024.0));
                return all;
            }

        private:
            const char* modeName() const { return mode == Mode::MAP ? "map" : mode == Mode::INLINE ? "inline" : "mask"; }

            static void onOwn(const ReadbackResult& r, void* user) {
                Own* o = static_cast<Own*>(user);
                RtMaskPerfBlock* self = o->self;
                --self->pending;
                Config& c = self->configs[o->config];
                if (r.result != GfxResult::OK) { self->failed = true; return; }
                if (o->slot < 0) {
                    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c.start).count();
                    c.msPerFrame = ms / double(TIMED);
                    c.done = true;
                    return;
                }
                if (o->slot >= 2) {   // model 구성의 깊이·법선
                    const size_t texels = size_t(self->W) * self->H;
                    if (r.width != self->W || r.height != self->H || r.size < texels * 4) {
                        YR_LOG("[rtmaskperf] model readback %ux%u size %zu\n", r.width, r.height, r.size);
                        self->failed = true;
                        return;
                    }
                    std::vector<uint32_t>& to = o->slot == 2 ? self->depthWords : self->normalWords;
                    to.resize(texels);
                    std::memcpy(to.data(), r.data, texels * 4);
                    if (!self->depthWords.empty() && !self->normalWords.empty()) { self->runModel(c); }
                    return;
                }
                if (r.size < 4) { self->failed = true; return; }
                std::memcpy(&c.counter[o->slot], r.data, 4);
                ++c.counted;
            }

            /// model 구성(머리말): 깊이·법선 리드백 → 월드 점(보기의 invViewProj·pixelToNdc 와 같은 식 — View3D, ray_shadow_mask_main.glsl)
            /// → 빛마다 RayMaskModel::shoots 를 세어 c.modelRays.
            void runModel(Config& c) {
                const ClipConvention clip = prePassClip;
                const cmat4 proj = perspective<cmat4>(fovY, float(W) / float(H), zNear, zFar, clip);
                cmat4 invProj;
                if (!proj.inverse(&invProj)) { failed = true; return; }
                const cmat4 inv = cam.getGlobalTransform() * invProj;
                const bool zMinus1 = clip == ClipConvention::Z_MINUS1 || clip == ClipConvention::Z_MINUS1_Y_FLIPPED;
                const float kx = 2.0f / float(W), ky = (clip == ClipConvention::STANDARD ? -2.0f : 2.0f) / float(H), kz = zMinus1 ? 2.0f : 1.0f;
                std::vector<RayMaskModelLight> ls(1 + SPOTS);
                ls[0].type = RayMaskModel::DIRECTIONAL;
                ls[0].direction[0] = dirDir.x; ls[0].direction[1] = dirDir.y; ls[0].direction[2] = dirDir.z;
                ls[0].color[0] = 1.0f; ls[0].color[1] = 0.95f; ls[0].color[2] = 0.85f;
                ls[0].intensity = dirIntensity;
                ls[0].flagged = true;
                for (uint32_t i = 0; i < SPOTS; ++i) {
                    RayMaskModelLight& l = ls[1 + i];
                    l.type = RayMaskModel::SPOT;
                    const vec3 pos = spotPosition(i);
                    l.position[0] = pos.x; l.position[1] = pos.y; l.position[2] = pos.z;
                    l.range = spotRange;
                    l.direction[0] = spotDir.x; l.direction[1] = spotDir.y; l.direction[2] = spotDir.z;
                    l.cosOuter = std::cos(spotOuter);
                    const vec3 col = spotColor(i);
                    l.color[0] = col.x; l.color[1] = col.y; l.color[2] = col.z;
                    l.intensity = spotIntensity;
                    l.flagged = modelFlag(i);
                }
                uint64_t rays = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const size_t t = size_t(y) * W + x;
                        float z;
                        std::memcpy(&z, &depthWords[t], 4);
                        if (z <= 0.0f) { continue; }
                        const vec4 h = inv * vec4((float(x) + 0.5f) * kx - 1.0f, (float(y) + 0.5f) * ky - (ky < 0.0f ? -1.0f : 1.0f), z * kz + (1.0f - kz), 1.0f);
                        const float world[3] = { h.x / h.w, h.y / h.w, h.z / h.w };
                        const uint32_t e = normalWords[t];
                        float n[3];
                        RayMaskModel::octDecode(half(uint16_t(e & 0xFFFFu)), half(uint16_t(e >> 16)), n);
                        for (const RayMaskModelLight& l : ls) { rays += RayMaskModel::shoots(l, world, n) ? 1u : 0u; }
                    }
                }
                c.modelRays = rays;
                c.modeled = true;
            }

            static float half(uint16_t hv) {
                const uint32_t sg = hv >> 15, e = (hv >> 10) & 31u, m = hv & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return sg ? -v : v;
            }
            /// model 구성의 스폿 표시(머리말): 짝수 번만.
            static bool modelFlag(uint32_t i) { return (i & 1u) == 0; }
            static vec3 spotPosition(uint32_t i) { return vec3(-21.0f + 6.0f * float(i % 8), 6.0f, 8.0f + 12.0f * float(i / 8)); }
            static vec3 spotColor(uint32_t i) { return vec3(0.5f + 0.5f * float(i % 3 == 0), 0.5f + 0.5f * float(i % 3 == 1), 0.5f + 0.5f * float(i % 3 == 2)); }

            /// 구성 하나를 겁니다: 빛 수(씬·아틀라스 칸 넣고 빼기)·해상도·미리 거름 검사, 세기 끔.
            void apply(const Config& c) {
                for (uint32_t i = 0; i < SPOTS; ++i) {
                    const bool on = i + 1 < c.lights;
                    if (on != spotIn[i]) {
                        if (on) {
                            scene.addLight(&spot[i]);
                            if (mode != Mode::MASK && !atlas.addView(&spotView[i], int(20 + i), float(CASCADE + (i % 4) * CELL), float((i / 4) * CELL), float(CELL), float(CELL))) {
                                YR_LOG("[rtmaskperf] atlas addView %u\n", i);
                                failed = true;
                            }
                        }
                        else {
                            scene.removeLight(&spot[i]);
                            if (mode != Mode::MASK) { atlas.removeView(&spotView[i]); }
                        }
                        spotIn[i] = on;
                    }
                }
                dir.setIntensity(c.cull == Cull::DARK ? 0.0f : dirIntensity);
                dir.setRayShadow(c.cull != Cull::UNFLAGGED);
                for (uint32_t i = 0; i < SPOTS; ++i) {
                    spot[i].setIntensity(c.cull == Cull::DARK ? 0.0f : spotIntensity);
                    spot[i].setRayShadow(c.cull == Cull::MODEL ? modelFlag(i) : c.cull != Cull::UNFLAGGED);
                }
                if (mode == Mode::MASK && (!mask.setResolution(c.resolution) || !mask.setRayCounting(false))) {
                    YR_LOG("[rtmaskperf] %s: setResolution / setRayCounting\n", c.name);
                    failed = true;
                }
            }

            static quat fromZ(const vec3& d) {
                const vec3 z(0, 0, 1);
                const vec3 axis(z.y * d.z - z.z * d.y, z.z * d.x - z.x * d.z, z.x * d.y - z.y * d.x);
                const float s = axis.length(), c = z.dot(d);
                if (s < 1e-6f) { return quat(); }
                return quat::rotation(axis / s, std::atan2(s, c));
            }

            static Mesh makeBox(float h) {
                std::vector<Vtx> vtx;
                std::vector<uint16_t> idx;
                for (int f = 0; f < 6; ++f) {
                    const int a = f / 2;
                    const float sgn = (f & 1) ? -1.0f : 1.0f;
                    float n[3] = { 0, 0, 0 }, u[3] = { 0, 0, 0 }, v[3] = { 0, 0, 0 };
                    n[a] = sgn;
                    u[(a + 1) % 3] = h;
                    v[(a + 2) % 3] = h * sgn;   // (b − a) × (c − a) 가 바깥
                    const uint16_t b = uint16_t(vtx.size());
                    const float su[4] = { -1, 1, 1, -1 }, sv[4] = { -1, -1, 1, 1 };
                    for (int i = 0; i < 4; ++i) {
                        Vtx q{};
                        q.px = n[0] * h + su[i] * u[0] + sv[i] * v[0];
                        q.py = n[1] * h + su[i] * u[1] + sv[i] * v[1];
                        q.pz = n[2] * h + su[i] * u[2] + sv[i] * v[2];
                        q.nx = n[0]; q.ny = n[1]; q.nz = n[2];
                        q.tw = 1;
                        vtx.push_back(q);
                    }
                    const uint16_t qi[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), qi, qi + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(Vtx);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            bool buildScene() {
                {
                    UploadBatch batch;
                    const Vtx fv[4] = {
                        { -50, 0, -20, 0, 1, 0, 0, 0, 0, 0, 0, 1 }, { -50, 0, 80, 0, 1, 0, 0, 1, 0, 0, 0, 1 },
                        { 50, 0, -20, 0, 1, 0, 1, 0, 0, 0, 0, 1 }, { 50, 0, 80, 0, 1, 0, 1, 1, 0, 0, 0, 1 },
                    };
                    const uint16_t fi[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mc;
                    mc.vertices = fv; mc.vertexCount = 4; mc.vertexStride = sizeof(Vtx);
                    mc.indices = fi; mc.indexCount = 6; mc.indexSize = 2;
                    floorMesh = Graphics::createMesh(mc);
                    boxMesh = makeBox(0.4f);
                }
                if (!floorMesh || !boxMesh) { YR_LOG("[rtmaskperf] meshes\n"); return false; }
                if (!mats[0].create(lit, LitMode::SOLID) || !mats[1].create(lit, LitMode::SOLID)) { YR_LOG("[rtmaskperf] materials\n"); return false; }
                mats[0].setBaseColor(vec4(0.6f, 0.6f, 0.6f, 1));
                mats[1].setBaseColor(vec4(0.7f, 0.5f, 0.3f, 1));
                floorItem.setLocalAABB(AABB3D(vec4(-50, -0.01f, -20, 0), vec4(50, 0.01f, 80, 0)));
                floorItem.setMaterial(&mats[0]);
                SceneGeometry g; g.mesh = floorMesh; g.count = 6;
                floorItem.setGeometry(g);
                floorItem.source.attachTo(&floorT);
                scene.add(&floorItem);
                boxT = std::make_unique<Transform3D<>[]>(scatter);
                boxes = std::make_unique<RenderItem3D<>[]>(scatter);
                uint32_t seed = 12345u;
                auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / 16777216.0f; };
                for (uint32_t i = 0; i < scatter; ++i) {
                    boxT[i].setLocalPosition(vec3(-30.0f + 60.0f * rnd(), 0.4f + 1.2f * rnd(), 60.0f * rnd()));
                    boxT[i].setLocalRotation(quat::rotation(vec3(0, 1, 0), 6.28f * rnd()));
                    RenderItem3D<>& it = boxes[i];
                    it.setLocalAABB(AABB3D(vec4(-0.6f, -0.6f, -0.6f, 0), vec4(0.6f, 0.6f, 0.6f, 0)));
                    it.setMaterial(&mats[1]);
                    SceneGeometry bg; bg.mesh = boxMesh; bg.count = 36;
                    it.setGeometry(bg);
                    it.source.attachTo(&boxT[i]);
                    scene.add(&it);
                }
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                dirDir = vec3(0.4f, -0.8f, 0.45f);
                dirDir = dirDir / dirDir.length();
                dirT.setLocalRotation(fromZ(dirDir));
                dir.setType(LightType::DIRECTIONAL);
                dir.setColor(vec3(1.0f, 0.95f, 0.85f));
                dir.setRayShadow(true);
                dir.source.attachTo(&dirT);
                scene.addLight(&dir);
                spotDir = vec3(0.0f, -1.0f, 0.25f) / vec3(0.0f, -1.0f, 0.25f).length();
                for (uint32_t i = 0; i < SPOTS; ++i) {
                    spotT[i].setLocalPosition(spotPosition(i));
                    spotT[i].setLocalRotation(fromZ(spotDir));
                    spot[i].setType(LightType::SPOT);
                    spot[i].setRange(spotRange);
                    spot[i].setSpotAngles(0.4f, spotOuter);
                    spot[i].setColor(spotColor(i));
                    spot[i].setRayShadow(true);
                    spot[i].source.attachTo(&spotT[i]);
                }
                cam.setLocalPosition(vec3(0, 10.0f, -14.0f));
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.45f));
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(fovY, zNear, zFar);
                view.setExposure(0.8f);
                if (mode != Mode::MAP && !accel.setScene(&scene)) { YR_LOG("[rtmaskperf] SceneAccelBuilder::setScene\n"); return false; }
                return true;
            }

            bool buildPasses() {
                RenderPassCreationOptions mo;
                mo.width = W;
                mo.height = H;
                mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                mo.color[0].copySource = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass prePass;
                if (mode == Mode::MASK) {
                    RenderPassCreationOptions pre;
                    pre.width = W;
                    pre.height = H;
                    pre.color[0].format = TextureFormat::RG16_FLOAT;
                    pre.color[0].sampledAfter = true;
                    pre.color[0].copySource = true;   // model 구성
                    pre.depth.format = TextureFormat::D32_FLOAT;
                    pre.depth.store = StoreOp::STORE;
                    pre.depth.sampledAfter = true;
                    pre.depth.copySource = true;
                    prePass = Graphics::createRenderPass(pre);
                    if (!prePass) { YR_LOG("[rtmaskperf] prepass (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    depthCopy = Graphics::createDepthCopyTarget(prePass, CopyTargetKind::BUFFER);
                    normalCopy = Graphics::createColorCopyTarget(prePass, 0, CopyTargetKind::BUFFER);
                    if (!depthCopy || !normalCopy) { YR_LOG("[rtmaskperf] model copy targets (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    prePassClip = prePass.clipConvention();
                    mo.depth.load = LoadOp::LOAD;
                    mo.depth.shareFrom = prePass;
                }
                RenderPass mainPass = Graphics::createRenderPass(mo);
                if (!mainPass) { YR_LOG("[rtmaskperf] main pass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                tiny = Graphics::createColorCopyTarget(mainPass, 0, CopyTargetKind::BUFFER, 1, 1);
                if (!tiny) { YR_LOG("[rtmaskperf] copy target\n"); return false; }
                mainNode = std::make_unique<PassGraph>(mainPass);
                if (mode == Mode::MASK) {
                    preNode = std::make_unique<PassGraph>(prePass);
                    RayShadowMaskInput in;
                    in.depth = prePass.depthTarget();
                    in.normal = prePass.colorTarget(0);
                    view.setRayShadowMask(&mask);
                    if (!mask.setInput(in) || !mask.setAccel(&accel)) { YR_LOG("[rtmaskperf] mask setInput / setAccel\n"); return false; }
                    const ScenePass preKind = lit.depthNormalPrepass(), mainKind = lit.opaque();
                    if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(mainNode.get(), 0, &mainKind, 1)) {
                        YR_LOG("[rtmaskperf] view addTarget\n");
                        return false;
                    }
                    mask.setPredecessor(0, preNode.get());
                    mask.setPredecessor(1, &accel);
                    mainNode->setPredecessor(1, &mask);
                }
                else {
                    if (!view.addTarget(mainNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[rtmaskperf] view addTarget\n"); return false; }
                    mainNode->setPredecessor(-5, &atlasNode);
                    if (mode == Mode::INLINE) { mainNode->setPredecessor(-6, &accel); }
                }
                target->setPredecessor(1, mainNode.get());   // 찍는 패스는 비움(블록 타깃 색은 지움 값)
                return true;
            }

            /// 아틀라스(map·inline 만 — 머리말 "판별 아틀라스 노드 갈래"): 캐스케이드 칸, 스폿 칸은 구성이 빛을 넣을 때 addView.
            bool buildAtlas() {
                RenderPassCreationOptions ao;
                ao.width = ATLAS; ao.height = ATLAS;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                if (!ap) { YR_LOG("[rtmaskperf] atlas pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                atlasNode.setPass(ap);
                atlasTex = ap.depthTarget();
                const ScenePass sk = lit.shadow();
                cascadeView.addScene(&scene);
                cascadeView.setLightsEnabled(false);
                cascadeView.camera.attachTo(&cascadeT);
                for (uint32_t i = 0; i < SPOTS; ++i) {
                    spotView[i].addScene(&scene);
                    spotView[i].setLightsEnabled(false);
                    spotView[i].camera.attachTo(&spotT[i]);
                }
                if (!atlas.setTarget(&atlasNode, 1, &sk, 1) || !atlas.addView(&cascadeView, 10, 0.0f, 0.0f, float(CASCADE), float(CASCADE))) {
                    YR_LOG("[rtmaskperf] atlas setup\n");
                    return false;
                }
                view.setShadowAtlas(&atlasTex);
                return true;
            }

            bool shadowSlots() {
                CsmCascade c;
                if (!csmCascade(cam.getGlobalTransform(), fovY, float(W) / float(H), dirDir, zNear, splitFar, CASCADE, &c)) { YR_LOG("[rtmaskperf] csmCascade\n"); return false; }
                cascadeT.setLocalPosition(c.position);
                cascadeT.setLocalRotation(c.rotation);
                cascadeView.setProjectionMatrix(c.projection);
                ShadowSlot slot;
                slot.viewProj = c.viewProj;
                slot.rect = vec4(0.0f, 0.0f, float(CASCADE) / float(ATLAS), float(CASCADE) / float(ATLAS));
                slot.splitFar = splitFar;
                if (!dir.setShadow(&slot, 1, 0.03f, 0.0f)) { YR_LOG("[rtmaskperf] dir setShadow\n"); return false; }
                const cmat4 proj = perspective<cmat4>(2.0f * spotOuter, 1.0f, 0.2f, spotRange, ClipConvention::STANDARD);
                for (uint32_t i = 0; i < SPOTS; ++i) {
                    spotView[i].setProjectionMatrix(proj);
                    cmat4 inv;
                    if (!spotT[i].getGlobalTransform().affineInverse(&inv)) { YR_LOG("[rtmaskperf] spot inverse\n"); return false; }
                    ShadowSlot s;
                    s.viewProj = proj * inv;
                    s.rect = vec4(float(CASCADE + (i % 4) * CELL) / float(ATLAS), float((i / 4) * CELL) / float(ATLAS), float(CELL) / float(ATLAS), float(CELL) / float(ATLAS));
                    if (!spot[i].setShadow(&s, 1, 0.03f, 0.0f)) { YR_LOG("[rtmaskperf] spot %u setShadow\n", i); return false; }
                }
                return true;
            }

            const float fovY = 0.9f, zNear = 0.1f, zFar = 200.0f, splitFar = 60.0f;
            const float spotRange = 30.0f, spotOuter = 1.3f, spotIntensity = 8.0f, dirIntensity = 2.0f;
            ClipConvention prePassClip = ClipConvention::STANDARD;
            vec3 spotDir;
            std::vector<uint32_t> depthWords, normalWords;   // model 구성 리드백
            CopyTarget depthCopy, normalCopy;
            PassGraph* target = nullptr;
            Mode mode = Mode::MASK;
            uint32_t W = 0, H = 0, scatter = 0, pending = 0;
            bool skipped = false, failed = false;
            bool spotIn[SPOTS]{};
            std::vector<Config> configs;
            std::vector<Own> own;
            Scene3D<> scene;
            View3D view, cascadeView, spotView[SPOTS];
            Transform3D<> cam, floorT, dirT, cascadeT, spotT[SPOTS];
            std::unique_ptr<Transform3D<>[]> boxT;
            std::unique_ptr<RenderItem3D<>[]> boxes;
            RenderItem3D<> floorItem;
            SceneLight<> dir, spot[SPOTS];
            vec3 dirDir;
            Mesh floorMesh, boxMesh;
            LitPipeline lit;
            LitMaterial mats[2];
            SceneAccelBuilder accel;
            RayShadowMask mask;
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            Texture atlasTex;
            std::unique_ptr<PassGraph> preNode, mainNode;
            CopyTarget tiny;
        };
    }

    GpuTestBlock* createRtMaskPerfBlock() { return new RtMaskPerfBlock; }
}
