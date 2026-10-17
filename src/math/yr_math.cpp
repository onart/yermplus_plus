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
        M fromRotation(const quat& q) {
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

    rmat4 quat::toRmat4() const { return fromRotation<rmat4>(*this); }
    cmat4 quat::toCmat4() const { return fromRotation<cmat4>(*this); }
    rmat3 quat::toRmat3() const { return fromRotation<rmat3>(*this); }
    cmat3 quat::toCmat3() const { return fromRotation<cmat3>(*this); }
    rmat3 rmat3::rotate(const quat& q) { return fromRotation<rmat3>(q); }
    rmat3 rmat3::rotate(const vec3& axis, float angle) { return fromRotation<rmat3>(quat::rotation(axis, angle)); }
    cmat3 cmat3::rotate(const quat& q) { return fromRotation<cmat3>(q); }
    cmat3 cmat3::rotate(const vec3& axis, float angle) { return fromRotation<cmat3>(quat::rotation(axis, angle)); }

    rmat4 rmat4::rotate(const quat& q) { return fromRotation<rmat4>(q); }
    rmat4 rmat4::rotate(const vec3& axis, float angle) { return fromRotation<rmat4>(quat::rotation(axis, angle)); }
    rmat4 rmat4::TRS(const vec3& t, const quat& q, const vec3& s) { return trs<rmat4>(t, q, s); }
    rmat4 rmat4::iTRS(const vec3& t, const quat& q, const vec3& s) { return itrs<rmat4>(t, q, s); }
    cmat4 cmat4::rotate(const quat& q) { return fromRotation<cmat4>(q); }
    cmat4 cmat4::rotate(const vec3& axis, float angle) { return fromRotation<cmat4>(quat::rotation(axis, angle)); }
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
}
