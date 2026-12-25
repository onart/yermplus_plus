#ifndef YR_VOLUME_H_
#define YR_VOLUME_H_

// 바운딩 볼륨(도형)과 판정·변환·합치기.
//
//   차원    3D 와 2D 는 이름이 따로인 독립 타입이고 섞지 않습니다(섞으면 static_assert).
//           3D 구성품(점·중심·반 크기·방향·법선)은 vec4 입니다. w 칸은 읽지 않고 값도 보장하지 않습니다(vec4 의 _3 규약).
//           vec3 점은 vec4(p, 0) 으로 넘기십시오. 2D 구성품은 vec2 입니다.
//           (vec4 는 AABB·광선·OBB 판정과 행렬 변환에서 MSVC 1.5~2.5배 빠름 — 측정. 구·캡슐·평면은 크기만 늚.)
//   원소    도형은 벡터 타입 V 를 템플릿 인자로 받습니다(BasicSphere<V> 등). 쓰는 이름은 float 판 별칭(Sphere 등)입니다.
//           V 에 딸린 원소·회전·행렬 타입은 detail::VolumeSpace<V> 가 정합니다. 지금은 vec4·vec2 만 cpp 에서 명시적 인스턴스화합니다.
//   판정    intersects(a, b) 하나로 부릅니다(순서 무관, 없는 쌍은 static_assert). contains(도형, 점) 은 모든 도형에 있습니다.
//           경계는 포함합니다(닫힌 집합: 맞닿기만 해도 참).
//   허용 오차 넓이(부피)가 없는 것이 맞닿는 판정은 반올림 때문에 정확한 0 이 나오지 않으므로 허용 오차 하나를 씁니다:
//           tol = 64 × 원소 엡실론 × (관련 점 좌표의 최대 절대값). 쓰는 곳은 다음뿐입니다.
//             - 넓이 없는 도형의 contains(선분·직선·광선·3D 삼각형·평면, 반지름이 tol 보다 작은 캡슐)
//             - 캡슐 판정(합 반지름이 tol 보다 작으면 tol 로 봄)
//             - 광선–삼각형에서 광선이 삼각형 평면과 평행하거나 삼각형이 퇴화한 경우, 광선–평면에서 광선 원점이 평면 위인 경우
//             - 2D 광선–삼각형·광선–직선
//           OBB–OBB 는 평행한 모서리의 외적이 0 에 가까울 때를 위해 회전 칸 절대값에 같은 배수(64ε)를 더합니다(보수적).
//   절두체  평면별 판정이라 모서리 근처의 바깥 물체를 참으로 볼 수 있습니다(보수적 — 컬링용).
//           평면은 법선이 안쪽을 향하고, 내부 저장은 법선 x·y·z·d 를 4칸 두 묶음(8칸)으로 전치한 SoA 입니다(칸 6·7 은 늘 통과).
//   퇴화    길이 0 선분·반지름 0 구·넓이 0 삼각형·반 크기 0 인 OBB 는 더 낮은 도형으로 동작합니다.
//           빈 AABB(min > max 인 칸이 있음 — 기본 생성값)는 무엇과도 거짓입니다.
//           방향 0 광선은 YR_DEBUG_ALERT 후 거짓입니다(릴리스도 거짓). NaN·무한 입력은 디버그에서 YR_DEBUG_ALERT 후 거짓이고,
//           릴리스는 검사하지 않으며 결과를 보장하지 않습니다. 반지름·반 크기는 0 이상이어야 합니다.
//   변환    결과로만 받습니다(도형은 그대로).
//           transformed(도형, m) 는 정확합니다. 행렬이 그 도형이 닫힌 꼴인지는 쓰는 쪽 책임입니다:
//             선분·직선·광선·삼각형·평면  모든 아핀(평면은 선형 부분이 특이면 false)
//             구·원·캡슐·OBB·Rect         이동·회전·균일 스케일(스케일은 첫 열 길이로 읽음)
//             AABB                       이동·축별 스케일(회전 없음)
//           bound(도형, m) 는 보수적입니다: 어떤 아핀이든 변환된 도형을 감싸는 같은 타입을 줍니다(반올림 수준 오차는 제외).
//             구·원·캡슐의 반지름은 선형 부분이 늘리는 최대 배율의 상한을 곱하고, OBB·Rect 는 옮긴 축을 직교화한 방향으로 감쌉니다.
//             둘 다 전단이 없으면 정확하고, 전단이 있으면 조금 큽니다. AABB 는 |m| 으로 감쌉니다.
//           행렬은 cmat4(3D)·cmat3(2D 동차)이고 마지막 행은 읽지 않습니다.
//   합치기  merge(a, b)·expand(&a, 점 또는 같은 타입)·inflate(&aabb, 여유)·fromPoints. 누적 꼴은 합치기에만 있습니다.
//
//     Sphere s(vec4(0, 0, 0), 1.0f);
//     AABB3D box = boundAABB(s);
//     if (intersects(Ray3D(o, d), box) && contains(s, vec4(p, 0))) { ... }

