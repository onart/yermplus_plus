#include "yr_effect.h"

#include <atomic>
#include <cmath>

#include "../core/yr_algorithm.h"
#include "../core/yr_log.h"
#include "../scene/yr_timeline.h"

namespace yr {

    namespace {
        /// Effect::stamp() 의 다음 번호. 애셋은 작업 스레드에서 짓습니다.
        std::atomic<uint64_t> nextStamp{ 1 };

        constexpr float TAU = 6.28318530717958647692f;
        /// 초당 뿌리기에서 한 개(0.001 개 단위 × ns).
        constexpr uint64_t RATE_ONE = 1000000000000ull;
        constexpr uint64_t NEVER = UINT64_MAX;
        /// 하위 이미터의 띠 번호는 여기서 감김(float 로 정확한 정수까지).
        constexpr uint32_t STRIP_WRAP = 1u << 24;

        /// 파티클 하나가 쓰는 무작위의 쓰임 번호. 모듈 m 은 MODULE + m.
        enum Slot : uint32_t { SHAPE_0, SHAPE_1, SHAPE_2, LIFE, DIRECTION, SPEED, SIZE, ROTATION, SPIN, COLOR, ADDITIVE, USER, MODULE = 32 };

        /// 파티클 하나의 무작위: 쓰임 번호마다 [0, 1).
        class ParticleRandom {
        public:
            ParticleRandom(const Rng& emitter, uint64_t ordinal) : rng(emitter.split(ordinal)) {}
            float operator()(uint32_t slot) {
                rng.seek(slot);
                return float(rng.next() >> 40) * (1.0f / 16777216.0f);
            }
        private:
            Rng rng;
        };

        /// 구운 값 읽기.
        class ValueReader {
        public:
            ValueReader(const Array<float>& curves, EffectValueKind kind, uint32_t curveA, uint32_t curveB, const float* low, const float* high)
                : a(curves.data() + curveA), b(curves.data() + curveB), low(low), high(high), kind(kind) {}
            ValueReader(const Array<float>& curves, const EffectValueData& v) : ValueReader(curves, v.kind, v.curveA, v.curveB, v.low, v.high) {}

            /// 성분 c 의 값. u = 곡선 자리(0~1), r = 무작위.
            float operator()(uint32_t c, float u, float r) const {
                if (kind == EffectValueKind::CONSTANT) { return low[c]; }
                else if (kind == EffectValueKind::RANGE) { return low[c] + (high[c] - low[c]) * r; }
                else if (kind == EffectValueKind::CURVE) { return sample(a, c, u); }
                else if (kind == EffectValueKind::CURVES) {
                    const float x = sample(a, c, u);
                    return x + (sample(b, c, u) - x) * r;
                }
                return 0.0f;   // 빌더가 막음
            }
        private:
            static float sample(const float* table, uint32_t c, float u) {
                const float x = u * float(Effect::CURVE_SAMPLES - 1);
                uint32_t i = uint32_t(x);
                if (i > Effect::CURVE_SAMPLES - 2) { i = Effect::CURVE_SAMPLES - 2; }
                const float* t = table + c * Effect::CURVE_SAMPLES + i;
                const float f = x - float(i);
                return t[0] * (1.0f - f) + t[1] * f;   // 끝(f = 1)에서 마지막 표본 그대로
            }
            const float* a;
            const float* b;
            const float* low;
            const float* high;
            EffectValueKind kind;
        };

        /// 자리가 부드럽게 이어지는 무작위 벡터(값 잡음: 격자 여덟 귀퉁이를 3 차로 이음, 성분마다 −1 ~ 1).
        class NoiseField {
        public:
            /// z 는 0 이상 256 미만으로 감긴 값(256 에서 이음매 없이 되풀이). 격자는 축마다 256 칸이 되풀이됩니다.
            static vec3 at(float x, float y, float z) {
                const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
                // 아주 먼 자리도 정수로 바꿀 수 있게 256 칸 안으로 접습니다.
                const uint32_t ix = uint32_t(fx - std::floor(fx * (1.0f / 256.0f)) * 256.0f) & 255u;
                const uint32_t iy = uint32_t(fy - std::floor(fy * (1.0f / 256.0f)) * 256.0f) & 255u;
                const uint32_t iz = uint32_t(fz - std::floor(fz * (1.0f / 256.0f)) * 256.0f) & 255u;
                const float tx = x - fx, ty = y - fy, tz = z - fz;
                const float sx = tx * tx * (3.0f - 2.0f * tx), sy = ty * ty * (3.0f - 2.0f * ty), sz = tz * tz * (3.0f - 2.0f * tz);
                float r[3] = {};
                for (uint32_t k = 0; k < 8; ++k) {
                    const float w = ((k & 1u) ? sx : 1.0f - sx) * ((k & 2u) ? sy : 1.0f - sy) * ((k & 4u) ? sz : 1.0f - sz);
                    uint32_t h = ((ix + (k & 1u)) & 255u) | (((iy + ((k >> 1) & 1u)) & 255u) << 8) | (((iz + ((k >> 2) & 1u)) & 255u) << 16);
                    h = (h ^ 0x9E3779B9u) * 0x85EBCA6Bu;
                    h = (h ^ (h >> 13)) * 0xC2B2AE35u;
                    h ^= h >> 16;
                    r[0] += w * float(h & 1023u);
                    r[1] += w * float((h >> 10) & 1023u);
                    r[2] += w * float((h >> 20) & 1023u);
                }
                constexpr float SCALE = 2.0f / 1023.0f;
                return vec3(r[0] * SCALE - 1.0f, r[1] * SCALE - 1.0f, r[2] * SCALE - 1.0f);
            }
        };

        /// 유한성 검사.
        class Finite {
        public:
            static bool all(const float* p, uint32_t n) {
                for (uint32_t i = 0; i < n; ++i) { if (!std::isfinite(p[i])) { return false; } }
                return true;
            }
            static bool all(const vec3& v) { return all(v.entry, 3); }
        };
    }

    // ---------------------------------------------------------------- 값

    EffectValue::EffectValue(float v) : low{ v, v, v, v }, high{ v, v, v, v } {}
    EffectValue::EffectValue(const vec4& v) : low{ v.x, v.y, v.z, v.w }, high{ v.x, v.y, v.z, v.w } {}

    EffectValue EffectValue::range(float a, float b) { return range(vec4(a), vec4(b)); }

    EffectValue EffectValue::range(const vec4& a, const vec4& b) {
        EffectValue v(a);
        v.kind = EffectValueKind::RANGE;
        for (uint32_t c = 0; c < 4; ++c) { v.high[c] = b[c]; }
        return v;
    }

    EffectValue EffectValue::curve(const EffectKey* keys, uint32_t n) {
        EffectValue v;
        v.kind = EffectValueKind::CURVE;
        v.first.assign(keys, n);
        return v;
    }

    EffectValue EffectValue::curves(const EffectKey* a, uint32_t na, const EffectKey* b, uint32_t nb) {
        EffectValue v;
        v.kind = EffectValueKind::CURVES;
        v.first.assign(a, na);
        v.second.assign(b, nb);
        return v;
    }

    // ---------------------------------------------------------------- 빌더

    void EffectBuilder::bake(const EffectValue& v, EffectValueData* out) {
        if (v.kind != EffectValueKind::CONSTANT && v.kind != EffectValueKind::RANGE && v.kind != EffectValueKind::CURVE &&
            v.kind != EffectValueKind::CURVES) {
            fail(Result::VALUE);
            return;
        }
        if (!Finite::all(v.low, 4) || !Finite::all(v.high, 4)) { fail(Result::VALUE); return; }
        const Array<EffectKey>* lists[2] = { &v.first, &v.second };
        const uint32_t used = v.kind == EffectValueKind::CURVE ? 1u : v.kind == EffectValueKind::CURVES ? 2u : 0u;
        for (uint32_t l = 0; l < used; ++l) {
            const Array<EffectKey>& keys = *lists[l];
            if (keys.empty()) { fail(Result::CURVE); return; }
            for (size_t i = 0; i < keys.size(); ++i) {
                if (!Finite::all(keys[i].value, 4)) { fail(Result::VALUE); return; }
                if (!(keys[i].t >= 0.0f && keys[i].t <= 1.0f) || (i > 0 && !(keys[i].t > keys[i - 1].t))) { fail(Result::CURVE); return; }
            }
        }
        EffectValueData d;
        d.kind = v.kind;
        for (uint32_t c = 0; c < 4; ++c) {
            d.low[c] = v.low[c];
            d.high[c] = v.high[c];
        }
        for (uint32_t l = 0; l < used; ++l) {
            const Array<EffectKey>& keys = *lists[l];
            const uint32_t at = uint32_t(effect.curves_.size());
            effect.curves_.resize(at + Effect::CURVE_STRIDE);
            size_t k = 0;   // keys[k].t ≤ t 인 마지막 키
            for (uint32_t s = 0; s < Effect::CURVE_SAMPLES; ++s) {
                const float t = float(s) / float(Effect::CURVE_SAMPLES - 1);
                while (k + 1 < keys.size() && keys[k + 1].t <= t) { ++k; }
                float f = 0.0f;
                size_t next = k;
                if (t > keys[k].t && k + 1 < keys.size()) {
                    next = k + 1;
                    f = (t - keys[k].t) / (keys[next].t - keys[k].t);
                }
                for (uint32_t c = 0; c < 4; ++c) {
                    effect.curves_[at + c * Effect::CURVE_SAMPLES + s] = keys[k].value[c] * (1.0f - f) + keys[next].value[c] * f;
                }
            }
            if (l == 0) { d.curveA = at; }
            else { d.curveB = at; }
        }
        *out = d;
    }

