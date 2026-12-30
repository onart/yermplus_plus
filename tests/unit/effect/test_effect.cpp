// 이펙트 본체(spec-68 FX1a, src/effect/yr_effect.cpp) 단위 시험. GPU 없음.
// 본 것: 같은 시드·dt 열 같은 결과, dt 를 쪼개도 같은 총 개수, 최대 개수에서 멈추고 셈, 수명 끝에 정확히 사라짐, 곡선 양 끝·사이, 모듈마다
// 손으로 셈한 값, 프레임 안 나눠 뿌리기(자리·나이), 거리당 뿌리기, 공간·틀, 태어난 순서, 최대 개수와 무관한 무작위, 모양, 미리 돌리기·
// 멈춤·속도·끝남, 빌더 거절, NaN 없음. 띠(FX2a): 거리 열이 프레임 나눔과 무관, 칼자국 두 끝이 그때의 자세, warp·play 가 끊음. 빔(FX2c): 표적, 파티클마다의 난수.
// 하위 이미터(FX2d): 네 사건의 때·자리·수와 프레임 나눔, 물려받기, 이어진 세 단, 꼬리, 넘침, 거절. 타임라인(FX2e): 사건·클립으로 켜고 끔.
#include "../../../src/effect/yr_effect.h"
#include "../../../src/scene/yr_timeline.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

using namespace yr;

