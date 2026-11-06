#include "yr_occlusion.h"
#include "../math/yr_simd_ops.h"
#include "../core/yr_log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>

// 판끼리 비트 동일: 컴파일러가 a * b + c 를 FMA 로 합치지 않게 합니다(ARM64 clang 의 기본은 식 안에서 합침).
#if defined(__clang__)
#   pragma clang fp contract(off)
#elif defined(_MSC_VER)
#   pragma fp_contract(off)
#endif

namespace yr {

    namespace {

        constexpr float EPS = std::numeric_limits<float>::epsilon();

        /// 픽셀 공간(x, y 연속 좌표)의 일차식 a + b·x + c·y.
        struct Affine { double a, b, c; };

        /// 볼록 가리개(상자·사각형) 하나의 준비와 그리기. 평면을 클립 공간 q = M⁻ᵀπ 로 옮기면, 앞(q2 > 0)·뒤(q2 < 0) 평면은
        /// 화면에서 깊이가 일차식 d = −(q0·u + q1·v + q3) / q2 인 면이 됩니다(깊이는 시선을 따라 멀어질수록 줄어듦).
        /// 시선이 볼록체를 지나면 들어가는 깊이 = 앞 평면 깊이의 최소, 나가는 깊이 = 뒤 평면 깊이의 최대이고, 들어감 ≥ 나감이 지남입니다.
        /// q2 가 거의 0 인 평면(카메라가 그 평면 가까이, 직교 투영의 옆면)은 화면의 가장자리 제약 −lin − |q2| ≥ 0 으로 바꿉니다.
        /// 그 여유 |q2| 덕분에 제약을 지키는 곳에서 그 평면의 깊이는 앞이면 1 이상·뒤면 −1 이하라 빼도 결과가 같습니다.
        /// 픽셀 넓이 전체 기준: 최소 = 중심 값 − h(h = (|b| + |c|) / 2). 일차식의 최소들의 최소는 정확하고, 오목한 식(앞 깊이의 최소 −
        /// 뒤 깊이의 최대)의 넓이 최소는 앞·뒤 쌍마다의 차의 최소입니다. near 면은 상한 min(앞 깊이 중심 + h) ≤ 1 로 봅니다.
        class ConvexOccluder {
        public:
            ConvexOccluder(const double* mInv, uint32_t w, uint32_t h) : mInv(mInv), width(double(w)), height(double(h)) {}

            /// 겉면 평면 π(바깥이 양수: π·(x, 1) > 0)를 더합니다.
            void addPlane(const double* pi) {
                double q[4];
                if (!toClip(pi, q)) { bad = true; return; }
                const double beta = 2.0 * q[0] / width, gamma = -2.0 * q[1] / height, alpha = q[3] - q[0] + q[1];
                const double slope = std::fabs(beta) + std::fabs(gamma);
                if (std::fabs(q[2]) <= 1e-3 * slope) {
                    if (slope == 0.0) { bad = true; return; }
                    edges[edgeCount++] = { -alpha - std::fabs(q[2]), -beta, -gamma };
                    return;
                }
                const Affine d = { -alpha / q[2], -beta / q[2], -gamma / q[2] };
                if (q[2] > 0.0) { fronts[frontCount++] = d; }
                else { backs[backCount++] = d; }
            }

            /// 사각형의 면(양쪽). 깊이는 이 면 하나이고, 옆 평면은 addPlane 으로 줍니다.
            void setSurface(const double* pi) {
                double q[4];
                if (!toClip(pi, q)) { bad = true; return; }
                const double beta = 2.0 * q[0] / width, gamma = -2.0 * q[1] / height, alpha = q[3] - q[0] + q[1];
                if (std::fabs(q[2]) <= 1e-3 * (std::fabs(beta) + std::fabs(gamma))) { bad = true; return; }   // 면이 시선과 나란함
                surface = { -alpha / q[2], -beta / q[2], -gamma / q[2] };
                hasSurface = true;
            }

            bool isBad() const { return bad; }
            bool hasFront() const { return frontCount != 0; }

