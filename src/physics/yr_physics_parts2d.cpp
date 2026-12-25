#include "yr_physics_world2d.h"

#include "../core/yr_log.h"
#include "../scene/yr_stage_scene2d.h"

#include <cmath>
#include <type_traits>

// 2D 물리 부품 등록(spec-52 PH2 축 3): RigidBody2D 와 모양 다섯, 타일맵 충돌(PH4 — TileMapCollider2D·TileCollisionKind2D).
// 놓기 훅은 칸을 레코드에 옮기고 만들기 줄에 쌓기만 합니다(만들기는 PhysicsWorld2D::flush — 다음 스텝 앞·질의 앞).

namespace yr {

    namespace {
        bool finiteV(const vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
        bool nonNegative(float v) { return v >= 0.0f && std::isfinite(v); }

        bool materialOk(const Collider2DMaterial& m) {
            return nonNegative(m.friction) && nonNegative(m.restitution) && nonNegative(m.density) && finiteV(m.oneWay) && std::isfinite(m.tangentSpeed);
        }

        /// 모양 공통 칸(이름이 같은 nested 칸 — 모양 다섯·타일 충돌·종류 표가 함께 씀).
        template<class P> void commonFields(Array<StageFieldDesc>* out) {
            const StageFieldDesc common[] = {
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::friction>("friction"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::restitution>("restitution"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::density>("density"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::sensor>("sensor"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::category>("category"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::mask>("mask"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::contactEvents>("contactEvents"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::hitEvents>("hitEvents"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::sensorEvents>("sensorEvents"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::oneWay>("oneWay"),
                StageRegistry::nestedField<&P::material, &Collider2DMaterial::tangentSpeed>("tangentSpeed"),
            };
            for (const StageFieldDesc& d : common) { out->pushBack(d); }
        }

        /// 이 노드에 붙은 모양 부품 수(노드 하나에 모양 하나).
        uint32_t collidersOn(const Entity& e) {
            uint32_t n = 0;
            if (e.getComponent<CircleCollider2D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<CapsuleCollider2D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<BoxCollider2D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<PolygonCollider2D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<ChainCollider2D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<TileMapCollider2D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            return n;
        }

        template<class T> struct Tag { using type = T; };

        Transform2D<>* transformOf(const Entity& e) {
            const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
            return t ? t->transform : nullptr;
        }
    }

    bool PhysicsWorld2D::registerParts(StageRegistry& registry) {
        if (registry.editing()) { setRunning(false); }
        bool ok = true;

        // ---- RigidBody2D
        {
            StageRegistry::Part p;
            p.name = "RigidBody2D";
            p.typeId = typeId<RigidBody2D>();
            p.context = this;
            p.fields = {
                StageRegistry::enumField<&RigidBody2D::type>("kind", { { "STATIC", int64_t(RigidBody2DType::STATIC) },
                                                                       { "KINEMATIC", int64_t(RigidBody2DType::KINEMATIC) },
                                                                       { "DYNAMIC", int64_t(RigidBody2DType::DYNAMIC) } }),
                StageRegistry::field<&RigidBody2D::linearVelocity>("linearVelocity"),
                StageRegistry::field<&RigidBody2D::angularVelocity, UiAngle>("angularVelocity", {}),
                StageRegistry::field<&RigidBody2D::linearDamping>("linearDamping"),
                StageRegistry::field<&RigidBody2D::angularDamping>("angularDamping"),
                StageRegistry::field<&RigidBody2D::gravityScale>("gravityScale"),
                StageRegistry::field<&RigidBody2D::fixedRotation>("fixedRotation"),
                StageRegistry::field<&RigidBody2D::bullet>("bullet"),
                StageRegistry::field<&RigidBody2D::allowSleep>("allowSleep"),
                StageRegistry::field<&RigidBody2D::awake>("awake"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.add = +[](void* c, const Entity& e) -> void* {
                PhysicsWorld2D& w = *static_cast<PhysicsWorld2D*>(c);
                RigidBody2D* x = e.addComponent<RigidBody2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->rec) {
                    x->pools = w.pools_;
                    x->ticket = w.pools_->bodies.emplace();
                    x->rec = w.pools_->bodies.find(x->ticket);
                    x->rec->pools = w.pools_.get();
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<RigidBody2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                RigidBody2D& x = *static_cast<RigidBody2D*>(part);
                if (!finiteV(x.linearVelocity) || !std::isfinite(x.angularVelocity) || !nonNegative(x.linearDamping) ||
                    !nonNegative(x.angularDamping) || !std::isfinite(x.gravityScale) || uint32_t(x.type) > uint32_t(RigidBody2DType::DYNAMIC)) {
                    YR_DEBUG_ALERT("RigidBody2D: 속도·gravityScale 은 유한, damping 은 0 이상 유한");
                    return false;
                }
                detail::PhysicsBody2DRec& r = *x.rec;
                if (r.pending || r.id || !r.pools->world) { return true; }   // 이미 놓음(같은 부품을 두 번 마무리하지 않음) 또는 월드 없음
                r.node = e;
                r.transform = transformOf(e);
                r.type = x.type;
                r.linearVelocity = x.linearVelocity;
                r.angularVelocity = x.angularVelocity;
                r.linearDamping = x.linearDamping;
                r.angularDamping = x.angularDamping;
                r.gravityScale = x.gravityScale;
                r.fixedRotation = x.fixedRotation;
                r.bullet = x.bullet;
                r.allowSleep = x.allowSleep;
                r.awake = x.awake;
                if (r.transform) { r.pools->bodyByTransform[static_cast<const void*>(static_cast<const detail::TransformNode*>(r.transform))] = &r; }
                r.pending = true;
                r.pools->pendingBodies.pushBack(&r);
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- 모양 다섯: 공통 칸·추가·검사는 같고, 모양 칸과 그 검사만 다름
        auto collider = [&](auto tag, const char* name, std::initializer_list<StageFieldDesc> shapeFields) {
            using P = typename decltype(tag)::type;
            StageRegistry::Part p;
            p.name = name;
            p.typeId = typeId<P>();
            p.context = this;
            for (const StageFieldDesc& d : shapeFields) { p.fields.pushBack(d); }
            commonFields<P>(&p.fields);
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.add = +[](void* c, const Entity& e) -> void* {
                PhysicsWorld2D& w = *static_cast<PhysicsWorld2D*>(c);
                P* x = e.addComponent<P, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->rec) {
                    x->pools = w.pools_;
                    x->ticket = w.pools_->shapes.emplace();
                    x->rec = w.pools_->shapes.find(x->ticket);
                    x->rec->pools = w.pools_.get();
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<P, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                P& x = *static_cast<P*>(part);
                const Collider2DMaterial& m = x.material;
                if (!materialOk(m)) {
                    YR_DEBUG_ALERT("Collider2D: friction·restitution·density 는 0 이상 유한, oneWay·tangentSpeed 는 유한");
                    return false;
                }
                if (collidersOn(e) > 1) {
                    YR_DEBUG_ALERT("Collider2D: 노드 하나에 모양 하나(여러 모양은 자식 노드로)");
                    return false;
                }
                detail::PhysicsShape2DRec& r = *x.rec;
                if (r.pending || r.id || !r.pools->world) { return true; }
                if constexpr (std::is_same_v<P, CircleCollider2D>) {
                    if (!finiteV(x.center) || !(x.radius > 0.0f) || !std::isfinite(x.radius)) {
                        YR_DEBUG_ALERT("CircleCollider2D: center 유한, radius 양수 유한");
                        return false;
                    }
                    r.kind = Collider2DKind::CIRCLE;
                    r.a = x.center;
                    r.radius = x.radius;
                }
                else if constexpr (std::is_same_v<P, CapsuleCollider2D>) {
                    if (!finiteV(x.center1) || !finiteV(x.center2) || !(x.radius > 0.0f) || !std::isfinite(x.radius)) {
                        YR_DEBUG_ALERT("CapsuleCollider2D: center1·center2 유한, radius 양수 유한");
                        return false;
                    }
                    r.kind = Collider2DKind::CAPSULE;
                    r.a = x.center1;
                    r.b = x.center2;
                    r.radius = x.radius;
                }
                else if constexpr (std::is_same_v<P, BoxCollider2D>) {
                    if (!(x.size.x > 0.0f) || !(x.size.y > 0.0f) || !finiteV(x.size) || !finiteV(x.center) || !std::isfinite(x.angle) ||
                        !nonNegative(x.radius)) {
                        YR_DEBUG_ALERT("BoxCollider2D: size 양수 유한, center·angle 유한, radius 0 이상 유한");
                        return false;
                    }
                    r.kind = Collider2DKind::BOX;
                    r.a = x.center;
                    r.b = x.size;
                    r.angle = x.angle;
                    r.radius = x.radius;
                }
                else if constexpr (std::is_same_v<P, PolygonCollider2D>) {
                    bool good = x.points.size() >= 3 && x.points.size() <= 8 && nonNegative(x.radius);
                    for (const vec2& v : x.points) { good = good && finiteV(v); }
                    if (!good) {
                        YR_DEBUG_ALERT("PolygonCollider2D: 점 3~8 개 유한, radius 0 이상 유한", uint32_t(x.points.size()));
                        return false;
                    }
                    r.kind = Collider2DKind::POLYGON;
                    r.points = x.points.clone();
                    r.radius = x.radius;
                }
                else if constexpr (std::is_same_v<P, TileMapCollider2D>) {
                    if (m.oneWay.x != 0.0f || m.oneWay.y != 0.0f) {
                        YR_DEBUG_ALERT("TileMapCollider2D: oneWay 는 쓰지 않음(한 방향 칸은 TileCollisionKind2D 의 ONE_WAY)");
                        return false;
                    }
                    r.kind = Collider2DKind::TILEMAP;
                    r.layerName = String(x.layer.data(), x.layer.size());
                }
                else {
                    bool good = x.points.size() >= (x.loop ? 3u : 2u);
                    for (const vec2& v : x.points) { good = good && finiteV(v); }
                    if (!good) {
                        YR_DEBUG_ALERT("ChainCollider2D: 점 유한, 열린 사슬 2 개 이상·loop 3 개 이상", uint32_t(x.points.size()));
                        return false;
                    }
                    r.kind = Collider2DKind::CHAIN;
                    r.points = x.points.clone();
                    r.loop = x.loop;
                }
                r.node = e;
                r.transform = transformOf(e);
                r.material = m;
                r.pending = true;
                r.pools->pendingShapes.pushBack(&r);
                return true;
            };
            return registry.registerPart(std::move(p));
        };

        ok = collider(Tag<CircleCollider2D>{}, "CircleCollider2D", {
                StageRegistry::field<&CircleCollider2D::center>("center"),
                StageRegistry::field<&CircleCollider2D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<CapsuleCollider2D>{}, "CapsuleCollider2D", {
                StageRegistry::field<&CapsuleCollider2D::center1>("center1"),
                StageRegistry::field<&CapsuleCollider2D::center2>("center2"),
                StageRegistry::field<&CapsuleCollider2D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<BoxCollider2D>{}, "BoxCollider2D", {
                StageRegistry::field<&BoxCollider2D::size>("size"),
                StageRegistry::field<&BoxCollider2D::center>("center"),
                StageRegistry::field<&BoxCollider2D::angle, UiAngle>("angle", {}),
                StageRegistry::field<&BoxCollider2D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<PolygonCollider2D>{}, "PolygonCollider2D", {
                StageRegistry::field<&PolygonCollider2D::points>("points"),
                StageRegistry::field<&PolygonCollider2D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<ChainCollider2D>{}, "ChainCollider2D", {
                StageRegistry::field<&ChainCollider2D::points>("points"),
                StageRegistry::field<&ChainCollider2D::loop>("loop"),
            }) && ok;
        ok = collider(Tag<TileMapCollider2D>{}, "TileMapCollider2D", {
                StageRegistry::field<&TileMapCollider2D::layer>("layer"),
            }) && ok;

        // ---- TileCollisionKind2D: 종류 표의 한 줄(놓으면 그 판을 올려 타일 충돌이 다음 스텝 앞에서 다시 지음)
        {
            StageRegistry::Part p;
            p.name = "TileCollisionKind2D";
            p.typeId = typeId<TileCollisionKind2D>();
            p.context = this;
            p.fields = {
                StageRegistry::field<&TileCollisionKind2D::collider>("collider"),
                StageRegistry::field<&TileCollisionKind2D::kind>("kind"),
                StageRegistry::enumField<&TileCollisionKind2D::shape>("shape", { { "SOLID", int64_t(TileCollision2DShape::SOLID) },
                                                                                  { "POLYGON", int64_t(TileCollision2DShape::POLYGON) },
                                                                                  { "ONE_WAY", int64_t(TileCollision2DShape::ONE_WAY) } }),
                StageRegistry::field<&TileCollisionKind2D::points>("points"),
            };
            commonFields<TileCollisionKind2D>(&p.fields);
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.add = +[](void* c, const Entity& e) -> void* {
                PhysicsWorld2D& w = *static_cast<PhysicsWorld2D*>(c);
                TileCollisionKind2D* x = e.addComponent<TileCollisionKind2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->rec) {
                    x->pools = w.pools_;
                    x->ticket = w.pools_->tileKinds.emplace();
                    x->rec = w.pools_->tileKinds.find(x->ticket);
                    x->rec->pools = w.pools_.get();
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<TileCollisionKind2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.finish = +[](void*, void* part, const Entity&, const Entity&) -> bool {
                TileCollisionKind2D& x = *static_cast<TileCollisionKind2D*>(part);
                const Collider2DMaterial& m = x.material;
                if (!materialOk(m)) {
                    YR_DEBUG_ALERT("TileCollisionKind2D: friction·restitution·density 는 0 이상 유한, oneWay·tangentSpeed 는 유한");
                    return false;
                }
                if (x.kind < 1 || x.kind > 255 || uint32_t(x.shape) > uint32_t(TileCollision2DShape::ONE_WAY)) {
                    YR_DEBUG_ALERT("TileCollisionKind2D: kind 는 1~255", x.kind);
                    return false;
                }
                if (x.shape == TileCollision2DShape::SOLID && (m.oneWay.x != 0.0f || m.oneWay.y != 0.0f)) {
                    YR_DEBUG_ALERT("TileCollisionKind2D: SOLID 는 oneWay 를 쓰지 않음(ONE_WAY 나 POLYGON 으로)");
                    return false;
                }
                if (x.shape == TileCollision2DShape::POLYGON) {
                    bool good = x.points.size() >= 3 && x.points.size() <= 8;
                    for (const vec2& v : x.points) { good = good && v.x >= 0.0f && v.x <= 1.0f && v.y >= 0.0f && v.y <= 1.0f; }
                    if (!good) {
                        YR_DEBUG_ALERT("TileCollisionKind2D: POLYGON 점은 3~8 개, 칸 안 비율 0~1", uint32_t(x.points.size()));
                        return false;
                    }
                }
                detail::PhysicsTileKind2DRec& r = *x.rec;
                if (r.placed || !r.pools->world) { return true; }
                r.kind = uint8_t(x.kind);
                r.shape = x.shape;
                r.points = x.points.clone();
                r.material = m;
                r.placed = true;
                ++r.pools->tileKindsVersion;
                return true;
            };
            // collider(@ 참조)는 마무리 훅 뒤에 풀림: 준비 훅에서 레코드에
            p.ready = +[](void*, void* part, const Entity&) {
                TileCollisionKind2D& x = *static_cast<TileCollisionKind2D*>(part);
                detail::PhysicsTileKind2DRec& r = *x.rec;
                if (!r.placed || r.collider == x.collider) { return; }
                if (detail::EntityInternal::isEmpty(x.collider)) { LOGWARN("[physics2d] TileCollisionKind2D: no collider node (row ignored); kind:", x.kind); }
                r.collider = x.collider;
                ++r.pools->tileKindsVersion;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }
        return ok;
    }

}
