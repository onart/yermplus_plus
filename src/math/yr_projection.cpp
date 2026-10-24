#include "yr_projection.h"
#include "../core/yr_log.h"

#include <cmath>
#include <limits>

namespace yr {

    namespace {
        constexpr double PI = 3.14159265358979323846;

        bool finite(float v) { return std::isfinite(v); }

        /// 수학 순서(행·열) 4x4 를 M 에 채웁니다. at() 가 저장 순서를 맡습니다.
        template<class M>
        M fromRows(const double r[4][4]) {
            M m;
            for (size_t i = 0; i < 4; ++i) { for (size_t j = 0; j < 4; ++j) { m.at(i, j) = float(r[i][j]); } }
            return m;
        }

        /// STANDARD 기준 행들을 clip 에 맞춥니다. 열거형 밖이면 false.
        bool applyClip(double r[4][4], ClipConvention clip) {
            if (clip == ClipConvention::STANDARD) { return true; }
            if (clip == ClipConvention::Y_FLIPPED) {
                for (int j = 0; j < 4; ++j) { r[1][j] = -r[1][j]; }
                return true;
            }
            if (clip == ClipConvention::Z_MINUS1) {
                for (int j = 0; j < 4; ++j) { r[2][j] = 2.0 * r[2][j] - r[3][j]; }
                return true;
            }
            if (clip == ClipConvention::Z_MINUS1_Y_FLIPPED) {
                for (int j = 0; j < 4; ++j) { r[1][j] = -r[1][j]; r[2][j] = 2.0 * r[2][j] - r[3][j]; }
                return true;
            }
            return false;
        }

        template<class M>
        M finish(double r[4][4], ClipConvention clip) {
            if (!applyClip(r, clip)) { YR_DEBUG_ALERT("열거형 밖의 ClipConvention", int(clip)); return M(); }
            return fromRows<M>(r);
        }

        bool validPerspective(float fovY, float aspect, float zNear) {
            return finite(fovY) && finite(aspect) && finite(zNear) && fovY > 0.0f && double(fovY) < PI && aspect > 0.0f && zNear > 0.0f;
        }

        /// x·y 를 [l, r]·[b, t] → [-1, 1] 로 옮기는 두 행(나머지 칸은 0).
        void orthoXY(double r[4][4], double left, double right, double bottom, double top) {
            r[0][0] = 2.0 / (right - left); r[0][3] = -(right + left) / (right - left);
            r[1][1] = 2.0 / (top - bottom); r[1][3] = -(top + bottom) / (top - bottom);
        }
    }

    // ================================================================ 투영
    template<class M>
    M perspective(float fovY, float aspect, float zNear, float zFar, ClipConvention clip) {
        if (!validPerspective(fovY, aspect, zNear) || !finite(zFar) || !(zFar > zNear)) {
            YR_DEBUG_ALERT("perspective: 잘못된 인자", fovY, aspect, zNear, zFar);
            return M();
        }
        const double g = 1.0 / std::tan(0.5 * fovY), n = zNear, f = zFar;
        double r[4][4] = {};
        r[0][0] = g / aspect;
        r[1][1] = g;
        r[2][2] = -n / (f - n);
        r[2][3] = n * f / (f - n);
        r[3][2] = 1.0;
        return finish<M>(r, clip);
    }

    template<class M>
    M perspectiveInfinite(float fovY, float aspect, float zNear, ClipConvention clip) {
        if (!validPerspective(fovY, aspect, zNear)) {
            YR_DEBUG_ALERT("perspectiveInfinite: 잘못된 인자", fovY, aspect, zNear);
            return M();
        }
        const double g = 1.0 / std::tan(0.5 * fovY);
        double r[4][4] = {};
        r[0][0] = g / aspect;
        r[1][1] = g;
        r[2][3] = zNear;
        r[3][2] = 1.0;
        return finish<M>(r, clip);
    }

    template<class M>
    M orthographic(float left, float right, float bottom, float top, float zNear, float zFar, ClipConvention clip) {
        if (!finite(left) || !finite(right) || !finite(bottom) || !finite(top) || !finite(zNear) || !finite(zFar) ||
            left == right || bottom == top || !(zFar > zNear)) {
            YR_DEBUG_ALERT("orthographic: 잘못된 인자", left, right, bottom, top, zNear, zFar);
            return M();
        }
        double r[4][4] = {};
        orthoXY(r, left, right, bottom, top);
        r[2][2] = -1.0 / (double(zFar) - zNear);
        r[2][3] = double(zFar) / (double(zFar) - zNear);
        r[3][3] = 1.0;
        return finish<M>(r, clip);
    }

    template<class M>
    M projection2D(float left, float right, float bottom, float top, ClipConvention clip) {
        if (!finite(left) || !finite(right) || !finite(bottom) || !finite(top) || left == right || bottom == top) {
            YR_DEBUG_ALERT("projection2D: 잘못된 인자", left, right, bottom, top);
            return M();
        }
        double r[4][4] = {};
        orthoXY(r, left, right, bottom, top);
        r[2][3] = 1.0;   // 깊이 1(near). Z_MINUS1 에서도 2·1 - 1 = 1
        r[3][3] = 1.0;
        return finish<M>(r, clip);
    }