            /// 픽셀 [x0, x1) × [y0, y1) 안을 그립니다.
            uint32_t draw(float* depth, uint32_t stride, uint32_t w, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1) const {
                if (x0 >= x1 || y0 >= y1) { return 0; }
                const uint32_t ia = x0 & ~3u;
                const double bw = double(x1 - ia), bh = double(y1 - y0);
                // 식 목록: 깊이(사각형은 면 하나, 상자는 앞 평면들)와 ≥ 0 이어야 하는 제약(앞−뒤 쌍, 가장자리).
                Affine depthF[6], constraintF[16];
                uint32_t depthCount = 0, constraintCount = 0;
                if (hasSurface) {
                    depthF[depthCount++] = surface;
                    for (uint32_t i = 0; i < frontCount; ++i) { constraintF[constraintCount++] = { fronts[i].a - surface.a, fronts[i].b - surface.b, fronts[i].c - surface.c }; }
                    for (uint32_t j = 0; j < backCount; ++j) { constraintF[constraintCount++] = { surface.a - backs[j].a, surface.b - backs[j].b, surface.c - backs[j].c }; }
                }
                else {
                    for (uint32_t i = 0; i < frontCount; ++i) {
                        depthF[depthCount++] = fronts[i];
                        for (uint32_t j = 0; j < backCount; ++j) { constraintF[constraintCount++] = { fronts[i].a - backs[j].a, fronts[i].b - backs[j].b, fronts[i].c - backs[j].c }; }
                    }
                }
                for (uint32_t k = 0; k < edgeCount; ++k) { constraintF[constraintCount++] = edges[k]; }
                if (depthCount == 0) { return 0; }

                // 원점을 (ia, y0) 로 옮긴 float 계수. 평가는 픽셀 중심 (ia + i + 0.5, y0 + j + 0.5) 이고, 여유는 귀퉁이 h + 반올림 32ε × 크기.
                // 깊이는 하한(− 여유)과 상한(+ 여유), 제약은 하한만 씁니다.
                alignas(16) float depthB[6][4], constraintB[16][4];
                float lowA[6], highA[6], depthC[6], constraintA[16], constraintC[16];
                for (uint32_t k = 0; k < depthCount + constraintCount; ++k) {
                    const Affine& f = k < depthCount ? depthF[k] : constraintF[k - depthCount];
                    const double a = f.a + f.b * double(ia) + f.c * double(y0);
                    const double margin = 0.5 * (std::fabs(f.b) + std::fabs(f.c)) + 32.0 * EPS * (std::fabs(a) + std::fabs(f.b) * bw + std::fabs(f.c) * bh);
                    if (k < depthCount) {
                        lowA[k] = float(a - margin);
                        highA[k] = float(a + margin);
                        simd::set4(depthB[k], float(f.b));
                        depthC[k] = float(f.c);
                    }
                    else {
                        const uint32_t j = k - depthCount;
                        constraintA[j] = float(a - margin);
                        simd::set4(constraintB[j], float(f.b));
                        constraintC[j] = float(f.c);
                    }
                }

                alignas(16) const float zero[4] = { 0, 0, 0, 0 };
                alignas(16) const float one[4] = { 1, 1, 1, 1 };
                uint32_t written = 0;
                for (uint32_t y = y0; y < y1; ++y) {
                    const float py = float(y - y0) + 0.5f;
                    float lowR[6], highR[6], conR[16];
                    for (uint32_t k = 0; k < depthCount; ++k) {
                        const float t = depthC[k] * py;
                        lowR[k] = lowA[k] + t;
                        highR[k] = highA[k] + t;
                    }
                    for (uint32_t k = 0; k < constraintCount; ++k) { conR[k] = constraintA[k] + constraintC[k] * py; }
                    float* row = depth + size_t(y) * stride;
                    for (uint32_t x = ia; x < x1; x += 4) {
                        alignas(16) float px[4], t[4], lo[4], hi[4], v[4], low[4], high[4], con[4];
                        const float base = float(x - ia) + 0.5f;
                        simd::set4(px, base, base + 1.0f, base + 2.0f, base + 3.0f);
                        for (uint32_t k = 0; k < depthCount; ++k) {
                            simd::mul4(t, depthB[k], px);
                            simd::add4(lo, t, lowR[k]);
                            simd::add4(hi, t, highR[k]);
                            if (k == 0) { simd::add4(low, lo, 0.0f); simd::add4(high, hi, 0.0f); }
                            else { simd::min4(low, low, lo); simd::min4(high, high, hi); }
                        }
                        int mask = simd::lessEqualMask4(high, one) & ~simd::lessEqualMask4(low, zero) & 0xF;
                        if (x + 4 > w) { mask &= (1 << (w - x)) - 1; }
                        if (mask == 0) { continue; }
                        if (constraintCount != 0) {
                            for (uint32_t k = 0; k < constraintCount; ++k) {
                                simd::mul4(t, constraintB[k], px);
                                simd::add4(v, t, conR[k]);
                                if (k == 0) { simd::add4(con, v, 0.0f); }
                                else { simd::min4(con, con, v); }
                            }
                            mask &= simd::lessEqualMask4(zero, con);
                            if (mask == 0) { continue; }
                        }
                        float* p = row + x;
                        if (mask == 0xF) {
                            simd::max4(p, p, low);
                            written += 4;
                        }
                        else {
                            for (int l = 0; l < 4; ++l) {
                                if ((mask >> l) & 1) {
                                    p[l] = p[l] < low[l] ? low[l] : p[l];
                                    ++written;
                                }
                            }
                        }
                    }
                }
                return written;
            }

