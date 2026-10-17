#include "yr_math.h"

#include <ostream>

namespace yr {

    void vec2::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ']'; }
    void vec3::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ']'; }
    void vec4::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ' ' << w << ']'; }

    namespace {
        /// 4x4 를 수학 순서(행마다)로 찍습니다. at(r, c) 는 저장 순서를 아는 쪽이 줌.
        template<class M>
        void reprMat4(std::ostream& os, const M& m) {
            os << '[';
            for (size_t r = 0; r < 4; ++r) {
                os << (r == 0 ? "[" : " [") << m.at(r, 0) << ' ' << m.at(r, 1) << ' ' << m.at(r, 2) << ' ' << m.at(r, 3) << ']';
            }
            os << ']';
        }

        /// 2x2 소행렬식들. 행 우선 저장 기준으로 위 두 행(s)과 아래 두 행(c)에서 뽑음.
        struct Minors44 {
            float s0, s1, s2, s3, s4, s5;
            float c0, c1, c2, c3, c4, c5;
            float det;
        };
        Minors44 minors44(const float* m) {
            Minors44 k;
            k.s0 = m[0] * m[5] - m[4] * m[1];
            k.s1 = m[0] * m[6] - m[4] * m[2];
            k.s2 = m[0] * m[7] - m[4] * m[3];
            k.s3 = m[1] * m[6] - m[5] * m[2];
            k.s4 = m[1] * m[7] - m[5] * m[3];
            k.s5 = m[2] * m[7] - m[6] * m[3];
            k.c5 = m[10] * m[15] - m[14] * m[11];
            k.c4 = m[9] * m[15] - m[13] * m[11];
            k.c3 = m[9] * m[14] - m[13] * m[10];
            k.c2 = m[8] * m[15] - m[12] * m[11];
            k.c1 = m[8] * m[14] - m[12] * m[10];
            k.c0 = m[8] * m[13] - m[12] * m[9];
            k.det = k.s0 * k.c5 - k.s1 * k.c4 + k.s2 * k.c3 + k.s3 * k.c2 - k.s4 * k.c1 + k.s5 * k.c0;
            return k;
        }
    }

    void rmat4::_repr(std::ostream& os) const { reprMat4(os, *this); }
    void cmat4::_repr(std::ostream& os) const { reprMat4(os, *this); }

    namespace detail {

        float det44(const float* m) { return minors44(m).det; }

        // 2x2 소행렬식으로 여인수를 만드는 라플라스 전개. 전치해도 성립하므로 열 우선 저장에도 그대로 씀.
        bool inverse44(float* out, const float* m) {
            const Minors44 k = minors44(m);
            if (k.det == 0.0f || !std::isfinite(k.det)) { return false; }
            const float id = 1.0f / k.det;
            alignas(16) float r[16];
            r[0] = (m[5] * k.c5 - m[6] * k.c4 + m[7] * k.c3) * id;
            r[1] = (-m[1] * k.c5 + m[2] * k.c4 - m[3] * k.c3) * id;
            r[2] = (m[13] * k.s5 - m[14] * k.s4 + m[15] * k.s3) * id;
            r[3] = (-m[9] * k.s5 + m[10] * k.s4 - m[11] * k.s3) * id;
            r[4] = (-m[4] * k.c5 + m[6] * k.c2 - m[7] * k.c1) * id;
            r[5] = (m[0] * k.c5 - m[2] * k.c2 + m[3] * k.c1) * id;
            r[6] = (-m[12] * k.s5 + m[14] * k.s2 - m[15] * k.s1) * id;
            r[7] = (m[8] * k.s5 - m[10] * k.s2 + m[11] * k.s1) * id;
            r[8] = (m[4] * k.c4 - m[5] * k.c2 + m[7] * k.c0) * id;
            r[9] = (-m[0] * k.c4 + m[1] * k.c2 - m[3] * k.c0) * id;
            r[10] = (m[12] * k.s4 - m[13] * k.s2 + m[15] * k.s0) * id;
            r[11] = (-m[8] * k.s4 + m[9] * k.s2 - m[11] * k.s0) * id;
            r[12] = (-m[4] * k.c3 + m[5] * k.c1 - m[6] * k.c0) * id;
            r[13] = (m[0] * k.c3 - m[1] * k.c1 + m[2] * k.c0) * id;
            r[14] = (-m[12] * k.s3 + m[13] * k.s1 - m[14] * k.s0) * id;
            r[15] = (m[8] * k.s3 - m[9] * k.s1 + m[10] * k.s0) * id;
            std::memcpy(out, r, sizeof(r));
            return true;
        }

        // [R t; 0 1]⁻¹ = [R⁻¹  -R⁻¹t; 0 1]. R⁻¹ 은 3x3 여인수.
        bool affineInverse44(float* out, const float* m, bool colMajor) {
            const auto at = [m, colMajor](int r, int c) { return colMajor ? m[c * 4 + r] : m[r * 4 + c]; };
            const float a = at(0, 0), b = at(0, 1), c = at(0, 2);
            const float d = at(1, 0), e = at(1, 1), f = at(1, 2);
            const float g = at(2, 0), h = at(2, 1), i = at(2, 2);
            const float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g;
            const float det = a * A + b * B + c * C;
            if (det == 0.0f || !std::isfinite(det)) { return false; }
            const float id = 1.0f / det;
            const float inv[3][3] = {
                { A * id, (c * h - b * i) * id, (b * f - c * e) * id },
                { B * id, (a * i - c * g) * id, (c * d - a * f) * id },
                { C * id, (b * g - a * h) * id, (a * e - b * d) * id },
            };
            const float tx = at(0, 3), ty = at(1, 3), tz = at(2, 3);
            alignas(16) float r[16];
            const auto put = [&r, colMajor](int row, int col, float v) { r[colMajor ? col * 4 + row : row * 4 + col] = v; };
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) { put(row, col, inv[row][col]); }
                put(row, 3, -(inv[row][0] * tx + inv[row][1] * ty + inv[row][2] * tz));
            }
            put(3, 0, 0.0f); put(3, 1, 0.0f); put(3, 2, 0.0f); put(3, 3, 1.0f);
            std::memcpy(out, r, sizeof(r));
            return true;
        }
    }
}
