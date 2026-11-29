#ifndef YR_HL_SHADOW_CPU_H_
#define YR_HL_SHADOW_CPU_H_

// 2D 높이 라이팅(spec-32)의 CPU 판 — 시험 전용. gpu/hl_shadow 가 씁니다(HLc 의 주 경로 CPU 기준으로도 다시 씀).
//   조명      lighting2d_main.glsl 의 yrShade2D 와 같은 식(shade).
//   기준 판   shadow2d_reference.glsl 와 같은 식·같은 차례(referenceVisibility). G 버퍼 픽셀 = 월드 + 오프셋(카메라 항등만).
//   주 경로   R16F 판단용 모의(spec-32 축 4·7, HLb 갈래 4): 점·스폿은 광원 중심 극좌표(줄 = 각도, 칸 = 거리 1 텍셀)에서 줄마다 기울기
//             (h_L − H(r)) / r 의 누적 최솟값, 방향광은 빛 방향으로 돌린 격자에서 (H + t·k) 의 누적 최댓값. 누적값을 fp16 으로 저장하는 판과
//             fp32 판을 같이 냄(polarVisibility·sweepVisibility). 반그림자 없이(가림 0·1).
//   HORIZON   Lighting2D 주 경로(HLc)의 같은 식: 배정(Lighting2D::execute) + 누적(shadow2d_scan.comp — 칸마다 가림체 (H_b, r_b)) + 읽기(shadow2d_horizon.glsl —
//             픽셀에서 본 지평선 각) — Horizon. 비교 후보 MAX_MIP(HLg, shadow2d_maxmip.glsl)는 같은 판정을 텍셀 하나씩 걷는 DDA 로 — maxMipVisibility.
//             방향광 회전 격자(HLf)도 Horizon(assignDirectional — 배정·간격 배율, build·visibility 의 방향광 판).
#include "../../src/math/yr_math.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"

#include <cmath>
#include <cstdint>

namespace yr {
    namespace hlshadow {
        constexpr float PI = 3.14159265f;
        constexpr float BIAS = 0.01f;
        constexpr int MAX_STEPS = 4096;

        /// float → 반정밀도 → float(가장 가까운 짝수로).
        inline float toHalf(float f) {
            if (f == 0.0f || !std::isfinite(f)) { return f; }
            int e;
            std::frexp(std::fabs(f), &e);
            const float step = std::ldexp(1.0f, yr::max(e, -13) - 11);
            return std::copysign(std::nearbyint(std::fabs(f) / step) * step, f);
        }

        /// G 버퍼 높이 칸(픽셀 x 오른쪽, y 아래). 밖은 읽지 않음(부르는 쪽이 거름).
        struct HeightField {
            Array<float> h;
            int w = 0, ht = 0;
            vec2 offset{ 0, 0 };   // 월드 → G 버퍼 픽셀
            void reset(int width, int height, vec2 off) { w = width; ht = height; offset = off; h.resize(size_t(width) * size_t(height)); yr::fill(h.begin(), h.end(), 0.0f); }
            float at(int x, int y) const { return h[size_t(y) * size_t(w) + size_t(x)]; }
            float& at(int x, int y) { return h[size_t(y) * size_t(w) + size_t(x)]; }
            bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < ht; }
            /// 월드 점의 칸 높이(밖이면 0).
            float atWorld(float wx, float wy) const {
                const int x = int(std::floor(wx + offset.x)), y = int(std::floor(wy + offset.y));
                return inside(x, y) ? at(x, y) : 0.0f;
            }
        };

        struct Light {
            int type;          // 0 방향, 1 점, 2 스폿
            vec3 pos;          // 자리 xy, 높이
            float range;
            vec3 dir;          // 나아가는 방향(방향광 3D, 스폿 xy)
            vec3 color;        // 색 × 세기
            float cosIn, cosOut;
            float radius;      // 광원 크기
        };