        private:
            /// q = M⁻ᵀπ 를 길이 1 로(양수 배는 부호를 바꾸지 않음). 0 이거나 유한하지 않으면 false.
            bool toClip(const double* pi, double* q) const {
                double len = 0.0;
                for (int i = 0; i < 4; ++i) {
                    q[i] = mInv[i * 4 + 0] * pi[0] + mInv[i * 4 + 1] * pi[1] + mInv[i * 4 + 2] * pi[2] + mInv[i * 4 + 3] * pi[3];
                    len += q[i] * q[i];
                }
                if (!(len > 0.0) || !std::isfinite(len)) { return false; }
                const double s = 1.0 / std::sqrt(len);
                for (int i = 0; i < 4; ++i) { q[i] *= s; }
                return true;
            }

            const double* mInv;
            double width, height;
            Affine fronts[6], backs[6], edges[6], surface{};
            uint32_t frontCount = 0, backCount = 0, edgeCount = 0;
            bool hasSurface = false, bad = false;
        };
    }

    OcclusionBuffer::~OcclusionBuffer() {
        if (depth) { ::operator delete(depth, std::align_val_t{ 16 }); }
        if (corners) { ::operator delete(corners, std::align_val_t{ 16 }); }
    }

    bool OcclusionBuffer::resize(uint32_t width_, uint32_t height_) {
        if (width_ == 0 || height_ == 0 || width_ > MAX_SIZE || height_ > MAX_SIZE) {
            YR_DEBUG_ALERT("OcclusionBuffer::resize: 크기가 0 이거나 상한을 넘음", width_, height_);
            return false;
        }
        const uint32_t s = (width_ + 3) & ~3u;
        if (s != stride || height_ != h) {
            if (depth) { ::operator delete(depth, std::align_val_t{ 16 }); }
            if (corners) { ::operator delete(corners, std::align_val_t{ 16 }); }
            // 끝에 4 칸: 마지막 행의 4 칸 묶음 읽기가 넘치지 않게.
            depth = static_cast<float*>(::operator new(sizeof(float) * (size_t(s) * height_ + 4), std::align_val_t{ 16 }));
            corners = static_cast<float*>(::operator new(sizeof(float) * 2 * (size_t(s) + 8), std::align_val_t{ 16 }));
        }
        w = width_;
        h = height_;
        stride = s;
        clear();
        return true;
    }

    void OcclusionBuffer::clear() {
        if (depth) { std::memset(depth, 0, sizeof(float) * (size_t(stride) * h + 4)); }
    }

    bool OcclusionBuffer::setViewProj(const cmat4& viewProj) {
        ready = false;
        double a[4][8];
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                const float v = viewProj.entry[c * 4 + r];
                if (!std::isfinite(v)) { YR_DEBUG_ALERT("OcclusionBuffer::setViewProj: NaN·무한"); return false; }
                a[r][c] = double(v);
                a[r][4 + c] = r == c ? 1.0 : 0.0;
            }
        }
        // 부분 피벗 가우스–조르당(double).
        double scale = 0.0;
        for (int r = 0; r < 4; ++r) { for (int c = 0; c < 4; ++c) { scale = std::max(scale, std::fabs(a[r][c])); } }
        for (int c = 0; c < 4; ++c) {
            int p = c;
            for (int r = c + 1; r < 4; ++r) { if (std::fabs(a[r][c]) > std::fabs(a[p][c])) { p = r; } }
            if (!(std::fabs(a[p][c]) > 1e-12 * scale)) { YR_DEBUG_ALERT("OcclusionBuffer::setViewProj: 역행렬이 없음"); return false; }
            if (p != c) { for (int k = 0; k < 8; ++k) { std::swap(a[p][k], a[c][k]); } }
            const double inv = 1.0 / a[c][c];
            for (int k = 0; k < 8; ++k) { a[c][k] *= inv; }
            for (int r = 0; r < 4; ++r) {
                if (r == c) { continue; }
                const double f = a[r][c];
                if (f == 0.0) { continue; }
                for (int k = 0; k < 8; ++k) { a[r][k] -= f * a[c][k]; }
            }
        }
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                mInv[c * 4 + r] = a[r][4 + c];
                m[c * 4 + r] = viewProj.entry[c * 4 + r];
            }
        }
        ready = true;
        clear();
        return true;
    }

    uint32_t OcclusionBuffer::drawBox(const vec4& center, const vec4& axisX, const vec4& axisY, const vec4& axisZ) {
        if (!ready || !depth) { return 0; }
#ifndef NDEBUG
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(center.entry[i]) || !std::isfinite(axisX.entry[i]) || !std::isfinite(axisY.entry[i]) || !std::isfinite(axisZ.entry[i])) {
                YR_DEBUG_ALERT("OcclusionBuffer::drawBox: NaN·무한");
                return 0;
            }
        }
