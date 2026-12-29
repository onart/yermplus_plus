#include "yr_stage_scene.h"

#include <cmath>
#include <cstdlib>

#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_update_priority.h"

namespace yr {

    // ---------------------------------------------------------------- BuiltinShape

    bool BuiltinShape::isReserved(StringView path) {
        return path.startsWith(PREFIX);
    }

    bool BuiltinShape::parse(const String& path, BuiltinShape* out) {
        if (!isReserved(path)) { return false; }
        // "yr:" 이름 수 수 … (공백 하나 이상으로 나눔)
        const char* p = path.cStr() + 3;
        const char* nameEnd = p;
        while (*nameEnd && *nameEnd != ' ') { ++nameEnd; }
        const StringView name(p, size_t(nameEnd - p));
        double v[15] = {};
        int n = 0;
        for (const char* q = nameEnd; *q;) {
            if (*q == ' ') { ++q; continue; }
            if (n == 15) { return false; }
            char* end = nullptr;
            v[n] = std::strtod(q, &end);
            if (end == q || (*end && *end != ' ')) { return false; }
            ++n;
            q = end;
        }
        BuiltinShape s;
        int sizes = 0;
        if (name == "box" && n == 3) { s.kind = Kind::BOX; sizes = 3; }
        else if (name == "plane" && n == 2) { s.kind = Kind::PLANE; sizes = 2; }
        else if (name == "quad" && n == 2) { s.kind = Kind::QUAD; sizes = 2; }
        else if (name == "sphere" && n == 3) {
            s.kind = Kind::SPHERE;
            sizes = 1;
            if (v[1] != std::floor(v[1]) || v[2] != std::floor(v[2]) || v[1] < 3 || v[1] > 255 || v[2] < 2 || v[2] > 255) { return false; }
            s.slices = uint32_t(v[1]);
            s.stacks = uint32_t(v[2]);
        }
        else if (name == "quad4" && n == 15) {
            // 네 꼭짓점 + 법선(J4): 수는 유한하기만 하면 됨(크기 칸은 0)
            s.kind = Kind::QUAD4;
            for (int i = 0; i < 15; ++i) {
                const float f = float(v[i]);
                if (!std::isfinite(f)) { return false; }
                s.quad[i] = f;
            }
        }
        else { return false; }
        for (int i = 0; i < 3; ++i) { s.size[i] = 0.0f; }
        for (int i = 0; i < sizes; ++i) {
            const float f = float(v[i]);
            if (!(f > 0.0f) || !std::isfinite(f)) { return false; }
            s.size[i] = f;
        }
        *out = s;
        return true;
    }

