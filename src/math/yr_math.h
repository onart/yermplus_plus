#ifndef YR_MATH_H_
#define YR_MATH_H_

// 수학 타입. 저장은 평범한 배열입니다.
//
//   vec4  16바이트 정렬. 계산은 yr_simd_ops.h 의 4칸 연산(float 배열을 받음)으로 합니다.
//         2·3차원 의미의 함수(_2, _3)도 제공합니다. 그때 남는 칸은 가리지 않고 같이 계산되며(내적처럼 칸을 모으는
//         연산만 앞 N칸을 봄) 값은 보장하지 않습니다. 남는 칸이 무엇인지는 쓰는 쪽이 압니다.
//   vec3  12바이트(정렬 없음, 배열에 촘촘히 놓임). 성분별 스칼라 계산입니다. SIMD 로 계산하려면 vec4 를 쓰십시오
//         (12바이트를 연산마다 SIMD 로 올리고 내리면 그 왕복이 지워지지 않아 스칼라보다 느림 — 측정).
//   vec2  8바이트(정렬 없음). 성분별 스칼라 계산입니다.
// swizzle 은 모두 vec4 를 돌려줍니다. vec3·vec2 에서 없는 칸은 0 입니다.
// 같음(==)은 칸마다 |차| <= float 엡실론(절대값)입니다.
// 로그에는 _repr 로 찍힙니다(yr_log.h 가 찾아 씀).

#include "yr_simd_ops.h"
#include <cmath>
#include <cstddef>
#include <iosfwd>
#include <limits>

#if defined(_MSC_VER)
#   pragma warning(push)
#   pragma warning(disable: 4201)   // 이름 없는 구조체(x, y, z, w)
#endif

namespace yr {

    struct vec2;
    struct vec3;
    struct vec4;

    namespace detail {
        inline constexpr float VEC_EPSILON = std::numeric_limits<float>::epsilon();
        inline bool nearEqual(float a, float b) { return std::fabs(a - b) <= VEC_EPSILON; }
    }

    // ================================================================ vec2
    struct vec2 {
        union {
            float entry[2];
            struct { float x, y; };
        };

        vec2() : entry{} {}
        explicit vec2(float a) : entry{ a, a } {}
        vec2(float x, float y) : entry{ x, y } {}
        /// 앞 2칸을 읽습니다(정렬 무관).
        explicit vec2(const float* p) : entry{ p[0], p[1] } {}
        /// 앞 2칸.
        explicit vec2(const vec3& v);
        /// 앞 2칸.
        explicit vec2(const vec4& v);

        vec2& operator+=(const vec2& v) { x += v.x; y += v.y; return *this; }
        vec2& operator-=(const vec2& v) { x -= v.x; y -= v.y; return *this; }
        vec2& operator*=(const vec2& v) { x *= v.x; y *= v.y; return *this; }
        vec2& operator/=(const vec2& v) { x /= v.x; y /= v.y; return *this; }
        vec2& operator+=(float a) { x += a; y += a; return *this; }
        vec2& operator-=(float a) { x -= a; y -= a; return *this; }
        vec2& operator*=(float a) { x *= a; y *= a; return *this; }
        vec2& operator/=(float a) { x /= a; y /= a; return *this; }

        vec2 operator+(const vec2& v) const { return { x + v.x, y + v.y }; }
        vec2 operator-(const vec2& v) const { return { x - v.x, y - v.y }; }
        vec2 operator*(const vec2& v) const { return { x * v.x, y * v.y }; }
        vec2 operator/(const vec2& v) const { return { x / v.x, y / v.y }; }
        vec2 operator+(float a) const { return { x + a, y + a }; }
        vec2 operator-(float a) const { return { x - a, y - a }; }
        vec2 operator*(float a) const { return { x * a, y * a }; }
        vec2 operator/(float a) const { return { x / a, y / a }; }
        vec2 operator-() const { return { -x, -y }; }
        friend vec2 operator+(float a, const vec2& v) { return v + a; }
        friend vec2 operator*(float a, const vec2& v) { return v * a; }
        friend vec2 operator-(float a, const vec2& v) { return { a - v.x, a - v.y }; }