#endif
        const double c[3] = { center.x, center.y, center.z };
        const double ax[3][3] = { { axisX.x, axisX.y, axisX.z }, { axisY.x, axisY.y, axisY.z }, { axisZ.x, axisZ.y, axisZ.z } };
        const double lenProduct = std::sqrt((ax[0][0] * ax[0][0] + ax[0][1] * ax[0][1] + ax[0][2] * ax[0][2]) *
                                            (ax[1][0] * ax[1][0] + ax[1][1] * ax[1][1] + ax[1][2] * ax[1][2]) *
                                            (ax[2][0] * ax[2][0] + ax[2][1] * ax[2][1] + ax[2][2] * ax[2][2]));
        ConvexOccluder conv(mInv, w, h);
        for (int k = 0; k < 3; ++k) {
            const double* a1 = ax[(k + 1) % 3];
            const double* a2 = ax[(k + 2) % 3];
            double n[3] = { a1[1] * a2[2] - a1[2] * a2[1], a1[2] * a2[0] - a1[0] * a2[2], a1[0] * a2[1] - a1[1] * a2[0] };
            double det = n[0] * ax[k][0] + n[1] * ax[k][1] + n[2] * ax[k][2];
            if (!(std::fabs(det) > 1e-6 * lenProduct)) { return 0; }   // 축이 일차 종속
            if (det < 0.0) { n[0] = -n[0]; n[1] = -n[1]; n[2] = -n[2]; det = -det; }
            const double nc = n[0] * c[0] + n[1] * c[1] + n[2] * c[2];
            const double plus[4] = { n[0], n[1], n[2], -(nc + det) };
            const double minus[4] = { -n[0], -n[1], -n[2], nc - det };
            conv.addPlane(plus);
            conv.addPlane(minus);
        }
        if (conv.isBad() || !conv.hasFront()) { return 0; }   // 카메라가 안에 있으면 앞면이 없음

        // 화면 범위: 모서리가 다 카메라 앞이면 투영의 감싸는 사각형, 아니면 버퍼 전체.
        uint32_t x0 = 0, x1 = w, y0 = 0, y1 = h;
        double minX = std::numeric_limits<double>::max(), maxX = -minX, minY = minX, maxY = -minX;
        bool front = true;
        for (int k = 0; k < 8 && front; ++k) {
            const double sx = (k & 1) ? 1.0 : -1.0, sy = (k & 2) ? 1.0 : -1.0, sz = (k & 4) ? 1.0 : -1.0;
            double p[3];
            for (int i = 0; i < 3; ++i) { p[i] = c[i] + sx * ax[0][i] + sy * ax[1][i] + sz * ax[2][i]; }
            double clip[4];
            for (int r = 0; r < 4; ++r) { clip[r] = double(m[r]) * p[0] + double(m[4 + r]) * p[1] + double(m[8 + r]) * p[2] + double(m[12 + r]); }
            if (!(clip[3] > 0.0)) { front = false; break; }
            const double px = (clip[0] / clip[3] + 1.0) * 0.5 * double(w), py = (1.0 - clip[1] / clip[3]) * 0.5 * double(h);
            minX = std::min(minX, px); maxX = std::max(maxX, px); minY = std::min(minY, py); maxY = std::max(maxY, py);
        }
        if (front) {
            x0 = uint32_t(std::clamp(std::floor(minX) - 1.0, 0.0, double(w)));
            x1 = uint32_t(std::clamp(std::ceil(maxX) + 1.0, 0.0, double(w)));
            y0 = uint32_t(std::clamp(std::floor(minY) - 1.0, 0.0, double(h)));
            y1 = uint32_t(std::clamp(std::ceil(maxY) + 1.0, 0.0, double(h)));
        }
        return conv.draw(depth, stride, w, x0, x1, y0, y1);
    }

    uint32_t OcclusionBuffer::drawQuad(const vec4& center, const vec4& axisX, const vec4& axisY) {
        if (!ready || !depth) { return 0; }
#ifndef NDEBUG
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(center.entry[i]) || !std::isfinite(axisX.entry[i]) || !std::isfinite(axisY.entry[i])) {
                YR_DEBUG_ALERT("OcclusionBuffer::drawQuad: NaN·무한");
                return 0;
            }
        }
