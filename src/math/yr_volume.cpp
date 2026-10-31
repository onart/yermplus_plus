#include "yr_volume.h"
#include "../core/yr_log.h"

#include <algorithm>
#include <cmath>

// 판정 식은 "겹치면 참" 쪽 비교(<=)로 씁니다. 그래서 반올림 오차는 있어도 맞닿은 경우가 참이고(닫힌 집합),
// NaN 이 끼면 대부분 거짓이 됩니다(릴리스에서 보장하지는 않음).

namespace yr {

    namespace {

        // ------------------------------------------------------------ 벡터 도우미
        // vec4 는 앞 3칸만 의미가 있고(w 무시), vec2 는 2칸입니다. 원소 타입이 다른 벡터를 붙일 때 여기에 오버로드를 더합니다.

        template<class V> struct Dim;
        template<> struct Dim<vec4> { static constexpr int N = 3; };
        template<> struct Dim<vec2> { static constexpr int N = 2; };

        inline float dotV(const vec4& a, const vec4& b) { return a.dot_3(b); }
        inline float dotV(const vec2& a, const vec2& b) { return a.dot(b); }
        inline vec4 crossV(const vec4& a, const vec4& b) { return a.cross_3(b); }
        /// 2D 외적(z 성분).
        inline float crossV(const vec2& a, const vec2& b) { return a.cross(b); }
        inline vec4 minV(const vec4& a, const vec4& b) { vec4 r; simd::min4(r.entry, a.entry, b.entry); return r; }
        inline vec4 maxV(const vec4& a, const vec4& b) { vec4 r; simd::max4(r.entry, a.entry, b.entry); return r; }
        inline vec2 minV(const vec2& a, const vec2& b) { return { a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y }; }
        inline vec2 maxV(const vec2& a, const vec2& b) { return { a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y }; }
        inline vec4 absV(const vec4& a) { vec4 r; simd::abs4(r.entry, a.entry); return r; }
        inline vec2 absV(const vec2& a) { return { std::fabs(a.x), std::fabs(a.y) }; }
        /// i 칸을 모든 칸에 퍼뜨림(vec4 는 레지스터 안에서 — 칸을 스칼라로 읽지 않음).
        inline vec4 splat(const vec4& v, int i) {
            if (i == 0) { return v.xxxx(); }
            if (i == 1) { return v.yyyy(); }
            if (i == 2) { return v.zzzz(); }
            return v.wwww();
        }
        inline vec2 splat(const vec2& v, int i) { return vec2(v[size_t(i)]); }
        /// 칸마다 a <= b(NaN 이면 거짓).
        inline bool leV(const vec4& a, const vec4& b) { return simd::lessEqual4<3>(a.entry, b.entry); }
        inline bool leV(const vec2& a, const vec2& b) { return a.x <= b.x && a.y <= b.y; }

        template<class E> E sq(E x) { return x * x; }
        template<class E> E clampE(E x, E lo, E hi) { return x < lo ? lo : (x > hi ? hi : x); }

        /// 칸의 최대 절대값(무한 노름).
        template<class V>
        auto normInf(const V& v) {
            auto m = std::fabs(v[0]);
            for (int i = 1; i < Dim<V>::N; ++i) { m = std::max(m, std::fabs(v[i])); }
            return m;
        }
        template<class V>
        V axisUnit(int i) {
            V v;
            v[size_t(i)] = 1;
            return v;
        }

        // ------------------------------------------------------------ 허용 오차
        /// 넓이 없는 것이 맞닿는 판정의 허용 오차 배수(원소 엡실론 × 관련 점 좌표의 최대 절대값 단위).
        /// 측정(float, 좌표 1~1000, 20만 개씩): 선분·광선·삼각형 위에 만든 점, 한 점에서 교차하는 두 선분, 동일 평면 광선과 변의
        /// 거리가 최대 1.7 배였습니다. 세 점으로 만든 평면 위에 만든 점은 평면 자체의 반올림 때문에 최대 62 배까지 나왔습니다(놓친 점 0).
        constexpr int TOLERANCE_ULPS = 64;
        template<class E>
        E tolerance(E scale) { return E(TOLERANCE_ULPS) * std::numeric_limits<E>::epsilon() * scale; }

        // ------------------------------------------------------------ 유한 검사(판정 입력은 디버그만)
        template<class V>
        bool finiteV(const V& v) {
            for (int i = 0; i < Dim<V>::N; ++i) { if (!std::isfinite(v[i])) { return false; } }
            return true;
        }

#ifdef NDEBUG
#   define YR_VOLUME_EXPECT_FINITE(ok) ((void)0)
#else
#   define YR_VOLUME_EXPECT_FINITE(ok) do { if (!(ok)) { YR_DEBUG_ALERT("볼륨 판정에 NaN·무한 입력"); return false; } } while (0)
        inline bool finiteOne(const vec4& v) { return finiteV(v); }
        inline bool finiteOne(const vec2& v) { return finiteV(v); }
        inline bool finiteOne(float x) { return std::isfinite(x); }
        inline bool finiteOne(const quat& q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
        inline bool finiteOne(const complex& c) { return std::isfinite(c.re) && std::isfinite(c.im); }
        template<class... T>
        bool finiteAll(const T&... x) { return (finiteOne(x) && ...); }
        template<class V>
        bool finiteFrustum(const BasicFrustum<V>& f) {
            for (int i = 0; i < 6; ++i) { if (!finiteAll(f.nx[i], f.ny[i], f.nz[i], f.d[i])) { return false; } }
            return true;
        }
#endif

        /// 방향 0(또는 NaN) 광선은 릴리스에서도 거짓입니다.
        template<class R>
        bool validRay(const R& r) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(r.origin, r.direction));
            if (!(dotV(r.direction, r.direction) > 0)) {
                YR_DEBUG_ALERT("방향 0 광선");
                return false;
            }
            return true;
        }

        // ------------------------------------------------------------ 행렬 도우미(마지막 행은 읽지 않음)
        // w 를 칸 쓰기(q.w = 1)로 바꾸면 바로 이어지는 4칸 읽기가 저장 전달에 걸려 MSVC 에서 몇 배 느려집니다(측정) → 칸 연산으로.
        alignas(16) constexpr float KEEP_XYZ[4] = { 1, 1, 1, 0 };
        alignas(16) constexpr float W_ONE[4] = { 0, 0, 0, 1 };
        inline vec4 xfPoint(const cmat4& m, const vec4& p) {
            vec4 q;
            simd::mul4(q.entry, p.entry, KEEP_XYZ);
            simd::add4(q.entry, q.entry, W_ONE);
            return m * q;
        }
        inline vec4 xfDir(const cmat4& m, const vec4& d) { vec4 q; simd::mul4(q.entry, d.entry, KEEP_XYZ); return m * q; }
        inline vec2 xfPoint(const cmat3& m, const vec2& p) { return vec2(m * vec4(p, 1.0f, 0.0f)); }
        inline vec2 xfDir(const cmat3& m, const vec2& d) { return vec2(m * vec4(d, 0.0f, 0.0f)); }
        /// 선형 부분의 i 열.
        inline vec4 colV(const cmat4& m, int i) { return m.col(size_t(i)); }
        inline vec2 colV(const cmat3& m, int i) { return { m.at(0, size_t(i)), m.at(1, size_t(i)) }; }

        /// |L|·e(L 은 선형 부분, 칸마다 절대값): 반 크기 e 인 축 정렬 상자를 L 로 옮긴 것을 감싸는 반 크기.
        template<class V, class M>
        V absLinear(const M& m, const V& e) {
            V r = absV(colV(m, 0)) * splat(e, 0);
            for (int i = 1; i < Dim<V>::N; ++i) { r += absV(colV(m, i)) * splat(e, i); }
            return r;
        }
        /// 선형 부분이 길이를 늘리는 최대 배율(최대 특잇값)의 상한: 열들의 그람 행렬 CᵀC 의 행 절대값 합 중 최대의 제곱근
        /// (Gershgorin). 열이 서로 직교하면(전단 없음) 최대 열 길이와 같아 정확합니다. 최대 열 길이만으로는 전단에서 모자랍니다.
        template<class V, class M>
        auto maxStretch(const M& m) {
            constexpr int N = Dim<V>::N;
            V c[3];
            for (int i = 0; i < N; ++i) { c[i] = V(colV(m, i)); }
            auto best = dotV(c[0], c[0]) * 0;
            for (int i = 0; i < N; ++i) {
                auto row = dotV(c[i], c[i]);
                for (int j = 0; j < N; ++j) { if (j != i) { row += std::fabs(dotV(c[i], c[j])); } }
                best = std::max(best, row);
            }
            return std::sqrt(best);
        }
        template<class V, class M>
        auto firstColumnLength(const M& m) { const V c(colV(m, 0)); return std::sqrt(dotV(c, c)); }

        // ------------------------------------------------------------ 가까운 점
        template<class V> using ElemOf = typename detail::VolumeSpace<V>::Elem;
        template<class V> ElemOf<V> lowestE() { return std::numeric_limits<ElemOf<V>>::lowest(); }
        template<class V> ElemOf<V> highestE() { return std::numeric_limits<ElemOf<V>>::max(); }

        /// 점 p 와 o + t·d (t ∈ [lo, hi]) 사이의 거리 제곱. *scale 에 관련 점 좌표의 최대 절대값.
        template<class V, class E>
        E pointLinearDistance2(const V& p, const V& o, const V& d, E lo, E hi, E* scale) {
            const E dd = dotV(d, d);
            const E t = dd > 0 ? clampE(dotV(p - o, d) / dd, lo, hi) : clampE(E(0), lo, hi);
            const V q = dd > 0 ? o + d * t : o;
            *scale = std::max(normInf(p), std::max(normInf(q), normInf(o)));
            const V r = p - q;
            return dotV(r, r);
        }

