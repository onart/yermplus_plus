#include "yr_math.h"
#include "../core/yr_log.h"

#include <ostream>

namespace yr {

    void vec2::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ']'; }
    void vec3::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ']'; }
    void vec4::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ' ' << w << ']'; }

    // ================================================================ 정수 벡터
    namespace detail {
        template<class T> void IntVec2<T>::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ']'; }
        template<class T> void IntVec3<T>::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ']'; }
        template<class T> void IntVec4<T>::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ' ' << w << ']'; }
        template struct IntVec2<int32_t>;
        template struct IntVec2<uint32_t>;
        template struct IntVec3<int32_t>;
        template struct IntVec3<uint32_t>;
        template struct IntVec4<int32_t>;
        template struct IntVec4<uint32_t>;

        // 0 으로 나누기: 디버그는 크게 알리고 0(예외성 리턴), 릴리스는 검사 없이 하드웨어 그대로(사용자 결정).
        // INT_MIN / -1 은 x86 idiv 가 죽으므로 언제나 감싸기(INT_MIN, 나머지 0).
        int32_t divInt(int32_t a, int32_t b) {
#ifndef NDEBUG
            if (b == 0) { YR_DEBUG_ALERT("정수 0 나눗셈", a); return 0; }
#endif
            if (b == -1) { return wrapSub(0, a); }
            return a / b;
        }
        uint32_t divInt(uint32_t a, uint32_t b) {
#ifndef NDEBUG
            if (b == 0) { YR_DEBUG_ALERT("정수 0 나눗셈", a); return 0; }
#endif
            return a / b;
        }
        int32_t modInt(int32_t a, int32_t b) {
#ifndef NDEBUG
            if (b == 0) { YR_DEBUG_ALERT("정수 0 나머지", a); return 0; }
#endif
            if (b == -1) { return 0; }
            return a % b;
        }
        uint32_t modInt(uint32_t a, uint32_t b) {
#ifndef NDEBUG
            if (b == 0) { YR_DEBUG_ALERT("정수 0 나머지", a); return 0; }
#endif
            return a % b;
        }
        // 칸마다 스칼라(SIMD 나눗셈 명령 없음). 다 계산한 뒤 쓰므로 out 은 입력과 같아도 됨.
        template<class T> void div4T(T* out, const T* a, const T* b) { const T r[4] = { divInt(a[0], b[0]), divInt(a[1], b[1]), divInt(a[2], b[2]), divInt(a[3], b[3]) }; std::memcpy(out, r, sizeof(r)); }
        template<class T> void div4T(T* out, const T* a, T s) { const T r[4] = { divInt(a[0], s), divInt(a[1], s), divInt(a[2], s), divInt(a[3], s) }; std::memcpy(out, r, sizeof(r)); }
        template<class T> void mod4T(T* out, const T* a, const T* b) { const T r[4] = { modInt(a[0], b[0]), modInt(a[1], b[1]), modInt(a[2], b[2]), modInt(a[3], b[3]) }; std::memcpy(out, r, sizeof(r)); }
        template<class T> void mod4T(T* out, const T* a, T s) { const T r[4] = { modInt(a[0], s), modInt(a[1], s), modInt(a[2], s), modInt(a[3], s) }; std::memcpy(out, r, sizeof(r)); }
        void div4(int32_t* out, const int32_t* a, const int32_t* b) { div4T(out, a, b); }
        void div4(uint32_t* out, const uint32_t* a, const uint32_t* b) { div4T(out, a, b); }
        void div4(int32_t* out, const int32_t* a, int32_t s) { div4T(out, a, s); }
        void div4(uint32_t* out, const uint32_t* a, uint32_t s) { div4T(out, a, s); }
        void mod4(int32_t* out, const int32_t* a, const int32_t* b) { mod4T(out, a, b); }
        void mod4(uint32_t* out, const uint32_t* a, const uint32_t* b) { mod4T(out, a, b); }
        void mod4(int32_t* out, const int32_t* a, int32_t s) { mod4T(out, a, s); }
        void mod4(uint32_t* out, const uint32_t* a, uint32_t s) { mod4T(out, a, s); }
    }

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

    // ================================================================ 3x3
    namespace {
        template<class M>
        void reprMat3(std::ostream& os, const M& m) {
            os << '[';
            for (size_t r = 0; r < 3; ++r) { os << (r == 0 ? "[" : " [") << m.at(r, 0) << ' ' << m.at(r, 1) << ' ' << m.at(r, 2) << ']'; }
            os << ']';
        }
    }
    void rmat3::_repr(std::ostream& os) const { reprMat3(os, *this); }
    void cmat3::_repr(std::ostream& os) const { reprMat3(os, *this); }

    namespace detail {
        // 행 우선 저장 기준(m[r*4+c]). 전치해도 성립하므로 열 우선 저장에도 그대로 씀.
        float det33(const float* m) {
            return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
        }
        bool inverse33(float* out, const float* m) {
            const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
            const float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g;
            const float det = a * A + b * B + c * C;
            if (det == 0.0f || !std::isfinite(det)) { return false; }
            const float id = 1.0f / det;
            alignas(16) const float r[12] = {
                A * id, (c * h - b * i) * id, (b * f - c * e) * id, 0.0f,
                B * id, (a * i - c * g) * id, (c * d - a * f) * id, 0.0f,
                C * id, (b * g - a * h) * id, (a * e - b * d) * id, 0.0f,
            };
            std::memcpy(out, r, sizeof(r));
            return true;
        }
    }

    // 법선 행렬 = (왼쪽 위 3x3)⁻ᵀ: 역행렬을 구해 전치.
    bool rmat4::normalMatrix(rmat3* out) const {
        rmat3 inv;
        if (!rmat3(*this).inverse(&inv)) { return false; }
        *out = inv.transpose();
        return true;
    }
    bool cmat4::normalMatrix(cmat3* out) const {
        cmat3 inv;
        if (!cmat3(*this).inverse(&inv)) { return false; }
        *out = inv.transpose();
        return true;
    }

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

        // 2D: [A t; 0 1]⁻¹ = [A⁻¹  -A⁻¹t; 0 1]. A 는 2x2.
        bool affineInverse33(float* out, const float* m, bool colMajor) {
            const auto at = [m, colMajor](int r, int c) { return colMajor ? m[c * 4 + r] : m[r * 4 + c]; };
            const float a = at(0, 0), b = at(0, 1), d = at(1, 0), e = at(1, 1);
            const float det = a * e - b * d;
            if (det == 0.0f || !std::isfinite(det)) { return false; }
            const float id = 1.0f / det;
            const float inv[2][2] = { { e * id, -b * id }, { -d * id, a * id } };
            const float tx = at(0, 2), ty = at(1, 2);
            alignas(16) float r[12] = {};   // 패딩 0
            const auto put = [&r, colMajor](int row, int col, float v) { r[colMajor ? col * 4 + row : row * 4 + col] = v; };
            for (int row = 0; row < 2; ++row) {
                put(row, 0, inv[row][0]);
                put(row, 1, inv[row][1]);
                put(row, 2, -(inv[row][0] * tx + inv[row][1] * ty));
            }
            put(2, 2, 1.0f);
            std::memcpy(out, r, sizeof(r));
            return true;
        }
    }

    // ================================================================ 2D TRS·TRHS
    namespace {
        // T R H S: [R·H·diag(s) | t], H = [1 h; 0 1]. 열 0 = sx·(re, im), 열 1 = sy·(h·re - im, h·im + re). TRS 는 h = 0.
        template<class M>
        M trhs2D(const vec2& t, const complex& r, float h, const vec2& s) {
            M m;
            m.at(0, 0) = r.re * s.x; m.at(0, 1) = (h * r.re - r.im) * s.y; m.at(0, 2) = t.x;
            m.at(1, 0) = r.im * s.x; m.at(1, 1) = (h * r.im + r.re) * s.y; m.at(1, 2) = t.y;
            return m;
        }
        // (T R H S)⁻¹ = S⁻¹ H⁻¹ Rᵀ T⁻¹: [L | -L t], L = diag(1/s)·[1 -h; 0 1]·[re im; -im re].
        template<class M>
        M itrhs2D(const vec2& t, const complex& r, float h, const vec2& s) {
            const float ix = 1.0f / s.x, iy = 1.0f / s.y;
            M m;
            m.at(0, 0) = (r.re + h * r.im) * ix; m.at(0, 1) = (r.im - h * r.re) * ix;
            m.at(1, 0) = -r.im * iy;             m.at(1, 1) = r.re * iy;
            m.at(0, 2) = -(m.at(0, 0) * t.x + m.at(0, 1) * t.y);
            m.at(1, 2) = -(m.at(1, 0) * t.x + m.at(1, 1) * t.y);
            return m;
        }
    }
    rmat3 rmat3::TRS2D(const vec2& t, const complex& r, const vec2& s) { return trhs2D<rmat3>(t, r, 0.0f, s); }
    rmat3 rmat3::TRS2D(const vec2& t, float angle, const vec2& s) { return trhs2D<rmat3>(t, complex::rotation(angle), 0.0f, s); }
    rmat3 rmat3::iTRS2D(const vec2& t, const complex& r, const vec2& s) { return itrhs2D<rmat3>(t, r, 0.0f, s); }
    rmat3 rmat3::iTRS2D(const vec2& t, float angle, const vec2& s) { return itrhs2D<rmat3>(t, complex::rotation(angle), 0.0f, s); }
    rmat3 rmat3::TRHS2D(const vec2& t, const complex& r, float shear, const vec2& s) { return trhs2D<rmat3>(t, r, shear, s); }
    rmat3 rmat3::iTRHS2D(const vec2& t, const complex& r, float shear, const vec2& s) { return itrhs2D<rmat3>(t, r, shear, s); }
    cmat3 cmat3::TRS2D(const vec2& t, const complex& r, const vec2& s) { return trhs2D<cmat3>(t, r, 0.0f, s); }
    cmat3 cmat3::TRS2D(const vec2& t, float angle, const vec2& s) { return trhs2D<cmat3>(t, complex::rotation(angle), 0.0f, s); }
    cmat3 cmat3::iTRS2D(const vec2& t, const complex& r, const vec2& s) { return itrhs2D<cmat3>(t, r, 0.0f, s); }
    cmat3 cmat3::iTRS2D(const vec2& t, float angle, const vec2& s) { return itrhs2D<cmat3>(t, complex::rotation(angle), 0.0f, s); }
    cmat3 cmat3::TRHS2D(const vec2& t, const complex& r, float shear, const vec2& s) { return trhs2D<cmat3>(t, r, shear, s); }
    cmat3 cmat3::iTRHS2D(const vec2& t, const complex& r, float shear, const vec2& s) { return itrhs2D<cmat3>(t, r, shear, s); }

    // ================================================================ complex
    void complex::_repr(std::ostream& os) const { os << '[' << re << ' ' << im << ']'; }

    complex nlerp(const complex& a, const complex& b, float t) {
        const complex c = a * (1.0f - t) + b * t;
        if (c.length2() == 0.0f) { return slerp(a, b, t); }   // 정확히 반대: 방향을 정할 수 없음
        return c.normal();
    }

    // b = a·d 인 d 의 각(켤레 곱의 각, (-π, π])만큼 a 에서 돌림. sin 으로 나누지 않아 거의 같은 방향에서도 안정합니다.
    complex slerp(const complex& a, const complex& b, float t) {
        const float d = (a.conjugate() * b).angle();
        return a * complex::rotation(d * t);
    }

    // ================================================================ quat
    namespace {
        /// 단위 사원수의 3x3 회전 행렬(수학 순서 r[행][열]).
        void rotation33(const quat& q, float r[3][3]) {
            const float x2 = q.x + q.x, y2 = q.y + q.y, z2 = q.z + q.z;
            const float xx = q.x * x2, yy = q.y * y2, zz = q.z * z2;
            const float xy = q.x * y2, xz = q.x * z2, yz = q.y * z2;
            const float wx = q.w * x2, wy = q.w * y2, wz = q.w * z2;
            r[0][0] = 1.0f - (yy + zz); r[0][1] = xy - wz;          r[0][2] = xz + wy;
            r[1][0] = xy + wz;          r[1][1] = 1.0f - (xx + zz); r[1][2] = yz - wx;
            r[2][0] = xz - wy;          r[2][1] = yz + wx;          r[2][2] = 1.0f - (xx + yy);
        }
        /// 기본값(단위행렬)에 왼쪽 위 3x3 만 채움. at() 가 저장 순서를 맡음.
        template<class M>
        M rotationMatrix(const quat& q) {
            float r[3][3];
            rotation33(q, r);
            M m;
            for (size_t i = 0; i < 3; ++i) { for (size_t j = 0; j < 3; ++j) { m.at(i, j) = r[i][j]; } }
            return m;
        }
        // T R S: [R·diag(s) | t]
        template<class M>
        M trs(const vec3& t, const quat& q, const vec3& s) {
            float r[3][3];
            rotation33(q, r);
            M m;
            for (size_t i = 0; i < 3; ++i) {
                for (size_t j = 0; j < 3; ++j) { m.at(i, j) = r[i][j] * s[j]; }
                m.at(i, 3) = t[i];
            }
            return m;
        }
        // (T R S)⁻¹ = S⁻¹ Rᵀ T⁻¹: [diag(1/s)·Rᵀ | -(diag(1/s)·Rᵀ)t]
        template<class M>
        M itrs(const vec3& t, const quat& q, const vec3& s) {
            float r[3][3];
            rotation33(q, r);
            M m;
            for (size_t i = 0; i < 3; ++i) {
                const float is = 1.0f / s[i];
                for (size_t j = 0; j < 3; ++j) { m.at(i, j) = r[j][i] * is; }
                m.at(i, 3) = -(m.at(i, 0) * t.x + m.at(i, 1) * t.y + m.at(i, 2) * t.z);
            }
            return m;
        }
    }

    void quat::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ' ' << w << ']'; }

    // atan2 는 크기와 무관해 정규화가 필요 없고, acos 와 달리 각이 0·π 근처에서도 정밀합니다.
    void quat::toAxisAngle(vec3* axis, float* angle) const {
        const float s = std::sqrt(x * x + y * y + z * z);
        if (s == 0.0f) { *axis = vec3(1.0f, 0.0f, 0.0f); *angle = 0.0f; return; }   // 무회전: 축은 아무거나
        *axis = vec3(x / s, y / s, z / s);
        *angle = 2.0f * std::atan2(s, w);
    }

    rmat4 quat::toRmat4() const { return rotationMatrix<rmat4>(*this); }
    cmat4 quat::toCmat4() const { return rotationMatrix<cmat4>(*this); }
    rmat3 quat::toRmat3() const { return rotationMatrix<rmat3>(*this); }
    cmat3 quat::toCmat3() const { return rotationMatrix<cmat3>(*this); }
    rmat3 rmat3::rotate(const quat& q) { return rotationMatrix<rmat3>(q); }
    rmat3 rmat3::rotate(const vec3& axis, float angle) { return rotationMatrix<rmat3>(quat::rotation(axis, angle)); }
    cmat3 cmat3::rotate(const quat& q) { return rotationMatrix<cmat3>(q); }
    cmat3 cmat3::rotate(const vec3& axis, float angle) { return rotationMatrix<cmat3>(quat::rotation(axis, angle)); }

    rmat4 rmat4::rotate(const quat& q) { return rotationMatrix<rmat4>(q); }
    rmat4 rmat4::rotate(const vec3& axis, float angle) { return rotationMatrix<rmat4>(quat::rotation(axis, angle)); }
    rmat4 rmat4::TRS(const vec3& t, const quat& q, const vec3& s) { return trs<rmat4>(t, q, s); }
    rmat4 rmat4::iTRS(const vec3& t, const quat& q, const vec3& s) { return itrs<rmat4>(t, q, s); }
    cmat4 cmat4::rotate(const quat& q) { return rotationMatrix<cmat4>(q); }
    cmat4 cmat4::rotate(const vec3& axis, float angle) { return rotationMatrix<cmat4>(quat::rotation(axis, angle)); }
    cmat4 cmat4::TRS(const vec3& t, const quat& q, const vec3& s) { return trs<cmat4>(t, q, s); }
    cmat4 cmat4::iTRS(const vec3& t, const quat& q, const vec3& s) { return itrs<cmat4>(t, q, s); }

    quat nlerp(const quat& a, const quat& b, float t) {
        const quat c = a.dot(b) < 0.0f ? -b : b;
        return (a * (1.0f - t) + c * t).normal();
    }

    quat slerp(const quat& a, const quat& b, float t) {
        float d = a.dot(b);
        quat c = b;
        if (d < 0.0f) { c = -b; d = -d; }
        if (d > 0.9995f) { return (a * (1.0f - t) + c * t).normal(); }   // sin θ 가 0 에 가까움
        const float th = std::acos(d), s = std::sin(th);
        return a * (std::sin((1.0f - t) * th) / s) + c * (std::sin(t * th) / s);
    }

    // ================================================================ TRHS
    namespace {
        // T R H S: [R·H·diag(s) | t], H·diag(s) = [sx  xy·sy  xz·sz; 0  sy  yz·sz; 0  0  sz].
        template<class M>
        M trhs(const vec3& t, const quat& q, const vec3& h, const vec3& s) {
            float r[3][3];
            rotation33(q, r);
            const float u[3][3] = { { s.x, h.x * s.y, h.y * s.z }, { 0.0f, s.y, h.z * s.z }, { 0.0f, 0.0f, s.z } };
            M m;
            for (size_t i = 0; i < 3; ++i) {
                for (size_t j = 0; j < 3; ++j) { m.at(i, j) = r[i][0] * u[0][j] + r[i][1] * u[1][j] + r[i][2] * u[2][j]; }
                m.at(i, 3) = t[i];
            }
            return m;
        }
        // (T R H S)⁻¹ = S⁻¹ H⁻¹ Rᵀ T⁻¹: [L | -L t], L = diag(1/s)·H⁻¹·Rᵀ, H⁻¹ = [1  -xy  xy·yz - xz; 0  1  -yz; 0  0  1].
        template<class M>
        M itrhs(const vec3& t, const quat& q, const vec3& h, const vec3& s) {
            float r[3][3];
            rotation33(q, r);
            const float hi[3][3] = { { 1.0f, -h.x, h.x * h.z - h.y }, { 0.0f, 1.0f, -h.z }, { 0.0f, 0.0f, 1.0f } };
            M m;
            for (size_t i = 0; i < 3; ++i) {
                const float is = 1.0f / s[i];
                for (size_t j = 0; j < 3; ++j) { m.at(i, j) = (hi[i][0] * r[j][0] + hi[i][1] * r[j][1] + hi[i][2] * r[j][2]) * is; }
                m.at(i, 3) = -(m.at(i, 0) * t.x + m.at(i, 1) * t.y + m.at(i, 2) * t.z);
            }
            return m;
        }
    }
    rmat4 rmat4::TRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s) { return trhs<rmat4>(t, q, shear, s); }
    rmat4 rmat4::iTRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s) { return itrhs<rmat4>(t, q, shear, s); }
    cmat4 cmat4::TRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s) { return trhs<cmat4>(t, q, shear, s); }
    cmat4 cmat4::iTRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s) { return itrhs<cmat4>(t, q, shear, s); }

    // ================================================================ 회전 행렬 → quat, 아핀 분해
    namespace {
        /// 회전 행렬(수학 순서 r[행][열])의 단위 사원수(Shepperd). 대각합과 대각 원소 중 가장 큰 쪽으로 갈라
        /// 큰 값의 제곱근으로 나눕니다(작은 값으로 나누는 불안정을 피함). 정규화해서 돌려주고 부호는 정하지 않습니다.
        quat quatFromRotation33(const double r[3][3]) {
            const double tr = r[0][0] + r[1][1] + r[2][2];
            double x, y, z, w;
            if (tr > 0.0) {
                const double s = std::sqrt(tr + 1.0) * 2.0;   // 4w
                w = 0.25 * s; x = (r[2][1] - r[1][2]) / s; y = (r[0][2] - r[2][0]) / s; z = (r[1][0] - r[0][1]) / s;
            }
            else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
                const double s = std::sqrt(1.0 + r[0][0] - r[1][1] - r[2][2]) * 2.0;   // 4x
                w = (r[2][1] - r[1][2]) / s; x = 0.25 * s; y = (r[0][1] + r[1][0]) / s; z = (r[0][2] + r[2][0]) / s;
            }
            else if (r[1][1] > r[2][2]) {
                const double s = std::sqrt(1.0 + r[1][1] - r[0][0] - r[2][2]) * 2.0;   // 4y
                w = (r[0][2] - r[2][0]) / s; x = (r[0][1] + r[1][0]) / s; y = 0.25 * s; z = (r[1][2] + r[2][1]) / s;
            }
            else {
                const double s = std::sqrt(1.0 + r[2][2] - r[0][0] - r[1][1]) * 2.0;   // 4z
                w = (r[1][0] - r[0][1]) / s; x = (r[0][2] + r[2][0]) / s; y = (r[1][2] + r[2][1]) / s; z = 0.25 * s;
            }
            const double n = std::sqrt(x * x + y * y + z * z + w * w);
            return { float(x / n), float(y / n), float(z / n), float(w / n) };
        }
        template<class M>
        quat fromRotationT(const M& m) {
            double r[3][3];
            for (size_t i = 0; i < 3; ++i) { for (size_t j = 0; j < 3; ++j) { r[i][j] = m.at(i, j); } }
            return quatFromRotation33(r);
        }

        double dot3d(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        void cross3d(double* out, const double* a, const double* b) {
            out[0] = a[1] * b[2] - a[2] * b[1];
            out[1] = a[2] * b[0] - a[0] * b[2];
            out[2] = a[0] * b[1] - a[1] * b[0];
        }

        // M = R·U(그람–슈미트 QR, 열 x → y → z). q[j] = R 의 j 열, U 는 상삼각.
        template<class M>
        bool decomposeT(const M& m, vec3* t, quat* r, vec3* s, vec3* shear) {
            double c[3][3];   // c[j] = j 열
            for (size_t j = 0; j < 3; ++j) {
                for (size_t i = 0; i < 3; ++i) {
                    c[j][i] = m.at(i, j);
                    if (!std::isfinite(c[j][i])) { return false; }
                }
            }
            const vec3 tv(m.at(0, 3), m.at(1, 3), m.at(2, 3));
            if (!std::isfinite(tv.x) || !std::isfinite(tv.y) || !std::isfinite(tv.z)) { return false; }

            double q[3][3];
            double u00 = std::sqrt(dot3d(c[0], c[0]));
            if (u00 == 0.0) { return false; }
            for (size_t i = 0; i < 3; ++i) { q[0][i] = c[0][i] / u00; }
            double u01 = dot3d(q[0], c[1]);
            for (size_t i = 0; i < 3; ++i) { q[1][i] = c[1][i] - u01 * q[0][i]; }
            const double u11 = std::sqrt(dot3d(q[1], q[1]));
            if (u11 == 0.0) { return false; }
            for (size_t i = 0; i < 3; ++i) { q[1][i] /= u11; }
            // z 를 직교화한 방향은 ±(x × y). x × y 로 두고 U 의 z 대각을 부호 있는 투영으로 구하면 부호가 곧 행렬식의 부호.
            cross3d(q[2], q[0], q[1]);
            double u02 = dot3d(q[0], c[2]);
            const double u12 = dot3d(q[1], c[2]);
            double u22 = dot3d(q[2], c[2]);
            if (u22 == 0.0) { return false; }
            if (u22 < 0.0) {
                // 반사: x 를 뒤집음(규약). R 의 x·z 열과 U 의 0행·z 대각의 부호를 바꾸면 R 은 회전이고 R·U 는 그대로.
                for (size_t i = 0; i < 3; ++i) { q[0][i] = -q[0][i]; q[2][i] = -q[2][i]; }
                u00 = -u00; u01 = -u01; u02 = -u02; u22 = -u22;
            }

            const double rot[3][3] = {
                { q[0][0], q[1][0], q[2][0] },
                { q[0][1], q[1][1], q[2][1] },
                { q[0][2], q[1][2], q[2][2] },
            };
            *t = tv;
            *r = quatFromRotation33(rot);
            *s = vec3(float(u00), float(u11), float(u22));
            if (shear) { *shear = vec3(float(u01 / u11), float(u02 / u22), float(u12 / u22)); }   // U = H·diag(s)
            return true;
        }

        // 2D: M = R·U, R = [q0 q1], q1 = q0 를 반시계 90° 돌린 것.
        template<class M>
        bool decompose2DT(const M& m, vec2* t, complex* r, vec2* s, float* shear) {
            const double c0[2] = { m.at(0, 0), m.at(1, 0) }, c1[2] = { m.at(0, 1), m.at(1, 1) };
            const vec2 tv(m.at(0, 2), m.at(1, 2));
            if (!std::isfinite(c0[0]) || !std::isfinite(c0[1]) || !std::isfinite(c1[0]) || !std::isfinite(c1[1]) ||
                !std::isfinite(tv.x) || !std::isfinite(tv.y)) { return false; }
            double u00 = std::sqrt(c0[0] * c0[0] + c0[1] * c0[1]);
            if (u00 == 0.0) { return false; }
            double q0[2] = { c0[0] / u00, c0[1] / u00 };
            double u01 = q0[0] * c1[0] + q0[1] * c1[1];
            // q1 · c1 = 행렬식 / |c0|. float 곱은 double 에서 정확해 행렬식이 정확히 0 이면(평행) 반드시 0 이 나옴.
            double u11 = (c0[0] * c1[1] - c0[1] * c1[0]) / u00;
            if (u11 == 0.0) { return false; }
            if (u11 < 0.0) {
                // 반사: x 를 뒤집음(규약). q0·q1 과 U 전체의 부호를 바꿈.
                q0[0] = -q0[0]; q0[1] = -q0[1];
                u00 = -u00; u01 = -u01; u11 = -u11;
            }
            *t = tv;
            *r = complex(float(q0[0]), float(q0[1]));
            *s = vec2(float(u00), float(u11));
            if (shear) { *shear = float(u01 / u11); }
            return true;
        }
    }

    quat quat::fromRotation(const rmat3& m) { return fromRotationT(m); }
    quat quat::fromRotation(const cmat3& m) { return fromRotationT(m); }
    quat quat::fromRotation(const rmat4& m) { return fromRotationT(m); }
    quat quat::fromRotation(const cmat4& m) { return fromRotationT(m); }

    bool decompose(const rmat4& m, vec3* t, quat* r, vec3* s, vec3* shear) { return decomposeT(m, t, r, s, shear); }
    bool decompose(const cmat4& m, vec3* t, quat* r, vec3* s, vec3* shear) { return decomposeT(m, t, r, s, shear); }
    bool decompose2D(const rmat3& m, vec2* t, complex* r, vec2* s, float* shear) { return decompose2DT(m, t, r, s, shear); }
    bool decompose2D(const cmat3& m, vec2* t, complex* r, vec2* s, float* shear) { return decompose2DT(m, t, r, s, shear); }

    // ================================================================ 오일러
    namespace {
        /// 내재적 순서의 축 번호(0 = X, 1 = Y, 2 = Z). 열거형 밖이면 false.
        bool eulerAxes(EulerOrder order, int axes[3]) {
            if (order == EulerOrder::XYZ) { axes[0] = 0; axes[1] = 1; axes[2] = 2; return true; }
            if (order == EulerOrder::XZY) { axes[0] = 0; axes[1] = 2; axes[2] = 1; return true; }
            if (order == EulerOrder::YXZ) { axes[0] = 1; axes[1] = 0; axes[2] = 2; return true; }
            if (order == EulerOrder::YZX) { axes[0] = 1; axes[1] = 2; axes[2] = 0; return true; }
            if (order == EulerOrder::ZXY) { axes[0] = 2; axes[1] = 0; axes[2] = 1; return true; }
            if (order == EulerOrder::ZYX) { axes[0] = 2; axes[1] = 1; axes[2] = 0; return true; }
            return false;
        }
        /// 축 번호 순서가 (X, Y, Z) 의 짝수 순열(XYZ·YZX·ZXY)이면 +1, 홀수면 -1.
        double eulerParity(const int axes[3]) { return (axes[1] == (axes[0] + 1) % 3) ? 1.0 : -1.0; }
    }

    quat quat::fromEuler(float yaw, float pitch, float roll, EulerOrder order) {
        int axes[3];
        if (!eulerAxes(order, axes)) { YR_DEBUG_ALERT("열거형 밖의 EulerOrder", int(order)); return quat(); }
        const float angle[3] = { pitch, yaw, roll };   // 축 번호 X·Y·Z 에 묶인 각
        const vec3 unit[3] = { vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f) };
        return rotationByUnit(unit[axes[0]], angle[axes[0]]) * rotationByUnit(unit[axes[1]], angle[axes[1]]) * rotationByUnit(unit[axes[2]], angle[axes[2]]);
    }

    // R = R_i(a)·R_j(b)·R_k(c), e = 순서의 짝홀 부호일 때(i, j, k 는 내재적 순서의 축):
    //   R[i][k] = e·sin b,  (R[j][k], R[k][k]) = cos b·(-e·sin a, cos a),  (R[i][j], R[i][i]) = cos b·(-e·sin c, cos c).
    // cos b 가 0 이면(짐벌 잠금) a 와 c 가 한 각으로 묶여 R 의 j 열이 R_i(a ∓ c) 만 남기므로 c = 0 으로 두고
    //   (R[k][j], R[j][j]) = (e·sin a, cos a) 에서 a 를 읽습니다.
    void quat::toEuler(float* yaw, float* pitch, float* roll, EulerOrder order) const {
        int axes[3];
        if (!eulerAxes(order, axes)) { YR_DEBUG_ALERT("열거형 밖의 EulerOrder", int(order)); return; }
        const int i = axes[0], j = axes[1], k = axes[2];
        const double e = eulerParity(axes);

        const double n = std::sqrt(double(x) * x + double(y) * y + double(z) * z + double(w) * w);
        const double qx = x / n, qy = y / n, qz = z / n, qw = w / n;
        const double r[3][3] = {
            { 1.0 - 2.0 * (qy * qy + qz * qz), 2.0 * (qx * qy - qw * qz),       2.0 * (qx * qz + qw * qy) },
            { 2.0 * (qx * qy + qw * qz),       1.0 - 2.0 * (qx * qx + qz * qz), 2.0 * (qy * qz - qw * qx) },
            { 2.0 * (qx * qz - qw * qy),       2.0 * (qy * qz + qw * qx),       1.0 - 2.0 * (qx * qx + qy * qy) },
        };

        const double cb = std::sqrt(r[i][i] * r[i][i] + r[i][j] * r[i][j]);
        double angle[3];
        angle[j] = std::atan2(e * r[i][k], cb);
        if (cb >= 1e-6) {
            angle[i] = std::atan2(-e * r[j][k], r[k][k]);
            angle[k] = std::atan2(-e * r[i][j], r[i][i]);
        }
        else {
            angle[i] = std::atan2(e * r[k][j], r[j][j]);
            angle[k] = 0.0;
        }
        *pitch = float(angle[0]);
        *yaw = float(angle[1]);
        *roll = float(angle[2]);
    }

    // ================================================================ 반정밀도(f16)
    // half: 부호 1 · 지수 5(치우침 15) · 가수 10. 정규 최소 2⁻¹⁴, 최대 65504, 비정규 단위 2⁻²⁴.
    uint16_t floatToHalf(float f) {
        uint32_t u;
        std::memcpy(&u, &f, sizeof(u));
        const uint32_t sign = (u >> 16) & 0x8000u;
        u &= 0x7fffffffu;
        if (u > 0x7f800000u) { return uint16_t(sign | 0x7e00u | ((u >> 13) & 0x3ffu)); }   // NaN: 조용하게, 가수 윗자리 유지
        if (u >= 0x477ff000u) { return uint16_t(sign | 0x7c00u); }                          // 65520 이상(반올림하면 넘침)·무한
        if (u >= 0x38800000u) {                                                              // 정규(2⁻¹⁴ 이상)
            const uint32_t v = u - 0x38000000u;   // 지수 치우침 127 → 15
            uint32_t r = v >> 13;
            const uint32_t rest = v & 0x1fffu;
            if (rest > 0x1000u || (rest == 0x1000u && (r & 1u))) { ++r; }   // 올림이 가수를 넘치면 지수로 올라감(맞는 결과)
            return uint16_t(sign | r);
        }
        if (u <= 0x33000000u) { return uint16_t(sign); }   // 2⁻²⁵ 이하: 0(정확히 2⁻²⁵ 는 반이라 짝수 0)
        // 비정규: 값 = m·2^(e-150), 단위 2⁻²⁴ 로 m >> (126 - e). e 는 102~112 라 밀기는 14~24.
        const uint32_t e = u >> 23;
        const uint32_t m = (u & 0x7fffffu) | 0x800000u;
        const uint32_t shift = 126u - e;
        uint32_t r = m >> shift;
        const uint32_t rest = m & ((1u << shift) - 1u), half = 1u << (shift - 1u);
        if (rest > half || (rest == half && (r & 1u))) { ++r; }   // 0x400 이 되면 정규 최소(맞는 결과)
        return uint16_t(sign | r);
    }

    float halfToFloat(uint16_t h) {
        const uint32_t sign = uint32_t(h & 0x8000u) << 16;
        const uint32_t e = (h >> 10) & 0x1fu, m = h & 0x3ffu;
        uint32_t u;
        if (e == 0x1fu) { u = sign | 0x7f800000u | (m ? (0x400000u | (m << 13)) : 0u); }   // 무한, NaN(조용하게)
        else if (e != 0u) { u = sign | ((e + 112u) << 23) | (m << 13); }                  // 정규
        else if (m != 0u) {                                                                 // 비정규: m·2⁻²⁴ 를 정규 float 로
            uint32_t s = 0;
            uint32_t mm = m;
            while (!(mm & 0x400u)) { mm <<= 1; ++s; }
            u = sign | ((113u - s) << 23) | ((mm & 0x3ffu) << 13);
        }
        else { u = sign; }                                                                  // ±0
        float f;
        std::memcpy(&f, &u, sizeof(f));
        return f;
    }