#endif
        const double c[3] = { center.x, center.y, center.z };
        const double ax[2][3] = { { axisX.x, axisX.y, axisX.z }, { axisY.x, axisY.y, axisY.z } };
        const double n[3] = { ax[0][1] * ax[1][2] - ax[0][2] * ax[1][1], ax[0][2] * ax[1][0] - ax[0][0] * ax[1][2], ax[0][0] * ax[1][1] - ax[0][1] * ax[1][0] };
        const double nn = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
        const double l0 = ax[0][0] * ax[0][0] + ax[0][1] * ax[0][1] + ax[0][2] * ax[0][2];
        const double l1 = ax[1][0] * ax[1][0] + ax[1][1] * ax[1][1] + ax[1][2] * ax[1][2];
        if (!(nn > 1e-12 * l0 * l1)) { return 0; }   // 축이 나란하거나 0
        ConvexOccluder conv(mInv, w, h);
        const double surface[4] = { n[0], n[1], n[2], -(n[0] * c[0] + n[1] * c[1] + n[2] * c[2]) };
        conv.setSurface(surface);
        for (int k = 0; k < 2; ++k) {
            // 옆 평면: 모서리(축 a_k 끝)를 지나고 면의 법선을 품음. 법선 m = a_other × n 을 a_k 쪽으로.
            const double* o = ax[1 - k];
            double mv[3] = { o[1] * n[2] - o[2] * n[1], o[2] * n[0] - o[0] * n[2], o[0] * n[1] - o[1] * n[0] };
            double d = mv[0] * ax[k][0] + mv[1] * ax[k][1] + mv[2] * ax[k][2];
            if (d < 0.0) { mv[0] = -mv[0]; mv[1] = -mv[1]; mv[2] = -mv[2]; d = -d; }
            const double mc = mv[0] * c[0] + mv[1] * c[1] + mv[2] * c[2];
            const double plus[4] = { mv[0], mv[1], mv[2], -(mc + d) };
            const double minus[4] = { -mv[0], -mv[1], -mv[2], mc - d };
            conv.addPlane(plus);
            conv.addPlane(minus);
        }
        if (conv.isBad()) { return 0; }

        uint32_t x0 = 0, x1 = w, y0 = 0, y1 = h;
        double minX = std::numeric_limits<double>::max(), maxX = -minX, minY = minX, maxY = -minX;
        bool front = true;
        for (int k = 0; k < 4 && front; ++k) {
            const double sx = (k & 1) ? 1.0 : -1.0, sy = (k & 2) ? 1.0 : -1.0;
            double p[3];
            for (int i = 0; i < 3; ++i) { p[i] = c[i] + sx * ax[0][i] + sy * ax[1][i]; }
            double clip[4];
            for (int r = 0; r < 4; ++r) { clip[r] = double(m[r]) * p[0] + double(m[4 + r]) * p[1] + double(m[8 + r]) * p[2] + double(m[12 + r]); }
            if (!(clip[3] > 0.0)) { front = false; break; }
            const double px = (clip[0] / clip[3] + 1.0) * 0.5 * double(w), py = (1.0 - clip[1] / clip[3]) * 0.5 * double(h);
            minX = std::min(minX, px); maxX = std::max(maxX, px); minY = std::min(minY, py); maxY = std::max(maxY, py);
        }
        if (front) {
            x0 = uint32_t(std::clamp(std::floor(minX) - 1.0, 0.0, double(w)));
            x1 = uint32_t(std::clamp(std::ceil(maxX) + 1.0, 0.0, double(w)));
            y0 = uint32_t(std::clamp(std::floor(minY) - 1.0, 0.0, double(h)));
            y1 = uint32_t(std::clamp(std::ceil(maxY) + 1.0, 0.0, double(h)));
        }
        return conv.draw(depth, stride, w, x0, x1, y0, y1);
    }

    uint32_t OcclusionBuffer::drawSphere(const vec4& center, float radius) {
        if (!ready || !depth) { return 0; }
#ifndef NDEBUG
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) || !std::isfinite(radius)) {
            YR_DEBUG_ALERT("OcclusionBuffer::drawSphere: NaN·무한");
            return 0;
        }