        /// 외적(3D 벡터·2D 스칼라)의 제곱 크기와 두 외적의 곱.
        inline float crossNorm2(const vec4& n) { return n.dot_3(n); }
        inline float crossNorm2(float n) { return n * n; }
        inline float crossDot(const vec4& a, const vec4& b) { return a.dot_3(b); }
        inline float crossDot(float a, float b) { return a * b; }

        /// p1 + s·d1 (s ∈ [lo1, hi1]) 과 p2 + t·d2 (t ∈ [lo2, hi2]) 사이의 최소 거리 제곱(Ericson 5.1.9 를 범위 일반화).
        /// 선분 [0, 1], 광선 [0, 최대], 직선 [최저, 최대]. 길이 0 방향은 점으로 다룹니다. *scale 은 위와 같음.
        /// 정류점의 s 는 라그랑주 항등식 꼴 (d1×d2)·(d2×r) / |d1×d2|² 로 구합니다. 같은 값인 (bf - ce) / (ae - b²) 는
        /// 거의 평행할 때 뺄셈이 상쇄되어 정밀도를 잃습니다(측정: 사잇각 1° 근처에서 허용 오차를 넘음).
        template<class V, class E>
        E linearDistance2(const V& p1, const V& d1, E lo1, E hi1, const V& p2, const V& d2, E lo2, E hi2, E* scale) {
            const V r = p1 - p2;
            const E a = dotV(d1, d1), e = dotV(d2, d2);
            E s, t;
            if (!(a > 0) && !(e > 0)) {
                s = clampE(E(0), lo1, hi1);
                t = clampE(E(0), lo2, hi2);
            }
            else if (!(a > 0)) {
                s = clampE(E(0), lo1, hi1);
                t = clampE(dotV(d2, r) / e, lo2, hi2);
            }
            else if (!(e > 0)) {
                t = clampE(E(0), lo2, hi2);
                s = clampE(-dotV(d1, r) / a, lo1, hi1);
            }
            else {
                const auto n = crossV(d1, d2);
                const E denom = crossNorm2(n);
                // 평행(denom 0)이면 아무 s 나 골라도 아래에서 t 를 맞추고 다시 s 를 맞추면 가장 가까운 쌍이 됨
                s = denom > 0 ? clampE(crossDot(n, crossV(d2, r)) / denom, lo1, hi1) : clampE(E(0), lo1, hi1);
                t = dotV(p1 + d1 * s - p2, d2) / e;
                if (t < lo2 || t > hi2) {
                    t = clampE(t, lo2, hi2);
                    s = clampE(dotV(p2 + d2 * t - p1, d1) / a, lo1, hi1);
                }
            }
            const V q1 = a > 0 ? p1 + d1 * s : p1;
            const V q2 = e > 0 ? p2 + d2 * t : p2;
            *scale = std::max(std::max(normInf(q1), normInf(q2)), std::max(normInf(p1), normInf(p2)));
            const V w = q1 - q2;
            return dotV(w, w);
        }

        template<class V, class E>
        bool withinTolerance(E d2, E scale) { return d2 <= sq(tolerance(scale)); }

        /// 캡슐 판정의 문턱: 합 반지름이 허용 오차보다 작으면 허용 오차(선분·점으로 퇴화한 경우).
        template<class E>
        bool withinRadius(E d2, E radius, E scale) { const E r = std::max(radius, tolerance(scale)); return d2 <= r * r; }