        bool operator==(const vec2& v) const { return detail::nearEqual(x, v.x) && detail::nearEqual(y, v.y); }
        bool operator!=(const vec2& v) const { return !operator==(v); }
        float& operator[](size_t i) { return entry[i]; }
        const float& operator[](size_t i) const { return entry[i]; }

        float dot(const vec2& v) const { return x * v.x + y * v.y; }
        float length2() const { return dot(*this); }
        float length() const { return std::sqrt(length2()); }
        vec2 normal() const { return *this * (1.0f / length()); }
        void normalize() { *this *= 1.0f / length(); }
        float distance2(const vec2& v) const { return (*this - v).length2(); }
        float distance(const vec2& v) const { return std::sqrt(distance2(v)); }
        /// 2차원 외적(z 성분): x * v.y - y * v.x.
        float cross(const vec2& v) const { return x * v.y - y * v.x; }

        template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3> vec4 swizzle() const;

        friend vec2 lerp(const vec2& a, const vec2& b, const vec2& t) { return a * (1.0f - t) + b * t; }
        friend vec2 lerp(const vec2& a, const vec2& b, float t) { return a * (1.0f - t) + b * t; }

        void _repr(std::ostream& os) const;
    };

    // ================================================================ vec3
    struct vec3 {
        union {
            float entry[3];
            struct { float x, y, z; };
        };

        vec3() : entry{} {}
        explicit vec3(float a) : entry{ a, a, a } {}
        vec3(float x, float y, float z = 0.0f) : entry{ x, y, z } {}
        /// 앞 3칸을 읽습니다(정렬 무관).
        explicit vec3(const float* p) : entry{ p[0], p[1], p[2] } {}
        vec3(const vec2& v, float z) : entry{ v.x, v.y, z } {}
        /// 앞 3칸.
        explicit vec3(const vec4& v);

        vec3& operator+=(const vec3& v) { x += v.x; y += v.y; z += v.z; return *this; }
        vec3& operator-=(const vec3& v) { x -= v.x; y -= v.y; z -= v.z; return *this; }
        vec3& operator*=(const vec3& v) { x *= v.x; y *= v.y; z *= v.z; return *this; }
        vec3& operator/=(const vec3& v) { x /= v.x; y /= v.y; z /= v.z; return *this; }
        vec3& operator+=(float a) { x += a; y += a; z += a; return *this; }
        vec3& operator-=(float a) { x -= a; y -= a; z -= a; return *this; }
        vec3& operator*=(float a) { x *= a; y *= a; z *= a; return *this; }
        vec3& operator/=(float a) { x /= a; y /= a; z /= a; return *this; }

        vec3 operator+(const vec3& v) const { return { x + v.x, y + v.y, z + v.z }; }
        vec3 operator-(const vec3& v) const { return { x - v.x, y - v.y, z - v.z }; }
        vec3 operator*(const vec3& v) const { return { x * v.x, y * v.y, z * v.z }; }
        vec3 operator/(const vec3& v) const { return { x / v.x, y / v.y, z / v.z }; }
        vec3 operator+(float a) const { return { x + a, y + a, z + a }; }
        vec3 operator-(float a) const { return { x - a, y - a, z - a }; }
        vec3 operator*(float a) const { return { x * a, y * a, z * a }; }
        vec3 operator/(float a) const { return { x / a, y / a, z / a }; }
        vec3 operator-() const { return { -x, -y, -z }; }
        friend vec3 operator+(float a, const vec3& v) { return v + a; }
        friend vec3 operator*(float a, const vec3& v) { return v * a; }
        friend vec3 operator-(float a, const vec3& v) { return { a - v.x, a - v.y, a - v.z }; }

        bool operator==(const vec3& v) const { return detail::nearEqual(x, v.x) && detail::nearEqual(y, v.y) && detail::nearEqual(z, v.z); }
        bool operator!=(const vec3& v) const { return !operator==(v); }
        float& operator[](size_t i) { return entry[i]; }
        const float& operator[](size_t i) const { return entry[i]; }

        float dot(const vec3& v) const { return x * v.x + y * v.y + z * v.z; }
        float length2() const { return dot(*this); }
        float length() const { return std::sqrt(length2()); }
        vec3 normal() const { return *this * (1.0f / length()); }
        void normalize() { *this *= 1.0f / length(); }
        float distance2(const vec3& v) const { return (*this - v).length2(); }
        float distance(const vec3& v) const { return std::sqrt(distance2(v)); }
        vec3 cross(const vec3& v) const { return { y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x }; }