#endif
        if (!(radius > 0.0f)) { return 0; }
        const double c[3] = { center.x, center.y, center.z }, r = radius, r2 = r * r;

        // 깊이: 등깊이 면 (행 2 − k·행 3)·X = 0 이 구에 접하는 k 둘. 구 위의 깊이는 [kmin, kmax] 이고 kmin 을 씁니다.
        const double n2[3] = { m[2], m[6], m[10] }, n3[3] = { m[3], m[7], m[11] };
        const double a = n2[0] * c[0] + n2[1] * c[1] + n2[2] * c[2] + double(m[14]);
        const double b = n3[0] * c[0] + n3[1] * c[1] + n3[2] * c[2] + double(m[15]);
        const double n22 = n2[0] * n2[0] + n2[1] * n2[1] + n2[2] * n2[2], n33 = n3[0] * n3[0] + n3[1] * n3[1] + n3[2] * n3[2];
        const double n23 = n2[0] * n3[0] + n2[1] * n3[1] + n2[2] * n3[2];
        if (!(b > r * std::sqrt(n33) * (1.0 + 1e-9))) { return 0; }   // 카메라 면에 걸침(w ≤ 0 인 점이 있음)
        const double qa = b * b - r2 * n33, qb = a * b - r2 * n23, qc = a * a - r2 * n22;
        const double disc = std::max(qb * qb - qa * qc, 0.0), s = std::sqrt(disc);
        const double kmax = (qb + s) / qa, kmin = (qb - s) / qa;
        if (!(kmax < 1.0) || !(kmin > 0.0)) { return 0; }   // near 면 앞으로 들어오거나 far 너머로 나감
        const float depthValue = float(kmin * (1.0 - 1e-6));

        // 덮임: 화면 점 (u, v) 의 시선 X(z) = Minv·(u, v, z, 1) = E0 + u·E1 + v·E2 + z·P1 이 구와 만나는가 — 구의 이차 형식 σ 로
        // σ(P0, P0)·σ(P1, P1) − σ(P0, P1)² ≤ 0. (u, v) 의 이차식을 픽셀 공간으로 옮겨 타원 (x − x0)ᵀK(x − x0) ≤ 1 로 둡니다.
        //    σ(X, Y) = (X.xyz − X.w·c)·(Y.xyz − Y.w·c) − r²·X.w·Y.w. 벡터 0~2 는 E0(Minv 열 3)·E1(열 0)·E2(열 1), 3 은 P1(열 2).
        double D[4][4];
        const int column[4] = { 3, 0, 1, 2 };
        for (int i = 0; i < 4; ++i) {
            const double* X = mInv + column[i] * 4;
            D[i][0] = X[0] - X[3] * c[0];
            D[i][1] = X[1] - X[3] * c[1];
            D[i][2] = X[2] - X[3] * c[2];
            D[i][3] = X[3];
        }
        double sg[4][4];
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) { sg[i][j] = D[i][0] * D[j][0] + D[i][1] * D[j][1] + D[i][2] * D[j][2] - r2 * D[i][3] * D[j][3]; }
        }
        double g[3][3];
        for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) { g[i][j] = sg[3][3] * sg[i][j] - sg[i][3] * sg[j][3]; } }
        // t = (1, u, v) = T·(1, x, y): u = −1 + 2x / 너비, v = 1 − 2y / 높이.
        const double T[3][3] = { { 1.0, 0.0, 0.0 }, { -1.0, 2.0 / double(w), 0.0 }, { 1.0, 0.0, -2.0 / double(h) } };
        double gp[3][3];
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                double acc = 0.0;
                for (int k = 0; k < 3; ++k) { for (int l = 0; l < 3; ++l) { acc += T[k][i] * g[k][l] * T[l][j]; } }
                gp[i][j] = acc;
            }
        }
        const double A11 = gp[1][1], A12 = 0.5 * (gp[1][2] + gp[2][1]), A22 = gp[2][2];
        const double detA = A11 * A22 - A12 * A12;
        if (!(A11 > 0.0) || !(detA > 0.0)) { return 0; }
        const double b1 = 0.5 * (gp[0][1] + gp[1][0]), b2 = 0.5 * (gp[0][2] + gp[2][0]);
        const double cx = -(A22 * b1 - A12 * b2) / detA, cy = -(A11 * b2 - A12 * b1) / detA;
        const double qmin = gp[0][0] + b1 * cx + b2 * cy;
        if (!(qmin < 0.0)) { return 0; }
        const double kxx = A11 / -qmin, kxy = A12 / -qmin, kyy = A22 / -qmin, detK = kxx * kyy - kxy * kxy;
        if (!(detK > 0.0) || !std::isfinite(detK)) { return 0; }
        const double hx = std::sqrt(kyy / detK), hy = std::sqrt(kxx / detK);
        const uint32_t x0 = uint32_t(std::clamp(std::floor(cx - hx) - 1.0, 0.0, double(w)));
        const uint32_t x1 = uint32_t(std::clamp(std::ceil(cx + hx) + 1.0, 0.0, double(w)));
        const uint32_t y0 = uint32_t(std::clamp(std::floor(cy - hy) - 1.0, 0.0, double(h)));
        const uint32_t y1 = uint32_t(std::clamp(std::ceil(cy + hy) + 1.0, 0.0, double(h)));
        if (x0 >= x1 || y0 >= y1) { return 0; }

        // 픽셀은 네 귀퉁이가 다 안일 때 덮임(타원 안은 볼록). 귀퉁이 행 둘을 번갈아 씁니다. 원점은 (ia, y0).
        const uint32_t ia = x0 & ~3u;
        const uint32_t groups = (x1 - ia + 3) / 4;
        const float fx = float(cx - double(ia)), fy = float(cy - double(y0));
        const float fxx = float(kxx), fxy2 = float(2.0 * kxy), fyy = float(kyy);
        const double tr = kxx + kyy, lmax = 0.5 * (tr + std::sqrt(std::max(tr * tr - 4.0 * detK, 0.0)));
        const double posErr = 2.0 * double(EPS) * (double(x1 - ia) + double(y1 - y0) + 2.0);
        alignas(16) float thr[4];
        simd::set4(thr, float(1.0 - 64.0 * double(EPS) - 4.0 * std::sqrt(lmax) * posErr));
        float* top = corners;
        float* bottom = corners + stride + 8;
        uint32_t written = 0;
        alignas(16) float dv[4];
        simd::set4(dv, depthValue);
        // 귀퉁이 행 row 를 bottom 에 계산하고, row > y0 이면 픽셀 행 row − 1 (top = 귀퉁이 행 row − 1)을 그립니다.
        for (uint32_t cornerY = y0; cornerY <= y1; ++cornerY) {
            const float dy = float(cornerY - y0) - fy;
            const float tail = (fyy * dy) * dy;
            const float cross = fxy2 * dy;
            for (uint32_t k = 0; k <= groups; ++k) {
                alignas(16) float dx[4], t[4], u[4];
                const float base = float(k * 4) - fx;
                simd::set4(dx, base, base + 1.0f, base + 2.0f, base + 3.0f);
                simd::mul4(t, dx, fxx);
                simd::mul4(t, t, dx);
                simd::mul4(u, dx, cross);
                simd::add4(t, t, u);
                simd::add4(bottom + k * 4, t, tail);
            }
            if (cornerY == y0) { std::swap(top, bottom); continue; }
            const uint32_t y = cornerY - 1;
            float* row = depth + size_t(y) * stride;
            for (uint32_t k = 0; k < groups; ++k) {
                const uint32_t x = ia + k * 4;
                alignas(16) float q[4], t[4];
                simd::loadu4(t, top + k * 4 + 1);
                simd::max4(q, top + k * 4, t);
                simd::loadu4(t, bottom + k * 4 + 1);
                simd::max4(q, q, t);
                simd::max4(q, q, bottom + k * 4);
                int mask = simd::lessEqualMask4(q, thr);
                if (x + 4 > w) { mask &= (1 << (w - x)) - 1; }
                if (mask == 0) { continue; }
                float* p = row + x;
                if (mask == 0xF) {
                    simd::max4(p, p, dv);
                    written += 4;
                }
                else {
                    for (int l = 0; l < 4; ++l) {
                        if ((mask >> l) & 1) {
                            p[l] = p[l] < depthValue ? depthValue : p[l];
                            ++written;
                        }
                    }
                }
            }
            std::swap(top, bottom);
        }
        return written;
    }

    bool OcclusionBuffer::testAABB(const vec4& center, const vec4& extent) const {
        if (!ready || !depth) { return true; }
#ifndef NDEBUG
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
            !std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z)) {
            YR_DEBUG_ALERT("OcclusionBuffer::testAABB: NaN·무한");
            return true;
        }