    uint32_t EffectBuilder::emitter(const EffectEmitterDesc& desc) {
        const uint32_t index = uint32_t(effect.emitters_.size());
        EffectEmitter e;
        static_cast<EffectEmission&>(e) = desc;
        if (index >= MAX_EMITTERS) { fail(Result::EMITTERS); return index; }
        if (desc.maxParticles == 0 || desc.maxParticles > MAX_PARTICLES) { fail(Result::MAX_COUNT); }
        if (desc.space != EffectSpace::WORLD && desc.space != EffectSpace::LOCAL) { fail(Result::SPACE); }
        if (desc.durationNs < 1000000ull || desc.durationNs > 3600000000000ull || desc.prewarmNs > 60000000000ull) { fail(Result::DURATION); }
        if (!(desc.rate >= 0.0f && desc.rate <= MAX_RATE) || !(desc.perDistance >= 0.0f && desc.perDistance <= MAX_PER_DISTANCE)) { fail(Result::RATE); }
        else { e.rateMilli = uint64_t(double(desc.rate) * 1000.0 + 0.5); }
        if (desc.shape != EffectShape::POINT && desc.shape != EffectShape::CIRCLE && desc.shape != EffectShape::BOX &&
            desc.shape != EffectShape::LINE && desc.shape != EffectShape::CONE) { fail(Result::SHAPE); }
        if (!Finite::all(desc.center) || !Finite::all(desc.half) || !Finite::all(desc.end) || !std::isfinite(desc.radius) ||
            !std::isfinite(desc.angle) || !std::isfinite(desc.spread) || !(desc.innerRadius >= 0.0f && desc.innerRadius <= desc.radius)) { fail(Result::SHAPE); }
        if (desc.edged) {
            e.strip = true;
            const float length = (desc.edgeB - desc.edgeA).length();
            if (!std::isfinite(length) || !(length > 0.0f) || !Finite::all(desc.edgeA) || !Finite::all(desc.edgeB)) { fail(Result::SHAPE); }
        }

        const EffectValue& life = desc.life;
        for (uint32_t i = 0; i < 2 && (life.kind == EffectValueKind::CONSTANT || life.kind == EffectValueKind::RANGE); ++i) {
            const float v = i == 0 ? life.low[0] : life.high[0];
            if (!(v > 0.0f && v <= MAX_LIFE_SECONDS)) { fail(Result::LIFE); }
        }
        for (uint32_t i = 0; i < 2 && (life.kind == EffectValueKind::CURVE || life.kind == EffectValueKind::CURVES); ++i) {
            for (const EffectKey& k : i == 0 ? life.first : life.second) { if (!(k.value[0] > 0.0f && k.value[0] <= MAX_LIFE_SECONDS)) { fail(Result::LIFE); } }
        }
        bake(desc.life, &e.life);
        bake(desc.direction, &e.direction);
        bake(desc.speed, &e.speed);
        bake(desc.size, &e.size);
        bake(desc.rotation, &e.rotation);
        bake(desc.spin, &e.spin);
        bake(desc.color, &e.color);
        bake(desc.additive, &e.additive);
        bake(desc.user, &e.user);
        effect.emitters_.pushBack(e);
        pending.emplaceBack();
        return index;
    }

    void EffectBuilder::burst(uint32_t emitter, uint64_t timeNs, uint32_t count) {
        if (emitter >= pending.size()) { fail(Result::NO_EMITTER); return; }
        if (timeNs > effect.emitters_[emitter].durationNs || count == 0) { fail(Result::BURST); return; }
        if (effect.emitters_[emitter].child) { fail(Result::SUB_EMITTER); return; }
        Array<EffectBurst>& list = pending[emitter].bursts;
        size_t at = list.size();
        while (at > 0 && list[at - 1].timeNs > timeNs) { --at; }
        EffectBurst b;
        b.timeNs = timeNs;
        b.count = count;
        list.insert(list.begin() + at, b);
    }

    void EffectBuilder::subEmitter(uint32_t parent, const EffectSubEmitter& r) {
        if (parent >= pending.size() || r.emitter >= pending.size()) { fail(Result::NO_EMITTER); return; }
        const EffectEmitter& p = effect.emitters_[parent];
        EffectEmitter& c = effect.emitters_[r.emitter];
        if (r.on != EffectSubEvent::BIRTH && r.on != EffectSubEvent::DEATH && r.on != EffectSubEvent::COLLIDE && r.on != EffectSubEvent::DISTANCE) { fail(Result::SUB_EMITTER); return; }
        const bool distance = r.on == EffectSubEvent::DISTANCE;
        if (r.emitter <= parent || c.rateMilli || c.perDistance > 0.0f || !pending[r.emitter].bursts.empty() ||
            (p.space == EffectSpace::WORLD && c.space == EffectSpace::LOCAL) || c.edged || (c.strip && !distance) ||
            (distance ? !(r.perDistance > 0.0f && r.perDistance <= MAX_PER_DISTANCE) : r.count == 0 || r.count > MAX_PARTICLES) ||
            !std::isfinite(r.inheritVelocity) || !(r.inheritColor >= 0.0f && r.inheritColor <= 1.0f) || !(r.minSpeed >= 0.0f) || !std::isfinite(r.minSpeed)) {
            fail(Result::SUB_EMITTER);
            return;
        }
        c.child = true;
        pending[parent].subs.pushBack(r);
    }

    void EffectBuilder::signal(uint64_t timeNs, uint32_t id) {
        Array<EffectSignal>& list = effect.signals_;
        if (list.size() >= MAX_SIGNALS || timeNs > 3600000000000ull) { fail(Result::SIGNAL); return; }
        size_t at = list.size();
        while (at > 0 && list[at - 1].timeNs > timeNs) { --at; }
        EffectSignal s;
        s.timeNs = timeNs;
        s.id = id;
        list.insert(list.begin() + at, s);
    }

    void EffectBuilder::add(uint32_t emitter, const EffectModule& m) {
        if (emitter >= pending.size()) { fail(Result::NO_EMITTER); return; }
        if (!Finite::all(m.p, 12)) { fail(Result::MODULE); return; }
        pending[emitter].modules.pushBack(m);
    }

