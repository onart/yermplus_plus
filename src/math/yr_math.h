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
//   ivec2~4·uvec2~4 정수 벡터(int32·uint32). 4칸은 16바이트 정렬 SIMD, 2·3칸은 촘촘한 스칼라. 감싸기 산술, 나눗셈은 칸마다 스칼라.
//   rmat4 행 우선 저장 4x4(16바이트 정렬, 한 행이 vec4 하나). cmat4 열 우선 저장 4x4(셰이더 기본 배치).
//         둘은 수학적 의미가 같고 저장만 전치입니다. 계산은 행 우선 기준 핵심 함수 한 벌(detail::mul44 등)을 같이 씁니다.
//         기본값은 단위행렬, M * v 는 열벡터·v * M 은 행벡터 규약입니다.
//         섞인 곱은 mul<R>(a, b)(결과 타입 R 을 고름), asTransposed() 는 저장을 다른 타입으로 읽어 복사 없이 전치를 줍니다.
//   rmat3 행 우선 3x3·cmat3 열 우선 3x3. 행(열)마다 16바이트 패딩(48바이트, cmat3 는 GLSL std140 mat3 배치). 2D 동차 변환 포함.
//   quat  사원수 (x, y, z, w) 저장, 해밀턴 곱. 회전·행렬 변환(양방향)·TRS·nlerp·slerp·오일러(fromEuler·toEuler).
//   complex 복소수 (re, im) 8바이트. 2D 회전(단위 복소수)으로 씁니다: 곱·켤레·각도·행렬 변환·nlerp·slerp.
//   decompose·decompose2D 아핀 행렬을 위치·회전·전단·스케일로 나눔(QR). 짝인 합성은 TRHS·TRHS2D.
//   transformPoint·transformDir·projectPoint 행렬로 점(w = 1)·방향(w = 0)을 옮김, 원근 나눗셈 판.
//   floatToHalf·halfToFloat 반정밀도(f16) 변환. srgbToLinear·linearToSrgb sRGB 전달 함수.
// 투영·뷰 행렬(카메라)은 yr_projection.h 에 있습니다.
// 벡터의 min·max 는 여기(칸마다), 스칼라 min·max·clamp 는 ../core/yr_algorithm.h 에 있습니다(이 헤더는 끌어오지 않음 — 쓰는 쪽이 include).
//
// 좌표 규약(엔진 전체).
//   3D  왼손, Y-up, 카메라 앞 +Z(화면 오른쪽 +X, 위 +Y, 안쪽 +Z). 월드·뷰 공간 모두 같습니다.
//       외적·사원수·회전 행렬 식은 손 방향과 무관하고, 보이는 방향만 정해집니다: +Y 둘레 양의 회전은 +Z(앞)를 +X(오른쪽)로
//       돌립니다(위에서 내려다보면 시계 방향, "오른쪽으로 도는 요").
//   2D  y 위. 회전은 x 축이 y 축 쪽으로 도는 쪽(화면에서 반시계)이 양수입니다.
//   오일러 요(Y) → 피치(X) → 롤(Z) 내재적이 기본(EulerOrder::YXZ, 외재적으로는 Z, X, Y 순서 적용). 라디안.
// swizzle 은 모두 vec4 를 돌려줍니다. vec3·vec2 에서 없는 칸은 0 입니다.
// 같음(==)은 칸마다 |차| <= float 엡실론(절대값)입니다.
// 로그에는 _repr 로 찍힙니다(yr_log.h 가 찾아 씀).

#include "yr_simd_ops.h"
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>

#if defined(_MSC_VER)
#   pragma warning(push)
#   pragma warning(disable: 4201)   // 이름 없는 구조체(x, y, z, w)
#endif

namespace yr {

    class OStringStream;   // _repr 의 받는 쪽(yr_log.h)
    struct vec2;
    struct vec3;
    struct vec4;
    namespace detail {
        template<class T> struct IntVec2;
        template<class T> struct IntVec3;
        template<class T> struct IntVec4;
    }
    using ivec2 = detail::IntVec2<int32_t>;
    using ivec3 = detail::IntVec3<int32_t>;
    using ivec4 = detail::IntVec4<int32_t>;
    using uvec2 = detail::IntVec2<uint32_t>;
    using uvec3 = detail::IntVec3<uint32_t>;
    using uvec4 = detail::IntVec4<uint32_t>;


    namespace detail {
        inline constexpr float VEC_EPSILON = std::numeric_limits<float>::epsilon();
        inline bool nearEqual(float a, float b) { return std::fabs(a - b) <= VEC_EPSILON; }
    }

    // ================================================================ 스칼라(float)
    // 굽는 스크립트(spec-37 JIe)가 엔진 모듈 math 로 부르는 스칼라 함수 — std:: 의 float 판을 감쌉니다(라디안).
    inline float sin(float x) { return std::sin(x); }
    inline float cos(float x) { return std::cos(x); }
    inline float tan(float x) { return std::tan(x); }
    inline float asin(float x) { return std::asin(x); }
    inline float acos(float x) { return std::acos(x); }
    /// y/x 의 각(−π ~ π, 사분면은 부호로).
    inline float atan2(float y, float x) { return std::atan2(y, x); }
    inline float sqrt(float x) { return std::sqrt(x); }
    inline float pow(float base, float exponent) { return std::pow(base, exponent); }
    inline float floor(float x) { return std::floor(x); }
    inline float ceil(float x) { return std::ceil(x); }
    /// x − trunc(x / y)·y(부호는 x 를 따름).
    inline float fmod(float x, float y) { return std::fmod(x, y); }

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
        /// 정수 → float(가까운 쪽 반올림).
        explicit vec2(const ivec2& v);
        explicit vec2(const uvec2& v);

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

        void _repr(OStringStream& os) const;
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
        /// 정수 → float(가까운 쪽 반올림).
        explicit vec3(const ivec3& v);
        explicit vec3(const uvec3& v);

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

        void _repr(OStringStream& os) const;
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
        /// 정수 → float(가까운 쪽 반올림).
        explicit vec4(const ivec4& v);
        explicit vec4(const uvec4& v);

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

        void _repr(OStringStream& os) const;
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

    // ================================================================ 정수 벡터 ivec·uvec
    // ivec(int32_t)·uvec(uint32_t). 4칸은 16바이트 정렬 + 4칸 SIMD 연산, 2·3칸은 촘촘한 성분별 스칼라(vec2·vec3 와 같은 결정).
    // 덧셈·뺄셈·곱·부호 바꾸기는 2의 보수 감싸기(부호 있는 쪽도 UB 없이). 나눗셈·나머지는 칸마다 스칼라(SIMD 명령 없음):
    // 0 으로 나누면 디버그에서는 YR_DEBUG_ALERT 후 0, 릴리스는 검사 없이 하드웨어 그대로(x86 은 죽음). INT_MIN / -1 은 INT_MIN·나머지 0.
    // 시프트: n >= 32 면 왼쪽·논리 오른쪽은 0, 산술 오른쪽(ivec)은 부호로 채움. 오른쪽 시프트는 ivec 산술, uvec 논리.
    // float 벡터와는 이름 있는 변환 함수로만 오갑니다(truncToInt·roundToInt·floorToInt·ceilToInt·truncToUint, explicit vecN(ivecN)).
    namespace detail {
        template<class T> inline T wrapAdd(T a, T b) { return T(uint32_t(a) + uint32_t(b)); }
        template<class T> inline T wrapSub(T a, T b) { return T(uint32_t(a) - uint32_t(b)); }
        template<class T> inline T wrapMul(T a, T b) { return T(uint32_t(a) * uint32_t(b)); }
        inline int32_t shiftRight(int32_t a, uint32_t n) { return a >> (n >= 32 ? 31 : n); }
        inline uint32_t shiftRight(uint32_t a, uint32_t n) { return n >= 32 ? 0u : a >> n; }
        template<class T> inline T shiftLeft(T a, uint32_t n) { return n >= 32 ? T(0) : T(uint32_t(a) << n); }
        int32_t divInt(int32_t a, int32_t b);
        uint32_t divInt(uint32_t a, uint32_t b);
        int32_t modInt(int32_t a, int32_t b);
        uint32_t modInt(uint32_t a, uint32_t b);
        void div4(int32_t* out, const int32_t* a, const int32_t* b);
        void div4(uint32_t* out, const uint32_t* a, const uint32_t* b);
        void div4(int32_t* out, const int32_t* a, int32_t s);
        void div4(uint32_t* out, const uint32_t* a, uint32_t s);
        void mod4(int32_t* out, const int32_t* a, const int32_t* b);
        void mod4(uint32_t* out, const uint32_t* a, const uint32_t* b);
        void mod4(int32_t* out, const int32_t* a, int32_t s);
        void mod4(uint32_t* out, const uint32_t* a, uint32_t s);

        // ---------------------------------------------------------------- 2칸
        template<class T>
        struct IntVec2 {
            union {
                T entry[2];
                struct { T x, y; };
            };

            IntVec2() : entry{} {}
            explicit IntVec2(T a) : entry{ a, a } {}
            IntVec2(T vx, T vy) : entry{ vx, vy } {}
            explicit IntVec2(const T* p) : entry{ p[0], p[1] } {}

            IntVec2 operator+(const IntVec2& v) const { return { wrapAdd(x, v.x), wrapAdd(y, v.y) }; }
            IntVec2 operator-(const IntVec2& v) const { return { wrapSub(x, v.x), wrapSub(y, v.y) }; }
            IntVec2 operator*(const IntVec2& v) const { return { wrapMul(x, v.x), wrapMul(y, v.y) }; }
            IntVec2 operator/(const IntVec2& v) const { return { divInt(x, v.x), divInt(y, v.y) }; }
            IntVec2 operator%(const IntVec2& v) const { return { modInt(x, v.x), modInt(y, v.y) }; }
            IntVec2 operator+(T a) const { return { wrapAdd(x, a), wrapAdd(y, a) }; }
            IntVec2 operator-(T a) const { return { wrapSub(x, a), wrapSub(y, a) }; }
            IntVec2 operator*(T a) const { return { wrapMul(x, a), wrapMul(y, a) }; }
            IntVec2 operator/(T a) const { return { divInt(x, a), divInt(y, a) }; }
            IntVec2 operator%(T a) const { return { modInt(x, a), modInt(y, a) }; }
            IntVec2 operator&(const IntVec2& v) const { return { T(x & v.x), T(y & v.y) }; }
            IntVec2 operator|(const IntVec2& v) const { return { T(x | v.x), T(y | v.y) }; }
            IntVec2 operator^(const IntVec2& v) const { return { T(x ^ v.x), T(y ^ v.y) }; }
            IntVec2 operator<<(uint32_t n) const { return { shiftLeft(x, n), shiftLeft(y, n) }; }
            IntVec2 operator>>(uint32_t n) const { return { shiftRight(x, n), shiftRight(y, n) }; }
            IntVec2 operator-() const { return { wrapSub(T(0), x), wrapSub(T(0), y) }; }
            IntVec2 operator~() const { return { T(~x), T(~y) }; }
            friend IntVec2 operator+(T a, const IntVec2& v) { return v + a; }
            friend IntVec2 operator*(T a, const IntVec2& v) { return v * a; }
            friend IntVec2 operator-(T a, const IntVec2& v) { return { wrapSub(a, v.x), wrapSub(a, v.y) }; }
            IntVec2& operator+=(const IntVec2& v) { return *this = *this + v; }
            IntVec2& operator-=(const IntVec2& v) { return *this = *this - v; }
            IntVec2& operator*=(const IntVec2& v) { return *this = *this * v; }
            IntVec2& operator/=(const IntVec2& v) { return *this = *this / v; }
            IntVec2& operator%=(const IntVec2& v) { return *this = *this % v; }
            IntVec2& operator+=(T a) { return *this = *this + a; }
            IntVec2& operator-=(T a) { return *this = *this - a; }
            IntVec2& operator*=(T a) { return *this = *this * a; }
            IntVec2& operator/=(T a) { return *this = *this / a; }
            IntVec2& operator%=(T a) { return *this = *this % a; }
            IntVec2& operator&=(const IntVec2& v) { return *this = *this & v; }
            IntVec2& operator|=(const IntVec2& v) { return *this = *this | v; }
            IntVec2& operator^=(const IntVec2& v) { return *this = *this ^ v; }
            IntVec2& operator<<=(uint32_t n) { return *this = *this << n; }
            IntVec2& operator>>=(uint32_t n) { return *this = *this >> n; }