#include "yr_math.h"

#include <cstddef>
#include <limits>
#include <type_traits>
#include <utility>

namespace yr {

    namespace detail {
        /// V 에 딸린 타입. 원소 타입이 다른 벡터(고정소수점 등)를 붙일 때 여기에 특수화를 더합니다.
        template<class V> struct VolumeSpace;
        template<> struct VolumeSpace<vec4> {
            using Elem = float;
            using Rot = quat;
            using Mat = cmat4;
        };
        template<> struct VolumeSpace<vec2> {
            using Elem = float;
            using Rot = complex;
            using Mat = cmat3;
        };

        template<class V> class Volume3D;
        template<class V> class Volume2D;
    }

    template<class V> struct BasicSegment3D;
    template<class V> struct BasicLine3D;
    template<class V> struct BasicRay3D;
    template<class V> struct BasicTriangle3D;
    template<class V> struct BasicAABB3D;
    template<class V> struct BasicCapsule3D;
    template<class V> struct BasicSphere;
    template<class V> struct BasicOBB;
    template<class V> struct BasicPlane;
    template<class V> struct BasicFrustum;

    template<class V> struct BasicSegment2D;
    template<class V> struct BasicLine2D;
    template<class V> struct BasicRay2D;
    template<class V> struct BasicTriangle2D;
    template<class V> struct BasicAABB2D;
    template<class V> struct BasicCapsule2D;
    template<class V> struct BasicCircle;
    template<class V> struct BasicRect;

    namespace detail {
        /// 3D 도형의 연산 모음. 정의는 yr_volume.cpp 이고 V 마다 클래스째 명시적 인스턴스화합니다
        /// (모든 멤버가 인스턴스화되므로 빠진 구현이 빌드 때 드러납니다). 직접 부르지 말고 아래 자유 함수를 쓰십시오.
        template<class V>
        class Volume3D {
        public:
            using Elem = typename VolumeSpace<V>::Elem;
            using Rot = typename VolumeSpace<V>::Rot;
            using Mat = typename VolumeSpace<V>::Mat;
            using Segment = BasicSegment3D<V>;
            using Line = BasicLine3D<V>;
            using Ray = BasicRay3D<V>;
            using Triangle = BasicTriangle3D<V>;
            using AABB = BasicAABB3D<V>;
            using Capsule = BasicCapsule3D<V>;
            using Sphere = BasicSphere<V>;
            using OBB = BasicOBB<V>;
            using Plane = BasicPlane<V>;
            using Frustum = BasicFrustum<V>;