        template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3> vec4 swizzle() const;

        friend vec3 lerp(const vec3& a, const vec3& b, const vec3& t) { return a * (1.0f - t) + b * t; }
        friend vec3 lerp(const vec3& a, const vec3& b, float t) { return a * (1.0f - t) + b * t; }

        void _repr(std::ostream& os) const;
    };

    // ================================================================ vec4
    struct alignas(16) vec4 {
        union {
            float entry[4];
            struct { float x, y, z, w; };
        };

        vec4() : entry{} {}
        explicit vec4(float a) { simd::set4(entry, a); }
        vec4(float x, float y, float z = 0.0f, float w = 0.0f) { simd::set4(entry, x, y, z, w); }
        /// 앞 4칸을 읽습니다(정렬 무관).
        explicit vec4(const float* p) { simd::loadu4(entry, p); }
        vec4(const vec3& v, float w) { simd::set4(entry, v.x, v.y, v.z, w); }
        vec4(const vec2& v, float z, float w) { simd::set4(entry, v.x, v.y, z, w); }

        vec4& operator+=(const vec4& v) { simd::add4(entry, entry, v.entry); return *this; }
        vec4& operator-=(const vec4& v) { simd::sub4(entry, entry, v.entry); return *this; }
        vec4& operator*=(const vec4& v) { simd::mul4(entry, entry, v.entry); return *this; }
        vec4& operator/=(const vec4& v) { simd::div4(entry, entry, v.entry); return *this; }
        vec4& operator+=(float a) { simd::add4(entry, entry, a); return *this; }
        vec4& operator-=(float a) { simd::sub4(entry, entry, a); return *this; }
        vec4& operator*=(float a) { simd::mul4(entry, entry, a); return *this; }
        vec4& operator/=(float a) { simd::div4(entry, entry, a); return *this; }

        vec4 operator+(const vec4& v) const { vec4 r; simd::add4(r.entry, entry, v.entry); return r; }
        vec4 operator-(const vec4& v) const { vec4 r; simd::sub4(r.entry, entry, v.entry); return r; }
        vec4 operator*(const vec4& v) const { vec4 r; simd::mul4(r.entry, entry, v.entry); return r; }
        vec4 operator/(const vec4& v) const { vec4 r; simd::div4(r.entry, entry, v.entry); return r; }
        vec4 operator+(float a) const { vec4 r; simd::add4(r.entry, entry, a); return r; }
        vec4 operator-(float a) const { vec4 r; simd::sub4(r.entry, entry, a); return r; }
        vec4 operator*(float a) const { vec4 r; simd::mul4(r.entry, entry, a); return r; }
        vec4 operator/(float a) const { vec4 r; simd::div4(r.entry, entry, a); return r; }
        vec4 operator-() const { vec4 r; simd::neg4(r.entry, entry); return r; }
        friend vec4 operator+(float a, const vec4& v) { return v + a; }
        friend vec4 operator*(float a, const vec4& v) { return v * a; }
        friend vec4 operator-(float a, const vec4& v) { vec4 r; simd::sub4(r.entry, a, v.entry); return r; }

        bool operator==(const vec4& v) const { return simd::nearEqual4<4>(entry, v.entry, detail::VEC_EPSILON); }
        bool operator!=(const vec4& v) const { return !operator==(v); }
        /// 앞 2·3칸만 비교합니다.
        bool equals_2(const vec4& v) const { return simd::nearEqual4<2>(entry, v.entry, detail::VEC_EPSILON); }
        bool equals_3(const vec4& v) const { return simd::nearEqual4<3>(entry, v.entry, detail::VEC_EPSILON); }
        float& operator[](size_t i) { return entry[i]; }
        const float& operator[](size_t i) const { return entry[i]; }

        float dot(const vec4& v) const { return simd::dot4<4>(entry, v.entry); }
        float length2() const { return dot(*this); }
        float length() const { return std::sqrt(length2()); }
        vec4 normal() const { return *this * (1.0f / length()); }
        void normalize() { *this *= 1.0f / length(); }
        float distance2(const vec4& v) const { return (*this - v).length2(); }
        float distance(const vec4& v) const { return std::sqrt(distance2(v)); }