            bool operator==(const IntVec2& v) const { return x == v.x && y == v.y; }
            bool operator!=(const IntVec2& v) const { return !operator==(v); }
            T& operator[](size_t i) { return entry[i]; }
            const T& operator[](size_t i) const { return entry[i]; }
            /// 내적(감싸기).
            T dot(const IntVec2& v) const { return wrapAdd(wrapMul(x, v.x), wrapMul(y, v.y)); }
            T length2() const { return dot(*this); }

            /// [x y].
            void _repr(OStringStream& os) const;
        };

        // ---------------------------------------------------------------- 3칸
        template<class T>
        struct IntVec3 {
            union {
                T entry[3];
                struct { T x, y, z; };
            };

            IntVec3() : entry{} {}
            explicit IntVec3(T a) : entry{ a, a, a } {}
            IntVec3(T vx, T vy, T vz) : entry{ vx, vy, vz } {}
            explicit IntVec3(const T* p) : entry{ p[0], p[1], p[2] } {}
            IntVec3(const IntVec2<T>& v, T vz) : entry{ v.x, v.y, vz } {}

            IntVec3 operator+(const IntVec3& v) const { return { wrapAdd(x, v.x), wrapAdd(y, v.y), wrapAdd(z, v.z) }; }
            IntVec3 operator-(const IntVec3& v) const { return { wrapSub(x, v.x), wrapSub(y, v.y), wrapSub(z, v.z) }; }
            IntVec3 operator*(const IntVec3& v) const { return { wrapMul(x, v.x), wrapMul(y, v.y), wrapMul(z, v.z) }; }
            IntVec3 operator/(const IntVec3& v) const { return { divInt(x, v.x), divInt(y, v.y), divInt(z, v.z) }; }
            IntVec3 operator%(const IntVec3& v) const { return { modInt(x, v.x), modInt(y, v.y), modInt(z, v.z) }; }
            IntVec3 operator+(T a) const { return { wrapAdd(x, a), wrapAdd(y, a), wrapAdd(z, a) }; }
            IntVec3 operator-(T a) const { return { wrapSub(x, a), wrapSub(y, a), wrapSub(z, a) }; }
            IntVec3 operator*(T a) const { return { wrapMul(x, a), wrapMul(y, a), wrapMul(z, a) }; }
            IntVec3 operator/(T a) const { return { divInt(x, a), divInt(y, a), divInt(z, a) }; }
            IntVec3 operator%(T a) const { return { modInt(x, a), modInt(y, a), modInt(z, a) }; }
            IntVec3 operator&(const IntVec3& v) const { return { T(x & v.x), T(y & v.y), T(z & v.z) }; }
            IntVec3 operator|(const IntVec3& v) const { return { T(x | v.x), T(y | v.y), T(z | v.z) }; }
            IntVec3 operator^(const IntVec3& v) const { return { T(x ^ v.x), T(y ^ v.y), T(z ^ v.z) }; }
            IntVec3 operator<<(uint32_t n) const { return { shiftLeft(x, n), shiftLeft(y, n), shiftLeft(z, n) }; }
            IntVec3 operator>>(uint32_t n) const { return { shiftRight(x, n), shiftRight(y, n), shiftRight(z, n) }; }
            IntVec3 operator-() const { return { wrapSub(T(0), x), wrapSub(T(0), y), wrapSub(T(0), z) }; }
            IntVec3 operator~() const { return { T(~x), T(~y), T(~z) }; }
            friend IntVec3 operator+(T a, const IntVec3& v) { return v + a; }
            friend IntVec3 operator*(T a, const IntVec3& v) { return v * a; }
            friend IntVec3 operator-(T a, const IntVec3& v) { return { wrapSub(a, v.x), wrapSub(a, v.y), wrapSub(a, v.z) }; }
            IntVec3& operator+=(const IntVec3& v) { return *this = *this + v; }
            IntVec3& operator-=(const IntVec3& v) { return *this = *this - v; }
            IntVec3& operator*=(const IntVec3& v) { return *this = *this * v; }
            IntVec3& operator/=(const IntVec3& v) { return *this = *this / v; }
            IntVec3& operator%=(const IntVec3& v) { return *this = *this % v; }
            IntVec3& operator+=(T a) { return *this = *this + a; }
            IntVec3& operator-=(T a) { return *this = *this - a; }
            IntVec3& operator*=(T a) { return *this = *this * a; }
            IntVec3& operator/=(T a) { return *this = *this / a; }
            IntVec3& operator%=(T a) { return *this = *this % a; }
            IntVec3& operator&=(const IntVec3& v) { return *this = *this & v; }
            IntVec3& operator|=(const IntVec3& v) { return *this = *this | v; }
            IntVec3& operator^=(const IntVec3& v) { return *this = *this ^ v; }
            IntVec3& operator<<=(uint32_t n) { return *this = *this << n; }
            IntVec3& operator>>=(uint32_t n) { return *this = *this >> n; }

            bool operator==(const IntVec3& v) const { return x == v.x && y == v.y && z == v.z; }
            bool operator!=(const IntVec3& v) const { return !operator==(v); }
            T& operator[](size_t i) { return entry[i]; }
            const T& operator[](size_t i) const { return entry[i]; }
            /// 내적(감싸기).
            T dot(const IntVec3& v) const { return wrapAdd(wrapAdd(wrapMul(x, v.x), wrapMul(y, v.y)), wrapMul(z, v.z)); }
            T length2() const { return dot(*this); }

            /// [x y z].
            void _repr(OStringStream& os) const;
        };

        // ---------------------------------------------------------------- 4칸(SIMD)
        template<class T>
        struct alignas(16) IntVec4 {
            union {
                T entry[4];
                struct { T x, y, z, w; };
            };

            IntVec4() : entry{} {}
            explicit IntVec4(T a) { simd::set4(entry, a); }
            IntVec4(T vx, T vy, T vz, T vw) { simd::set4(entry, vx, vy, vz, vw); }
            /// 앞 4칸을 읽습니다(정렬 무관).
            explicit IntVec4(const T* p) { simd::loadu4(entry, p); }
            IntVec4(const IntVec3<T>& v, T vw) { simd::set4(entry, v.x, v.y, v.z, vw); }
            IntVec4(const IntVec2<T>& v, T vz, T vw) { simd::set4(entry, v.x, v.y, vz, vw); }

            IntVec4 operator+(const IntVec4& v) const { IntVec4 r; simd::add4(r.entry, entry, v.entry); return r; }
            IntVec4 operator-(const IntVec4& v) const { IntVec4 r; simd::sub4(r.entry, entry, v.entry); return r; }
            IntVec4 operator*(const IntVec4& v) const { IntVec4 r; simd::mul4(r.entry, entry, v.entry); return r; }
            IntVec4 operator/(const IntVec4& v) const { IntVec4 r; div4(r.entry, entry, v.entry); return r; }
            IntVec4 operator%(const IntVec4& v) const { IntVec4 r; mod4(r.entry, entry, v.entry); return r; }
            IntVec4 operator+(T a) const { IntVec4 r; simd::add4(r.entry, entry, a); return r; }
            IntVec4 operator-(T a) const { IntVec4 r; simd::sub4(r.entry, entry, a); return r; }
            IntVec4 operator*(T a) const { IntVec4 r; simd::mul4(r.entry, entry, a); return r; }
            IntVec4 operator/(T a) const { IntVec4 r; div4(r.entry, entry, a); return r; }
            IntVec4 operator%(T a) const { IntVec4 r; mod4(r.entry, entry, a); return r; }
            /// 미리 셈한 제수(spec-15). 결과는 operator/(T)·%(T) 와 같고 0 제수만 다름(몫 0·나머지 그대로).
            IntVec4 operator/(const ConstDivisor<T>& d) const { IntVec4 r; simd::div4(r.entry, entry, d); return r; }
            IntVec4 operator%(const ConstDivisor<T>& d) const { IntVec4 r; simd::mod4(r.entry, entry, d); return r; }
            IntVec4 operator&(const IntVec4& v) const { IntVec4 r; simd::and4(r.entry, entry, v.entry); return r; }
            IntVec4 operator|(const IntVec4& v) const { IntVec4 r; simd::or4(r.entry, entry, v.entry); return r; }
            IntVec4 operator^(const IntVec4& v) const { IntVec4 r; simd::xor4(r.entry, entry, v.entry); return r; }
            IntVec4 operator<<(uint32_t n) const { IntVec4 r; simd::shl4(r.entry, entry, n); return r; }
            IntVec4 operator>>(uint32_t n) const { IntVec4 r; simd::shr4(r.entry, entry, n); return r; }
            IntVec4 operator-() const { IntVec4 r; simd::neg4(r.entry, entry); return r; }
            IntVec4 operator~() const { IntVec4 r; simd::not4(r.entry, entry); return r; }
            friend IntVec4 operator+(T a, const IntVec4& v) { return v + a; }
            friend IntVec4 operator*(T a, const IntVec4& v) { return v * a; }
            friend IntVec4 operator-(T a, const IntVec4& v) { return IntVec4(a) - v; }
            IntVec4& operator+=(const IntVec4& v) { simd::add4(entry, entry, v.entry); return *this; }
            IntVec4& operator-=(const IntVec4& v) { simd::sub4(entry, entry, v.entry); return *this; }
            IntVec4& operator*=(const IntVec4& v) { simd::mul4(entry, entry, v.entry); return *this; }
            IntVec4& operator/=(const IntVec4& v) { div4(entry, entry, v.entry); return *this; }
            IntVec4& operator%=(const IntVec4& v) { mod4(entry, entry, v.entry); return *this; }
            IntVec4& operator+=(T a) { simd::add4(entry, entry, a); return *this; }
            IntVec4& operator-=(T a) { simd::sub4(entry, entry, a); return *this; }
            IntVec4& operator*=(T a) { simd::mul4(entry, entry, a); return *this; }
            IntVec4& operator/=(T a) { div4(entry, entry, a); return *this; }
            IntVec4& operator%=(T a) { mod4(entry, entry, a); return *this; }
            IntVec4& operator/=(const ConstDivisor<T>& d) { simd::div4(entry, entry, d); return *this; }
            IntVec4& operator%=(const ConstDivisor<T>& d) { simd::mod4(entry, entry, d); return *this; }
            IntVec4& operator&=(const IntVec4& v) { simd::and4(entry, entry, v.entry); return *this; }
            IntVec4& operator|=(const IntVec4& v) { simd::or4(entry, entry, v.entry); return *this; }
            IntVec4& operator^=(const IntVec4& v) { simd::xor4(entry, entry, v.entry); return *this; }
            IntVec4& operator<<=(uint32_t n) { simd::shl4(entry, entry, n); return *this; }
            IntVec4& operator>>=(uint32_t n) { simd::shr4(entry, entry, n); return *this; }

            bool operator==(const IntVec4& v) const { return simd::equal4(entry, v.entry); }
            bool operator!=(const IntVec4& v) const { return !operator==(v); }
            T& operator[](size_t i) { return entry[i]; }
            const T& operator[](size_t i) const { return entry[i]; }
            /// 내적(감싸기).
            T dot(const IntVec4& v) const { return simd::dot4<4>(entry, v.entry); }
            T length2() const { return dot(*this); }

            /// [x y z w].
            void _repr(OStringStream& os) const;
        };
    }

