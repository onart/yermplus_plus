#include "yr_physics_world2d_box2d.h"

#include "../core/yr_log.h"
#include "../core/yr_update_priority.h"
#include "../scene/yr_shape2d.h"

#include <box2d/constants.h>

#include <cmath>

// 2D 물리 맥락의 월드·레코드·스텝·질의·이벤트·디버그 그리기(spec-52 PH2). 부품 등록은 yr_physics_parts2d.cpp.

namespace yr {

    static_assert(sizeof(b2Pos) == sizeof(b2Vec2), "Box2D 는 단정밀도로 짓습니다(BOX2D_DOUBLE_PRECISION 끔)");
    static_assert(int(RigidBody2DType::STATIC) == int(b2_staticBody) && int(RigidBody2DType::KINEMATIC) == int(b2_kinematicBody) &&
                  int(RigidBody2DType::DYNAMIC) == int(b2_dynamicBody), "몸 종류 차례가 Box2D 와 같아야 함");

    namespace {
        /// 디버그 그리기 범위(픽셀, 원점 기준 ±) — Box2D 의 그릴 경계와 비어 있을 때 항목의 지역 경계.
        constexpr float DEBUG_DRAW_EXTENT = 1.0e9f;

        float lengthUnits = 32.0f;      // 픽셀/미터(spec-52 축 5 기본)
        bool lengthUnitsLocked = false; // 첫 월드 뒤 true

        void boxLog(const char* message) { LOGWITH("[physics2d] box2d:", message); }

        b2Vec2 toB2(const vec2& v) { return b2Vec2{ v.x, v.y }; }
        vec2 fromB2(const b2Vec2& v) { return vec2(v.x, v.y); }
        b2Rot toB2(const complex& q) { return b2Rot{ q.re, q.im }; }
        complex fromB2(const b2Rot& q) { return complex(q.c, q.s); }

        /// Transform2D 전역의 강체 자세(위치·x 열 방향). 없으면 원점·무회전.
        void poseOf(const Transform2D<>* t, vec2* position, complex* rotation) {
            if (!t) {
                *position = vec2(0, 0);
                *rotation = complex();
                return;
            }
            const cmat3 m = t->getGlobalTransform();
            *position = vec2(m._13, m._23);
            const float len = std::sqrt(m._11 * m._11 + m._21 * m._21);
            *rotation = len > 0.0f && std::isfinite(len) ? complex(m._11 / len, m._21 / len) : complex();
        }

        /// 몸 틀(position·rotation)에 견준 t 의 전역 변환(2×3: 열 둘 + 이동). t 가 없으면 단위(월드 좌표 그대로)를 몸 틀로.
        void relativeOf(const Transform2D<>* t, const vec2& position, const complex& rotation, float out[6]) {
            const complex inv = rotation.conjugate();
            vec2 c0(1, 0), c1(0, 1), tr(0, 0);
            if (t) {
                const cmat3 m = t->getGlobalTransform();
                c0 = vec2(m._11, m._21);
                c1 = vec2(m._12, m._22);
                tr = vec2(m._13, m._23);
            }
            c0 = inv.rotate(c0);
            c1 = inv.rotate(c1);
            tr = inv.rotate(tr - position);
            out[0] = c0.x; out[1] = c0.y; out[2] = c1.x; out[3] = c1.y; out[4] = tr.x; out[5] = tr.y;
        }

        bool nearSame(const float a[6], const float b[6]) {
            for (int i = 0; i < 6; ++i) {
                const float tol = 1e-4f * (1.0f + std::fabs(a[i]));
                if (!(std::fabs(a[i] - b[i]) <= tol)) { return false; }
            }
            return true;
        }

        vec2 apply(const float r[6], const vec2& p) { return vec2(r[0] * p.x + r[2] * p.y + r[4], r[1] * p.x + r[3] * p.y + r[5]); }