    template<class M>
    M projectionPixels(float width, float height, ClipConvention clip) {
        if (!finite(width) || !finite(height) || !(width > 0.0f) || !(height > 0.0f)) {
            YR_DEBUG_ALERT("projectionPixels: 잘못된 인자", width, height);
            return M();
        }
        return projection2D<M>(0.0f, width, height, 0.0f, clip);
    }

    // ================================================================ 뷰 행렬
    template<class M>
    M lookTo(const vec3& eye, const vec3& forward, const vec3& up) {
        const float fl = forward.length();
        const vec3 z = forward * (1.0f / fl);
        const vec3 xu = up.cross(z);
        const float xl = xu.length();
        // 0 길이·비유한은 모두 여기서 걸림(0 이면 무한·NaN 이 되고, NaN 비교는 거짓)
        if (!(fl > 0.0f) || !(xl > 0.0f) || !finite(fl) || !finite(xl) || !finite(eye.x) || !finite(eye.y) || !finite(eye.z)) {
            YR_DEBUG_ALERT("lookTo·lookAt: 잘못된 인자", eye, forward, up);
            return M();
        }
        const vec3 x = xu * (1.0f / xl);
        const vec3 y = z.cross(x);
        return M(x.x, x.y, x.z, -x.dot(eye),
                 y.x, y.y, y.z, -y.dot(eye),
                 z.x, z.y, z.z, -z.dot(eye),
                 0.0f, 0.0f, 0.0f, 1.0f);
    }

    template<class M>
    M lookAt(const vec3& eye, const vec3& target, const vec3& up) { return lookTo<M>(eye, target - eye, up); }

    // ================================================================ 역투영
    template<class M>
    bool unproject(const M& invViewProj, const vec3& ndc, ClipConvention clip, vec3* world) {
        vec4 c(ndc, 1.0f);
        if (clip == ClipConvention::STANDARD) {}
        else if (clip == ClipConvention::Y_FLIPPED) { c.y = -c.y; }
        else if (clip == ClipConvention::Z_MINUS1) { c.z = 2.0f * c.z - 1.0f; }
        else if (clip == ClipConvention::Z_MINUS1_Y_FLIPPED) { c.y = -c.y; c.z = 2.0f * c.z - 1.0f; }
        else { YR_DEBUG_ALERT("열거형 밖의 ClipConvention", int(clip)); return false; }
        const vec4 p = invViewProj * c;
        if (p.w == 0.0f || !finite(p.w)) { return false; }
        const vec3 r = vec3(p) * (1.0f / p.w);
        if (!finite(r.x) || !finite(r.y) || !finite(r.z)) { return false; }
        *world = r;
        return true;
    }

    template<class M>
    bool screenRay(const M& invViewProj, const vec2& pixel, const vec2& viewportSize, ClipConvention clip, Ray3D* out) {
        if (!(viewportSize.x > 0.0f) || !(viewportSize.y > 0.0f) || !finite(viewportSize.x) || !finite(viewportSize.y)) {
            YR_DEBUG_ALERT("screenRay: 잘못된 뷰포트", viewportSize);
            return false;
        }
        const float nx = 2.0f * pixel.x / viewportSize.x - 1.0f;
        const float ny = 1.0f - 2.0f * pixel.y / viewportSize.y;
        vec3 p0, p1;
        if (!unproject(invViewProj, vec3(nx, ny, 1.0f), clip, &p0) || !unproject(invViewProj, vec3(nx, ny, 0.5f), clip, &p1)) { return false; }
        const vec3 d = p1 - p0;
        const float l = d.length();
        if (!(l > 0.0f) || !finite(l)) { return false; }
        *out = Ray3D(vec4(p0, 0.0f), vec4(d * (1.0f / l), 0.0f));
        return true;
    }

    // ================================================================ 절두체
    namespace {
        /// a·x + b·y + c·z + e >= 0 을 법선 안쪽 단위 평면 칸 i 로. 법선이 0 이면 e 의 부호로 늘 통과·늘 실패.
        void putPlane(Frustum* f, int i, double a, double b, double c, double e) {
            const double l = std::sqrt(a * a + b * b + c * c);
            if (l == 0.0) {
                f->nx[i] = f->ny[i] = f->nz[i] = 0.0f;
                f->d[i] = e >= 0.0 ? std::numeric_limits<float>::lowest() : std::numeric_limits<float>::max();
                return;
            }
            f->nx[i] = float(a / l); f->ny[i] = float(b / l); f->nz[i] = float(c / l);
            f->d[i] = float(-e / l);
        }
        void putPlane(Frustum* f, int i, const double r[4]) { putPlane(f, i, r[0], r[1], r[2], r[3]); }
    }