        inline vec3 add(const vec3& a, const vec3& b) { return vec3(a.x + b.x, a.y + b.y, a.z + b.z); }
        inline vec3 sub(const vec3& a, const vec3& b) { return vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
        inline vec3 mul(const vec3& a, float s) { return vec3(a.x * s, a.y * s, a.z * s); }
        inline float dot3(const vec3& a, const vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        inline vec3 norm(const vec3& a) { const float l = std::sqrt(dot3(a, a)); return mul(a, 1.0f / l); }
        inline vec3 cross3(const vec3& a, const vec3& b) { return vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }

        /// lighting2d_main.glsl 의 yrShade2D.
        inline vec3 shade(const Light& L, const vec3& p, const vec3& n, const vec3& albedo, float roughness, float f0) {
            vec3 radiance = L.color;
            vec3 l;
            if (L.type == 0) { l = mul(L.dir, -1.0f); }
            else {
                const vec3 t = sub(L.pos, p);
                const float dxy = std::sqrt(t.x * t.x + t.y * t.y);
                if (dxy >= L.range) { return vec3(0, 0, 0); }
                const float q = dxy / L.range, q2 = q * q;
                const float w = yr::clamp(1.0f - q2 * q2, 0.0f, 1.0f);
                radiance = mul(radiance, w * w);
                if (L.type == 2) {
                    const float cd = dxy > 1e-4f ? (-t.x / dxy) * L.dir.x + (-t.y / dxy) * L.dir.y : 1.0f;
                    const float s = yr::clamp((cd - L.cosOut) / yr::max(L.cosIn - L.cosOut, 1e-4f), 0.0f, 1.0f);
                    radiance = mul(radiance, s * s);
                }
                l = mul(t, 1.0f / yr::max(std::sqrt(dot3(t, t)), 1e-6f));
            }
            const float nl = dot3(n, l);
            if (nl <= 0.0f) { return vec3(0, 0, 0); }
            const float nv = yr::max(n.z, 1e-4f);
            const float r = yr::max(roughness, 0.04f), a = r * r, a2 = a * a, k = (r + 1) * (r + 1) / 8;
            const vec3 h = norm(vec3(l.x, l.y, l.z + 1.0f));
            const float nh = yr::max(dot3(n, h), 0.0f), vh = yr::max(h.z, 0.0f);
            const float dd = nh * nh * (a2 - 1) + 1;
            const float D = a2 / (PI * dd * dd);
            const float G = (nv / (nv * (1 - k) + k)) * (nl / (nl * (1 - k) + k));
            const float F = f0 + (1 - f0) * std::pow(1 - vh, 5.0f);
            const float spec = D * G * F / (4 * nv * nl);
            return vec3(((1 - F) * albedo.x + PI * spec) * radiance.x * nl, ((1 - F) * albedo.y + PI * spec) * radiance.y * nl,
                        ((1 - F) * albedo.z + PI * spec) * radiance.z * nl);
        }

        // ---------------------------------------------------------------- 기준 판(shadow2d_reference.glsl)

        inline bool rayBlocked(const HeightField& hf, const vec3& a, const vec3& b, float step) {
            const vec2 ga(a.x + hf.offset.x, a.y + hf.offset.y), gb(b.x + hf.offset.x, b.y + hf.offset.y);
            const float len = std::sqrt((gb.x - ga.x) * (gb.x - ga.x) + (gb.y - ga.y) * (gb.y - ga.y));
            const int n = yr::min(int(std::ceil(len / yr::max(step, 1e-3f))), MAX_STEPS);
            for (int i = 1; i < n; ++i) {
                const float f = float(i) / float(n);
                const float gx = ga.x * (1 - f) + gb.x * f, gy = ga.y * (1 - f) + gb.y * f;
                const int tx = int(std::floor(gx)), ty = int(std::floor(gy));
                if (!hf.inside(tx, ty)) { return false; }
                const float z = a.z * (1 - f) + b.z * f;
                if (hf.at(tx, ty) > z + BIAS) { return true; }
            }
            return false;
        }

        inline vec3 farPoint(const HeightField& hf, const vec3& a, const vec3& l) {
            const float lxy = std::sqrt(l.x * l.x + l.y * l.y);
            if (lxy < 1e-5f) { return a; }
            const float gax = a.x + hf.offset.x, gay = a.y + hf.offset.y;
            const float gdx = l.x / lxy, gdy = l.y / lxy;
            const float tx = gdx > 1e-6f ? (float(hf.w) - gax) / gdx : gdx < -1e-6f ? -gax / gdx : 1e9f;
            const float ty = gdy > 1e-6f ? (float(hf.ht) - gay) / gdy : gdy < -1e-6f ? -gay / gdy : 1e9f;
            const float t = yr::max(yr::min(tx, ty), 0.0f) + 1.0f;
            return add(a, mul(vec3(l.x / lxy, l.y / lxy, l.z / lxy), t));
        }

        inline float referenceVisibility(const HeightField& hf, const Light& L, const vec3& p, int samples, float step) {
            int count = L.radius > 0.0f ? samples : 1;
            const vec3 dirC = L.type == 0 ? mul(L.dir, -1.0f) : norm(sub(L.pos, p));
            const vec3 up = std::fabs(dirC.z) < 0.999f ? vec3(0, 0, 1) : vec3(1, 0, 0);
            const vec3 u = norm(cross3(dirC, up));
            const vec3 v = cross3(dirC, u);
            int lit = 0;
            for (int i = 0; i < count; ++i) {
                const float r = count == 1 ? 0.0f : std::sqrt((float(i) + 0.5f) / float(count));
                const float th = float(i) * 2.39996323f;
                const float ox = r * std::cos(th), oy = r * std::sin(th);
                const vec3 disk = add(mul(u, ox), mul(v, oy));
                vec3 b;
                if (L.type == 0) { b = farPoint(hf, p, norm(add(dirC, mul(disk, std::tan(L.radius))))); }
                else { b = add(L.pos, mul(disk, L.radius)); }
                if (!rayBlocked(hf, p, b, step)) { ++lit; }
            }
            return float(lit) / float(count);
        }

        // ---------------------------------------------------------------- 비교 후보 MAX_MIP(HLg) — 카메라 항등만

        /// shadow2d_maxmip.glsl 과 같은 판정을 단계 0 만으로: 픽셀 → 광원 가운데(방향광은 G 버퍼 밖 끝점) 직선을 자기 텍셀 다음부터 텍셀마다,
        /// 직선이 그 텍셀을 지나는 구간의 선 높이 최솟값 + 편향보다 텍셀 높이가 크면 가림(0). 띠 밖·끝에 닿으면 안 가림(1).
        inline float maxMipVisibility(const HeightField& hf, const Light& L, const vec3& p) {
            const vec3 b = L.type == 0 ? farPoint(hf, p, mul(L.dir, -1.0f)) : L.pos;
            const float gax = p.x + hf.offset.x, gay = p.y + hf.offset.y;
            const float dgx = b.x + hf.offset.x - gax, dgy = b.y + hf.offset.y - gay;
            const float len = std::sqrt(dgx * dgx + dgy * dgy);
            if (len < 1e-4f) { return 1.0f; }
            // 텍셀 c 를 빠져나가는 (t, 축) 과 그 다음 텍셀(shadow2d_maxmip.glsl 의 yrMaxMipExit·yrMaxMipNext, 단계 0).
            auto exitT = [&](int cx, int cy, int* axis) {
                const float ex = dgx > 1e-9f ? (float(cx + 1) - gax) / dgx : dgx < -1e-9f ? (float(cx) - gax) / dgx : 1e30f;
                const float ey = dgy > 1e-9f ? (float(cy + 1) - gay) / dgy : dgy < -1e-9f ? (float(cy) - gay) / dgy : 1e30f;
                *axis = ex <= ey ? 0 : 1;
                return ex <= ey ? ex : ey;
            };
            auto next = [&](int* cx, int* cy, int axis) {
                if (axis == 0) { *cx += dgx > 0.0f ? 1 : -1; }
                else { *cy += dgy > 0.0f ? 1 : -1; }
            };
            int cx = int(std::floor(gax)), cy = int(std::floor(gay)), axis;
            float t = exitT(cx, cy, &axis);   // 자기 텍셀은 뺌
            next(&cx, &cy, axis);
            for (int it = 0; it < 1 << 16; ++it) {
                if (t >= 1.0f) { return 1.0f; }
                if (cx < 0 || cy < 0 || cx >= hf.w || cy >= hf.ht) { return 1.0f; }
                const float tx = exitT(cx, cy, &axis);
                const float te = yr::min(tx, 1.0f);
                const float zmin = yr::min(p.z + (b.z - p.z) * t, p.z + (b.z - p.z) * te);
                if (hf.at(cx, cy) > zmin + BIAS) { return 0.0f; }
                if (tx >= 1.0f) { return 1.0f; }
                next(&cx, &cy, axis);
                t = tx;
            }
            return 1.0f;
        }

        // ---------------------------------------------------------------- 주 경로 모의(R16F 판단)

        /// 점·스폿: 광원 중심 극좌표 아틀라스(줄 = 각도 2π·범위 개, 칸 = 거리 1 텍셀). m[a][j] = min_{1 ≤ j' ≤ j} (h_L − H(j')) / j'.
        struct Polar {
            Array<float> m;
            int angles = 0, dists = 0;
            vec3 light{ 0, 0, 0 };
            void build(const HeightField& hf, const vec3& L, float range, bool half) {
                light = L;
                dists = int(std::ceil(range));
                angles = int(std::ceil(2.0f * PI * range));
                m.resize(size_t(angles) * size_t(dists + 1));
                for (int a = 0; a < angles; ++a) {
                    const float th = (float(a) + 0.5f) * 2.0f * PI / float(angles);
                    const float cx = std::cos(th), sy = std::sin(th);
                    float best = INFINITY;
                    m[size_t(a) * size_t(dists + 1)] = best;
                    for (int j = 1; j <= dists; ++j) {
                        const float wx = L.x + cx * float(j), wy = L.y + sy * float(j);
                        const int gx = int(std::floor(wx + hf.offset.x)), gy = int(std::floor(wy + hf.offset.y));
                        if (hf.inside(gx, gy)) {
                            float s = (L.z - hf.at(gx, gy)) / float(j);
                            if (half) { s = toHalf(s); }
                            best = yr::min(best, s);
                        }
                        m[size_t(a) * size_t(dists + 1) + size_t(j)] = half ? toHalf(best) : best;
                    }
                }
            }
            /// 픽셀 p(높이 포함)의 가림 0·1. 자기 칸과 바로 앞 칸은 빼고(floor(r) − 1 까지) 비교.
            float visibility(const vec3& p) const {
                const float dx = p.x - light.x, dy = p.y - light.y;
                const float r = std::sqrt(dx * dx + dy * dy);
                if (r < 2.0f) { return 1.0f; }
                float th = std::atan2(dy, dx);
                if (th < 0) { th += 2.0f * PI; }
                const int a = yr::min(int(th / (2.0f * PI) * float(angles)), angles - 1);
                const int j = yr::min(int(std::floor(r)) - 1, dists);
                const float sp = (light.z - p.z) / r;
                return m[size_t(a) * size_t(dists + 1) + size_t(j)] < sp - BIAS / r ? 0.0f : 1.0f;
            }
        };

        /// 방향광: 나아가는 xy 방향 d·오르는 기울기 k(빛 쪽으로 xy 1 당 높이). 줄 = d 에 수직 1 텍셀 간격, 칸 = d 를 따라 1 텍셀.
        /// M[u][j] = max_{j' ≤ j} (H + t·k), t 는 d 를 따른 거리(빛이 오는 쪽이 작음).
        struct Sweep {
            Array<float> m;
            int lines = 0, steps = 0;
            vec2 d{ 1, 0 }, e{ 0, 1 }, origin{ 0, 0 };
            float k = 1.0f;
            void build(const HeightField& hf, const vec3& travel, bool half) {
                const float lxy = std::sqrt(travel.x * travel.x + travel.y * travel.y);
                d = vec2(travel.x / lxy, travel.y / lxy);
                e = vec2(-d.y, d.x);
                k = -travel.z / lxy;
                // G 버퍼 사각(월드)을 d·e 축으로 감쌈.
                const float x0 = -hf.offset.x, y0 = -hf.offset.y, x1 = x0 + float(hf.w), y1 = y0 + float(hf.ht);
                float tMin = INFINITY, tMax = -INFINITY, uMin = INFINITY, uMax = -INFINITY;
                const vec2 cs[4] = { vec2(x0, y0), vec2(x1, y0), vec2(x0, y1), vec2(x1, y1) };
                for (const vec2& c : cs) {
                    const float t = c.x * d.x + c.y * d.y, u = c.x * e.x + c.y * e.y;
                    tMin = yr::min(tMin, t); tMax = yr::max(tMax, t); uMin = yr::min(uMin, u); uMax = yr::max(uMax, u);
                }
                origin = vec2(tMin, uMin);
                steps = int(std::ceil(tMax - tMin)) + 1;
                lines = int(std::ceil(uMax - uMin)) + 1;
                m.resize(size_t(lines) * size_t(steps));
                for (int li = 0; li < lines; ++li) {
                    float best = -INFINITY;
                    const float u = uMin + float(li) + 0.5f;
                    for (int j = 0; j < steps; ++j) {
                        const float t = tMin + float(j) + 0.5f;
                        const float wx = d.x * t + e.x * u, wy = d.y * t + e.y * u;
                        const int gx = int(std::floor(wx + hf.offset.x)), gy = int(std::floor(wy + hf.offset.y));
                        if (hf.inside(gx, gy)) {
                            float w = hf.at(gx, gy) + t * k;
                            if (half) { w = toHalf(w); }
                            best = yr::max(best, w);
                        }
                        m[size_t(li) * size_t(steps) + size_t(j)] = half ? toHalf(best) : best;
                    }
                }
            }
            float visibility(const vec3& p) const {
                const float t = p.x * d.x + p.y * d.y, u = p.x * e.x + p.y * e.y;
                const int li = yr::clamp(int(std::floor(u - origin.y)), 0, lines - 1);
                const int j = int(std::floor(t - origin.x)) - 2;   // 자기 칸·바로 앞 칸 뺌
                if (j < 0) { return 1.0f; }
                return m[size_t(li) * size_t(steps) + size_t(yr::min(j, steps - 1))] > p.z + t * k + BIAS ? 0.0f : 1.0f;
            }
        };

        // ---------------------------------------------------------------- HORIZON(HLc) — 카메라 항등만

        /// 빛 하나의 배정(Lighting2D::execute 와 같은 식) + 아틀라스 칸(반정밀도로 둥근 누적 최솟값).
        struct Horizon {
            float base = 0, angles = 0, dists = 0, dr = 1, a0 = 0, da = 1;
            bool wrap = true;
            Array<float> cells;  // 누적 최솟값을 낸 칸의 가림체 높이 H_b(반정밀도, 없으면 0)
            Array<float> argr;   // 그 거리 r_b(반정밀도, 없으면 0) — 방향광은 s_b(fp32 로 되살린 값, 없으면 1e30)
            // 방향광(HLf): 격자 모서리 p0, 줄 간격 dl(칸 크기는 dr), 나아가는 2D 방향 d, 고도 기울기 k, 간격 배율 sigma.
            bool directional = false;
            vec2 p0{ 0, 0 }, dvec{ 1, 0 };
            float dl = 1, k = 0, sigma = 1;
            const Light* light = nullptr;
            static constexpr uint32_t MAX_DISTS = 1024;   // 칸 = 반 화면 픽셀(Lighting2D::execute 와 같게)

            /// used 칸부터 배정. 예산을 넘으면 false(배정 없음 = 안 가림).
            bool assign(const Light& L, uint32_t used, uint32_t budget, uint32_t* next) {
                light = &L;
                angles = 0;
                const float rangePx = L.range;
                uint32_t d = yr::min(uint32_t(std::ceil(yr::max(2.0f * rangePx, 2.0f))), MAX_DISTS);
                d += d & 1u;
                float s0 = -3.14159265f, span = 6.28318531f;
                wrap = L.type != 2;
                if (L.type == 2) {
                    const float outer = std::acos(yr::clamp(L.cosOut, -1.0f, 1.0f));
                    s0 = std::atan2(L.dir.y, L.dir.x) - outer;
                    span = 2.0f * outer;
                }
                const uint32_t na = yr::max(uint32_t(std::ceil(span * yr::max(rangePx, 1.0f))), 1u);
                const uint64_t total = uint64_t(na) * d;
                if (used + total > budget) { return false; }
                base = float(used); angles = float(na); dists = float(d); dr = L.range / float(d); a0 = s0; da = span / float(na);
                *next = used + uint32_t(total);
                return true;
            }
            /// halfV: fragment 길(HLd)처럼 후보 기울기도 반정밀도로(min(v, 6e4) 를 둥글려) 견줌.
            /// 배분이 정한 해상도로 배정(HLe — Lighting2D::execute 의 배정 뒤 단계와 같은 식).
            void assignFixed(const Light& L, uint32_t na, uint32_t nd) {
                light = &L;
                wrap = L.type != 2;
                float s0 = -3.14159265f, span = 6.28318531f;
                if (L.type == 2) {
                    const float outer = std::acos(yr::clamp(L.cosOut, -1.0f, 1.0f));
                    s0 = std::atan2(L.dir.y, L.dir.x) - outer;
                    span = 2.0f * outer;
                }
                angles = float(na); dists = float(nd);
                if (na == 0) { return; }
                dr = L.range / float(nd); a0 = s0; da = span / float(na);
            }
            /// 방향광 배정(Lighting2D::execute 의 HLf 단계와 같은 식, 카메라 항등 — 화면 픽셀 = 월드). per = 이 빛의 칸 예산.
            void assignDirectional(const Light& L, uint32_t per, const HeightField& hf) {
                light = &L;
                directional = true;
                wrap = false;
                const float lxy = std::sqrt(L.dir.x * L.dir.x + L.dir.y * L.dir.y);
                dvec = vec2(L.dir.x / lxy, L.dir.y / lxy);
                const vec2 nv(-dvec.y, dvec.x);
                k = -L.dir.z / lxy;
                const vec2 corners[4] = { vec2(-hf.offset.x, -hf.offset.y), vec2(float(hf.w) - hf.offset.x, -hf.offset.y),
                                          vec2(-hf.offset.x, float(hf.ht) - hf.offset.y), vec2(float(hf.w) - hf.offset.x, float(hf.ht) - hf.offset.y) };
                float s0 = INFINITY, s1 = -INFINITY, l0 = INFINITY, l1 = -INFINITY;
                for (const vec2& c : corners) {
                    const float s = c.x * dvec.x + c.y * dvec.y, l = c.x * nv.x + c.y * nv.y;
                    s0 = yr::min(s0, s); s1 = yr::max(s1, s); l0 = yr::min(l0, l); l1 = yr::max(l1, l);
                }
                const float drBase = 0.5f, dlBase = 1.0f;
                auto fit = [&](float sg, uint32_t* rows, uint32_t* cc) {
                    *rows = yr::max(uint32_t(std::ceil((l1 - l0) / (dlBase * sg))), 1u);
                    *cc = uint32_t(std::ceil((s1 - s0) / (drBase * sg))) + 1u;
                };
                auto over = [&](uint32_t r, uint32_t cc) { return uint64_t(r) * cc > per || cc > 8192u || r > 65535u; };
                sigma = 1.0f;
                uint32_t rowsN, cellsN;
                fit(sigma, &rowsN, &cellsN);
                if (over(rowsN, cellsN)) {
                    sigma = yr::max(std::sqrt(float(uint64_t(rowsN) * cellsN) / float(per)), 1.0f);
                    fit(sigma, &rowsN, &cellsN);
                    while (over(rowsN, cellsN)) { sigma *= 1.01f; fit(sigma, &rowsN, &cellsN); }
                }
                angles = float(rowsN); dists = float(cellsN);
                dr = drBase * sigma; dl = dlBase * sigma;
                p0 = vec2(dvec.x * s0 + nv.x * l0, dvec.y * s0 + nv.y * l0);
            }
            /// 방향광 누적(shadow2d_scan.comp 방향광 판 — fragment 면 shadow2d_seed·step: s_x 를 상위 + 나머지 반정밀도로, 값은 되살려 견줌).
            void buildDirectional(const HeightField& hf, bool fragment) {
                const int na = int(angles), nd = int(dists);
                cells.resize(size_t(na) * size_t(nd));
                argr.resize(size_t(na) * size_t(nd));
                const vec2 nv(-dvec.y, dvec.x);
                for (int a = 0; a < na; ++a) {
                    const float off = (float(a) + 0.5f) * dl;
                    const vec2 o(p0.x + nv.x * off, p0.y + nv.y * off);
                    const float g0x = o.x + hf.offset.x, g0y = o.y + hf.offset.y;
                    float run = 1e30f, runS = 0.0f, runH = 0.0f;
                    for (int j = 0; j < nd; ++j) {
                        const float r = float(j) * dr;
                        const float gxf = g0x + dvec.x * r, gyf = g0y + dvec.y * r;
                        const int tx = int(std::floor(gxf)), ty = int(std::floor(gyf));
                        if (hf.inside(tx, ty)) {
                            const float hh = hf.at(tx, ty);
                            const float ex = dvec.x > 1e-9f ? (float(tx + 1) - g0x) / dvec.x : dvec.x < -1e-9f ? (float(tx) - g0x) / dvec.x : 1e30f;
                            const float ey = dvec.y > 1e-9f ? (float(ty + 1) - g0y) / dvec.y : dvec.y < -1e-9f ? (float(ty) - g0y) / dvec.y : 1e30f;
                            float rx = yr::max(yr::min(ex, ey), r);
                            float hv = hh;
                            if (fragment) { const float hi = toHalf(rx); rx = hi + toHalf(rx - hi); hv = toHalf(hh); }
                            const float v = -(hv + k * rx);
                            if (v < run) { run = v; runS = rx; runH = hv; }
                        }
                        const size_t idx = size_t(a) * size_t(nd) + size_t(j);
                        if (run > 1e29f) { cells[idx] = 0.0f; argr[idx] = 1e30f; }
                        else if (fragment) { cells[idx] = runH; argr[idx] = runS; }
                        else { cells[idx] = toHalf(runH); argr[idx] = r + toHalf(runS - r); }
                    }
                }
            }
            /// shadow2d_horizon.glsl 의 yrShadowDirectional.
            float visibilityDirectional(const vec3& p) const {
                if (angles < 0.5f) { return 1.0f; }
                const float lxy = std::sqrt(light->dir.x * light->dir.x + light->dir.y * light->dir.y);
                const float qx = p.x - p0.x, qy = p.y - p0.y;
                const float sp = qx * dvec.x + qy * dvec.y, lp = qx * -dvec.y + qy * dvec.x;
                const float fr = sp / dr - 1.0f;
                if (fr < 0.0f) { return 1.0f; }
                const float fa = lp / dl - 0.5f;
                const float elevation = std::atan2(-light->dir.z, lxy);
                const float alpha = yr::max(light->radius, 1e-4f);
                const int na = int(angles + 0.5f), nd = int(dists + 0.5f);
                const int a = int(std::floor(fa));
                const float wa = fa - float(a);
                const int j = int(std::floor(fr));
                const float wj = fr - float(j);
                const int a0 = yr::clamp(a, 0, na - 1), a1 = yr::clamp(a + 1, 0, na - 1);
                const int j0 = yr::min(j, nd - 1), j1 = yr::min(j + 1, nd - 1);
                auto one = [&](int aa, int jj) {
                    const float hb = cells[size_t(aa) * size_t(nd) + size_t(jj)];
                    const float sb = argr[size_t(aa) * size_t(nd) + size_t(jj)];
                    if (!(sb < sp)) { return 1.0f; }
                    const float betaB = std::atan((hb - p.z - BIAS) / (sp - sb));
                    const float t = yr::clamp((elevation - betaB + alpha) / (2.0f * alpha), 0.0f, 1.0f);
                    return t * t * (3.0f - 2.0f * t);
                };
                const float v00 = one(a0, j0), v01 = one(a0, j1), v10 = one(a1, j0), v11 = one(a1, j1);
                const float top = v00 + (v01 - v00) * wj, bottom = v10 + (v11 - v10) * wj;
                return top + (bottom - top) * wa;
            }
            void build(const HeightField& hf, bool halfV = false) {
                if (directional) { buildDirectional(hf, halfV); return; }
                const int na = int(angles), nd = int(dists);
                cells.resize(size_t(na) * size_t(nd));
                argr.resize(size_t(na) * size_t(nd));
                for (int a = 0; a < na; ++a) {
                    const float th = a0 + (float(a) + 0.5f) * da;
                    const float cx = std::cos(th), sy = std::sin(th);
                    float run = 1e30f, runR = 0.0f, runH = 0.0f;
                    // 표본이 든 텍셀의 가림체 후보 — shadow2d_scan.comp 의 yrBlockerAt(카메라 항등: G 버퍼 = 월드 + 오프셋).
                    const float g0x = light->pos.x + hf.offset.x, g0y = light->pos.y + hf.offset.y;
                    for (int j = 0; j < nd; ++j) {
                        const float r = float(j + 1) * dr;
                        const float gxf = g0x + cx * r, gyf = g0y + sy * r;
                        const int tx = int(std::floor(gxf)), ty = int(std::floor(gyf));
                        if (hf.inside(tx, ty)) {
                            const float hh = hf.at(tx, ty);
                            const float ex = cx > 1e-9f ? (float(tx + 1) - g0x) / cx : cx < -1e-9f ? (float(tx) - g0x) / cx : 1e30f;
                            const float ey = sy > 1e-9f ? (float(ty + 1) - g0y) / sy : sy < -1e-9f ? (float(ty) - g0y) / sy : 1e30f;
                            const float rx = yr::max(yr::min(ex, ey), r);
                            float v = (light->pos.z - hh) / rx;
                            if (halfV) { v = toHalf(yr::min(v, 6.0e4f)); }
                            if (v < run) { run = v; runR = rx; runH = hh; }
                        }
                        cells[size_t(a) * size_t(nd) + size_t(j)] = toHalf(runH);
                        argr[size_t(a) * size_t(nd) + size_t(j)] = toHalf(runR);
                    }
                }
            }
            static float compare(float atanSp, float m, float alpha) {
                const float d = atanSp - std::atan(m);
                const float t = yr::clamp((d + alpha) / (2.0f * alpha), 0.0f, 1.0f);
                return 1.0f - t * t * (3.0f - 2.0f * t);
            }
            /// shadow2d_horizon.glsl: 칸의 가림체 (H_b, r_b) 로 픽셀에서 본 지평선 각과 광원 각을 견줌.
            float visibility(const vec3& p) const {
                if (directional) { return visibilityDirectional(p); }
                if (angles < 0.5f) { return 1.0f; }
                const float dx = p.x - light->pos.x, dy = p.y - light->pos.y;
                const float r = std::sqrt(dx * dx + dy * dy);
                const float fr = r / dr - 2.0f;
                if (fr < 0.0f) { return 1.0f; }
                const float fa = (std::atan2(dy, dx) - a0) / da - 0.5f;
                const vec3 toL = sub(light->pos, p);
                const float dist = std::sqrt(dot3(toL, toL));
                const float alpha = yr::max(std::atan(light->radius / yr::max(dist, 1e-4f)), 1e-4f);
                const float betaL = std::atan((light->pos.z - p.z - 0.01f) / r);
                const int na = int(angles + 0.5f), nd = int(dists + 0.5f);
                int a = int(std::floor(fa));
                const float wa = fa - float(a);
                const int j = int(std::floor(fr));
                const float wj = fr - float(j);
                int a1 = a + 1;
                if (wrap) { a = ((a % na) + na) % na; a1 = ((a1 % na) + na) % na; }
                else { a = yr::clamp(a, 0, na - 1); a1 = yr::clamp(a1, 0, na - 1); }
                const int j0 = yr::min(j, nd - 1), j1 = yr::min(j + 1, nd - 1);
                auto one = [&](int aa, int jj) {
                    const float hb = cells[size_t(aa) * size_t(nd) + size_t(jj)];
                    const float rb = argr[size_t(aa) * size_t(nd) + size_t(jj)];
                    if (rb <= 0.0f || rb >= r) { return 1.0f; }
                    const float betaB = std::atan((hb - p.z) / (r - rb));
                    return 1.0f - compare(betaL, std::tan(betaB), alpha);   // 빛 각 > 지평선 각이면 밝음
                };
                const float v00 = one(a, j0), v01 = one(a, j1), v10 = one(a1, j0), v11 = one(a1, j1);
                const float top = v00 + (v01 - v00) * wj, bottom = v10 + (v11 - v10) * wj;
                return top + (bottom - top) * wa;
            }
        };
    }
}

#endif // YR_HL_SHADOW_CPU_H_
