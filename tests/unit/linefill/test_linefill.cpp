// 선 입력 조화 채우기 찍기·CPU 정답(SI-H1, src/scene/yr_line_fill.cpp 의 lineFillRasterize·lineFillReference) 단위 시험. GPU 없음.
// 본 것: 찍기 — 세로선 손 셈(θ·값·평행 변은 안 자름), 끝 세기(endTaper), 가까운 잘림 고르기·같으면 먼저 온 선, 정수 이동 = 변 이동,
//        그림 밖 선, 길이 0·꼭짓점 하나.
//        정답 — 선 없음 = 기본값, 상수 선 = 상수 판, 닫힌 윤곽 안 선형 장 정확 재현, 벽(바깥 선이 속을 못 바꿈), 최대 원리, 식 잔차(머리말 식을
//        다시 셈), 채널 독립, 정수 이동 동변, 시간 연속(열린 끝·닫힌 윤곽을 ε 옮긴 변화가 ε 와 함께 줄어듦 — endTaper 0 은 끝에서 뜀),
//        거절(출력 그대로). 참고 시간(256²).
#include "../../../src/scene/yr_line_fill.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace yr;

namespace {
    int failures = 0;
    int checks = 0;

    void expect(bool ok, const char* what) {
        ++checks;
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    LineFillVertex vtx(double x, double y, float v0, float v1 = 0.0f) {
        LineFillVertex v;
        v.x = float(x);
        v.y = float(y);
        v.value[0] = v0;
        v.value[1] = v1;
        return v;
    }

    struct Scene {
        std::vector<LineFillVertex> vertices;
        std::vector<LineFillLine> lines;

        void add(const std::vector<LineFillVertex>& vs, bool closed) {
            LineFillLine l;
            l.first = uint32_t(vertices.size());
            l.count = uint32_t(vs.size());
            l.closed = closed;
            for (const LineFillVertex& v : vs) { vertices.push_back(v); }
            lines.push_back(l);
        }
        LineFillInput input(uint32_t W, uint32_t H, uint32_t C) const {
            LineFillInput in;
            in.width = W; in.height = H; in.channels = C;
            in.vertices = vertices.data(); in.vertexCount = uint32_t(vertices.size());
            in.lines = lines.data(); in.lineCount = uint32_t(lines.size());
            return in;
        }
    };

    /// 찍기 결과를 담는 배열 묶음.
    struct CutStore {
        std::vector<float> d[4], s[4], v[4];
        LineFillCuts cuts;
        CutStore(uint32_t W, uint32_t H, uint32_t C) {
            const size_t count[2] = { size_t(W - 1) * H, size_t(W) * (H - 1) };
            for (int k = 0; k < 4; ++k) {
                d[k].assign(count[k / 2], -7.0f);
                s[k].assign(count[k / 2], -7.0f);
                v[k].assign(count[k / 2] * C, -7.0f);
                cuts.distance[k] = d[k].data();
                cuts.strength[k] = s[k].data();
                cuts.value[k] = v[k].data();
            }
        }
    };

    std::vector<LineFillVertex> circle(double cx, double cy, double r, uint32_t n, double (*f)(double, double)) {
        std::vector<LineFillVertex> vs;
        for (uint32_t i = 0; i < n; ++i) {
            const double t = 6.283185307179586 * i / n;
            const double x = cx + r * std::cos(t), y = cy + r * std::sin(t);
            vs.push_back(vtx(x, y, float(f(x, y)), float(0.5 + 0.2 * std::cos(3 * t))));
        }
        return vs;
    }
    double linear(double x, double y) { return 0.02 * x - 0.015 * y + 0.3; }
    double wavy(double x, double y) { return 0.5 + 0.3 * std::sin(0.3 * x) * std::cos(0.2 * y); }

    /// 머리말 식의 잔차 최대(픽셀마다 |Σ c(u_p − u_q) + Σ g(u_p − v)| / Σ(c + g)).
    double residual(const LineFillInput& in, const LineFillParams& prm, const std::vector<float>& u, uint32_t ch) {
        const uint32_t W = in.width, H = in.height, C = in.channels;
        CutStore cs(W, H, C);
        lineFillRasterize(in, prm, cs.cuts);
        std::vector<double> num(size_t(W) * H, 0.0), den(size_t(W) * H, 0.0);
        for (int axis = 0; axis < 2; ++axis) {
            const size_t count = axis == 0 ? size_t(W - 1) * H : size_t(W) * (H - 1);
            for (size_t e = 0; e < count; ++e) {
                const size_t p = axis == 0 ? (e / (W - 1)) * W + e % (W - 1) : e;
                const size_t q = axis == 0 ? p + 1 : p + W;
                const int k = axis * 2;
                const bool cut = cs.d[k][e] < LineFillCuts::NONE;
                const double b0 = cut ? cs.s[k][e] : 0.0, b1 = cut ? cs.s[k + 1][e] : 0.0;
                const double c = 1.0 - (b0 > b1 ? b0 : b1);
                num[p] += c * (double(u[p * C + ch]) - u[q * C + ch]);
                num[q] += c * (double(u[q * C + ch]) - u[p * C + ch]);
                den[p] += c; den[q] += c;
                if (cut) {
                    const double g0 = b0 / (cs.d[k][e] > 1e-4f ? cs.d[k][e] : 1e-4), g1 = b1 / (cs.d[k + 1][e] > 1e-4f ? cs.d[k + 1][e] : 1e-4);
                    num[p] += g0 * (double(u[p * C + ch]) - cs.v[k][e * C + ch]);
                    num[q] += g1 * (double(u[q * C + ch]) - cs.v[k + 1][e * C + ch]);
                    den[p] += g0; den[q] += g1;
                }
            }
        }
        double worst = 0.0;
        for (size_t p = 0; p < num.size(); ++p) {
            const double e = den[p] > 0 ? std::fabs(num[p]) / den[p] : 0.0;
            if (e > worst) { worst = e; }
        }
        return worst;
    }

    double maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
        double m = 0.0;
        for (size_t i = 0; i < a.size(); ++i) { const double e = std::fabs(double(a[i]) - b[i]); if (e > m) { m = e; } }
        return m;
    }
}