    void BuiltinShape::build(Array<Vertex>* vertices, Array<uint16_t>* indices) const {
        vertices->clear();
        indices->clear();
        // 사각형 면들. GPU 시험 블록(lighting·deferred·shadow)의 makeQuads 와 같은 식·같은 연산 순서라야 바이트가 같습니다.
        auto quads = [&](const vec3* cs, const vec3* us, const vec3* vs, const vec3* ns, int faces) {
            for (int f = 0; f < faces; ++f) {
                const vec3 c = cs[f], u = us[f], v = vs[f], n = ns[f];
                const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };   // (b − a) × (c − a) 가 바깥 법선
                const uint16_t b = uint16_t(vertices->size());
                for (int i = 0; i < 4; ++i) {
                    vertices->pushBack({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 });
                }
                const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                indices->insert(indices->end(), q, q + 6);
            }
        };
        if (kind == Kind::BOX) {
            const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1), h(size[0], size[1], size[2]);
            const vec3 ns[6] = { X, X * -1.0f, Y, Y * -1.0f, Z, Z * -1.0f };
            const vec3 us[6] = { Y * h.y, Z * h.z, Z * h.z, X * h.x, X * h.x, Y * h.y };
            const vec3 vs[6] = { Z * h.z, Y * h.y, X * h.x, Z * h.z, Y * h.y, X * h.x };
            const vec3 cs[6] = { X * h.x, X * -h.x, Y * h.y, Y * -h.y, Z * h.z, Z * -h.z };
            quads(cs, us, vs, ns, 6);
        }
        else if (kind == Kind::PLANE) {
            const vec3 c(0, 0, 0), u(0, 0, size[1]), v(size[0], 0, 0), n(0, 1, 0);
            quads(&c, &u, &v, &n, 1);
        }
        else if (kind == Kind::QUAD) {
            const vec3 c(0, 0, 0), u(0, size[1], 0), v(size[0], 0, 0), n(0, 0, -1);
            quads(&c, &u, &v, &n, 1);
        }
        else if (kind == Kind::QUAD4) {
            // 준 꼭짓점을 그대로(셈 없음 — 손으로 월드 좌표를 넣던 사각형과 위치·법선·인덱스 바이트가 같음). uv·접선은 quads 와 같은 꼴.
            for (int i = 0; i < 4; ++i) {
                vertices->pushBack({ quad[i * 3], quad[i * 3 + 1], quad[i * 3 + 2], quad[12], quad[13], quad[14], float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 });
            }
            const uint16_t q[6] = { 0, 1, 2, 0, 2, 3 };
            indices->insert(indices->end(), q, q + 6);
        }
        else {
            // UV 구: 위도 i(0 = +Y 극), 경도 j. 칸 (i, j) 의 사각형은 a(i, j)·b(i, j + 1)·c(i + 1, j + 1)·d(i + 1, j) 이고
            // (b − a) × (c − a) 가 바깥쪽입니다(경도 증가 × 위도 증가 = 바깥).
            const float r = size[0];
            const float pi = 3.14159265358979f;
            for (uint32_t i = 0; i <= stacks; ++i) {
                const float theta = pi * float(i) / float(stacks);
                const float st = std::sin(theta), ct = std::cos(theta);
                for (uint32_t j = 0; j <= slices; ++j) {
                    const float phi = 2.0f * pi * float(j) / float(slices);
                    const float nx = st * std::cos(phi), ny = ct, nz = st * std::sin(phi);
                    vertices->pushBack({ r * nx, r * ny, r * nz, nx, ny, nz, float(j) / float(slices), float(i) / float(stacks), 0, 0, 0, 1 });
                }
            }
            const uint32_t row = slices + 1;
            for (uint32_t i = 0; i < stacks; ++i) {
                for (uint32_t j = 0; j < slices; ++j) {
                    const uint16_t a = uint16_t(i * row + j), b = uint16_t(i * row + j + 1);
                    const uint16_t c = uint16_t((i + 1) * row + j + 1), d = uint16_t((i + 1) * row + j);
                    const uint16_t q[6] = { a, b, c, a, c, d };
                    indices->insert(indices->end(), q, q + 6);
                }
            }
        }
    }

    AABB3D BuiltinShape::bounds() const {
        if (kind == Kind::BOX) { return AABB3D(vec4(-size[0], -size[1], -size[2], 0), vec4(size[0], size[1], size[2], 0)); }
        if (kind == Kind::PLANE) { return AABB3D(vec4(-size[0], 0, -size[1], 0), vec4(size[0], 0, size[1], 0)); }
        if (kind == Kind::QUAD) { return AABB3D(vec4(-size[0], -size[1], 0, 0), vec4(size[0], size[1], 0, 0)); }
        if (kind == Kind::QUAD4) {
            float lo[3] = { quad[0], quad[1], quad[2] }, hi[3] = { quad[0], quad[1], quad[2] };
            for (int i = 1; i < 4; ++i) {
                for (int j = 0; j < 3; ++j) {
                    const float c = quad[i * 3 + j];
                    lo[j] = c < lo[j] ? c : lo[j];
                    hi[j] = c > hi[j] ? c : hi[j];
                }
            }
            return AABB3D(vec4(lo[0], lo[1], lo[2], 0), vec4(hi[0], hi[1], hi[2], 0));
        }
        return AABB3D(vec4(-size[0], -size[0], -size[0], 0), vec4(size[0], size[0], size[0], 0));
    }

    // ---------------------------------------------------------------- StageCamera

    bool StageCamera::applyTo(View3D& view) const {
        if (!transform) { return false; }
        view.camera.attachTo(transform);
        if (projection == Projection::PERSPECTIVE) {
            view.setPerspective(fovY, zNear, zFar > 0.0f ? zFar : INFINITY);
            return true;
        }
        if (!(zFar > zNear)) { return false; }
        view.setOrthographic(height, zNear, zFar);
        return true;
    }

    // ---------------------------------------------------------------- 접근자 칸

    namespace {
        /// 기본 도형의 애셋 칸 값(맥락 캐시를 가리킴).
        struct StageShapeHold final : StageAssetHold {
            const StageSceneContext::ShapeMesh* shape = nullptr;
        };

        bool setPosition(StageTransform& t, const vec3& v) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) { return false; }
            t.transform->setLocalPosition(v);
            return true;
        }
        vec3 getPosition(const StageTransform& t) { return t.transform->getLocalPosition(); }
        bool setRotation(StageTransform& t, const quat& q) {
            const float l = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
            if (!std::isfinite(l) || std::fabs(l - 1.0f) > 1e-3f) { return false; }
            t.transform->setLocalRotation(q);
            return true;
        }
        quat getRotation(const StageTransform& t) { return t.transform->getLocalRotation(); }
        bool setScale(StageTransform& t, const vec3& v) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) { return false; }
            t.transform->setLocalScale(v);
            return true;
        }
        vec3 getScale(const StageTransform& t) { return t.transform->getLocalScale(); }

        bool setMotionItem(StageRenderItem& r, const SceneMotion& m) { return uint32_t(m) < SCENE_MOTION_COUNT && r.item->setMotion(m); }
        SceneMotion getMotionItem(const StageRenderItem& r) { return r.item ? r.item->getMotion() : r.modelMotion; }
        bool setFirst(StageRenderItem& r, const uint32_t& v) {
            SceneGeometry g = r.item->getGeometry();
            g.first = v;
            r.item->setGeometry(g);
            return true;
        }
        uint32_t getFirst(const StageRenderItem& r) { return r.item ? r.item->getGeometry().first : 0u; }
        bool setCount(StageRenderItem& r, const uint32_t& v) {
            SceneGeometry g = r.item->getGeometry();
            g.count = v;
            r.item->setGeometry(g);
            return true;
        }
        uint32_t getCount(const StageRenderItem& r) { return r.item ? r.item->getGeometry().count : 0u; }
        // 경계 칸은 놓는 동안 부품에 모았다가 마무리 훅이 한 번에 넣습니다(min·max 를 따로 넣으면 중간이 빈 AABB). 읽기는 항목의 값.
        bool setBoundsMin(StageRenderItem& r, const vec3& v) { r.bounds.min = vec4(v.x, v.y, v.z, 0.0f); return true; }
        vec3 getBoundsMin(const StageRenderItem& r) {
            if (!r.item) { return vec3(0, 0, 0); }
            const AABB3D b = r.item->getLocalAABB();
            return vec3(b.min.x, b.min.y, b.min.z);
        }
        bool setBoundsMax(StageRenderItem& r, const vec3& v) { r.bounds.max = vec4(v.x, v.y, v.z, 0.0f); return true; }
        vec3 getBoundsMax(const StageRenderItem& r) {
            if (!r.item) { return vec3(0, 0, 0); }
            const AABB3D b = r.item->getLocalAABB();
            return vec3(b.max.x, b.max.y, b.max.z);
        }

        // 빛·가리개 칸: 씬 setter 와 같은 조건을 먼저 봅니다. 틀린 값은 장의 칸 오류(편집 표식이면 LOGWARN, 아니면 장이 알림)로 가고
        // 씬 setter 의 YR_DEBUG_ALERT 까지 가지 않습니다(툴에서 숫자를 끌다 0 아래로 내려가는 등).
        bool setLightType(StageLight& l, const LightType& t) { return l.light->setType(t); }
        LightType getLightType(const StageLight& l) { return l.light->getType(); }
        bool setColor(StageLight& l, const vec3& c) {
            if (!(c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f && std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z))) { return false; }
            return l.light->setColor(c);
        }
        vec3 getColor(const StageLight& l) { return l.light->getColor(); }
        bool setIntensity(StageLight& l, const float& v) {
            if (!(v >= 0.0f && std::isfinite(v))) { return false; }
            return l.light->setIntensity(v);
        }
        float getIntensity(const StageLight& l) { return l.light->getIntensity(); }
        bool setRange(StageLight& l, const float& v) {
            if (!(v > 0.0f && std::isfinite(v))) { return false; }
            return l.light->setRange(v);
        }
        float getRange(const StageLight& l) { return l.light->getRange(); }
        bool setSpotAngles(StageLight& l, const vec2& v) {
            if (!(v.x >= 0.0f && v.x <= v.y && v.y < 1.57079632f)) { return false; }
            return l.light->setSpotAngles(v.x, v.y);
        }
        vec2 getSpotAngles(const StageLight& l) { return vec2(l.light->getInnerAngle(), l.light->getOuterAngle()); }
        bool setMotionLight(StageLight& l, const SceneMotion& m) { return uint32_t(m) < SCENE_MOTION_COUNT && l.light->setMotion(m); }
        SceneMotion getMotionLight(const StageLight& l) { return l.light->getMotion(); }
        bool setLightRayShadow(StageLight& l, const bool& on) {
            l.light->setRayShadow(on);
            return true;
        }
        bool getLightRayShadow(const StageLight& l) { return l.light->hasRayShadow(); }
        bool setLightContactShadow(StageLight& l, const LightContactShadow& m) { return uint32_t(m) <= uint32_t(LightContactShadow::OFF) && l.light->setContactShadow(m); }
        LightContactShadow getLightContactShadow(const StageLight& l) { return l.light->getContactShadow(); }

        // 가리개의 모양·중심·반 크기는 setter 하나(setBox·setQuad·setSphere)가 함께 받으므로, 하나를 바꾸면 나머지 지금 값으로 다시 부릅니다.
        bool setShape(StageOccluder& o, const OccluderShape& s) {
            const vec4 c = o.occluder->getCenter(), h = o.occluder->getHalfExtent();
            if (!(std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && h.x > 0.0f && std::isfinite(h.x))) { return false; }
            if (s != OccluderShape::SPHERE && !(h.y > 0.0f && std::isfinite(h.y))) { return false; }
            if (s == OccluderShape::BOX && !(h.z > 0.0f && std::isfinite(h.z))) { return false; }
            if (s == OccluderShape::BOX) { return o.occluder->setBox(c, h); }
            if (s == OccluderShape::QUAD) { return o.occluder->setQuad(c, vec2(h.x, h.y)); }
            if (s == OccluderShape::SPHERE) { return o.occluder->setSphere(c, h.x); }
            return false;
        }
        OccluderShape getShape(const StageOccluder& o) { return o.occluder->getShape(); }
        bool setCenter(StageOccluder& o, const vec3& v) {
            const vec4 c(v.x, v.y, v.z, 0.0f), h = o.occluder->getHalfExtent();
            const OccluderShape s = o.occluder->getShape();
            if (!(std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && h.x > 0.0f && std::isfinite(h.x))) { return false; }
            if (s != OccluderShape::SPHERE && !(h.y > 0.0f && std::isfinite(h.y))) { return false; }
            if (s == OccluderShape::BOX && !(h.z > 0.0f && std::isfinite(h.z))) { return false; }
            if (s == OccluderShape::BOX) { return o.occluder->setBox(c, h); }
            if (s == OccluderShape::QUAD) { return o.occluder->setQuad(c, vec2(h.x, h.y)); }
            if (s == OccluderShape::SPHERE) { return o.occluder->setSphere(c, h.x); }
            return false;
        }
        vec3 getCenter(const StageOccluder& o) { const vec4 c = o.occluder->getCenter(); return vec3(c.x, c.y, c.z); }
        bool setExtent(StageOccluder& o, const vec3& v) {
            const vec4 c = o.occluder->getCenter(), h(v.x, v.y, v.z, 0.0f);
            const OccluderShape s = o.occluder->getShape();
            if (!(std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && h.x > 0.0f && std::isfinite(h.x))) { return false; }
            if (s != OccluderShape::SPHERE && !(h.y > 0.0f && std::isfinite(h.y))) { return false; }
            if (s == OccluderShape::BOX && !(h.z > 0.0f && std::isfinite(h.z))) { return false; }
            if (s == OccluderShape::BOX) { return o.occluder->setBox(c, h); }
            if (s == OccluderShape::QUAD) { return o.occluder->setQuad(c, vec2(h.x, h.y)); }
            if (s == OccluderShape::SPHERE) { return o.occluder->setSphere(c, h.x); }
            return false;
        }
        vec3 getExtent(const StageOccluder& o) { const vec4 h = o.occluder->getHalfExtent(); return vec3(h.x, h.y, h.z); }
        bool setMotionOccluder(StageOccluder& o, const SceneMotion& m) { return uint32_t(m) < SCENE_MOTION_COUNT && o.occluder->setMotion(m); }
        SceneMotion getMotionOccluder(const StageOccluder& o) { return o.occluder->getMotion(); }
    }

    // ---------------------------------------------------------------- StageModelHold

    AssetOrder StageModelHold::load(AssetManager& assets, const char* path, StageAssetDone done) {
        return assets.load<ModelAsset>(path, [done = std::move(done)](AssetRef<ModelAsset> r, AssetLoadResult result, uint32_t detail) {
            UniquePtr<StageAssetHold> hold;
            if (result == AssetLoadResult::OK && r.get()) {
                auto h = makeUnique<StageModelHold>();
                h->type = typeId<StageModelHold>();
                h->data = makeShared<detail::StageModelData>();
                h->data->meshes.resize(r->meshCount());
                h->data->materialHolds.resize(r->slotCount());
                h->data->materials.resize(r->slotCount(), nullptr);
                h->data->model = std::move(r);
                hold = std::move(h);
            }
            done(std::move(hold), result, detail);
        });
    }

    // ---------------------------------------------------------------- StageSceneContext

    StageSceneContext::StageSceneContext(Scene3D<>* scene) : DeviceListener(PRIORITY_ASSET), scene_(scene), pools(makeShared<detail::StageScenePools>()) {}

    // 풀은 남은 컴포넌트가 쥐고 있으면 그것들이 떨어질 때 풀립니다.
    StageSceneContext::~StageSceneContext() = default;

    void StageSceneContext::onDeviceRestored() {
        for (auto& kv : shapes) {
            Mesh& mesh = kv.second->mesh;
            BuiltinShape shape;
            if (!yr::detail::isLostObject(mesh.get()) || !BuiltinShape::parse(kv.first, &shape)) { continue; }
            Array<BuiltinShape::Vertex> vertices;
            Array<uint16_t> indices;
            shape.build(&vertices, &indices);
            MeshCreationOptions mo;
            mo.vertices = vertices.data();
            mo.vertexCount = uint32_t(vertices.size());
            mo.vertexStride = sizeof(BuiltinShape::Vertex);
            mo.indices = indices.data();
            mo.indexCount = uint32_t(indices.size());
            mo.indexSize = 2;
            if (!mesh.recreate(mo) && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("StageSceneContext: 되살린 뒤 기본 도형을 다시 채우지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
        }
    }

    // 장 파일 EXPAND 의 아이 놓기(registerCommon 의 RenderItem expandBuild)와 같은 것을 장 노드 없이 엔티티로(spec-54 GL3).
    bool StageSceneContext::spawnData(const SharedPtr<detail::StageModelData>& data, const ModelSpawnOptions& options, Array<Entity>* out) {
        const ModelAsset& m = *data->model;
        // 부분의 머티리얼 칸이 모델이 준 칸 안인지 먼저 다 봅니다(반쯤 놓지 않음).
        for (uint32_t i = 0; i < m.nodeCount(); ++i) {
            const ModelNode& n = m.node(i);
            if (n.mesh == MODEL_FILE_NONE) { continue; }
            const MeshAsset& mesh = *data->meshes[n.mesh];
            for (uint32_t k = 0; k < mesh.partCount(); ++k) {
                if (mesh.part(0, k).materialSlot >= m.mesh(n.mesh).slotCount) { return false; }
            }
        }
        Array<Entity> made;
        made.reserve(m.nodeCount());
        Array<Transform3D<>*> transforms;
        transforms.reserve(m.nodeCount());
        bool ok = true;
        for (uint32_t i = 0; i < m.nodeCount() && ok; ++i) {
            const ModelNode& n = m.node(i);
            Entity e;
            made.pushBack(e);
            StageTransform* t = e.addComponent<StageTransform, NEVER, 0, Reap::MarkCompact>().operator->();
            t->pools = pools;
            t->ticket = pools->transforms.emplace();
            t->transform = pools->transforms.find(t->ticket);
            Transform3D<>* tr = t->transform;   // 풀 칸이라 다음 엔티티의 부품이 붙어도 주소가 그대로
            transforms.pushBack(tr);
            // 지역은 이은 뒤 넣습니다(addChild 가 전역을 보존). 부모가 앞이므로 transforms[n.parent] 는 이미 있음.
            Transform3D<>* parent = n.parent != MODEL_FILE_NONE ? transforms[n.parent] : options.parent;
            if (parent && !parent->addChild(tr)) { ok = false; break; }
            tr->setLocalPosition(vec3(n.translation[0], n.translation[1], n.translation[2]));
            tr->setLocalRotation(quat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]));
            tr->setLocalScale(vec3(n.scale[0], n.scale[1], n.scale[2]));
            tr->setLocalShear(Transform3D<>::Shear());
            if (n.mesh == MODEL_FILE_NONE) { continue; }
            StageRenderItem& r = *e.addComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>().operator->();
            r.pools = pools;
            r.model = data;
            r.form = StageRenderItem::Form::EXPAND;
            r.modelMotion = options.motion;
            const ModelMesh& mm = m.mesh(n.mesh);
            const MeshAsset& mesh = *data->meshes[n.mesh];
            for (uint32_t k = 0; k < mesh.partCount(); ++k) {
                const MeshPart& mp = mesh.part(0, k);
                UniqueTicket it = pools->items.emplace();
                detail::StageSlot<RenderItem3D<>>* slot = pools->items.find(it);
                RenderItem3D<>* item = &slot->object;
                r.itemTickets.pushBack(std::move(it));
                r.items.pushBack(item);
                SceneGeometry g;
                g.mesh = mesh.mesh();
                g.first = mp.first;
                g.count = mp.count;
                g.vertexLayout = mesh.vertexLayout();
                item->setGeometry(g);
                item->setMaterial(data->materials[mm.firstSlot + mp.materialSlot]);
                // 스킨 메시 노드는 모든 클립을 덮는 고정 경계(모델에 구움, 앱 요청 E39)
                const float* lo = n.skin != MODEL_FILE_NONE ? n.skinBoundsMin : mp.bounds.aabbMin;
                const float* hi = n.skin != MODEL_FILE_NONE ? n.skinBoundsMax : mp.bounds.aabbMax;
                if (!item->setLocalAABB(AABB3D(vec4(lo[0], lo[1], lo[2], 0), vec4(hi[0], hi[1], hi[2], 0)))) {
                    ok = false;
                    break;
                }
                item->setMotion(options.motion);
                item->source.attachTo(tr);
                if (!scene_) { continue; }
                if (!scene_->add(item)) { ok = false; break; }
                slot->registered = true;
            }
        }
        if (!ok) {
            for (Entity& e : made) { e.destroy(); }
            return false;
        }
        for (Entity& e : made) { out->pushBack(std::move(e)); }
        return true;
    }

    StageSceneContext::Stats StageSceneContext::stats() {
        Stats s;
        s.transforms = pools->transforms.size();
        s.items = pools->items.size();
        s.lights = pools->lights.size();
        s.occluders = pools->occluders.size();
        pools->items.forEach([&](detail::StageSlot<RenderItem3D<>>& x) { s.itemsRegistered += x.registered ? 1u : 0u; });
        pools->lights.forEach([&](detail::StageSlot<SceneLight<>>& x) { s.lightsRegistered += x.registered ? 1u : 0u; });
        pools->occluders.forEach([&](detail::StageSlot<SceneOccluder<>>& x) { s.occludersRegistered += x.registered ? 1u : 0u; });
        s.shapes = uint32_t(shapes.size());
        s.shapeFailures = shapeFailures;
        return s;
    }

    bool StageSceneContext::registerCommon(StageRegistry& registry, StageFieldDesc&& material, StageFieldDesc&& model) {
        editing = registry.editing();
        static const StageEnumName MOTION_NAMES[] = { { "STATIC", int64_t(SceneMotion::STATIC) }, { "DYNAMIC", int64_t(SceneMotion::DYNAMIC) },
                                                      { "SEMI", int64_t(SceneMotion::SEMI) } };
        const std::initializer_list<StageEnumName> motionNames{ MOTION_NAMES[0], MOTION_NAMES[1], MOTION_NAMES[2] };
        bool ok = true;

        // ---- Transform
        {
            StageRegistry::Part p;
            p.name = "Transform";
            p.typeId = typeId<StageTransform>();
            p.context = this;
            p.fields = {
                StageRegistry::property<&setPosition, &getPosition>("position"),
                StageRegistry::property<&setRotation, &getRotation>("rotation"),
                StageRegistry::property<&setScale, &getScale>("scale"),
            };
            p.add = +[](void* c, const Entity& e) -> void* {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageTransform* t = e.addComponent<StageTransform, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!t->transform) {
                    t->pools = ctx.pools;
                    t->ticket = ctx.pools->transforms.emplace();
                    t->transform = ctx.pools->transforms.find(t->ticket);
                }
                return t;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageTransform, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageTransform, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            // 부모 노드에 Transform 이 있으면 그 자식으로 잇습니다. addChild 는 전역을 보존하므로(지역을 역산) 지역 칸 값을 다시 넣습니다.
            p.finish = +[](void*, void* part, const Entity&, const Entity& parent) -> bool {
                StageTransform& t = *static_cast<StageTransform*>(part);
                if (detail::EntityInternal::isEmpty(parent)) { return true; }
                const auto parentPart = parent.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                if (!parentPart) { return true; }
                Transform3D<>* pt = parentPart->transform;
                const vec3 position = t.transform->getLocalPosition();
                const quat rotation = t.transform->getLocalRotation();
                const vec3 scale = t.transform->getLocalScale();
                const auto shear = t.transform->getLocalShear();
                if (!pt->addChild(t.transform)) { return false; }
                t.transform->setLocalPosition(position);
                t.transform->setLocalRotation(rotation);
                t.transform->setLocalScale(scale);
                t.transform->setLocalShear(shear);
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- RenderItem
        {
            StageRegistry::Part p;
            p.name = "RenderItem";
            p.typeId = typeId<StageRenderItem>();
            p.context = this;
            StageFieldDesc mesh;
            mesh.name = "mesh";
            mesh.type = StageFieldType::ASSET;
            mesh.assetType = typeId<MeshAsset>();
            mesh.assetLoad = &StageAssetOrder<MeshAsset>::load;
            mesh.assetLocal = +[](void* c, const String& path, UniquePtr<StageAssetHold>* out, AssetLoadResult* result,
                                  uint32_t* detail) -> bool {
                if (!BuiltinShape::isReserved(path)) { return false; }
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                UniquePtr<ShapeMesh>* it = ctx.shapes.find(path);
                if (!it) {
                    BuiltinShape shape;
                    if (!BuiltinShape::parse(path, &shape)) {
                        *result = AssetLoadResult::DECODE;
                        *detail = 1;   // 경로를 못 읽음
                        return true;
                    }
                    Array<BuiltinShape::Vertex> vertices;
                    Array<uint16_t> indices;
                    shape.build(&vertices, &indices);
                    MeshCreationOptions mo;
                    mo.vertices = vertices.data();
                    mo.vertexCount = uint32_t(vertices.size());
                    mo.vertexStride = sizeof(BuiltinShape::Vertex);
                    mo.indices = indices.data();
                    mo.indexCount = uint32_t(indices.size());
                    mo.indexSize = 2;
                    auto m = makeUnique<ShapeMesh>();
                    m->mesh = Graphics::createMesh(mo);
                    if (!m->mesh) {
                        // 실패는 캐시에 남기지 않습니다(디바이스가 생긴 뒤 다시 놓으면 됨).
                        ++ctx.shapeFailures;
                        *result = AssetLoadResult::DECODE;
                        *detail = 2;   // 메시 생성 실패(Graphics::lastResult)
                        return true;
                    }
                    m->indexCount = mo.indexCount;
                    m->bounds = shape.bounds();
                    it = ctx.shapes.tryEmplace(path.clone(), std::move(m)).first;
                }
                auto h = makeUnique<StageShapeHold>();
                h->type = typeId<BuiltinShape>();
                h->shape = it->get();
                *out = std::move(h);
                *result = AssetLoadResult::OK;
                *detail = 0;
                return true;
            };
            mesh.set = +[](void* part, const void* value) -> bool {
                StageRenderItem& r = *static_cast<StageRenderItem*>(part);
                const StageAssetHold* hold = *static_cast<const StageAssetHold* const*>(value);
                if (!hold) { return false; }
                if (hold->type == typeId<MeshAsset>()) {
                    r.mesh = static_cast<const StageAssetRef<MeshAsset>*>(hold)->ref;
                    r.shape = nullptr;
                    return true;
                }
                if (hold->type == typeId<BuiltinShape>()) {
                    r.shape = static_cast<const StageShapeHold*>(hold)->shape;
                    r.mesh = AssetRef<MeshAsset>();
                    return true;
                }
                return false;
            };
            p.fields.pushBack(std::move(mesh));
            p.fields.pushBack(std::move(material));
            // 놓을 때만 듣는 칸(움직임 구분은 등록된 동안 못 바꿈, 경계·범위는 마무리 훅이 넣음): 편집 setField 가 노드를 다시 놓음(reinsertOnEdit)
            for (StageFieldDesc d : { StageRegistry::enumProperty<&setMotionItem, &getMotionItem>("motion", motionNames),
                                      StageRegistry::property<&setBoundsMin, &getBoundsMin>("boundsMin"),
                                      StageRegistry::property<&setBoundsMax, &getBoundsMax>("boundsMax"),
                                      StageRegistry::property<&setFirst, &getFirst>("first"),
                                      StageRegistry::property<&setCount, &getCount>("count") }) {
                d.reinsertOnEdit = true;
                p.fields.pushBack(std::move(d));
            }
            p.fields.pushBack(std::move(model));
            p.fields.pushBack(StageRegistry::enumField<&StageRenderItem::form>(
                "form", { { "FLAT", int64_t(StageRenderItem::Form::FLAT) }, { "EXPAND", int64_t(StageRenderItem::Form::EXPAND) } }));
            p.add = +[](void* c, const Entity& e) -> void* {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageRenderItem* r = e.addComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!r->item) {
                    r->pools = ctx.pools;
                    r->ticket = ctx.pools->items.emplace();
                    r->item = &ctx.pools->items.find(r->ticket)->object;
                }
                return r;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageRenderItem, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            // 기하·경계를 메시에서 채우고, 노드의 Transform 에 출처를 붙이고, 씬에 등록합니다.
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageRenderItem& r = *static_cast<StageRenderItem*>(part);
                if (r.model) {
                    // 모델: mesh 칸 항목은 쓰지 않으므로 놓습니다(motion 만 옮김). 둘 다 주면 칸 오류.
                    if (r.mesh || r.shape) { return false; }
                    r.modelMotion = r.item->getMotion();
                    r.item = nullptr;
                    r.ticket.reset();
                    if (r.form == StageRenderItem::Form::EXPAND) { return true; }   // 펼치기 훅이 아이 노드에 놓음
                    const ModelAsset& m = *r.model->model;
                    const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                    Transform3D<>* host = t ? t->transform : nullptr;
                    // 부분의 머티리얼 칸이 모델이 준 칸 안인지 먼저 다 봅니다(반쯤 놓지 않음).
                    for (uint32_t i = 0; i < m.nodeCount(); ++i) {
                        const ModelNode& n = m.node(i);
                        if (n.mesh == MODEL_FILE_NONE) { continue; }
                        const MeshAsset& mesh = *r.model->meshes[n.mesh];
                        for (uint32_t k = 0; k < mesh.partCount(); ++k) {
                            if (mesh.part(0, k).materialSlot >= m.mesh(n.mesh).slotCount) { return false; }
                        }
                    }
                    r.inner.reserve(m.nodeCount());
                    r.innerTickets.reserve(m.nodeCount());
                    // 안쪽 사슬: 모델 노드마다 풀 칸 하나. 부모가 앞이므로 차례대로 잇고, 지역은 이은 뒤 넣습니다(addChild 가 전역을 보존).
                    for (uint32_t i = 0; i < m.nodeCount(); ++i) {
                        const ModelNode& n = m.node(i);
                        UniqueTicket ticket = ctx.pools->transforms.emplace();
                        Transform3D<>* tr = ctx.pools->transforms.find(ticket);
                        r.innerTickets.pushBack(std::move(ticket));
                        r.inner.pushBack(tr);
                        Transform3D<>* parent = n.parent != MODEL_FILE_NONE ? r.inner[n.parent] : host;
                        if (parent && !parent->addChild(tr)) { return false; }
                        tr->setLocalPosition(vec3(n.translation[0], n.translation[1], n.translation[2]));
                        tr->setLocalRotation(quat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]));
                        tr->setLocalScale(vec3(n.scale[0], n.scale[1], n.scale[2]));
                        tr->setLocalShear(Transform3D<>::Shear());   // addChild 가 역산한 전단을 지움(모델 지역은 TRS)
                        if (n.mesh == MODEL_FILE_NONE) { continue; }
                        const ModelMesh& mm = m.mesh(n.mesh);
                        const MeshAsset& mesh = *r.model->meshes[n.mesh];
                        for (uint32_t k = 0; k < mesh.partCount(); ++k) {
                            const MeshPart& mp = mesh.part(0, k);
                            UniqueTicket it = ctx.pools->items.emplace();
                            detail::StageSlot<RenderItem3D<>>* slot = ctx.pools->items.find(it);
                            RenderItem3D<>* item = &slot->object;
                            r.itemTickets.pushBack(std::move(it));
                            r.items.pushBack(item);
                            SceneGeometry g;
                            g.mesh = mesh.mesh();
                            g.first = mp.first;
                            g.count = mp.count;
                            g.vertexLayout = mesh.vertexLayout();
                            item->setGeometry(g);
                            item->setMaterial(r.model->materials[mm.firstSlot + mp.materialSlot]);
                            // 스킨 메시 노드는 모든 클립을 덮는 고정 경계(모델에 구움, 앱 요청 E39)
                            const float* lo = n.skin != MODEL_FILE_NONE ? n.skinBoundsMin : mp.bounds.aabbMin;
                            const float* hi = n.skin != MODEL_FILE_NONE ? n.skinBoundsMax : mp.bounds.aabbMax;
                            if (!item->setLocalAABB(AABB3D(vec4(lo[0], lo[1], lo[2], 0), vec4(hi[0], hi[1], hi[2], 0)))) {
                                return false;
                            }
                            item->setMotion(r.modelMotion);
                            item->source.attachTo(tr);
                            if (!ctx.scene_) { continue; }
                            if (!ctx.scene_->add(item)) { return false; }
                            slot->registered = true;
                        }
                    }
                    return true;
                }
                // 편집 표식(툴): mesh·model 이 다 빈 것은 편집 중간 상태 — 오류 없이 붙이고 씬에는 등록하지 않음(안 보임)
                if (ctx.editing && !r.mesh && !r.shape) { return true; }
                SceneGeometry g = r.item->getGeometry();
                AABB3D meshBounds;
                uint32_t indexCount = 0;
                if (r.mesh) {
                    const MeshAsset& m = *r.mesh;
                    g.mesh = m.mesh();
                    g.vertexLayout = m.vertexLayout();
                    indexCount = m.indexCount();
                    const MeshBounds& mb = m.bounds();
                    meshBounds = AABB3D(vec4(mb.aabbMin[0], mb.aabbMin[1], mb.aabbMin[2], 0), vec4(mb.aabbMax[0], mb.aabbMax[1], mb.aabbMax[2], 0));
                }
                else if (r.shape) {
                    const ShapeMesh& m = *static_cast<const ShapeMesh*>(r.shape);
                    g.mesh = m.mesh;
                    indexCount = m.indexCount;
                    meshBounds = m.bounds;
                }
                if (g.count == 0 && g.first < indexCount) { g.count = indexCount - g.first; }
                r.item->setGeometry(g);
                const AABB3D& b = r.bounds.isEmpty() ? meshBounds : r.bounds;
                if (b.isEmpty() || !r.item->setLocalAABB(b)) { return false; }   // 경계가 없으면 씬이 받지 않음
                const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                if (t) { r.item->source.attachTo(t->transform); }
                if (!ctx.scene_) { return true; }
                if (!ctx.scene_->add(r.item)) { return false; }
                ctx.pools->items.find(r.ticket)->registered = true;
                return true;
            };
            // EXPAND: 모델 노드마다 아이 노드 하나(이름이 열쇠, 부모는 모델 부모).
            p.expand = +[](void*, void* part, const Entity&, Array<StageExpandNode>* out) -> bool {
                const StageRenderItem& r = *static_cast<const StageRenderItem*>(part);
                if (!r.model || r.form != StageRenderItem::Form::EXPAND || r.mesh || r.shape) { return true; }
                const ModelAsset& m = *r.model->model;
                out->reserve(m.nodeCount());
                for (uint32_t i = 0; i < m.nodeCount(); ++i) {
                    const ModelNode& n = m.node(i);
                    out->pushBack({ n.name.clone(), n.parent != MODEL_FILE_NONE ? int32_t(n.parent) : -1 });
                }
                return true;
            };
            // 아이 하나: StageTransform(지역 = 모델 노드, 부모 노드의 Transform 밑) + 메시 노드면 StageRenderItem(LOD 0 부분마다 항목).
            p.expandBuild = +[](void* c, void* part, size_t index, const Entity& child, const Entity& parent) -> bool {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                // 아래에서 컴포넌트를 붙이면 part 가 움직일 수 있으므로 필요한 것을 먼저 꺼냅니다.
                const SharedPtr<detail::StageModelData> data = static_cast<StageRenderItem*>(part)->model;
                const SceneMotion motion = static_cast<StageRenderItem*>(part)->modelMotion;
                const ModelAsset& m = *data->model;
                const ModelNode& n = m.node(uint32_t(index));
                if (n.mesh != MODEL_FILE_NONE) {
                    // 부분의 머티리얼 칸이 모델이 준 칸 안인지 먼저 봅니다(이 아이는 Transform 도 붙이지 않음).
                    const MeshAsset& mesh = *data->meshes[n.mesh];
                    for (uint32_t k = 0; k < mesh.partCount(); ++k) {
                        if (mesh.part(0, k).materialSlot >= m.mesh(n.mesh).slotCount) { return false; }
                    }
                }
                StageTransform* t = child.addComponent<StageTransform, NEVER, 0, Reap::MarkCompact>().operator->();
                t->pools = ctx.pools;
                t->ticket = ctx.pools->transforms.emplace();
                t->transform = ctx.pools->transforms.find(t->ticket);
                Transform3D<>* tr = t->transform;
                // 아이를 붙인 뒤 부모를 찾습니다(붙이기가 dense 를 옮길 수 있음).
                const auto pt = parent.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                if (pt && !pt->transform->addChild(tr)) { return false; }
                tr->setLocalPosition(vec3(n.translation[0], n.translation[1], n.translation[2]));
                tr->setLocalRotation(quat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]));
                tr->setLocalScale(vec3(n.scale[0], n.scale[1], n.scale[2]));
                tr->setLocalShear(Transform3D<>::Shear());
                if (n.mesh == MODEL_FILE_NONE) { return true; }
                StageRenderItem& r = *child.addComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>().operator->();
                r.pools = ctx.pools;
                r.model = data;
                r.form = StageRenderItem::Form::EXPAND;
                r.modelMotion = motion;
                const ModelMesh& mm = m.mesh(n.mesh);
                const MeshAsset& mesh = *data->meshes[n.mesh];
                for (uint32_t k = 0; k < mesh.partCount(); ++k) {
                    const MeshPart& mp = mesh.part(0, k);
                    UniqueTicket it = ctx.pools->items.emplace();
                    detail::StageSlot<RenderItem3D<>>* slot = ctx.pools->items.find(it);
                    RenderItem3D<>* item = &slot->object;
                    r.itemTickets.pushBack(std::move(it));
                    r.items.pushBack(item);
                    SceneGeometry g;
                    g.mesh = mesh.mesh();
                    g.first = mp.first;
                    g.count = mp.count;
                    g.vertexLayout = mesh.vertexLayout();
                    item->setGeometry(g);
                    item->setMaterial(data->materials[mm.firstSlot + mp.materialSlot]);
                    // 스킨 메시 노드는 모든 클립을 덮는 고정 경계(모델에 구움, 앱 요청 E39)
                    const float* lo = n.skin != MODEL_FILE_NONE ? n.skinBoundsMin : mp.bounds.aabbMin;
                    const float* hi = n.skin != MODEL_FILE_NONE ? n.skinBoundsMax : mp.bounds.aabbMax;
                    if (!item->setLocalAABB(AABB3D(vec4(lo[0], lo[1], lo[2], 0), vec4(hi[0], hi[1], hi[2], 0)))) {
                        return false;
                    }
                    item->setMotion(motion);
                    item->source.attachTo(tr);
                    if (!ctx.scene_) { continue; }
                    if (!ctx.scene_->add(item)) { return false; }
                    slot->registered = true;
                }
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Light
        {
            static const StageEnumName TYPE_NAMES[] = { { "DIRECTIONAL", int64_t(LightType::DIRECTIONAL) }, { "POINT", int64_t(LightType::POINT) },
                                                        { "SPOT", int64_t(LightType::SPOT) } };
            static const StageEnumName CONTACT_NAMES[] = { { "BY_TYPE", int64_t(LightContactShadow::BY_TYPE) }, { "ON", int64_t(LightContactShadow::ON) },
                                                           { "OFF", int64_t(LightContactShadow::OFF) } };
            StageRegistry::Part p;
            p.name = "Light";
            p.typeId = typeId<StageLight>();
            p.context = this;
            p.fields = {
                StageRegistry::enumProperty<&setLightType, &getLightType>("kind", { TYPE_NAMES[0], TYPE_NAMES[1], TYPE_NAMES[2] }),
                StageRegistry::property<&setColor, &getColor>("color"),
                StageRegistry::property<&setIntensity, &getIntensity>("intensity"),
                StageRegistry::property<&setRange, &getRange>("range"),
                StageRegistry::property<&setSpotAngles, &getSpotAngles>("spotAngles"),
                [&] { StageFieldDesc d = StageRegistry::enumProperty<&setMotionLight, &getMotionLight>("motion", motionNames); d.reinsertOnEdit = true; return d; }(),
                StageRegistry::property<&setLightRayShadow, &getLightRayShadow>("rayShadow"),
                StageRegistry::enumProperty<&setLightContactShadow, &getLightContactShadow>("contactShadow", { CONTACT_NAMES[0], CONTACT_NAMES[1], CONTACT_NAMES[2] }),
            };
            p.add = +[](void* c, const Entity& e) -> void* {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageLight* l = e.addComponent<StageLight, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!l->light) {
                    l->pools = ctx.pools;
                    l->ticket = ctx.pools->lights.emplace();
                    l->light = &ctx.pools->lights.find(l->ticket)->object;
                }
                return l;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageLight, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageLight, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageLight, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageLight& l = *static_cast<StageLight*>(part);
                const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                if (t) { l.light->source.attachTo(t->transform); }
                if (!ctx.scene_) { return true; }
                if (!ctx.scene_->addLight(l.light)) { return false; }
                ctx.pools->lights.find(l.ticket)->registered = true;
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Occluder
        {
            static const StageEnumName SHAPE_NAMES[] = { { "BOX", int64_t(OccluderShape::BOX) }, { "QUAD", int64_t(OccluderShape::QUAD) },
                                                         { "SPHERE", int64_t(OccluderShape::SPHERE) } };
            StageRegistry::Part p;
            p.name = "Occluder";
            p.typeId = typeId<StageOccluder>();
            p.context = this;
            p.fields = {
                StageRegistry::enumProperty<&setShape, &getShape>("shape", { SHAPE_NAMES[0], SHAPE_NAMES[1], SHAPE_NAMES[2] }),
                StageRegistry::property<&setCenter, &getCenter>("center"),
                StageRegistry::property<&setExtent, &getExtent>("extent"),
                [&] { StageFieldDesc d = StageRegistry::enumProperty<&setMotionOccluder, &getMotionOccluder>("motion", motionNames); d.reinsertOnEdit = true; return d; }(),
            };
            p.add = +[](void* c, const Entity& e) -> void* {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageOccluder* o = e.addComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!o->occluder) {
                    o->pools = ctx.pools;
                    o->ticket = ctx.pools->occluders.emplace();
                    o->occluder = &ctx.pools->occluders.find(o->ticket)->object;
                }
                return o;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageOccluder, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageSceneContext& ctx = *static_cast<StageSceneContext*>(c);
                StageOccluder& o = *static_cast<StageOccluder*>(part);
                const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                if (t) { o.occluder->source.attachTo(t->transform); }
                if (!ctx.scene_) { return true; }
                if (!ctx.scene_->addOccluder(o.occluder)) { return false; }
                ctx.pools->occluders.find(o.ticket)->registered = true;
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Camera(풀 객체 없음, 값은 부품에)
        {
            static const StageEnumName PROJECTION_NAMES[] = { { "PERSPECTIVE", int64_t(StageCamera::Projection::PERSPECTIVE) },
                                                              { "ORTHOGRAPHIC", int64_t(StageCamera::Projection::ORTHOGRAPHIC) } };
            StageRegistry::Part p;
            p.name = "Camera";
            p.typeId = typeId<StageCamera>();
            p.context = this;
            p.fields = {
                StageRegistry::enumField<&StageCamera::projection>("projection", { PROJECTION_NAMES[0], PROJECTION_NAMES[1] }),
                StageRegistry::field<&StageCamera::fovY>("fovY"),
                StageRegistry::field<&StageCamera::zNear>("near"),
                StageRegistry::field<&StageCamera::zFar>("far"),
                StageRegistry::field<&StageCamera::height>("height"),
            };
            p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<StageCamera, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageCamera, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageCamera, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                StageCamera& cam = *static_cast<StageCamera*>(part);
                const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                cam.transform = t ? t->transform : nullptr;
                return cam.transform != nullptr;   // 카메라는 Transform 이 있어야 함
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }
        return ok;
    }
}