            static bool intersect(const Sphere& a, const Sphere& b);
            static bool intersect(const AABB& a, const AABB& b);
            static bool intersect(const OBB& a, const OBB& b);
            static bool intersect(const Sphere& a, const AABB& b);
            static bool intersect(const Sphere& a, const OBB& b);
            static bool intersect(const Capsule& a, const Capsule& b);
            static bool intersect(const Capsule& a, const Sphere& b);
            static bool intersect(const Ray& a, const Sphere& b);
            static bool intersect(const Ray& a, const AABB& b);
            static bool intersect(const Ray& a, const OBB& b);
            static bool intersect(const Ray& a, const Triangle& b);
            static bool intersect(const Ray& a, const Plane& b);
            static bool intersect(const Frustum& a, const Sphere& b);
            static bool intersect(const Frustum& a, const AABB& b);
            static bool intersect(const Frustum& a, const OBB& b);

            static bool contains(const Segment& s, const V& p);
            static bool contains(const Line& s, const V& p);
            static bool contains(const Ray& s, const V& p);
            static bool contains(const Triangle& s, const V& p);
            static bool contains(const AABB& s, const V& p);
            static bool contains(const Capsule& s, const V& p);
            static bool contains(const Sphere& s, const V& p);
            static bool contains(const OBB& s, const V& p);
            static bool contains(const Plane& s, const V& p);
            static bool contains(const Frustum& s, const V& p);

            static V support(const Segment& s, const V& dir);
            static V support(const Triangle& s, const V& dir);
            static V support(const AABB& s, const V& dir);
            static V support(const Capsule& s, const V& dir);
            static V support(const Sphere& s, const V& dir);
            static V support(const OBB& s, const V& dir);

            static Segment transformed(const Segment& s, const Mat& m);
            static Line transformed(const Line& s, const Mat& m);
            static Ray transformed(const Ray& s, const Mat& m);
            static Triangle transformed(const Triangle& s, const Mat& m);
            static AABB transformed(const AABB& s, const Mat& m);
            static Capsule transformed(const Capsule& s, const Mat& m);
            static Sphere transformed(const Sphere& s, const Mat& m);
            static OBB transformed(const OBB& s, const Mat& m);
            static bool transformed(const Plane& s, const Mat& m, Plane* out);

            static AABB bound(const AABB& s, const Mat& m);
            static Capsule bound(const Capsule& s, const Mat& m);
            static Sphere bound(const Sphere& s, const Mat& m);
            static OBB bound(const OBB& s, const Mat& m);

            static AABB boundAABB(const Segment& s);
            static AABB boundAABB(const Triangle& s);
            static AABB boundAABB(const Capsule& s);
            static AABB boundAABB(const Sphere& s);
            static AABB boundAABB(const OBB& s);

            static AABB merge(const AABB& a, const AABB& b);
            static Sphere merge(const Sphere& a, const Sphere& b);
            static void expand(AABB* a, const V& p);
            static void expand(AABB* a, const AABB& b);
            static void expand(Sphere* a, const V& p);
            static void expand(Sphere* a, const Sphere& b);
            static void inflate(AABB* a, Elem margin);

            static bool isEmpty(const AABB& a);
            static AABB aabbFromPoints(const V* p, size_t n);
            static Sphere sphereFromPoints(const V* p, size_t n);
            static bool planeFromPointNormal(const V& p, const V& n, Plane* out);
            static bool planeFromPoints(const V& a, const V& b, const V& c, Plane* out);
        };

        /// 2D 도형의 연산 모음. Volume3D 와 같은 방식입니다. 2D 의 평면 역할은 Line2D 입니다.
        template<class V>
        class Volume2D {
        public:
            using Elem = typename VolumeSpace<V>::Elem;
            using Rot = typename VolumeSpace<V>::Rot;
            using Mat = typename VolumeSpace<V>::Mat;
            using Segment = BasicSegment2D<V>;
            using Line = BasicLine2D<V>;
            using Ray = BasicRay2D<V>;
            using Triangle = BasicTriangle2D<V>;
            using AABB = BasicAABB2D<V>;
            using Capsule = BasicCapsule2D<V>;
            using Circle = BasicCircle<V>;
            using Rect = BasicRect<V>;