#if defined(YR_SIMD_SSE2)
    // 비트 연산 판(F16C 는 AVX 급이라 무조건 경로에 못 씀). 스칼라 판과 같은 규칙을 칸마다 고릅니다.
    // 비정규 결과는 float 덧셈의 반올림(가장 가까운 짝수)을 빌립니다: |f| + 0.5 의 낮은 비트가 곧 2⁻²⁴ 단위로 반올림한 값.
    void floatToHalf4(uint16_t* out, const float* in) {
        const __m128i u0 = _mm_castps_si128(_mm_loadu_ps(in));
        const __m128i sign = _mm_and_si128(_mm_srli_epi32(u0, 16), _mm_set1_epi32(0x8000));
        const __m128i u = _mm_and_si128(u0, _mm_set1_epi32(0x7fffffff));
        // 부호 없는 비교 대신: u 는 31비트라 부호 있는 비교로 충분
        const __m128i isNan = _mm_cmpgt_epi32(u, _mm_set1_epi32(0x7f800000));
        const __m128i isBig = _mm_cmpgt_epi32(u, _mm_set1_epi32(0x477fefff));
        const __m128i isNormal = _mm_cmpgt_epi32(u, _mm_set1_epi32(0x387fffff));
        // 정규: (u - 치우침 + 0xfff + 가수 끝 비트) >> 13
        const __m128i odd = _mm_and_si128(_mm_srli_epi32(u, 13), _mm_set1_epi32(1));
        const __m128i normal = _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(u, _mm_set1_epi32(int(0xc8000fffu))), odd), 13);
        // 비정규(0 포함): float 덧셈으로 반올림
        const __m128i magic = _mm_set1_epi32(0x3f000000);   // 0.5f
        const __m128i sub = _mm_sub_epi32(_mm_castps_si128(_mm_add_ps(_mm_castsi128_ps(u), _mm_castsi128_ps(magic))), magic);
        const __m128i nan = _mm_or_si128(_mm_set1_epi32(0x7e00), _mm_and_si128(_mm_srli_epi32(u, 13), _mm_set1_epi32(0x3ff)));
        __m128i r = _mm_or_si128(_mm_and_si128(isNormal, normal), _mm_andnot_si128(isNormal, sub));
        r = _mm_or_si128(_mm_and_si128(isBig, _mm_set1_epi32(0x7c00)), _mm_andnot_si128(isBig, r));
        r = _mm_or_si128(_mm_and_si128(isNan, nan), _mm_andnot_si128(isNan, r));
        r = _mm_or_si128(r, sign);
        // 32비트 칸 4개의 아래 16비트를 모읍니다(값이 0~0xffff 라 부호 있는 포화 묶기는 못 씀 — 16비트 뽑기로 짝수 칸 모으기)
        r = _mm_shufflelo_epi16(r, _MM_SHUFFLE(3, 3, 2, 0));
        r = _mm_shufflehi_epi16(r, _MM_SHUFFLE(3, 3, 2, 0));
        r = _mm_shuffle_epi32(r, _MM_SHUFFLE(3, 3, 2, 0));
        _mm_storel_epi64(reinterpret_cast<__m128i*>(out), r);
    }

    // 정규·무한·NaN 은 지수 칸을 옮기고, 비정규는 float 뺄셈(정확)으로 정규화합니다.
    void halfToFloat4(float* out, const uint16_t* in) {
        const __m128i h = _mm_unpacklo_epi16(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(in)), _mm_setzero_si128());
        const __m128i shiftedExp = _mm_set1_epi32(0x7c00 << 13);
        __m128i o = _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x7fff)), 13);
        const __m128i exp = _mm_and_si128(o, shiftedExp);
        o = _mm_add_epi32(o, _mm_set1_epi32((127 - 15) << 23));
        const __m128i isInfNan = _mm_cmpeq_epi32(exp, shiftedExp);
        const __m128i isSub = _mm_cmpeq_epi32(exp, _mm_setzero_si128());
        const __m128i infNan = _mm_add_epi32(o, _mm_set1_epi32((128 - 16) << 23));
        const __m128i quiet = _mm_andnot_si128(_mm_cmpeq_epi32(_mm_and_si128(h, _mm_set1_epi32(0x3ff)), _mm_setzero_si128()), _mm_set1_epi32(0x400000));
        const __m128i magic = _mm_set1_epi32(113 << 23);
        const __m128i sub = _mm_castps_si128(_mm_sub_ps(_mm_castsi128_ps(_mm_add_epi32(o, _mm_set1_epi32(1 << 23))), _mm_castsi128_ps(magic)));
        __m128i r = _mm_or_si128(_mm_and_si128(isInfNan, _mm_or_si128(infNan, quiet)), _mm_andnot_si128(isInfNan, o));
        r = _mm_or_si128(_mm_and_si128(isSub, sub), _mm_andnot_si128(isSub, r));
        r = _mm_or_si128(r, _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x8000)), 16));
        _mm_storeu_ps(out, _mm_castsi128_ps(r));
    }