int main() {
    // ① 손 셈: 세로선 x = 5.3, y 1.2 → 8.9(열린 선, endTaper 0 → 세기 1), 값 1 → 8.7.
    //    가로 변 (4, j)–(5, j)(j = 1 ~ 8): 왼쪽 거리 0.8, 오른쪽 0.2, 값 = 선형. 세로 변은 평행이라 안 자름, 나머지 가로 변도 없음.
    {
        Scene sc;
        sc.add({ vtx(5.3, 1.2, 1.0f), vtx(5.3, 8.9, 8.7f) }, false);
        const LineFillInput in = sc.input(12, 10, 1);
        LineFillParams prm;
        prm.endTaper = 0.0f;
        CutStore cs(12, 10, 1);
        expect(lineFillRasterize(in, prm, cs.cuts), "세로선 찍기");
        bool ok = true;
        for (uint32_t j = 0; j < 10; ++j) {
            for (uint32_t i = 0; i < 11; ++i) {
                const size_t e = j * 11 + i;
                const bool want = i == 4 && j >= 1 && j <= 8;
                if (!want) {
                    if (cs.d[0][e] != LineFillCuts::NONE || cs.d[1][e] != LineFillCuts::NONE || cs.s[0][e] != 0.0f) { ok = false; }
                    continue;
                }
                const double t = (j + 0.5 - 1.2) / 7.7;
                if (std::fabs(cs.d[0][e] - 0.8) > 1e-5 || std::fabs(cs.d[1][e] - 0.2) > 1e-5 || cs.s[0][e] != 1.0f || cs.s[1][e] != 1.0f) { ok = false; }
                if (std::fabs(cs.v[0][e] - (1.0 + t * 7.7)) > 1e-5 || std::fabs(cs.v[1][e] - (1.0 + t * 7.7)) > 1e-5) { ok = false; }
            }
        }
        for (float d : cs.d[2]) { if (d != LineFillCuts::NONE) { ok = false; } }
        for (float d : cs.d[3]) { if (d != LineFillCuts::NONE) { ok = false; } }
        expect(ok, "세로선 손 셈(가로 변 θ 0.8·0.2·값 선형, 평행 세로 변은 안 자름)");

        // 끝 세기: endTaper 2 → 행 1 은 시작에서 0.3 → 0.15, 행 8 은 끝까지 0.4 → 0.2, 행 2 는 1.3 → 0.65, 가운데는 1.
        prm.endTaper = 2.0f;
        lineFillRasterize(in, prm, cs.cuts);
        expect(std::fabs(cs.s[0][1 * 11 + 4] - 0.15) < 1e-5 && std::fabs(cs.s[1][8 * 11 + 4] - 0.2) < 1e-5
               && std::fabs(cs.s[0][2 * 11 + 4] - 0.65) < 1e-5 && cs.s[0][5 * 11 + 4] == 1.0f, "열린 끝 세기 = 끝까지 길이 / endTaper");
        // 닫힌 선은 끝이 없어 세기 1.
        Scene closed;
        closed.add({ vtx(5.3, 1.2, 1), vtx(5.3, 8.9, 1), vtx(9.1, 8.9, 1) }, true);
        lineFillRasterize(closed.input(12, 10, 1), prm, cs.cuts);
        expect(cs.s[0][1 * 11 + 4] == 1.0f, "닫힌 선 세기 1");
    }

    // ② 가까운 잘림: 세로선 x = 5.1(값 1)·x = 5.4(값 2) 가 같은 변을 자름 → 왼쪽은 0.6(값 1), 오른쪽은 0.1(값 2). 같은 자리면 먼저 온 선.
    {
        Scene sc;
        sc.add({ vtx(5.1, 0.0, 1.0f), vtx(5.1, 10.0, 1.0f) }, false);
        sc.add({ vtx(5.4, 0.0, 2.0f), vtx(5.4, 10.0, 2.0f) }, false);
        sc.add({ vtx(5.1, 0.0, 3.0f), vtx(5.1, 10.0, 3.0f) }, false);   // 첫 선과 같은 자리
        LineFillParams prm;
        prm.endTaper = 0.0f;
        CutStore cs(12, 10, 1);
        lineFillRasterize(sc.input(12, 10, 1), prm, cs.cuts);
        const size_t e = 5 * 11 + 4;
        expect(std::fabs(cs.d[0][e] - 0.6) < 1e-5 && cs.v[0][e] == 1.0f && std::fabs(cs.d[1][e] - 0.1) < 1e-5 && cs.v[1][e] == 2.0f,
               "양쪽이 저마다 가장 가까운 잘림, 같으면 먼저 온 선");
    }

    // ③ 정수 이동 = 변 이동, 그림 밖 선, 길이 0·꼭짓점 하나.
    {
        Scene a, b;
        a.add(circle(20.3, 17.6, 9.4, 37, wavy), true);
        a.add({ vtx(3.2, 30.7, 0.2f), vtx(25.9, 35.1, 0.9f) }, false);
        for (LineFillVertex v : a.vertices) { v.x += 7; v.y += 4; b.vertices.push_back(v); }
        b.lines = a.lines;
        LineFillParams prm;
        CutStore ca(48, 40, 1), cb(48, 40, 1);
        lineFillRasterize(a.input(48, 40, 1), prm, ca.cuts);
        lineFillRasterize(b.input(48, 40, 1), prm, cb.cuts);
        bool ok = true;
        uint32_t cutCount = 0;
        for (int axis = 0; axis < 2; ++axis) {
            const uint32_t ew = axis == 0 ? 47 : 48, eh = axis == 0 ? 40 : 39;
            for (uint32_t y = 0; y + 4 < eh; ++y) {
                for (uint32_t x = 0; x + 7 < ew; ++x) {
                    const size_t e0 = size_t(y) * ew + x, e1 = size_t(y + 4) * ew + x + 7;
                    for (int side = 0; side < 2; ++side) {
                        const int k = axis * 2 + side;
                        if (ca.d[k][e0] < LineFillCuts::NONE) { ++cutCount; }
                        if (std::fabs(ca.d[k][e0] - cb.d[k][e1]) > 1e-5 || std::fabs(ca.s[k][e0] - cb.s[k][e1]) > 1e-5
                            || std::fabs(ca.v[k][e0] - cb.v[k][e1]) > 1e-5) { ok = false; }
                    }
                }
            }
        }
        expect(ok && cutCount > 100, "정수 이동 = 변 이동");
        Scene out;
        out.add({ vtx(-50, -50, 1), vtx(-10, 400, 1) }, false);
        out.add({ vtx(5.5, 5.5, 1), vtx(5.5, 5.5, 1) }, false);
        out.add({ vtx(8.5, 8.5, 1) }, true);
        CutStore co(16, 16, 1);
        lineFillRasterize(out.input(16, 16, 1), prm, co.cuts);
        ok = true;
        for (int k = 0; k < 4; ++k) { for (float d : co.d[k]) { if (d != LineFillCuts::NONE) { ok = false; } } }
        expect(ok, "그림 밖 선·길이 0·꼭짓점 하나는 안 자름");
    }

    // ④ 정답: 선 없음 = 기본값, 상수 선 = 상수 판.
    {
        Scene none;
        LineFillParams prm;
        prm.defaultValue[0] = 0.25f; prm.defaultValue[1] = -2.0f;
        std::vector<float> out(20 * 10 * 2, 9.0f);
        expect(lineFillReference(none.input(20, 10, 2), prm, out.data()), "선 없음 정답");
        bool ok = true;
        for (size_t p = 0; p < 200; ++p) { if (out[p * 2] != 0.25f || out[p * 2 + 1] != -2.0f) { ok = false; } }
        expect(ok, "선 없음 = 기본값");
        Scene k;
        k.add({ vtx(3.3, 4.1, 0.7f), vtx(15.2, 7.9, 0.7f), vtx(9.0, 2.2, 0.7f) }, false);
        std::vector<float> o1(24 * 16);
        LineFillParams p1;
        expect(lineFillReference(k.input(24, 16, 1), p1, o1.data()), "상수 선 정답");
        ok = true;
        for (float v : o1) { if (std::fabs(v - 0.7f) > 1e-6f) { ok = false; } }
        expect(ok, "상수 선(열린 선, 끝 세기 섞임) = 상수 판");
    }

    // ⑤ 닫힌 원 안: 선형 장 정확 재현, 벽, 최대 원리, 잔차, 채널 독립, 정수 이동 동변.
    {
        Scene sc;
        sc.add(circle(40.0, 36.0, 20.0, 64, linear), true);
        sc.add({ vtx(4.0, 66.0, 0.1f, 0.9f), vtx(76.0, 62.0, 0.95f, 0.05f) }, false);
        LineFillParams prm;
        const LineFillInput in = sc.input(80, 72, 2);
        std::vector<float> u(80 * 72 * 2);
        expect(lineFillReference(in, prm, u.data()), "원 + 획 정답");
        double lin = 0.0;
        for (uint32_t y = 0; y < 72; ++y) {
            for (uint32_t x = 0; x < 80; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                // 64 각형 안(원 반지름 20 의 내접 다각형 — 꼭짓점 사이 현은 반지름 19.95 까지 들어옴).
                if (std::hypot(px - 40.0, py - 36.0) > 19.9) { continue; }
                const double e = std::fabs(u[(y * 80 + x) * 2] - linear(px, py));
                if (e > lin) { lin = e; }
            }
        }
        expect(lin < 1e-5, "닫힌 윤곽 안 선형 장 정확 재현(< 1e-5)");
        std::printf("  inside linear max err %.2e\n", lin);
        const double r0 = residual(in, prm, u, 0), r1 = residual(in, prm, u, 1);
        expect(r0 < 1e-5 && r1 < 1e-5, "식 잔차 < 1e-5(채널 둘)");
        std::printf("  residual %.2e %.2e\n", r0, r1);
        float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
        for (const LineFillVertex& v : sc.vertices) {
            for (int c = 0; c < 2; ++c) { if (v.value[c] < lo[c]) { lo[c] = v.value[c]; } if (v.value[c] > hi[c]) { hi[c] = v.value[c]; } }
        }
        bool ok = true;
        for (size_t p = 0; p < 80 * 72; ++p) {
            for (int c = 0; c < 2; ++c) { if (u[p * 2 + c] < lo[c] - 1e-6f || u[p * 2 + c] > hi[c] + 1e-6f) { ok = false; } }
        }
        expect(ok, "최대 원리(결과가 선 값 최소·최대 사이)");
        Scene one = sc;
        for (LineFillVertex& v : one.vertices) { v.value[0] = v.value[1]; }
        std::vector<float> u1(80 * 72);
        lineFillReference(one.input(80, 72, 1), prm, u1.data());
        ok = true;
        for (size_t p = 0; p < 80 * 72; ++p) { if (std::fabs(u1[p] - u[p * 2 + 1]) > 1e-6f) { ok = false; } }
        expect(ok, "채널 독립(채널 1 = 혼자 푼 것)");

        // 벽: 바깥 3 px 에 값 5 인 선.
        Scene wall = sc;
        wall.add({ vtx(63.0, 20.0, 5.0f, 5.0f), vtx(63.0, 52.0, 5.0f, 5.0f) }, false);
        std::vector<float> uw(80 * 72 * 2);
        lineFillReference(wall.input(80, 72, 2), prm, uw.data());
        double leak = 0.0, outsideChange = 0.0;
        for (uint32_t y = 0; y < 72; ++y) {
            for (uint32_t x = 0; x < 80; ++x) {
                const double d = std::hypot(x + 0.5 - 40.0, y + 0.5 - 36.0);
                const double e = std::fabs(uw[(y * 80 + x) * 2] - u[(y * 80 + x) * 2]);
                if (d < 19.9 && e > leak) { leak = e; }
                if (d > 24.0 && e > outsideChange) { outsideChange = e; }
            }
        }
        expect(leak < 1e-6 && outsideChange > 0.1, "벽: 바깥 선이 속을 못 바꿈(< 1e-6), 바깥은 바뀜");
        std::printf("  wall leak %.2e (outside change %.2f)\n", leak, outsideChange);

        // 정수 이동 동변(원만): (5, 3) 옮기고 꼭짓점 값은 그대로.
        Scene c0, c1;
        c0.add(circle(40.0, 36.0, 20.0, 64, wavy), true);
        for (LineFillVertex v : c0.vertices) { v.x += 5; v.y += 3; c1.vertices.push_back(v); }
        c1.lines = c0.lines;
        std::vector<float> a0(80 * 72), a1(80 * 72);
        lineFillReference(c0.input(80, 72, 1), prm, a0.data());
        lineFillReference(c1.input(80, 72, 1), prm, a1.data());
        double eq = 0.0;
        for (uint32_t y = 0; y + 3 < 72; ++y) {
            for (uint32_t x = 0; x + 5 < 80; ++x) {
                if (std::hypot(x + 0.5 - 40.0, y + 0.5 - 36.0) > 19.9) { continue; }
                const double e = std::fabs(a1[(y + 3) * 80 + x + 5] - a0[y * 80 + x]);
                if (e > eq) { eq = e; }
            }
        }
        expect(eq < 1e-5, "정수 이동 동변(윤곽 안 < 1e-5)");
        std::printf("  shift equivariance inside %.2e\n", eq);
    }

    // ⑥ 시간 연속: 꼭짓점을 ε 옮긴 변화 Δ(ε). 연속이면 Δ(1e-4) ≪ Δ(1e-3), 뜀이면 비슷. 뜀 자리(끝이 세로 변 x = 50.5·51.5 을 넘음)를
    //    가운데 두는 구간과 여러 보통 자리에서 봄. endTaper 0 은 끝에서 뜀이 보여야 함(시험이 뜀을 잡는지 확인).
    {
        auto strokeField = [](double endX, float taper, std::vector<float>* u) {
            Scene sc;
            sc.add(circle(40.0, 30.0, 18.0, 48, wavy), true);
            sc.add({ vtx(8.3, 58.2, 1.0f), vtx(endX, 60.7, 0.2f) }, false);
            LineFillParams prm;
            prm.endTaper = taper;
            u->assign(80 * 72, 0.0f);
            lineFillReference(sc.input(80, 72, 1), prm, u->data());
        };
        double worstRatio = 0.0, jumpRatio = 0.0;
        std::vector<float> ua, ub, uc, ud;
        double centers[24];
        int nc = 0;
        centers[nc++] = 50.5; centers[nc++] = 51.5;
        for (int k = 0; k < 22; ++k) { centers[nc++] = 49.13 + 0.137 * k; }
        for (int i = 0; i < nc; ++i) {
            strokeField(centers[i] - 5e-4, 2.0f, &ua); strokeField(centers[i] + 5e-4, 2.0f, &ub);
            strokeField(centers[i] - 5e-5, 2.0f, &uc); strokeField(centers[i] + 5e-5, 2.0f, &ud);
            const double big = maxDiff(ua, ub), small = maxDiff(uc, ud);
            const double ratio = small / (big + 1e-12);
            if (ratio > worstRatio) { worstRatio = ratio; }
            if (i < 2) {
                strokeField(centers[i] - 5e-4, 0.0f, &ua); strokeField(centers[i] + 5e-4, 0.0f, &ub);
                strokeField(centers[i] - 5e-5, 0.0f, &uc); strokeField(centers[i] + 5e-5, 0.0f, &ud);
                const double r0 = maxDiff(uc, ud) / (maxDiff(ua, ub) + 1e-12);
                if (r0 > jumpRatio) { jumpRatio = r0; }
            }
        }
        expect(worstRatio < 0.3, "열린 끝 연속(endTaper 2: Δ(1e-4) / Δ(1e-3) < 0.3)");
        expect(jumpRatio > 0.5, "endTaper 0 은 끝이 변을 넘을 때 뜀(시험이 뜀을 잡음)");
        std::printf("  open end continuity ratio %.3f (taper 0 at crossing %.3f)\n", worstRatio, jumpRatio);

        // 닫힌 윤곽을 세로로 옮김(변에 스치는 자리 포함, 끝이 없어 테이퍼 무관).
        auto circleField = [](double cy, std::vector<float>* u) {
            Scene sc;
            sc.add(circle(40.0, cy, 18.0, 48, wavy), true);
            LineFillParams prm;
            u->assign(80 * 72, 0.0f);
            lineFillReference(sc.input(80, 72, 1), prm, u->data());
        };
        double worstC = 0.0;
        for (int k = 0; k < 24; ++k) {
            const double cy = 30.0 + 0.0437 * k;
            circleField(cy - 5e-4, &ua); circleField(cy + 5e-4, &ub);
            circleField(cy - 5e-5, &uc); circleField(cy + 5e-5, &ud);
            const double ratio = maxDiff(uc, ud) / (maxDiff(ua, ub) + 1e-12);
            if (ratio > worstC) { worstC = ratio; }
        }
        expect(worstC < 0.3, "닫힌 윤곽 이동 연속(Δ(1e-4) / Δ(1e-3) < 0.3)");
        std::printf("  closed contour continuity ratio %.3f\n", worstC);
    }

    // ⑦ 거절: 출력을 건드리지 않음.
    {
        Scene sc;
        sc.add({ vtx(1, 1, 1), vtx(3, 3, 2) }, false);
        std::vector<float> out(16, 42.0f);
        CutStore cs(4, 4, 1);
        auto untouched = [&]() {
            for (float v : out) { if (v != 42.0f) { return false; } }
            for (int k = 0; k < 4; ++k) { for (float v : cs.d[k]) { if (v != -7.0f) { return false; } } }
            return true;
        };
        LineFillParams prm;
        const LineFillInput in = sc.input(4, 4, 1);
        LineFillInput bad = in; bad.width = 0;
        expect(!lineFillReference(bad, prm, out.data()) && !lineFillRasterize(bad, prm, cs.cuts) && untouched(), "폭 0");
        bad = in; bad.height = 70000;
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "한 변 65535 초과");
        bad = in; bad.channels = 0;
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "채널 0");
        bad = in; bad.channels = 5;
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "채널 5");
        bad = in; bad.vertices = nullptr;
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "꼭짓점 널");
        bad = in; bad.lines = nullptr;
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "선 널");
        std::vector<LineFillLine> badLines = sc.lines;
        badLines[0].count = 3;
        bad = in; bad.lines = badLines.data();
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "선이 꼭짓점 범위 밖");
        badLines[0].count = 2; badLines[0].first = 0xFFFFFFFFu;
        expect(!lineFillReference(bad, prm, out.data()) && untouched(), "first + count 넘침");
        Scene nanScene = sc;
        nanScene.vertices[1].x = NAN;
        expect(!lineFillReference(nanScene.input(4, 4, 1), prm, out.data()) && untouched(), "좌표 NaN");
        nanScene = sc;
        nanScene.vertices[0].value[0] = INFINITY;
        expect(!lineFillReference(nanScene.input(4, 4, 1), prm, out.data()) && untouched(), "값 무한");
        LineFillParams bp = prm; bp.endTaper = -1.0f;
        expect(!lineFillReference(in, bp, out.data()) && !lineFillRasterize(in, bp, cs.cuts) && untouched(), "endTaper 음수");
        bp.endTaper = NAN;
        expect(!lineFillReference(in, bp, out.data()) && untouched(), "endTaper NaN");
        bp.endTaper = INFINITY;
        expect(!lineFillReference(in, bp, out.data()) && untouched(), "endTaper 무한");
        expect(!lineFillReference(in, prm, nullptr), "out 널");
        LineFillCuts nullCuts = cs.cuts;
        nullCuts.value[3] = nullptr;
        expect(!lineFillRasterize(in, prm, nullCuts) && untouched(), "찍기 출력 널");
        // 한 변 1: 가로 변이 없어 그쪽 출력은 널이어도 됨.
        LineFillCuts thin;
        std::vector<float> d2(3), s2(3), v2(3);
        thin.distance[2] = d2.data(); thin.strength[2] = s2.data(); thin.value[2] = v2.data();
        thin.distance[3] = d2.data(); thin.strength[3] = s2.data(); thin.value[3] = v2.data();
        expect(lineFillRasterize(sc.input(1, 4, 1), prm, thin), "폭 1: 가로 변 출력 널 허용");
    }

    // ⑧ 참고 시간(검사 아님): 256², 원 + 획 두 채널. ASan 판은 건너뜀.
#if defined(__SANITIZE_ADDRESS__)
    if (false) {
#else
    if (failures == 0) {
#endif
        Scene sc;
        sc.add(circle(128.0, 110.0, 60.0, 180, wavy), true);
        sc.add({ vtx(20.0, 220.0, 0.1f, 0.9f), vtx(236.0, 205.0, 0.95f, 0.05f) }, false);
        std::vector<float> u(256 * 256 * 2);
        LineFillParams prm;
        const auto t0 = std::chrono::steady_clock::now();
        lineFillReference(sc.input(256, 256, 2), prm, u.data());
        const auto t1 = std::chrono::steady_clock::now();
        std::printf("  time 256^2 2ch: %.1f ms\n", std::chrono::duration<double, std::milli>(t1 - t0).count());
    }

    if (failures) { std::printf("linefill: %d failure(s) / %d checks\n", failures, checks); return 1; }
    std::printf("linefill: all %d checks passed\n", checks);
    return 0;
}