namespace {
    using C = EffectColumn;
    using R = EffectBuilder::Result;
    constexpr uint64_t MS = 1000000ull;
    constexpr uint64_t SEC = 1000000000ull;
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }
    void expectNear(double got, double want, double tolerance, const char* what) {
        if (!(std::fabs(got - want) <= tolerance)) { std::printf("FAIL %s: want %.7g got %.7g\n", what, want, got); ++failures; }
    }

    float at(const EffectPlayer& p, C c, uint32_t i = 0, uint32_t emitter = 0) { return p.particles(emitter).column(c)[i]; }

    uint64_t hash(const EffectPlayer& p) {
        uint64_t h = 1469598103934665603ull;
        for (uint32_t e = 0; e < p.emitterCount(); ++e) {
            const EffectParticles& q = p.particles(e);
            for (uint32_t c = 0; c < uint32_t(C::COUNT); ++c) {
                for (uint32_t i = 0; i < q.count(); ++i) {
                    uint32_t b;
                    std::memcpy(&b, q.column(C(c)) + i, 4);
                    h = (h ^ b) * 1099511628211ull;
                }
            }
            for (uint32_t i = 0; i < q.count(); ++i) { h = ((h ^ q.birth()[i]) * 1099511628211ull ^ q.life()[i]) * 1099511628211ull ^ q.ordinal()[i]; }
            h = (h ^ q.count()) * 1099511628211ull;
        }
        return h;
    }

    bool finite(const EffectPlayer& p) {
        for (uint32_t e = 0; e < p.emitterCount(); ++e) {
            const EffectParticles& q = p.particles(e);
            for (uint32_t c = 0; c < uint32_t(C::COUNT); ++c) {
                for (uint32_t i = 0; i < q.count(); ++i) { if (!std::isfinite(q.column(C(c))[i])) { return false; } }
            }
        }
        return true;
    }

    /// 파티클 하나를 (100, 50) 에서 오른쪽 speed 로 쏘는 이미터.
    EffectEmitterDesc single(float speed = 0.0f) {
        EffectEmitterDesc d;
        d.maxParticles = 4;
        d.life = 10.0f;
        d.speed = speed;
        d.center = vec3(100, 50, 7);
        return d;
    }

    /// 모든 모듈·모양을 켠 이펙트.
    void everything(Effect* out) {
        EffectBuilder b;
        const EffectKey fade[] = { { 0.0f, vec4(1, 1, 1, 1) }, { 0.4f, vec4(1, 0.5f, 0.2f, 0.8f) }, { 1.0f, vec4(0.2f, 0, 0, 0) } };
        const EffectKey low[] = { { 0.0f, 0.5f }, { 1.0f, 0.0f } }, high[] = { { 0.0f, 1.0f }, { 1.0f, 0.5f } };
        const EffectShape shapes[] = { EffectShape::POINT, EffectShape::CIRCLE, EffectShape::BOX, EffectShape::LINE, EffectShape::CONE };
        for (uint32_t s = 0; s < 5; ++s) {
            EffectEmitterDesc d;
            d.maxParticles = 200;
            d.loop = true;
            d.durationNs = 300 * MS;
            d.rate = 130.7f;
            d.perDistance = 0.1f;
            d.shape = shapes[s];
            d.space = s == 2 ? EffectSpace::LOCAL : EffectSpace::WORLD;
            d.flat = s != 3;
            d.radius = 20;
            d.innerRadius = 5;
            d.half = vec3(10, 20, 3);
            d.end = vec3(50, 0, 0);
            d.spread = 1.0f;
            d.outward = s == 1;
            d.life = EffectValue::range(0.2f, 0.9f);
            d.direction = EffectValue::range(-3.0f, 3.0f);
            d.speed = EffectValue::range(20.0f, 200.0f);
            d.size = EffectValue::range(vec4(4, 6), vec4(10, 20));
            d.spin = EffectValue::range(-2.0f, 2.0f);
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, 7);
            b.burst(e, 150 * MS, 3);
            b.force(e, vec3(0, 300, 5));
            b.drag(e, 1.5f);
            b.attract(e, vec3(0, 0, 0), 200, 80);
            b.vortex(e, vec3(0, 0, 0), 150);
            b.noiseWind(e, vec3(100, 100, 10), 32, 3);
            b.speedLimit(e, 250);
            b.sizeOverLife(e, EffectValue::curves(low, 2, high, 2));
            b.colorOverLife(e, EffectValue::curve(fade, 3));
            b.rotationOverLife(e, EffectValue::range(-1.0f, 1.0f));
            b.frameOverLife(e, EffectValue::curve(high, 2));
            b.dissolveOverLife(e, EffectValue::curve(low, 2));
            b.collidePlane(e, vec3(0, 60, 0), vec3(0, -1, 0));
            b.collideCircle(e, vec3(30, 0, 0), 12);
            b.collideCircle(e, vec3(0, 0, 0), 400, true);
            b.collideBox(e, vec3(-30, 0, 0), vec3(8, 8, 8), 0.4f);
        }
        expect(b.build(out) == R::OK, "모두 켠 이펙트 만들기");
    }

    void determinism() {
        Effect fx;
        everything(&fx);
        uint64_t h[3] = {};
        for (uint32_t run = 0; run < 3; ++run) {
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(run == 2 ? 43 : 42);
            const float* column = p.particles(0).column(C::POSITION_X);
            for (uint32_t f = 0; f < 200; ++f) {
                p.setPosition(vec3(float(f) * 2.5f, std::sin(float(f) * 0.1f) * 40.0f, 0));
                p.setAngle(float(f) * 0.02f);
                p.update((f % 3 == 0 ? 7 : 17) * MS + f);
                if (!finite(p)) { expect(false, "유한하지 않은 값"); break; }
            }
            h[run] = hash(p);
            expect(p.particles(0).column(C::POSITION_X) == column, "update 가 다시 할당하지 않음");
            expect(p.aliveCount() > 100, "살아 있는 파티클이 있음");
        }
        expect(h[0] == h[1], "같은 시드·같은 dt 열이면 같은 결과");
        expect(h[0] != h[2], "시드가 다르면 다른 결과");
    }

    void totals() {
        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 1000;
        d.loop = true;
        d.durationNs = 333 * MS + 1;
        d.rate = 37.3f;
        d.life = 0.05f;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 5);
        b.burst(e, 100 * MS, 2);
        b.burst(e, 333 * MS + 1, 1);
        Effect fx;
        expect(b.build(&fx) == R::OK, "총수 이펙트");
        // 3 초: 초당 floor(3 × 37.3) = 111. 333.000001 ms 바퀴가 9 번 끝나고(끝 burst 9) 열 번째가 막 시작(처음 burst 10), 100 ms burst 는 9.
        const uint64_t want = 111 + 10 * 5 + 9 * 2 + 9 * 1;
        const uint64_t slices[] = { 3 * SEC, SEC, 16666667, 1234567, 333 * MS + 1, 999 };
        for (uint64_t slice : slices) {
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(1);
            uint64_t left = slice == 999 ? 0 : 3 * SEC;
            while (left > 0) {
                const uint64_t ns = left < slice ? left : slice;
                p.update(ns);
                left -= ns;
            }
            if (slice == 999) {   // 들쭉날쭉한 dt 와 0 dt
                uint64_t t = 0;
                for (uint32_t k = 0; t < 3 * SEC; ++k) {
                    uint64_t ns = k % 5 == 0 ? 0 : (uint64_t(k) * 7919 * 1000) % (40 * MS);
                    if (ns > 3 * SEC - t) { ns = 3 * SEC - t; }
                    p.update(ns);
                    t += ns;
                }
            }
            if (p.emitted(0) != want) { std::printf("FAIL 총수(dt %llu): want %llu got %llu\n", (unsigned long long)slice, (unsigned long long)want, (unsigned long long)p.emitted(0)); ++failures; }
        }
    }

    void capacityLimit() {
        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 10;
        d.durationNs = SEC;
        d.rate = 100;
        d.life = 5.0f;
        b.emitter(d);
        Effect fx;
        b.build(&fx);
        EffectPlayer p;
        p.setEffect(&fx);
        p.play(9);
        for (uint32_t i = 0; i < 100; ++i) { p.update(10 * MS); }
        expect(p.particles(0).count() == 10 && p.emitted(0) == 100 && p.dropped(0) == 90, "최대 개수에서 멈추고 못 뿌린 수를 셈");
        expect(p.particles(0).ordinal()[9] == 9, "먼저 난 것이 남음");
    }

    void exactLife() {
        EffectBuilder b;
        EffectEmitterDesc d = single();
        d.life = 0.1f;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        Effect fx;
        b.build(&fx);
        const uint64_t slices[] = { 99999 * 1000ull, 16666667ull, 1000ull * 777 };
        for (uint64_t slice : slices) {
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(0);
            p.update(0);
            expect(p.particles(0).count() == 1, "시각 0 의 burst 는 첫 update(0) 에");
            uint64_t t = 0;
            while (t < 99999000ull) {
                const uint64_t ns = 99999000ull - t < slice ? 99999000ull - t : slice;
                p.update(ns);
                t += ns;
            }
            expect(p.particles(0).count() == 1, "수명 1 µs 앞까지 살아 있음");
            p.update(1000);
            expect(p.particles(0).count() == 0, "수명 끝에 사라짐");
            expect(!p.finished(), "뿌리는 동안은 안 끝남");
        }
    }

    void values() {
        EffectBuilder b;
        const EffectKey ramp[] = { { 0.0f, 2.0f }, { 0.5f, 4.0f }, { 1.0f, 1.0f } };
        const EffectKey inner[] = { { 0.25f, 3.0f }, { 0.75f, 5.0f } };
        EffectEmitterDesc d = single();
        d.life = 1.0f;
        d.size = vec4(10, 20);
        d.color = vec4(1, 0.5f, 0.25f, 1);
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        b.sizeOverLife(e, EffectValue::curve(ramp, 3));
        b.colorOverLife(e, vec4(0.5f, 1, 1, 0.5f));
        b.frameOverLife(e, EffectValue::curve(inner, 2));
        Effect fx;
        expect(b.build(&fx) == R::OK, "곡선 이펙트");
        const float* table = fx.curves().data() + fx.modules()[0].curveA;
        expect(table[0] == 2.0f && table[Effect::CURVE_SAMPLES - 1] == 1.0f, "곡선 표의 양 끝");
        EffectPlayer p;
        p.setEffect(&fx);
        p.play(0);
        p.update(0);
        expect(at(p, C::SIZE_X) == 20.0f && at(p, C::SIZE_Y) == 40.0f, "크기 = 태어날 때 × 곡선 처음");
        expect(at(p, C::COLOR_R) == 0.5f && at(p, C::COLOR_G) == 0.5f && at(p, C::COLOR_A) == 0.5f, "색 = 태어날 때 × 값");
        expect(at(p, C::FRAME) == 3.0f, "첫 키 앞은 첫 값");
        p.update(250 * MS);
        expectNear(at(p, C::SIZE_X), 30.0, 1e-3, "곡선 사이");
        expect(at(p, C::COLOR_R) == 0.5f, "색을 되풀이해 곱하지 않음");
        p.update(749999 * 1000ull);
        expectNear(at(p, C::SIZE_X), 10.0, 1e-3, "곡선 끝");
        expect(at(p, C::FRAME) == 5.0f, "마지막 키 뒤는 마지막 값");

        // 범위와 두 곡선 사이: 파티클마다 하나, 수명 내내 같은 비율.
        const EffectKey zero[] = { { 0.0f, 0.0f } }, one[] = { { 0.0f, 1.0f } };
        EffectEmitterDesc r;
        r.maxParticles = 1000;
        r.size = EffectValue::range(vec4(10, 100), vec4(20, 200));
        r.life = 5.0f;
        const uint32_t e2 = b.emitter(r);
        b.burst(e2, 0, 1000);
        b.dissolveOverLife(e2, EffectValue::curves(zero, 1, one, 1));
        Effect fx2;
        b.build(&fx2);
        p.setEffect(&fx2);
        p.play(5);
        p.update(0);
        float lo = 1e9f, hi = -1e9f, first[1000];
        double sum = 0;
        bool ratio = true;
        for (uint32_t i = 0; i < 1000; ++i) {
            const float w = at(p, C::SIZE_X, i);
            lo = w < lo ? w : lo;
            hi = w > hi ? w : hi;
            sum += w;
            ratio = ratio && std::fabs(at(p, C::SIZE_Y, i) - w * 10.0f) < 1e-3f;
            first[i] = at(p, C::DISSOLVE, i);
        }
        expect(lo >= 10.0f && hi < 20.0f && lo < 10.2f && hi > 19.8f && ratio, "범위 안, 성분이 같은 비율");
        expectNear(sum / 1000.0, 15.0, 0.4, "범위의 평균");
        p.update(SEC);
        bool same = true;
        for (uint32_t i = 0; i < 1000; ++i) { same = same && std::fabs(first[i] - at(p, C::DISSOLVE, i)) < 1e-6f; }
        expect(same, "수명 값의 무작위는 파티클마다 고정");
    }

    void modules() {
        // 한 걸음(10 ms)을 손으로 셈한 값과.
        const float dt = 0.01f;
        for (uint32_t which = 0; which < 12; ++which) {
            EffectBuilder b;
            EffectEmitterDesc d = single(100);
            if (which == 9) { d.spin = 3.0f; }
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, 1);
            EffectBounce hit;
            hit.bounce = 0.5f;
            hit.friction = 0.2f;
            hit.radius = 2;
            double x = 100, y = 50, vx = 100, vy = 0, angle = 0;
            const char* what = "";
            if (which == 0) { what = "힘"; b.force(e, vec3(10, 600, 5)); vx += 10 * dt; vy += 600 * dt; }
            else if (which == 1) { what = "끌림"; b.drag(e, 3); vx *= std::exp(-3.0 * dt); }
            else if (which == 2) { what = "속도 상한"; b.speedLimit(e, 40); vx = 40; }
            else if (which == 3) { what = "끌어당기는 점"; b.attract(e, vec3(130, 90, 0), 500); vx += 0.6 * 500 * dt; vy += 0.8 * 500 * dt; }
            else if (which == 4) { what = "끌어당기는 점(반지름)"; b.attract(e, vec3(130, 90, 0), 500, 100); vx += 0.6 * 250 * dt; vy += 0.8 * 250 * dt; }
            else if (which == 5) { what = "소용돌이"; b.vortex(e, vec3(60, 50, 0), 300); vy += 300 * dt; }   // 중심의 오른쪽 → 아래로(시계 방향)
            else if (which == 6) {   // 바닥 y = 51(위쪽 법선), 반지름 2 → y 가 49 로 밀림. 내려오는 속도 200
                what = "평면 부딪힘";
                b.force(e, vec3(0, 20000, 0));
                b.collidePlane(e, vec3(0, 51, 0), vec3(0, -4, 0), hit);
                x += vx * dt; y = 49; vx = 100 * 0.8; vy = -200 * 0.5;
            }
            else if (which == 7) {   // 원 왼쪽 끝(x = 102.5) − 반지름 2 = 100.5 에 부딪힘
                what = "원 부딪힘";
                b.collideCircle(e, vec3(112.5f, 50, 0), 10, false, hit);
                x = 100.5; vx = -50;
            }
            else if (which == 8) {
                what = "원 안에 가두기";
                b.collideCircle(e, vec3(60, 50, 0), 42, true, hit);
                x = 100; vx = -50;
            }
            else if (which == 9) { what = "회전"; b.rotationOverLife(e, 5.0f); angle = 8 * dt; }
            else if (which == 10) {   // 45 도 돌린 상자의 왼쪽 위 변: 중심 (110.7, 60.7), 반 10 + 반지름 5 = 15
                what = "상자 부딪힘";
                hit.radius = 5;
                b.collideBox(e, vec3(110.7f, 60.7f, 0), vec3(10, 10, 0), 0.785398163f, hit);
                const double s = 0.70710678118;
                const double lx = (101 - 110.7) * s + (50 - 60.7) * s;            // 지역 x(파고든 축)
                const double depth = 15 - std::fabs(lx), into = 100 * -s;         // 법선 (−s, −s)
                x = 101 - s * depth; y = 50 - s * depth;
                vx = (100 + s * into) * 0.8 + s * into * 0.5;
                vy = (0 + s * into) * 0.8 + s * into * 0.5;
            }
            else { what = "모듈 없음"; }
            if (which < 6 || which == 9 || which == 11) { x += vx * dt; y += vy * dt; }
            Effect fx;
            expect(b.build(&fx) == R::OK, what);
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(0);
            p.update(0);
            p.update(10 * MS);
            expectNear(at(p, C::VELOCITY_X), vx, 2e-3, what);
            expectNear(at(p, C::VELOCITY_Y), vy, 2e-3, what);
            expectNear(at(p, C::POSITION_X), x, 2e-3, what);
            expectNear(at(p, C::POSITION_Y), y, 2e-3, what);
            expectNear(at(p, C::ROTATION), angle, 1e-5, what);
            expect(at(p, C::POSITION_Z) == 7.0f && at(p, C::VELOCITY_Z) == 0.0f, "2D 는 z 를 바꾸지 않음");
        }
    }

    void wind() {
        // 세기 안에 있고, 이웃한 자리·시각에서 이어지고, 자리마다 다름.
        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 512;
        d.life = 10.0f;
        d.shape = EffectShape::LINE;
        d.center = vec3(-1000, -300, 0);
        d.end = vec3(1000, 300, 0);
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 512);
        b.noiseWind(e, vec3(100, 100, 0), 50, 1);
        Effect fx;
        b.build(&fx);
        EffectPlayer p;
        p.setEffect(&fx);
        p.play(3);
        p.update(0);
        float before[512];
        p.update(10 * MS);
        double sum = 0, square = 0;
        for (uint32_t i = 0; i < 512; ++i) {
            before[i] = at(p, C::VELOCITY_X, i);
            expect(std::fabs(before[i]) <= 1.001f, "바람은 세기 안");
            sum += before[i];
            square += double(before[i]) * before[i];
        }
        expect(std::fabs(sum / 512) < 0.15 && square / 512 > 0.03, "바람이 한쪽으로 쏠리지 않고 자리마다 다름");
        p.update(MS);
        bool smooth = true;
        for (uint32_t i = 0; i < 512; ++i) { smooth = smooth && std::fabs((at(p, C::VELOCITY_X, i) - before[i]) * 10.0f - before[i]) < 0.1f; }
        expect(smooth, "바람이 시간에 이어짐");
    }

    void insideFrame() {
        // 100 ms 에 100 px 움직이며 초당 100 개, 속도 0: 10 px 마다 하나, 나이는 뿌린 때부터.
        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 64;
        d.rate = 100;
        d.life = 10.0f;
        b.emitter(d);
        d.rate = 0;
        d.perDistance = 0.25f;
        b.emitter(d);
        d.perDistance = 0;
        d.rate = 100;
        d.speed = 50.0f;
        b.emitter(d);
        Effect fx;
        b.build(&fx);
        EffectPlayer p;
        p.setEffect(&fx);
        p.warp(vec3(5, 0, 0));
        p.play(0);
        p.update(0);
        p.setPosition(vec3(105, 0, 0));
        p.update(100 * MS);
        expect(p.particles(0).count() == 10, "초당 100 개 × 100 ms");
        bool even = true, aged = true, moved = true;
        for (uint32_t i = 0; i < p.particles(0).count(); ++i) {
            even = even && std::fabs(at(p, C::POSITION_X, i) - (15.0f + 10.0f * float(i))) < 1e-3f;
            aged = aged && p.clock(0) - p.particles(0).birth()[i] == 90000u - 10000u * i;
            moved = moved && std::fabs(at(p, C::POSITION_X, i, 2) - (15.0f + 10.0f * float(i) + 50.0f * (0.09f - 0.01f * float(i)))) < 1e-3f;
        }
        expect(even, "프레임 사이 자리에 나눠 뿌림");
        expect(aged, "뿌린 때부터 나이를 먹음");
        expect(moved, "뿌린 때부터 움직임");
        expect(p.particles(1).count() == 25, "4 px 마다 하나 × 100 px");
        expectNear(at(p, C::POSITION_X, 0, 1), 9.0, 1e-2, "거리당 첫 자리");
        p.update(100 * MS);
        expect(p.particles(1).count() == 25, "멈춰 있으면 거리당은 안 뿌림");
        p.warp(vec3(1000, 0, 0));
        p.update(100 * MS);
        expect(p.particles(1).count() == 25, "warp 는 길을 남기지 않음");
    }

    void spaces() {
        for (uint32_t local = 0; local < 2; ++local) {
            EffectBuilder b;
            EffectEmitterDesc d;
            d.maxParticles = 4;
            d.life = 10.0f;
            d.space = local ? EffectSpace::LOCAL : EffectSpace::WORLD;
            d.center = vec3(10, 0, 0);
            d.speed = 100.0f;
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, 1);
            b.force(e, vec3(0, 1000, 0));                              // 월드 아래
            b.force(e, vec3(500, 0, 0), EffectFrame::EMITTER);        // 이미터의 앞
            Effect fx;
            b.build(&fx);
            EffectPlayer p;
            p.setEffect(&fx);
            p.warp(vec3(200, 300, 0));
            p.setAngle(1.57079633f);                                   // 앞 = 월드 아래
            p.play(0);
            p.update(0);
            expectNear(at(p, C::POSITION_X), local ? 10 : 200, 1e-3, "뿌린 자리 x");
            expectNear(at(p, C::POSITION_Y), local ? 0 : 310, 1e-3, "뿌린 자리 y");
            p.warp(vec3(0, 0, 0));
            p.update(10 * MS);
            // 두 힘이 같은 쪽: 앞으로 100 + 15
            expectNear(at(p, C::VELOCITY_X), local ? 115 : 0, 1e-2, "틀 x");
            expectNear(at(p, C::VELOCITY_Y), local ? 0 : 115, 1e-2, "틀 y");
            expectNear(at(p, C::POSITION_Y), local ? 0 : 311.15, 1e-2, "월드 공간은 이미터가 움직여도 그 자리");
        }
        // 사원수와 각이 같은 틀.
        EffectBuilder b;
        EffectEmitterDesc d = single(100);
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        Effect fx;
        b.build(&fx);
        EffectPlayer p, q;
        p.setEffect(&fx);
        q.setEffect(&fx);
        p.setAngle(0.7f);
        q.setRotation(quat(0, 0, std::sin(0.35f), std::cos(0.35f)));
        p.play(0);
        q.play(0);
        p.update(10 * MS);
        q.update(10 * MS);
        expectNear(at(p, C::POSITION_X), at(q, C::POSITION_X), 1e-3, "사원수 = 각 x");
        expectNear(at(p, C::POSITION_Y), at(q, C::POSITION_Y), 1e-3, "사원수 = 각 y");
    }

    void order() {
        EffectEmitterDesc d;
        d.maxParticles = 500;
        d.loop = true;
        d.rate = 400;
        d.life = EffectValue::range(0.05f, 0.8f);
        d.speed = EffectValue::range(0.0f, 100.0f);
        Effect big, small;
        EffectBuilder b;
        b.emitter(d);
        b.build(&big);
        d.maxParticles = 40;
        b.emitter(d);
        b.build(&small);
        EffectPlayer p, q;
        p.setEffect(&big);
        q.setEffect(&small);
        p.play(77);
        q.play(77);
        bool sorted = true, same = true;
        uint32_t matched = 0;
        for (uint32_t f = 0; f < 120; ++f) {
            p.update(16 * MS);
            q.update(16 * MS);
            const EffectParticles& a = p.particles(0);
            const EffectParticles& c = q.particles(0);
            for (uint32_t i = 1; i < a.count(); ++i) { sorted = sorted && a.ordinal()[i - 1] < a.ordinal()[i] && a.birth()[i - 1] <= a.birth()[i]; }
            for (uint32_t i = 0, j = 0; j < c.count(); ++j) {
                while (i < a.count() && a.ordinal()[i] < c.ordinal()[j]) { ++i; }
                if (i == a.count() || a.ordinal()[i] != c.ordinal()[j]) { same = false; break; }
                same = same && a.life()[i] == c.life()[j] && a.column(C::POSITION_X)[i] == c.column(C::POSITION_X)[j];
                ++matched;
            }
        }
        expect(sorted, "늘 태어난 순서");
        expect(same && matched > 1000 && q.dropped(0) > 0, "같은 순번이면 최대 개수와 무관하게 같은 파티클");
    }

    void shapes() {
        EffectBuilder b;
        for (uint32_t s = 0; s < 3; ++s) {
            EffectEmitterDesc d;
            d.maxParticles = 2000;
            d.shape = s == 0 ? EffectShape::CIRCLE : s == 1 ? EffectShape::BOX : EffectShape::CONE;
            d.radius = 10;
            d.innerRadius = 6;
            d.half = vec3(5, 3, 0);
            d.angle = -1.5f;
            d.spread = 0.5f;
            d.outward = true;
            d.speed = 10.0f;
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, 2000);
        }
        Effect fx;
        b.build(&fx);
        EffectPlayer p;
        p.setEffect(&fx);
        p.play(4);
        p.update(0);
        bool ring = true, outward = true, box = true, cone = true;
        uint32_t innerHalf = 0;
        for (uint32_t i = 0; i < 2000; ++i) {
            const float x = at(p, C::POSITION_X, i), y = at(p, C::POSITION_Y, i), r = std::sqrt(x * x + y * y);
            ring = ring && r > 5.999f && r < 10.001f;
            outward = outward && std::fabs(at(p, C::VELOCITY_X, i) - x / r * 10) < 1e-3f && std::fabs(at(p, C::VELOCITY_Y, i) - y / r * 10) < 1e-3f;
            if (r * r < 68.0f) { ++innerHalf; }   // 넓이의 반
            box = box && std::fabs(at(p, C::POSITION_X, i, 1)) <= 5 && std::fabs(at(p, C::POSITION_Y, i, 1)) <= 3;
            const float a = std::atan2(at(p, C::VELOCITY_Y, i, 2), at(p, C::VELOCITY_X, i, 2));
            cone = cone && a > -1.7501f && a < -1.2499f;
        }
        expect(ring && outward, "원: 반지름 안, 바깥쪽 방향");
        expectNear(innerHalf, 1000, 120, "원: 넓이에 고름");
        expect(box, "상자 안");
        expect(cone, "원뿔 벌어짐 안");
    }

    void playback() {
        EffectBuilder b;
        EffectEmitterDesc d = single(100);
        d.durationNs = 100 * MS;
        d.life = 0.2f;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        Effect fx;
        b.build(&fx);
        EffectPlayer p;
        expect(!p.play(0), "정의 없이 play 는 false");
        p.setEffect(&fx);
        p.play(0);
        p.setSpeed(EffectPlayer::SPEED_ONE / 2);
        p.update(100 * MS);
        expect(p.time() == 50 * MS, "속도 반");
        p.pause();
        const uint64_t frozen = hash(p);
        p.update(SEC);
        expect(hash(p) == frozen && p.time() == 50 * MS, "멈춤");
        p.resume();
        p.setSpeed(EffectPlayer::SPEED_ONE);
        p.update(149 * MS);
        expect(!p.finished() && p.aliveCount() == 1, "아직 안 끝남");
        p.update(MS);
        expect(p.finished() && p.aliveCount() == 0 && !p.isPlaying(), "끝남");
        // 속도의 나머지가 새지 않음(1/3 배에 가까운 값 × 1 ns 여러 번).
        p.play(0);
        p.setSpeed(21845);
        for (uint32_t i = 0; i < 65536; ++i) { p.update(1); }
        expect(p.time() == 21845, "속도 나머지 이월");
        // 부딪혀 사라짐.
        EffectBounce kill;
        kill.kill = true;
        const uint32_t e2 = b.emitter(single(100));
        b.burst(e2, 0, 1);
        b.collidePlane(e2, vec3(105, 0, 0), vec3(-1, 0, 0), kill);
        Effect fx2;
        b.build(&fx2);
        p.setEffect(&fx2);
        p.setSpeed(EffectPlayer::SPEED_ONE);
        p.play(0);
        p.update(40 * MS);
        expect(p.aliveCount() == 1, "평면 앞");
        p.update(20 * MS);
        expect(p.aliveCount() == 0, "부딪혀 사라짐");
        // 미리 돌리기 = 그만큼 돌린 것과 같은 개수, stop 뒤에는 살아 있는 것만.
        EffectEmitterDesc w;
        w.maxParticles = 256;
        w.loop = true;
        w.rate = 100;
        w.life = 0.5f;
        w.prewarmNs = 2 * SEC;
        b.emitter(w);
        Effect fx3;
        b.build(&fx3);
        p.setEffect(&fx3);
        p.play(0);
        p.update(0);
        expect(p.emitted(0) == 200 && p.aliveCount() == 50 && p.time() == 0, "미리 돌리기");
        p.stop();
        p.update(250 * MS);
        expect(p.emitted(0) == 200 && p.aliveCount() == 25, "stop 뒤 살아 있는 것은 끝까지");
        p.update(250 * MS);
        expect(p.finished(), "stop 뒤 끝남");
    }

    void rejections() {
        const float nan = std::nanf("");
        for (uint32_t i = 0; i < 24; ++i) {
            EffectBuilder b;
            EffectEmitterDesc d;
            const EffectKey back[] = { { 0.5f, 1.0f }, { 0.5f, 2.0f } }, outside[] = { { 0.0f, 1.0f }, { 1.5f, 2.0f } }, dead[] = { { 0.0f, 1.0f }, { 1.0f, 0.0f } };
            R want = R::OK;
            if (i == 0) { d.maxParticles = 0; want = R::MAX_COUNT; }
            if (i == 1) { d.durationNs = 0; want = R::DURATION; }
            if (i == 2) { d.rate = -1; want = R::RATE; }
            if (i == 3) { d.rate = nan; want = R::RATE; }
            if (i == 4) { d.perDistance = 1e6f; want = R::RATE; }
            if (i == 5) { d.innerRadius = 5; want = R::SHAPE; }
            if (i == 6) { d.shape = EffectShape(99); want = R::SHAPE; }
            if (i == 7) { d.life = 0.0f; want = R::LIFE; }
            if (i == 8) { d.life = EffectValue::curve(dead, 2); want = R::LIFE; }
            if (i == 9) { d.size = nan; want = R::VALUE; }
            if (i == 10) { d.speed = EffectValue::curve(back, 2); want = R::CURVE; }
            if (i == 11) { d.speed = EffectValue::curve(outside, 2); want = R::CURVE; }
            if (i == 12) { d.speed = EffectValue::curve(nullptr, 0); want = R::CURVE; }
            if (i == 13) { d.space = EffectSpace(9); want = R::SPACE; }
            const uint32_t e = b.emitter(d);
            if (i == 14) { b.burst(e, 2 * SEC, 1); want = R::BURST; }
            if (i == 15) { b.burst(e, 0, 0); want = R::BURST; }
            if (i == 16) { b.drag(e + 1, 1); want = R::NO_EMITTER; }
            if (i == 17) { b.drag(e, -1); want = R::MODULE; }
            if (i == 18) { b.collidePlane(e, vec3(), vec3()); want = R::MODULE; }
            if (i == 19) { b.noiseWind(e, vec3(1, 1, 0), 0); want = R::MODULE; }
            if (i == 20) { b.force(e, vec3(nan, 0, 0)); want = R::MODULE; }
            if (i == 21) { b.vortex(e, vec3(), 1, 0, vec3()); want = R::MODULE; }
            if (i == 22) { b.sizeOverLife(e, EffectValue::curve(back, 2)); want = R::CURVE; }
            if (i == 23) { b.force(e, vec3(), EffectFrame(5)); b.drag(e, -1); want = R::SPACE; }   // 첫 잘못
            Effect out;
            const R got = b.build(&out);
            if (got != want || !out.emitters().empty()) { std::printf("FAIL 거절 %u: want %u got %u\n", i, uint32_t(want), uint32_t(got)); ++failures; }
        }
        EffectBuilder empty;
        Effect out;
        expect(empty.build(&out) == R::EMITTERS, "이미터 없음");
    }

    void hugeSteps() {
        Effect fx;
        everything(&fx);
        EffectPlayer p;
        p.setEffect(&fx);
        p.play(1);
        const uint64_t dts[] = { 0, 1, 999, 5 * SEC, 100 * SEC, UINT64_MAX, 0, 16 * MS };
        for (uint64_t dt : dts) {
            p.setPosition(p.position() + vec3(1e5f, -1e5f, 0));
            p.update(dt);
            expect(finite(p), "큰 dt 에서도 유한");
        }
        // 힘의 중심과 겹친 자리(거리 0).
        EffectBuilder b;
        EffectEmitterDesc d;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        b.attract(e, vec3(), 100);
        b.vortex(e, vec3(), 100);
        b.speedLimit(e, 0);
        b.collideCircle(e, vec3(), 10);
        b.collideBox(e, vec3(), vec3(10, 10, 0));
        Effect zero;
        b.build(&zero);
        p.setEffect(&zero);
        p.play(0);
        p.update(0);
        p.update(16 * MS);
        expect(finite(p) && p.aliveCount() == 1, "거리 0 에서 유한");
    }

    void strips() {
        // 거리당 10 px 로 뿌리며 오른쪽 300, 아래 400 으로 꺾어 감. 어떻게 쪼개도 점의 PATH 는 10 씩.
        for (uint32_t split = 1; split <= 8; split *= 2) {
            EffectBuilder b;
            EffectEmitterDesc d;
            d.maxParticles = 128;
            d.life = 1.0f;
            d.loop = true;
            d.perDistance = 0.1f;
            d.strip = true;
            b.emitter(d);
            Effect e;
            b.build(&e);
            EffectPlayer p;
            p.setEffect(&e);
            p.play(1);
            p.update(0);
            for (uint32_t i = 1; i <= split; ++i) {
                p.setPosition(vec3(300.0f * float(i) / float(split), 0, 0));
                p.update(480 * MS / split);
            }
            for (uint32_t i = 1; i <= split; ++i) {
                p.setPosition(vec3(300, 400.0f * float(i) / float(split), 0));
                p.update(480 * MS / split);
            }
            const EffectParticles& q = p.particles(0);
            expect(q.hasStrip() && q.count() >= 69 && q.count() <= 70, "띠: 점의 수");
            for (uint32_t i = 0; i < q.count(); ++i) {
                expectNear(at(p, C::PATH, i), 10.0 * i, 0.02, "띠: 거리");
                expect(at(p, C::STRIP, i) == 1.0f, "띠: 하나");
            }
            expect(p.attached(0), "띠: 이미터에 붙음");
            // 앞의 점이 사라져도 남은 점의 거리는 그대로.
            const float kept = at(p, C::PATH, q.count() - 1);
            const uint32_t before = q.count();
            p.update(300 * MS);
            expect(q.count() < before && at(p, C::PATH, q.count() - 1) == kept, "띠: 꼬리가 사라져도 거리는 그대로");
            // warp 는 새 띠이고 뛴 거리는 세지 않음.
            p.warp(vec3(1000, 0, 0));
            expect(!p.attached(0), "띠: warp 뒤에는 안 붙음");
            p.setPosition(vec3(1010, 0, 0));
            p.update(16 * MS);
            expect(at(p, C::STRIP, q.count() - 1) == 2.0f && p.attached(0), "띠: warp 가 끊음");
            expectNear(at(p, C::PATH, q.count() - 1), kept, 0.02, "띠: 뛴 거리는 안 셈");
            p.stop();
            expect(!p.attached(0), "띠: 그치면 떨어짐");
            p.play(1);
            p.update(0);
            p.setPosition(vec3(1030, 0, 0));
            p.update(16 * MS);
            expect(at(p, C::STRIP, 0) == 1.0f && at(p, C::PATH, 0) == 0.0f, "띠: play 가 처음부터");
        }

        // 칼자국: 100 ms 에 90° 돌며 초당 100 개. 점마다 태어난 때의 각이고, 쪼개도 같음.
        for (uint32_t split = 1; split <= 5; split += 4) {
            EffectBuilder b;
            EffectEmitterDesc d;
            d.maxParticles = 32;
            d.life = 1.0f;
            d.rate = 100.0f;
            d.edged = true;
            d.edgeA = vec3(10, 0, 0);
            d.edgeB = vec3(50, 0, 0);
            b.emitter(d);
            Effect e;
            b.build(&e);
            EffectPlayer p;
            p.setEffect(&e);
            p.setPosition(vec3(200, 100, 0));
            p.setAngle(1.0f);
            p.play(1);
            p.update(0);
            for (uint32_t i = 1; i <= split; ++i) {
                p.setAngle(1.0f + 1.5707963f * float(i) / float(split));
                p.update(100 * MS / split);
            }
            expect(p.particles(0).count() == 10, "칼자국: 점의 수");
            for (uint32_t i = 0; i < p.particles(0).count(); ++i) {
                const double a = 1.0 + 1.5707963 * 0.1 * (i + 1);
                expectNear(at(p, C::POSITION_X, i), 200 + 30 * std::cos(a), 2e-3, "칼자국: 가운데 x");
                expectNear(at(p, C::POSITION_Y, i), 100 + 30 * std::sin(a), 2e-3, "칼자국: 가운데 y");
                expectNear(at(p, C::EDGE_X, i), 20 * std::cos(a), 2e-3, "칼자국: 끝 x");
                expectNear(at(p, C::EDGE_Y, i), 20 * std::sin(a), 2e-3, "칼자국: 끝 y");
            }
        }

        // 띠가 아니면 열이 없고, 두 끝이 같은 칼자국은 거절.
        EffectBuilder b;
        b.emitter(EffectEmitterDesc());
        Effect e;
        b.build(&e);
        EffectPlayer p;
        p.setEffect(&e);
        expect(!p.particles(0).hasStrip(), "띠가 아니면 열이 없음");
        EffectEmitterDesc d;
        d.edged = true;
        d.edgeA = d.edgeB = vec3(3, 4, 0);
        b.emitter(d);
        expect(b.build(&e) == R::SHAPE, "거절: 칼자국의 두 끝이 같음");
    }
}