            static bool intersect(const Circle& a, const Circle& b);
            static bool intersect(const AABB& a, const AABB& b);
            static bool intersect(const Rect& a, const Rect& b);
            static bool intersect(const Circle& a, const AABB& b);
            static bool intersect(const Circle& a, const Rect& b);
            static bool intersect(const Capsule& a, const Capsule& b);
            static bool intersect(const Capsule& a, const Circle& b);
            static bool intersect(const Ray& a, const Circle& b);
            static bool intersect(const Ray& a, const AABB& b);
            static bool intersect(const Ray& a, const Rect& b);
            static bool intersect(const Ray& a, const Triangle& b);
            static bool intersect(const Ray& a, const Line& b);

            static bool contains(const Segment& s, const V& p);
            static bool contains(const Line& s, const V& p);
            static bool contains(const Ray& s, const V& p);
            static bool contains(const Triangle& s, const V& p);
            static bool contains(const AABB& s, const V& p);
            static bool contains(const Capsule& s, const V& p);
            static bool contains(const Circle& s, const V& p);
            static bool contains(const Rect& s, const V& p);

            static V support(const Segment& s, const V& dir);
            static V support(const Triangle& s, const V& dir);
            static V support(const AABB& s, const V& dir);
            static V support(const Capsule& s, const V& dir);
            static V support(const Circle& s, const V& dir);
            static V support(const Rect& s, const V& dir);

            static Segment transformed(const Segment& s, const Mat& m);
            static Line transformed(const Line& s, const Mat& m);
            static Ray transformed(const Ray& s, const Mat& m);
            static Triangle transformed(const Triangle& s, const Mat& m);
            static AABB transformed(const AABB& s, const Mat& m);
            static Capsule transformed(const Capsule& s, const Mat& m);
            static Circle transformed(const Circle& s, const Mat& m);
            static Rect transformed(const Rect& s, const Mat& m);

            static AABB bound(const AABB& s, const Mat& m);
            static Capsule bound(const Capsule& s, const Mat& m);
            static Circle bound(const Circle& s, const Mat& m);
            static Rect bound(const Rect& s, const Mat& m);

            static AABB boundAABB(const Segment& s);
            static AABB boundAABB(const Triangle& s);
            static AABB boundAABB(const Capsule& s);
            static AABB boundAABB(const Circle& s);
            static AABB boundAABB(const Rect& s);

            static AABB merge(const AABB& a, const AABB& b);
            static Circle merge(const Circle& a, const Circle& b);
            static void expand(AABB* a, const V& p);
            static void expand(AABB* a, const AABB& b);
            static void expand(Circle* a, const V& p);
            static void expand(Circle* a, const Circle& b);
            static void inflate(AABB* a, Elem margin);

            static bool isEmpty(const AABB& a);
            static AABB aabbFromPoints(const V* p, size_t n);
            static Circle circleFromPoints(const V* p, size_t n);
        };
    }

    // 도형마다 붙는 타입 이름: Vec(구성품 벡터)·Elem(원소)·Ops(연산 모음).
#define YR_DETAIL_VOLUME_TYPES(OPS)                                  \
    using Vec = V;                                                   \
    using Elem = typename detail::VolumeSpace<V>::Elem;              \
    using Ops = detail::OPS<V>

    // ================================================================ 3D

    /// 선분 a–b.
    template<class V>
    struct BasicSegment3D {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V a, b;
        BasicSegment3D() = default;
        BasicSegment3D(const V& a, const V& b) : a(a), b(b) {}
    };

    /// 직선 point + t·direction(t 는 실수 전체). direction 의 길이는 상관없습니다(0 이면 점).
    template<class V>
    struct BasicLine3D {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V point, direction;
        BasicLine3D() = default;
        BasicLine3D(const V& point, const V& direction) : point(point), direction(direction) {}
    };