    static_assert(sizeof(ivec2) == 8 && sizeof(ivec3) == 12 && sizeof(uvec2) == 8 && sizeof(uvec3) == 12, "ivec2·3·uvec2·3 는 촘촘");
    static_assert(sizeof(ivec4) == 16 && alignof(ivec4) == 16 && sizeof(uvec4) == 16 && alignof(uvec4) == 16, "ivec4·uvec4 는 16바이트 정렬");

    // ---------------------------------------------------------------- 자유 함수
    template<class T> detail::IntVec2<T> min(const detail::IntVec2<T>& a, const detail::IntVec2<T>& b) { return { b.x < a.x ? b.x : a.x, b.y < a.y ? b.y : a.y }; }
    template<class T> detail::IntVec2<T> max(const detail::IntVec2<T>& a, const detail::IntVec2<T>& b) { return { a.x < b.x ? b.x : a.x, a.y < b.y ? b.y : a.y }; }
    template<class T> detail::IntVec3<T> min(const detail::IntVec3<T>& a, const detail::IntVec3<T>& b) { return { b.x < a.x ? b.x : a.x, b.y < a.y ? b.y : a.y, b.z < a.z ? b.z : a.z }; }
    template<class T> detail::IntVec3<T> max(const detail::IntVec3<T>& a, const detail::IntVec3<T>& b) { return { a.x < b.x ? b.x : a.x, a.y < b.y ? b.y : a.y, a.z < b.z ? b.z : a.z }; }
    template<class T> detail::IntVec4<T> min(const detail::IntVec4<T>& a, const detail::IntVec4<T>& b) { detail::IntVec4<T> r; simd::min4(r.entry, a.entry, b.entry); return r; }
    template<class T> detail::IntVec4<T> max(const detail::IntVec4<T>& a, const detail::IntVec4<T>& b) { detail::IntVec4<T> r; simd::max4(r.entry, a.entry, b.entry); return r; }
    /// INT_MIN 은 그대로(감싸기).
    inline ivec2 abs(const ivec2& v) { return { v.x < 0 ? detail::wrapSub(0, v.x) : v.x, v.y < 0 ? detail::wrapSub(0, v.y) : v.y }; }
    inline ivec3 abs(const ivec3& v) { return { v.x < 0 ? detail::wrapSub(0, v.x) : v.x, v.y < 0 ? detail::wrapSub(0, v.y) : v.y, v.z < 0 ? detail::wrapSub(0, v.z) : v.z }; }
    inline ivec4 abs(const ivec4& v) { ivec4 r; simd::abs4(r.entry, v.entry); return r; }

    // float → 정수(포화: int 는 INT_MIN~INT_MAX, uint 는 0~UINT_MAX, NaN 은 0). 2·3칸은 4칸 판으로 계산.
    inline ivec4 truncToInt(const vec4& v) { ivec4 r; simd::truncToInt4(r.entry, v.entry); return r; }
    /// 가까운 쪽, 반이면 짝수(기본 반올림 모드 기준).
    inline ivec4 roundToInt(const vec4& v) { ivec4 r; simd::roundToInt4(r.entry, v.entry); return r; }
    inline ivec4 floorToInt(const vec4& v) { ivec4 r; simd::floorToInt4(r.entry, v.entry); return r; }
    inline ivec4 ceilToInt(const vec4& v) { ivec4 r; simd::ceilToInt4(r.entry, v.entry); return r; }
    inline uvec4 truncToUint(const vec4& v) { uvec4 r; simd::truncToUint4(r.entry, v.entry); return r; }
    inline ivec3 truncToInt(const vec3& v) { const ivec4 r = truncToInt(vec4(v, 0.0f)); return { r.x, r.y, r.z }; }
    inline ivec3 roundToInt(const vec3& v) { const ivec4 r = roundToInt(vec4(v, 0.0f)); return { r.x, r.y, r.z }; }
    inline ivec3 floorToInt(const vec3& v) { const ivec4 r = floorToInt(vec4(v, 0.0f)); return { r.x, r.y, r.z }; }
    inline ivec3 ceilToInt(const vec3& v) { const ivec4 r = ceilToInt(vec4(v, 0.0f)); return { r.x, r.y, r.z }; }
    inline uvec3 truncToUint(const vec3& v) { const uvec4 r = truncToUint(vec4(v, 0.0f)); return { r.x, r.y, r.z }; }
    inline ivec2 truncToInt(const vec2& v) { const ivec4 r = truncToInt(vec4(v, 0.0f, 0.0f)); return { r.x, r.y }; }
    inline ivec2 roundToInt(const vec2& v) { const ivec4 r = roundToInt(vec4(v, 0.0f, 0.0f)); return { r.x, r.y }; }
    inline ivec2 floorToInt(const vec2& v) { const ivec4 r = floorToInt(vec4(v, 0.0f, 0.0f)); return { r.x, r.y }; }
    inline ivec2 ceilToInt(const vec2& v) { const ivec4 r = ceilToInt(vec4(v, 0.0f, 0.0f)); return { r.x, r.y }; }
    inline uvec2 truncToUint(const vec2& v) { const uvec4 r = truncToUint(vec4(v, 0.0f, 0.0f)); return { r.x, r.y }; }

    // 정수 → float(가까운 쪽 반올림 — 2^24 를 넘으면 정확하지 않을 수 있음).
    inline vec4::vec4(const ivec4& v) { simd::toFloat4(entry, v.entry); }
    inline vec4::vec4(const uvec4& v) { simd::toFloat4(entry, v.entry); }
    inline vec3::vec3(const ivec3& v) : entry{ float(v.x), float(v.y), float(v.z) } {}
    inline vec3::vec3(const uvec3& v) : entry{ float(v.x), float(v.y), float(v.z) } {}
    inline vec2::vec2(const ivec2& v) : entry{ float(v.x), float(v.y) } {}
    inline vec2::vec2(const uvec2& v) : entry{ float(v.x), float(v.y) } {}

    // ================================================================ 4x4 행렬 핵심
    // float[16](16바이트 정렬)을 받는 함수. 저장을 행 우선으로 보고 계산합니다(m[r*4+c] = r행 c열).
    // rmat4 는 그대로 부르고, cmat4 는 저장이 전치라서 인자 순서를 바꿔 부릅니다(det·역행렬·전치는 전치해도 성립해 그대로).
    // out 은 입력과 같은 자리여도 됩니다.
    namespace detail {
        /// out = v(행벡터) × m. m 의 행들을 v 의 칸으로 선형결합합니다(칸마다 더하는 순서는 dot4<4> 와 같음).
        /// v 의 칸은 v 를 한 번 올린 뒤 swizzle 로 퍼뜨립니다. 칸을 스칼라로 읽으면 MSVC 가 칸마다 따로 로드해
        /// 독립 처리량이 37% 떨어졌음(SSE2 에는 메모리 브로드캐스트가 없음 — 측정).
        inline void mulVecMat44(float* out, const float* v, const float* m) {
            alignas(16) float b0[4], b1[4], b2[4], b3[4];
            simd::swizzle4<Swizzle::X, Swizzle::X, Swizzle::X, Swizzle::X>(b0, v);
            simd::swizzle4<Swizzle::Y, Swizzle::Y, Swizzle::Y, Swizzle::Y>(b1, v);
            simd::swizzle4<Swizzle::Z, Swizzle::Z, Swizzle::Z, Swizzle::Z>(b2, v);
            simd::swizzle4<Swizzle::W, Swizzle::W, Swizzle::W, Swizzle::W>(b3, v);
            simd::mul4(b0, m, b0);
            simd::mul4(b1, m + 4, b1);
            simd::mul4(b2, m + 8, b2);
            simd::mul4(b3, m + 12, b3);
            simd::add4(b0, b0, b1);
            simd::add4(b2, b2, b3);
            simd::add4(out, b0, b2);
        }
        /// out = a × b. 결과의 i 행 = (a 의 i 행) × b.
        inline void mul44(float* out, const float* a, const float* b) {
            alignas(16) float r[16];
            for (int i = 0; i < 4; ++i) { mulVecMat44(r + i * 4, a + i * 4, b); }
            std::memcpy(out, r, sizeof(r));
        }
        /// out = m × v(열벡터).
        inline void mulMatVec44(float* out, const float* m, const float* v) { simd::dot4x4(out, m, v); }
        /// out = a × bᵀ. b 를 SIMD 로 전치한 뒤 선형결합 곱(mul44)을 합니다.
        /// 행마다 내적(dot4x4 4번) 꼴은 전치가 필요 없지만 이것보다 3~9% 느렸음(측정).
        inline void mulNT44(float* out, const float* a, const float* b) {
            alignas(16) float bt[16];
            simd::transpose4x4(bt, b);
            alignas(16) float r[16];
            for (int i = 0; i < 4; ++i) { mulVecMat44(r + i * 4, a + i * 4, bt); }
            std::memcpy(out, r, sizeof(r));
        }
        /// out = (a 의 L 열) × b. a 의 각 행에서 L 칸을 퍼뜨려 b 의 행들을 선형결합합니다.
        template<Swizzle L>
        inline void mulColVecMat44(float* out, const float* a, const float* b) {
            alignas(16) float b0[4], b1[4], b2[4], b3[4];
            simd::swizzle4<L, L, L, L>(b0, a);
            simd::swizzle4<L, L, L, L>(b1, a + 4);
            simd::swizzle4<L, L, L, L>(b2, a + 8);
            simd::swizzle4<L, L, L, L>(b3, a + 12);
            simd::mul4(b0, b, b0);
            simd::mul4(b1, b + 4, b1);
            simd::mul4(b2, b + 8, b2);
            simd::mul4(b3, b + 12, b3);
            simd::add4(b0, b0, b1);
            simd::add4(b2, b2, b3);
            simd::add4(out, b0, b2);
        }
        /// out = aᵀ × b. 결과의 i 행 = (a 의 i 열) × b — 퍼뜨리기 16번으로 mul44 와 같은 비용, 전치 없음.
        inline void mulTN44(float* out, const float* a, const float* b) {
            alignas(16) float r[16];
            mulColVecMat44<Swizzle::X>(r, a, b);
            mulColVecMat44<Swizzle::Y>(r + 4, a, b);
            mulColVecMat44<Swizzle::Z>(r + 8, a, b);
            mulColVecMat44<Swizzle::W>(r + 12, a, b);
            std::memcpy(out, r, sizeof(r));
        }
        inline void transpose44(float* out, const float* m) { simd::transpose4x4(out, m); }
        float det44(const float* m);
        /// 역행렬. 행렬식이 0 이거나 유한하지 않으면 false, out 은 건드리지 않습니다.
        bool inverse44(float* out, const float* m);
        /// 아핀 변환의 역행렬. 마지막 행은 읽지 않고 0 0 0 1 로 보며, 결과의 마지막 행도 정확히 0 0 0 1 입니다.
        /// colMajor 면 저장을 열 우선으로 봅니다(마지막 행이 저장 기준으로는 마지막 열이라 이것만 순서를 알아야 함).
        /// 왼쪽 위 3x3 의 행렬식이 0 이거나 유한하지 않으면 false, out 은 건드리지 않습니다.
        bool affineInverse44(float* out, const float* m, bool colMajor);

        // ---------------------------------------------------------------- 3x3
        // float[12](16바이트 정렬): 행마다 4칸, 넷째 칸은 패딩(0 유지). 행 우선 기준으로 계산하고 cmat3 는 인자 순서를 바꿔 부릅니다.
        // 입력이 유한하면 결과의 패딩 칸도 0 입니다. out 은 입력과 같은 자리여도 됩니다.