namespace {
    /// 빔이 쓰는 것(FX2c): 표적과 파티클마다의 난수.
    void beams() {
        EffectBuilder b;
        const uint32_t e = b.emitter(single()), f = b.emitter(single());
        b.burst(e, 0, 2);
        b.burst(f, 0, 2);
        Effect fx;
        expect(b.build(&fx) == R::OK, "beam: 정의");
        EffectPlayer p, q, other;
        for (EffectPlayer* one : { &p, &q, &other }) {
            one->setEffect(&fx);
            one->play(one == &other ? 8 : 7);
        }
        expect(!p.hasTarget(), "표적: 처음에는 없음");
        p.setTarget(vec3(3, 4, 5));
        const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
        p.setTarget(vec3(nan, 0, 0));
        p.setTarget(vec3(0, inf, 0));
        expect(p.hasTarget() && p.targetPosition().x == 3.0f && p.targetPosition().y == 4.0f && p.targetPosition().z == 5.0f, "표적: 유한하지 않은 값은 무시");
        p.update(16 * MS);
        q.update(16 * MS);
        expect(hash(p) == hash(q), "표적: 파티클에는 영향 없음");
        p.stop();
        p.play(7);
        expect(p.hasTarget(), "표적: stop·play 뒤에도 남음");
        p.clearTarget();
        expect(!p.hasTarget(), "표적: 지움");
        q.setTarget(vec3(nan, nan, nan));
        expect(!q.hasTarget(), "표적: 틀린 값만 주면 없는 그대로");

        expect(p.particleRandom(0, 1) == q.particleRandom(0, 1), "난수: 같은 시드면 같음");
        const uint64_t base = p.particleRandom(0, 1).next();
        expect(base != p.particleRandom(0, 0).next() && base != p.particleRandom(1, 1).next() && base != other.particleRandom(0, 1).next(), "난수: 순번·이미터·시드마다 다름");
        p.update(500 * MS);
        expect(p.particleRandom(0, 1) == q.particleRandom(0, 1), "난수: 시간이 지나도 그대로");
    }
}