#elif defined(YR_SIMD_NEON)
    // 변환 명령(FPCR 의 반올림 모드 — 기본 가장 가까운 짝수, NaN 은 조용하게 가수 윗자리 유지).
    void floatToHalf4(uint16_t* out, const float* in) { vst1_u16(out, vreinterpret_u16_f16(vcvt_f16_f32(vld1q_f32(in)))); }
    void halfToFloat4(float* out, const uint16_t* in) { vst1q_f32(out, vcvt_f32_f16(vreinterpret_f16_u16(vld1_u16(in)))); }
#else
    void floatToHalf4(uint16_t* out, const float* in) {
        const uint16_t r[4] = { floatToHalf(in[0]), floatToHalf(in[1]), floatToHalf(in[2]), floatToHalf(in[3]) };
        std::memcpy(out, r, sizeof(r));
    }
    void halfToFloat4(float* out, const uint16_t* in) {
        const float r[4] = { halfToFloat(in[0]), halfToFloat(in[1]), halfToFloat(in[2]), halfToFloat(in[3]) };
        std::memcpy(out, r, sizeof(r));
    }
#endif

    // ================================================================ sRGB
    namespace {
        float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }   // NaN 은 그대로
    }

    // 1 은 정확히 1 로 보냅니다(식대로면 반올림으로 끝자리가 어긋남).
    float srgbToLinear(float c) {
        c = clamp01(c);
        if (c == 1.0f) { return 1.0f; }
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    float linearToSrgb(float l) {
        l = clamp01(l);
        if (l == 1.0f) { return 1.0f; }
        return l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
    }
    float srgb8ToLinear(uint8_t c) {
        struct Table {
            float v[256];
            Table() {
                for (int i = 0; i < 256; ++i) {
                    const double s = i / 255.0;
                    v[i] = float(s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4));
                }
            }
        };
        static const Table table;
        return table.v[c];
    }
}