    /// 광선(반직선) origin + t·direction(t >= 0). direction 의 길이는 상관없지만 0 이면 안 됩니다.
    template<class V>
    struct BasicRay3D {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V origin, direction;
        BasicRay3D() = default;
        BasicRay3D(const V& origin, const V& direction) : origin(origin), direction(direction) {}
    };

    /// 삼각형 a·b·c(면). 앞면 방향은 판정에 쓰지 않습니다(양면).
    template<class V>
    struct BasicTriangle3D {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V a, b, c;
        BasicTriangle3D() = default;
        BasicTriangle3D(const V& a, const V& b, const V& c) : a(a), b(b), c(c) {}
    };

    /// 축 정렬 상자 [min, max]. 기본 생성값은 빈 AABB(min = 원소 최대값, max = 원소 최저값)로, expand 의 출발점입니다.
    template<class V>
    struct BasicAABB3D {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V min, max;
        BasicAABB3D() : min(std::numeric_limits<Elem>::max()), max(std::numeric_limits<Elem>::lowest()) {}
        BasicAABB3D(const V& min, const V& max) : min(min), max(max) {}
        /// min > max 인 칸이 있으면(NaN 포함) 비어 있습니다.
        bool isEmpty() const { return Ops::isEmpty(*this); }
        /// 점들을 감싸는 최소 AABB. n 이 0 이면 빈 AABB.
        static BasicAABB3D fromPoints(const V* p, size_t n) { return Ops::aabbFromPoints(p, n); }
    };

    /// 캡슐: 선분 a–b 에서 radius 이내.
    template<class V>
    struct BasicCapsule3D {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V a, b;
        Elem radius{};
        BasicCapsule3D() = default;
        BasicCapsule3D(const V& a, const V& b, Elem radius) : a(a), b(b), radius(radius) {}
    };

    /// 구.
    template<class V>
    struct BasicSphere {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V center;
        Elem radius{};
        BasicSphere() = default;
        BasicSphere(const V& center, Elem radius) : center(center), radius(radius) {}
        /// 점들을 감싸는 구(Ritter 근사: 최소 구보다 조금 클 수 있음). n 은 1 이상이어야 합니다(0 이면 YR_DEBUG_ALERT 후 원점·반지름 0).
        static BasicSphere fromPoints(const V* p, size_t n) { return Ops::sphereFromPoints(p, n); }
    };

    /// 방향 있는 상자: 지역 축(rotation 으로 돌린 x·y·z)을 따라 center ± halfExtent. rotation 은 단위 사원수.
    template<class V>
    struct BasicOBB {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        using Rot = typename detail::VolumeSpace<V>::Rot;
        V center, halfExtent;
        Rot rotation;
        BasicOBB() = default;
        BasicOBB(const V& center, const V& halfExtent, const Rot& rotation) : center(center), halfExtent(halfExtent), rotation(rotation) {}
    };

    /// 평면 normal·p = d. normal 은 단위 벡터여야 합니다(생성 도우미는 정규화함). 판정에서 평면은 면(두께 0)이고,
    /// 절두체에서는 normal 쪽(normal·p >= d)이 안쪽입니다.
    template<class V>
    struct BasicPlane {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        V normal;
        Elem d{};
        BasicPlane() = default;
        BasicPlane(const V& normal, Elem d) : normal(normal), d(d) {}
        /// p 를 지나고 n(정규화함)에 수직. n 이 0 이거나 유한하지 않으면 false, out 은 그대로.
        static bool fromPointNormal(const V& p, const V& n, BasicPlane* out) { return Ops::planeFromPointNormal(p, n, out); }
        /// a·b·c 를 지남. 법선은 (b - a) × (c - a) 방향. 세 점이 한 직선 위거나 유한하지 않으면 false, out 은 그대로.
        static bool fromPoints(const V& a, const V& b, const V& c, BasicPlane* out) { return Ops::planeFromPoints(a, b, c, out); }
    };

