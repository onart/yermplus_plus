// effectperf 블록(spec-68 FX1e, 측정 — 합격 기준 없음): 파티클 1천·1만·5만 개의 CPU 비용. Release 로 재십시오.
// 앞의 단계 여섯 = 이펙트 둘 × 개수 셋. 파티클 수명 1 초에 초당 N 개를 뿌려, 태어나고 사라지는 것이 있는 채로 N 개쯤이 유지됩니다.
//   light  중력 + 크기·색 곡선
//   heavy  감쇠 + 잡음 바람 + 크기·색 곡선(불꽃 견본과 같은 구성)
// 뒤의 다섯(FX2e)은 띠:
//   ribbon 1천·1만  움직이는 이미터의 리본 하나, 수명 0.4 초의 점이 N 개쯤, 점 사이를 4 로 나눔
//   bolt 100·1천    번개 N 줄기(점 16, 흔들림, 50 ms 마다 새 모양)
//   sub 200         부모 200 개(수명 1 초)가 5 px 마다 꼬리 점 하나, 죽을 때 자식 12 개. batch 는 꼬리 띠와 자식 둘을 합한 것
// 재는 것(단계마다 데우기 30 프레임 뒤 90 프레임의 중앙값/최솟값, ms): update = EffectPlayer::update(1/60 초), batch = EffectBatch2D(띠는 EffectStripBatch2D)::update
// (인스턴스 만들기 + 메시 갱신) + apply, record = 보기의 기록.
#if defined(YR_EFFECT)
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_system.h"
#include "../../src/effect/yr_effect.h"
#include "../../src/effect/yr_effect_draw2d.h"
#include "../../src/effect/yr_effect_strip2d.h"
#include "../../src/scene/yr_sprite.h"