        /// out = v(행벡터, 앞 3칸) × m. m 의 세 행을 v 의 x·y·z 로 선형결합(더하는 순서 (x+y)+z).
        inline void mulVecMat33(float* out, const float* v, const float* m) {
            alignas(16) float b0[4], b1[4], b2[4];
            simd::swizzle4<Swizzle::X, Swizzle::X, Swizzle::X, Swizzle::X>(b0, v);
            simd::swizzle4<Swizzle::Y, Swizzle::Y, Swizzle::Y, Swizzle::Y>(b1, v);
            simd::swizzle4<Swizzle::Z, Swizzle::Z, Swizzle::Z, Swizzle::Z>(b2, v);
            simd::mul4(b0, m, b0);
            simd::mul4(b1, m + 4, b1);
            simd::mul4(b2, m + 8, b2);
            simd::add4(b0, b0, b1);
            simd::add4(out, b0, b2);
        }
        /// out = a × b. 결과의 i 행 = (a 의 i 행) × b.
        inline void mul33(float* out, const float* a, const float* b) {
            alignas(16) float r[12];
            for (int i = 0; i < 3; ++i) { mulVecMat33(r + i * 4, a + i * 4, b); }
            std::memcpy(out, r, sizeof(r));
        }
        /// out = m × v(열벡터). 결과 넷째 칸은 0.
        inline void mulMatVec33(float* out, const float* m, const float* v) { simd::dot4x3(out, m, v); }
        inline void transpose33(float* out, const float* m) { simd::transpose3x3(out, m); }
        /// out = a × bᵀ. b 를 전치한 뒤 선형결합 곱.
        inline void mulNT33(float* out, const float* a, const float* b) {
            alignas(16) float bt[12];
            simd::transpose3x3(bt, b);
            mul33(out, a, bt);
        }
        /// out = (a 의 L 열) × b.
        template<Swizzle L>
        inline void mulColVecMat33(float* out, const float* a, const float* b) {
            alignas(16) float b0[4], b1[4], b2[4];
            simd::swizzle4<L, L, L, L>(b0, a);
            simd::swizzle4<L, L, L, L>(b1, a + 4);
            simd::swizzle4<L, L, L, L>(b2, a + 8);
            simd::mul4(b0, b, b0);
            simd::mul4(b1, b + 4, b1);
            simd::mul4(b2, b + 8, b2);
            simd::add4(b0, b0, b1);
            simd::add4(out, b0, b2);
        }
        /// out = aᵀ × b. 전치 없음.
        inline void mulTN33(float* out, const float* a, const float* b) {
            alignas(16) float r[12];
            mulColVecMat33<Swizzle::X>(r, a, b);
            mulColVecMat33<Swizzle::Y>(r + 4, a, b);
            mulColVecMat33<Swizzle::Z>(r + 8, a, b);
            std::memcpy(out, r, sizeof(r));
        }
        float det33(const float* m);
        /// 역행렬. 행렬식이 0 이거나 유한하지 않으면 false, out 은 건드리지 않습니다. 결과의 패딩 칸은 0.
        bool inverse33(float* out, const float* m);
        /// 2D 아핀 변환(동차 3x3)의 역행렬. 마지막 행은 읽지 않고 0 0 1 로 보며, 결과의 마지막 행도 정확히 0 0 1(패딩 0)입니다.
        /// colMajor 면 저장을 열 우선으로 봅니다. 왼쪽 위 2x2 의 행렬식이 0 이거나 유한하지 않으면 false, out 은 건드리지 않습니다.
        bool affineInverse33(float* out, const float* m, bool colMajor);
    }

    struct cmat4;
    struct rmat3;
    struct cmat3;
    struct quat;
    struct complex;

    // ================================================================ rmat4
    /// 행 우선 저장 4x4 행렬. 한 행이 16바이트 한 덩어리입니다.
    struct alignas(16) rmat4 {
        union {
            float entry[16];
            /// _행열(1부터). 저장 순서 그대로.
            struct { float _11, _12, _13, _14, _21, _22, _23, _24, _31, _32, _33, _34, _41, _42, _43, _44; };
        };

        /// 단위행렬.
        rmat4() : entry{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } {}
        /// 성분을 수학 순서(1행 왼쪽부터)로 받습니다.
        rmat4(float m11, float m12, float m13, float m14, float m21, float m22, float m23, float m24,
              float m31, float m32, float m33, float m34, float m41, float m42, float m43, float m44)
            : entry{ m11, m12, m13, m14, m21, m22, m23, m24, m31, m32, m33, m34, m41, m42, m43, m44 } {}
        /// 저장 순서(행 우선)대로 16칸을 읽습니다(정렬 무관).
        explicit rmat4(const float* p) { for (int i = 0; i < 4; ++i) { simd::loadu4(entry + i * 4, p + i * 4); } }
        /// 같은 행렬을 행 우선 저장으로.
        explicit rmat4(const cmat4& m);
        /// 왼쪽 위에 m, 마지막 행·열은 0 0 0 1.
        explicit rmat4(const rmat3& m);

        /// r 행 c 열(0부터).
        float& at(size_t r, size_t c) { return entry[r * 4 + c]; }
        const float& at(size_t r, size_t c) const { return entry[r * 4 + c]; }
        vec4 row(size_t i) const { return vec4(entry + i * 4); }
        vec4 col(size_t i) const { return vec4(entry[i], entry[4 + i], entry[8 + i], entry[12 + i]); }

        rmat4& operator+=(const rmat4& m) { for (int i = 0; i < 16; i += 4) { simd::add4(entry + i, entry + i, m.entry + i); } return *this; }
        rmat4& operator-=(const rmat4& m) { for (int i = 0; i < 16; i += 4) { simd::sub4(entry + i, entry + i, m.entry + i); } return *this; }
        rmat4& operator*=(float a) { for (int i = 0; i < 16; i += 4) { simd::mul4(entry + i, entry + i, a); } return *this; }
        rmat4& operator/=(float a) { for (int i = 0; i < 16; i += 4) { simd::div4(entry + i, entry + i, a); } return *this; }
        rmat4& operator*=(const rmat4& m) { detail::mul44(entry, entry, m.entry); return *this; }
        rmat4 operator+(const rmat4& m) const { rmat4 r(*this); return r += m; }
        rmat4 operator-(const rmat4& m) const { rmat4 r(*this); return r -= m; }
        rmat4 operator*(float a) const { rmat4 r(*this); return r *= a; }
        rmat4 operator/(float a) const { rmat4 r(*this); return r /= a; }
        rmat4 operator-() const { rmat4 r; for (int i = 0; i < 16; i += 4) { simd::neg4(r.entry + i, entry + i); } return r; }
        friend rmat4 operator*(float a, const rmat4& m) { return m * a; }
        rmat4 operator*(const rmat4& m) const { rmat4 r; detail::mul44(r.entry, entry, m.entry); return r; }
        /// M × v(열벡터).
        vec4 operator*(const vec4& v) const { vec4 r; detail::mulMatVec44(r.entry, entry, v.entry); return r; }
        /// v(행벡터) × M.
        friend vec4 operator*(const vec4& v, const rmat4& m) { vec4 r; detail::mulVecMat44(r.entry, v.entry, m.entry); return r; }

        /// 칸마다 |차| <= float 엡실론.
        bool operator==(const rmat4& m) const {
            for (int i = 0; i < 16; i += 4) { if (!simd::nearEqual4<4>(entry + i, m.entry + i, detail::VEC_EPSILON)) { return false; } }
            return true;
        }
        bool operator!=(const rmat4& m) const { return !operator==(m); }

        rmat4 transpose() const { rmat4 r; detail::transpose44(r.entry, entry); return r; }
        float det() const { return detail::det44(entry); }
        float trace() const { return _11 + _22 + _33 + _44; }
        /// 행렬식이 0 이거나 유한하지 않으면 false, out 은 그대로. out 은 자기 자신이어도 됩니다.
        bool inverse(rmat4* out) const { return detail::inverse44(out->entry, entry); }
        /// 아핀 변환(마지막 행 0 0 0 1 로 간주, 읽지 않음)의 역행렬. 왼쪽 위 3x3 이 특이면 false.
        bool affineInverse(rmat4* out) const { return detail::affineInverse44(out->entry, entry, false); }
        /// 법선 행렬: 왼쪽 위 3x3 의 역전치. 3x3 이 특이면 false, out 은 그대로.
        bool normalMatrix(rmat3* out) const;
        /// 같은 저장을 열 우선으로 읽은 것 = 이 행렬의 전치(복사 없음). 섞인 곱 mul<R> 과 함께 쓰면 전치를 구하지 않고 Aᵀ×B 등을 계산합니다.
        const cmat4& asTransposed() const;

        static rmat4 translate(float x, float y, float z) { return { 1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z, 0, 0, 0, 1 }; }
        static rmat4 translate(const vec3& t) { return translate(t.x, t.y, t.z); }
        static rmat4 scale(float x, float y, float z) { return { x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1 }; }
        static rmat4 scale(const vec3& s) { return scale(s.x, s.y, s.z); }
        /// 단위 사원수 q 의 회전.
        static rmat4 rotate(const quat& q);
        /// axis(정규화함) 둘레로 angle(라디안) 회전.
        static rmat4 rotate(const vec3& axis, float angle);
        /// T × R × S(크기 → 회전 → 이동). q 는 단위 사원수.
        static rmat4 TRS(const vec3& t, const quat& q, const vec3& s);
        /// TRS 의 역행렬 S⁻¹ × Rᵀ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static rmat4 iTRS(const vec3& t, const quat& q, const vec3& s);
        /// T × R × H × S(크기 → 전단 → 회전 → 이동). H 는 대각 1 인 상삼각 [1 xy xz; 0 1 yz; 0 0 1]
        /// (shear = (xy, xz, yz): y 축이 x 쪽으로 xy, z 축이 x 쪽으로 xz·y 쪽으로 yz 만큼 기움). decompose 의 짝입니다.
        static rmat4 TRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s);
        /// TRHS 의 역행렬 S⁻¹ × H⁻¹ × Rᵀ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static rmat4 iTRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s);