    /// 절두체(평면 6개의 교집합, 법선 안쪽). 평면의 순서는 의미가 없습니다.
    /// 기본 생성값은 공간 전체(모든 칸이 늘 통과)입니다. 투영 행렬·원근 매개변수에서 만드는 함수는 yr_projection.h 에 있습니다.
    template<class V>
    struct alignas(16) BasicFrustum {
        YR_DETAIL_VOLUME_TYPES(Volume3D);
        /// 평면 i 의 법선 x·y·z 와 d 가 칸 i 에 있습니다(SoA). 칸 6·7 은 늘 통과하는 채움(법선 0, d = 원소 최저값).
        alignas(16) Elem nx[8], ny[8], nz[8], d[8];

        BasicFrustum() {
            for (int i = 0; i < 8; ++i) { nx[i] = ny[i] = nz[i] = Elem(0); d[i] = std::numeric_limits<Elem>::lowest(); }
        }
        explicit BasicFrustum(const BasicPlane<V> planes[6]) : BasicFrustum() {
            for (int i = 0; i < 6; ++i) {
                nx[i] = planes[i].normal[0]; ny[i] = planes[i].normal[1]; nz[i] = planes[i].normal[2]; d[i] = planes[i].d;
            }
        }
        /// i < 6.
        BasicPlane<V> plane(size_t i) const {
            V n;
            n[0] = nx[i]; n[1] = ny[i]; n[2] = nz[i];
            return { n, d[i] };
        }
    };

    // ================================================================ 2D

    /// 선분 a–b.
    template<class V>
    struct BasicSegment2D {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V a, b;
        BasicSegment2D() = default;
        BasicSegment2D(const V& a, const V& b) : a(a), b(b) {}
    };

    /// 직선 point + t·direction. 2D 에서는 평면(반평면의 경계) 역할도 합니다. direction 이 0 이면 점.
    template<class V>
    struct BasicLine2D {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V point, direction;
        BasicLine2D() = default;
        BasicLine2D(const V& point, const V& direction) : point(point), direction(direction) {}
    };

    /// 광선 origin + t·direction(t >= 0). direction 은 0 이면 안 됩니다.
    template<class V>
    struct BasicRay2D {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V origin, direction;
        BasicRay2D() = default;
        BasicRay2D(const V& origin, const V& direction) : origin(origin), direction(direction) {}
    };

    /// 삼각형 a·b·c(면, 감는 방향 무관).
    template<class V>
    struct BasicTriangle2D {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V a, b, c;
        BasicTriangle2D() = default;
        BasicTriangle2D(const V& a, const V& b, const V& c) : a(a), b(b), c(c) {}
    };

    /// 축 정렬 사각형 [min, max]. 기본 생성값은 빈 AABB 입니다(3D 와 같음).
    template<class V>
    struct BasicAABB2D {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V min, max;
        BasicAABB2D() : min(std::numeric_limits<Elem>::max()), max(std::numeric_limits<Elem>::lowest()) {}
        BasicAABB2D(const V& min, const V& max) : min(min), max(max) {}
        bool isEmpty() const { return Ops::isEmpty(*this); }
        static BasicAABB2D fromPoints(const V* p, size_t n) { return Ops::aabbFromPoints(p, n); }
    };

    /// 2D 캡슐(양 끝이 둥근 막대): 선분 a–b 에서 radius 이내.
    template<class V>
    struct BasicCapsule2D {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V a, b;
        Elem radius{};
        BasicCapsule2D() = default;
        BasicCapsule2D(const V& a, const V& b, Elem radius) : a(a), b(b), radius(radius) {}
    };

    /// 원.
    template<class V>
    struct BasicCircle {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        V center;
        Elem radius{};
        BasicCircle() = default;
        BasicCircle(const V& center, Elem radius) : center(center), radius(radius) {}
        /// Ritter 근사. n 은 1 이상(0 이면 YR_DEBUG_ALERT 후 원점·반지름 0).
        static BasicCircle fromPoints(const V* p, size_t n) { return Ops::circleFromPoints(p, n); }
    };