        // 앞 2·3칸 의미. 칸을 모으는 연산만 앞 N칸을 보고, 칸별 연산(normal 등)은 남는 칸도 같이 계산됩니다.
        float dot_2(const vec4& v) const { return simd::dot4<2>(entry, v.entry); }
        float dot_3(const vec4& v) const { return simd::dot4<3>(entry, v.entry); }
        float length2_2() const { return dot_2(*this); }
        float length2_3() const { return dot_3(*this); }
        float length_2() const { return std::sqrt(length2_2()); }
        float length_3() const { return std::sqrt(length2_3()); }
        vec4 normal_2() const { return *this * (1.0f / length_2()); }
        vec4 normal_3() const { return *this * (1.0f / length_3()); }
        void normalize_2() { *this *= 1.0f / length_2(); }
        void normalize_3() { *this *= 1.0f / length_3(); }
        float distance2_2(const vec4& v) const { return (*this - v).length2_2(); }
        float distance2_3(const vec4& v) const { return (*this - v).length2_3(); }
        float distance_2(const vec4& v) const { return std::sqrt(distance2_2(v)); }
        float distance_3(const vec4& v) const { return std::sqrt(distance2_3(v)); }
        /// 앞 3칸의 외적. w 는 0.
        vec4 cross_3(const vec4& v) const { vec4 r; simd::cross3of4(r.entry, entry, v.entry); return r; }
        /// 앞 2칸의 2차원 외적(z 성분).
        float cross_2(const vec4& v) const { return x * v.y - y * v.x; }

        template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3>
        vec4 swizzle() const { vec4 r; simd::swizzle4<P0, P1, P2, P3>(r.entry, entry); return r; }
        vec4 xxxx() const { return swizzle<Swizzle::X, Swizzle::X, Swizzle::X, Swizzle::X>(); }
        vec4 yyyy() const { return swizzle<Swizzle::Y, Swizzle::Y, Swizzle::Y, Swizzle::Y>(); }
        vec4 zzzz() const { return swizzle<Swizzle::Z, Swizzle::Z, Swizzle::Z, Swizzle::Z>(); }
        vec4 wwww() const { return swizzle<Swizzle::W, Swizzle::W, Swizzle::W, Swizzle::W>(); }
        vec4 yzxw() const { return swizzle<Swizzle::Y, Swizzle::Z, Swizzle::X, Swizzle::W>(); }
        vec4 zxyw() const { return swizzle<Swizzle::Z, Swizzle::X, Swizzle::Y, Swizzle::W>(); }

        friend vec4 lerp(const vec4& a, const vec4& b, const vec4& t) { return a * (1.0f - t) + b * t; }
        friend vec4 lerp(const vec4& a, const vec4& b, float t) { return a * (1.0f - t) + b * t; }

        void _repr(std::ostream& os) const;
    };

    static_assert(sizeof(vec2) == 8 && alignof(vec2) == alignof(float), "vec2 는 촘촘한 8바이트");
    static_assert(sizeof(vec3) == 12 && alignof(vec3) == alignof(float), "vec3 는 촘촘한 12바이트");
    static_assert(sizeof(vec4) == 16 && alignof(vec4) == 16, "vec4 는 16바이트 정렬");

    // 서로 참조하는 것들(위에서 선언만)
    inline vec2::vec2(const vec3& v) : entry{ v.x, v.y } {}
    inline vec2::vec2(const vec4& v) : entry{ v.x, v.y } {}
    inline vec3::vec3(const vec4& v) : entry{ v.x, v.y, v.z } {}

    template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3>
    inline vec4 vec2::swizzle() const { return vec4(*this, 0.0f, 0.0f).swizzle<P0, P1, P2, P3>(); }
    template<Swizzle P0, Swizzle P1, Swizzle P2, Swizzle P3>
    inline vec4 vec3::swizzle() const { return vec4(*this, 0.0f).swizzle<P0, P1, P2, P3>(); }
}

#if defined(_MSC_VER)
#   pragma warning(pop)
#endif

#endif // YR_MATH_H_
