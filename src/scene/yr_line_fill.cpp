// 선 입력 조화 채우기(SI-H) — 찍기(Shortley–Weller 변 잘림)·CPU 정답. 식·좌표는 yr_line_fill.h 머리말.
// 그래픽스를 넣지 않습니다(단위 시험 tests/unit/linefill 이 GPU 없이 링크).
#include "yr_line_fill.h"

#include "../core/yr_array.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstdint>

namespace yr {
    namespace {
        bool validInput(const LineFillInput& in, const LineFillParams& params) noexcept {
            if (in.width == 0 || in.height == 0 || in.width > 65535u || in.height > 65535u) { return false; }
            if (in.channels == 0 || in.channels > LineFillVertex::MAX_CHANNELS) { return false; }
            if (in.vertexCount > 0 && !in.vertices) { return false; }
            if (in.lineCount > 0 && !in.lines) { return false; }
            if (!(params.endTaper >= 0.0f) || !std::isfinite(params.endTaper)) { return false; }
            for (uint32_t l = 0; l < in.lineCount; ++l) {
                if (uint64_t(in.lines[l].first) + in.lines[l].count > in.vertexCount) { return false; }
            }
            for (uint32_t v = 0; v < in.vertexCount; ++v) {
                const LineFillVertex& p = in.vertices[v];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) { return false; }
                for (uint32_t c = 0; c < in.channels; ++c) { if (!std::isfinite(p.value[c])) { return false; } }
            }
            return true;
        }
    }

    bool lineFillRasterize(const LineFillInput& in, const LineFillParams& params, const LineFillCuts& cuts) noexcept {
        bool ok = validInput(in, params);
        const size_t edgeCount[2] = { ok ? size_t(in.width - 1) * in.height : 0, ok ? size_t(in.width) * (in.height - 1) : 0 };
        for (int k = 0; k < 4 && ok; ++k) {
            if (edgeCount[k / 2] > 0 && (!cuts.distance[k] || !cuts.strength[k] || !cuts.value[k])) { ok = false; }
        }
        if (!ok) {
            YR_DEBUG_ALERT("lineFillRasterize: 입력이 맞지 않음");
            return false;
        }
        const uint32_t W = in.width;
        const uint32_t H = in.height;
        const uint32_t C = in.channels;
        for (int k = 0; k < 4; ++k) {
            for (size_t e = 0; e < edgeCount[k / 2]; ++e) {
                cuts.distance[k][e] = LineFillCuts::NONE;
                cuts.strength[k][e] = 0.0f;
                for (uint32_t c = 0; c < C; ++c) { cuts.value[k][e * C + c] = 0.0f; }
            }
        }

        for (uint32_t l = 0; l < in.lineCount; ++l) {
            const LineFillLine& line = in.lines[l];
            if (line.count < 2) { continue; }
            const uint32_t segments = line.closed ? line.count : line.count - 1;
            // 열린 선의 세기에 쓸 전체 길이(선을 따라).
            double total = 0.0;
            for (uint32_t s = 0; s < segments; ++s) {
                const LineFillVertex& va = in.vertices[line.first + s];
                const LineFillVertex& vb = in.vertices[line.first + (s + 1) % line.count];
                total += std::sqrt((double(vb.x) - va.x) * (double(vb.x) - va.x) + (double(vb.y) - va.y) * (double(vb.y) - va.y));
            }
            double arc = 0.0;
            for (uint32_t s = 0; s < segments; ++s) {
                const LineFillVertex& va = in.vertices[line.first + s];
                const LineFillVertex& vb = in.vertices[line.first + (s + 1) % line.count];
                const double len = std::sqrt((double(vb.x) - va.x) * (double(vb.x) - va.x) + (double(vb.y) - va.y) * (double(vb.y) - va.y));
                // 축 0: 가로 변(고정 y = j + 0.5, 변을 따라 x) → 배열 0·1. 축 1: 세로 변(고정 x = i + 0.5, 변을 따라 y) → 배열 2·3.
                for (int axis = 0; axis < 2; ++axis) {
                    const double aFix = axis == 0 ? double(va.y) : double(va.x);
                    const double bFix = axis == 0 ? double(vb.y) : double(vb.x);
                    const double aMove = axis == 0 ? double(va.x) : double(va.y);
                    const double bMove = axis == 0 ? double(vb.x) : double(vb.y);
                    const uint32_t fixCount = axis == 0 ? H : W;     // 고정 좌표의 픽셀 줄 수
                    const uint32_t moveCount = axis == 0 ? W : H;    // 변을 따라 픽셀 수(변은 moveCount − 1 개)
                    if (bFix == aFix || moveCount < 2) { continue; }   // 평행: 이 축의 변은 자르지 않음
                    const double lo = aFix < bFix ? aFix : bFix;
                    const double hi = aFix < bFix ? bFix : aFix;
                    double first = std::ceil(lo - 0.5);
                    double last = std::floor(hi - 0.5);
                    if (first < 0.0) { first = 0.0; }
                    if (last > double(fixCount) - 1.0) { last = double(fixCount) - 1.0; }
                    for (double f = first; f <= last; f += 1.0) {
                        const double t = (f + 0.5 - aFix) / (bFix - aFix);
                        if (t < 0.0 || t > 1.0) { continue; }
                        const double pos = aMove + t * (bMove - aMove) - 0.5;   // 픽셀 중심이 정수인 좌표
                        const double cell = std::floor(pos);
                        if (cell < 0.0 || cell > double(moveCount) - 2.0) { continue; }
                        const double theta = pos - cell;   // 앞(왼쪽·위) 픽셀에서의 거리
                        double beta = 1.0;
                        if (!line.closed && params.endTaper > 0.0f) {
                            const double sArc = arc + t * len;
                            const double toEnd = sArc < total - sArc ? sArc : total - sArc;
                            beta = toEnd / double(params.endTaper);
                            if (beta > 1.0) { beta = 1.0; }
                            if (beta < 0.0) { beta = 0.0; }
                        }
                        const size_t e = axis == 0 ? size_t(f) * (W - 1) + size_t(cell) : size_t(cell) * W + size_t(f);
                        for (int side = 0; side < 2; ++side) {
                            const int k = axis * 2 + side;
                            const double d = side == 0 ? theta : 1.0 - theta;
                            if (!(d < double(cuts.distance[k][e]))) { continue; }   // 같으면 먼저 온 선분
                            cuts.distance[k][e] = float(d);
                            cuts.strength[k][e] = float(beta);
                            for (uint32_t c = 0; c < C; ++c) {
                                cuts.value[k][e * C + c] = float(double(va.value[c]) + t * (double(vb.value[c]) - double(va.value[c])));
                            }
                        }
                    }
                }
                arc += len;
            }
        }
        return true;
    }

    bool lineFillReference(const LineFillInput& in, const LineFillParams& params, float* out) noexcept {
        if (!validInput(in, params) || !out) {
            YR_DEBUG_ALERT("lineFillReference: 입력·매개변수가 맞지 않음");
            return false;
        }
        const uint32_t W = in.width;
        const uint32_t H = in.height;
        const uint32_t C = in.channels;
        const size_t n = size_t(W) * H;
        const size_t edgeCount[2] = { size_t(W - 1) * H, size_t(W) * (H - 1) };
        Array<float> dist[4];
        Array<float> str[4];
        Array<float> val[4];
        LineFillCuts cuts;
        for (int k = 0; k < 4; ++k) {
            dist[k].resize(edgeCount[k / 2]);
            str[k].resize(edgeCount[k / 2]);
            val[k].resize(edgeCount[k / 2] * C);
            cuts.distance[k] = dist[k].data();
            cuts.strength[k] = str[k].data();
            cuts.value[k] = val[k].data();
        }
        lineFillRasterize(in, params, cuts);

        // 변 결합 c_e, 픽셀 대각 Σ (c_e + β/θ), 우변 Σ β/θ·v(채널마다).
        const double thetaMin = 1e-4;
        Array<double> coupleH;   // 가로 변
        Array<double> coupleV;   // 세로 변
        Array<double> diag;
        Array<double> rhs;
        coupleH.resize(edgeCount[0]);
        coupleV.resize(edgeCount[1]);
        diag.resize(n, 0.0);
        rhs.resize(n * C, 0.0);
        bool any = false;
        for (int axis = 0; axis < 2; ++axis) {
            Array<double>& couple = axis == 0 ? coupleH : coupleV;
            for (size_t e = 0; e < edgeCount[axis]; ++e) {
                // 변의 앞·뒤 픽셀.
                const size_t p = axis == 0 ? (e / (W - 1)) * W + e % (W - 1) : e;
                const size_t q = axis == 0 ? p + 1 : p + W;
                const int k0 = axis * 2;
                const bool cut = dist[k0][e] < LineFillCuts::NONE;
                const double b0 = cut ? double(str[k0][e]) : 0.0;
                const double b1 = cut ? double(str[k0 + 1][e]) : 0.0;
                const double c = 1.0 - (b0 > b1 ? b0 : b1);
                couple[e] = c;
                diag[p] += c;
                diag[q] += c;
                if (!cut) { continue; }
                const double d0 = double(dist[k0][e]) > thetaMin ? double(dist[k0][e]) : thetaMin;
                const double d1 = double(dist[k0 + 1][e]) > thetaMin ? double(dist[k0 + 1][e]) : thetaMin;
                const double g0 = b0 / d0;
                const double g1 = b1 / d1;
                if (g0 > 0.0 || g1 > 0.0) { any = true; }
                diag[p] += g0;
                diag[q] += g1;
                for (uint32_t ch = 0; ch < C; ++ch) {
                    rhs[p * C + ch] += g0 * double(val[k0][e * C + ch]);
                    rhs[q * C + ch] += g1 * double(val[k0 + 1][e * C + ch]);
                }
            }
        }
        // 결합도 경계도 없는 픽셀(둘레 변이 모두 끝 세기 0 인 잘림으로 끊김 — 측도 0)은 defaultValue 에 묶음(식이 0 = 0 이 되지 않게).
        for (size_t p = 0; p < n; ++p) {
            if (diag[p] > 0.0) { continue; }
            diag[p] = 1.0;
            for (uint32_t ch = 0; ch < C; ++ch) { rhs[p * C + ch] = double(params.defaultValue[ch]); }
        }
        if (!any) {
            for (size_t p = 0; p < n; ++p) {
                for (uint32_t c = 0; c < C; ++c) { out[p * C + c] = params.defaultValue[c]; }
            }
            return true;
        }

        Array<double> u;
        Array<double> r;
        Array<double> z;
        Array<double> d;
        Array<double> q;
        Array<double> result;
        u.resize(n);
        r.resize(n);
        z.resize(n);
        d.resize(n);
        q.resize(n);
        result.resize(n * C);
        const double tolerance = 1e-10;
        const uint64_t maxIterations = 200ull * (uint64_t(W) + H) + 1000ull;
        for (uint32_t c = 0; c < C; ++c) {
            // u = 0 에서 시작: r = b.
            double bb = 0.0;
            for (size_t p = 0; p < n; ++p) {
                u[p] = 0.0;
                r[p] = rhs[p * C + c];
                bb += r[p] * r[p];
            }
            if (bb > 0.0) {
                double rz = 0.0;
                for (size_t p = 0; p < n; ++p) {
                    z[p] = r[p] / diag[p];
                    d[p] = z[p];
                    rz += r[p] * z[p];
                }
                bool converged = false;
                for (uint64_t it = 0; it < maxIterations; ++it) {
                    // q = M d, M = 대각 − 변 결합.
                    double dq = 0.0;
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            const size_t p = size_t(y) * W + x;
                            double s = diag[p] * d[p];
                            if (x > 0) { s -= coupleH[size_t(y) * (W - 1) + x - 1] * d[p - 1]; }
                            if (x + 1 < W) { s -= coupleH[size_t(y) * (W - 1) + x] * d[p + 1]; }
                            if (y > 0) { s -= coupleV[p - W] * d[p - W]; }
                            if (y + 1 < H) { s -= coupleV[p] * d[p + W]; }
                            q[p] = s;
                            dq += d[p] * s;
                        }
                    }
                    const double step = rz / dq;
                    double rr = 0.0;
                    for (size_t p = 0; p < n; ++p) {
                        u[p] += step * d[p];
                        r[p] -= step * q[p];
                        rr += r[p] * r[p];
                    }
                    if (rr <= tolerance * tolerance * bb) {
                        converged = true;
                        break;
                    }
                    double rzNext = 0.0;
                    for (size_t p = 0; p < n; ++p) {
                        z[p] = r[p] / diag[p];
                        rzNext += r[p] * z[p];
                    }
                    const double beta = rzNext / rz;
                    rz = rzNext;
                    for (size_t p = 0; p < n; ++p) { d[p] = z[p] + beta * d[p]; }
                }
                if (!converged) {
                    YR_DEBUG_ALERT("lineFillReference: 켤레 기울기가 반복 상한 안에 수렴하지 않음");
                    return false;
                }
            }
            for (size_t p = 0; p < n; ++p) { result[p * C + c] = u[p]; }
        }
        for (size_t i = 0; i < n * C; ++i) { out[i] = float(result[i]); }
        return true;
    }
}