    /// 회전 가능한 직사각형(2D OBB): 지역 축을 따라 center ± halfExtent. rotation 은 단위 복소수.
    template<class V>
    struct BasicRect {
        YR_DETAIL_VOLUME_TYPES(Volume2D);
        using Rot = typename detail::VolumeSpace<V>::Rot;
        V center, halfExtent;
        Rot rotation;
        BasicRect() = default;
        BasicRect(const V& center, const V& halfExtent, const Rot& rotation) : center(center), halfExtent(halfExtent), rotation(rotation) {}
    };

#undef YR_DETAIL_VOLUME_TYPES

    // ================================================================ float 판 이름
    using Segment3D = BasicSegment3D<vec4>;
    using Line3D = BasicLine3D<vec4>;
    using Ray3D = BasicRay3D<vec4>;
    using Triangle3D = BasicTriangle3D<vec4>;
    using AABB3D = BasicAABB3D<vec4>;
    using Capsule3D = BasicCapsule3D<vec4>;
    using Sphere = BasicSphere<vec4>;
    using OBB = BasicOBB<vec4>;
    using Plane = BasicPlane<vec4>;
    using Frustum = BasicFrustum<vec4>;

    using Segment2D = BasicSegment2D<vec2>;
    using Line2D = BasicLine2D<vec2>;
    using Ray2D = BasicRay2D<vec2>;
    using Triangle2D = BasicTriangle2D<vec2>;
    using AABB2D = BasicAABB2D<vec2>;
    using Capsule2D = BasicCapsule2D<vec2>;
    using Circle = BasicCircle<vec2>;
    using Rect = BasicRect<vec2>;

    // ================================================================ 자유 함수

    namespace detail {
        template<class K, class A, class B, class = void>
        struct HasIntersect : std::false_type {};
        template<class K, class A, class B>
        struct HasIntersect<K, A, B, std::void_t<decltype(K::intersect(std::declval<const A&>(), std::declval<const B&>()))>> : std::true_type {};
        template<class> inline constexpr bool VOLUME_FALSE = false;
    }

    /// 두 도형이 겹치는가(경계 포함). 순서는 상관없습니다. 없는 쌍은 컴파일되지 않습니다.
    template<class A, class B>
    bool intersects(const A& a, const B& b) {
        static_assert(std::is_same_v<typename A::Ops, typename B::Ops>, "intersects: 2D 와 3D(또는 벡터 타입이 다른) 도형은 섞을 수 없습니다");
        using K = typename A::Ops;
        if constexpr (detail::HasIntersect<K, A, B>::value) { return K::intersect(a, b); }
        else if constexpr (detail::HasIntersect<K, B, A>::value) { return K::intersect(b, a); }
        else {
            static_assert(detail::VOLUME_FALSE<A>, "intersects: 이 도형 쌍은 아직 없습니다");
            return false;
        }
    }

    /// 점이 도형 안(경계 포함)에 있는가.
    template<class S>
    bool contains(const S& s, const typename S::Vec& p) { return S::Ops::contains(s, p); }

    /// 지원 함수: dir 방향으로 가장 먼 도형 위의 점. dir 의 길이는 상관없습니다(0 이면 도형 위의 아무 점).
    template<class S>
    typename S::Vec support(const S& s, const typename S::Vec& dir) { return S::Ops::support(s, dir); }

    /// 정확한 변환(머리말의 "변환" 참고 — 행렬이 그 도형에 닫힌 꼴인지는 쓰는 쪽 책임).
    template<class S>
    S transformed(const S& s, const typename S::Ops::Mat& m) { return S::Ops::transformed(s, m); }
    /// 평면의 정확한 변환(모든 아핀). 선형 부분이 특이하거나 유한하지 않으면 false, out 은 그대로. out 은 s 와 같아도 됩니다.
    template<class S>
    bool transformed(const S& s, const typename S::Ops::Mat& m, S* out) { return S::Ops::transformed(s, m, out); }