namespace {
    using Sub = EffectSubEvent;

    EffectSubEmitter rule(Sub on, uint32_t child, uint32_t count = 1, float perDistance = 0.0f) {
        EffectSubEmitter r;
        r.on = on;
        r.emitter = child;
        r.count = count;
        r.perDistance = perDistance;
        return r;
    }
    /// 스스로 뿌리지 않는 이미터.
    EffectEmitterDesc quiet(float life = 10.0f) {
        EffectEmitterDesc d;
        d.life = life;
        return d;
    }
    /// ms 를 dt 씩(마지막은 나머지) 진행합니다.
    void run(EffectPlayer& p, uint32_t ms, uint32_t dt) {
        for (uint32_t at = 0; at < ms; at += dt) { p.update((ms - at < dt ? ms - at : dt) * MS); }
    }
    constexpr uint32_t SPLITS[] = { 1, 7, 16, 50, 500 };

    /// 사건마다의 때·자리·수.
    void subEvents() {
        const EffectKey shrink[2] = { { 0.0f, 5.0f }, { 1.0f, 1.0f } };
        for (uint32_t dt : SPLITS) {
            EffectBuilder b;
            EffectEmitterDesc d = single(100);
            d.life = 0.25f;
            const uint32_t e = b.emitter(d);
            EffectEmitterDesc c = quiet();
            c.size = EffectValue::curve(shrink, 2);
            c.center = vec3(0, 3, 0);
            const uint32_t death = b.emitter(c), birth = b.emitter(c), trail = b.emitter(c);
            b.burst(e, 100 * MS, 1);
            EffectSubEmitter r = rule(Sub::DEATH, death, 3);
            r.inheritVelocity = 0.5f;
            b.subEmitter(e, r);
            b.subEmitter(e, rule(Sub::BIRTH, birth, 2));
            b.subEmitter(e, rule(Sub::DISTANCE, trail, 1, 0.1f));
            Effect fx;
            expect(b.build(&fx) == R::OK, "sub: 정의");
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(3);
            run(p, 500, dt);
            // 100 ms 에 나서 350 ms 에 (125, 50) 에서 죽음. 자식은 거기서 50 px/s 로 150 ms.
            expect(p.particles(0).count() == 0 && p.particles(death).count() == 3 && p.emitted(death) == 3, "sub: 죽음의 수");
            for (uint32_t i = 0; i < p.particles(death).count(); ++i) {
                expect(p.particles(death).birth()[i] == 350000u, "sub: 죽은 때");
                expectNear(at(p, C::POSITION_X, i, death), 132.5, 0.01, "sub: 죽은 자리 + 물려받은 속도");
                expectNear(at(p, C::POSITION_Y, i, death), 53, 0.001, "sub: 자식의 center");
                expectNear(at(p, C::SIZE_X, i, death), 1, 1e-4, "sub: 죽음은 곡선의 끝");
            }
            expect(p.particles(birth).count() == 2 && p.particles(birth).birth()[0] == 100000u, "sub: 태어남");
            expectNear(at(p, C::POSITION_X, 0, birth), 100, 0.001, "sub: 태어난 자리");
            expectNear(at(p, C::SIZE_X, 1, birth), 5, 1e-4, "sub: 태어남은 곡선의 처음");
            // 25 px 을 가며 10 px 마다: 200·300 ms.
            expect(p.particles(trail).count() == 2, "sub: 거리당 수");
            for (uint32_t i = 0; i < p.particles(trail).count(); ++i) {
                expectNear(p.particles(trail).birth()[i], 200000.0 + 100000.0 * i, 3, "sub: 거리당 때");
                expectNear(at(p, C::POSITION_X, i, trail), 110.0 + 10.0 * i, 0.01, "sub: 거리당 자리");
                expectNear(at(p, C::SIZE_X, i, trail), 5.0 - 4.0 * (0.4 + 0.4 * i), 0.001, "sub: 부모의 나이로 읽는 곡선");
            }
        }
    }