    template<class M>
    Frustum frustumFromViewProj(const M& viewProj, ClipConvention clip) {
        double r[4][4];
        for (size_t i = 0; i < 4; ++i) {
            for (size_t j = 0; j < 4; ++j) {
                r[i][j] = viewProj.at(i, j);
                if (!std::isfinite(r[i][j])) { YR_DEBUG_ALERT("frustumFromViewProj: 유한하지 않은 행렬", viewProj); return Frustum(); }
            }
        }
        double nearRow[4], farRow[4];
        if (clip == ClipConvention::STANDARD || clip == ClipConvention::Y_FLIPPED) {
            for (int j = 0; j < 4; ++j) { farRow[j] = r[2][j]; nearRow[j] = r[3][j] - r[2][j]; }   // 0 ≤ z ≤ w
        }
        else if (clip == ClipConvention::Z_MINUS1 || clip == ClipConvention::Z_MINUS1_Y_FLIPPED) {
            for (int j = 0; j < 4; ++j) { farRow[j] = r[3][j] + r[2][j]; nearRow[j] = r[3][j] - r[2][j]; }   // -w ≤ z ≤ w
        }
        else { YR_DEBUG_ALERT("열거형 밖의 ClipConvention", int(clip)); return Frustum(); }
        double sides[4][4];
        for (int j = 0; j < 4; ++j) {
            sides[0][j] = r[3][j] + r[0][j];
            sides[1][j] = r[3][j] - r[0][j];
            sides[2][j] = r[3][j] + r[1][j];
            sides[3][j] = r[3][j] - r[1][j];
        }
        Frustum f;
        for (int i = 0; i < 4; ++i) { putPlane(&f, i, sides[i]); }
        putPlane(&f, 4, farRow);
        putPlane(&f, 5, nearRow);
        return f;
    }

    template<class M>
    Frustum frustumFromPerspective(const M& view, float fovY, float aspect, float zNear, float zFar) {
        const bool infiniteFar = zFar == std::numeric_limits<float>::infinity();
        if (!validPerspective(fovY, aspect, zNear) || !(zFar > zNear) || (!infiniteFar && !finite(zFar))) {
            YR_DEBUG_ALERT("frustumFromPerspective: 잘못된 인자", fovY, aspect, zNear, zFar);
            return Frustum();
        }
        double v[3][4];
        for (size_t i = 0; i < 3; ++i) {
            for (size_t j = 0; j < 4; ++j) {
                v[i][j] = view.at(i, j);
                if (!std::isfinite(v[i][j])) { YR_DEBUG_ALERT("frustumFromPerspective: 유한하지 않은 행렬", view); return Frustum(); }
            }
        }
        const double g = 1.0 / std::tan(0.5 * fovY), sx = g / aspect;
        // 뷰 공간 평면 (n, e): n·p + e >= 0. 왼쪽 x_c ≥ -w, 오른쪽 x_c ≤ w, 아래·위는 y, far z ≤ f, near z ≥ n.
        const double planes[6][4] = {
            { sx, 0.0, 1.0, 0.0 }, { -sx, 0.0, 1.0, 0.0 },
            { 0.0, g, 1.0, 0.0 },  { 0.0, -g, 1.0, 0.0 },
            { 0.0, 0.0, infiniteFar ? 0.0 : -1.0, infiniteFar ? 1.0 : double(zFar) },
            { 0.0, 0.0, 1.0, -double(zNear) },
        };
        // p_view = L·p + t 이므로 n·(L·p + t) + e = (Lᵀn)·p + (n·t + e).
        Frustum f;
        for (int k = 0; k < 6; ++k) {
            const double* n = planes[k];
            double w[4];
            for (int j = 0; j < 3; ++j) { w[j] = n[0] * v[0][j] + n[1] * v[1][j] + n[2] * v[2][j]; }
            w[3] = n[0] * v[0][3] + n[1] * v[1][3] + n[2] * v[2][3] + n[3];
            putPlane(&f, k, w);
        }
        return f;
    }

    // ================================================================ 명시적 인스턴스화
#define YR_DETAIL_PROJECTION_INSTANTIATE(M)                                                                              \
    template M perspective<M>(float, float, float, float, ClipConvention);                                               \
    template M perspectiveInfinite<M>(float, float, float, ClipConvention);                                              \
    template M orthographic<M>(float, float, float, float, float, float, ClipConvention);                                \
    template M projection2D<M>(float, float, float, float, ClipConvention);                                              \
    template M projectionPixels<M>(float, float, ClipConvention);                                                        \
    template M lookAt<M>(const vec3&, const vec3&, const vec3&);                                                         \
    template M lookTo<M>(const vec3&, const vec3&, const vec3&);                                                         \
    template bool unproject<M>(const M&, const vec3&, ClipConvention, vec3*);                                            \
    template bool screenRay<M>(const M&, const vec2&, const vec2&, ClipConvention, Ray3D*);                              \
    template Frustum frustumFromViewProj<M>(const M&, ClipConvention);                                                   \
    template Frustum frustumFromPerspective<M>(const M&, float, float, float, float)

    YR_DETAIL_PROJECTION_INSTANTIATE(rmat4);
    YR_DETAIL_PROJECTION_INSTANTIATE(cmat4);
#undef YR_DETAIL_PROJECTION_INSTANTIATE
}