        /// 수학 순서로 한 행씩: [[_11 _12 _13 _14] [_21 ...] ...].
        void _repr(OStringStream& os) const;
    };

    // ================================================================ cmat4
    /// 열 우선 저장 4x4 행렬. 한 열이 16바이트 한 덩어리입니다(GLSL·SPIR-V 기본 배치).
    /// 수학적 의미(성분 이름·생성자·곱의 방향)는 rmat4 와 같고 저장 자리만 다릅니다.
    struct alignas(16) cmat4 {
        union {
            float entry[16];
            /// _행열(1부터). 저장은 열 우선이라 _11, _21, _31, _41, _12, ... 순서.
            struct { float _11, _21, _31, _41, _12, _22, _32, _42, _13, _23, _33, _43, _14, _24, _34, _44; };
        };

        /// 단위행렬.
        cmat4() : entry{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } {}
        /// 성분을 수학 순서(1행 왼쪽부터)로 받습니다. 저장은 열 우선으로 바꿔 넣습니다.
        cmat4(float m11, float m12, float m13, float m14, float m21, float m22, float m23, float m24,
              float m31, float m32, float m33, float m34, float m41, float m42, float m43, float m44)
            : entry{ m11, m21, m31, m41, m12, m22, m32, m42, m13, m23, m33, m43, m14, m24, m34, m44 } {}
        /// 저장 순서(열 우선)대로 16칸을 읽습니다(정렬 무관).
        explicit cmat4(const float* p) { for (int i = 0; i < 4; ++i) { simd::loadu4(entry + i * 4, p + i * 4); } }
        /// 같은 행렬을 열 우선 저장으로.
        explicit cmat4(const rmat4& m) { detail::transpose44(entry, m.entry); }
        /// 왼쪽 위에 m, 마지막 행·열은 0 0 0 1.
        explicit cmat4(const cmat3& m);

        /// r 행 c 열(0부터).
        float& at(size_t r, size_t c) { return entry[c * 4 + r]; }
        const float& at(size_t r, size_t c) const { return entry[c * 4 + r]; }
        vec4 row(size_t i) const { return vec4(entry[i], entry[4 + i], entry[8 + i], entry[12 + i]); }
        vec4 col(size_t i) const { return vec4(entry + i * 4); }

        cmat4& operator+=(const cmat4& m) { for (int i = 0; i < 16; i += 4) { simd::add4(entry + i, entry + i, m.entry + i); } return *this; }
        cmat4& operator-=(const cmat4& m) { for (int i = 0; i < 16; i += 4) { simd::sub4(entry + i, entry + i, m.entry + i); } return *this; }
        cmat4& operator*=(float a) { for (int i = 0; i < 16; i += 4) { simd::mul4(entry + i, entry + i, a); } return *this; }
        cmat4& operator/=(float a) { for (int i = 0; i < 16; i += 4) { simd::div4(entry + i, entry + i, a); } return *this; }
        // 저장이 전치라 (AB)ᵀ = BᵀAᵀ: 행 우선 핵심에 인자를 바꿔 넣음.
        cmat4& operator*=(const cmat4& m) { detail::mul44(entry, m.entry, entry); return *this; }
        cmat4 operator+(const cmat4& m) const { cmat4 r(*this); return r += m; }
        cmat4 operator-(const cmat4& m) const { cmat4 r(*this); return r -= m; }
        cmat4 operator*(float a) const { cmat4 r(*this); return r *= a; }
        cmat4 operator/(float a) const { cmat4 r(*this); return r /= a; }
        cmat4 operator-() const { cmat4 r; for (int i = 0; i < 16; i += 4) { simd::neg4(r.entry + i, entry + i); } return r; }
        friend cmat4 operator*(float a, const cmat4& m) { return m * a; }
        cmat4 operator*(const cmat4& m) const { cmat4 r; detail::mul44(r.entry, m.entry, entry); return r; }
        /// M × v(열벡터). 저장 기준으로는 열들의 선형결합.
        vec4 operator*(const vec4& v) const { vec4 r; detail::mulVecMat44(r.entry, v.entry, entry); return r; }
        /// v(행벡터) × M. 저장 기준으로는 열마다 내적.
        friend vec4 operator*(const vec4& v, const cmat4& m) { vec4 r; detail::mulMatVec44(r.entry, m.entry, v.entry); return r; }

        /// 칸마다 |차| <= float 엡실론.
        bool operator==(const cmat4& m) const {
            for (int i = 0; i < 16; i += 4) { if (!simd::nearEqual4<4>(entry + i, m.entry + i, detail::VEC_EPSILON)) { return false; } }
            return true;
        }
        bool operator!=(const cmat4& m) const { return !operator==(m); }

        cmat4 transpose() const { cmat4 r; detail::transpose44(r.entry, entry); return r; }
        float det() const { return detail::det44(entry); }
        float trace() const { return _11 + _22 + _33 + _44; }
        /// 행렬식이 0 이거나 유한하지 않으면 false, out 은 그대로. out 은 자기 자신이어도 됩니다.
        bool inverse(cmat4* out) const { return detail::inverse44(out->entry, entry); }
        /// 아핀 변환(마지막 행 0 0 0 1 로 간주, 읽지 않음)의 역행렬. 왼쪽 위 3x3 이 특이면 false.
        bool affineInverse(cmat4* out) const { return detail::affineInverse44(out->entry, entry, true); }
        /// 법선 행렬: 왼쪽 위 3x3 의 역전치. 3x3 이 특이면 false, out 은 그대로.
        bool normalMatrix(cmat3* out) const;
        /// 같은 저장을 행 우선으로 읽은 것 = 이 행렬의 전치(복사 없음). 섞인 곱 mul<R> 과 함께 쓰면 전치를 구하지 않고 Aᵀ×B 등을 계산합니다.
        const rmat4& asTransposed() const;

        static cmat4 translate(float x, float y, float z) { return { 1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z, 0, 0, 0, 1 }; }
        static cmat4 translate(const vec3& t) { return translate(t.x, t.y, t.z); }
        static cmat4 scale(float x, float y, float z) { return { x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1 }; }
        static cmat4 scale(const vec3& s) { return scale(s.x, s.y, s.z); }
        /// 단위 사원수 q 의 회전.
        static cmat4 rotate(const quat& q);
        /// axis(정규화함) 둘레로 angle(라디안) 회전.
        static cmat4 rotate(const vec3& axis, float angle);
        /// T × R × S(크기 → 회전 → 이동). q 는 단위 사원수.
        static cmat4 TRS(const vec3& t, const quat& q, const vec3& s);
        /// TRS 의 역행렬 S⁻¹ × Rᵀ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static cmat4 iTRS(const vec3& t, const quat& q, const vec3& s);
        /// T × R × H × S(크기 → 전단 → 회전 → 이동). H 는 대각 1 인 상삼각 [1 xy xz; 0 1 yz; 0 0 1]
        /// (shear = (xy, xz, yz): y 축이 x 쪽으로 xy, z 축이 x 쪽으로 xz·y 쪽으로 yz 만큼 기움). decompose 의 짝입니다.
        static cmat4 TRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s);
        /// TRHS 의 역행렬 S⁻¹ × H⁻¹ × Rᵀ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static cmat4 iTRHS(const vec3& t, const quat& q, const vec3& shear, const vec3& s);

        /// 수학 순서로 한 행씩: [[_11 _12 _13 _14] [_21 ...] ...].
        void _repr(OStringStream& os) const;
    };

    static_assert(sizeof(rmat4) == 64 && alignof(rmat4) == 16, "rmat4 는 16바이트 정렬 64바이트");
    static_assert(sizeof(cmat4) == 64 && alignof(cmat4) == 16, "cmat4 는 16바이트 정렬 64바이트");

    inline rmat4::rmat4(const cmat4& m) { detail::transpose44(entry, m.entry); }

    // 두 타입은 같은 배치(float[16], 16바이트 정렬)라 저장을 그대로 다른 타입으로 읽습니다.
    // 엄밀히는 타입이 다른 객체로 접근하는 것이지만 MSVC·GCC·Clang 에서는 실질적으로 정의된 동작입니다.
    inline const cmat4& rmat4::asTransposed() const { return reinterpret_cast<const cmat4&>(*this); }
    inline const rmat4& cmat4::asTransposed() const { return reinterpret_cast<const rmat4&>(*this); }

    // ================================================================ 섞인 곱
    // rmat4 × cmat4, cmat4 × rmat4. 결과 타입 R(rmat4 또는 cmat4)을 쓰는 쪽이 고릅니다: mul<rmat4>(a, b).
    // 저장 기준으로 aᵀ×b(mulTN44, 전치 없이 같은 타입끼리의 곱과 같은 비용) 또는 a×bᵀ(mulNT44, 안에서 SIMD 전치 한 번 —
    // 전치를 구해 곱하는 것과 같은 비용)가 됩니다. 전치 뷰(asTransposed)와 함께 Aᵀ×B 류를 전치 없이 계산할 때 이득입니다.
    // 같은 타입끼리 곱해 다른 타입으로 받는 것은 저장상 전치가 꼭 필요해 두지 않았습니다(곱한 뒤 변환하십시오).

    /// a × b. R 은 rmat4 또는 cmat4.
    template<class R>
    R mul(const rmat4& a, const cmat4& b) {
        static_assert(std::is_same_v<R, rmat4> || std::is_same_v<R, cmat4>, "mul<R>: R 은 rmat4 또는 cmat4");
        R r;
        if constexpr (std::is_same_v<R, rmat4>) { detail::mulNT44(r.entry, a.entry, b.entry); }           // a × (bᵀ 저장)ᵀ
        else if constexpr (std::is_same_v<R, cmat4>) { detail::mulNT44(r.entry, b.entry, a.entry); }     // (ab)ᵀ = bᵀaᵀ
        else { return R(); }
        return r;
    }
    /// a × b. R 은 rmat4 또는 cmat4.
    template<class R>
    R mul(const cmat4& a, const rmat4& b) {
        static_assert(std::is_same_v<R, rmat4> || std::is_same_v<R, cmat4>, "mul<R>: R 은 rmat4 또는 cmat4");
        R r;
        if constexpr (std::is_same_v<R, rmat4>) { detail::mulTN44(r.entry, a.entry, b.entry); }           // (aᵀ 저장)ᵀ × b
        else if constexpr (std::is_same_v<R, cmat4>) { detail::mulTN44(r.entry, b.entry, a.entry); }     // (ab)ᵀ = bᵀaᵀ
        else { return R(); }
        return r;
    }

    // ================================================================ rmat3
    /// 행 우선 저장 3x3 행렬. 행마다 16바이트(넷째 칸은 패딩 _p, 0 유지) — 48바이트.
    /// M * vec4 는 앞 3칸만 의미가 있습니다(vec4 의 _3 함수와 같은 책임 규약): v.w 는 패딩 0 과 곱해져 사라지고(유한할 때)
    /// 결과 w 는 0 입니다. v·행렬에 무한·NaN 이 있으면 w 는 보장하지 않습니다.
    /// 2D 동차 변환(점은 (x, y, 1))도 이 타입으로 합니다: translate2D·scale2D·rotate2D(반시계 양수)·TRS2D·iTRS2D·TRHS2D·iTRHS2D·affineInverse2D.
    struct alignas(16) rmat3 {
        union {
            float entry[12];
            /// _행열(1부터), _p 는 패딩.
            struct { float _11, _12, _13, _p1, _21, _22, _23, _p2, _31, _32, _33, _p3; };
        };

        /// 단위행렬.
        rmat3() : entry{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 } {}
        /// 성분을 수학 순서(1행 왼쪽부터)로 받습니다.
        rmat3(float m11, float m12, float m13, float m21, float m22, float m23, float m31, float m32, float m33)
            : entry{ m11, m12, m13, 0, m21, m22, m23, 0, m31, m32, m33, 0 } {}
        /// 왼쪽 위 3x3.
        explicit rmat3(const rmat4& m) : entry{ m._11, m._12, m._13, 0, m._21, m._22, m._23, 0, m._31, m._32, m._33, 0 } {}
        /// 같은 행렬을 행 우선 저장으로.
        explicit rmat3(const cmat3& m);

        /// r 행 c 열(0부터).
        float& at(size_t r, size_t c) { return entry[r * 4 + c]; }
        const float& at(size_t r, size_t c) const { return entry[r * 4 + c]; }
        /// 넷째 칸은 패딩(0).
        vec4 row(size_t i) const { return vec4(entry + i * 4); }
        vec4 col(size_t i) const { return vec4(entry[i], entry[4 + i], entry[8 + i], 0.0f); }

        rmat3& operator+=(const rmat3& m) { for (int i = 0; i < 12; i += 4) { simd::add4(entry + i, entry + i, m.entry + i); } return *this; }
        rmat3& operator-=(const rmat3& m) { for (int i = 0; i < 12; i += 4) { simd::sub4(entry + i, entry + i, m.entry + i); } return *this; }
        rmat3& operator*=(float a) { for (int i = 0; i < 12; i += 4) { simd::mul4(entry + i, entry + i, a); } return *this; }
        rmat3& operator/=(float a) { for (int i = 0; i < 12; i += 4) { simd::div4(entry + i, entry + i, a); } return *this; }
        rmat3& operator*=(const rmat3& m) { detail::mul33(entry, entry, m.entry); return *this; }
        rmat3 operator+(const rmat3& m) const { rmat3 r(*this); return r += m; }
        rmat3 operator-(const rmat3& m) const { rmat3 r(*this); return r -= m; }
        rmat3 operator*(float a) const { rmat3 r(*this); return r *= a; }
        rmat3 operator/(float a) const { rmat3 r(*this); return r /= a; }
        rmat3 operator-() const { rmat3 r; for (int i = 0; i < 12; i += 4) { simd::neg4(r.entry + i, entry + i); } return r; }
        friend rmat3 operator*(float a, const rmat3& m) { return m * a; }
        rmat3 operator*(const rmat3& m) const { rmat3 r; detail::mul33(r.entry, entry, m.entry); return r; }
        /// M × v(열벡터, 앞 3칸).
        vec4 operator*(const vec4& v) const { vec4 r; detail::mulMatVec33(r.entry, entry, v.entry); return r; }
        vec3 operator*(const vec3& v) const { return vec3(*this * vec4(v, 0.0f)); }
        /// v(행벡터, 앞 3칸) × M.
        friend vec4 operator*(const vec4& v, const rmat3& m) { vec4 r; detail::mulVecMat33(r.entry, v.entry, m.entry); return r; }
        friend vec3 operator*(const vec3& v, const rmat3& m) { return vec3(vec4(v, 0.0f) * m); }

        /// 3x3 칸마다 |차| <= float 엡실론(패딩은 보지 않음).
        bool operator==(const rmat3& m) const {
            for (int i = 0; i < 12; i += 4) { if (!simd::nearEqual4<3>(entry + i, m.entry + i, detail::VEC_EPSILON)) { return false; } }
            return true;
        }
        bool operator!=(const rmat3& m) const { return !operator==(m); }

        rmat3 transpose() const { rmat3 r; detail::transpose33(r.entry, entry); return r; }
        float det() const { return detail::det33(entry); }
        float trace() const { return _11 + _22 + _33; }
        /// 행렬식이 0 이거나 유한하지 않으면 false, out 은 그대로. out 은 자기 자신이어도 됩니다.
        bool inverse(rmat3* out) const { return detail::inverse33(out->entry, entry); }
        /// 2D 아핀 변환(마지막 행 0 0 1 로 간주, 읽지 않음)의 역행렬. 왼쪽 위 2x2 가 특이면 false, out 은 그대로.
        bool affineInverse2D(rmat3* out) const { return detail::affineInverse33(out->entry, entry, false); }
        /// 같은 저장을 열 우선으로 읽은 것 = 이 행렬의 전치(복사 없음).
        const cmat3& asTransposed() const;

        static rmat3 scale(float x, float y, float z) { return { x, 0, 0, 0, y, 0, 0, 0, z }; }
        static rmat3 scale(const vec3& s) { return scale(s.x, s.y, s.z); }
        /// 단위 사원수 q 의 회전.
        static rmat3 rotate(const quat& q);
        /// axis(정규화함) 둘레로 angle(라디안) 회전.
        static rmat3 rotate(const vec3& axis, float angle);
        /// 2D 동차: 점 (x, y, 1) 을 (x + tx, y + ty, 1) 로.
        static rmat3 translate2D(float tx, float ty) { return { 1, 0, tx, 0, 1, ty, 0, 0, 1 }; }
        static rmat3 translate2D(const vec2& t) { return translate2D(t.x, t.y); }
        static rmat3 scale2D(float sx, float sy) { return { sx, 0, 0, 0, sy, 0, 0, 0, 1 }; }
        static rmat3 scale2D(const vec2& s) { return scale2D(s.x, s.y); }
        /// 2D 회전(라디안). x 축이 y 축 쪽으로 도는 방향이 양수(y 위쪽이면 반시계).
        static rmat3 rotate2D(float angle) { const float c = std::cos(angle), s = std::sin(angle); return { c, -s, 0, s, c, 0, 0, 0, 1 }; }
        /// 단위 복소수 r 의 2D 회전.
        static rmat3 rotate2D(const complex& r);
        /// 2D T × R × S(크기 → 회전 → 이동). r 은 단위 복소수.
        static rmat3 TRS2D(const vec2& t, const complex& r, const vec2& s);
        /// 각도(라디안, rotate2D 와 같은 방향) 판.
        static rmat3 TRS2D(const vec2& t, float angle, const vec2& s);
        /// TRS2D 의 역행렬 S⁻¹ × R⁻¹ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static rmat3 iTRS2D(const vec2& t, const complex& r, const vec2& s);
        static rmat3 iTRS2D(const vec2& t, float angle, const vec2& s);
        /// 2D T × R × H × S(크기 → 전단 → 회전 → 이동). H = [1 shear; 0 1] 이라 y 축이 x 쪽으로 shear 만큼 기웁니다.
        /// decompose2D 의 짝입니다.
        static rmat3 TRHS2D(const vec2& t, const complex& r, float shear, const vec2& s);
        /// TRHS2D 의 역행렬 S⁻¹ × H⁻¹ × R⁻¹ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static rmat3 iTRHS2D(const vec2& t, const complex& r, float shear, const vec2& s);

        /// 수학 순서로 한 행씩: [[_11 _12 _13] [_21 ...] ...].
        void _repr(OStringStream& os) const;
    };

    // ================================================================ cmat3
    /// 열 우선 저장 3x3 행렬. 열마다 16바이트(넷째 칸은 패딩) — GLSL std140·std430 의 mat3 배치와 같습니다.
    /// 수학적 의미(성분 이름·생성자·곱의 방향·벡터 규약)는 rmat3 와 같고 저장 자리만 다릅니다.
    struct alignas(16) cmat3 {
        union {
            float entry[12];
            /// _행열(1부터). 저장은 열 우선이라 _11, _21, _31, _p1, _12, ... 순서. _p 는 패딩.
            struct { float _11, _21, _31, _p1, _12, _22, _32, _p2, _13, _23, _33, _p3; };
        };

        /// 단위행렬.
        cmat3() : entry{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 } {}
        /// 성분을 수학 순서(1행 왼쪽부터)로 받습니다. 저장은 열 우선으로 바꿔 넣습니다.
        cmat3(float m11, float m12, float m13, float m21, float m22, float m23, float m31, float m32, float m33)
            : entry{ m11, m21, m31, 0, m12, m22, m32, 0, m13, m23, m33, 0 } {}
        /// 왼쪽 위 3x3.
        explicit cmat3(const cmat4& m) : entry{ m._11, m._21, m._31, 0, m._12, m._22, m._32, 0, m._13, m._23, m._33, 0 } {}
        /// 같은 행렬을 열 우선 저장으로.
        explicit cmat3(const rmat3& m) { detail::transpose33(entry, m.entry); }

        /// r 행 c 열(0부터).
        float& at(size_t r, size_t c) { return entry[c * 4 + r]; }
        const float& at(size_t r, size_t c) const { return entry[c * 4 + r]; }
        vec4 row(size_t i) const { return vec4(entry[i], entry[4 + i], entry[8 + i], 0.0f); }
        /// 넷째 칸은 패딩(0).
        vec4 col(size_t i) const { return vec4(entry + i * 4); }

        cmat3& operator+=(const cmat3& m) { for (int i = 0; i < 12; i += 4) { simd::add4(entry + i, entry + i, m.entry + i); } return *this; }
        cmat3& operator-=(const cmat3& m) { for (int i = 0; i < 12; i += 4) { simd::sub4(entry + i, entry + i, m.entry + i); } return *this; }
        cmat3& operator*=(float a) { for (int i = 0; i < 12; i += 4) { simd::mul4(entry + i, entry + i, a); } return *this; }
        cmat3& operator/=(float a) { for (int i = 0; i < 12; i += 4) { simd::div4(entry + i, entry + i, a); } return *this; }
        // 저장이 전치라 (AB)ᵀ = BᵀAᵀ: 행 우선 핵심에 인자를 바꿔 넣음.
        cmat3& operator*=(const cmat3& m) { detail::mul33(entry, m.entry, entry); return *this; }
        cmat3 operator+(const cmat3& m) const { cmat3 r(*this); return r += m; }
        cmat3 operator-(const cmat3& m) const { cmat3 r(*this); return r -= m; }
        cmat3 operator*(float a) const { cmat3 r(*this); return r *= a; }
        cmat3 operator/(float a) const { cmat3 r(*this); return r /= a; }
        cmat3 operator-() const { cmat3 r; for (int i = 0; i < 12; i += 4) { simd::neg4(r.entry + i, entry + i); } return r; }
        friend cmat3 operator*(float a, const cmat3& m) { return m * a; }
        cmat3 operator*(const cmat3& m) const { cmat3 r; detail::mul33(r.entry, m.entry, entry); return r; }
        /// M × v(열벡터, 앞 3칸). 저장 기준으로는 열들의 선형결합.
        vec4 operator*(const vec4& v) const { vec4 r; detail::mulVecMat33(r.entry, v.entry, entry); return r; }
        vec3 operator*(const vec3& v) const { return vec3(*this * vec4(v, 0.0f)); }
        /// v(행벡터, 앞 3칸) × M. 저장 기준으로는 열마다 내적.
        friend vec4 operator*(const vec4& v, const cmat3& m) { vec4 r; detail::mulMatVec33(r.entry, m.entry, v.entry); return r; }
        friend vec3 operator*(const vec3& v, const cmat3& m) { return vec3(vec4(v, 0.0f) * m); }

        /// 3x3 칸마다 |차| <= float 엡실론(패딩은 보지 않음).
        bool operator==(const cmat3& m) const {
            for (int i = 0; i < 12; i += 4) { if (!simd::nearEqual4<3>(entry + i, m.entry + i, detail::VEC_EPSILON)) { return false; } }
            return true;
        }
        bool operator!=(const cmat3& m) const { return !operator==(m); }

        cmat3 transpose() const { cmat3 r; detail::transpose33(r.entry, entry); return r; }
        float det() const { return detail::det33(entry); }
        float trace() const { return _11 + _22 + _33; }
        /// 행렬식이 0 이거나 유한하지 않으면 false, out 은 그대로. out 은 자기 자신이어도 됩니다.
        bool inverse(cmat3* out) const { return detail::inverse33(out->entry, entry); }
        /// 2D 아핀 변환(마지막 행 0 0 1 로 간주, 읽지 않음)의 역행렬. 왼쪽 위 2x2 가 특이면 false, out 은 그대로.
        bool affineInverse2D(cmat3* out) const { return detail::affineInverse33(out->entry, entry, true); }
        /// 같은 저장을 행 우선으로 읽은 것 = 이 행렬의 전치(복사 없음).
        const rmat3& asTransposed() const;

        static cmat3 scale(float x, float y, float z) { return { x, 0, 0, 0, y, 0, 0, 0, z }; }
        static cmat3 scale(const vec3& s) { return scale(s.x, s.y, s.z); }
        /// 단위 사원수 q 의 회전.
        static cmat3 rotate(const quat& q);
        /// axis(정규화함) 둘레로 angle(라디안) 회전.
        static cmat3 rotate(const vec3& axis, float angle);
        /// 2D 동차: 점 (x, y, 1) 을 (x + tx, y + ty, 1) 로.
        static cmat3 translate2D(float tx, float ty) { return { 1, 0, tx, 0, 1, ty, 0, 0, 1 }; }
        static cmat3 translate2D(const vec2& t) { return translate2D(t.x, t.y); }
        static cmat3 scale2D(float sx, float sy) { return { sx, 0, 0, 0, sy, 0, 0, 0, 1 }; }
        static cmat3 scale2D(const vec2& s) { return scale2D(s.x, s.y); }
        /// 2D 회전(라디안). x 축이 y 축 쪽으로 도는 방향이 양수(y 위쪽이면 반시계).
        static cmat3 rotate2D(float angle) { const float c = std::cos(angle), s = std::sin(angle); return { c, -s, 0, s, c, 0, 0, 0, 1 }; }
        /// 단위 복소수 r 의 2D 회전.
        static cmat3 rotate2D(const complex& r);
        /// 2D T × R × S(크기 → 회전 → 이동). r 은 단위 복소수.
        static cmat3 TRS2D(const vec2& t, const complex& r, const vec2& s);
        /// 각도(라디안, rotate2D 와 같은 방향) 판.
        static cmat3 TRS2D(const vec2& t, float angle, const vec2& s);
        /// TRS2D 의 역행렬 S⁻¹ × R⁻¹ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static cmat3 iTRS2D(const vec2& t, const complex& r, const vec2& s);
        static cmat3 iTRS2D(const vec2& t, float angle, const vec2& s);
        /// 2D T × R × H × S(크기 → 전단 → 회전 → 이동). H = [1 shear; 0 1] 이라 y 축이 x 쪽으로 shear 만큼 기웁니다.
        /// decompose2D 의 짝입니다.
        static cmat3 TRHS2D(const vec2& t, const complex& r, float shear, const vec2& s);
        /// TRHS2D 의 역행렬 S⁻¹ × H⁻¹ × R⁻¹ × T⁻¹. s 에 0 이 있으면 무한·NaN 이 나옵니다.
        static cmat3 iTRHS2D(const vec2& t, const complex& r, float shear, const vec2& s);

        /// 수학 순서로 한 행씩: [[_11 _12 _13] [_21 ...] ...].
        void _repr(OStringStream& os) const;
    };

    static_assert(sizeof(rmat3) == 48 && alignof(rmat3) == 16, "rmat3 는 16바이트 정렬 48바이트");
    static_assert(sizeof(cmat3) == 48 && alignof(cmat3) == 16, "cmat3 는 16바이트 정렬 48바이트");

    inline rmat3::rmat3(const cmat3& m) { detail::transpose33(entry, m.entry); }
    inline const cmat3& rmat3::asTransposed() const { return reinterpret_cast<const cmat3&>(*this); }
    inline const rmat3& cmat3::asTransposed() const { return reinterpret_cast<const rmat3&>(*this); }
    inline rmat4::rmat4(const rmat3& m) : entry{ m._11, m._12, m._13, 0, m._21, m._22, m._23, 0, m._31, m._32, m._33, 0, 0, 0, 0, 1 } {}
    inline cmat4::cmat4(const cmat3& m) : entry{ m._11, m._21, m._31, 0, m._12, m._22, m._32, 0, m._13, m._23, m._33, 0, 0, 0, 0, 1 } {}

    /// a × b. R 은 rmat3 또는 cmat3. 저장 기준 a×bᵀ(mulNT33).
    template<class R>
    R mul(const rmat3& a, const cmat3& b) {
        static_assert(std::is_same_v<R, rmat3> || std::is_same_v<R, cmat3>, "mul<R>: R 은 rmat3 또는 cmat3");
        R r;
        if constexpr (std::is_same_v<R, rmat3>) { detail::mulNT33(r.entry, a.entry, b.entry); }
        else if constexpr (std::is_same_v<R, cmat3>) { detail::mulNT33(r.entry, b.entry, a.entry); }
        else { return R(); }
        return r;
    }
    /// a × b. R 은 rmat3 또는 cmat3. 저장 기준 aᵀ×b(mulTN33, 전치 없음).
    template<class R>
    R mul(const cmat3& a, const rmat3& b) {
        static_assert(std::is_same_v<R, rmat3> || std::is_same_v<R, cmat3>, "mul<R>: R 은 rmat3 또는 cmat3");
        R r;
        if constexpr (std::is_same_v<R, rmat3>) { detail::mulTN33(r.entry, a.entry, b.entry); }
        else if constexpr (std::is_same_v<R, cmat3>) { detail::mulTN33(r.entry, b.entry, a.entry); }
        else { return R(); }
        return r;
    }

    // ================================================================ 오일러 순서
    /// 오일러 각의 회전 순서. 이름은 내재적(물체의 축을 따라 도는) 순서입니다: YXZ 는 Y 둘레로 돌고, 돌아간 X 둘레로, 다시 돌아간 Z
    /// 둘레로 돕니다. 사원수로는 q = q_Y · q_X · q_Z 이고, 벡터에는 오른쪽부터(Z, X, Y 순서 = 외재적 ZXY) 걸립니다.
    /// 각은 순서와 무관하게 축에 묶입니다: 요는 Y, 피치는 X, 롤은 Z 둘레입니다.
    enum class EulerOrder : uint8_t { XYZ, XZY, YXZ, YZX, ZXY, ZYX };

    // ================================================================ quat
    /// 사원수. 저장은 (x, y, z, w) = (i, j, k, 1 의 계수), 16바이트 정렬. w 가 실수부입니다(옛 Quaternion 은 w 가 앞이었음).
    /// 곱은 해밀턴 곱이고 a * b 는 "b 를 먼저, 그다음 a" 의 회전입니다.
    /// 회전으로 쓰는 함수(rotate·toRmat4·toCmat4·행렬의 rotate·TRS·iTRS·slerp)는 단위 사원수를 전제로 합니다.
    /// q 와 -q 는 같은 회전이지만 == 는 칸을 그대로 비교합니다.
    struct alignas(16) quat {
        union {
            float entry[4];
            struct { float x, y, z, w; };
            /// 같은 칸의 다른 이름: ci = x, cj = y, ck = z, c1 = w.
            struct { float ci, cj, ck, c1; };
        };

        /// 무회전 (0, 0, 0, 1).
        quat() : entry{ 0, 0, 0, 1 } {}
        /// 성분을 저장 순서 (x, y, z, w) 로 받습니다.
        quat(float qx, float qy, float qz, float qw) { simd::set4(entry, qx, qy, qz, qw); }

        quat& operator+=(const quat& q) { simd::add4(entry, entry, q.entry); return *this; }
        quat& operator-=(const quat& q) { simd::sub4(entry, entry, q.entry); return *this; }
        quat& operator*=(const quat& q) { simd::qmul4(entry, entry, q.entry); return *this; }
        quat& operator*=(float a) { simd::mul4(entry, entry, a); return *this; }
        quat& operator/=(float a) { simd::div4(entry, entry, a); return *this; }
        quat operator+(const quat& q) const { quat r; simd::add4(r.entry, entry, q.entry); return r; }
        quat operator-(const quat& q) const { quat r; simd::sub4(r.entry, entry, q.entry); return r; }
        /// 해밀턴 곱: q 를 먼저, 그다음 이 회전.
        quat operator*(const quat& q) const { quat r; simd::qmul4(r.entry, entry, q.entry); return r; }
        quat operator*(float a) const { quat r; simd::mul4(r.entry, entry, a); return r; }
        quat operator/(float a) const { quat r; simd::div4(r.entry, entry, a); return r; }
        quat operator-() const { quat r; simd::neg4(r.entry, entry); return r; }
        friend quat operator*(float a, const quat& q) { return q * a; }

        /// 칸마다 |차| <= float 엡실론(q 와 -q 는 다르다고 봄).
        bool operator==(const quat& q) const { return simd::nearEqual4<4>(entry, q.entry, detail::VEC_EPSILON); }
        bool operator!=(const quat& q) const { return !operator==(q); }

        /// 네 칸 내적.
        float dot(const quat& q) const { return simd::dot4<4>(entry, q.entry); }
        float length2() const { return dot(*this); }
        float length() const { return std::sqrt(length2()); }
        quat normal() const { return *this * (1.0f / length()); }
        void normalize() { *this *= 1.0f / length(); }
        /// 켤레 (-x, -y, -z, w). 단위 사원수에서는 곧 역(역회전)입니다.
        quat conjugate() const { quat r; simd::mul4(r.entry, entry, CONJUGATE_SIGN); return r; }
        /// 곱셈 역원 켤레 / |q|². 크기가 0 이거나 유한하지 않으면 false, out 은 그대로. out 은 자기 자신이어도 됩니다.
        bool inverse(quat* out) const {
            const float n2 = length2();
            if (n2 == 0.0f || !std::isfinite(n2)) { return false; }
            alignas(16) float c[4];
            simd::mul4(c, entry, CONJUGATE_SIGN);
            simd::div4(out->entry, c, n2);
            return true;
        }

        /// 벡터 회전 q v q⁻¹. t = 2(u × v), v' = v + w·t + u × t(u 는 허수부). 넷째 칸은 그대로 둡니다.
        /// 외적 두 번이 이어져 행렬 M * v 보다 약 2배 느림(측정) — 같은 회전으로 벡터를 많이 돌리면 toRmat4·toCmat4 로 바꿔 쓰십시오.
        vec4 rotate(const vec4& v) const {
            alignas(16) float t[4], wt[4];
            simd::cross3of4(t, entry, v.entry);
            simd::add4(t, t, t);
            simd::swizzle4<Swizzle::W, Swizzle::W, Swizzle::W, Swizzle::W>(wt, entry);   // w 를 레지스터에서 퍼뜨림(스칼라로 읽지 않음)
            simd::mul4(wt, wt, t);
            vec4 r;
            simd::cross3of4(r.entry, entry, t);
            simd::add4(r.entry, wt, r.entry);
            simd::add4(r.entry, v.entry, r.entry);
            return r;
        }
        vec3 rotate(const vec3& v) const { return vec3(rotate(vec4(v, 0.0f))); }
        /// 회전축(단위)과 각(라디안, 0 ~ 2π). 크기는 상관없습니다(정규화하지 않아도 됨). 무회전이면 축 (1, 0, 0)·각 0.
        void toAxisAngle(vec3* axis, float* angle) const;

        rmat4 toRmat4() const;
        cmat4 toCmat4() const;
        rmat3 toRmat3() const;
        cmat3 toCmat3() const;

        /// axis(정규화함) 둘레로 angle(라디안) 회전.
        static quat rotation(const vec3& axis, float angle) { return rotationByUnit(axis.normal(), angle); }
        /// axis 가 단위 벡터일 때.
        static quat rotationByUnit(const vec3& axis, float angle) {
            const float s = std::sin(angle * 0.5f), c = std::cos(angle * 0.5f);
            return { axis.x * s, axis.y * s, axis.z * s, c };
        }
        /// 회전 행렬(정규직교, 행렬식 +1)의 단위 사원수. 4x4 는 왼쪽 위 3x3 만 읽습니다.
        /// 반올림으로 살짝 벗어난 입력에도 단위 사원수가 나오게 정규화합니다. 부호(q 와 -q)는 정하지 않습니다.
        /// 스케일·전단이 섞인 행렬은 보장하지 않습니다 — 그런 행렬은 decompose 를 쓰십시오.
        static quat fromRotation(const rmat3& m);
        static quat fromRotation(const cmat3& m);
        static quat fromRotation(const rmat4& m);
        static quat fromRotation(const cmat4& m);

        /// 오일러 각(라디안)의 회전. 요는 Y, 피치는 X, 롤은 Z 둘레이고, order 가 도는 순서입니다(EulerOrder 참고).
        /// 기본 YXZ 에서 요가 양수면 +Z(앞)가 +X(오른쪽)로, 피치가 양수면 +Y(위)가 +Z(앞)로(고개 숙임), 롤이 양수면 +X 가 +Y 로 돕니다.
        /// order 가 열거형 밖의 값이면 YR_DEBUG_ALERT 후 무회전입니다.
        static quat fromEuler(float yaw, float pitch, float roll, EulerOrder order = EulerOrder::YXZ);
        /// fromEuler 의 역. 첫째·셋째 축의 각은 (-π, π], 가운데 축의 각은 [-π/2, π/2] 로 돌려줍니다(기본 YXZ 면 요·롤, 피치).
        /// 짐벌 잠금(가운데 각이 ±π/2, 판정은 가운데 축 코사인 < 1e-6)이면 셋째 축의 각을 0 으로 두고 나머지를 첫째 축에 몹니다.
        /// 크기는 상관없습니다(정규화해서 읽음). 계산은 double 로 합니다. order 가 열거형 밖이면 YR_DEBUG_ALERT 후 out 은 그대로입니다.
        void toEuler(float* yaw, float* pitch, float* roll, EulerOrder order = EulerOrder::YXZ) const;

        /// [x y z w].
        void _repr(OStringStream& os) const;

    private:
        alignas(16) static constexpr float CONJUGATE_SIGN[4] = { -1.0f, -1.0f, -1.0f, 1.0f };
    };

    static_assert(sizeof(quat) == 16 && alignof(quat) == 16, "quat 는 16바이트 정렬 16바이트");

    /// 정규화 선형 보간. 내적이 음수면 b 의 부호를 뒤집어 짧은 길로 갑니다.
    quat nlerp(const quat& a, const quat& b, float t);
    /// 구면 선형 보간(단위 사원수). 내적이 음수면 b 의 부호를 뒤집어 짧은 길로 갑니다.
    /// 거의 같은 방향(내적 > 0.9995)이면 sin 으로 나누는 것이 불안정해 nlerp 로 대신합니다.
    quat slerp(const quat& a, const quat& b, float t);

    // ================================================================ complex
    /// 복소수 re + im·i. 2D 회전으로 씁니다: 단위 복소수 (cos θ, sin θ) 가 θ 회전이고, 방향은 rotate2D(float) 와 같습니다
    /// (x 축이 y 축 쪽으로 도는 쪽이 양수). 저장은 (re, im) 8바이트, 정렬 없음(vec2 와 같이 성분별 스칼라 계산).
    /// 곱 a * b 는 두 회전의 합성이고 교환 가능합니다. 회전으로 쓰는 함수(rotate·toRmat3·toCmat3·행렬의 rotate2D·TRS2D·slerp)는
    /// 단위 복소수를 전제로 합니다. quat 과 달리 c 와 -c 는 다른 회전(π 차이)입니다.
    struct complex {
        float re, im;

        /// 무회전 (1, 0).
        complex() : re(1), im(0) {}
        complex(float r, float i) : re(r), im(i) {}

        complex& operator+=(const complex& c) { re += c.re; im += c.im; return *this; }
        complex& operator-=(const complex& c) { re -= c.re; im -= c.im; return *this; }
        complex& operator*=(const complex& c) { *this = *this * c; return *this; }
        complex& operator*=(float a) { re *= a; im *= a; return *this; }
        complex& operator/=(float a) { re /= a; im /= a; return *this; }
        complex operator+(const complex& c) const { return { re + c.re, im + c.im }; }
        complex operator-(const complex& c) const { return { re - c.re, im - c.im }; }
        /// 복소수 곱: c 와 이 회전의 합성.
        complex operator*(const complex& c) const { return { re * c.re - im * c.im, re * c.im + im * c.re }; }
        complex operator*(float a) const { return { re * a, im * a }; }
        complex operator/(float a) const { return { re / a, im / a }; }
        complex operator-() const { return { -re, -im }; }
        friend complex operator*(float a, const complex& c) { return c * a; }

        /// 칸마다 |차| <= float 엡실론.
        bool operator==(const complex& c) const { return detail::nearEqual(re, c.re) && detail::nearEqual(im, c.im); }
        bool operator!=(const complex& c) const { return !operator==(c); }

        /// 두 칸 내적.
        float dot(const complex& c) const { return re * c.re + im * c.im; }
        float length2() const { return dot(*this); }
        float length() const { return std::sqrt(length2()); }
        complex normal() const { return *this * (1.0f / length()); }
        void normalize() { *this *= 1.0f / length(); }
        /// 켤레 (re, -im). 단위 복소수에서는 곧 역(역회전)입니다.
        complex conjugate() const { return { re, -im }; }
        /// 곱셈 역원 켤레 / |c|². 크기가 0 이거나 유한하지 않으면 false, out 은 그대로. out 은 자기 자신이어도 됩니다.
        bool inverse(complex* out) const {
            const float n2 = length2();
            if (n2 == 0.0f || !std::isfinite(n2)) { return false; }
            *out = { re / n2, -im / n2 };
            return true;
        }
        /// 회전각(라디안, (-π, π]). 크기는 상관없습니다. im 이 -0 이어도 π 가 나오게 +0 으로 바꿔 atan2 에 넣습니다.
        float angle() const { return std::atan2(im + 0.0f, re); }

        /// 벡터 회전: (re·x - im·y, im·x + re·y).
        vec2 rotate(const vec2& v) const { return { re * v.x - im * v.y, im * v.x + re * v.y }; }

        rmat3 toRmat3() const;
        cmat3 toCmat3() const;

        /// angle(라디안) 회전.
        static complex rotation(float angle) { return { std::cos(angle), std::sin(angle) }; }

        /// [re im].
        void _repr(OStringStream& os) const;
    };

    static_assert(sizeof(complex) == 8, "complex 는 8바이트");

    inline rmat3 rmat3::rotate2D(const complex& r) { return { r.re, -r.im, 0, r.im, r.re, 0, 0, 0, 1 }; }
    inline cmat3 cmat3::rotate2D(const complex& r) { return { r.re, -r.im, 0, r.im, r.re, 0, 0, 0, 1 }; }
    inline rmat3 complex::toRmat3() const { return rmat3::rotate2D(*this); }
    inline cmat3 complex::toCmat3() const { return cmat3::rotate2D(*this); }

    /// 정규화 선형 보간. 정확히 반대 방향(합이 0)이면 slerp 로 대신합니다(반시계로 π).
    complex nlerp(const complex& a, const complex& b, float t);
    /// 각 보간(단위 복소수). a 에서 b 까지의 각 차를 (-π, π] 로 접어 짧은 길로 가고, 정확히 반대면 반시계로 갑니다.
    complex slerp(const complex& a, const complex& b, float t);

    // ================================================================ 아핀 분해
    /// 아핀 4x4 를 위치 t·회전 r·전단 shear·스케일 s 로 나눕니다: m = TRHS(t, r, shear, s). 마지막 행은 읽지 않고 0 0 0 1 로 봅니다.
    /// - 왼쪽 위 3x3 을 열 x → y → z 순서의 그람–슈미트로 M = R·U(QR) 로 나눕니다. R 은 회전, U 는 상삼각이고
    ///   U = H·diag(s)(H 는 대각 1 인 상삼각, 먼저 스케일 다음 전단)로 씁니다. 그래서 s 는 U 의 대각입니다:
    ///   x 는 x 열의 길이, y·z 는 앞 열들에 직교화한 뒤의 길이(전단이 없으면 열 길이와 같음). shear = (xy, xz, yz) 는
    ///   H 의 위쪽 칸(U_ij / U_jj)입니다.
    /// - 행렬식이 음수면 x 스케일을 음수로 둡니다(어느 축을 뒤집을지는 규약이고 x 로 고정). 음수 스케일이 섞인 TRS 는
    ///   다른 (r, s) 조합으로 나올 수 있지만 다시 합치면 같습니다.
    /// - shear 가 nullptr 면 전단을 버립니다. 그때 TRS(t, r, s) 는 전단이 없을 때만 m 과 같습니다(있으면 근사).
    /// - r 의 부호(q 와 -q)는 정하지 않습니다.
    /// - U 의 대각 중 하나라도 0(열 하나가 0 이거나 행렬식 0)이거나 값(위치 포함)이 유한하지 않으면 false, out 은 모두 그대로입니다.
    ///   0 은 정확히 0 만 봅니다. 세 열이 한 평면에 있어도 반올림으로 아주 작은 스케일과 큰 전단이 나올 수 있습니다.
    /// 계산은 double 로 합니다(아주 작은·큰 스케일에서 길이의 제곱이 사라지거나 넘치지 않게). 핫 경로용이 아닙니다.
    bool decompose(const rmat4& m, vec3* t, quat* r, vec3* s, vec3* shear = nullptr);
    bool decompose(const cmat4& m, vec3* t, quat* r, vec3* s, vec3* shear = nullptr);
    /// 2D 아핀(동차 3x3)을 위치·회전·전단·스케일로 나눕니다: m = TRHS2D(t, r, shear, s). 마지막 행은 0 0 1 로 봅니다.
    /// 규약은 3D decompose 와 같습니다(왼쪽 위 2x2 의 QR, U = [1 shear; 0 1]·diag(s), 행렬식이 음수면 x 스케일을 음수로).
    /// 2D 는 행렬식을 정확히 계산하므로 두 열이 정확히 평행하면 반드시 false 입니다.
    bool decompose2D(const rmat3& m, vec2* t, complex* r, vec2* s, float* shear = nullptr);
    bool decompose2D(const cmat3& m, vec2* t, complex* r, vec2* s, float* shear = nullptr);

    // ================================================================ 점·방향 변환
    // 3D 는 4x4 와 vec3, 2D 는 동차 3x3 과 vec2 입니다.
    // transformPoint 는 w = 1 로 곱하고 나누지 않습니다(아핀 가정 — 마지막 행이 0 0 0 1 이 아니면 그 값은 버려짐).
    // transformDir 는 w = 0 으로 곱합니다(이동이 빠짐). 법선은 법선 행렬(normalMatrix)로 옮기십시오.
    // projectPoint 는 w = 1 로 곱한 뒤 결과 w 로 나눕니다(투영 행렬용). w 가 0 이거나 유한하지 않으면 false, out 은 그대로입니다.
    inline vec3 transformPoint(const rmat4& m, const vec3& p) { return vec3(m * vec4(p, 1.0f)); }
    inline vec3 transformPoint(const cmat4& m, const vec3& p) { return vec3(m * vec4(p, 1.0f)); }
    inline vec3 transformDir(const rmat4& m, const vec3& d) { return vec3(m * vec4(d, 0.0f)); }
    inline vec3 transformDir(const cmat4& m, const vec3& d) { return vec3(m * vec4(d, 0.0f)); }
    inline vec2 transformPoint(const rmat3& m, const vec2& p) { return vec2(m * vec4(p, 1.0f, 0.0f)); }
    inline vec2 transformPoint(const cmat3& m, const vec2& p) { return vec2(m * vec4(p, 1.0f, 0.0f)); }
    inline vec2 transformDir(const rmat3& m, const vec2& d) { return vec2(m * vec4(d, 0.0f, 0.0f)); }
    inline vec2 transformDir(const cmat3& m, const vec2& d) { return vec2(m * vec4(d, 0.0f, 0.0f)); }
    namespace detail {
        inline bool divideByW(const vec4& r, float w, vec3* out) {
            if (w == 0.0f || !std::isfinite(w)) { return false; }
            *out = vec3(r) * (1.0f / w);
            return true;
        }
        inline bool divideByW(const vec4& r, float w, vec2* out) {
            if (w == 0.0f || !std::isfinite(w)) { return false; }
            *out = vec2(r) * (1.0f / w);
            return true;
        }
    }
    inline bool projectPoint(const rmat4& m, const vec3& p, vec3* out) { const vec4 r = m * vec4(p, 1.0f); return detail::divideByW(r, r.w, out); }
    inline bool projectPoint(const cmat4& m, const vec3& p, vec3* out) { const vec4 r = m * vec4(p, 1.0f); return detail::divideByW(r, r.w, out); }
    inline bool projectPoint(const rmat3& m, const vec2& p, vec2* out) { const vec4 r = m * vec4(p, 1.0f, 0.0f); return detail::divideByW(r, r.z, out); }
    inline bool projectPoint(const cmat3& m, const vec2& p, vec2* out) { const vec4 r = m * vec4(p, 1.0f, 0.0f); return detail::divideByW(r, r.z, out); }

    // ================================================================ 반정밀도(f16)
    // IEEE 754 binary16 비트(uint16_t)와 float 사이의 변환입니다.
    // float → half 는 가장 가까운 쪽으로 반올림(반이면 짝수)하고, 넘치면 ±무한, 비정규 수도 정확히 만듭니다.
    // NaN 은 조용한 NaN 으로 바꾸고 가수의 윗자리를 남깁니다(F16C·ARM 변환 명령과 같은 비트). half → float 는 정확합니다(NaN 은 조용하게).
    // 4칸 판은 정렬과 무관하고, SSE2(비트 연산)·NEON(변환 명령)·스칼라 판이 같은 비트를 냅니다.
    uint16_t floatToHalf(float f);
    float halfToFloat(uint16_t h);
    void floatToHalf4(uint16_t* out, const float* in);
    void halfToFloat4(float* out, const uint16_t* in);

    // ================================================================ sRGB
    // sRGB 전달 함수(IEC 61966-2-1 구간식). 입력은 [0, 1] 로 자릅니다(NaN 은 NaN).
    // srgbToLinear·linearToSrgb 는 정확식(std::pow)입니다.
    // srgb8ToLinear 는 8비트 값의 표(정확식, 256칸)입니다.
    float srgbToLinear(float c);
    float linearToSrgb(float l);
    float srgb8ToLinear(uint8_t c);
}

#if defined(_MSC_VER)
#   pragma warning(pop)
#endif

#endif // YR_MATH_H_