#endif
        // 모서리 8 개를 4 개씩 두 묶음으로 클립 공간에. 칸 순서 (−x −y), (+x −y), (−x +y), (+x +y).
        alignas(16) float X[4], Y[4], cw[4][4], t[4], wm[4], lo[3][4], hi[3][4];
        simd::set4(X, center.x - extent.x, center.x + extent.x, center.x - extent.x, center.x + extent.x);
        simd::set4(Y, center.y - extent.y, center.y - extent.y, center.y + extent.y, center.y + extent.y);
        for (int g = 0; g < 2; ++g) {
            const float Z = g == 0 ? center.z - extent.z : center.z + extent.z;
            for (int r = 0; r < 4; ++r) {
                const float zr = m[8 + r] * Z;
                simd::mul4(cw[r], X, m[r]);
                simd::mul4(t, Y, m[4 + r]);
                simd::add4(cw[r], cw[r], t);
                simd::add4(cw[r], cw[r], zr + m[12 + r]);
            }
            if (g == 0) { simd::add4(wm, cw[3], 0.0f); }
            else { simd::min4(wm, wm, cw[3]); }
            alignas(16) float rat[4];
            for (int r = 0; r < 3; ++r) {
                simd::div4(rat, cw[r], cw[3]);
                if (g == 0) { simd::add4(lo[r], rat, 0.0f); simd::add4(hi[r], rat, 0.0f); }
                else { simd::min4(lo[r], lo[r], rat); simd::max4(hi[r], hi[r], rat); }
            }
        }
        // 크기 상한(오차 여유용): |좌표| ≤ |중심| + 반 크기.
        const float ab[3] = { std::fabs(center.x) + extent.x, std::fabs(center.y) + extent.y, std::fabs(center.z) + extent.z };
        float A[4];
        for (int r = 0; r < 4; ++r) { A[r] = std::fabs(m[r]) * ab[0] + std::fabs(m[4 + r]) * ab[1] + std::fabs(m[8 + r]) * ab[2] + std::fabs(m[12 + r]); }
        const float wmin = std::min(std::min(wm[0], wm[1]), std::min(wm[2], wm[3]));
        const float errW = 16.0f * EPS * A[3];
        if (!(wmin > errW)) { return true; }   // 카메라 면에 걸침
        float lv[3], hv[3], mg[3];
        for (int r = 0; r < 3; ++r) {
            lv[r] = std::min(std::min(lo[r][0], lo[r][1]), std::min(lo[r][2], lo[r][3]));
            hv[r] = std::max(std::max(hi[r][0], hi[r][1]), std::max(hi[r][2], hi[r][3]));
            const float big = std::max(std::fabs(lv[r]), std::fabs(hv[r]));
            mg[r] = (16.0f * EPS * A[r] + big * errW) / (wmin - errW) + 4.0f * EPS * big;
        }
        const float nearest = hv[2] + mg[2];
        if (!(nearest < 1.0f)) { return true; }   // near 면에 걸침
        const float fw = float(w), fh = float(h);
        const float xmin = (lv[0] - mg[0] + 1.0f) * 0.5f * fw, xmax = (hv[0] + mg[0] + 1.0f) * 0.5f * fw;
        const float ymin = (1.0f - (hv[1] + mg[1])) * 0.5f * fh, ymax = (1.0f - (lv[1] - mg[1])) * 0.5f * fh;
        if (!(xmax >= 0.0f) || !(ymax >= 0.0f) || !(xmin <= fw) || !(ymin <= fh)) { return true; }   // 버퍼 밖(절두체 판정에 맡김)
        const uint32_t x0 = uint32_t(std::max(std::floor(xmin - 4.0f * EPS * fw), 0.0f));
        const uint32_t x1 = uint32_t(std::min(std::floor(xmax + 4.0f * EPS * fw) + 1.0f, fw));
        const uint32_t y0 = uint32_t(std::max(std::floor(ymin - 4.0f * EPS * fh), 0.0f));
        const uint32_t y1 = uint32_t(std::min(std::floor(ymax + 4.0f * EPS * fh) + 1.0f, fh));
        if (x0 >= x1 || y0 >= y1) { return true; }
        alignas(16) float nv[4];
        simd::set4(nv, nearest);
        const uint32_t ia = x0 & ~3u;
        const int headMask = 0xF & ~((1 << (x0 - ia)) - 1);
        for (uint32_t y = y0; y < y1; ++y) {
            const float* row = depth + size_t(y) * stride;
            for (uint32_t x = ia; x < x1; x += 4) {
                int mask = simd::lessEqualMask4(row + x, nv);
                if (x == ia) { mask &= headMask; }
                if (x + 4 > x1) { mask &= (1 << (x1 - x)) - 1; }
                if (mask != 0) { return true; }
            }
        }
        return false;
    }

    bool OcclusionBuffer::testSphere(const vec4& center, float radius) const {
        return testAABB(center, vec4(radius, radius, radius, 0.0f));
    }

    uint32_t OcclusionBuffer::testAABBs(const float* cx, const float* cy, const float* cz, const float* ex, const float* ey, const float* ez,
                                        const uint32_t* indices, uint32_t n, uint32_t* out) const {
        uint32_t count = 0;
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t i = indices[k];
            if (testAABB(vec4(cx[i], cy[i], cz[i], 0.0f), vec4(ex[i], ey[i], ez[i], 0.0f))) { out[count++] = i; }
        }
        return count;
    }

    uint32_t OcclusionBuffer::testSpheres(const float* cx, const float* cy, const float* cz, const float* r,
                                          const uint32_t* indices, uint32_t n, uint32_t* out) const {
        uint32_t count = 0;
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t i = indices[k];
            if (testAABB(vec4(cx[i], cy[i], cz[i], 0.0f), vec4(r[i], r[i], r[i], 0.0f))) { out[count++] = i; }
        }
        return count;
    }
}