        bool finite(const vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

        void eraseFrom(Array<detail::PhysicsShape2DRec*>& a, const detail::PhysicsShape2DRec* p) {
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i] == p) { a.erase(a.begin() + i); return; }
            }
        }
        void eraseFrom(Array<detail::PhysicsBody2DRec*>& a, const detail::PhysicsBody2DRec* p) {
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i] == p) { a.erase(a.begin() + i); return; }
            }
        }

        const void* transformKey(const Transform2D<>* t) { return static_cast<const detail::TransformNode*>(t); }

        /// b2HexColor(0xRRGGBB) → RGBA8(0xAABBGGRR).
        uint32_t rgba(b2HexColor c, uint32_t alpha) {
            const uint32_t r = (uint32_t(c) >> 16) & 0xFFu, g = (uint32_t(c) >> 8) & 0xFFu, b = uint32_t(c) & 0xFFu;
            return r | (g << 8) | (b << 16) | (alpha << 24);
        }

        /// 질의 결과의 노드·몸.
        void hitOf(b2ShapeId id, PhysicsHit2D* h) {
            h->shape = rawOf(id);
            const auto* s = static_cast<const detail::PhysicsShape2DRec*>(b2Shape_GetUserData(id));
            if (s) {
                h->node = s->node;
                h->body = s->body ? s->body->node : Entity(nullptr);
            }
        }

        b2QueryFilter queryFilter(const PhysicsQueryFilter2D& f) { return b2QueryFilter{ uint64_t(f.category), uint64_t(f.mask) }; }

        /// 1~8 점 + 반지름 → Box2D 모양 대리. 맞지 않으면 알리고 false.
        bool proxyOf(const vec2* points, uint32_t count, float radius, b2ShapeProxy* out) {
            if (!points || count < 1 || count > uint32_t(B2_MAX_POLYGON_VERTICES) || !(radius >= 0.0f) || !std::isfinite(radius)) {
                YR_DEBUG_ALERT("PhysicsWorld2D 질의: 점 1~8 개, 반지름 0 이상 유한", count, radius);
                return false;
            }
            b2Vec2 p[B2_MAX_POLYGON_VERTICES];
            for (uint32_t i = 0; i < count; ++i) {
                if (!finite(points[i])) {
                    YR_DEBUG_ALERT("PhysicsWorld2D 질의: 점이 유한하지 않음", i);
                    return false;
                }
                p[i] = toB2(points[i]);
            }
            *out = b2MakeProxy(p, int(count), radius);
            return true;
        }

        /// 질의 모으기 맥락.
        struct OverlapGather {
            Array<uint64_t>* ids;
        };
        bool overlapCollect(b2ShapeId id, void* context) {
            static_cast<OverlapGather*>(context)->ids->pushBack(rawOf(id));
            return true;
        }
        struct RayGather {
            Array<PhysicsHit2D>* out;
        };
        float rayCollect(b2ShapeId id, b2Pos point, b2Vec2 normal, float fraction, void* context) {
            PhysicsHit2D h;
            hitOf(id, &h);
            h.point = fromB2(point);
            h.normal = fromB2(normal);
            h.fraction = fraction;
            static_cast<RayGather*>(context)->out->pushBack(std::move(h));
            return 1.0f;   // 자르지 않고 모두
        }
        struct CastClosest {
            PhysicsHit2D* out;
            bool hit = false;
            uint64_t id = 0;
        };
        float castClosest(b2ShapeId id, b2Pos point, b2Vec2 normal, float fraction, void* context) {
            CastClosest& c = *static_cast<CastClosest*>(context);
            const uint64_t raw = rawOf(id);
            // 같은 비율이면 모양 id 가 작은 쪽(결정적 — Box2D 는 순서를 보장하지 않음)
            if (c.hit && (fraction > c.out->fraction || (fraction == c.out->fraction && raw > c.id))) { return c.out->fraction; }
            c.hit = true;
            c.id = raw;
            *c.out = PhysicsHit2D();
            hitOf(id, c.out);
            c.out->point = fromB2(point);
            c.out->normal = fromB2(normal);
            c.out->fraction = fraction;
            return fraction;
        }

        /// 모양 id 차례로 줄 세움(작은 배열 — 끼워 넣기 정렬).
        void sortIds(Array<uint64_t>& ids) {
            for (size_t i = 1; i < ids.size(); ++i) {
                const uint64_t v = ids[i];
                size_t j = i;
                while (j > 0 && ids[j - 1] > v) { ids[j] = ids[j - 1]; --j; }
                ids[j] = v;
            }
        }
    }

    // ---------------------------------------------------------------- 레코드

    void detail::PhysicsWorld2DPools::invalidateEvents(const Entity& node) {
        if (detail::EntityInternal::isEmpty(node)) { return; }
        for (Array<PhysicsEvent2D>* list : { &stepEvents, &tickEvents }) {
            for (PhysicsEvent2D& e : *list) {
                if (e.validA && e.nodeA == node) { e.validA = false; e.nodeA = Entity(nullptr); e.bodyA = Entity(nullptr); }
                if (e.validB && e.nodeB == node) { e.validB = false; e.nodeB = Entity(nullptr); e.bodyB = Entity(nullptr); }
            }
        }
    }

    void detail::PhysicsWorld2DPools::dropPassPairs(const PhysicsBody2DRec* body, const PhysicsShape2DRec* shape) {
        for (size_t i = 0; i < passPairs.size();) {
            const PassPair& p = passPairs[i];
            if ((body && p.body == body) || (shape && p.platform == shape)) { passPairs.erase(&passPairs[i]); }
            else { ++i; }
        }
    }

    namespace {
        /// oneWay 앞쪽 판정(45°).
        constexpr float ONE_WAY_COS = 0.70710678f;

        /// platform(oneWay 모양)이 other 와의 접촉을 버려야 하는지. normal 은 발판 → 상대, deepest 는 가장 깊은 침투(음수면 박힘 —
        /// 지난 스텝 끝에 닿아 있던 상대면 보지 않음).
        bool oneWayDrops(const detail::PhysicsWorld2DPools& pools, const detail::PhysicsShape2DRec* platform, const detail::PhysicsShape2DRec* other,
                         uint64_t otherId, const vec2& normal, float deepest) {
            const detail::PhysicsBody2DRec* otherBody = other ? other->body : nullptr;
            if (otherBody) {
                for (const detail::PhysicsWorld2DPools::PassPair& p : pools.passPairs) {
                    if (p.platform == platform && p.body == otherBody) { return true; }
                }
            }
            const vec2 n = platform->oneWayWorld;
            if (normal.x * n.x + normal.y * n.y < ONE_WAY_COS) { return true; }
            for (const uint64_t id : platform->touching) {
                if (id == otherId) { return false; }
            }
            if (deepest < 0.0f) {
                const float travel = (otherBody ? otherBody->stepTravel : 0.0f) + (platform->body ? platform->body->stepTravel : 0.0f);
                if (-deepest > B2_SPECULATIVE_DISTANCE + travel) { return true; }
            }
            return false;
        }

        bool hasOneWay(const detail::PhysicsShape2DRec* s) { return s && (s->oneWayWorld.x != 0.0f || s->oneWayWorld.y != 0.0f); }

        /// 사전 풀이 콜백(작업 스레드일 수 있음 — 레코드 값만 읽음). 버릴 접촉은 점 수를 0 으로.
        void preSolve(b2ShapeId shapeA, b2ShapeId shapeB, b2Manifold* manifold, void* context) {
            const auto& pools = *static_cast<const detail::PhysicsWorld2DPools*>(context);
            const auto* a = static_cast<const detail::PhysicsShape2DRec*>(b2Shape_GetUserData(shapeA));
            const auto* b = static_cast<const detail::PhysicsShape2DRec*>(b2Shape_GetUserData(shapeB));
            float deepest = 0.0f;
            for (int i = 0; i < manifold->pointCount; ++i) { deepest = manifold->points[i].separation < deepest ? manifold->points[i].separation : deepest; }
            const vec2 n = fromB2(manifold->normal);   // A → B
            bool drop = hasOneWay(a) && oneWayDrops(pools, a, b, rawOf(shapeB), n, deepest);
            drop = drop || (hasOneWay(b) && oneWayDrops(pools, b, a, rawOf(shapeA), vec2(-n.x, -n.y), deepest));
            if (drop) { manifold->pointCount = 0; }
        }

        /// 연속 충돌 콜백: false 면 그 충돌 시각을 버림(침투 검사 없이 각·통과 짝만).
        bool preContinuous(b2ShapeId shapeA, b2ShapeId shapeB, b2Pos, b2Vec2 normal, void* context) {
            const auto& pools = *static_cast<const detail::PhysicsWorld2DPools*>(context);
            const auto* a = static_cast<const detail::PhysicsShape2DRec*>(b2Shape_GetUserData(shapeA));
            const auto* b = static_cast<const detail::PhysicsShape2DRec*>(b2Shape_GetUserData(shapeB));
            const vec2 n = fromB2(normal);   // A → B
            if (hasOneWay(a) && oneWayDrops(pools, a, b, rawOf(shapeB), n, 0.0f)) { return false; }
            if (hasOneWay(b) && oneWayDrops(pools, b, a, rawOf(shapeA), vec2(-n.x, -n.y), 0.0f)) { return false; }
            return true;
        }
    }

    detail::PhysicsShape2DRec::~PhysicsShape2DRec() {
        if (!pools) { return; }
        if (pending) { eraseFrom(pools->pendingShapes, this); }
        pools->invalidateEvents(node);
        pools->dropPassPairs(nullptr, this);
        if (pools->world) {
            if (id) {
                if (kind == Collider2DKind::CHAIN) {
                    const b2ChainId c = chainIdOf(id);
                    if (b2Chain_IsValid(c)) { b2DestroyChain(c); }
                }
                else {
                    const b2ShapeId s = shapeIdOf(id);
                    if (b2Shape_IsValid(s)) { b2DestroyShape(s, true); }
                }
            }
            if (ownBody) {
                const b2BodyId own = bodyIdOf(ownBody);
                if (b2Body_IsValid(own)) { b2DestroyBody(own); }
            }
        }
        if (body) { eraseFrom(body->shapes, this); }
    }

    detail::PhysicsBody2DRec::~PhysicsBody2DRec() {
        if (!pools) { return; }
        if (pending) { eraseFrom(pools->pendingBodies, this); }
        pools->dropPassPairs(this, nullptr);
        if (transform) {
            PhysicsBody2DRec** f = pools->bodyByTransform.find(transformKey(transform));
            if (f && *f == this) { pools->bodyByTransform.erase(transformKey(transform)); }
        }
        // 붙은 모양은 몸과 함께 Box2D 에서 사라집니다. 레코드는 남으니 다음 flush 에 다른 조상·자기 정적 몸으로 다시 붙입니다.
        for (PhysicsShape2DRec* s : shapes) {
            pools->invalidateEvents(s->node);
            s->body = nullptr;
            s->id = 0;
            if (!s->pending) {
                s->pending = true;
                pools->pendingShapes.pushBack(s);
            }
        }
        shapes.clear();
        if (id && pools->world) {
            const b2BodyId b = bodyIdOf(id);
            if (b2Body_IsValid(b)) { b2DestroyBody(b); }
        }
    }

    // ---------------------------------------------------------------- 스텝 작업·디버그 그리기 칸

    struct PhysicsWorld2D::Impl {
        class Stepper final : public Updatee {
        public:
            Stepper(PhysicsWorld2D* w, Duration period) : Updatee(period, PRIORITY_PHYSICS2D), w(w) {}
            void update(Duration) override {
                if (w->running_) { w->step(); }
            }
            PhysicsWorld2D* w;
        };
        class TickEnd final : public Updatee {
        public:
            explicit TickEnd(PhysicsWorld2D* w) : Updatee(Duration::zero(), PRIORITY_PHYSICS2D_TICK), w(w) {}
            void update(Duration) override { w->pools->tickEvents.clear(); }
            PhysicsWorld2D* w;
        };

        UniquePtr<Stepper> stepper;
        UniquePtr<TickEnd> tickEnd;

        // 디버그 그리기
        Scene2D<>* scene = nullptr;
        ShapeMaterial shapeMaterial;
        PolygonMaterial polygonMaterial;
        PolylineMaterial lineMaterial;
        ShapeRenderer shapes;
        PolygonRenderer polygons;
        PolylineRenderer lines;
        bool materials = false;
        bool added = false;
        Array<SdfShape> sdf;
        Array<vec2> polygonPoints;
        Array<uint32_t> polygonRanges;   // (시작, 수, 색) 셋씩
        Array<vec2> linePoints;
        Array<uint32_t> lineRanges;      // (시작, 수, 색, 닫힘) 넷씩
        Array<Polygon> polygonList;
        Array<Polyline> lineList;

        /// 질의 작업 칸.
        Array<uint64_t> ids;

        void addLine(const vec2* p, uint32_t count, uint32_t color, bool closed) {
            lineRanges.pushBack(uint32_t(linePoints.size()));
            lineRanges.pushBack(count);
            lineRanges.pushBack(color);
            lineRanges.pushBack(closed ? 1u : 0u);
            for (uint32_t i = 0; i < count; ++i) { linePoints.pushBack(p[i]); }
        }
        void addPolygon(const vec2* p, uint32_t count, uint32_t color) {
            polygonRanges.pushBack(uint32_t(polygonPoints.size()));
            polygonRanges.pushBack(count);
            polygonRanges.pushBack(color);
            for (uint32_t i = 0; i < count; ++i) { polygonPoints.pushBack(p[i]); }
        }

        static Impl& of(void* context) { return *static_cast<Impl*>(context); }
        static void drawPolygon(b2WorldTransform xf, const b2Vec2* v, int n, b2HexColor color, void* context) {
            vec2 p[B2_MAX_POLYGON_VERTICES];
            const int m = n < B2_MAX_POLYGON_VERTICES ? n : B2_MAX_POLYGON_VERTICES;
            for (int i = 0; i < m; ++i) { p[i] = fromB2(b2TransformPoint(xf, v[i])); }
            of(context).addLine(p, uint32_t(m), rgba(color, 255), true);
        }
        static void drawSolidPolygon(b2WorldTransform xf, const b2Vec2* v, int n, float radius, b2HexColor color, void* context) {
            vec2 p[B2_MAX_POLYGON_VERTICES];
            const int m = n < B2_MAX_POLYGON_VERTICES ? n : B2_MAX_POLYGON_VERTICES;
            for (int i = 0; i < m; ++i) { p[i] = fromB2(b2TransformPoint(xf, v[i])); }
            Impl& d = of(context);
            d.addPolygon(p, uint32_t(m), rgba(color, 128));
            d.addLine(p, uint32_t(m), rgba(color, 255), true);
            (void)radius;   // 둥근 껍질은 핵 다각형으로 그림(근사)
        }
        static void drawCircle(b2Pos center, float radius, b2HexColor color, void* context) {
            SdfShape s = SdfShape::circle(fromB2(center), radius, rgba(color, 0));
            s.strokeWidth = 1.0f;
            s.strokeColor = rgba(color, 255);
            of(context).sdf.pushBack(s);
        }
        static void drawSolidCircle(b2WorldTransform xf, b2Vec2 center, float radius, b2HexColor color, void* context) {
            const vec2 c = fromB2(b2TransformPoint(xf, center));
            SdfShape s = SdfShape::circle(c, radius, rgba(color, 128));
            s.strokeWidth = 1.0f;
            s.strokeColor = rgba(color, 255);
            Impl& d = of(context);
            d.sdf.pushBack(s);
            const vec2 line[2] = { c, c + fromB2(b2RotateVector(xf.q, b2Vec2{ radius, 0.0f })) };   // 도는 것이 보이게
            d.addLine(line, 2, rgba(color, 255), false);
        }
        static void drawSolidCapsule(b2Pos p1, b2Pos p2, float radius, b2HexColor color, void* context) {
            SdfShape s = SdfShape::capsule(fromB2(p1), fromB2(p2), radius, rgba(color, 128));
            s.strokeWidth = 1.0f;
            s.strokeColor = rgba(color, 255);
            of(context).sdf.pushBack(s);
        }
        static void drawLine(b2Pos p1, b2Pos p2, b2HexColor color, void* context) {
            const vec2 line[2] = { fromB2(p1), fromB2(p2) };
            of(context).addLine(line, 2, rgba(color, 255), false);
        }
        static void drawTransform(b2WorldTransform xf, void* context) {
            const float k = 0.5f * lengthUnits;   // 반 미터
            const vec2 o = fromB2(xf.p);
            const vec2 x[2] = { o, o + fromB2(b2RotateVector(xf.q, b2Vec2{ k, 0.0f })) };
            const vec2 y[2] = { o, o + fromB2(b2RotateVector(xf.q, b2Vec2{ 0.0f, k })) };
            of(context).addLine(x, 2, rgba(b2_colorRed, 255), false);
            of(context).addLine(y, 2, rgba(b2_colorGreen, 255), false);
        }
        static void drawPoint(b2Pos p, float size, b2HexColor color, void* context) {
            of(context).sdf.pushBack(SdfShape::circle(fromB2(p), 0.5f * size, rgba(color, 255)));
        }
        static void drawString(b2Pos, const char*, b2HexColor, void*) {}
        static void drawBounds(b2AABB box, b2HexColor color, void* context) {
            const vec2 p[4] = { vec2(box.lowerBound.x, box.lowerBound.y), vec2(box.upperBound.x, box.lowerBound.y),
                                vec2(box.upperBound.x, box.upperBound.y), vec2(box.lowerBound.x, box.upperBound.y) };
            of(context).addLine(p, 4, rgba(color, 255), true);
        }

        void removeItems() {
            if (added && scene) {
                scene->remove(&shapes.item);
                scene->remove(&polygons.item);
                scene->remove(&lines.item);
            }
            added = false;
        }
    };

    // ---------------------------------------------------------------- 맥락

    PhysicsWorld2D::PhysicsWorld2D() : pools(makeShared<detail::PhysicsWorld2DPools>()), impl_(makeUnique<Impl>()) {
        applyLengthUnits();
        b2WorldDef def = b2DefaultWorldDef();
        gravity_ = vec2(0.0f, 9.8f * lengthUnits);
        def.gravity = toB2(gravity_);
        def.workerCount = 1;   // 작업 콜백 없이 단일 스레드(축 9-1)
        pools->world = rawOf(b2CreateWorld(&def));
        // oneWay 모양만 사전 풀이를 켬(축 6-2). 풀 주소는 맥락이 사는 동안 그대로.
        b2World_SetPreSolveCallback(worldIdOf(pools->world), &preSolve, &preContinuous, pools.get());
        impl_->stepper = makeUnique<Impl::Stepper>(this, period_);
        impl_->tickEnd = makeUnique<Impl::TickEnd>(this);
    }

    PhysicsWorld2D::~PhysicsWorld2D() {
        impl_->stepper.reset();
        impl_->tickEnd.reset();
        impl_->removeItems();
        // 레코드는 부품이 쥐고 더 살 수 있습니다: 월드를 지우기 전에 핸들을 비워 레코드 소멸자가 Box2D 를 부르지 않게 합니다.
        pools->bodies.forEach([](detail::PhysicsBody2DRec& b) { b.id = 0; b.shapes.clear(); b.pending = false; });
        pools->shapes.forEach([](detail::PhysicsShape2DRec& s) { s.id = 0; s.ownBody = 0; s.body = nullptr; s.pending = false; });
        pools->pendingBodies.clear();
        pools->pendingShapes.clear();
        pools->bodyByTransform.clear();
        if (pools->world) { b2DestroyWorld(worldIdOf(pools->world)); }
        pools->world = 0;
    }

    bool PhysicsWorld2D::setPixelsPerMeter(float pixelsPerMeter) {
        if (lengthUnitsLocked) {
            LOGWITH("[physics2d] setPixelsPerMeter after the first world is ignored:", pixelsPerMeter);
            return false;
        }
        if (!std::isfinite(pixelsPerMeter) || pixelsPerMeter <= 0.0f) {
            LOGWITH("[physics2d] setPixelsPerMeter needs a positive finite value:", pixelsPerMeter);
            return false;
        }
        lengthUnits = pixelsPerMeter;
        return true;
    }

    float PhysicsWorld2D::pixelsPerMeter() { return lengthUnits; }

    void PhysicsWorld2D::applyLengthUnits() {
        if (lengthUnitsLocked) { return; }
        b2SetLengthUnitsPerMeter(lengthUnits);
        b2SetLogCallback(&boxLog);
        lengthUnitsLocked = true;
    }

    void PhysicsWorld2D::setGravity(const vec2& g) {
        if (!finite(g)) {
            YR_DEBUG_ALERT("PhysicsWorld2D::setGravity: 유한하지 않음");
            return;
        }
        gravity_ = g;
        if (pools->world) { b2World_SetGravity(worldIdOf(pools->world), toB2(g)); }
    }

    bool PhysicsWorld2D::setStepPeriod(Duration period) {
        if (period.nanoseconds() <= 0) {
            YR_DEBUG_ALERT("PhysicsWorld2D::setStepPeriod: 0 보다 커야 함", period.nanoseconds());
            return false;
        }
        period_ = period;
        impl_->stepper = makeUnique<Impl::Stepper>(this, period_);   // 주기를 바꾼 작업으로 다시 등록(첫 실행 = now + period)
        return true;
    }

    bool PhysicsWorld2D::setSubsteps(int count) {
        if (count < 1) {
            YR_DEBUG_ALERT("PhysicsWorld2D::setSubsteps: 1 이상", count);
            return false;
        }
        substeps_ = count;
        return true;
    }

    bool PhysicsWorld2D::setHitEventThreshold(float speed) {
        if (!(speed >= 0.0f) || !std::isfinite(speed)) {
            YR_DEBUG_ALERT("PhysicsWorld2D::setHitEventThreshold: 0 이상 유한", speed);
            return false;
        }
        if (pools->world) { b2World_SetHitEventThreshold(worldIdOf(pools->world), speed); }
        return true;
    }

    PhysicsWorld2D::Stats PhysicsWorld2D::stats() const {
        Stats s;
        s.bodies = pools->bodies.size();
        s.shapes = pools->shapes.size();
        s.pending = uint32_t(pools->pendingBodies.size() + pools->pendingShapes.size());
        s.steps = steps_;
        s.failures = failures_;
        s.passPairs = uint32_t(pools->passPairs.size());
        return s;
    }

    // ---------------------------------------------------------------- 만들기

    void PhysicsWorld2D::flush() {
        if (!pools->world) { return; }
        const b2WorldId world = worldIdOf(pools->world);
        // 몸 먼저(모양이 조상 몸을 찾음), 놓인 차례대로
        for (detail::PhysicsBody2DRec* b : pools->pendingBodies) {
            b->pending = false;
            vec2 p;
            complex q;
            poseOf(b->transform, &p, &q);
            b2BodyDef d = b2DefaultBodyDef();
            d.type = b2BodyType(b->type);
            d.position = toB2(p);
            d.rotation = toB2(q);
            d.linearVelocity = toB2(b->linearVelocity);
            d.angularVelocity = b->angularVelocity;
            d.linearDamping = b->linearDamping;
            d.angularDamping = b->angularDamping;
            d.gravityScale = b->gravityScale;
            d.motionLocks.angularZ = b->fixedRotation;
            d.isBullet = b->bullet;
            d.enableSleep = b->allowSleep;
            d.isAwake = b->awake;
            d.userData = b;
            b->id = rawOf(b2CreateBody(world, &d));
            b->position = p;
            b->rotation = q;
        }
        pools->pendingBodies.clear();

        Array<detail::PhysicsShape2DRec*> list = std::move(pools->pendingShapes);
        pools->pendingShapes = Array<detail::PhysicsShape2DRec*>();
        for (detail::PhysicsShape2DRec* s : list) {
            s->pending = false;
            // 가장 가까운 조상(자기 노드 포함) 몸: Transform2D 사슬, 없으면 같은 노드의 몸
            detail::PhysicsBody2DRec* body = nullptr;
            if (s->transform) {
                for (const detail::TransformNode* n = s->transform; n && !body; n = n->getParentNode()) {
                    detail::PhysicsBody2DRec** f = pools->bodyByTransform.find(static_cast<const void*>(n));
                    if (f && (*f)->id) { body = *f; }
                }
            }
            else if (!detail::EntityInternal::isEmpty(s->node)) {
                const auto rb = s->node.getComponent<RigidBody2D, NEVER, 0, Reap::MarkCompact>();
                if (rb && rb->rec && rb->rec->id) { body = rb->rec; }
            }
            s->body = body;
            if (body) { body->shapes.pushBack(s); }
            if (!buildShape(*s)) { ++failures_; }
        }
    }

    bool PhysicsWorld2D::buildShape(detail::PhysicsShape2DRec& s) {
        const b2WorldId world = worldIdOf(pools->world);
        // 몸 틀: 붙은 몸의 지금 자세, 아니면 이 모양만의 정적 몸(노드 자세)
        b2BodyId bodyId;
        vec2 bp;
        complex bq;
        if (s.body) {
            bodyId = bodyIdOf(s.body->id);
            const b2WorldTransform xf = b2Body_GetTransform(bodyId);
            bp = fromB2(xf.p);
            bq = fromB2(xf.q);
        }
        else {
            poseOf(s.transform, &bp, &bq);
            if (s.ownBody) { bodyId = bodyIdOf(s.ownBody); b2Body_SetTransform(bodyId, toB2(bp), toB2(bq)); }
            else {
                b2BodyDef d = b2DefaultBodyDef();
                d.type = b2_staticBody;
                d.position = toB2(bp);
                d.rotation = toB2(bq);
                bodyId = b2CreateBody(world, &d);
                s.ownBody = rawOf(bodyId);
            }
        }
        relativeOf(s.transform, bp, bq, s.rel);
        const float* r = s.rel;
        const float sx = std::sqrt(r[0] * r[0] + r[1] * r[1]);
        const float sy = std::sqrt(r[2] * r[2] + r[3] * r[3]);
        const float scale = sx > sy ? sx : sy;
        const bool mirrored = r[0] * r[3] - r[1] * r[2] < 0.0f;

        const Collider2DMaterial& m = s.material;
        b2SurfaceMaterial surface = b2DefaultSurfaceMaterial();
        surface.friction = m.friction;
        surface.restitution = m.restitution;
        surface.tangentSpeed = m.tangentSpeed;
        const bool oneWay = m.oneWay.x != 0.0f || m.oneWay.y != 0.0f;
        // 재활용된 접촉엔 사전 풀이가 불리지 않음: oneWay 모양의 몸은 재활용을 끔(접촉이 생길 때 읽힘 — 이 모양의 접촉은 아직 없음)
        if (oneWay) { b2Body_EnableContactRecycling(bodyId, false); }
        b2Filter filter = b2DefaultFilter();
        filter.categoryBits = m.category;
        filter.maskBits = m.mask;

        b2ShapeDef def = b2DefaultShapeDef();
        def.userData = &s;
        def.material = surface;
        def.density = m.density;
        def.filter = filter;
        def.isSensor = m.sensor;
        def.enableSensorEvents = m.sensorEvents;
        def.enableContactEvents = m.contactEvents;
        def.enableHitEvents = m.hitEvents;
        def.enablePreSolveEvents = oneWay;

        b2ShapeId shape = b2_nullShapeId;
        switch (s.kind) {
        case Collider2DKind::CIRCLE: {
            b2Circle c{ toB2(apply(r, s.a)), s.radius * scale };
            if (!finite(fromB2(c.center)) || !(c.radius > 0.0f) || !std::isfinite(c.radius)) { break; }
            shape = b2CreateCircleShape(bodyId, &def, &c);
            break;
        }
        case Collider2DKind::CAPSULE: {
            b2Capsule c{ toB2(apply(r, s.a)), toB2(apply(r, s.b)), s.radius * scale };
            if (!finite(fromB2(c.center1)) || !finite(fromB2(c.center2)) || !(c.radius > 0.0f) || !std::isfinite(c.radius)) { break; }
            shape = b2CreateCapsuleShape(bodyId, &def, &c);
            break;
        }
        case Collider2DKind::BOX:
        case Collider2DKind::POLYGON: {
            b2Vec2 p[B2_MAX_POLYGON_VERTICES];
            int n = 0;
            if (s.kind == Collider2DKind::BOX) {
                const complex q = complex::rotation(s.angle);
                const vec2 h = s.b * 0.5f;
                const vec2 corners[4] = { vec2(-h.x, -h.y), vec2(h.x, -h.y), vec2(h.x, h.y), vec2(-h.x, h.y) };
                for (const vec2& c : corners) { p[n++] = toB2(apply(r, s.a + q.rotate(c))); }
            }
            else {
                for (const vec2& v : s.points) { p[n++] = toB2(apply(r, v)); }
            }
            bool ok = true;
            for (int i = 0; i < n; ++i) { ok = ok && finite(fromB2(p[i])); }
            const float radius = s.radius * scale;
            if (!ok || !(radius >= 0.0f) || !std::isfinite(radius)) { break; }
            const b2Hull hull = b2ComputeHull(p, n);
            if (hull.count == 0) { break; }
            const b2Polygon poly = b2MakePolygon(&hull, radius);
            shape = b2CreatePolygonShape(bodyId, &def, &poly);
            break;
        }
        case Collider2DKind::CHAIN: {
            const size_t n = s.points.size();
            Array<b2Vec2> p;
            p.resize(n);
            for (size_t i = 0; i < n; ++i) { p[mirrored ? n - 1 - i : i] = toB2(apply(r, s.points[i])); }   // 거울이면 지역의 면 쪽을 지킴
            const float tol = B2_LINEAR_SLOP;
            bool ok = true;
            for (size_t i = 0; i < n && ok; ++i) {
                ok = finite(fromB2(p[i]));
                if (ok && (i + 1 < n || s.loop)) { ok = b2DistanceSquared(p[i], p[(i + 1) % n]) > 4.0f * tol * tol; }
            }
            if (!ok) { break; }
            b2ChainDef cd = b2DefaultChainDef();
            cd.userData = &s;
            cd.points = p.data();
            cd.pointCount = int(n);
            cd.isLoop = s.loop;
            cd.materials = &surface;
            cd.materialCount = 1;
            cd.filter = filter;
            cd.enableSensorEvents = m.sensorEvents;
            if (!s.loop) {
                cd.ghost1 = b2Sub(p[0], b2Sub(p[1], p[0]));
                cd.ghost2 = b2Add(p[n - 1], b2Sub(p[n - 1], p[n - 2]));
            }
            const b2ChainId chain = b2CreateChain(bodyId, &cd);
            if (b2Chain_IsValid(chain)) {
                if (oneWay) {   // 체인 정의엔 사전 풀이 칸이 없음: 조각마다(접촉은 다음 스텝에 생김)
                    const int count = b2Chain_GetSegmentCount(chain);
                    Array<b2ShapeId> segments;
                    segments.resize(size_t(count));
                    b2Chain_GetSegments(chain, segments.data(), count);
                    for (const b2ShapeId& g : segments) { b2Shape_EnablePreSolveEvents(g, true); }
                }
                s.id = rawOf(chain);
                return true;
            }
            break;
        }
        }
        if (b2Shape_IsValid(shape)) {
            s.id = rawOf(shape);
            return true;
        }
        s.id = 0;
        LOGWARN("[physics2d] collider could not be built (degenerate after scale, or convex hull failed); kind:", int(s.kind));
        return false;
    }

    // ---------------------------------------------------------------- 스텝

    void PhysicsWorld2D::step() {
        if (!pools->world) { return; }
        flush();
        const b2WorldId world = worldIdOf(pools->world);
        const float dt = float(period_.seconds());

        // 1. 정적·키네마틱: Transform2D → 물리
        pools->bodies.forEach([&](detail::PhysicsBody2DRec& b) {
            if (!b.id || !b.transform || b.type == RigidBody2DType::DYNAMIC) { return; }
            vec2 p;
            complex q;
            poseOf(b.transform, &p, &q);
            const bool moved = p.x != b.position.x || p.y != b.position.y || q.re != b.rotation.re || q.im != b.rotation.im;
            const b2BodyId id = bodyIdOf(b.id);
            if (b.type == RigidBody2DType::KINEMATIC) { b2Body_SetTargetTransform(id, b2WorldTransform{ toB2(p), toB2(q) }, dt, moved); }
            else if (moved) { b2Body_SetTransform(id, toB2(p), toB2(q)); }
            b.position = p;
            b.rotation = q;
        });
        // 2. 모양: 자기 정적 몸을 노드에 맞추고, 몸 틀에 견준 변환(스케일)이 바뀌었으면 다시 만듦
        pools->shapes.forEach([&](detail::PhysicsShape2DRec& s) {
            if (!s.id) { return; }
            vec2 bp;
            complex bq;
            if (s.body) {
                const b2WorldTransform xf = b2Body_GetTransform(bodyIdOf(s.body->id));
                bp = fromB2(xf.p);
                bq = fromB2(xf.q);
            }
            else {
                poseOf(s.transform, &bp, &bq);
                const b2BodyId own = bodyIdOf(s.ownBody);
                const b2WorldTransform xf = b2Body_GetTransform(own);
                if (xf.p.x != bp.x || xf.p.y != bp.y || xf.q.c != bq.re || xf.q.s != bq.im) { b2Body_SetTransform(own, toB2(bp), toB2(bq)); }
            }
            float rel[6];
            relativeOf(s.transform, bp, bq, rel);
            if (nearSame(rel, s.rel)) { return; }
            pools->invalidateEvents(s.node);
            if (s.kind == Collider2DKind::CHAIN) { b2DestroyChain(chainIdOf(s.id)); }
            else { b2DestroyShape(shapeIdOf(s.id), true); }
            s.id = 0;
            if (!buildShape(s)) { ++failures_; }
        });

        // 발판 값(사전 풀이 콜백이 읽음): 몸의 스텝 이동 어림, oneWay 의 월드 법선(몸 틀 견준 변환의 역전치 → 몸 회전)
        pools->bodies.forEach([&](detail::PhysicsBody2DRec& b) {
            if (!b.id) { b.stepTravel = 0.0f; return; }
            const b2Vec2 v = b2Body_GetLinearVelocity(bodyIdOf(b.id));
            b.stepTravel = std::sqrt(v.x * v.x + v.y * v.y) * dt;
        });
        pools->shapes.forEach([&](detail::PhysicsShape2DRec& s) {
            const vec2 o = s.material.oneWay;
            s.oneWayWorld = vec2(0, 0);
            if (!s.id || (o.x == 0.0f && o.y == 0.0f)) { return; }
            const float* r = s.rel;
            const float sign = r[0] * r[3] - r[1] * r[2] < 0.0f ? -1.0f : 1.0f;
            const vec2 local(sign * (r[3] * o.x - r[1] * o.y), sign * (-r[2] * o.x + r[0] * o.y));
            const b2BodyId body = s.body ? bodyIdOf(s.body->id) : bodyIdOf(s.ownBody);
            const vec2 w = fromB2(b2Body_GetRotation(body)).rotate(local);
            const float len = std::sqrt(w.x * w.x + w.y * w.y);
            if (len > 0.0f && std::isfinite(len)) { s.oneWayWorld = vec2(w.x / len, w.y / len); }
        });

        // 3. 스텝
        b2World_Step(world, dt, substeps_);
        ++steps_;

        // 4. 동적: 물리 → Transform2D(움직인 몸만 — Box2D 몸 이동 이벤트)
        const b2BodyEvents moves = b2World_GetBodyEvents(world);
        for (int i = 0; i < moves.moveCount; ++i) {
            const b2BodyMoveEvent& e = moves.moveEvents[i];
            auto* b = static_cast<detail::PhysicsBody2DRec*>(e.userData);
            if (!b || !b->transform || b->type != RigidBody2DType::DYNAMIC) { continue; }
            Transform2D<>& t = *b->transform;
            const vec2 p = fromB2(e.transform.p);
            const complex q = fromB2(e.transform.q);
            // 지역 회전 = (목표 전역 각 − 지금 전역 각) 을 지금 지역에 더함(부모가 회전 + 비균일 스케일이면 근사), 그 뒤 전역 위치
            vec2 cp;
            complex cq;
            poseOf(&t, &cp, &cq);
            t.setLocalRotation((q * cq.conjugate() * t.getLocalRotation()).normal());
            t.setGlobalPosition(p);
            b->position = p;
            b->rotation = q;
        }

        // 5. 이벤트
        Array<PhysicsEvent2D>& out = pools->stepEvents;
        out.clear();
        auto side = [](b2ShapeId id, bool* valid, Entity* node, Entity* body, uint64_t* raw) {
            *raw = rawOf(id);
            *valid = b2Shape_IsValid(id);
            if (!*valid) { return; }
            const auto* s = static_cast<const detail::PhysicsShape2DRec*>(b2Shape_GetUserData(id));
            if (!s) { return; }
            *node = s->node;
            *body = s->body ? s->body->node : Entity(nullptr);
        };
        auto push = [&](PhysicsEvent2DKind kind, b2ShapeId a, b2ShapeId b) -> PhysicsEvent2D& {
            PhysicsEvent2D e;
            e.kind = kind;
            e.step = steps_;
            side(a, &e.validA, &e.nodeA, &e.bodyA, &e.shapeA);
            side(b, &e.validB, &e.nodeB, &e.bodyB, &e.shapeB);
            out.pushBack(std::move(e));
            return out.back();
        };
        const b2ContactEvents contacts = b2World_GetContactEvents(world);
        for (int i = 0; i < contacts.beginCount; ++i) {
            const b2ContactBeginTouchEvent& c = contacts.beginEvents[i];
            PhysicsEvent2D& e = push(PhysicsEvent2DKind::CONTACT_BEGIN, c.shapeIdA, c.shapeIdB);
            if (b2Contact_IsValid(c.contactId)) {
                const b2ContactData data = b2Contact_GetData(c.contactId);
                e.normal = fromB2(data.manifold.normal);
                if (data.manifold.pointCount > 0) {
                    const b2Pos center = b2Body_GetWorldCenter(b2Shape_GetBody(c.shapeIdA));
                    e.point = fromB2(center) + fromB2(data.manifold.points[0].anchorA);
                }
                for (int k = 0; k < data.manifold.pointCount; ++k) { e.strength += data.manifold.points[k].totalNormalImpulse; }
            }
        }
        for (int i = 0; i < contacts.endCount; ++i) {
            push(PhysicsEvent2DKind::CONTACT_END, contacts.endEvents[i].shapeIdA, contacts.endEvents[i].shapeIdB);
        }
        for (int i = 0; i < contacts.hitCount; ++i) {
            const b2ContactHitEvent& h = contacts.hitEvents[i];
            PhysicsEvent2D& e = push(PhysicsEvent2DKind::HIT, h.shapeIdA, h.shapeIdB);
            e.point = fromB2(h.point);
            e.normal = fromB2(h.normal);
            e.strength = h.approachSpeed;
        }
        const b2SensorEvents sensors = b2World_GetSensorEvents(world);
        for (int i = 0; i < sensors.beginCount; ++i) {
            push(PhysicsEvent2DKind::SENSOR_BEGIN, sensors.beginEvents[i].sensorShapeId, sensors.beginEvents[i].visitorShapeId);
        }
        for (int i = 0; i < sensors.endCount; ++i) {
            push(PhysicsEvent2DKind::SENSOR_END, sensors.endEvents[i].sensorShapeId, sensors.endEvents[i].visitorShapeId);
        }
        for (const PhysicsEvent2D& e : out) { pools->tickEvents.pushBack(e); }

        // 발판이 닿아 있는 상대(다음 스텝 사전 풀이가 읽음)
        Array<b2ContactData> touchData;
        Array<b2ShapeId> segments;
        pools->shapes.forEach([&](detail::PhysicsShape2DRec& s) {
            s.touching.clear();
            if (!s.id || (s.oneWayWorld.x == 0.0f && s.oneWayWorld.y == 0.0f)) { return; }
            segments.clear();
            if (s.kind == Collider2DKind::CHAIN) {
                const int count = b2Chain_GetSegmentCount(chainIdOf(s.id));
                segments.resize(size_t(count));
                b2Chain_GetSegments(chainIdOf(s.id), segments.data(), count);
            }
            else { segments.pushBack(shapeIdOf(s.id)); }
            for (const b2ShapeId& g : segments) {
                touchData.resize(size_t(b2Shape_GetContactCapacity(g)));
                const int n = b2Shape_GetContactData(g, touchData.data(), int(touchData.size()));
                for (int k = 0; k < n; ++k) {
                    const b2ContactData& c = touchData[size_t(k)];
                    if (c.manifold.pointCount == 0) { continue; }
                    s.touching.pushBack(rawOf(B2_ID_EQUALS(c.shapeIdA, g) ? c.shapeIdB : c.shapeIdA));
                }
            }
        });

        // 6. 내려 통과 짝: 몸과 발판의 AABB 가 떨어졌으면 풂(끈 접촉은 닿음으로 치지 않아 끝 이벤트가 없음)
        for (size_t i = 0; i < pools->passPairs.size();) {
            const detail::PhysicsWorld2DPools::PassPair& p = pools->passPairs[i];
            bool apart = false;
            if (p.body->id && p.platform->id) {
                const b2AABB bb = b2Body_ComputeBounds(bodyIdOf(p.body->id));
                b2AABB pb;
                if (p.platform->kind == Collider2DKind::CHAIN) {
                    const b2ChainId chain = chainIdOf(p.platform->id);
                    const int count = b2Chain_GetSegmentCount(chain);
                    Array<b2ShapeId> segments;
                    segments.resize(size_t(count));
                    b2Chain_GetSegments(chain, segments.data(), count);
                    pb = b2Shape_GetBounds(segments[0]);
                    for (int k = 1; k < count; ++k) { pb = b2AABB_Union(pb, b2Shape_GetBounds(segments[size_t(k)])); }
                }
                else { pb = b2Shape_GetBounds(shapeIdOf(p.platform->id)); }
                apart = !b2AABB_Overlaps(bb, pb);
            }
            if (apart) { pools->passPairs.erase(&pools->passPairs[i]); }
            else { ++i; }
        }

        // 7. 디버그 그리기
        if (drawFlags_) { debugDrawNow(); }
    }

    // ---------------------------------------------------------------- 발판

    bool PhysicsWorld2D::passThrough(const Entity& body, const Entity& platform) {
        flush();
        detail::PhysicsBody2DRec* rec = nullptr;
        if (!detail::EntityInternal::isEmpty(body)) {
            if (const auto rb = body.getComponent<RigidBody2D, NEVER, 0, Reap::MarkCompact>()) { rec = rb->rec; }
        }
        detail::PhysicsShape2DRec* shape = nullptr;
        if (!detail::EntityInternal::isEmpty(platform)) {
            if (const auto c = platform.getComponent<CircleCollider2D, NEVER, 0, Reap::MarkCompact>()) { shape = c->rec; }
            else if (const auto c2 = platform.getComponent<CapsuleCollider2D, NEVER, 0, Reap::MarkCompact>()) { shape = c2->rec; }
            else if (const auto c3 = platform.getComponent<BoxCollider2D, NEVER, 0, Reap::MarkCompact>()) { shape = c3->rec; }
            else if (const auto c4 = platform.getComponent<PolygonCollider2D, NEVER, 0, Reap::MarkCompact>()) { shape = c4->rec; }
            else if (const auto c5 = platform.getComponent<ChainCollider2D, NEVER, 0, Reap::MarkCompact>()) { shape = c5->rec; }
        }
        if (!rec || !rec->id || !shape || !shape->id || rec->pools != pools.get() || shape->pools != pools.get()) {
            YR_DEBUG_ALERT("PhysicsWorld2D::passThrough: 이 맥락의 만든 RigidBody2D·모양이 아님");
            return false;
        }
        if (shape->material.oneWay.x == 0.0f && shape->material.oneWay.y == 0.0f) {
            YR_DEBUG_ALERT("PhysicsWorld2D::passThrough: 발판이 oneWay 모양이 아님");
            return false;
        }
        // 잠든 몸의 접촉은 갱신되지 않아 사전 풀이가 불리지 않음(발판에 얹혀 쉬던 몸)
        b2Body_SetAwake(bodyIdOf(rec->id), true);
        for (const detail::PhysicsWorld2DPools::PassPair& p : pools->passPairs) {
            if (p.body == rec && p.platform == shape) { return true; }
        }
        pools->passPairs.pushBack({ rec, shape });
        return true;
    }

    // ---------------------------------------------------------------- 질의

    bool PhysicsWorld2D::rayCast(const vec2& from, const vec2& to, PhysicsHit2D* out, const PhysicsQueryFilter2D& filter) {
        flush();
        if (!pools->world || !out || !finite(from) || !finite(to)) { return false; }
        PhysicsHit2D hit;
        CastClosest c{ &hit };
        b2World_CastRay(worldIdOf(pools->world), toB2(from), toB2(to - from), queryFilter(filter), &castClosest, &c);
        if (c.hit) { *out = std::move(hit); }
        return c.hit;
    }

    uint32_t PhysicsWorld2D::rayCastAll(const vec2& from, const vec2& to, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        if (!pools->world || !finite(from) || !finite(to)) { return 0; }
        RayGather g{ out };
        b2World_CastRay(worldIdOf(pools->world), toB2(from), toB2(to - from), queryFilter(filter), &rayCollect, &g);
        // 비율 차례(같으면 모양 id) — 끼워 넣기 정렬
        Array<PhysicsHit2D>& a = *out;
        for (size_t i = 1; i < a.size(); ++i) {
            PhysicsHit2D v = std::move(a[i]);
            size_t j = i;
            while (j > 0 && (a[j - 1].fraction > v.fraction || (a[j - 1].fraction == v.fraction && a[j - 1].shape > v.shape))) {
                a[j] = std::move(a[j - 1]);
                --j;
            }
            a[j] = std::move(v);
        }
        return uint32_t(a.size());
    }

    uint32_t PhysicsWorld2D::overlap(const vec2* points, uint32_t count, float radius, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        b2ShapeProxy proxy;
        if (!pools->world || !proxyOf(points, count, radius, &proxy)) { return 0; }
        Array<uint64_t>& ids = impl_->ids;
        ids.clear();
        OverlapGather g{ &ids };
        b2World_OverlapShape(worldIdOf(pools->world), b2Vec2{ 0.0f, 0.0f }, &proxy, queryFilter(filter), &overlapCollect, &g);
        sortIds(ids);
        for (uint64_t id : ids) {
            PhysicsHit2D h;
            hitOf(shapeIdOf(id), &h);
            out->pushBack(std::move(h));
        }
        return uint32_t(out->size());
    }

    uint32_t PhysicsWorld2D::overlapBounds(const vec2& min, const vec2& max, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        if (!pools->world || !finite(min) || !finite(max) || !(min.x <= max.x) || !(min.y <= max.y)) { return 0; }
        Array<uint64_t>& ids = impl_->ids;
        ids.clear();
        OverlapGather g{ &ids };
        b2World_OverlapAABB(worldIdOf(pools->world), b2Vec2{ 0.0f, 0.0f }, b2AABB{ toB2(min), toB2(max) }, queryFilter(filter), &overlapCollect, &g);
        sortIds(ids);
        for (uint64_t id : ids) {
            PhysicsHit2D h;
            hitOf(shapeIdOf(id), &h);
            out->pushBack(std::move(h));
        }
        return uint32_t(out->size());
    }

    bool PhysicsWorld2D::shapeCast(const vec2* points, uint32_t count, float radius, const vec2& translation, PhysicsHit2D* out,
                                   const PhysicsQueryFilter2D& filter) {
        flush();
        b2ShapeProxy proxy;
        if (!pools->world || !out || !finite(translation) || !proxyOf(points, count, radius, &proxy)) { return false; }
        PhysicsHit2D hit;
        CastClosest c{ &hit };
        b2World_CastShape(worldIdOf(pools->world), b2Vec2{ 0.0f, 0.0f }, &proxy, toB2(translation), queryFilter(filter), &castClosest, &c);
        if (c.hit) { *out = std::move(hit); }
        return c.hit;
    }

    // ---------------------------------------------------------------- 디버그 그리기

    bool PhysicsWorld2D::setDebugDraw(Scene2D<>* scene, const SpritePipeline* pipeline, uint32_t flags) {
        Impl& d = *impl_;
        if (!flags || !scene || !pipeline) {
            d.removeItems();
            d.scene = nullptr;
            drawFlags_ = 0;
            return true;
        }
        if (!d.materials) {
            if (!d.shapeMaterial.create(*pipeline) || !d.polygonMaterial.create(*pipeline) || !d.lineMaterial.create(*pipeline)) {
                LOGWARN("[physics2d] debug draw materials could not be created");
                drawFlags_ = 0;
                return false;
            }
            d.materials = true;
            d.shapes.item.setMaterial(&d.shapeMaterial);
            d.polygons.item.setMaterial(&d.polygonMaterial);
            d.lines.item.setMaterial(&d.lineMaterial);
            // 맨 위(같은 우선순위 안에서는 다각형 → 원·캡슐 → 선)
            d.polygons.item.setSortPriority(INT16_MAX);
            d.shapes.item.setSortPriority(INT16_MAX);
            d.lines.item.setSortPriority(INT16_MAX);
            d.polygons.item.setSortBias(0.0f);
            d.shapes.item.setSortBias(1.0f);
            d.lines.item.setSortBias(2.0f);
        }
        if (d.scene != scene) {
            d.removeItems();
            d.scene = scene;
        }
        if (!d.added) {
            // 씬은 지역 경계가 빈 항목을 받지 않음: 아직 그린 것이 없을 때(빈 월드) 그리기 범위 전체를 줌. 그린 뒤에는 렌더러가 실제 경계로 바꿈.
            const AABB2D all(vec2(-DEBUG_DRAW_EXTENT, -DEBUG_DRAW_EXTENT), vec2(DEBUG_DRAW_EXTENT, DEBUG_DRAW_EXTENT));
            for (RenderItem2D<>* item : { &d.polygons.item, &d.shapes.item, &d.lines.item }) {
                if (item->getLocalAABB().isEmpty()) { item->setLocalAABB(all); }
            }
            if (!scene->add(&d.polygons.item) || !scene->add(&d.shapes.item) || !scene->add(&d.lines.item)) {
                d.removeItems();
                d.scene = nullptr;
                drawFlags_ = 0;
                return false;
            }
            d.added = true;
        }
        drawFlags_ = flags;
        debugDrawNow();
        return true;
    }

    void PhysicsWorld2D::debugDrawNow() {
        Impl& d = *impl_;
        if (!drawFlags_ || !d.added || !pools->world) { return; }
        flush();
        d.sdf.clear();
        d.polygonPoints.clear();
        d.polygonRanges.clear();
        d.linePoints.clear();
        d.lineRanges.clear();

        b2DebugDraw draw = b2DefaultDebugDraw();
        draw.DrawPolygonFcn = &Impl::drawPolygon;
        draw.DrawSolidPolygonFcn = &Impl::drawSolidPolygon;
        draw.DrawCircleFcn = &Impl::drawCircle;
        draw.DrawSolidCircleFcn = &Impl::drawSolidCircle;
        draw.DrawSolidCapsuleFcn = &Impl::drawSolidCapsule;
        draw.DrawLineFcn = &Impl::drawLine;
        draw.DrawTransformFcn = &Impl::drawTransform;
        draw.DrawPointFcn = &Impl::drawPoint;
        draw.DrawStringFcn = &Impl::drawString;
        draw.DrawBoundsFcn = &Impl::drawBounds;
        draw.context = &d;
        draw.drawingBounds = b2AABB{ b2Vec2{ -DEBUG_DRAW_EXTENT, -DEBUG_DRAW_EXTENT }, b2Vec2{ DEBUG_DRAW_EXTENT, DEBUG_DRAW_EXTENT } };
        draw.drawShapes = (drawFlags_ & DRAW_SHAPES) != 0;
        draw.drawContacts = (drawFlags_ & DRAW_CONTACTS) != 0;
        draw.drawContactNormals = (drawFlags_ & DRAW_CONTACTS) != 0;
        draw.drawBounds = (drawFlags_ & DRAW_BOUNDS) != 0;
        draw.drawJoints = (drawFlags_ & DRAW_JOINTS) != 0;
        draw.drawMass = (drawFlags_ & DRAW_MASS) != 0;
        b2World_Draw(worldIdOf(pools->world), &draw);

        // 모은 점 → 엔진 배치(점 배열이 다 자란 뒤 가리킴)
        d.polygonList.clear();
        for (size_t i = 0; i + 2 < d.polygonRanges.size(); i += 3) {
            Polygon p;
            p.points = d.polygonPoints.data() + d.polygonRanges[i];
            p.count = d.polygonRanges[i + 1];
            p.color = d.polygonRanges[i + 2];
            d.polygonList.pushBack(p);
        }
        d.lineList.clear();
        for (size_t i = 0; i + 3 < d.lineRanges.size(); i += 4) {
            Polyline l;
            l.points = d.linePoints.data() + d.lineRanges[i];
            l.count = d.lineRanges[i + 1];
            l.color = d.lineRanges[i + 2];
            l.closed = d.lineRanges[i + 3] != 0;
            l.width = 1.0f;
            l.pixelWidth = true;
            l.join = LineJoin::BEVEL;
            d.lineList.pushBack(l);
        }
        d.shapes.setShapes(d.sdf.data(), uint32_t(d.sdf.size()));
        d.polygons.setPolygons(d.polygonList.data(), uint32_t(d.polygonList.size()));
        d.lines.setLines(d.lineList.data(), uint32_t(d.lineList.size()));
    }

}