    /// 보수적 변환: 어떤 아핀 m 이든 변환된 도형을 감싸는 같은 타입(AABB·구·원·캡슐·OBB·Rect).
    template<class S>
    S bound(const S& s, const typename S::Ops::Mat& m) { return S::Ops::bound(s, m); }

    /// 도형을 감싸는 최소 AABB(선분·삼각형·캡슐·구·원·OBB·Rect).
    template<class S>
    auto boundAABB(const S& s) -> typename S::Ops::AABB { return S::Ops::boundAABB(s); }

    /// 둘을 감싸는 AABB(빈 AABB 는 항등원)·구·원(둘을 감싸는 최소 구).
    template<class S>
    S merge(const S& a, const S& b) { return S::Ops::merge(a, b); }

    /// a 를 키워 x(점 또는 같은 타입)를 감싸게 합니다. 구·원에 점을 넣으면 둘을 감싸는 최소 구가 됩니다.
    template<class S, class X>
    void expand(S* a, const X& x) { S::Ops::expand(a, x); }

    /// AABB 를 칸마다 margin 만큼 넓힙니다(음수면 좁힘 — 빈 AABB 가 될 수 있음).
    template<class S>
    void inflate(S* a, typename S::Elem margin) { S::Ops::inflate(a, margin); }

    // ================================================================ 묶음 컬링

    // 도형 n 개를 한 번에 시험해 겹치는 것의 번호를 out 앞에서부터 오름차순으로 채우고 그 개수를 돌려줍니다(out 은 n 칸).
    // 판정은 같은 도형 쌍의 intersects 와 같은 식·같은 연산 순서입니다(절두체는 보수적, Rect 는 정확).
    // 입력은 성분별 배열(SoA)입니다. 배열마다 16바이트 정렬이고, n 을 4 의 배수로 올린 개수까지 읽을 수 있어야 합니다
    // (끝의 채움 칸은 읽기만 하고 결과에 넣지 않으므로 값은 아무것이어도 됨). 반지름·반 크기는 0 이상입니다.
    // 디버그에서만 검사합니다: 정렬이 어긋나거나 절두체·Rect 가 유한하지 않으면 YR_DEBUG_ALERT 후 0,
    // NaN·무한 입력 도형은 알린 뒤 뺍니다. 릴리스는 검사하지 않으며 그런 입력의 결과를 보장하지 않습니다.
    // 판은 vec4 와 같이 컴파일 때 정해집니다(SSE2·NEON·스칼라). 객체 4개를 칸에 나눠 담아 평면(축)마다 한꺼번에 봅니다.

    /// 구(중심 cx·cy·cz, 반지름 r) × 절두체. intersects(f, Sphere) 와 같습니다.
    uint32_t cullSpheres(const Frustum& f, const float* cx, const float* cy, const float* cz, const float* r, uint32_t n, uint32_t* out);
    /// AABB(중심 cx·cy·cz, 반 크기 ex·ey·ez) × 절두체. 중심·반 크기가 (min + max) / 2·(max - min) / 2 인 AABB3D 의 intersects 와 같습니다.
    uint32_t cullAABBs(const Frustum& f, const float* cx, const float* cy, const float* cz,
                       const float* ex, const float* ey, const float* ez, uint32_t n, uint32_t* out);
    /// 원(중심 cx·cy, 반지름 r) × 보기 사각형. intersects(Circle, view) 와 같습니다.
    uint32_t cullCircles(const Rect& view, const float* cx, const float* cy, const float* r, uint32_t n, uint32_t* out);
    /// 2D AABB(중심 cx·cy, 반 크기 ex·ey) × 보기 사각형. 회전 없는 Rect(c, e) 와 view 의 intersects(view, 그 Rect) 와 같습니다.
    uint32_t cullAABBs2D(const Rect& view, const float* cx, const float* cy, const float* ex, const float* ey, uint32_t n, uint32_t* out);
}

#endif // YR_VOLUME_H_
