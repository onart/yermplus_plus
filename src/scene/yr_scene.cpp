#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <type_traits>

namespace yr {

    // ================================================================ AlignedFloatArray

    namespace detail {
        AlignedFloatArray::~AlignedFloatArray() {
            if (p) { ::operator delete(p, std::align_val_t{ 16 }); }
        }

        void AlignedFloatArray::push(float v) {
            if (size == capacity) {
                const uint32_t next = capacity ? capacity * 2 : 16;
                float* q = static_cast<float*>(::operator new(sizeof(float) * next, std::align_val_t{ 16 }));
                if (size) { std::memcpy(q, p, sizeof(float) * size); }
                std::memset(q + size, 0, sizeof(float) * (next - size));
                if (p) { ::operator delete(p, std::align_val_t{ 16 }); }
                p = q;
                capacity = next;
            }
            p[size++] = v;
        }

        void AlignedFloatArray::swapRemove(uint32_t i) {
            p[i] = p[size - 1];
            p[--size] = 0.0f;
        }

        void AlignedFloatArray::clear() {
            if (size) { std::memset(p, 0, sizeof(float) * size); }
            size = 0;
        }
    }

    // ================================================================ RenderItem3DBase

    RenderItem3DBase::RenderItem3DBase() {
        const AABB3D empty;
        std::memcpy(localBounds, empty.min.entry, sizeof(float) * 4);
        std::memcpy(localBounds + 4, empty.max.entry, sizeof(float) * 4);
    }

    RenderItem3DBase::~RenderItem3DBase() {
        // 뒤에서부터 빼면 기록을 옮길 일이 없습니다.
        while (registrationCount > 0) {
            const Registration& r = registrations[registrationCount - 1];
            r.scene->removeAt(motion, r.pending, r.index);
            --registrationCount;
        }
        if (registrations != inlineRegistrations) { delete[] registrations; }
    }

    bool RenderItem3DBase::setLocalAABB(const AABB3D& b) {
        if (registrationCount > 0) {
            if (boundsKind != SceneBounds::AABB) { YR_DEBUG_ALERT("RenderItem3D::setLocalAABB: 등록된 동안 경계 종류를 바꿀 수 없음"); return false; }
            if (b.isEmpty()) { YR_DEBUG_ALERT("RenderItem3D::setLocalAABB: 등록된 동안 빈 AABB"); return false; }
        }
        std::memcpy(localBounds, b.min.entry, sizeof(float) * 4);
        std::memcpy(localBounds + 4, b.max.entry, sizeof(float) * 4);
        boundsKind = SceneBounds::AABB;
        return true;
    }

    bool RenderItem3DBase::setLocalSphere(const Sphere& s) {
        if (registrationCount > 0 && boundsKind != SceneBounds::SPHERE) {
            YR_DEBUG_ALERT("RenderItem3D::setLocalSphere: 등록된 동안 경계 종류를 바꿀 수 없음");
            return false;
        }
        std::memcpy(localBounds, s.center.entry, sizeof(float) * 4);
        localBounds[4] = s.radius;
        localBounds[5] = localBounds[6] = localBounds[7] = 0.0f;
        boundsKind = SceneBounds::SPHERE;
        return true;
    }

    AABB3D RenderItem3DBase::getLocalAABB() const {
        if (boundsKind != SceneBounds::AABB) { YR_DEBUG_ALERT("RenderItem3D::getLocalAABB: 지역 경계가 구"); return AABB3D(); }
        return AABB3D(vec4(localBounds[0], localBounds[1], localBounds[2], localBounds[3]),
                      vec4(localBounds[4], localBounds[5], localBounds[6], localBounds[7]));
    }

    Sphere RenderItem3DBase::getLocalSphere() const {
        if (boundsKind != SceneBounds::SPHERE) { YR_DEBUG_ALERT("RenderItem3D::getLocalSphere: 지역 경계가 AABB"); return Sphere(); }
        return Sphere(vec4(localBounds[0], localBounds[1], localBounds[2], localBounds[3]), localBounds[4]);
    }