#include <cmath>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = 6, PHASES = 11, WARM = 30, PHASE = 120;
        const uint32_t COUNTS[PHASES] = { 1000, 10000, 50000, 1000, 10000, 50000, 1000, 10000, 100, 1000, 200 };
        const char* const NAMES[PHASES] = { "light", "light", "light", "heavy", "heavy", "heavy", "ribbon", "ribbon", "bolt", "bolt", "sub" };
        constexpr uint32_t RIBBON = 6, BOLT = 8, SUB = 10;

        double median(Array<double> v) {
            if (v.empty()) { return 0; }
            yr::sort(v.begin(), v.end());
            return v[v.size() / 2];
        }
        double minimum(const Array<double>& v) {
            double m = v.empty() ? 0 : v[0];
            for (double x : v) { m = yr::min(m, x); }
            return m;
        }

        class EffectPerfBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~EffectPerfBlock() override {
                if (node) { view.removeTarget(node); node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                EffectSurface2D strip;
                strip.strip = true;
                if (!pipe.create() || !material.create(pipe) || !stripMaterial.create(pipe, strip)) { YR_LOG("[effectperf] pipeline\n"); return false; }
                item.setMaterial(&material);
                stripItem.setMaterial(&stripMaterial);
                if (!view.addScene(&scene) || !view.addTarget(&target, 0, &pipe.pass(), 1)) { YR_LOG("[effectperf] view\n"); return false; }
                target.setRecorder(this);
                return enter(0);
            }

            void update(uint32_t frame) override {
                const uint32_t phase = yr::min((frame - 1) / PHASE, PHASES - 1);
                if (phase != current && !enter(phase)) { failed = true; return; }
                counted = frame <= PHASES * PHASE && (frame - 1) % PHASE >= WARM;
                if (phase == RIBBON || phase == RIBBON + 1) {
                    const float a = float(frame) * 0.1f;
                    player.setPosition(vec3(320.0f + 220.0f * std::cos(a), 200.0f + 120.0f * std::sin(a * 1.7f), 0));
                }
                const auto t0 = TimePoint::now();
                player.update(1000000000ull / 60);
                const auto t1 = TimePoint::now();
                if (phase >= POINTS) {
                    if (!strip.update(player, phase == SUB ? 1 : 0, draw)) { failed = true; }
                    strip.apply(&stripItem);
                }
                if (phase < POINTS || phase == SUB) {
                    if (!batch.update(player, phase == SUB ? 2 : 0)) { failed = true; }
                    batch.apply(&item);
                }
                const auto t2 = TimePoint::now();
                if (!added) { added = scene.add(&item); }
                if (phase == POINTS && !stripAdded) {   // 띠 단계는 앞의 것을 그리지 않음
                    scene.remove(&item);
                    stripAdded = scene.add(&stripItem);
                }
                if (phase == SUB && !subAdded) { subAdded = scene.add(&item); }
                if (!counted) { return; }
                updateMs[phase].pushBack((t1 - t0).seconds() * 1e3);
                batchMs[phase].pushBack((t2 - t1).seconds() * 1e3);
                alive[phase] = player.aliveCount();
                segments[phase] = phase >= POINTS ? strip.count() : 0;
            }

            void record(RenderPass& pass) override {
                const auto t0 = TimePoint::now();
                view.record(pass);
                if (counted) { recordMs[current].pushBack((TimePoint::now() - t0).seconds() * 1e3); }
            }

            bool passed() const override {
                for (uint32_t p = 0; p < PHASES; ++p) {
                    YR_LOG("[effectperf] %-6s %5u: alive %u segments %u  update %.3f/%.3f  batch %.3f/%.3f  record %.3f/%.3f ms (median/min)\n", NAMES[p], COUNTS[p],
                           alive[p], segments[p], median(updateMs[p].clone()), minimum(updateMs[p]), median(batchMs[p].clone()), minimum(batchMs[p]),
                           median(recordMs[p].clone()), minimum(recordMs[p]));
                }
                return !failed && added && stripAdded && subAdded;
            }

        private:
            bool enter(uint32_t phase) {
                current = phase;
                const uint32_t n = COUNTS[phase];
                if (phase >= POINTS) { return enterStrip(phase, n); }
                EffectBuilder b;
                EffectEmitterDesc d;
                d.maxParticles = n + n / 10;
                d.loop = true;
                d.prewarmNs = 1000000000ull;
                d.rate = float(n);
                d.life = 1.0f;
                d.shape = EffectShape::BOX;
                d.center = vec3(320, 200, 0);
                d.half = vec3(300, 140, 0);
                d.direction = EffectValue::range(-2.0f, -1.0f);
                d.speed = EffectValue::range(20.0f, 80.0f);
                d.size = 3.0f;
                d.additive = 0.5f;
                const uint32_t e = b.emitter(d);
                if (phase < 3) { b.force(e, vec3(0, 60, 0)); }
                else {
                    b.drag(e, 1.2f);
                    b.noiseWind(e, vec3(40, 40, 0), 64.0f);
                }
                const EffectKey size[3] = { { 0.0f, 0.4f }, { 0.2f, 1.0f }, { 1.0f, 0.0f } };
                const EffectKey color[2] = { { 0.0f, vec4(1, 0.9f, 0.5f, 1) }, { 1.0f, vec4(0.4f, 0.1f, 0.1f, 0) } };
                b.sizeOverLife(e, EffectValue::curve(size, 3));
                b.colorOverLife(e, EffectValue::curve(color, 2));
                if (b.build(&effects[phase]) != EffectBuilder::Result::OK) { YR_LOG("[effectperf] build %u\n", phase); return false; }
                player.setEffect(&effects[phase]);
                return player.play(1);
            }

            bool enterStrip(uint32_t phase, uint32_t n) {
                EffectBuilder b;
                EffectEmitterDesc d;
                draw = EffectStripDraw2D();
                if (phase < BOLT) {
                    d.maxParticles = n + n / 10;
                    d.loop = true;
                    d.rate = float(n) / 0.4f;
                    d.life = 0.4f;
                    d.size = 8.0f;
                    d.strip = true;
                    b.emitter(d);
                    draw.trail = true;
                }
                else if (phase < SUB) {
                    d.maxParticles = n + n / 10;
                    d.loop = true;
                    d.prewarmNs = 1000000000ull;
                    d.rate = float(n);
                    d.life = 1.0f;
                    d.shape = EffectShape::BOX;
                    d.center = vec3(320, 60, 0);
                    d.half = vec3(300, 40, 0);
                    d.size = 3.0f;
                    b.emitter(d);
                    draw.beam = true;
                    draw.end = vec3(320, 340, 0);
                    draw.jitter = 20.0f;
                    draw.widthJitter = 0.5f;
                    draw.smooth = 1;
                }
                else {
                    d.maxParticles = n + n / 5;
                    d.loop = true;
                    d.prewarmNs = 1000000000ull;
                    d.rate = float(n);
                    d.life = 1.0f;
                    d.shape = EffectShape::BOX;
                    d.center = vec3(320, 200, 0);
                    d.half = vec3(200, 100, 0);
                    d.direction = EffectValue::range(-3.14f, 3.14f);
                    d.speed = EffectValue::range(100.0f, 200.0f);
                    b.emitter(d);
                    EffectEmitterDesc c;
                    c.maxParticles = 8192;
                    c.life = 0.4f;
                    c.size = 3.0f;
                    c.strip = true;
                    b.emitter(c);
                    c.strip = false;
                    c.life = 0.5f;
                    c.direction = EffectValue::range(-3.14f, 3.14f);
                    c.speed = 60.0f;
                    b.emitter(c);
                    EffectSubEmitter r;
                    r.on = EffectSubEvent::DISTANCE;
                    r.emitter = 1;
                    r.perDistance = 0.2f;
                    b.subEmitter(0, r);
                    r.on = EffectSubEvent::DEATH;
                    r.emitter = 2;
                    r.count = 12;
                    b.subEmitter(0, r);
                    draw.trail = true;
                    draw.smooth = 1;
                }
                if (b.build(&effects[phase]) != EffectBuilder::Result::OK) { YR_LOG("[effectperf] build %u\n", phase); return false; }
                player.setEffect(&effects[phase]);
                return player.play(1);
            }

            PassGraph* node = nullptr;
            SpritePipeline pipe;
            EffectMaterial2D material, stripMaterial;
            Effect effects[PHASES];
            EffectPlayer player;
            EffectBatch2D batch;
            EffectStripBatch2D strip;
            EffectStripDraw2D draw;
            RenderItem2D<> item, stripItem;
            Scene2D<> scene;
            View2D view;
            uint32_t current = 0;
            bool counted = false, added = false, stripAdded = false, subAdded = false, failed = false;
            uint32_t alive[PHASES] = {}, segments[PHASES] = {};
            Array<double> updateMs[PHASES], batchMs[PHASES], recordMs[PHASES];
        };
    }

    GpuTestBlock* createEffectPerfBlock() { return new EffectPerfBlock(); }
}
#endif // YR_EFFECT