    /// 부모 여럿이 저마다 다른 때에 죽어도 순번·때·자리가 프레임 나눔과 무관. 세 단으로 이어짐.
    void subChain() {
        EffectBuilder b;
        EffectEmitterDesc d = single();
        d.maxParticles = 64;
        d.speed = EffectValue::range(50, 200);
        d.direction = EffectValue::range(0, 6);
        d.life = EffectValue::range(0.02f, 0.3f);
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 40);
        EffectEmitterDesc m = quiet();
        m.maxParticles = 256;
        m.life = EffectValue::range(0.005f, 0.2f);
        m.speed = 100;
        m.direction = EffectValue::range(0, 6);
        const uint32_t middle = b.emitter(m);
        EffectEmitterDesc l = quiet();
        l.maxParticles = 1024;
        l.speed = EffectValue::range(10, 20);
        const uint32_t last = b.emitter(l);
        b.subEmitter(e, rule(Sub::DEATH, middle, 3));
        b.subEmitter(middle, rule(Sub::DEATH, last, 2));
        Effect fx;
        expect(b.build(&fx) == R::OK, "chain: 정의");
        EffectPlayer fine, coarse;
        fine.setEffect(&fx);
        fine.play(11);
        run(fine, 600, 1);
        expect(fine.particles(last).count() == 240 && fine.emitted(middle) == 120 && fine.emitted(last) == 240, "chain: 40 → 120 → 240");
        for (uint32_t dt : SPLITS) {
            coarse.setEffect(&fx);
            coarse.play(11);
            run(coarse, 600, dt);
            const EffectParticles& p = fine.particles(last);
            const EffectParticles& q = coarse.particles(last);
            bool same = p.count() == q.count();
            float off = 0.0f;
            for (uint32_t i = 0; same && i < p.count(); ++i) {
                same = p.birth()[i] == q.birth()[i] && p.ordinal()[i] == q.ordinal()[i] && at(fine, C::VELOCITY_X, i, last) == at(coarse, C::VELOCITY_X, i, last);
                off = std::fmax(off, std::fabs(at(fine, C::POSITION_X, i, last) - at(coarse, C::POSITION_X, i, last)) + std::fabs(at(fine, C::POSITION_Y, i, last) - at(coarse, C::POSITION_Y, i, last)));
            }
            expect(same, "chain: 때·순번이 프레임 나눔과 무관");
            expectNear(off, 0, 0.02, "chain: 자리도");
            expect(finite(coarse), "chain: 유한");
        }
        // 끝남: 마지막 자식까지 사라진 뒤.
        coarse.update(9300 * MS);
        expect(!coarse.finished() && coarse.aliveCount() > 0, "chain: 자식이 있으면 안 끝남");
        coarse.update(1000 * MS);
        expect(coarse.finished() && coarse.aliveCount() == 0, "chain: 끝남");
    }

    void subCollide() {
        for (uint32_t k = 0; k < 4; ++k) {   // 0 튐, 1 문턱 위, 2 사라짐, 3 바닥에 놓임
            EffectBuilder b;
            EffectEmitterDesc d = single(k == 3 ? 0.0f : 100.0f);
            d.direction = 1.5707963f;
            d.life = 5.0f;
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, 1);
            const uint32_t hit = b.emitter(quiet()), gone = b.emitter(quiet());
            EffectBounce w;
            w.bounce = k == 3 ? 0.0f : 0.8f;
            w.kill = k == 2;
            if (k == 3) { b.force(e, vec3(0, 400, 0)); }
            b.collidePlane(e, vec3(0, 100, 0), vec3(0, -1, 0), w);
            EffectSubEmitter r = rule(Sub::COLLIDE, hit, 2);
            r.minSpeed = k == 1 ? 150.0f : k == 2 ? 1000.0f : 50.0f;
            b.subEmitter(e, r);
            b.subEmitter(e, rule(Sub::DEATH, gone));
            Effect fx;
            expect(b.build(&fx) == R::OK, "collide: 정의");
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(1);
            run(p, 2000, 16);
            expect(p.emitted(hit) == (k == 1 ? 0u : 2u), k == 3 ? "collide: 놓인 것은 처음 한 번" : k == 2 ? "collide: 사라지는 것은 문턱과 무관" : "collide: 문턱");
            expect(p.emitted(gone) == (k == 2 ? 1u : 0u), "collide: 사라짐도 죽음");
            for (uint32_t i = 0; i < p.particles(hit).count(); ++i) {
                expectNear(at(p, C::POSITION_Y, i, hit), 100, 0.001, "collide: 면 위");
                expectNear(p.particles(hit).birth()[i], 500000, 16000, "collide: 때");
            }
        }
    }

    /// 물려받기, 짧은 부모, 그침·지움, 미리 돌리기.
    void subLife() {
        for (uint32_t k = 0; k < 3; ++k) {
            EffectBuilder b;
            EffectEmitterDesc d = single(1000);
            d.life = 0.01f;   // 걸음보다 짧음
            d.color = vec4(0.5f, 1, 0.25f, 1);
            const uint32_t e = b.emitter(d);
            b.burst(e, 20 * MS, 1);
            EffectEmitterDesc c = quiet();
            c.color = vec4(1, 0.5f, 1, 0.5f);
            const uint32_t f = b.emitter(c), g = b.emitter(quiet());
            EffectSubEmitter r = rule(Sub::DEATH, f);
            r.inheritColor = float(k) * 0.5f;
            b.subEmitter(e, r);
            b.subEmitter(e, rule(Sub::DISTANCE, g, 1, 0.4f));
            Effect fx;
            b.build(&fx);
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(1);
            p.update(50 * MS);
            expect(p.particles(e).count() == 0 && p.particles(f).count() == 1 && p.particles(g).count() == 4, "짧은 부모: 자식의 수");
            if (p.particles(f).count() != 1) { return; }
            expect(p.particles(f).birth()[0] == 30000u, "짧은 부모: 죽은 때");
            expectNear(at(p, C::POSITION_X, 0, f), 110, 0.01, "짧은 부모: 죽은 자리");
            const float part = float(k) * 0.5f;
            expectNear(at(p, C::COLOR_R, 0, f), 1.0f - 0.5f * part, 1e-5, "색 물려받기 r");
            expectNear(at(p, C::COLOR_G, 0, f), 0.5, 1e-5, "색 물려받기 g");
            expectNear(at(p, C::COLOR_B, 0, f), 1.0f - 0.75f * part, 1e-5, "색 물려받기 b");
        }

        EffectBuilder b;
        EffectEmitterDesc d = single(100);
        d.life = 0.2f;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        EffectEmitterDesc c = quiet(0.1f);
        c.loop = true;   // 안 봄
        const uint32_t f = b.emitter(c);
        b.subEmitter(e, rule(Sub::DEATH, f));
        Effect fx;
        b.build(&fx);
        EffectPlayer p;
        p.setEffect(&fx);
        p.play(1);
        p.update(100 * MS);
        p.stop();
        p.update(120 * MS);
        expect(p.particles(f).count() == 1 && !p.finished(), "stop 뒤에도 살아 있던 부모는 냄");
        p.update(100 * MS);
        expect(p.finished(), "자식의 loop 는 안 봄");
        p.play(1);
        p.update(100 * MS);
        p.clear();
        p.update(200 * MS);
        expect(p.emitted(f) == 0 && p.finished(), "clear 는 죽음이 아님");

        // 미리 돌리기 = 그만큼 먼저 돌린 것.
        Effect warm, cold;
        for (uint32_t k = 0; k < 2; ++k) {
            EffectBuilder w;
            EffectEmitterDesc a = single(100);
            a.maxParticles = 64;
            a.loop = true;
            a.rate = 30;
            a.life = 0.3f;
            a.direction = EffectValue::range(0, 6);
            a.prewarmNs = k ? 0 : 1000 * MS;
            const uint32_t i = w.emitter(a);
            EffectEmitterDesc t = quiet(0.4f);
            t.maxParticles = 512;
            t.speed = EffectValue::range(10, 50);
            const uint32_t j = w.emitter(t);
            w.subEmitter(i, rule(Sub::DEATH, j, 2));
            w.subEmitter(i, rule(Sub::DISTANCE, j, 1, 0.1f));
            expect(w.build(k ? &cold : &warm) == R::OK, "prewarm: 정의");
        }
        EffectPlayer x, y;
        x.setEffect(&warm);
        y.setEffect(&cold);
        x.play(5);
        y.play(5);
        for (uint32_t k = 0; k < 20; ++k) { y.update(50 * MS); }
        x.update(100 * MS);
        y.update(100 * MS);
        expect(x.particles(1).count() > 20 && hash(x) == hash(y), "prewarm: 먼저 돌린 것과 같음");
        expect(x.time() == 100 * MS, "prewarm: 재생 시각에는 안 듦");
    }

    /// LOCAL 부모 → WORLD 자식, warp.
    void subSpaces() {
        EffectBuilder b;
        EffectEmitterDesc d;
        d.space = EffectSpace::LOCAL;
        d.center = vec3(100, 0, 0);
        d.speed = 100;
        d.life = 0.1f;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        const uint32_t f = b.emitter(quiet());
        EffectEmitterDesc l = quiet();
        l.space = EffectSpace::LOCAL;
        const uint32_t g = b.emitter(l);
        EffectSubEmitter r = rule(Sub::DEATH, f);
        r.inheritVelocity = 1.0f;
        b.subEmitter(e, r);
        r.emitter = g;
        b.subEmitter(e, r);
        Effect fx;
        expect(b.build(&fx) == R::OK, "space: 정의");
        EffectPlayer p;
        p.setEffect(&fx);
        p.setPosition(vec3(10, 0, 0));
        p.setAngle(1.5707963f);
        p.play(1);
        p.update(100 * MS);
        expect(p.particles(f).count() == 1 && p.particles(g).count() == 1, "space: 수");
        expectNear(at(p, C::POSITION_X, 0, f), 10, 0.001, "space: 월드 x");
        expectNear(at(p, C::POSITION_Y, 0, f), 110, 0.001, "space: 월드 y");
        expectNear(at(p, C::VELOCITY_Y, 0, f), 100, 0.001, "space: 월드 속도");
        expectNear(at(p, C::POSITION_X, 0, g), 110, 0.001, "space: LOCAL 자식은 이미터 좌표");

        // 제자리에 있는 LOCAL 부모가 이미터를 따라 움직이며 월드에 꼬리를 남김.
        EffectBuilder t;
        EffectEmitterDesc o;
        o.space = EffectSpace::LOCAL;
        o.life = 100.0f;
        const uint32_t i = t.emitter(o);
        t.burst(i, 0, 1);
        EffectEmitterDesc s = quiet(100.0f);
        s.strip = true;
        const uint32_t j = t.emitter(s);
        t.subEmitter(i, rule(Sub::DISTANCE, j, 1, 0.1f));
        Effect tail;
        expect(t.build(&tail) == R::OK, "warp: 정의");
        EffectPlayer q;
        q.setEffect(&tail);
        q.play(1);
        q.update(0);
        q.setPosition(vec3(35, 0, 0));
        q.update(100 * MS);
        expect(q.particles(j).count() == 4, "warp: 0·10·20·30");
        q.warp(vec3(1000, 0, 0));
        q.update(16 * MS);
        expect(q.particles(j).count() == 4, "warp: 건너뛴 길에는 없음");
        q.setPosition(vec3(1010, 0, 0));
        q.update(100 * MS);
        expect(q.particles(j).count() == 5, "warp: 이어 셈");
        expectNear(at(q, C::POSITION_X, 4, j), 1005, 0.01, "warp: 나머지 거리");
        expect(at(q, C::STRIP, 3, j) == 1.0f && at(q, C::STRIP, 4, j) == 2.0f, "warp: 새 띠");
    }

    void subTails() {
        for (uint32_t dt : SPLITS) {
            EffectBuilder b;
            EffectEmitterDesc d = single(100);
            d.shape = EffectShape::LINE;
            d.end = vec3(100, 90, 0);
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, 2);
            EffectEmitterDesc c = quiet(0.2f);
            c.strip = true;
            const uint32_t f = b.emitter(c);
            b.subEmitter(e, rule(Sub::DISTANCE, f, 1, 0.1f));
            Effect fx;
            expect(b.build(&fx) == R::OK, "tail: 정의");
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(2);
            Array<EffectStripHead> heads;
            run(p, 55, dt);
            p.heads(f, &heads);
            expect(p.particles(f).count() == 2 && at(p, C::PATH, 0, f) == 0.0f, "tail: 태어난 자리에 점");
            run(p, 400, dt);   // 455 ms: 앞의 점(255 ms 전)은 사라짐, 30·40 px 의 것이 남음
            const EffectParticles& q = p.particles(f);
            expect(q.hasStrip() && q.count() == 4 && p.emitted(f) == 10, "tail: 점의 수");
            p.heads(f, &heads);
            expect(heads.size() == 2, "tail: 머리의 수");
            for (uint32_t i = 0; i < q.count(); ++i) {
                const float strip = at(p, C::STRIP, i, f), path = at(p, C::PATH, i, f);
                const uint32_t k = strip == 1.0f ? 0 : 1;
                expect(strip == 1.0f || strip == 2.0f, "tail: 띠 번호");
                expectNear(at(p, C::POSITION_Y, i, f), at(p, C::POSITION_Y, k, e), 0.001, "tail: 제 부모의 줄");
                expectNear(at(p, C::POSITION_X, i, f), 100.0 + path, 0.01, "tail: 간 거리");
                expectNear(path, i < 2 ? 30 : 40, 0.01, "tail: 사라져도 그대로인 거리");
            }
            for (uint32_t i = 0; i < heads.size(); ++i) {
                expect(heads[i].strip == float(i + 1), "tail: 머리의 띠");
                expectNear(heads[i].path, 45.5, 0.01, "tail: 머리의 거리");
                expectNear(heads[i].position.x, at(p, C::POSITION_X, i, e), 0.001, "tail: 머리의 자리");
            }
            p.heads(e, &heads);
            expect(heads.empty(), "tail: 하위 이미터가 아니면 없음");
        }
    }

    void subLimits() {
        for (uint32_t k = 0; k < 3; ++k) {
            EffectBuilder b;
            EffectEmitterDesc d = single(k == 2 ? 1e6f : 0.0f);
            d.maxParticles = 3000;
            d.life = k == 2 ? 1.0f : 0.01f;
            const uint32_t e = b.emitter(d);
            b.burst(e, 0, k == 1 ? 2000 : 1);
            EffectEmitterDesc c = quiet();
            c.maxParticles = k == 0 ? 2 : 1;
            const uint32_t f = b.emitter(c);
            b.subEmitter(e, k == 2 ? rule(Sub::DISTANCE, f, 1, 1.0f) : rule(Sub::DEATH, f, k == 0 ? 5 : 1));
            Effect fx;
            expect(b.build(&fx) == R::OK, "limit: 정의");
            EffectPlayer p;
            p.setEffect(&fx);
            p.play(1);
            p.update(50 * MS);
            const uint64_t want = k == 0 ? 5 : k == 1 ? 2000 : 50000;
            const uint32_t alive = p.particles(f).count();
            expect(alive == c.maxParticles, "limit: 최대 개수");
            expectNear(double(p.emitted(f)), double(want), k == 2 ? 2 : 0, "limit: 넘친 것도 셈");
            expect(p.dropped(f) + alive == p.emitted(f), "limit: 못 뿌린 수");
        }
    }

    void subRejections() {
        for (uint32_t k = 0; k < 17; ++k) {
            EffectBuilder b;
            EffectEmitterDesc d = single(), c = quiet();
            EffectSubEmitter r = rule(k == 5 || k == 6 || k == 7 || k == 16 ? Sub::DISTANCE : Sub::DEATH, 1, 1, k == 5 ? 0.0f : k == 6 ? 1000.0f : 0.1f);
            uint32_t parent = 0;
            if (k == 0) { r.emitter = 0; }
            else if (k == 1) { parent = 1; r.emitter = 0; }
            else if (k == 2) { r.emitter = 9; }
            else if (k == 3) { c.rate = 1; }
            else if (k == 4) { r.count = 0; }
            else if (k == 7) { c.perDistance = 1; }
            else if (k == 8) { c.space = EffectSpace::LOCAL; }
            else if (k == 9) { c.strip = true; }
            else if (k == 10) { r.inheritColor = 1.5f; }
            else if (k == 11) { r.inheritVelocity = std::numeric_limits<float>::infinity(); }
            else if (k == 12) { r.minSpeed = -1; }
            else if (k == 13) { r.on = Sub(9); }
            else if (k == 16) {
                c.edged = true;
                c.edgeB = vec3(0, 9, 0);
            }
            b.emitter(d);
            b.emitter(c);
            if (k == 14) { b.burst(1, 0, 1); }
            b.subEmitter(parent, r);
            if (k == 15) { b.burst(1, 0, 1); }
            Effect fx;
            const R got = b.build(&fx);
            if (got != (k == 2 ? R::NO_EMITTER : R::SUB_EMITTER)) { std::printf("FAIL sub 거절 %u: %u\n", k, uint32_t(got)); ++failures; }
        }
        // 띠 자식은 거리당이면 됨, 같은 자식을 부모 둘이 씀.
        EffectBuilder b;
        b.emitter(single());
        b.emitter(single());
        EffectEmitterDesc c = quiet();
        c.strip = true;
        b.emitter(c);
        b.subEmitter(0, rule(Sub::DISTANCE, 2, 1, 0.1f));
        b.subEmitter(1, rule(Sub::DISTANCE, 2, 1, 0.1f));
        Effect fx;
        expect(b.build(&fx) == R::OK && fx.subEmitters().size() == 2 && fx.emitters()[2].child && !fx.emitters()[1].child, "sub: 부모 둘");
    }

    /// 타임라인의 사건·클립으로 켜고 끔.
    void timelines() {
        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 256;
        d.loop = true;
        d.rate = 100;
        d.life = 0.1f;
        const uint32_t e = b.emitter(d);
        b.burst(e, 0, 1);
        Effect fx;
        b.build(&fx);
        constexpr uint32_t BOOM = 1, AURA = 2;
        const auto build = [&](TimelineLoop loop, Timeline* out) {
            TimelineBuilder t(SEC, loop);
            t.event(200 * MS, BOOM);
            t.clip(0, 500 * MS, AURA);
            t.clip(400 * MS, 600 * MS, AURA);   // 겹침
            t.clip(900 * MS, 910 * MS, AURA);   // 짧음
            expect(t.build(out) == TimelineBuilder::Result::OK, "타임라인 짓기");
        };
        Timeline once, repeat;
        build(TimelineLoop::ONCE, &once);
        build(TimelineLoop::REPEAT, &repeat);
        TimelinePlayer t;
        EffectPlayer boom, aura;
        boom.setEffect(&fx);
        aura.setEffect(&fx);
        uint32_t booms = 0, auras = 0;
        const auto follow = [&] {
            booms += boom.follow(t, BOOM, 5);
            auras += aura.follow(t, AURA, 5);
        };
        const auto step = [&](uint32_t ms) {
            t.update(ms * MS);
            follow();
            boom.update(ms * MS);
            aura.update(ms * MS);
        };
        const auto start = [&](const Timeline& tl) {
            t.setTimeline(&tl);
            t.play();
            booms = auras = 0;
            follow();
        };
        start(once);
        expect(auras == 1 && booms == 0 && aura.isPlaying() && !boom.isPlaying(), "시각 0 의 클립은 play 에서");
        step(200);
        expect(booms == 1 && boom.time() == 200 * MS && boom.emitted(0) == 21, "사건에 재생, 그 프레임의 처음부터 셈");
        step(150);
        expect(auras == 1 && aura.emitted(0) == 36, "클립 안에서는 다시 재생하지 않음");
        step(100);   // 450: 둘째 클립에 들어감 → 처음부터
        expect(auras == 2 && aura.emitted(0) == 11, "겹친 클립에 들어가면 다시 처음부터");
        step(100);   // 550: 첫 클립에서 나왔지만 둘째 안
        expect(aura.emitted(0) == 21, "하나라도 안이면 그치지 않음");
        step(50);    // 600: 모두 나옴
        const uint64_t stopped = aura.emitted(0);
        expect(stopped == 21 && aura.aliveCount() > 0, "나오면 그침, 살아 있는 것은 남음");
        step(200);   // 800
        expect(aura.emitted(0) == stopped && aura.finished() && boom.emitted(0) == 81 && booms == 1, "사건으로 켠 것은 계속");
        step(150);   // 950: 짧은 클립을 통째로 지나감
        expect(auras == 3 && aura.emitted(0) == 0 && !boom.finished(), "통째로 지나간 클립은 아무것도 뿌리지 않음");

        // 되풀이: 끝과 딱 맞아도 다시 켬.
        start(repeat);
        step(500);
        step(500);
        expect(auras == 3 && booms == 1 && aura.isPlaying() && aura.emitted(0) == 51, "되풀이의 이음에서 다시 재생");
        step(300);
        expect(booms == 2 && aura.emitted(0) == 81, "다음 바퀴");

        // 소리 없는 옮기기: 나가면 그치고, 들어가면 켜지 않음.
        t.seek(700 * MS, false);
        follow();
        expect(!aura.follow(t, AURA, 5), "소리 없는 seek 는 재생하지 않음");
        const uint64_t before = aura.emitted(0);
        aura.update(50 * MS);
        expect(aura.emitted(0) == before, "소리 없이 나가도 그침");
        t.seek(100 * MS, false);
        expect(!aura.follow(t, AURA, 5), "소리 없이 들어가면 켜지 않음");

        // 거꾸로.
        start(once);
        t.setSpeed(-TimelinePlayer::SPEED_ONE);
        t.seek(700 * MS, false);
        follow();
        aura.clear();
        auras = booms = 0;
        step(150);   // 550
        expect(auras == 1 && aura.emitted(0) == 16, "거꾸로 들어가도 켬");
        step(400);   // 150
        expect(booms == 1 && auras == 2, "거꾸로 지난 사건");
        step(150);
        step(10);
        const uint64_t left = aura.emitted(0);
        step(10);
        expect(aura.emitted(0) == left, "거꾸로 나가도 그침");
        t.setSpeed(TimelinePlayer::SPEED_ONE);

        // 손으로 play 한 것은 그치지 않음. 타임라인을 바꾸면 클립으로 켠 것은 그침.
        start(once);
        aura.play(1);
        t.seek(700 * MS, false);
        follow();
        aura.update(100 * MS);
        expect(aura.emitted(0) == 11, "손으로 켠 것은 두고 봄");
        start(once);
        t.setTimeline(nullptr);
        follow();
        aura.update(100 * MS);
        expect(aura.emitted(0) == 0, "타임라인이 없어지면 그침");

        // 정의가 바뀌어 다시 재생해도 클립으로 켠 것임을 기억.
        start(once);
        step(100);
        Effect other;
        b.emitter(d);
        b.build(&other);
        fx = std::move(other);
        step(100);
        expect(aura.isPlaying() && aura.emitted(0) == 10, "바뀐 정의로 처음부터");
        t.seek(700 * MS, false);
        follow();
        const uint64_t kept = aura.emitted(0);
        aura.update(100 * MS);
        expect(aura.emitted(0) == kept, "바뀐 뒤에도 클립을 나오면 그침");

        // 하위 타임라인의 사건.
        TimelineBuilder outer(2 * SEC, TimelineLoop::ONCE);
        outer.clip(SEC, 2 * SEC, 9, &once);
        Timeline nested;
        expect(outer.build(&nested) == TimelineBuilder::Result::OK, "하위 짓기");
        start(nested);
        step(1000);
        expect(auras == 1 && booms == 0, "하위의 클립");
        step(200);
        expect(booms == 1, "하위의 사건");
        EffectPlayer empty;
        expect(!empty.follow(t, BOOM, 0), "정의가 없으면 false");
    }
}

int main() {
    determinism();
    totals();
    capacityLimit();
    exactLife();
    values();
    modules();
    wind();
    insideFrame();
    spaces();
    order();
    shapes();
    playback();
    rejections();
    hugeSteps();
    strips();
    beams();
    subEvents();
    subChain();
    subCollide();
    subLife();
    subSpaces();
    subTails();
    subLimits();
    subRejections();
    timelines();
    if (failures) { std::printf("%d failed\n", failures); return 1; }
    std::printf("effect: all passed\n");
    return 0;
}