    bool RenderItem3DBase::setMotion(SceneMotion m) {
        if (registrationCount > 0) { YR_DEBUG_ALERT("RenderItem3D::setMotion: 등록된 동안 움직임 구분을 바꿀 수 없음"); return false; }
        motion = m;
        return true;
    }

    void RenderItem3DBase::pushRegistration(const Registration& r) {
        if (registrationCount == registrationCapacity) {
            const uint32_t cap = uint32_t(registrationCapacity) * 2;
            Registration* grown = new Registration[cap];
            for (uint32_t i = 0; i < registrationCount; ++i) { grown[i] = registrations[i]; }
            if (registrations != inlineRegistrations) { delete[] registrations; }
            registrations = grown;
            registrationCapacity = static_cast<uint16_t>(cap);
        }
        registrations[registrationCount++] = r;
    }

    void RenderItem3DBase::dropRegistration(uint32_t i) {
        const uint32_t last = uint32_t(registrationCount) - 1;
        if (i != last) {
            registrations[i] = registrations[last];
            const Registration& moved = registrations[i];
            moved.scene->setRegistrationSlot(motion, moved.pending, moved.index, i);
        }
        --registrationCount;
    }

    // ================================================================ Scene3DBase

    Scene3DBase::Scene3DBase(SceneBounds bounds) : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_SCENE), boundsType(bounds) {}

    Scene3DBase::~Scene3DBase() {
        // 항목 쪽 기록만 지웁니다. 같은 항목의 다른 기록이 옮겨지며 이 씬의 역참조를 고칠 수 있으므로 배열은 끝까지 둡니다.
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            Block& b = blocks[k];
            for (size_t i = 0; i < b.items.size(); ++i) { b.items[i]->dropRegistration(b.registrationSlot[i]); }
        }
        for (size_t i = 0; i < pending.items.size(); ++i) { pending.items[i]->dropRegistration(pending.registrationSlot[i]); }
    }

    bool Scene3DBase::addItem(RenderItem3DBase* item) {
        if (!item) { YR_DEBUG_ALERT("Scene3D::add: nullptr"); return false; }
        for (uint32_t s = 0; s < item->registrationCount; ++s) {
            if (item->registrations[s].scene == this) { YR_DEBUG_ALERT("Scene3D::add: 이미 이 씬에 등록된 항목"); return false; }
        }
        if (item->boundsKind != boundsType) { YR_DEBUG_ALERT("Scene3D::add: 지역 경계 종류가 씬과 다름"); return false; }
        if (boundsType == SceneBounds::AABB && item->getLocalAABB().isEmpty()) { YR_DEBUG_ALERT("Scene3D::add: 지역 AABB 가 빔"); return false; }
        if (item->registrationCount == UINT16_MAX) { YR_DEBUG_ALERT("Scene3D::add: 한 항목의 등록 수 한도"); return false; }
        const uint32_t index = static_cast<uint32_t>(pending.items.size());
        const uint32_t slot = item->registrationCount;
        pending.items.push_back(item);
        pending.registrationSlot.push_back(slot);
        item->pushRegistration({ this, index, true });
        return true;
    }

    void Scene3DBase::removeItem(RenderItem3DBase* item) {
        if (item) {
            for (uint32_t s = 0; s < item->registrationCount; ++s) {
                const RenderItem3DBase::Registration r = item->registrations[s];
                if (r.scene != this) { continue; }
                removeAt(item->motion, r.pending, r.index);
                item->dropRegistration(s);
                return;
            }
        }
        YR_DEBUG_ALERT("Scene3D::remove: 이 씬에 등록되지 않은 항목");
    }

    void Scene3DBase::removeAt(SceneMotion motion, bool isPending, uint32_t i) {
        if (isPending) {
            const uint32_t last = static_cast<uint32_t>(pending.items.size() - 1);
            if (i != last) {
                pending.items[i] = pending.items[last];
                pending.registrationSlot[i] = pending.registrationSlot[last];
                pending.items[i]->registrations[pending.registrationSlot[i]].index = i;
            }
            pending.items.pop_back();
            pending.registrationSlot.pop_back();
            return;
        }
        Block& b = blocks[static_cast<uint32_t>(motion)];
        const uint32_t last = static_cast<uint32_t>(b.items.size() - 1);
        if (i != last) {
            b.items[i] = b.items[last];
            b.registrationSlot[i] = b.registrationSlot[last];
            b.items[i]->registrations[b.registrationSlot[i]].index = i;
            b.instances[i] = b.instances[last];
            if (motion == SceneMotion::SEMI) { markSlot(b, i); }   // 옮겨진 칸을 다시 올림
        }
        b.items.pop_back();
        b.registrationSlot.pop_back();
        b.instances.pop_back();
        if (motion == SceneMotion::STATIC) { b.stale = true; }
        if (boundsType == SceneBounds::AABB) {
            b.cx.swapRemove(i); b.cy.swapRemove(i); b.cz.swapRemove(i);
            b.ex.swapRemove(i); b.ey.swapRemove(i); b.ez.swapRemove(i);
        }
        else {
            b.cx.swapRemove(i); b.cy.swapRemove(i); b.cz.swapRemove(i);
            b.r.swapRemove(i);
        }
    }

    void Scene3DBase::setRegistrationSlot(SceneMotion motion, bool isPending, uint32_t i, uint32_t slot) {
        if (isPending) { pending.registrationSlot[i] = slot; }
        else { blocks[static_cast<uint32_t>(motion)].registrationSlot[i] = slot; }
    }

    void Scene3DBase::markSlot(Block& b, uint32_t i) {
        if (b.slotDirty.size() <= i) { b.slotDirty.resize(size_t(i) + 1, 0); }
        if (b.slotDirty[i]) { return; }
        b.slotDirty[i] = 1;
        b.dirtySlots.push_back(i);
    }

    void Scene3DBase::reserve(SceneMotion motion, uint32_t count) {
        Block& b = blocks[static_cast<uint32_t>(motion)];
        if (count > b.reserved) { b.reserved = count; }
    }

    void Scene3DBase::writeInstance(Block& b, uint32_t i, const RenderItem3DBase& item, const cmat4& m) {
        SceneInstanceData& d = b.instances[i];
        d.model = m;
        if (!m.normalMatrix(&d.normal)) { std::memset(&d.normal, 0, sizeof(d.normal)); }
        d.user = item.userData;
        if (boundsType == SceneBounds::AABB) {
            const AABB3D w = bound(item.getLocalAABB(), m);
            const vec4 c = (w.min + w.max) * 0.5f, e = (w.max - w.min) * 0.5f;
            b.cx[i] = c.x; b.cy[i] = c.y; b.cz[i] = c.z;
            b.ex[i] = e.x; b.ey[i] = e.y; b.ez[i] = e.z;
        }
        else {
            const Sphere w = bound(item.getLocalSphere(), m);
            b.cx[i] = w.center.x; b.cy[i] = w.center.y; b.cz[i] = w.center.z;
            b.r[i] = w.radius;
        }
    }

    Scene3DBase::BoundsView Scene3DBase::bounds(SceneMotion motion) const {
        const Block& b = blocks[static_cast<uint32_t>(motion)];
        BoundsView v{};
        v.cx = b.cx.data(); v.cy = b.cy.data(); v.cz = b.cz.data();
        if (boundsType == SceneBounds::AABB) { v.ex = b.ex.data(); v.ey = b.ey.data(); v.ez = b.ez.data(); }
        else { v.r = b.r.data(); }
        v.items = b.items.data();
        v.count = static_cast<uint32_t>(b.items.size());
        return v;
    }

    void Scene3DBase::upload() {
        // 세트 3 레이아웃: 동적 UBO 하나. 세트 호환은 타입별 개수로 판정하므로(레지스터는 파이프라인 쪽) 셰이더 없이 기술자로 만듭니다.
        ShaderSetLayout layout{};
        std::fill(std::begin(layout.d3d11Register), std::end(layout.d3d11Register), SHADER_NO_REGISTER);
        std::fill(std::begin(layout.d3d12Register), std::end(layout.d3d12Register), SHADER_NO_REGISTER);
        layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;

        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            Block& b = blocks[k];
            const SceneMotion motion = static_cast<SceneMotion>(k);
            const uint32_t n = static_cast<uint32_t>(b.items.size());
            bool created = false;
            UniformBuffer buffer;
            if (motion == SceneMotion::STATIC) {
                if (!b.stale) { continue; }
                if (n == 0) {
                    b.buffer = UniformBuffer();
                    b.set = ShaderResourceSet();
                    b.stale = false;
                    continue;
                }
                UniformBufferCreationOptions o;
                o.size = sizeof(SceneInstanceData);
                o.count = n;
                o.dynamic = true;
                o.fixed = true;
                o.initialData = b.instances.data();
                buffer = Graphics::createUniformBuffer(o);
                created = true;
            }
            else if (std::max(n, b.reserved) > b.capacity) {
                const uint32_t cap = std::max(std::max(n, b.reserved), b.capacity * 2);
                UniformBufferCreationOptions o;
                o.size = sizeof(SceneInstanceData);
                o.count = cap;
                o.dynamic = true;
                o.fixed = false;
                buffer = Graphics::createUniformBuffer(o);
                created = true;
                if (buffer) { b.capacity = cap; }
            }

            if (created) {
                ShaderResourceSet set;
                if (buffer) {
                    const UniformBuffer* buffers[1] = { &buffer };
                    ShaderResourceSetCreationOptions so;
                    so.layout = &layout;
                    so.dynamicUniformBuffers = buffers;
                    so.dynamicUniformBufferCount = 1;
                    set = Graphics::createShaderResourceSet(so);
                }
                if (!set) {
                    // 디바이스가 없으면(DEVICE_LOST) 조용히, 있는데 실패하면 한 번 알립니다. 다음 갱신에서 다시 시도합니다.
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !b.alerted) {
                        YR_DEBUG_ALERT("Scene3D: 세트 3 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                        b.alerted = true;
                    }
                    if (motion != SceneMotion::STATIC) { b.capacity = 0; }
                    b.buffer = UniformBuffer();
                    b.set = ShaderResourceSet();
                    continue;
                }
                b.buffer = buffer;
                b.set = set;
                if (motion == SceneMotion::STATIC) {
                    b.stale = false;
                    continue;
                }
                // 새 버퍼: 모든 칸을 올립니다.
                for (uint32_t i = 0; i < n; ++i) { b.buffer.update(&b.instances[i], i); }
                for (uint32_t i : b.dirtySlots) { b.slotDirty[i] = 0; }
                b.dirtySlots.clear();
                continue;
            }
            if (!b.buffer) { continue; }
            if (motion == SceneMotion::DYNAMIC) {
                for (uint32_t i = 0; i < n; ++i) { b.buffer.update(&b.instances[i], i); }
            }
            else {
                for (uint32_t i : b.dirtySlots) {
                    if (i < n) { b.buffer.update(&b.instances[i], i); }
                    b.slotDirty[i] = 0;
                }
                b.dirtySlots.clear();
            }
        }
    }

    // ================================================================ Scene3D<Source>

    template<class Source>
    void Scene3D<Source>::update(std::chrono::nanoseconds) {
        // 1. 대기 목록: 첫 당김 후 구분의 구획 끝에 붙입니다.
        for (size_t p = 0; p < pending.items.size(); ++p) {
            RenderItem3DBase* item = pending.items[p];
            const uint32_t slot = pending.registrationSlot[p];
            RenderItem3DBase::Registration& reg = item->registrations[slot];
            Block& b = blocks[static_cast<uint32_t>(item->motion)];
            const uint32_t i = static_cast<uint32_t>(b.items.size());
            const cmat4 m = static_cast<RenderItem3D<Source>*>(item)->source.getGlobalTransform();
            b.items.push_back(item);
            b.registrationSlot.push_back(slot);
            if (boundsType == SceneBounds::AABB) {
                b.cx.push(0); b.cy.push(0); b.cz.push(0);
                b.ex.push(0); b.ey.push(0); b.ez.push(0);
            }
            else {
                b.cx.push(0); b.cy.push(0); b.cz.push(0);
                b.r.push(0);
            }
            b.instances.emplace_back();
            writeInstance(b, i, *item, m);
            if (item->motion == SceneMotion::STATIC) { b.stale = true; }
            else if (item->motion == SceneMotion::SEMI) { markSlot(b, i); }
            reg.index = i;
            reg.pending = false;
        }
        pending.items.clear();
        pending.registrationSlot.clear();

        // 2. DYNAMIC: 전부 다시 씀.
        {
            Block& b = blocks[static_cast<uint32_t>(SceneMotion::DYNAMIC)];
            for (uint32_t i = 0; i < b.items.size(); ++i) {
                const cmat4 m = static_cast<RenderItem3D<Source>*>(b.items[i])->source.getGlobalTransform();
                writeInstance(b, i, *b.items[i], m);
            }
        }

        // 3. SEMI: 마지막으로 쓴 행렬·사용자 값과 메모리가 다를 때만 다시 씀.
        {
            Block& b = blocks[static_cast<uint32_t>(SceneMotion::SEMI)];
            for (uint32_t i = 0; i < b.items.size(); ++i) {
                const cmat4 m = static_cast<RenderItem3D<Source>*>(b.items[i])->source.getGlobalTransform();
                const SceneInstanceData& d = b.instances[i];
                if (std::memcmp(&m, &d.model, sizeof(cmat4)) == 0 && std::memcmp(&b.items[i]->userData, &d.user, sizeof(vec4)) == 0) { continue; }
                writeInstance(b, i, *b.items[i], m);
                markSlot(b, i);
            }
        }

#ifndef NDEBUG
        // 4. STATIC 계약 검사(디버그만). 말단: 첫 당김 뒤 조상이 바뀌었으면 dirty 가 다시 켜져 있습니다(지우지 않고 읽기만).
        //    TransformRef: dirty 가 없으므로 당겨서 첫 당김 때 쓴 행렬과 비교합니다.
        {
            const Block& b = blocks[static_cast<uint32_t>(SceneMotion::STATIC)];
            for (uint32_t i = 0; i < b.items.size(); ++i) {
                const RenderItem3D<Source>* item = static_cast<const RenderItem3D<Source>*>(b.items[i]);
                bool moved;
                if constexpr (std::is_same_v<Source, TransformTap<3>>) { moved = item->source.isDirty(); }
                else {
                    const cmat4 m = item->source.getGlobalTransform();
                    moved = std::memcmp(&m, &b.instances[i].model, sizeof(cmat4)) != 0;
                }
                if (moved) { YR_DEBUG_ALERT("Scene3D: STATIC 으로 등록한 항목이 움직임(계약 위반)", i); }
            }
        }
#endif

        // 5. 세트 3.
        upload();
    }

    template class Scene3D<TransformTap<3>>;
    template class Scene3D<TransformRef<3, Affine::TRANSLATE>>;
    template class Scene3D<TransformRef<3, Affine::ROTATE>>;
    template class Scene3D<TransformRef<3, Affine::SCALE>>;
    template class Scene3D<TransformRef<3, Affine::UNIFORM_SCALE>>;
    template class Scene3D<TransformRef<3, Affine::TRANSLATE_ROTATE>>;
    template class Scene3D<TransformRef<3, Affine::TRANSLATE_SCALE>>;
    template class Scene3D<TransformRef<3, Affine::TRANSLATE_UNIFORM_SCALE>>;
    template class Scene3D<TransformRef<3, Affine::ROTATE_SCALE>>;
    template class Scene3D<TransformRef<3, Affine::ROTATE_UNIFORM_SCALE>>;
    template class Scene3D<TransformRef<3, Affine::AFFINE>>;
    template class Scene3D<TransformRef<3, Affine::UNIFORM_SCALE_AFFINE>>;
}