        // ------------------------------------------------------------ 차원 공통 판정
        template<class S>
        bool roundRound(const S& a, const S& b) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(a.center, a.radius, b.center, b.radius));
            const auto d = a.center - b.center;
            return dotV(d, d) <= sq(a.radius + b.radius);
        }

        template<class B>
        bool boxEmpty(const B& b) { return !leV(b.min, b.max); }

        template<class B>
        bool boxBox(const B& a, const B& b) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(a.min, a.max, b.min, b.max));
            // 교집합 [max(min), min(max)] 가 비어 있지 않은가. 한쪽이 빈 AABB 여도 그 칸에서 max(min) > min(max) 라 거짓
            return leV(maxV(a.min, b.min), minV(a.max, b.max));
        }

        template<class S, class B>
        bool roundBox(const S& s, const B& b) {
            if (boxEmpty(b)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.center, s.radius, b.min, b.max));
            const auto q = maxV(b.min, minV(s.center, b.max));
            const auto d = q - s.center;
            return dotV(d, d) <= sq(s.radius);
        }

        /// 회전 상자의 지역 좌표.
        template<class O, class V>
        V toLocal(const O& o, const V& p) { return o.rotation.conjugate().rotate(p - o.center); }
        template<class O, class V>
        V toLocalDir(const O& o, const V& d) { return o.rotation.conjugate().rotate(d); }

        template<class S, class O>
        bool roundOriented(const S& s, const O& o) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.center, s.radius, o.center, o.halfExtent, o.rotation));
            const auto l = toLocal(o, s.center);
            const auto q = maxV(-o.halfExtent, minV(l, o.halfExtent));
            const auto d = q - l;
            return dotV(d, d) <= sq(s.radius);
        }

        template<class C>
        bool capsuleCapsule(const C& a, const C& b) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(a.a, a.b, a.radius, b.a, b.b, b.radius));
            using E = typename C::Elem;
            E scale;
            const E d2 = linearDistance2(a.a, a.b - a.a, E(0), E(1), b.a, b.b - b.a, E(0), E(1), &scale);
            return withinRadius(d2, a.radius + b.radius, scale);
        }

        template<class C, class S>
        bool capsuleRound(const C& c, const S& s) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(c.a, c.b, c.radius, s.center, s.radius));
            using E = typename C::Elem;
            E scale;
            const E d2 = pointLinearDistance2(s.center, c.a, c.b - c.a, E(0), E(1), &scale);
            return withinRadius(d2, c.radius + s.radius, scale);
        }

        template<class R, class S>
        bool rayRound(const R& r, const S& s) {
            if (!validRay(r)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.center, s.radius));
            const auto m = r.origin - s.center;
            const auto c = dotV(m, m) - sq(s.radius);
            if (c <= 0) { return true; }               // 원점이 안
            const auto b = dotV(m, r.direction);
            if (b > 0) { return false; }               // 밖에서 멀어지는 쪽
            return sq(b) - dotV(r.direction, r.direction) * c >= 0;
        }

        /// 광선(원점 o, 방향 d) 과 [mn, mx] 의 slab 판정. 방향 칸이 0 이면 그 축은 원점이 범위 안이어야 함.
        template<class V>
        bool raySlab(const V& o, const V& d, const V& mn, const V& mx) {
            using E = ElemOf<V>;
            constexpr int N = Dim<V>::N;
            E lo = E(0), hi = highestE<V>();
            bool anyZero = false;
            for (int i = 0; i < N; ++i) { anyZero = anyZero || d[size_t(i)] == 0; }
            if (!anyZero) {
                const V inv = V(E(1)) / d;
                const V t1 = (mn - o) * inv, t2 = (mx - o) * inv;
                const V tn = minV(t1, t2), tf = maxV(t1, t2);
                for (int i = 0; i < N; ++i) { lo = std::max(lo, tn[size_t(i)]); hi = std::min(hi, tf[size_t(i)]); }
                return lo <= hi;
            }
            for (int i = 0; i < N; ++i) {
                const size_t k = size_t(i);
                if (d[k] == 0) {
                    if (!(mn[k] <= o[k] && o[k] <= mx[k])) { return false; }
                }
                else {
                    const E t1 = (mn[k] - o[k]) / d[k], t2 = (mx[k] - o[k]) / d[k];
                    lo = std::max(lo, std::min(t1, t2));
                    hi = std::min(hi, std::max(t1, t2));
                }
            }
            return lo <= hi;
        }

        template<class R, class B>
        bool rayBox(const R& r, const B& b) {
            if (!validRay(r)) { return false; }
            if (boxEmpty(b)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(b.min, b.max));
            return raySlab(r.origin, r.direction, b.min, b.max);
        }

        template<class R, class O>
        bool rayOriented(const R& r, const O& o) {
            if (!validRay(r)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(o.center, o.halfExtent, o.rotation));
            return raySlab(toLocal(o, r.origin), toLocalDir(o, r.direction), -o.halfExtent, o.halfExtent);
        }

        // ------------------------------------------------------------ 점 포함(차원 공통)
        template<class S, class V>
        bool roundContains(const S& s, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.center, s.radius, p));
            const V d = p - s.center;
            return dotV(d, d) <= sq(s.radius);
        }
        template<class B, class V>
        bool boxContains(const B& b, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(p) && (finiteAll(b.min, b.max) || boxEmpty(b)));
            return leV(b.min, p) && leV(p, b.max);
        }
        template<class O, class V>
        bool orientedContains(const O& o, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(o.center, o.halfExtent, o.rotation, p));
            return leV(absV(toLocal(o, p)), o.halfExtent);
        }
        template<class C, class V>
        bool capsuleContains(const C& c, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(c.a, c.b, c.radius, p));
            using E = typename C::Elem;
            E scale;
            const E d2 = pointLinearDistance2(p, c.a, c.b - c.a, E(0), E(1), &scale);
            return withinRadius(d2, c.radius, scale);
        }
        template<class V, class E>
        bool linearContains(const V& o, const V& d, E lo, E hi, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(o, d, p));
            E scale;
            const E d2 = pointLinearDistance2(p, o, d, lo, hi, &scale);
            return withinTolerance<V>(d2, scale);
        }

        // ------------------------------------------------------------ 지원 함수(차원 공통)
        template<class V>
        V supportBox(const V& mn, const V& mx, const V& dir) {
            V r = mn;
            for (int i = 0; i < Dim<V>::N; ++i) { if (dir[size_t(i)] >= 0) { r[size_t(i)] = mx[size_t(i)]; } }
            return r;
        }
        template<class V, class E>
        V supportRound(const V& c, E radius, const V& dir) {
            const E l2 = dotV(dir, dir);
            if (!(l2 > 0)) { return c; }
            return c + dir * (radius / std::sqrt(l2));
        }
        template<class V>
        V supportSegment(const V& a, const V& b, const V& dir) { return dotV(b, dir) > dotV(a, dir) ? b : a; }
        template<class O, class V>
        V supportOriented(const O& o, const V& dir) {
            V r = o.center;
            for (int i = 0; i < Dim<V>::N; ++i) {
                const V axis = o.rotation.rotate(axisUnit<V>(i));
                const auto h = o.halfExtent[size_t(i)];
                r += dotV(axis, dir) >= 0 ? axis * h : axis * -h;
            }
            return r;
        }

        /// 회전 상자를 감싸는 축 정렬 반 크기 Σ|축_i|·h_i.
        template<class O>
        auto orientedExtent(const O& o) {
            using V = typename O::Vec;
            V e = absV(o.rotation.rotate(axisUnit<V>(0))) * o.halfExtent[0];
            for (int i = 1; i < Dim<V>::N; ++i) { e += absV(o.rotation.rotate(axisUnit<V>(i))) * o.halfExtent[size_t(i)]; }
            return e;
        }

        // ------------------------------------------------------------ 합치기(차원 공통)
        template<class S>
        S mergeRound(const S& a, const S& b) {
            const auto d = b.center - a.center;
            const auto dist = std::sqrt(dotV(d, d));
            if (dist + b.radius <= a.radius) { return a; }
            if (dist + a.radius <= b.radius) { return b; }
            const auto r = (dist + a.radius + b.radius) / 2;
            return S(a.center + d * ((r - a.radius) / dist), r);   // 위 두 분기를 지났으면 dist > 0
        }
        template<class S, class V>
        void expandRound(S* s, const V& p) {
            const V d = p - s->center;
            const auto d2 = dotV(d, d);
            if (d2 <= sq(s->radius)) { return; }
            const auto dist = std::sqrt(d2);
            const auto r = (s->radius + dist) / 2;
            s->center += d * ((r - s->radius) / dist);
            s->radius = r;
        }
        /// Ritter: 한 점에서 가장 먼 점 → 그 점에서 가장 먼 점을 지름으로 시작해 넓힌 뒤, 마지막에 모든 점을 담게 반지름을 맞춥니다.
        template<class S, class V>
        S roundFromPoints(const V* p, size_t n) {
            using E = ElemOf<V>;
            if (n == 0) {
                YR_DEBUG_ALERT("fromPoints: 점이 없습니다");
                return S();
            }
            auto farthest = [&](const V& from) {
                size_t k = 0;
                E best = E(-1);
                for (size_t i = 0; i < n; ++i) { const V d = p[i] - from; const E d2 = dotV(d, d); if (d2 > best) { best = d2; k = i; } }
                return k;
            };
            const size_t i1 = farthest(p[0]);
            const size_t i2 = farthest(p[i1]);
            const V half = (p[i2] - p[i1]) * E(0.5);
            S s(p[i1] + half, std::sqrt(dotV(half, half)));
            for (size_t i = 0; i < n; ++i) { expandRound(&s, p[i]); }
            E far2 = E(0);
            for (size_t i = 0; i < n; ++i) { const V d = p[i] - s.center; far2 = std::max(far2, dotV(d, d)); }
            E r = std::max(s.radius, std::sqrt(far2));
            while (r * r < far2) { r += r * std::numeric_limits<E>::epsilon(); }   // 반올림으로 r² < 최대 거리² 가 되지 않게
            s.radius = r;
            return s;
        }
        template<class B, class V>
        B boxFromPoints(const V* p, size_t n) {
            B b;
            for (size_t i = 0; i < n; ++i) { b.min = minV(b.min, p[i]); b.max = maxV(b.max, p[i]); }
            return b;
        }

        // ------------------------------------------------------------ 변환(차원 공통)
        template<class B, class M>
        B transformedBox(const B& b, const M& m) {
            if (boxEmpty(b)) { return b; }
            const auto p = xfPoint(m, b.min), q = xfPoint(m, b.max);
            return B(minV(p, q), maxV(p, q));
        }
        template<class B, class M>
        B boundBox(const B& b, const M& m) {
            if (boxEmpty(b)) { return b; }
            using V = typename B::Vec;
            const auto half = ElemOf<V>(0.5);
            const V c = xfPoint(m, (b.min + b.max) * half);
            const V e = absLinear(m, (b.max - b.min) * half);
            return B(c - e, c + e);
        }

        // ------------------------------------------------------------ 3D 삼각형
        /// 점과 삼각형(면) 사이 거리 제곱. 평면에 내린 발이 세 변의 안쪽(외적 부호)이면 평면까지의 거리, 아니면 세 변까지의
        /// 최소 거리입니다(넓이 0 이면 언제나 세 변). Ericson 5.1.5 의 무게중심 꼴은 좁은 삼각형에서 곱의 차가 상쇄되어 쓰지 않습니다.
        /// 안쪽 판정이 변 근처에서 흔들려도 그곳은 두 거리가 거의 같아 결과가 이어집니다.
        /// 평면에 내린 발이 세 변 안쪽이면 평면까지의 거리 제곱을 *h2 에 넣고 true(넓이 0 이면 false).
        /// float 판은 double 로 계산합니다: 좁은 삼각형(가장 큰 각의 sin 이 0.001 쯤)에서 float 외적 법선의 오차가 1/sin 배로 커져
        /// 면 위의 점을 허용 오차 밖으로 밀어냈습니다(측정 300만 개 중 6개). 거리 자체는 꼭짓점의 반올림에 안정적인 양입니다.
        inline bool triangleFootInside(const vec4& p, const vec4& a, const vec4& b, const vec4& c, float* h2) {
            struct D { double x, y, z; };
            auto sub = [](const vec4& u, const vec4& v) { return D{ double(u.x) - v.x, double(u.y) - v.y, double(u.z) - v.z }; };
            auto cross = [](const D& u, const D& v) { return D{ u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x }; };
            auto dot = [](const D& u, const D& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
            const D ab = sub(b, a), bc = sub(c, b), ca = sub(a, c), ap = sub(p, a);
            const D n = cross(ab, sub(c, a));
            const double n2 = dot(n, n);
            if (!(n2 > 0)) { return false; }
            if (!(dot(cross(ab, ap), n) >= 0 && dot(cross(bc, sub(p, b)), n) >= 0 && dot(cross(ca, sub(p, c)), n) >= 0)) { return false; }
            const double h = dot(n, ap);
            *h2 = float(h * h / n2);
            return true;
        }

        template<class V, class E>
        E pointTriangleDistance2(const V& p, const V& a, const V& b, const V& c, E* scale) {
            E h2;
            if (triangleFootInside(p, a, b, c, &h2)) {
                *scale = std::max(normInf(p), std::max(normInf(a), std::max(normInf(b), normInf(c))));
                return h2;
            }
            const V ab = b - a, bc = c - b, ca = a - c;
            E s0, s1, s2;
            const E d0 = pointLinearDistance2(p, a, ab, E(0), E(1), &s0);
            const E d1 = pointLinearDistance2(p, b, bc, E(0), E(1), &s1);
            const E d2 = pointLinearDistance2(p, c, ca, E(0), E(1), &s2);
            *scale = std::max(s0, std::max(s1, s2));
            return std::min(d0, std::min(d1, d2));
        }

        /// 광선이 세 변 중 하나에 허용 오차 안으로 닿는가(평행·퇴화한 삼각형용).
        template<class R, class T>
        bool rayTouchesEdges(const R& r, const T& t) {
            using V = typename R::Vec;
            using E = ElemOf<V>;
            const V* pts[3] = { &t.a, &t.b, &t.c };
            for (int i = 0; i < 3; ++i) {
                const V& p = *pts[i];
                const V& q = *pts[(i + 1) % 3];
                E scale;
                const E d2 = linearDistance2(r.origin, r.direction, E(0), highestE<V>(), p, q - p, E(0), E(1), &scale);
                if (withinTolerance<V>(d2, scale)) { return true; }
            }
            return false;
        }

        // ------------------------------------------------------------ 3D OBB–OBB (분리축 15개, Ericson 4.4.1)
        template<class O>
        bool orientedOriented3D(const O& A, const O& B) {
            using V = typename O::Vec;
            using E = ElemOf<V>;
            YR_VOLUME_EXPECT_FINITE(finiteAll(A.center, A.halfExtent, A.rotation, B.center, B.halfExtent, B.rotation));
            V a[3], b[3];
            for (int i = 0; i < 3; ++i) { a[i] = A.rotation.rotate(axisUnit<V>(i)); b[i] = B.rotation.rotate(axisUnit<V>(i)); }
            const E ha[3] = { A.halfExtent[0], A.halfExtent[1], A.halfExtent[2] };
            const E hb[3] = { B.halfExtent[0], B.halfExtent[1], B.halfExtent[2] };
            const E eps = E(TOLERANCE_ULPS) * std::numeric_limits<E>::epsilon();
            E R[3][3], AR[3][3];
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) { R[i][j] = dotV(a[i], b[j]); AR[i][j] = std::fabs(R[i][j]) + eps; }
            }
            const V d = B.center - A.center;
            const E t[3] = { dotV(d, a[0]), dotV(d, a[1]), dotV(d, a[2]) };
            // A 의 축
            for (int i = 0; i < 3; ++i) {
                if (!(std::fabs(t[i]) <= ha[i] + hb[0] * AR[i][0] + hb[1] * AR[i][1] + hb[2] * AR[i][2])) { return false; }
            }
            // B 의 축
            for (int j = 0; j < 3; ++j) {
                const E ra = ha[0] * AR[0][j] + ha[1] * AR[1][j] + ha[2] * AR[2][j];
                if (!(std::fabs(t[0] * R[0][j] + t[1] * R[1][j] + t[2] * R[2][j]) <= ra + hb[j])) { return false; }
            }
            // A_i × B_j: i 와 다른 두 축 i1·i2, j 와 다른 두 축 j1·j2(순환 순서)
            for (int i = 0; i < 3; ++i) {
                const int i1 = (i + 1) % 3, i2 = (i + 2) % 3;
                for (int j = 0; j < 3; ++j) {
                    const int j1 = (j + 1) % 3, j2 = (j + 2) % 3;
                    const E ra = ha[i1] * AR[i2][j] + ha[i2] * AR[i1][j];
                    const E rb = hb[j1] * AR[i][j2] + hb[j2] * AR[i][j1];
                    if (!(std::fabs(t[i2] * R[i1][j] - t[i1] * R[i2][j]) <= ra + rb)) { return false; }
                }
            }
            return true;
        }

        // ------------------------------------------------------------ 2D Rect–Rect (분리축 4개)
        template<class O>
        bool orientedOriented2D(const O& A, const O& B) {
            using V = typename O::Vec;
            using E = ElemOf<V>;
            YR_VOLUME_EXPECT_FINITE(finiteAll(A.center, A.halfExtent, A.rotation, B.center, B.halfExtent, B.rotation));
            const V a[2] = { A.rotation.rotate(axisUnit<V>(0)), A.rotation.rotate(axisUnit<V>(1)) };
            const V b[2] = { B.rotation.rotate(axisUnit<V>(0)), B.rotation.rotate(axisUnit<V>(1)) };
            E R[2][2], AR[2][2];
            for (int i = 0; i < 2; ++i) {
                for (int j = 0; j < 2; ++j) { R[i][j] = dotV(a[i], b[j]); AR[i][j] = std::fabs(R[i][j]); }
            }
            const V d = B.center - A.center;
            const E t[2] = { dotV(d, a[0]), dotV(d, a[1]) };
            for (int i = 0; i < 2; ++i) {
                if (!(std::fabs(t[i]) <= A.halfExtent[size_t(i)] + B.halfExtent[0] * AR[i][0] + B.halfExtent[1] * AR[i][1])) { return false; }
            }
            for (int j = 0; j < 2; ++j) {
                const E ra = A.halfExtent[0] * AR[0][j] + A.halfExtent[1] * AR[1][j];
                if (!(std::fabs(t[0] * R[0][j] + t[1] * R[1][j]) <= ra + B.halfExtent[size_t(j)])) { return false; }
            }
            return true;
        }

        // ------------------------------------------------------------ 절두체(SoA, 4칸 두 묶음)
        /// 칸마다 dist = n·c - d + extra 를 구해 모든 칸이 0 이상인가. extra 는 칸마다(4칸 묶음 두 개) 더할 값.
        template<class F, class G>
        bool frustumAll(const F& f, const vec4& c, G&& extra) {
            alignas(16) float cx[4], cy[4], cz[4], dist[4], t[4], ex[4];
            simd::swizzle4<Swizzle::X, Swizzle::X, Swizzle::X, Swizzle::X>(cx, c.entry);
            simd::swizzle4<Swizzle::Y, Swizzle::Y, Swizzle::Y, Swizzle::Y>(cy, c.entry);
            simd::swizzle4<Swizzle::Z, Swizzle::Z, Swizzle::Z, Swizzle::Z>(cz, c.entry);
            alignas(16) static constexpr float zero[4] = { 0, 0, 0, 0 };
            for (int g = 0; g < 8; g += 4) {
                simd::mul4(dist, f.nx + g, cx);
                simd::mul4(t, f.ny + g, cy);
                simd::add4(dist, dist, t);
                simd::mul4(t, f.nz + g, cz);
                simd::add4(dist, dist, t);
                simd::sub4(dist, dist, f.d + g);
                extra(ex, g);
                simd::add4(dist, dist, ex);
                if (!simd::lessEqual4<4>(zero, dist)) { return false; }
            }
            return true;
        }

        /// 4칸 묶음 g 의 칸마다 |n·v| 를 out 에 더합니다(v 는 vec4, 앞 3칸).
        template<class F>
        void addAbsProjection(float* out, const F& f, int g, const vec4& v) {
            alignas(16) float vx[4], vy[4], vz[4], s[4], t[4];
            simd::swizzle4<Swizzle::X, Swizzle::X, Swizzle::X, Swizzle::X>(vx, v.entry);
            simd::swizzle4<Swizzle::Y, Swizzle::Y, Swizzle::Y, Swizzle::Y>(vy, v.entry);
            simd::swizzle4<Swizzle::Z, Swizzle::Z, Swizzle::Z, Swizzle::Z>(vz, v.entry);
            simd::mul4(s, f.nx + g, vx);
            simd::mul4(t, f.ny + g, vy);
            simd::add4(s, s, t);
            simd::mul4(t, f.nz + g, vz);
            simd::add4(s, s, t);
            simd::abs4(s, s);
            simd::add4(out, out, s);
        }
    }

    namespace detail {

        // ================================================================ 3D
        template<class V> bool Volume3D<V>::intersect(const Sphere& a, const Sphere& b) { return roundRound(a, b); }
        template<class V> bool Volume3D<V>::intersect(const AABB& a, const AABB& b) { return boxBox(a, b); }
        template<class V> bool Volume3D<V>::intersect(const OBB& a, const OBB& b) { return orientedOriented3D(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Sphere& a, const AABB& b) { return roundBox(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Sphere& a, const OBB& b) { return roundOriented(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Capsule& a, const Capsule& b) { return capsuleCapsule(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Capsule& a, const Sphere& b) { return capsuleRound(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Ray& a, const Sphere& b) { return rayRound(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Ray& a, const AABB& b) { return rayBox(a, b); }
        template<class V> bool Volume3D<V>::intersect(const Ray& a, const OBB& b) { return rayOriented(a, b); }

        /// Möller–Trumbore(양면, 경계 포함). 광선이 삼각형 평면과 (거의) 평행하거나 삼각형이 퇴화하면
        /// 원점이 삼각형 위인지·광선이 변에 닿는지를 허용 오차로 봅니다(평면에서 떨어진 평행 광선은 거짓).
        template<class V>
        bool Volume3D<V>::intersect(const Ray& r, const Triangle& t) {
            if (!validRay(r)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(t.a, t.b, t.c));
            const V e1 = t.b - t.a, e2 = t.c - t.a;
            const V pv = crossV(r.direction, e2);
            const Elem det = dotV(e1, pv);
            const Elem detScale = std::sqrt(dotV(e1, e1) * dotV(e2, e2) * dotV(r.direction, r.direction));
            if (std::fabs(det) > tolerance(detScale)) {
                const Elem inv = Elem(1) / det;
                const V s = r.origin - t.a;
                const Elem u = dotV(s, pv) * inv;
                if (!(u >= 0 && u <= 1)) { return false; }
                const V q = crossV(s, e1);
                const Elem v = dotV(r.direction, q) * inv;
                if (!(v >= 0 && u + v <= 1)) { return false; }
                return dotV(e2, q) * inv >= 0;
            }
            // 평면에서 떨어진 평행 광선은 아래 두 거리가 모두 허용 오차보다 커서 거짓
            Elem scale;
            const Elem d2 = pointTriangleDistance2(r.origin, t.a, t.b, t.c, &scale);
            if (withinTolerance<V>(d2, scale)) { return true; }
            return rayTouchesEdges(r, t);
        }

        template<class V>
        bool Volume3D<V>::intersect(const Ray& r, const Plane& p) {
            if (!validRay(r)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(p.normal, p.d));
            const Elem dist = dotV(p.normal, r.origin) - p.d;
            if (std::fabs(dist) <= tolerance(std::max(normInf(r.origin), std::fabs(p.d)))) { return true; }
            const Elem nd = dotV(p.normal, r.direction);
            return (dist > 0 && nd < 0) || (dist < 0 && nd > 0);
        }

        template<class V>
        bool Volume3D<V>::intersect(const Frustum& f, const Sphere& s) {
            YR_VOLUME_EXPECT_FINITE(finiteFrustum(f) && finiteAll(s.center, s.radius));
            return frustumAll(f, s.center, [&](float* ex, int) { simd::set4(ex, s.radius); });
        }

        template<class V>
        bool Volume3D<V>::intersect(const Frustum& f, const AABB& b) {
            if (boxEmpty(b)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteFrustum(f) && finiteAll(b.min, b.max));
            const V c = (b.min + b.max) * Elem(0.5), e = (b.max - b.min) * Elem(0.5);
            const vec4 ex = e.xxxx(), ey = e.yyyy(), ez = e.zzzz();
            return frustumAll(f, c, [&](float* out, int g) {   // |n|·e = |nx|ex + |ny|ey + |nz|ez
                alignas(16) float t[4];
                simd::abs4(out, f.nx + g);
                simd::mul4(out, out, ex.entry);
                simd::abs4(t, f.ny + g);
                simd::mul4(t, t, ey.entry);
                simd::add4(out, out, t);
                simd::abs4(t, f.nz + g);
                simd::mul4(t, t, ez.entry);
                simd::add4(out, out, t);
            });
        }

        template<class V>
        bool Volume3D<V>::intersect(const Frustum& f, const OBB& o) {
            YR_VOLUME_EXPECT_FINITE(finiteFrustum(f) && finiteAll(o.center, o.halfExtent, o.rotation));
            V u[3];
            for (int i = 0; i < 3; ++i) { u[i] = o.rotation.rotate(axisUnit<V>(i)) * o.halfExtent[size_t(i)]; }
            return frustumAll(f, o.center, [&](float* out, int g) {
                simd::set4(out, 0.0f);
                for (int i = 0; i < 3; ++i) { addAbsProjection(out, f, g, u[i]); }
            });
        }

        template<class V> bool Volume3D<V>::contains(const Segment& s, const V& p) { return linearContains(s.a, s.b - s.a, Elem(0), Elem(1), p); }
        template<class V> bool Volume3D<V>::contains(const Line& s, const V& p) { return linearContains(s.point, s.direction, lowestE<V>(), highestE<V>(), p); }
        template<class V> bool Volume3D<V>::contains(const Ray& s, const V& p) { return linearContains(s.origin, s.direction, Elem(0), highestE<V>(), p); }
        template<class V>
        bool Volume3D<V>::contains(const Triangle& s, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.a, s.b, s.c, p));
            Elem scale;
            const Elem d2 = pointTriangleDistance2(p, s.a, s.b, s.c, &scale);
            return withinTolerance<V>(d2, scale);
        }
        template<class V> bool Volume3D<V>::contains(const AABB& s, const V& p) { return boxContains(s, p); }
        template<class V> bool Volume3D<V>::contains(const Capsule& s, const V& p) { return capsuleContains(s, p); }
        template<class V> bool Volume3D<V>::contains(const Sphere& s, const V& p) { return roundContains(s, p); }
        template<class V> bool Volume3D<V>::contains(const OBB& s, const V& p) { return orientedContains(s, p); }
        template<class V>
        bool Volume3D<V>::contains(const Plane& s, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.normal, s.d, p));
            return std::fabs(dotV(s.normal, p) - s.d) <= tolerance(std::max(normInf(p), std::fabs(s.d)));
        }
        template<class V>
        bool Volume3D<V>::contains(const Frustum& s, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteFrustum(s) && finiteAll(p));
            return frustumAll(s, p, [](float* ex, int) { simd::set4(ex, 0.0f); });
        }

        template<class V> V Volume3D<V>::support(const Segment& s, const V& dir) { return supportSegment(s.a, s.b, dir); }
        template<class V>
        V Volume3D<V>::support(const Triangle& s, const V& dir) {
            const V& ab = supportSegment(s.a, s.b, dir);
            return supportSegment(ab, s.c, dir);
        }
        template<class V> V Volume3D<V>::support(const AABB& s, const V& dir) { return supportBox(s.min, s.max, dir); }
        template<class V> V Volume3D<V>::support(const Capsule& s, const V& dir) { return supportRound(supportSegment(s.a, s.b, dir), s.radius, dir); }
        template<class V> V Volume3D<V>::support(const Sphere& s, const V& dir) { return supportRound(s.center, s.radius, dir); }
        template<class V> V Volume3D<V>::support(const OBB& s, const V& dir) { return supportOriented(s, dir); }

        template<class V> auto Volume3D<V>::transformed(const Segment& s, const Mat& m) -> Segment { return { xfPoint(m, s.a), xfPoint(m, s.b) }; }
        template<class V> auto Volume3D<V>::transformed(const Line& s, const Mat& m) -> Line { return { xfPoint(m, s.point), xfDir(m, s.direction) }; }
        template<class V> auto Volume3D<V>::transformed(const Ray& s, const Mat& m) -> Ray { return { xfPoint(m, s.origin), xfDir(m, s.direction) }; }
        template<class V> auto Volume3D<V>::transformed(const Triangle& s, const Mat& m) -> Triangle { return { xfPoint(m, s.a), xfPoint(m, s.b), xfPoint(m, s.c) }; }
        template<class V> auto Volume3D<V>::transformed(const AABB& s, const Mat& m) -> AABB { return transformedBox(s, m); }
        template<class V> auto Volume3D<V>::transformed(const Capsule& s, const Mat& m) -> Capsule { return { xfPoint(m, s.a), xfPoint(m, s.b), s.radius * firstColumnLength<V>(m) }; }
        template<class V> auto Volume3D<V>::transformed(const Sphere& s, const Mat& m) -> Sphere { return { xfPoint(m, s.center), s.radius * firstColumnLength<V>(m) }; }
        /// m = T·R·(균일 s) 로 보고 회전을 선형 부분 / s 에서 읽습니다. 행렬식이 음수(음수 균일 스케일)면 -1 을 곱해 회전으로 만듭니다
        /// (상자는 중심 대칭이라 같은 상자).
        template<class V>
        auto Volume3D<V>::transformed(const OBB& s, const Mat& m) -> OBB {
            const Elem scale = firstColumnLength<V>(m);
            const V c = xfPoint(m, s.center);
            if (!(scale > 0)) { return { c, s.halfExtent * Elem(0), s.rotation }; }
            cmat3 r(m);
            r *= (r.det() < 0 ? -Elem(1) : Elem(1)) / scale;
            return { c, s.halfExtent * scale, quat::fromRotation(r) * s.rotation };
        }
        /// n' ∝ L⁻ᵀ·n(L 은 선형 부분), 평면 위의 점 n·d 를 옮겨 d' 를 다시 구합니다.
        template<class V>
        bool Volume3D<V>::transformed(const Plane& s, const Mat& m, Plane* out) {
            cmat3 inv;
            if (!cmat3(m).inverse(&inv)) { return false; }
            V n = s.normal;
            n.w = 0;   // 패딩과 곱해지는 칸(무한·NaN 이면 앞 칸을 망침)
            n = n * inv;   // 행벡터 × L⁻¹ = (L⁻ᵀ n)ᵀ
            const Elem n2 = dotV(n, n);
            if (!(n2 > 0) || !std::isfinite(n2)) { return false; }
            n *= Elem(1) / std::sqrt(n2);
            const V p = xfPoint(m, s.normal * s.d);
            *out = { n, dotV(n, p) };
            return true;
        }

        template<class V> auto Volume3D<V>::bound(const AABB& s, const Mat& m) -> AABB { return boundBox(s, m); }
        template<class V> auto Volume3D<V>::bound(const Capsule& s, const Mat& m) -> Capsule { return { xfPoint(m, s.a), xfPoint(m, s.b), s.radius * maxStretch<V>(m) }; }
        template<class V> auto Volume3D<V>::bound(const Sphere& s, const Mat& m) -> Sphere { return { xfPoint(m, s.center), s.radius * maxStretch<V>(m) }; }
        /// 옮긴 축(L·축_i)을 그람–슈미트로 정규직교화해 새 방향으로 삼고, 반 크기는 옮긴 반축들을 새 축에 투영한 절대값의 합입니다
        /// (평행육면체를 감쌈. 전단이 없으면 정확). 옮긴 축이 0 이거나 평행하면 남는 축을 아무 수직 방향으로 채웁니다.
        /// 어떤 정규직교 축이든 감싸기는 성립하므로, 축은 반올림 잡음만 피하면 됩니다: 가장 긴 옮긴 축을 첫 축으로,
        /// 첫 축에 대한 잔차가 상대적으로 가장 큰 것을 둘째 축으로 하고(잔차가 잡음 수준이면 버림), 둘째 축은 두 번 직교화합니다.
        template<class V>
        auto Volume3D<V>::bound(const OBB& s, const Mat& m) -> OBB {
            V u[3], h[3];
            Elem l2[3];
            for (int i = 0; i < 3; ++i) {
                u[i] = xfDir(m, s.rotation.rotate(axisUnit<V>(i)));
                h[i] = u[i] * s.halfExtent[size_t(i)];
                l2[i] = dotV(u[i], u[i]);
            }
            auto unit = [](const V& v) { return v * (Elem(1) / std::sqrt(dotV(v, v))); };
            auto orthogonalTo = [](const V& v, const V& b) { return v - b * dotV(v, b); };
            const int k0 = l2[0] >= l2[1] && l2[0] >= l2[2] ? 0 : (l2[1] >= l2[2] ? 1 : 2);
            const V b0 = l2[k0] > 0 && std::isfinite(l2[k0]) ? unit(u[k0]) : axisUnit<V>(0);
            int k1 = -1;
            Elem bestRel = Elem(1e-10);   // 상대 잔차² 가 이보다 작으면 평행(잡음)으로 봄
            V r1;
            for (int i = 0; i < 3; ++i) {
                if (i == k0 || !(l2[i] > 0)) { continue; }
                const V r = orthogonalTo(u[i], b0);
                const Elem rel = dotV(r, r) / l2[i];
                if (rel > bestRel) { bestRel = rel; k1 = i; r1 = r; }
            }
            if (k1 < 0) {
                // b0 에 가장 덜 평행한 기본 축으로
                const V absB = absV(b0);
                const int k = absB[0] <= absB[1] && absB[0] <= absB[2] ? 0 : (absB[1] <= absB[2] ? 1 : 2);
                r1 = orthogonalTo(axisUnit<V>(k), b0);
            }
            const V b1 = unit(orthogonalTo(unit(r1), b0));
            const V b2 = unit(crossV(b0, b1));
            V ext;
            for (int j = 0; j < 3; ++j) {
                const V& bj = j == 0 ? b0 : (j == 1 ? b1 : b2);
                ext[size_t(j)] = std::fabs(dotV(bj, h[0])) + std::fabs(dotV(bj, h[1])) + std::fabs(dotV(bj, h[2]));
            }
            const rmat3 basis(b0.x, b1.x, b2.x, b0.y, b1.y, b2.y, b0.z, b1.z, b2.z);
            return { xfPoint(m, s.center), ext, quat::fromRotation(basis) };
        }

        template<class V> auto Volume3D<V>::boundAABB(const Segment& s) -> AABB { return { minV(s.a, s.b), maxV(s.a, s.b) }; }
        template<class V> auto Volume3D<V>::boundAABB(const Triangle& s) -> AABB { return { minV(s.a, minV(s.b, s.c)), maxV(s.a, maxV(s.b, s.c)) }; }
        template<class V> auto Volume3D<V>::boundAABB(const Capsule& s) -> AABB { const V r(s.radius); return { minV(s.a, s.b) - r, maxV(s.a, s.b) + r }; }
        template<class V> auto Volume3D<V>::boundAABB(const Sphere& s) -> AABB { const V r(s.radius); return { s.center - r, s.center + r }; }
        template<class V> auto Volume3D<V>::boundAABB(const OBB& s) -> AABB { const V e = orientedExtent(s); return { s.center - e, s.center + e }; }

        template<class V> auto Volume3D<V>::merge(const AABB& a, const AABB& b) -> AABB { return { minV(a.min, b.min), maxV(a.max, b.max) }; }
        template<class V> auto Volume3D<V>::merge(const Sphere& a, const Sphere& b) -> Sphere { return mergeRound(a, b); }
        template<class V> void Volume3D<V>::expand(AABB* a, const V& p) { a->min = minV(a->min, p); a->max = maxV(a->max, p); }
        template<class V> void Volume3D<V>::expand(AABB* a, const AABB& b) { *a = merge(*a, b); }
        template<class V> void Volume3D<V>::expand(Sphere* a, const V& p) { expandRound(a, p); }
        template<class V> void Volume3D<V>::expand(Sphere* a, const Sphere& b) { *a = mergeRound(*a, b); }
        template<class V> void Volume3D<V>::inflate(AABB* a, Elem margin) { const V m(margin); a->min -= m; a->max += m; }

        template<class V> bool Volume3D<V>::isEmpty(const AABB& a) { return boxEmpty(a); }
        template<class V> auto Volume3D<V>::aabbFromPoints(const V* p, size_t n) -> AABB { return boxFromPoints<AABB>(p, n); }
        template<class V> auto Volume3D<V>::sphereFromPoints(const V* p, size_t n) -> Sphere { return roundFromPoints<Sphere>(p, n); }

        template<class V>
        bool Volume3D<V>::planeFromPointNormal(const V& p, const V& n, Plane* out) {
            const Elem l2 = dotV(n, n);
            if (!(l2 > 0) || !std::isfinite(l2) || !finiteV(p)) { return false; }
            const V u = n * (Elem(1) / std::sqrt(l2));
            *out = { u, dotV(u, p) };
            return true;
        }
        template<class V>
        bool Volume3D<V>::planeFromPoints(const V& a, const V& b, const V& c, Plane* out) {
            return planeFromPointNormal(a, crossV(b - a, c - a), out);
        }

        // ================================================================ 2D
        template<class V> bool Volume2D<V>::intersect(const Circle& a, const Circle& b) { return roundRound(a, b); }
        template<class V> bool Volume2D<V>::intersect(const AABB& a, const AABB& b) { return boxBox(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Rect& a, const Rect& b) { return orientedOriented2D(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Circle& a, const AABB& b) { return roundBox(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Circle& a, const Rect& b) { return roundOriented(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Capsule& a, const Capsule& b) { return capsuleCapsule(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Capsule& a, const Circle& b) { return capsuleRound(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Ray& a, const Circle& b) { return rayRound(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Ray& a, const AABB& b) { return rayBox(a, b); }
        template<class V> bool Volume2D<V>::intersect(const Ray& a, const Rect& b) { return rayOriented(a, b); }
        /// 원점이 삼각형 안이거나 광선이 변에 닿으면 참(변은 허용 오차로 봄 — 퇴화한 삼각형도 같은 식).
        template<class V>
        bool Volume2D<V>::intersect(const Ray& r, const Triangle& t) {
            if (!validRay(r)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(t.a, t.b, t.c));
            return contains(t, r.origin) || rayTouchesEdges(r, t);
        }
        template<class V>
        bool Volume2D<V>::intersect(const Ray& r, const Line& l) {
            if (!validRay(r)) { return false; }
            YR_VOLUME_EXPECT_FINITE(finiteAll(l.point, l.direction));
            Elem scale;
            const Elem d2 = linearDistance2(r.origin, r.direction, Elem(0), highestE<V>(), l.point, l.direction, lowestE<V>(), highestE<V>(), &scale);
            return withinTolerance<V>(d2, scale);
        }

        template<class V> bool Volume2D<V>::contains(const Segment& s, const V& p) { return linearContains(s.a, s.b - s.a, Elem(0), Elem(1), p); }
        template<class V> bool Volume2D<V>::contains(const Line& s, const V& p) { return linearContains(s.point, s.direction, lowestE<V>(), highestE<V>(), p); }
        template<class V> bool Volume2D<V>::contains(const Ray& s, const V& p) { return linearContains(s.origin, s.direction, Elem(0), highestE<V>(), p); }
        /// 세 변의 방향(외적 부호)이 넓이의 부호와 같거나 0 이면 안. 넓이가 정확히 0 이면 세 변까지의 거리를 허용 오차로 봅니다.
        template<class V>
        bool Volume2D<V>::contains(const Triangle& s, const V& p) {
            YR_VOLUME_EXPECT_FINITE(finiteAll(s.a, s.b, s.c, p));
            const Elem area = crossV(s.b - s.a, s.c - s.a);
            if (area == 0) {
                const Segment edges[3] = { { s.a, s.b }, { s.b, s.c }, { s.c, s.a } };
                return contains(edges[0], p) || contains(edges[1], p) || contains(edges[2], p);
            }
            const Elem w0 = crossV(s.b - s.a, p - s.a), w1 = crossV(s.c - s.b, p - s.b), w2 = crossV(s.a - s.c, p - s.c);
            if (area > 0) { return w0 >= 0 && w1 >= 0 && w2 >= 0; }
            return w0 <= 0 && w1 <= 0 && w2 <= 0;
        }
        template<class V> bool Volume2D<V>::contains(const AABB& s, const V& p) { return boxContains(s, p); }
        template<class V> bool Volume2D<V>::contains(const Capsule& s, const V& p) { return capsuleContains(s, p); }
        template<class V> bool Volume2D<V>::contains(const Circle& s, const V& p) { return roundContains(s, p); }
        template<class V> bool Volume2D<V>::contains(const Rect& s, const V& p) { return orientedContains(s, p); }

        template<class V> V Volume2D<V>::support(const Segment& s, const V& dir) { return supportSegment(s.a, s.b, dir); }
        template<class V>
        V Volume2D<V>::support(const Triangle& s, const V& dir) {
            const V& ab = supportSegment(s.a, s.b, dir);
            return supportSegment(ab, s.c, dir);
        }
        template<class V> V Volume2D<V>::support(const AABB& s, const V& dir) { return supportBox(s.min, s.max, dir); }
        template<class V> V Volume2D<V>::support(const Capsule& s, const V& dir) { return supportRound(supportSegment(s.a, s.b, dir), s.radius, dir); }
        template<class V> V Volume2D<V>::support(const Circle& s, const V& dir) { return supportRound(s.center, s.radius, dir); }
        template<class V> V Volume2D<V>::support(const Rect& s, const V& dir) { return supportOriented(s, dir); }

        template<class V> auto Volume2D<V>::transformed(const Segment& s, const Mat& m) -> Segment { return { xfPoint(m, s.a), xfPoint(m, s.b) }; }
        template<class V> auto Volume2D<V>::transformed(const Line& s, const Mat& m) -> Line { return { xfPoint(m, s.point), xfDir(m, s.direction) }; }
        template<class V> auto Volume2D<V>::transformed(const Ray& s, const Mat& m) -> Ray { return { xfPoint(m, s.origin), xfDir(m, s.direction) }; }
        template<class V> auto Volume2D<V>::transformed(const Triangle& s, const Mat& m) -> Triangle { return { xfPoint(m, s.a), xfPoint(m, s.b), xfPoint(m, s.c) }; }
        template<class V> auto Volume2D<V>::transformed(const AABB& s, const Mat& m) -> AABB { return transformedBox(s, m); }
        template<class V> auto Volume2D<V>::transformed(const Capsule& s, const Mat& m) -> Capsule { return { xfPoint(m, s.a), xfPoint(m, s.b), s.radius * firstColumnLength<V>(m) }; }
        template<class V> auto Volume2D<V>::transformed(const Circle& s, const Mat& m) -> Circle { return { xfPoint(m, s.center), s.radius * firstColumnLength<V>(m) }; }
        /// m = T·R·(균일 s). 회전은 첫 열 / s(2D 의 음수 균일 스케일은 π 회전이라 그대로 회전).
        template<class V>
        auto Volume2D<V>::transformed(const Rect& s, const Mat& m) -> Rect {
            const Elem scale = firstColumnLength<V>(m);
            const V c = xfPoint(m, s.center);
            if (!(scale > 0)) { return { c, s.halfExtent * Elem(0), s.rotation }; }
            const V col = colV(m, 0) * (Elem(1) / scale);
            return { c, s.halfExtent * scale, Rot(col.x, col.y) * s.rotation };
        }

        template<class V> auto Volume2D<V>::bound(const AABB& s, const Mat& m) -> AABB { return boundBox(s, m); }
        template<class V> auto Volume2D<V>::bound(const Capsule& s, const Mat& m) -> Capsule { return { xfPoint(m, s.a), xfPoint(m, s.b), s.radius * maxStretch<V>(m) }; }
        template<class V> auto Volume2D<V>::bound(const Circle& s, const Mat& m) -> Circle { return { xfPoint(m, s.center), s.radius * maxStretch<V>(m) }; }
        /// 3D 와 같은 방식(첫 옮긴 축 방향 + 그 수직).
        template<class V>
        auto Volume2D<V>::bound(const Rect& s, const Mat& m) -> Rect {
            V u[2], h[2];
            for (int i = 0; i < 2; ++i) {
                u[i] = xfDir(m, s.rotation.rotate(axisUnit<V>(i)));
                h[i] = u[i] * s.halfExtent[size_t(i)];
            }
            V b0 = axisUnit<V>(0);
            for (int i = 1; i >= 0; --i) {   // u[0] 이 되면 u[0], 아니면 u[1]
                const Elem l2 = dotV(u[i], u[i]);
                if (l2 > 0 && std::isfinite(l2)) { b0 = u[i] * (Elem(1) / std::sqrt(l2)); }
            }
            const V b1(-b0.y, b0.x);
            const V ext(std::fabs(dotV(b0, h[0])) + std::fabs(dotV(b0, h[1])), std::fabs(dotV(b1, h[0])) + std::fabs(dotV(b1, h[1])));
            return { xfPoint(m, s.center), ext, Rot(b0.x, b0.y) };
        }

        template<class V> auto Volume2D<V>::boundAABB(const Segment& s) -> AABB { return { minV(s.a, s.b), maxV(s.a, s.b) }; }
        template<class V> auto Volume2D<V>::boundAABB(const Triangle& s) -> AABB { return { minV(s.a, minV(s.b, s.c)), maxV(s.a, maxV(s.b, s.c)) }; }
        template<class V> auto Volume2D<V>::boundAABB(const Capsule& s) -> AABB { const V r(s.radius); return { minV(s.a, s.b) - r, maxV(s.a, s.b) + r }; }
        template<class V> auto Volume2D<V>::boundAABB(const Circle& s) -> AABB { const V r(s.radius); return { s.center - r, s.center + r }; }
        template<class V> auto Volume2D<V>::boundAABB(const Rect& s) -> AABB { const V e = orientedExtent(s); return { s.center - e, s.center + e }; }

        template<class V> auto Volume2D<V>::merge(const AABB& a, const AABB& b) -> AABB { return { minV(a.min, b.min), maxV(a.max, b.max) }; }
        template<class V> auto Volume2D<V>::merge(const Circle& a, const Circle& b) -> Circle { return mergeRound(a, b); }
        template<class V> void Volume2D<V>::expand(AABB* a, const V& p) { a->min = minV(a->min, p); a->max = maxV(a->max, p); }
        template<class V> void Volume2D<V>::expand(AABB* a, const AABB& b) { *a = merge(*a, b); }
        template<class V> void Volume2D<V>::expand(Circle* a, const V& p) { expandRound(a, p); }
        template<class V> void Volume2D<V>::expand(Circle* a, const Circle& b) { *a = mergeRound(*a, b); }
        template<class V> void Volume2D<V>::inflate(AABB* a, Elem margin) { const V m(margin); a->min -= m; a->max += m; }

        template<class V> bool Volume2D<V>::isEmpty(const AABB& a) { return boxEmpty(a); }
        template<class V> auto Volume2D<V>::aabbFromPoints(const V* p, size_t n) -> AABB { return boxFromPoints<AABB>(p, n); }
        template<class V> auto Volume2D<V>::circleFromPoints(const V* p, size_t n) -> Circle { return roundFromPoints<Circle>(p, n); }

        // 원소 타입이 다른 벡터를 붙이면 여기에 줄을 더합니다.
        template class Volume3D<vec4>;
        template class Volume2D<vec2>;
    }

    // ================================================================ 묶음 컬링
    // 객체 4개를 칸에 담고, 평면(축)마다 같은 계수를 퍼뜨린 4칸과 곱합니다. 식과 연산 순서는 하나씩 하는 판정(frustumAll·roundOriented·
    // orientedOriented2D)과 같게 둡니다. 통과 조건 "a <= b" 는 b - a >= 0 으로 바꿔 칸마다 최소값을 모으고 끝에 한 번 비교합니다
    // (유한한 float 에서 둘은 같음 — 비정규수를 0 으로 내리는 모드가 아닐 때). 절두체의 채움 칸 6·7 은 늘 통과라 보지 않습니다.
// 칸별 결과는 lessEqualMask4 로 한 번에 꺼내고, 넷 다 빠지거나 넷 다 통과하는 묶음은 칸을 하나씩 보지 않습니다.

    uint32_t cullSpheres(const Frustum& f, const float* cx, const float* cy, const float* cz, const float* r, uint32_t n, uint32_t* out) {
#ifndef NDEBUG
        if (((reinterpret_cast<uintptr_t>(cx) | reinterpret_cast<uintptr_t>(cy) | reinterpret_cast<uintptr_t>(cz) | reinterpret_cast<uintptr_t>(r)) & 15) != 0) {
            YR_DEBUG_ALERT("cullSpheres: 입력 배열이 16바이트 정렬이 아님");
            return 0;
        }
        if (!finiteFrustum(f)) { YR_DEBUG_ALERT("cullSpheres: 절두체에 NaN·무한"); return 0; }
        bool alerted = false;
#endif
        alignas(16) float pnx[6][4], pny[6][4], pnz[6][4], pd[6][4];
        for (int p = 0; p < 6; ++p) { simd::set4(pnx[p], f.nx[p]); simd::set4(pny[p], f.ny[p]); simd::set4(pnz[p], f.nz[p]); simd::set4(pd[p], f.d[p]); }
        alignas(16) const float zero[4] = { 0, 0, 0, 0 };
        uint32_t count = 0;
        for (uint32_t i = 0; i < n; i += 4) {
            alignas(16) float m[4], dist[4], t[4];
            for (int p = 0; p < 6; ++p) {
                simd::mul4(dist, pnx[p], cx + i);
                simd::mul4(t, pny[p], cy + i);
                simd::add4(dist, dist, t);
                simd::mul4(t, pnz[p], cz + i);
                simd::add4(dist, dist, t);
                simd::sub4(dist, dist, pd[p]);
                simd::add4(dist, dist, r + i);
                if (p == 0) { simd::add4(m, dist, 0.0f); }
                else { simd::min4(m, m, dist); }
            }
            const uint32_t lanes = std::min<uint32_t>(4, n - i);
            int mask = simd::lessEqualMask4(zero, m) & ((1 << lanes) - 1);
#ifndef NDEBUG
            for (uint32_t k = 0; k < lanes; ++k) {
                if (!finiteAll(cx[i + k], cy[i + k], cz[i + k], r[i + k])) {
                    if (!alerted) { YR_DEBUG_ALERT("cullSpheres: NaN·무한 입력 도형을 뺌"); alerted = true; }
                    mask &= ~(1 << k);
                }
            }
#endif
            if (mask == 0xF) {
                out[count] = i; out[count + 1] = i + 1; out[count + 2] = i + 2; out[count + 3] = i + 3;
                count += 4;
            }
            else if (mask != 0) {
                for (uint32_t k = 0; k < lanes; ++k) {
                    out[count] = i + k;
                    count += uint32_t(mask >> k) & 1u;
                }
            }
        }
        return count;
    }

    uint32_t cullAABBs(const Frustum& f, const float* cx, const float* cy, const float* cz,
                       const float* ex, const float* ey, const float* ez, uint32_t n, uint32_t* out) {
#ifndef NDEBUG
        if (((reinterpret_cast<uintptr_t>(cx) | reinterpret_cast<uintptr_t>(cy) | reinterpret_cast<uintptr_t>(cz) |
              reinterpret_cast<uintptr_t>(ex) | reinterpret_cast<uintptr_t>(ey) | reinterpret_cast<uintptr_t>(ez)) & 15) != 0) {
            YR_DEBUG_ALERT("cullAABBs: 입력 배열이 16바이트 정렬이 아님");
            return 0;
        }
        if (!finiteFrustum(f)) { YR_DEBUG_ALERT("cullAABBs: 절두체에 NaN·무한"); return 0; }
        bool alerted = false;
#endif
        alignas(16) float pnx[6][4], pny[6][4], pnz[6][4], pd[6][4], pax[6][4], pay[6][4], paz[6][4];
        for (int p = 0; p < 6; ++p) {
            simd::set4(pnx[p], f.nx[p]); simd::set4(pny[p], f.ny[p]); simd::set4(pnz[p], f.nz[p]); simd::set4(pd[p], f.d[p]);
            simd::abs4(pax[p], pnx[p]); simd::abs4(pay[p], pny[p]); simd::abs4(paz[p], pnz[p]);
        }
        alignas(16) const float zero[4] = { 0, 0, 0, 0 };
        uint32_t count = 0;
        for (uint32_t i = 0; i < n; i += 4) {
            alignas(16) float m[4], dist[4], t[4], e[4];
            for (int p = 0; p < 6; ++p) {
                simd::mul4(dist, pnx[p], cx + i);
                simd::mul4(t, pny[p], cy + i);
                simd::add4(dist, dist, t);
                simd::mul4(t, pnz[p], cz + i);
                simd::add4(dist, dist, t);
                simd::sub4(dist, dist, pd[p]);
                simd::mul4(e, pax[p], ex + i);   // |n|·e = |nx|ex + |ny|ey + |nz|ez
                simd::mul4(t, pay[p], ey + i);
                simd::add4(e, e, t);
                simd::mul4(t, paz[p], ez + i);
                simd::add4(e, e, t);
                simd::add4(dist, dist, e);
                if (p == 0) { simd::add4(m, dist, 0.0f); }
                else { simd::min4(m, m, dist); }
            }
            const uint32_t lanes = std::min<uint32_t>(4, n - i);
            int mask = simd::lessEqualMask4(zero, m) & ((1 << lanes) - 1);
#ifndef NDEBUG
            for (uint32_t k = 0; k < lanes; ++k) {
                if (!finiteAll(cx[i + k], cy[i + k], cz[i + k], ex[i + k], ey[i + k], ez[i + k])) {
                    if (!alerted) { YR_DEBUG_ALERT("cullAABBs: NaN·무한 입력 도형을 뺌"); alerted = true; }
                    mask &= ~(1 << k);
                }
            }
#endif
            if (mask == 0xF) {
                out[count] = i; out[count + 1] = i + 1; out[count + 2] = i + 2; out[count + 3] = i + 3;
                count += 4;
            }
            else if (mask != 0) {
                for (uint32_t k = 0; k < lanes; ++k) {
                    out[count] = i + k;
                    count += uint32_t(mask >> k) & 1u;
                }
            }
        }
        return count;
    }

    uint32_t cullCircles(const Rect& view, const float* cx, const float* cy, const float* r, uint32_t n, uint32_t* out) {
#ifndef NDEBUG
        if (((reinterpret_cast<uintptr_t>(cx) | reinterpret_cast<uintptr_t>(cy) | reinterpret_cast<uintptr_t>(r)) & 15) != 0) {
            YR_DEBUG_ALERT("cullCircles: 입력 배열이 16바이트 정렬이 아님");
            return 0;
        }
        if (!finiteAll(view.center, view.halfExtent, view.rotation)) { YR_DEBUG_ALERT("cullCircles: 보기 사각형에 NaN·무한"); return 0; }
        bool alerted = false;
#endif
        // roundOriented: l = conj(rot)·(c - view.c), q = clamp(l, -h, h), |q - l|² <= r²
        const complex inv = view.rotation.conjugate();
        alignas(16) float vcx[4], vcy[4], re[4], im[4], hx[4], hy[4], nhx[4], nhy[4];
        simd::set4(vcx, view.center.x); simd::set4(vcy, view.center.y);
        simd::set4(re, inv.re); simd::set4(im, inv.im);
        simd::set4(hx, view.halfExtent.x); simd::set4(hy, view.halfExtent.y);
        simd::neg4(nhx, hx); simd::neg4(nhy, hy);
        alignas(16) const float zero[4] = { 0, 0, 0, 0 };
        uint32_t count = 0;
        for (uint32_t i = 0; i < n; i += 4) {
            alignas(16) float dx[4], dy[4], lx[4], ly[4], t[4], d2[4];
            simd::sub4(dx, cx + i, vcx);
            simd::sub4(dy, cy + i, vcy);
            simd::mul4(lx, re, dx);          // complex::rotate: re·x - im·y, im·x + re·y
            simd::mul4(t, im, dy);
            simd::sub4(lx, lx, t);
            simd::mul4(ly, im, dx);
            simd::mul4(t, re, dy);
            simd::add4(ly, ly, t);
            simd::min4(dx, lx, hx);          // dx·dy 를 q 로 다시 씀
            simd::max4(dx, nhx, dx);
            simd::min4(dy, ly, hy);
            simd::max4(dy, nhy, dy);
            simd::sub4(dx, dx, lx);
            simd::sub4(dy, dy, ly);
            simd::mul4(d2, dx, dx);
            simd::mul4(t, dy, dy);
            simd::add4(d2, d2, t);
            simd::mul4(t, r + i, r + i);
            simd::sub4(t, t, d2);
            const uint32_t lanes = std::min<uint32_t>(4, n - i);
            int mask = simd::lessEqualMask4(zero, t) & ((1 << lanes) - 1);
#ifndef NDEBUG
            for (uint32_t k = 0; k < lanes; ++k) {
                if (!finiteAll(cx[i + k], cy[i + k], r[i + k])) {
                    if (!alerted) { YR_DEBUG_ALERT("cullCircles: NaN·무한 입력 도형을 뺌"); alerted = true; }
                    mask &= ~(1 << k);
                }
            }
#endif
            if (mask == 0xF) {
                out[count] = i; out[count + 1] = i + 1; out[count + 2] = i + 2; out[count + 3] = i + 3;
                count += 4;
            }
            else if (mask != 0) {
                for (uint32_t k = 0; k < lanes; ++k) {
                    out[count] = i + k;
                    count += uint32_t(mask >> k) & 1u;
                }
            }
        }
        return count;
    }

    uint32_t cullAABBs2D(const Rect& view, const float* cx, const float* cy, const float* ex, const float* ey, uint32_t n, uint32_t* out) {
#ifndef NDEBUG
        if (((reinterpret_cast<uintptr_t>(cx) | reinterpret_cast<uintptr_t>(cy) | reinterpret_cast<uintptr_t>(ex) | reinterpret_cast<uintptr_t>(ey)) & 15) != 0) {
            YR_DEBUG_ALERT("cullAABBs2D: 입력 배열이 16바이트 정렬이 아님");
            return 0;
        }
        if (!finiteAll(view.center, view.halfExtent, view.rotation)) { YR_DEBUG_ALERT("cullAABBs2D: 보기 사각형에 NaN·무한"); return 0; }
        bool alerted = false;
#endif
        // orientedOriented2D(A = view, B = 회전 없는 상자): B 축이 단위축이라 R[i][j] = a[i] 의 j 칸.
        const vec2 a0 = view.rotation.rotate(vec2(1, 0)), a1 = view.rotation.rotate(vec2(0, 1));
        alignas(16) float vcx[4], vcy[4], r00[4], r01[4], r10[4], r11[4], ar00[4], ar01[4], ar10[4], ar11[4], hx[4], hy[4];
        simd::set4(vcx, view.center.x); simd::set4(vcy, view.center.y);
        simd::set4(r00, a0.x); simd::set4(r01, a0.y); simd::set4(r10, a1.x); simd::set4(r11, a1.y);
        simd::abs4(ar00, r00); simd::abs4(ar01, r01); simd::abs4(ar10, r10); simd::abs4(ar11, r11);
        simd::set4(hx, view.halfExtent.x); simd::set4(hy, view.halfExtent.y);
        // B 축 j 의 ra = hA.x·|R[0][j]| + hA.y·|R[1][j]| 는 상자와 무관해 미리 구함
        alignas(16) float ra0[4], ra1[4], t[4];
        simd::mul4(ra0, hx, ar00);
        simd::mul4(t, hy, ar10);
        simd::add4(ra0, ra0, t);
        simd::mul4(ra1, hx, ar01);
        simd::mul4(t, hy, ar11);
        simd::add4(ra1, ra1, t);
        alignas(16) const float zero[4] = { 0, 0, 0, 0 };
        uint32_t count = 0;
        for (uint32_t i = 0; i < n; i += 4) {
            alignas(16) float dx[4], dy[4], t0[4], t1[4], lhs[4], rhs[4], m[4];
            simd::sub4(dx, cx + i, vcx);
            simd::sub4(dy, cy + i, vcy);
            simd::mul4(t0, dx, r00);         // t[i] = d·a[i]
            simd::mul4(lhs, dy, r01);
            simd::add4(t0, t0, lhs);
            simd::mul4(t1, dx, r10);
            simd::mul4(lhs, dy, r11);
            simd::add4(t1, t1, lhs);
            // A 축 0·1: |t[i]| <= hA[i] + eB.x·|R[i][0]| + eB.y·|R[i][1]|
            simd::mul4(rhs, ex + i, ar00);
            simd::add4(rhs, hx, rhs);
            simd::mul4(lhs, ey + i, ar01);
            simd::add4(rhs, rhs, lhs);
            simd::abs4(lhs, t0);
            simd::sub4(m, rhs, lhs);
            simd::mul4(rhs, ex + i, ar10);
            simd::add4(rhs, hy, rhs);
            simd::mul4(lhs, ey + i, ar11);
            simd::add4(rhs, rhs, lhs);
            simd::abs4(lhs, t1);
            simd::sub4(rhs, rhs, lhs);
            simd::min4(m, m, rhs);
            // B 축 0·1: |t[0]·R[0][j] + t[1]·R[1][j]| <= ra_j + eB[j]
            simd::mul4(lhs, t0, r00);
            simd::mul4(rhs, t1, r10);
            simd::add4(lhs, lhs, rhs);
            simd::abs4(lhs, lhs);
            simd::add4(rhs, ra0, ex + i);
            simd::sub4(rhs, rhs, lhs);
            simd::min4(m, m, rhs);
            simd::mul4(lhs, t0, r01);
            simd::mul4(rhs, t1, r11);
            simd::add4(lhs, lhs, rhs);
            simd::abs4(lhs, lhs);
            simd::add4(rhs, ra1, ey + i);
            simd::sub4(rhs, rhs, lhs);
            simd::min4(m, m, rhs);
            const uint32_t lanes = std::min<uint32_t>(4, n - i);
            int mask = simd::lessEqualMask4(zero, m) & ((1 << lanes) - 1);
#ifndef NDEBUG
            for (uint32_t k = 0; k < lanes; ++k) {
                if (!finiteAll(cx[i + k], cy[i + k], ex[i + k], ey[i + k])) {
                    if (!alerted) { YR_DEBUG_ALERT("cullAABBs2D: NaN·무한 입력 도형을 뺌"); alerted = true; }
                    mask &= ~(1 << k);
                }
            }
#endif
            if (mask == 0xF) {
                out[count] = i; out[count + 1] = i + 1; out[count + 2] = i + 2; out[count + 3] = i + 3;
                count += 4;
            }
            else if (mask != 0) {
                for (uint32_t k = 0; k < lanes; ++k) {
                    out[count] = i + k;
                    count += uint32_t(mask >> k) & 1u;
                }
            }
        }
        return count;
    }
}