    void EffectBuilder::force(uint32_t emitter, const vec3& acceleration, EffectFrame frame) {
        if (frame != EffectFrame::EMITTER && frame != EffectFrame::WORLD) { fail(Result::SPACE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::FORCE;
        if (frame == EffectFrame::WORLD) { m.flags |= EffectModule::FLAG_WORLD; }
        for (uint32_t c = 0; c < 3; ++c) { m.p[c] = acceleration[c]; }
        add(emitter, m);
    }

    void EffectBuilder::drag(uint32_t emitter, float amount) {
        if (!(amount >= 0.0f)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::DRAG;
        m.p[0] = amount;
        add(emitter, m);
    }

    void EffectBuilder::speedLimit(uint32_t emitter, float speed) {
        if (!(speed >= 0.0f)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::SPEED_LIMIT;
        m.p[0] = speed;
        add(emitter, m);
    }

    void EffectBuilder::attract(uint32_t emitter, const vec3& point, float strength, float radius, EffectFrame frame) {
        if (frame != EffectFrame::EMITTER && frame != EffectFrame::WORLD) { fail(Result::SPACE); return; }
        if (!(radius >= 0.0f)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::ATTRACT;
        if (frame == EffectFrame::WORLD) { m.flags |= EffectModule::FLAG_WORLD; }
        for (uint32_t c = 0; c < 3; ++c) { m.p[c] = point[c]; }
        m.p[3] = strength;
        m.p[4] = radius;
        add(emitter, m);
    }

    void EffectBuilder::vortex(uint32_t emitter, const vec3& center, float strength, float radius, const vec3& axis, EffectFrame frame) {
        if (frame != EffectFrame::EMITTER && frame != EffectFrame::WORLD) { fail(Result::SPACE); return; }
        const float length = axis.length();
        if (!(radius >= 0.0f) || !(length > 1e-6f) || !std::isfinite(length)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::VORTEX;
        if (frame == EffectFrame::WORLD) { m.flags |= EffectModule::FLAG_WORLD; }
        for (uint32_t c = 0; c < 3; ++c) {
            m.p[c] = center[c];
            m.p[3 + c] = axis[c] / length;
        }
        m.p[6] = strength;
        m.p[7] = radius;
        add(emitter, m);
    }

    void EffectBuilder::noiseWind(uint32_t emitter, const vec3& strength, float scale, float speed) {
        if (!(scale > 1e-3f)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::NOISE_WIND;
        for (uint32_t c = 0; c < 3; ++c) { m.p[c] = strength[c]; }
        m.p[3] = scale;
        m.p[4] = speed;
        add(emitter, m);
    }

    void EffectBuilder::addCollision(uint32_t emitter, EffectModule m, const EffectBounce& b) {
        if (b.frame != EffectFrame::EMITTER && b.frame != EffectFrame::WORLD) { fail(Result::SPACE); return; }
        if (!(b.bounce >= 0.0f && b.bounce <= 1.0f) || !(b.friction >= 0.0f && b.friction <= 1.0f) || !(b.radius >= 0.0f)) { fail(Result::MODULE); return; }
        if (b.frame == EffectFrame::WORLD) { m.flags |= EffectModule::FLAG_WORLD; }
        if (b.kill) { m.flags |= EffectModule::FLAG_KILL; }
        m.p[6] = b.bounce;
        m.p[7] = b.friction;
        m.p[8] = b.radius;
        add(emitter, m);
    }

    void EffectBuilder::collidePlane(uint32_t emitter, const vec3& point, const vec3& normal, const EffectBounce& bounce) {
        const float length = normal.length();
        if (!(length > 1e-6f) || !std::isfinite(length)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::COLLIDE_PLANE;
        for (uint32_t c = 0; c < 3; ++c) {
            m.p[c] = point[c];
            m.p[3 + c] = normal[c] / length;
        }
        addCollision(emitter, m, bounce);
    }

    void EffectBuilder::collideCircle(uint32_t emitter, const vec3& center, float radius, bool inside, const EffectBounce& bounce) {
        // 안에 가두는 원은 파티클보다 커야 합니다.
        if (!(radius > 0.0f) || (inside && !(radius > bounce.radius))) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::COLLIDE_CIRCLE;
        if (inside) { m.flags |= EffectModule::FLAG_INSIDE; }
        for (uint32_t c = 0; c < 3; ++c) { m.p[c] = center[c]; }
        m.p[3] = radius;
        addCollision(emitter, m, bounce);
    }

    void EffectBuilder::collideBox(uint32_t emitter, const vec3& center, const vec3& half, float angle, const EffectBounce& bounce) {
        if (!(half.x > 0.0f) || !(half.y > 0.0f) || !(half.z >= 0.0f)) { fail(Result::MODULE); return; }
        EffectModule m;
        m.kind = EffectModuleKind::COLLIDE_BOX;
        for (uint32_t c = 0; c < 3; ++c) {
            m.p[c] = center[c];
            m.p[3 + c] = half[c];
        }
        m.p[9] = angle;
        addCollision(emitter, m, bounce);
    }

    void EffectBuilder::addValue(uint32_t emitter, EffectModuleKind kind, const EffectValue& v) {
        EffectValueData d;
        bake(v, &d);
        EffectModule m;
        m.kind = kind;
        m.flags = uint32_t(d.kind) & EffectModule::VALUE_MASK;
        m.curveA = d.curveA;
        m.curveB = d.curveB;
        for (uint32_t c = 0; c < 4; ++c) {
            m.p[c] = d.low[c];
            m.p[4 + c] = d.high[c];
        }
        add(emitter, m);
    }

    void EffectBuilder::sizeOverLife(uint32_t emitter, const EffectValue& scale) { addValue(emitter, EffectModuleKind::SIZE_OVER_LIFE, scale); }
    void EffectBuilder::colorOverLife(uint32_t emitter, const EffectValue& color) { addValue(emitter, EffectModuleKind::COLOR_OVER_LIFE, color); }
    void EffectBuilder::rotationOverLife(uint32_t emitter, const EffectValue& speed) { addValue(emitter, EffectModuleKind::ROTATION_OVER_LIFE, speed); }
    void EffectBuilder::frameOverLife(uint32_t emitter, const EffectValue& frame) { addValue(emitter, EffectModuleKind::FRAME_OVER_LIFE, frame); }
    void EffectBuilder::dissolveOverLife(uint32_t emitter, const EffectValue& amount) { addValue(emitter, EffectModuleKind::DISSOLVE_OVER_LIFE, amount); }

    EffectBuilder::Result EffectBuilder::build(Effect* out) {
        if (effect.emitters_.empty()) { fail(Result::EMITTERS); }
        for (const EffectEmitter& e : effect.emitters_) { if (e.loop && !e.child && e.durationNs > effect.signalPeriod_) { effect.signalPeriod_ = e.durationNs; } }
        if (effect.signalPeriod_ && !effect.signals_.empty() && effect.signals_.back().timeNs > effect.signalPeriod_) { fail(Result::SIGNAL); }
        const Result result = error;
        if (result == Result::OK) {
            for (size_t i = 0; i < pending.size(); ++i) {
                EffectEmitter& e = effect.emitters_[i];
                e.firstModule = uint32_t(effect.modules_.size());
                e.moduleCount = uint32_t(pending[i].modules.size());
                for (const EffectModule& m : pending[i].modules) { effect.modules_.pushBack(m); }
                e.firstBurst = uint32_t(effect.bursts_.size());
                e.burstCount = uint32_t(pending[i].bursts.size());
                for (const EffectBurst& b : pending[i].bursts) { effect.bursts_.pushBack(b); }
                e.firstSub = uint32_t(effect.subs_.size());
                e.subCount = uint32_t(pending[i].subs.size());
                for (const EffectSubEmitter& r : pending[i].subs) { effect.subs_.pushBack(r); }
            }
            effect.stamp_ = nextStamp.fetch_add(1, std::memory_order_relaxed);
            *out = static_cast<Effect&&>(effect);
        }
        effect = Effect();
        pending.clear();
        error = Result::OK;
        return result;
    }

    // ---------------------------------------------------------------- 재생기

    void EffectPlayer::setEffect(const Effect* effect) {
        def = effect;
        states.clear();
        playing = started = done = false;
        timeNs = speedCarry = 0;
        hits.clear();
        signalling = stopped = byClip = false;
        lost = 0;
        stamp = 0;
        if (!def) { return; }
        stamp = def->stamp();
        hits.reserve(def->signals().size() * 2);
        states.resize(def->emitters().size());
        for (size_t i = 0; i < states.size(); ++i) {
            const EffectEmitter& e = def->emitters()[i];
            State& s = states[i];
            s.particles.capacity_ = e.maxParticles;
            s.particles.columns_ = s.particles.subColumn_ = uint32_t(e.strip ? EffectColumn::STRIP_COUNT : EffectColumn::COUNT);
            for (uint32_t r = 0; r < e.subCount; ++r) { if (def->subEmitters()[e.firstSub + r].on == EffectSubEvent::DISTANCE) { s.particles.columns_ += TRAIL_COUNT; } }
            if (e.child) { s.queue.reserve(size_t(e.maxParticles) + SUB_QUEUE); }
            s.particles.floats_.resize(size_t(e.maxParticles) * s.particles.columns_);
            s.particles.ints_.resize(size_t(e.maxParticles) * 3);
            s.survivors.resize(e.maxParticles);
            for (uint32_t m = 0; m < e.moduleCount; ++m) {
                const EffectModuleKind k = def->modules()[e.firstModule + m].kind;
                if (k == EffectModuleKind::SIZE_OVER_LIFE) { s.resetSize = true; }
                if (k == EffectModuleKind::COLOR_OVER_LIFE) { s.resetColor = true; }
            }
        }
    }

    bool EffectPlayer::play(uint64_t seed_) {
        if (!def) { return false; }
        if (stamp != def->stamp()) { setEffect(def); }
        seed = seed_;
        const Rng root(seed);
        for (size_t i = 0; i < states.size(); ++i) {
            State& s = states[i];
            s.particles.count_ = 0;
            s.random = root.split(i);
            s.clockNs = s.cycleNs = s.rateCarry = 0;
            s.distanceCarry = 0.0;
            s.emitted = s.dropped = 0;
            s.active = s.fresh = !def->emitters()[i].child;
            s.torn = true;
            s.queue.clear();
            s.killed = false;
            s.pathLength = 0.0;
            s.strips = 0;
        }
        timeNs = speedCarry = signalNs = lost = 0;
        nextSignal = 0;
        hits.clear();
        signalling = !def->signals().empty();
        playing = true;
        started = done = stopped = byClip = false;
        return true;
    }

    bool EffectPlayer::follow(const TimelinePlayer& timeline, uint32_t id, uint64_t seed_) {
        const TimelineHit* start = nullptr;
        for (const TimelineHit& h : timeline.hits()) { if (h.id == id && h.kind != TimelineHit::Kind::EXIT) { start = &h; } }
        const bool played = start && play(seed_);
        if (played) { byClip = start->kind == TimelineHit::Kind::ENTER; }
        if (!byClip || stopped) { return played; }
        const Timeline* t = timeline.timeline();
        for (uint32_t i = 0; t && i < t->instanceCount(); ++i) {
            const Array<TimelineClip>& clips = t->instance(i)->clips();
            for (uint32_t c = 0; c < clips.size(); ++c) { if (clips[c].id == id && timeline.clipActive(i, c)) { return played; } }
        }
        stop();
        return played;
    }

    void EffectPlayer::stop() noexcept {
        for (State& s : states) { s.active = s.fresh = false; }
        signalling = false;
        stopped = true;
    }

    void EffectPlayer::clear() noexcept {
        stop();
        for (State& s : states) { s.particles.count_ = 0; }
    }

    void EffectPlayer::setSpeed(int32_t speed) {
        if (speed < 0) {
            YR_DEBUG_ALERT("effect: 재생 속도가 음수");
            return;
        }
        speedFixed = speed;
    }

    void EffectPlayer::setPosition(const vec3& p) {
        if (!Finite::all(p)) {
            YR_DEBUG_ALERT("effect: 자리가 유한하지 않음");
            return;
        }
        target = p;
    }

    void EffectPlayer::setTarget(const vec3& p) {
        if (!Finite::all(p)) {
            YR_DEBUG_ALERT("effect: 표적이 유한하지 않음");
            return;
        }
        aim = p;
        aimed = true;
    }

    void EffectPlayer::warp(const vec3& p) {
        if (!Finite::all(p)) {
            YR_DEBUG_ALERT("effect: 자리가 유한하지 않음");
            return;
        }
        for (uint32_t i = 0; i < states.size(); ++i) {   // LOCAL 부모가 WORLD 에 남기는 꼬리: 옮긴 곳에서 새 띠로
            const EffectEmitter& e = def->emitters()[i];
            EffectParticles& q = states[i].particles;
            float* f = q.floats_.data() + size_t(q.subColumn_) * q.capacity_;
            for (uint32_t r = 0; r < e.subCount; ++r) {
                const EffectSubEmitter& rule = def->subEmitters()[e.firstSub + r];
                if (rule.on != EffectSubEvent::DISTANCE) { continue; }
                State& c = states[rule.emitter];
                for (uint32_t k = 0; k < q.count_ && e.space == EffectSpace::LOCAL && def->emitters()[rule.emitter].space == EffectSpace::WORLD; ++k) {
                    for (uint32_t a = 0; a < 3; ++a) { f[(LAST_X + a) * size_t(q.capacity_) + k] += p[a] - previous[a]; }
                    c.strips = c.strips % STRIP_WRAP + 1;
                    f[TRAIL_STRIP * size_t(q.capacity_) + k] = float(c.strips);
                }
                f += size_t(TRAIL_COUNT) * q.capacity_;
            }
        }
        previous = target = p;
        warped = true;
        for (State& s : states) { s.torn = true; }
    }

    void EffectPlayer::setRotation(const quat& q) {
        const float n = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (!std::isfinite(n) || !(n > 1e-12f)) {
            YR_DEBUG_ALERT("effect: 회전이 유한하지 않거나 0");
            return;
        }
        const float s = 2.0f / n;
        rotation.x = vec3(1.0f - s * (q.y * q.y + q.z * q.z), s * (q.x * q.y + q.w * q.z), s * (q.x * q.z - q.w * q.y));
        rotation.y = vec3(s * (q.x * q.y - q.w * q.z), 1.0f - s * (q.x * q.x + q.z * q.z), s * (q.y * q.z + q.w * q.x));
        rotation.z = vec3(s * (q.x * q.z + q.w * q.y), s * (q.y * q.z - q.w * q.x), 1.0f - s * (q.x * q.x + q.y * q.y));
    }

    void EffectPlayer::setAngle(float radians) {
        if (!std::isfinite(radians)) {
            YR_DEBUG_ALERT("effect: 각이 유한하지 않음");
            return;
        }
        const float c = std::cos(radians), s = std::sin(radians);
        rotation.x = vec3(c, s, 0);
        rotation.y = vec3(-s, c, 0);
        rotation.z = vec3(0, 0, 1);
    }

    uint32_t EffectPlayer::aliveCount() const noexcept {
        uint32_t n = 0;
        for (const State& s : states) { n += s.particles.count_; }
        return n;
    }

    void EffectPlayer::stepSignals(uint64_t ns) {
        const Array<EffectSignal>& list = def->signals();
        const uint64_t period = def->signalPeriod();
        while (signalling) {
            for (; nextSignal < list.size() && list[nextSignal].timeNs <= signalNs; ++nextSignal) {
                if (hits.size() < MAX_HITS) { hits.pushBack(list[nextSignal]); }
                else { ++lost; }
            }
            if (period == 0 && nextSignal == list.size()) { signalling = false; }
            else if (period != 0 && signalNs == period) {   // 끝 = 다음 바퀴의 0
                signalNs = 0;
                nextSignal = 0;
            }
            else if (ns == 0) { return; }
            else {
                const uint64_t segment = period != 0 && period - signalNs < ns ? period - signalNs : ns;
                signalNs += segment;
                ns -= segment;
            }
        }
    }

    void EffectPlayer::update(uint64_t dtNs) {
        hits.clear();
        if (def && stamp != def->stamp()) {
            const bool restart = playing && !stopped, ended = done || playing, clip = byClip;
            const uint64_t again = seed;
            setEffect(def);
            if (restart) {
                play(again);
                byClip = clip;
            }
            else { done = ended; }
        }
        if (!playing || paused || !started || warped) {
            previousRotation = rotation;
            warped = false;
        }
        if (!playing || paused) {
            previous = target;
            return;
        }
        // 지난 자세 → 이 자세의 축과 각.
        turnAngle = 0.0f;
        const Basis& a = previousRotation;
        const vec3 turn = (a.x.cross(rotation.x) + a.y.cross(rotation.y) + a.z.cross(rotation.z)) * 0.5f;   // 길이 = 각의 sin
        const float si = turn.length(), co = (a.x.dot(rotation.x) + a.y.dot(rotation.y) + a.z.dot(rotation.z) - 1.0f) * 0.5f;
        if (si > 1e-6f) {
            turnAxis = turn * (1.0f / si);
            turnAngle = std::atan2(si, co);
        }
        if (!started) {
            started = true;
            previous = target;
            uint64_t shared = 0;   // 하위 이미터와 얽힌 것은 함께 돌림
            for (const EffectEmitter& e : def->emitters()) { if (e.subCount && !e.child && e.prewarmNs > shared) { shared = e.prewarmNs; } }
            while (shared > 0) {
                const uint64_t ns = shared < STEP_NS ? shared : STEP_NS;
                for (uint32_t i = 0; i < states.size(); ++i) {
                    const EffectEmitter& e = def->emitters()[i];
                    const uint64_t rest = shared - ns;
                    if (e.child) { step(i, ns, target, target); }
                    else if (e.subCount && e.prewarmNs > rest) { step(i, e.prewarmNs - rest < ns ? e.prewarmNs - rest : ns, target, target); }
                }
                shared -= ns;
            }
            for (uint32_t i = 0; i < states.size(); ++i) {
                uint64_t left = def->emitters()[i].subCount || def->emitters()[i].child ? 0 : def->emitters()[i].prewarmNs;
                while (left > 0) {
                    const uint64_t ns = left < STEP_NS ? left : STEP_NS;
                    step(i, ns, target, target);
                    left -= ns;
                }
            }
        }
        // 1 시간 × 2^31 은 64 비트를 넘으므로 정수부·소수부를 나눠 곱합니다.
        uint64_t ns = dtNs < MAX_UPDATE_NS ? dtNs : MAX_UPDATE_NS;
        const uint64_t whole = uint64_t(speedFixed) >> 16, part = (uint64_t(speedFixed) & 0xFFFFu) * ns + speedCarry;
        speedCarry = part & 0xFFFFu;
        ns = whole * ns + (part >> 16);
        if (ns > MAX_UPDATE_NS) { ns = MAX_UPDATE_NS; }

        updateNs = ns;
        uint64_t steps = (ns + STEP_NS - 1) / STEP_NS;
        if (steps < 1) { steps = 1; }
        if (steps > MAX_STEPS) { steps = MAX_STEPS; }
        uint64_t at = 0;
        vec3 from = previous;
        for (uint64_t k = 1; k <= steps; ++k) {
            const uint64_t next = ns / steps * k + ns % steps * k / steps;
            const vec3 to = k == steps ? target : lerp(previous, target, float(double(next) / double(ns)));
            stepAt = at;
            for (uint32_t i = 0; i < states.size(); ++i) { step(i, next - at, from, to); }
            at = next;
            from = to;
        }
        previous = target;
        previousRotation = rotation;
        timeNs += ns;
        stepSignals(ns);

        done = !signalling;
        for (const State& s : states) { if (s.active || s.particles.count_ > 0) { done = false; } }
        if (done) { playing = false; }
    }

    vec3 EffectPlayer::toChild(uint32_t index, const EffectSubEmitter& r, const vec3& p, uint64_t ago) const {
        if (def->emitters()[index].space != EffectSpace::LOCAL || def->emitters()[r.emitter].space != EffectSpace::WORLD) { return p; }
        return (stepNs > 0 ? lerp(stepTo, stepFrom, float(double(ago) / double(stepNs))) : stepTo) + rotation.direction(p);
    }

    void EffectPlayer::enqueue(uint32_t index, uint32_t k, const EffectSubEmitter& r, SubSpawn* one) {
        const EffectParticles& p = states[index].particles;
        State& c = states[r.emitter];
        if (c.queue.size() >= size_t(c.particles.capacity_) + SUB_QUEUE) {
            c.emitted += one->count;
            c.dropped += one->count;
            return;
        }
        const float* f = p.floats_.data() + k;
        const size_t stride = p.capacity_;
        const vec3 v(f[size_t(EffectColumn::VELOCITY_X) * stride], f[size_t(EffectColumn::VELOCITY_Y) * stride], f[size_t(EffectColumn::VELOCITY_Z) * stride]);
        const bool turn = def->emitters()[index].space == EffectSpace::LOCAL && def->emitters()[r.emitter].space == EffectSpace::WORLD;
        one->velocity = (turn ? rotation.direction(v) : v) * r.inheritVelocity;
        for (uint32_t a = 0; a < 4; ++a) { one->color[a] = 1.0f + (f[(size_t(EffectColumn::BIRTH_COLOR_R) + a) * stride] - 1.0f) * r.inheritColor; }
        one->order = uint32_t(c.queue.size());
        c.queue.pushBack(*one);
    }

    void EffectPlayer::notify(uint32_t index, EffectSubEvent on, uint32_t k, const vec3& at, uint64_t ago, float u, float speed) {
        const EffectEmitter& e = def->emitters()[index];
        for (uint32_t n = 0; n < e.subCount; ++n) {
            const EffectSubEmitter& r = def->subEmitters()[e.firstSub + n];
            if (r.on != on || (on == EffectSubEvent::COLLIDE && speed < r.minSpeed)) { continue; }
            SubSpawn one;
            one.ago = ago;
            one.count = r.count;
            one.position = toChild(index, r, at, ago);
            one.u = u;
            enqueue(index, k, r, &one);
        }
    }

    void EffectPlayer::track(uint32_t index, uint32_t k, const vec3& at, uint64_t span, uint64_t ago) {
        State& s = states[index];
        const EffectEmitter& e = def->emitters()[index];
        const size_t stride = s.particles.capacity_;
        float* f = s.particles.floats_.data() + s.particles.subColumn_ * stride + k;
        const uint32_t age = uint32_t(s.clockNs / 1000) - s.particles.birth()[k], life = s.particles.life()[k];
        for (uint32_t n = 0; n < e.subCount; ++n) {
            const EffectSubEmitter& r = def->subEmitters()[e.firstSub + n];
            if (r.on != EffectSubEvent::DISTANCE) { continue; }
            const vec3 last(f[LAST_X * stride], f[LAST_Y * stride], f[LAST_Z * stride]), to = toChild(index, r, at, ago);
            vec3 d = to - last;
            if (e.flat) { d.z = 0.0f; }
            const double length = d.length(), spacing = 1.0 / double(r.perDistance);
            if (std::isfinite(length) && length > 0.0) {
                const double carry = f[CARRY * stride], fit = std::floor((carry + length) / spacing);
                double m = 1.0;
                if (fit > double(MAX_TRAIL)) {   // 오래된 것부터 버림
                    const uint64_t over = fit < 1e15 ? uint64_t(fit) - MAX_TRAIL : uint64_t(1e15);
                    states[r.emitter].emitted += over;
                    states[r.emitter].dropped += over;
                    m = fit - double(MAX_TRAIL) + 1.0;
                }
                for (uint32_t left = uint32_t(fit - m + 1.0); left > 0; --left, m += 1.0) {
                    const double t = clamp((m * spacing - carry) / length, 0.0, 1.0);
                    SubSpawn one;
                    one.ago = ago + uint64_t(double(span) * (1.0 - t));
                    one.count = 1;
                    one.position = last + d * float(t);
                    const uint64_t since = one.ago / 1000;
                    one.u = life ? clamp(float(double(age > since ? age - since : 0) / double(life)), 0.0f, 1.0f) : 1.0f;
                    one.strip = f[TRAIL_STRIP * stride];
                    one.path = float(double(f[TRAIL_PATH * stride]) + length * t);
                    enqueue(index, k, r, &one);
                }
                const double rest = carry + length - fit * spacing;
                f[CARRY * stride] = rest > 0.0 ? float(rest) : 0.0f;
                f[TRAIL_PATH * stride] += float(length);
            }
            for (uint32_t a = 0; a < 3; ++a) { f[(LAST_X + a) * stride] = to[a]; }
            f += size_t(TRAIL_COUNT) * stride;
        }
    }

    void EffectPlayer::heads(uint32_t index, Array<EffectStripHead>* out) const {
        out->clear();
        for (uint32_t i = 0; i < index && i < states.size(); ++i) {
            const EffectEmitter& e = def->emitters()[i];
            const EffectParticles& p = states[i].particles;
            const size_t stride = p.capacity_;
            const float* f = p.floats_.data() + p.subColumn_ * stride;
            for (uint32_t n = 0; n < e.subCount; ++n) {
                const EffectSubEmitter& r = def->subEmitters()[e.firstSub + n];
                if (r.on != EffectSubEvent::DISTANCE) { continue; }
                for (uint32_t k = 0; k < p.count_ && r.emitter == index; ++k) {
                    EffectStripHead h;
                    h.position = vec3(f[LAST_X * stride + k], f[LAST_Y * stride + k], f[LAST_Z * stride + k]);
                    h.strip = f[TRAIL_STRIP * stride + k];
                    h.path = f[TRAIL_PATH * stride + k];
                    out->pushBack(h);
                }
                f += size_t(TRAIL_COUNT) * stride;
            }
        }
    }

    void EffectPlayer::compact(uint32_t index, uint64_t ns) {
        State& s = states[index];
        EffectParticles& p = s.particles;
        const uint32_t now = uint32_t(s.clockNs / 1000);
        const uint32_t* birth = p.birth();
        const uint32_t* life = p.life();
        uint32_t first = 0;
        while (first < p.count_ && now - birth[first] < life[first]) { ++first; }
        if (first == p.count_) { return; }
        for (uint32_t i = first; i < p.count_ && def->emitters()[index].subCount; ++i) {
            if (now - birth[i] < life[i]) { continue; }
            // 부딪혀 사라진 것(수명 0)은 그 자리에서 지금, 나머지는 수명이 다한 때까지 곧게 더 간 자리에서.
            const uint64_t ago = life[i] ? uint64_t(now - birth[i] - life[i]) * 1000 : 0, span = life[i] && ns > ago ? ns - ago : 0;
            const float dt = float(double(span) * 1e-9);
            const float* f = p.floats_.data() + i;
            vec3 at;
            for (uint32_t c = 0; c < 3; ++c) { at[c] = f[(size_t(EffectColumn::POSITION_X) + c) * p.capacity_] + f[(size_t(EffectColumn::VELOCITY_X) + c) * p.capacity_] * dt; }
            if (span) { track(index, i, at, span, ago); }
            notify(index, EffectSubEvent::DEATH, i, at, ago, 1.0f);
        }
        uint32_t kept = 0;
        uint32_t* list = s.survivors.data();
        for (uint32_t i = first + 1; i < p.count_; ++i) { if (now - birth[i] < life[i]) { list[kept++] = i; } }
        for (uint32_t c = 0; c < p.columns_; ++c) {
            float* d = p.floats_.data() + size_t(c) * p.capacity_;
            for (uint32_t k = 0; k < kept; ++k) { d[first + k] = d[list[k]]; }
        }
        for (uint32_t c = 0; c < 3; ++c) {
            uint32_t* d = p.ints_.data() + size_t(c) * p.capacity_;
            for (uint32_t k = 0; k < kept; ++k) { d[first + k] = d[list[k]]; }
        }
        p.count_ = first + kept;
    }

    EffectPlayer::Basis EffectPlayer::poseAt(uint64_t ns) const {
        if (turnAngle == 0.0f || ns >= updateNs) { return rotation; }
        const float a = turnAngle * float(double(ns) / double(updateNs)), c = std::cos(a), s = std::sin(a);
        const vec3& k = turnAxis;
        const vec3 from[3] = { previousRotation.x, previousRotation.y, previousRotation.z };
        vec3 to[3];
        for (uint32_t i = 0; i < 3; ++i) { to[i] = from[i] * c + k.cross(from[i]) * s + k * (k.dot(from[i]) * (1.0f - c)); }
        Basis r;
        r.x = to[0];
        r.y = to[1];
        r.z = to[2];
        return r;
    }

    void EffectPlayer::step(uint32_t index, uint64_t ns, const vec3& from, const vec3& to) {
        State& s = states[index];
        const EffectEmitter& e = def->emitters()[index];
        s.clockNs += ns;
        s.killed = false;
        stepFrom = from;
        stepTo = to;
        stepNs = ns;
        compact(index, ns);
        if (s.particles.count_ > 0 && ns > 0) {
            simulate(index, 0, s.particles.count_, float(double(ns) * 1e-9), to);
            if (s.particles.columns_ > s.particles.subColumn_) {
                for (uint32_t i = 0; i < s.particles.count_; ++i) {
                    const float* f = s.particles.floats_.data() + i;
                    const size_t stride = s.particles.capacity_;
                    track(index, i, vec3(f[size_t(EffectColumn::POSITION_X) * stride], f[size_t(EffectColumn::POSITION_Y) * stride], f[size_t(EffectColumn::POSITION_Z) * stride]), ns, 0);
                }
            }
        }
        if (s.killed) {   // 사라진 칸을 새 파티클이 쓸 수 있게
            compact(index, 0);
            s.killed = false;
        }
        if (e.child) {   // 부모들이 이번 걸음에 넣은 것을 시각 순으로
            sort(s.queue.begin(), s.queue.end());
            for (const SubSpawn& one : s.queue) { for (uint32_t k = 0; k < one.count; ++k) { spawn(index, 0, ns, from, to, &one); } }
            s.queue.clear();
        }

        const EffectBurst* bursts = def->bursts().data() + e.firstBurst;
        if (s.active && s.fresh) {
            for (uint32_t b = 0; b < e.burstCount && bursts[b].timeNs == 0; ++b) {
                for (uint32_t k = 0; k < bursts[b].count; ++k) { spawn(index, 0, ns, from, to); }
            }
        }
        s.fresh = false;

        // 1 ns 에 움직이는 거리와 한 개당 거리.
        const vec3 path = to - from;
        const double length = std::sqrt(double(path.x) * path.x + double(path.y) * path.y + (e.flat ? 0.0 : double(path.z) * path.z));
        const double velocity = ns > 0 ? length / double(ns) : 0.0;
        const double spacing = e.perDistance > 0.0f && velocity > 0.0 ? 1.0 / double(e.perDistance) : 0.0;

        uint64_t passed = 0;
        while (s.active && passed < ns) {
            const uint64_t start = s.cycleNs;
            const uint64_t left = ns - passed, toEnd = e.durationNs - start;
            const uint64_t segment = left < toEnd ? left : toEnd;
            uint64_t rated = 0, spaced = 0;
            uint32_t b = 0;
            while (b < e.burstCount && bursts[b].timeNs <= start) { ++b; }
            // 구간 (0, segment] 의 세 갈래를 시각 순으로 엮습니다(같은 순간은 burst → 초당 → 거리당).
            for (;;) {
                const uint64_t burstAt = b < e.burstCount ? bursts[b].timeNs - start : NEVER;
                const uint64_t rateAt = e.rateMilli ? ((rated + 1) * RATE_ONE - s.rateCarry + e.rateMilli - 1) / e.rateMilli : NEVER;
                uint64_t spaceAt = NEVER;
                if (spacing > 0.0) {
                    const double t = (double(spaced + 1) * spacing - s.distanceCarry) / velocity;
                    if (t <= double(segment)) { spaceAt = t > 0.0 ? uint64_t(t) : 0; }
                }
                if (burstAt <= segment && burstAt <= rateAt && burstAt <= spaceAt) {
                    s.cycleNs = start + burstAt;
                    for (uint32_t k = 0; k < bursts[b].count; ++k) { spawn(index, passed + burstAt, ns, from, to); }
                    ++b;
                }
                else if (rateAt <= segment && rateAt <= spaceAt) {
                    s.cycleNs = start + rateAt;
                    spawn(index, passed + rateAt, ns, from, to);
                    ++rated;
                }
                else if (spaceAt <= segment) {
                    s.cycleNs = start + spaceAt;
                    spawn(index, passed + spaceAt, ns, from, to);
                    ++spaced;
                }
                else { break; }
            }
            s.rateCarry = s.rateCarry + segment * e.rateMilli - rated * RATE_ONE;
            if (spacing > 0.0) {
                s.distanceCarry += velocity * double(segment) - double(spaced) * spacing;
                if (s.distanceCarry < 0.0) { s.distanceCarry = 0.0; }
            }
            s.cycleNs = start + segment;
            passed += segment;
            if (s.cycleNs == e.durationNs) {
                if (e.loop) {
                    s.cycleNs = 0;
                    for (b = 0; b < e.burstCount && bursts[b].timeNs == 0; ++b) {
                        for (uint32_t k = 0; k < bursts[b].count; ++k) { spawn(index, passed, ns, from, to); }
                    }
                }
                else { s.active = false; }
            }
        }
        if (s.killed) { compact(index, 0); }
    }

    void EffectPlayer::spawn(uint32_t index, uint64_t offset, uint64_t ns, const vec3& from, const vec3& to, const SubSpawn* parent) {
        State& s = states[index];
        const EffectEmitter& e = def->emitters()[index];
        EffectParticles& p = s.particles;
        const uint64_t ordinal = s.emitted++;
        ParticleRandom random(s.random, ordinal);
        const float u = parent ? parent->u : float(double(s.cycleNs) / double(e.durationNs));

        const uint32_t birth = uint32_t((parent ? s.clockNs - parent->ago : s.clockNs - ns + offset) / 1000);
        const uint32_t age = uint32_t(s.clockNs / 1000) - birth;
        const double lifeUs = double(ValueReader(def->curves(), e.life)(0, u, random(LIFE))) * 1e6 + 0.5;
        const uint32_t life = lifeUs < 1.0 ? 1u : uint32_t(lifeUs);
        const bool brief = age >= life;   // 이 걸음 안에서 나고 죽음(하위 이미터가 있으면 잠깐 칸을 씀)
        if (brief && !e.subCount) { return; }
        if (p.count_ == p.capacity_) {
            ++s.dropped;
            return;
        }

        // 자리와 바깥쪽(이미터 좌표).
        vec3 local = e.center, outward(1, 0, 0);
        if (e.shape == EffectShape::POINT) {}
        else if (e.shape == EffectShape::CIRCLE) {
            const float a = random(SHAPE_0) * TAU;
            const float in2 = e.innerRadius * e.innerRadius;
            outward = vec3(std::cos(a), std::sin(a), 0);
            local += outward * std::sqrt(in2 + (e.radius * e.radius - in2) * random(SHAPE_1));
        }
        else if (e.shape == EffectShape::BOX) {
            local += vec3((random(SHAPE_0) * 2.0f - 1.0f) * e.half.x, (random(SHAPE_1) * 2.0f - 1.0f) * e.half.y, (random(SHAPE_2) * 2.0f - 1.0f) * e.half.z);
        }
        else if (e.shape == EffectShape::LINE) { local = lerp(e.center, e.end, random(SHAPE_0)); }
        else if (e.shape == EffectShape::CONE) {
            const float a = e.angle + (random(SHAPE_0) - 0.5f) * e.spread;
            outward = vec3(std::cos(a), std::sin(a), 0);
            local += outward * (e.innerRadius + (e.radius - e.innerRadius) * random(SHAPE_1));
        }
        vec3 direction = outward;
        if (!e.outward && e.shape != EffectShape::CONE) {
            const float a = ValueReader(def->curves(), e.direction)(0, u, random(DIRECTION));
            direction = vec3(std::cos(a), std::sin(a), 0);
        }
        vec3 edge = (e.edgeB - e.edgeA) * 0.5f;
        if (e.edged) { local += (e.edgeA + e.edgeB) * 0.5f; }
        vec3 velocity = direction * ValueReader(def->curves(), e.speed)(0, u, random(SPEED));
        float angle = ValueReader(def->curves(), e.rotation)(0, u, random(ROTATION));
        if (e.space == EffectSpace::WORLD) {
            const vec3 origin = parent ? parent->position : ns > 0 ? lerp(from, to, float(double(offset) / double(ns))) : to;
            const Basis pose = e.edged ? poseAt(stepAt + offset) : rotation;
            local = origin + pose.direction(local);
            velocity = pose.direction(velocity);
            edge = pose.direction(edge);
            angle += std::atan2(pose.x.y, pose.x.x);
        }
        else if (parent) { local += parent->position; }
        if (parent) { velocity += parent->velocity; }

        const uint32_t i = p.count_++;
        const size_t stride = p.capacity_;
        float* f = p.floats_.data() + i;
        for (uint32_t c = 0; c < 3; ++c) {
            f[(size_t(EffectColumn::POSITION_X) + c) * stride] = local[c];
            f[(size_t(EffectColumn::VELOCITY_X) + c) * stride] = velocity[c];
        }
        f[size_t(EffectColumn::ROTATION) * stride] = angle;
        f[size_t(EffectColumn::SPIN) * stride] = ValueReader(def->curves(), e.spin)(0, u, random(SPIN));
        f[size_t(EffectColumn::FRAME) * stride] = 0.0f;
        f[size_t(EffectColumn::ADDITIVE) * stride] = ValueReader(def->curves(), e.additive)(0, u, random(ADDITIVE));
        f[size_t(EffectColumn::DISSOLVE) * stride] = 0.0f;
        const ValueReader size(def->curves(), e.size), color(def->curves(), e.color), user(def->curves(), e.user);
        const float sizeR = random(SIZE), colorR = random(COLOR), userR = random(USER);
        for (uint32_t c = 0; c < 2; ++c) {
            const float v = size(c, u, sizeR);
            f[(size_t(EffectColumn::SIZE_X) + c) * stride] = v;
            f[(size_t(EffectColumn::BIRTH_SIZE_X) + c) * stride] = v;
        }
        for (uint32_t c = 0; c < 4; ++c) {
            const float v = color(c, u, colorR) * (parent ? parent->color[c] : 1.0f);
            f[(size_t(EffectColumn::COLOR_R) + c) * stride] = v;
            f[(size_t(EffectColumn::BIRTH_COLOR_R) + c) * stride] = v;
            f[(size_t(EffectColumn::USER_0) + c) * stride] = user(c, u, userR);
        }
        if (e.strip && parent) {
            f[size_t(EffectColumn::PATH) * stride] = parent->path;
            for (uint32_t c = 0; c < 3; ++c) { f[(size_t(EffectColumn::EDGE_X) + c) * stride] = 0.0f; }
            f[size_t(EffectColumn::STRIP) * stride] = parent->strip;
        }
        else if (e.strip) {
            if (s.torn) { ++s.strips; }
            else {
                vec3 d = local - s.lastBirth;
                if (e.flat) { d.z = 0.0f; }
                s.pathLength += double(d.length());
            }
            f[size_t(EffectColumn::PATH) * stride] = float(s.pathLength);
            for (uint32_t c = 0; c < 3; ++c) { f[(size_t(EffectColumn::EDGE_X) + c) * stride] = e.edged ? edge[c] : 0.0f; }
            f[size_t(EffectColumn::STRIP) * stride] = float(s.strips);
            s.lastBirth = local;
            s.torn = false;
        }
        uint32_t* n = p.ints_.data() + i;
        n[0] = birth;
        n[stride] = life;
        n[stride * 2] = uint32_t(ordinal);
        if (!e.subCount) {
            simulate(index, i, 1, float(double(age) * 1e-6), to);
            return;
        }
        const uint64_t old = uint64_t(age) * 1000, ago = brief ? uint64_t(age - life) * 1000 : 0;
        float* r = p.floats_.data() + p.subColumn_ * stride + i;
        for (uint32_t k = 0; k < e.subCount; ++k) {
            const EffectSubEmitter& rule = def->subEmitters()[e.firstSub + k];
            if (rule.on != EffectSubEvent::DISTANCE) { continue; }
            const vec3 at = toChild(index, rule, local, old);
            for (uint32_t c = 0; c < 3; ++c) { r[(LAST_X + c) * stride] = at[c]; }
            r[CARRY * stride] = r[TRAIL_STRIP * stride] = r[TRAIL_PATH * stride] = 0.0f;
            if (def->emitters()[rule.emitter].strip) {   // 꼬리는 태어난 자리에서 시작
                State& c = states[rule.emitter];
                c.strips = c.strips % STRIP_WRAP + 1;
                r[TRAIL_STRIP * stride] = float(c.strips);
                SubSpawn one;
                one.ago = old;
                one.count = 1;
                one.position = at;
                one.strip = float(c.strips);
                enqueue(index, i, rule, &one);
            }
            r += size_t(TRAIL_COUNT) * stride;
        }
        notify(index, EffectSubEvent::BIRTH, i, local, old, 0.0f);
        simulate(index, i, 1, float(double(brief ? life : age) * 1e-6), to);
        const vec3 at(f[size_t(EffectColumn::POSITION_X) * stride], f[size_t(EffectColumn::POSITION_Y) * stride], f[size_t(EffectColumn::POSITION_Z) * stride]);
        track(index, i, at, old - ago, ago);
        if (brief && n[stride]) {   // 수명 0 = 부딪혀 사라짐(compact 가 냄)
            notify(index, EffectSubEvent::DEATH, i, at, ago, 1.0f);
            --p.count_;
        }
    }

    void EffectPlayer::simulate(uint32_t index, uint32_t first, uint32_t count, float dt, const vec3& origin) {
        State& s = states[index];
        const EffectEmitter& e = def->emitters()[index];
        EffectParticles& p = s.particles;
        const uint32_t last = first + count;
        const uint32_t now = uint32_t(s.clockNs / 1000);
        const size_t stride = p.capacity_;
        float* const base = p.floats_.data();
        float* const px = base + size_t(EffectColumn::POSITION_X) * stride;
        float* const py = base + size_t(EffectColumn::POSITION_Y) * stride;
        float* const pz = base + size_t(EffectColumn::POSITION_Z) * stride;
        float* const vx = base + size_t(EffectColumn::VELOCITY_X) * stride;
        float* const vy = base + size_t(EffectColumn::VELOCITY_Y) * stride;
        float* const vz = base + size_t(EffectColumn::VELOCITY_Z) * stride;
        float* const angle = base + size_t(EffectColumn::ROTATION) * stride;
        const float* const spin = base + size_t(EffectColumn::SPIN) * stride;
        const uint32_t* const birth = p.ints_.data();
        uint32_t* const life = p.ints_.data() + stride;
        const uint32_t* const ordinal = p.ints_.data() + stride * 2;
        const float flatZ = e.flat ? 0.0f : 1.0f;

        // 시뮬레이션 좌표에서 본 이미터 틀과 월드 틀.
        Basis emitterFrame, worldFrame;
        if (e.space == EffectSpace::WORLD) {
            emitterFrame = rotation;
            emitterFrame.origin = origin;
        }
        else {
            worldFrame.x = vec3(rotation.x.x, rotation.y.x, rotation.z.x);
            worldFrame.y = vec3(rotation.x.y, rotation.y.y, rotation.z.y);
            worldFrame.z = vec3(rotation.x.z, rotation.y.z, rotation.z.z);
            worldFrame.origin = -worldFrame.direction(origin);
        }

        if (s.resetSize) {
            for (uint32_t c = 0; c < 2; ++c) {
                float* d = base + (size_t(EffectColumn::SIZE_X) + c) * stride;
                const float* b = base + (size_t(EffectColumn::BIRTH_SIZE_X) + c) * stride;
                for (uint32_t i = first; i < last; ++i) { d[i] = b[i]; }
            }
        }
        if (s.resetColor) {
            for (uint32_t c = 0; c < 4; ++c) {
                float* d = base + (size_t(EffectColumn::COLOR_R) + c) * stride;
                const float* b = base + (size_t(EffectColumn::BIRTH_COLOR_R) + c) * stride;
                for (uint32_t i = first; i < last; ++i) { d[i] = b[i]; }
            }
        }

        const EffectModule* const modules = def->modules().data() + e.firstModule;
        for (uint32_t m = 0; m < e.moduleCount; ++m) {
            const EffectModule& mod = modules[m];
            const Basis& frame = (mod.flags & EffectModule::FLAG_WORLD) ? worldFrame : emitterFrame;
            if (mod.kind == EffectModuleKind::FORCE) {
                const vec3 a = frame.direction(vec3(mod.p)) * dt;
                for (uint32_t i = first; i < last; ++i) {
                    vx[i] += a.x;
                    vy[i] += a.y;
                    vz[i] += a.z * flatZ;
                }
            }
            else if (mod.kind == EffectModuleKind::DRAG) {
                const float k = std::exp(-mod.p[0] * dt);
                for (uint32_t i = first; i < last; ++i) {
                    vx[i] *= k;
                    vy[i] *= k;
                    vz[i] *= k;
                }
            }
            else if (mod.kind == EffectModuleKind::SPEED_LIMIT) {
                const float limit = mod.p[0];
                for (uint32_t i = first; i < last; ++i) {
                    const float v2 = vx[i] * vx[i] + vy[i] * vy[i] + vz[i] * vz[i];
                    if (v2 > limit * limit) {
                        const float k = limit / std::sqrt(v2);
                        vx[i] *= k;
                        vy[i] *= k;
                        vz[i] *= k;
                    }
                }
            }
            else if (mod.kind == EffectModuleKind::ATTRACT) {
                const vec3 c = frame.point(vec3(mod.p));
                const float strength = mod.p[3] * dt, radius = mod.p[4];
                for (uint32_t i = first; i < last; ++i) {
                    const vec3 d(c.x - px[i], c.y - py[i], (c.z - pz[i]) * flatZ);
                    const float length = d.length();
                    if (length < 1e-4f || (radius > 0.0f && length >= radius)) { continue; }
                    const float k = strength * (radius > 0.0f ? 1.0f - length / radius : 1.0f) / length;
                    vx[i] += d.x * k;
                    vy[i] += d.y * k;
                    vz[i] += d.z * k;
                }
            }
            else if (mod.kind == EffectModuleKind::VORTEX) {
                const vec3 c = frame.point(vec3(mod.p)), axis = frame.direction(vec3(mod.p + 3));
                const float strength = mod.p[6] * dt, radius = mod.p[7];
                for (uint32_t i = first; i < last; ++i) {
                    const vec3 t = axis.cross(vec3(px[i] - c.x, py[i] - c.y, (pz[i] - c.z) * flatZ));   // 길이 = 축에서 떨어진 거리
                    const float length = t.length();
                    if (length < 1e-4f || (radius > 0.0f && length >= radius)) { continue; }
                    const float k = strength * (radius > 0.0f ? 1.0f - length / radius : 1.0f) / length;
                    vx[i] += t.x * k;
                    vy[i] += t.y * k;
                    vz[i] += t.z * k * flatZ;
                }
            }
            else if (mod.kind == EffectModuleKind::NOISE_WIND) {
                const float inv = 1.0f / mod.p[3];
                const double turns = double(s.clockNs) * 1e-9 * double(mod.p[4]) / 256.0;
                const float w = float((turns - std::floor(turns)) * 256.0);   // 오래 돌아도 0 ~ 256
                for (uint32_t i = first; i < last; ++i) {
                    const vec3 n = NoiseField::at(px[i] * inv, py[i] * inv, pz[i] * inv * flatZ + w);
                    vx[i] += n.x * mod.p[0] * dt;
                    vy[i] += n.y * mod.p[1] * dt;
                    vz[i] += n.z * mod.p[2] * dt * flatZ;
                }
            }
            else if (mod.kind == EffectModuleKind::SIZE_OVER_LIFE || mod.kind == EffectModuleKind::COLOR_OVER_LIFE ||
                     mod.kind == EffectModuleKind::ROTATION_OVER_LIFE || mod.kind == EffectModuleKind::FRAME_OVER_LIFE ||
                     mod.kind == EffectModuleKind::DISSOLVE_OVER_LIFE) {
                const EffectValueKind kind = EffectValueKind(mod.flags & EffectModule::VALUE_MASK);
                const ValueReader value(def->curves(), kind, mod.curveA, mod.curveB, mod.p, mod.p + 4);
                const bool random = kind == EffectValueKind::RANGE || kind == EffectValueKind::CURVES;
                const uint32_t components = mod.kind == EffectModuleKind::SIZE_OVER_LIFE ? 2u : mod.kind == EffectModuleKind::COLOR_OVER_LIFE ? 4u : 1u;
                float* const out = mod.kind == EffectModuleKind::SIZE_OVER_LIFE ? base + size_t(EffectColumn::SIZE_X) * stride
                    : mod.kind == EffectModuleKind::COLOR_OVER_LIFE ? base + size_t(EffectColumn::COLOR_R) * stride
                    : mod.kind == EffectModuleKind::ROTATION_OVER_LIFE ? angle
                    : mod.kind == EffectModuleKind::FRAME_OVER_LIFE ? base + size_t(EffectColumn::FRAME) * stride
                    : base + size_t(EffectColumn::DISSOLVE) * stride;
                for (uint32_t i = first; i < last; ++i) {
                    float u = float(now - birth[i]) / float(life[i]);
                    if (u > 1.0f) { u = 1.0f; }
                    const float r = random ? ParticleRandom(s.random, ordinal[i])(MODULE + m) : 0.0f;
                    if (components > 1) { for (uint32_t c = 0; c < components; ++c) { out[c * stride + i] *= value(c, u, r); } }
                    else if (mod.kind == EffectModuleKind::ROTATION_OVER_LIFE) { out[i] += value(0, u, r) * dt; }
                    else { out[i] = value(0, u, r); }
                }
            }
            else if (mod.kind == EffectModuleKind::COLLIDE_PLANE || mod.kind == EffectModuleKind::COLLIDE_CIRCLE || mod.kind == EffectModuleKind::COLLIDE_BOX) {}   // 옮긴 뒤
            else { YR_DEBUG_ALERT("effect: 모르는 모듈"); }
        }

        for (uint32_t i = first; i < last; ++i) {
            px[i] += vx[i] * dt;
            py[i] += vy[i] * dt;
            pz[i] += vz[i] * dt;
            angle[i] += spin[i] * dt;
        }

        for (uint32_t m = 0; m < e.moduleCount; ++m) {
            const EffectModule& mod = modules[m];
            if (mod.kind != EffectModuleKind::COLLIDE_PLANE && mod.kind != EffectModuleKind::COLLIDE_CIRCLE && mod.kind != EffectModuleKind::COLLIDE_BOX) { continue; }
            const Basis& frame = (mod.flags & EffectModule::FLAG_WORLD) ? worldFrame : emitterFrame;
            const vec3 c = frame.point(vec3(mod.p));
            const float bounce = mod.p[6], friction = mod.p[7], radius = mod.p[8];
            const vec3 plane = mod.kind == EffectModuleKind::COLLIDE_PLANE ? frame.direction(vec3(mod.p + 3)) : vec3();
            vec3 boxX, boxY, boxZ;
            if (mod.kind == EffectModuleKind::COLLIDE_BOX) {
                const float co = std::cos(mod.p[9]), si = std::sin(mod.p[9]);
                boxX = frame.direction(vec3(co, si, 0));
                boxY = frame.direction(vec3(-si, co, 0));
                boxZ = frame.z;
            }
            for (uint32_t i = first; i < last; ++i) {
                const vec3 d(px[i] - c.x, py[i] - c.y, (pz[i] - c.z) * flatZ);
                vec3 n;
                float depth = 0.0f;   // 파고든 깊이(법선 쪽으로 이만큼 밀어냄)
                if (mod.kind == EffectModuleKind::COLLIDE_PLANE) {
                    n = plane;
                    depth = radius - d.dot(n);
                }
                else if (mod.kind == EffectModuleKind::COLLIDE_CIRCLE) {
                    const float length = d.length();
                    if (mod.flags & EffectModule::FLAG_INSIDE) {
                        depth = length + radius - mod.p[3];
                        if (depth > 0.0f) { n = d * (-1.0f / length); }
                    }
                    else {
                        depth = mod.p[3] + radius - length;
                        n = length > 1e-4f ? d * (1.0f / length) : vec3(0, -1, 0);
                    }
                }
                else if (mod.kind == EffectModuleKind::COLLIDE_BOX) {
                    const float lx = d.dot(boxX), ly = d.dot(boxY), lz = d.dot(boxZ);
                    const float dx = mod.p[3] + radius - std::fabs(lx), dy = mod.p[4] + radius - std::fabs(ly);
                    const float dz = e.flat ? dx + dy : mod.p[5] + radius - std::fabs(lz);
                    if (dx > 0.0f && dy > 0.0f && dz > 0.0f) {
                        if (dx <= dy && dx <= dz) {
                            n = lx < 0.0f ? -boxX : boxX;
                            depth = dx;
                        }
                        else if (dy <= dz) {
                            n = ly < 0.0f ? -boxY : boxY;
                            depth = dy;
                        }
                        else {
                            n = lz < 0.0f ? -boxZ : boxZ;
                            depth = dz;
                        }
                    }
                }
                if (!(depth > 0.0f)) { continue; }
                px[i] += n.x * depth;
                py[i] += n.y * depth;
                pz[i] += n.z * depth * flatZ;
                const bool kill = (mod.flags & EffectModule::FLAG_KILL) != 0;
                const float into = vx[i] * n.x + vy[i] * n.y + vz[i] * n.z;
                if (e.subCount && life[i] && (kill || into < 0.0f)) {
                    notify(index, EffectSubEvent::COLLIDE, i, vec3(px[i], py[i], pz[i]), 0, clamp(float(now - birth[i]) / float(life[i]), 0.0f, 1.0f), kill ? INFINITY : -into);
                }
                if (kill) {
                    life[i] = 0;
                    s.killed = true;
                    continue;
                }
                if (into >= 0.0f) { continue; }
                const float keep = 1.0f - friction;
                vx[i] = (vx[i] - n.x * into) * keep - n.x * into * bounce;
                vy[i] = (vy[i] - n.y * into) * keep - n.y * into * bounce;
                vz[i] = (vz[i] - n.z * into) * keep - n.z * into * bounce;
            }
        }
    }
}
