#include "yr_physics_world3d.h"

#include "../core/yr_log.h"
#include "../scene/yr_stage_scene.h"

#include <cmath>
#include <type_traits>

// 3D 물리 부품 등록(spec-59 PJ2·PJ3·PJ4 축 3·7): RigidBody3D 와 모양 일곱(구·상자·캡슐·원기둥·볼록 껍질·메시·높이장), CharacterController3D.
// 놓기 훅은 칸을 레코드에 옮기고 만들기 줄에 쌓기만 합니다(만들기는 PhysicsWorld3D::flush — 다음 스텝 앞·질의 앞).

namespace yr {

    namespace {
        bool finiteV(const vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
        bool finiteQ(const quat& q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w) && q.length() > 0.0f; }
        bool nonNegative(float v) { return v >= 0.0f && std::isfinite(v); }
        bool positive(float v) { return v > 0.0f && std::isfinite(v); }

        bool materialOk(const Collider3DMaterial& m) {
            return nonNegative(m.friction) && nonNegative(m.restitution) && positive(m.density) && finiteV(m.tangentSpeed) && finiteV(m.oneWay);
        }

        /// 모양 공통 칸(이름이 같은 nested 칸 — 모양 다섯이 함께 씀, 2D 와 같은 이름).
        template<class P> void commonFields(Array<StageFieldDesc>* out) {
            const StageFieldDesc common[] = {
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::friction>("friction"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::restitution>("restitution"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::density>("density"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::sensor>("sensor"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::category>("category"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::mask>("mask"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::contactEvents>("contactEvents"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::hitEvents>("hitEvents"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::sensorEvents>("sensorEvents"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::tangentSpeed>("tangentSpeed"),
                StageRegistry::nestedField<&P::material, &Collider3DMaterial::oneWay>("oneWay"),
            };
            for (const StageFieldDesc& d : common) { out->pushBack(d); }
        }

        /// 이 노드에 붙은 모양 부품 수(노드 하나에 모양 하나).
        uint32_t collidersOn(const Entity& e) {
            uint32_t n = 0;
            if (e.getComponent<SphereCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<BoxCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<CapsuleCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<CylinderCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<ConvexHullCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<MeshCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            if (e.getComponent<HeightFieldCollider3D, NEVER, 0, Reap::MarkCompact>()) { ++n; }
            return n;
        }

        template<class T> struct Tag { using type = T; };

        Transform3D<>* transformOf(const Entity& e) {
            const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
            return t ? t->transform : nullptr;
        }
    }

    bool PhysicsWorld3D::registerParts(StageRegistry& registry) {
        if (registry.editing()) { setRunning(false); }
        bool ok = true;

        // ---- RigidBody3D
        {
            StageRegistry::Part p;
            p.name = "RigidBody3D";
            p.typeId = typeId<RigidBody3D>();
            p.context = this;
            p.fields = {
                StageRegistry::enumField<&RigidBody3D::type>("kind", { { "STATIC", int64_t(RigidBody3DType::STATIC) },
                                                                       { "KINEMATIC", int64_t(RigidBody3DType::KINEMATIC) },
                                                                       { "DYNAMIC", int64_t(RigidBody3DType::DYNAMIC) } }),
                StageRegistry::field<&RigidBody3D::linearVelocity>("linearVelocity"),
                StageRegistry::field<&RigidBody3D::angularVelocity>("angularVelocity"),
                StageRegistry::field<&RigidBody3D::linearDamping>("linearDamping"),
                StageRegistry::field<&RigidBody3D::angularDamping>("angularDamping"),
                StageRegistry::field<&RigidBody3D::gravityScale>("gravityScale"),
                StageRegistry::field<&RigidBody3D::fixedRotation>("fixedRotation"),
                StageRegistry::field<&RigidBody3D::bullet>("bullet"),
                StageRegistry::field<&RigidBody3D::allowSleep>("allowSleep"),
                StageRegistry::field<&RigidBody3D::awake>("awake"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.add = +[](void* c, const Entity& e) -> void* {
                PhysicsWorld3D& w = *static_cast<PhysicsWorld3D*>(c);
                RigidBody3D* x = e.addComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->rec) {
                    x->pools = w.pools_;
                    x->ticket = w.pools_->bodies.emplace();
                    x->rec = w.pools_->bodies.find(x->ticket);
                    x->rec->pools = w.pools_.get();
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                RigidBody3D& x = *static_cast<RigidBody3D*>(part);
                if (!finiteV(x.linearVelocity) || !finiteV(x.angularVelocity) || !nonNegative(x.linearDamping) || !nonNegative(x.angularDamping) ||
                    !std::isfinite(x.gravityScale) || uint32_t(x.type) > uint32_t(RigidBody3DType::DYNAMIC)) {
                    YR_DEBUG_ALERT("RigidBody3D: 속도·gravityScale 은 유한, damping 은 0 이상 유한");
                    return false;
                }
                detail::PhysicsBody3DRec& r = *x.rec;
                if (r.placed || !r.pools->world) { return true; }   // 이미 놓음(같은 부품을 두 번 마무리하지 않음) 또는 월드 없음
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
                r.placed = true;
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
                PhysicsWorld3D& w = *static_cast<PhysicsWorld3D*>(c);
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
                const Collider3DMaterial& m = x.material;
                if (!materialOk(m)) {
                    YR_DEBUG_ALERT("Collider3D: friction·restitution 은 0 이상 유한, density 는 양수 유한, tangentSpeed·oneWay 는 유한");
                    return false;
                }
                if (collidersOn(e) > 1 || e.getComponent<CharacterController3D, NEVER, 0, Reap::MarkCompact>()) {
                    YR_DEBUG_ALERT("Collider3D: 노드 하나에 모양 하나(여러 모양은 자식 노드로), 캐릭터 노드엔 모양을 두지 않음");
                    return false;
                }
                detail::PhysicsShape3DRec& r = *x.rec;
                if (r.pending || r.shape || !r.pools->world) { return true; }
                if constexpr (std::is_same_v<P, SphereCollider3D>) {
                    if (!finiteV(x.center) || !positive(x.radius)) {
                        YR_DEBUG_ALERT("SphereCollider3D: center 유한, radius 양수 유한");
                        return false;
                    }
                    r.kind = Collider3DKind::SPHERE;
                    r.center = x.center;
                    r.radius = x.radius;
                }
                else if constexpr (std::is_same_v<P, BoxCollider3D>) {
                    if (!positive(x.size.x) || !positive(x.size.y) || !positive(x.size.z) || !finiteV(x.center) || !finiteQ(x.rotation)) {
                        YR_DEBUG_ALERT("BoxCollider3D: size 양수 유한, center·rotation 유한");
                        return false;
                    }
                    r.kind = Collider3DKind::BOX;
                    r.center = x.center;
                    r.rotation = x.rotation.normal();
                    r.size = x.size;
                }
                else if constexpr (std::is_same_v<P, CapsuleCollider3D> || std::is_same_v<P, CylinderCollider3D>) {
                    if (!finiteV(x.center) || !finiteQ(x.rotation) || !positive(x.halfHeight) || !positive(x.radius)) {
                        YR_DEBUG_ALERT("Capsule·CylinderCollider3D: center·rotation 유한, halfHeight·radius 양수 유한");
                        return false;
                    }
                    r.kind = std::is_same_v<P, CapsuleCollider3D> ? Collider3DKind::CAPSULE : Collider3DKind::CYLINDER;
                    r.center = x.center;
                    r.rotation = x.rotation.normal();
                    r.halfHeight = x.halfHeight;
                    r.radius = x.radius;
                }
                else if constexpr (std::is_same_v<P, MeshCollider3D>) {
                    const MeshAsset* mesh = x.mesh.get();
                    if (!mesh || !mesh->hasCpuCopy() || x.lod >= mesh->lodCount() || x.part < -1 || (x.part >= 0 && uint32_t(x.part) >= mesh->partCount())) {
                        YR_DEBUG_ALERT("MeshCollider3D: mesh 는 CPU 사본이 있는 메시(yr_gltf --cpu-copy), lod·part 는 그 메시 안(part −1 = 모두)",
                                       mesh ? uint32_t(mesh->hasCpuCopy()) : 0u, x.lod, uint32_t(x.part));
                        return false;
                    }
                    r.kind = Collider3DKind::MESH;
                    r.mesh = x.mesh;
                    r.lod = x.lod;
                    r.part = x.part;
                    r.convex = x.convex;
                }
                else if constexpr (std::is_same_v<P, HeightFieldCollider3D>) {
                    const size_t count = x.heights.size();
                    uint32_t n = uint32_t(std::sqrt(double(count)) + 0.5);
                    bool good = n >= 3 && size_t(n) * n == count && positive(x.scale.x) && positive(x.scale.y) && positive(x.scale.z) && finiteV(x.offset) &&
                                !std::isnan(x.holeBelow);
                    for (float h : x.heights) { good = good && std::isfinite(h); }
                    if (!good) {
                        YR_DEBUG_ALERT("HeightFieldCollider3D: heights 는 N×N(N ≥ 3) 유한, scale 양수 유한, offset 유한", uint32_t(count));
                        return false;
                    }
                    r.kind = Collider3DKind::HEIGHT_FIELD;
                    r.heights = x.heights.clone();
                    r.samples = n;
                    r.heightScale = x.scale;
                    r.heightOffset = x.offset;
                    r.holeBelow = x.holeBelow;
                }
                else {
                    bool good = x.points.size() >= 4;
                    for (const vec3& v : x.points) { good = good && finiteV(v); }
                    if (!good) {
                        YR_DEBUG_ALERT("ConvexHullCollider3D: 점 4 개 이상 유한", uint32_t(x.points.size()));
                        return false;
                    }
                    r.kind = Collider3DKind::CONVEX_HULL;
                    r.points = x.points.clone();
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

        ok = collider(Tag<SphereCollider3D>{}, "SphereCollider3D", {
                StageRegistry::field<&SphereCollider3D::center>("center"),
                StageRegistry::field<&SphereCollider3D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<BoxCollider3D>{}, "BoxCollider3D", {
                StageRegistry::field<&BoxCollider3D::size>("size"),
                StageRegistry::field<&BoxCollider3D::center>("center"),
                StageRegistry::field<&BoxCollider3D::rotation>("rotation"),
            }) && ok;
        ok = collider(Tag<CapsuleCollider3D>{}, "CapsuleCollider3D", {
                StageRegistry::field<&CapsuleCollider3D::center>("center"),
                StageRegistry::field<&CapsuleCollider3D::rotation>("rotation"),
                StageRegistry::field<&CapsuleCollider3D::halfHeight>("halfHeight"),
                StageRegistry::field<&CapsuleCollider3D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<CylinderCollider3D>{}, "CylinderCollider3D", {
                StageRegistry::field<&CylinderCollider3D::center>("center"),
                StageRegistry::field<&CylinderCollider3D::rotation>("rotation"),
                StageRegistry::field<&CylinderCollider3D::halfHeight>("halfHeight"),
                StageRegistry::field<&CylinderCollider3D::radius>("radius"),
            }) && ok;
        ok = collider(Tag<ConvexHullCollider3D>{}, "ConvexHullCollider3D", {
                StageRegistry::field<&ConvexHullCollider3D::points>("points"),
            }) && ok;
        ok = collider(Tag<MeshCollider3D>{}, "MeshCollider3D", {
                StageRegistry::field<&MeshCollider3D::mesh>("mesh"),
                StageRegistry::field<&MeshCollider3D::lod>("lod"),
                StageRegistry::field<&MeshCollider3D::part>("part"),
                StageRegistry::field<&MeshCollider3D::convex>("convex"),
            }) && ok;
        ok = collider(Tag<HeightFieldCollider3D>{}, "HeightFieldCollider3D", {
                StageRegistry::field<&HeightFieldCollider3D::heights>("heights"),
                StageRegistry::field<&HeightFieldCollider3D::scale>("scale"),
                StageRegistry::field<&HeightFieldCollider3D::offset>("offset"),
                StageRegistry::field<&HeightFieldCollider3D::holeBelow>("holeBelow"),
            }) && ok;

        // ---- CharacterController3D
        {
            StageRegistry::Part p;
            p.name = "CharacterController3D";
            p.typeId = typeId<CharacterController3D>();
            p.context = this;
            p.fields = {
                StageRegistry::field<&CharacterController3D::radius>("radius"),
                StageRegistry::field<&CharacterController3D::halfHeight>("halfHeight"),
                StageRegistry::field<&CharacterController3D::maxSlope>("maxSlope"),
                StageRegistry::field<&CharacterController3D::stepHeight>("stepHeight"),
                StageRegistry::field<&CharacterController3D::stickDown>("stickDown"),
                StageRegistry::field<&CharacterController3D::mass>("mass"),
                StageRegistry::field<&CharacterController3D::maxStrength>("maxStrength"),
                StageRegistry::field<&CharacterController3D::gravityScale>("gravityScale"),
                StageRegistry::field<&CharacterController3D::category>("category"),
                StageRegistry::field<&CharacterController3D::mask>("mask"),
                StageRegistry::field<&CharacterController3D::contactEvents>("contactEvents"),
                StageRegistry::field<&CharacterController3D::sensorEvents>("sensorEvents"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.add = +[](void* c, const Entity& e) -> void* {
                PhysicsWorld3D& w = *static_cast<PhysicsWorld3D*>(c);
                CharacterController3D* x = e.addComponent<CharacterController3D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->rec) {
                    x->pools = w.pools_;
                    x->ticket = w.pools_->characters.emplace();
                    x->rec = w.pools_->characters.find(x->ticket);
                    x->rec->pools = w.pools_.get();
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<CharacterController3D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                CharacterController3D& x = *static_cast<CharacterController3D*>(part);
                if (!positive(x.radius) || !positive(x.halfHeight) || !(x.maxSlope >= 0.0f && x.maxSlope < 90.0f) || !nonNegative(x.stepHeight) ||
                    !nonNegative(x.stickDown) || !positive(x.mass) || !nonNegative(x.maxStrength) || !std::isfinite(x.gravityScale)) {
                    YR_DEBUG_ALERT("CharacterController3D: radius·halfHeight·mass 양수 유한, maxSlope 0 이상 90 미만(도), stepHeight·stickDown·maxStrength 0 이상, gravityScale 유한");
                    return false;
                }
                if (collidersOn(e) > 0 || e.getComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>()) {
                    YR_DEBUG_ALERT("CharacterController3D: 캐릭터 노드엔 RigidBody3D·모양 부품을 두지 않음(캡슐은 부품 안)");
                    return false;
                }
                detail::PhysicsCharacter3DRec& r = *x.rec;
                if (r.pending || r.character || !r.pools->world) { return true; }
                r.node = e;
                r.transform = transformOf(e);
                r.radius = x.radius;
                r.halfHeight = x.halfHeight;
                r.maxSlope = x.maxSlope * 0.017453292519943295f;
                r.stepHeight = x.stepHeight;
                r.stickDown = x.stickDown;
                r.mass = x.mass;
                r.maxStrength = x.maxStrength;
                r.gravityScale = x.gravityScale;
                r.shape.node = e;
                r.shape.transform = r.transform;
                r.shape.kind = Collider3DKind::CAPSULE;
                r.shape.material.category = x.category;
                r.shape.material.mask = x.mask;
                r.shape.material.contactEvents = x.contactEvents;
                r.shape.material.sensorEvents = x.sensorEvents;
                r.shape.character = &r;
                r.pending = true;
                r.pools->pendingCharacters.pushBack(&r);
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }
        return ok;
    }

}
