// 2D 씬(Scene2D·View2D·RenderItem2D·SceneLight2D). 선언은 yr_scene.h.
#include "yr_scene.h"
#include "yr_material.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_algorithm.h"

#include <cmath>
#include <cstring>
#include <type_traits>

namespace yr {

    // ================================================================ RenderItem2DBase

    RenderItem2DBase::RenderItem2DBase() {
        const AABB2D empty;
        localBounds[0] = empty.min.x; localBounds[1] = empty.min.y;
        localBounds[2] = empty.max.x; localBounds[3] = empty.max.y;
    }

    RenderItem2DBase::~RenderItem2DBase() {
        // 뒤에서부터 빼면 기록을 옮길 일이 없습니다.
        while (registrationCount > 0) {
            const Registration& r = registrations[registrationCount - 1];
            r.scene->removeAt(motion, r.pending, r.index);
            --registrationCount;
        }
        if (registrations != inlineRegistrations) { delete[] registrations; }
    }

    bool RenderItem2DBase::setLocalAABB(const AABB2D& b) {
        if (registrationCount > 0) {
            if (boundsKind != SceneBounds2D::AABB) { YR_DEBUG_ALERT("RenderItem2D::setLocalAABB: 등록된 동안 경계 종류를 바꿀 수 없음"); return false; }
            if (b.isEmpty()) { YR_DEBUG_ALERT("RenderItem2D::setLocalAABB: 등록된 동안 빈 AABB"); return false; }
        }
        localBounds[0] = b.min.x; localBounds[1] = b.min.y;
        localBounds[2] = b.max.x; localBounds[3] = b.max.y;
        boundsKind = SceneBounds2D::AABB;
        return true;
    }

    bool RenderItem2DBase::setLocalCircle(const Circle& c) {
        if (registrationCount > 0 && boundsKind != SceneBounds2D::CIRCLE) {
            YR_DEBUG_ALERT("RenderItem2D::setLocalCircle: 등록된 동안 경계 종류를 바꿀 수 없음");
            return false;
        }
        localBounds[0] = c.center.x; localBounds[1] = c.center.y;
        localBounds[2] = c.radius;
        localBounds[3] = 0.0f;
        boundsKind = SceneBounds2D::CIRCLE;
        return true;
    }

    AABB2D RenderItem2DBase::getLocalAABB() const {
        if (boundsKind != SceneBounds2D::AABB) { YR_DEBUG_ALERT("RenderItem2D::getLocalAABB: 지역 경계가 원"); return AABB2D(); }
        return AABB2D(vec2(localBounds[0], localBounds[1]), vec2(localBounds[2], localBounds[3]));
    }

    Circle RenderItem2DBase::getLocalCircle() const {
        if (boundsKind != SceneBounds2D::CIRCLE) { YR_DEBUG_ALERT("RenderItem2D::getLocalCircle: 지역 경계가 AABB"); return Circle(); }
        return Circle(vec2(localBounds[0], localBounds[1]), localBounds[2]);
    }

    bool RenderItem2DBase::setPassMaterial(ScenePass kind, Material* m) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem2D::setPassMaterial: 빈 종류"); return false; }
        for (uint32_t i = 0; i < overrideCount; ++i) {
            if (overrides[i].kind != kind.index()) { continue; }
            if (m) { overrides[i].material = m; }
            else { overrides[i] = overrides[overrideCount - 1u]; --overrideCount; }
            return true;
        }
        if (!m) { return true; }
        UniquePtr<PassOverride[]> grown(new PassOverride[overrideCount + 1u]);
        for (uint32_t i = 0; i < overrideCount; ++i) { grown[i] = overrides[i]; }
        grown[overrideCount] = { m, static_cast<uint8_t>(kind.index()) };
        overrides = std::move(grown);
        ++overrideCount;
        return true;
    }

    Material* RenderItem2DBase::getPassMaterial(ScenePass kind) const {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem2D::getPassMaterial: 빈 종류"); return nullptr; }
        for (uint32_t i = 0; i < overrideCount; ++i) {
            if (overrides[i].kind == kind.index()) { return overrides[i].material; }
        }
        return nullptr;
    }

    bool RenderItem2DBase::setPassHidden(ScenePass kind, bool hidden) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem2D::setPassHidden: 빈 종류"); return false; }
        const uint16_t bit = static_cast<uint16_t>(1u << kind.index());
        hiddenPasses = static_cast<uint16_t>(hidden ? (hiddenPasses | bit) : (hiddenPasses & ~bit));
        return true;
    }

    Material* RenderItem2DBase::passMaterial(ScenePass kind) const {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem2D::passMaterial: 빈 종류"); return nullptr; }
        if ((hiddenPasses >> kind.index()) & 1u) { return nullptr; }
        for (uint32_t i = 0; i < overrideCount; ++i) {
            if (overrides[i].kind == kind.index()) { return overrides[i].material; }
        }
        return material;
    }

    bool RenderItem2DBase::setMotion(SceneMotion m) {
        if (registrationCount > 0) { YR_DEBUG_ALERT("RenderItem2D::setMotion: 등록된 동안 움직임 구분을 바꿀 수 없음"); return false; }
        motion = m;
        return true;
    }

    void RenderItem2DBase::pushRegistration(const Registration& r) {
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

    void RenderItem2DBase::dropRegistration(uint32_t i) {
        const uint32_t last = uint32_t(registrationCount) - 1;
        if (i != last) {
            registrations[i] = registrations[last];
            const Registration& moved = registrations[i];
            moved.scene->setRegistrationSlot(motion, moved.pending, moved.index, i);
        }
        --registrationCount;
    }

    // ================================================================ 여유 띠 종류(spec-32 HLa)

    namespace {
        uint32_t heightMarginPasses = 0;   // 종류 번호 비트(tick 스레드에서만 씀)
    }

    void detail::markHeightMarginPass(ScenePass kind) {
        if (kind.isValid()) { heightMarginPasses |= 1u << kind.index(); }
    }

    bool detail::isHeightMarginPass(ScenePass kind) noexcept {
        return kind.isValid() && ((heightMarginPasses >> kind.index()) & 1u) != 0;
    }

    // ================================================================ SceneLight2DBase

    SceneLight2DBase::~SceneLight2DBase() {
        for (Scene2DBase* sc : scenes) { sc->dropLight(this); }
    }

    bool SceneLight2DBase::setType(LightType t) {
        if (t != LightType::DIRECTIONAL && t != LightType::POINT && t != LightType::SPOT) {
            YR_DEBUG_ALERT("SceneLight2D::setType: 종류가 열거형 밖", static_cast<uint32_t>(t));
            return false;
        }
        type = t;
        return true;
    }

    bool SceneLight2DBase::setColor(const vec3& c) {
        if (!(c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f && std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z))) {
            YR_DEBUG_ALERT("SceneLight2D::setColor: 음수이거나 유한하지 않은 성분");
            return false;
        }
        color = c;
        return true;
    }

    bool SceneLight2DBase::setIntensity(float i) {
        if (!(i >= 0.0f && std::isfinite(i))) { YR_DEBUG_ALERT("SceneLight2D::setIntensity: 음수이거나 유한하지 않음"); return false; }
        intensity = i;
        return true;
    }

    bool SceneLight2DBase::setRange(float r) {
        if (!(r > 0.0f && std::isfinite(r))) { YR_DEBUG_ALERT("SceneLight2D::setRange: 0 이하이거나 유한하지 않음"); return false; }
        range = r;
        return true;
    }

    bool SceneLight2DBase::setHeight(float h) {
        if (!std::isfinite(h)) { YR_DEBUG_ALERT("SceneLight2D::setHeight: 유한하지 않음"); return false; }
        height = h;
        return true;
    }

    bool SceneLight2DBase::setSpotAngles(float inner_, float outer_) {
        if (!(inner_ >= 0.0f && inner_ <= outer_ && outer_ < 3.14159265f)) { YR_DEBUG_ALERT("SceneLight2D::setSpotAngles: 0 ≤ inner ≤ outer < π 가 아님"); return false; }
        inner = inner_;
        outer = outer_;
        return true;
    }

    bool SceneLight2DBase::setSourceRadius(float r) {
        if (!(r >= 0.0f) || !std::isfinite(r) || (type == LightType::DIRECTIONAL && !(r < 0.785398163f))) {
            YR_DEBUG_ALERT("SceneLight2D::setSourceRadius: 음수·유한하지 않음·방향광 π/4 이상");
            return false;
        }
        sourceRadius = r;
        return true;
    }

    bool SceneLight2DBase::setElevation(float e) {
        if (!(e > 0.0f && e <= 1.57079633f)) { YR_DEBUG_ALERT("SceneLight2D::setElevation: 0 < e ≤ π/2 가 아님"); return false; }
        elevation = e;
        return true;
    }

    // ================================================================ Scene2D 의 광원 등록(spec-32 HLa)

    bool Scene2DBase::addLightItem(SceneLight2DBase* light) {
        if (!light) { YR_DEBUG_ALERT("Scene2D::addLight: nullptr"); return false; }
        for (Scene2DBase* sc : light->scenes) {
            if (sc == this) { YR_DEBUG_ALERT("Scene2D::addLight: 이미 이 씬에 등록된 광원"); return false; }
        }
        light->scenes.pushBack(this);
        pendingLights.pushBack(light);
        return true;
    }

    void Scene2DBase::removeLightItem(SceneLight2DBase* light) {
        if (light) {
            for (size_t i = 0; i < light->scenes.size(); ++i) {
                if (light->scenes[i] != this) { continue; }
                light->scenes.erase(light->scenes.begin() + i);
                dropLight(light);
                return;
            }
        }
        YR_DEBUG_ALERT("Scene2D::removeLight: 이 씬에 등록되지 않은 광원");
    }

    void Scene2DBase::dropLight(SceneLight2DBase* light) {
        // 자리를 맨 끝 것으로 메웁니다(보기의 보이는 번호는 다음 보기 갱신에 다시 셈 — 그 사이 record 는 revision 으로 거름).
        for (size_t i = 0; i < lights.size(); ++i) {
            if (lights[i] != light) { continue; }
            lights[i] = lights.back();
            lights.popBack();
            if (i < lightData.size()) {
                lightData[i] = lightData.back();
                lightData.popBack();
            }
            ++revision;
            return;
        }
        pendingLights.erase(yr::removeIf(pendingLights.begin(), pendingLights.end(), [light](SceneLight2DBase* x) { return x == light; }), pendingLights.end());
    }

    void Scene2DBase::forgetLights() {
        Scene2DBase* const self = this;
        for (SceneLight2DBase* x : lights) { x->scenes.erase(yr::removeIf(x->scenes.begin(), x->scenes.end(), [self](Scene2DBase* y) { return y == self; }), x->scenes.end()); }
        for (SceneLight2DBase* x : pendingLights) { x->scenes.erase(yr::removeIf(x->scenes.begin(), x->scenes.end(), [self](Scene2DBase* y) { return y == self; }), x->scenes.end()); }
    }

    void Scene2DBase::pullLights() {
        for (SceneLight2DBase* l : pendingLights) { lights.pushBack(l); }
        pendingLights.clear();
        lightData.resize(lights.size());
        for (size_t i = 0; i < lights.size(); ++i) {
            const SceneLight2DBase& l = *lights[i];
            const cmat3 m = l.globalTransform();
            float dx = m.entry[0], dy = m.entry[1];
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len > 0.0f && std::isfinite(len)) { dx /= len; dy /= len; }
            else { dx = 1.0f; dy = 0.0f; }
            SceneLightData2D& d = lightData[i];
            d.positionRange = vec4(m.entry[8], m.entry[9], l.height, l.range);
            if (l.type == LightType::DIRECTIONAL) {
                const float c = std::cos(l.elevation), sn = std::sin(l.elevation);
                d.directionType = vec4(dx * c, dy * c, -sn, float(static_cast<uint32_t>(l.type)));
            }
            else { d.directionType = vec4(dx, dy, 0.0f, float(static_cast<uint32_t>(l.type))); }
            d.colorIntensity = vec4(l.color.x, l.color.y, l.color.z, l.intensity);
            d.spot = vec4(std::cos(l.inner), std::cos(l.outer), l.castShadow ? 1.0f : 0.0f, l.sourceRadius);
        }
    }

    // ================================================================ Scene2DBase

    Scene2DBase::Scene2DBase(SceneBounds2D bounds) : boundsType(bounds) {}

    Scene2DBase::~Scene2DBase() {
        // 항목 쪽 기록만 지웁니다. 같은 항목의 다른 기록이 옮겨지며 이 씬의 역참조를 고칠 수 있으므로 배열은 끝까지 둡니다.
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            Block& b = blocks[k];
            for (size_t i = 0; i < b.items.size(); ++i) { b.items[i]->dropRegistration(b.registrationSlot[i]); }
        }
        for (size_t i = 0; i < pending.items.size(); ++i) { pending.items[i]->dropRegistration(pending.registrationSlot[i]); }
        for (View2D* v : views) { v->dropScene(this); }
        forgetLights();
    }

    bool Scene2DBase::addItem(RenderItem2DBase* item) {
        if (!item) { YR_DEBUG_ALERT("Scene2D::add: nullptr"); return false; }
        for (uint32_t s = 0; s < item->registrationCount; ++s) {
            if (item->registrations[s].scene == this) { YR_DEBUG_ALERT("Scene2D::add: 이미 이 씬에 등록된 항목"); return false; }
        }
        if (item->boundsKind != boundsType) { YR_DEBUG_ALERT("Scene2D::add: 지역 경계 종류가 씬과 다름"); return false; }
        if (boundsType == SceneBounds2D::AABB && item->getLocalAABB().isEmpty()) { YR_DEBUG_ALERT("Scene2D::add: 지역 AABB 가 빔"); return false; }
        if (item->registrationCount == UINT16_MAX) { YR_DEBUG_ALERT("Scene2D::add: 한 항목의 등록 수 한도"); return false; }
        const uint32_t index = static_cast<uint32_t>(pending.items.size());
        const uint32_t slot = item->registrationCount;
        pending.items.pushBack(item);
        pending.registrationSlot.pushBack(slot);
        item->pushRegistration({ this, index, true });
        return true;
    }

    void Scene2DBase::removeItem(RenderItem2DBase* item) {
        if (item) {
            for (uint32_t s = 0; s < item->registrationCount; ++s) {
                const RenderItem2DBase::Registration r = item->registrations[s];
                if (r.scene != this) { continue; }
                removeAt(item->motion, r.pending, r.index);
                item->dropRegistration(s);
                return;
            }
        }
        YR_DEBUG_ALERT("Scene2D::remove: 이 씬에 등록되지 않은 항목");
    }

    void Scene2DBase::removeAt(SceneMotion motion, bool isPending, uint32_t i) {
        if (isPending) {
            const uint32_t last = static_cast<uint32_t>(pending.items.size() - 1);
            if (i != last) {
                pending.items[i] = pending.items[last];
                pending.registrationSlot[i] = pending.registrationSlot[last];
                pending.items[i]->registrations[pending.registrationSlot[i]].index = i;
            }
            pending.items.popBack();
            pending.registrationSlot.popBack();
            return;
        }
        ++revision;
        Block& b = blocks[static_cast<uint32_t>(motion)];
        const uint32_t last = static_cast<uint32_t>(b.items.size() - 1);
        if (i != last) {
            b.items[i] = b.items[last];
            b.registrationSlot[i] = b.registrationSlot[last];
            b.items[i]->registrations[b.registrationSlot[i]].index = i;
            b.instances[i] = b.instances[last];
            if (motion == SceneMotion::SEMI) { markSlot(b, i); }   // 옮겨진 칸을 다시 올림
        }
        b.items.popBack();
        b.registrationSlot.popBack();
        b.instances.popBack();
        if (motion == SceneMotion::STATIC) { b.stale = true; }
        if (boundsType == SceneBounds2D::AABB) {
            b.cx.swapRemove(i); b.cy.swapRemove(i);
            b.ex.swapRemove(i); b.ey.swapRemove(i);
        }
        else {
            b.cx.swapRemove(i); b.cy.swapRemove(i);
            b.r.swapRemove(i);
        }
    }

    void Scene2DBase::setRegistrationSlot(SceneMotion motion, bool isPending, uint32_t i, uint32_t slot) {
        if (isPending) { pending.registrationSlot[i] = slot; }
        else { blocks[static_cast<uint32_t>(motion)].registrationSlot[i] = slot; }
    }

    void Scene2DBase::markSlot(Block& b, uint32_t i) {
        if (b.slotDirty.size() <= i) { b.slotDirty.resize(size_t(i) + 1, 0); }
        if (b.slotDirty[i]) { return; }
        b.slotDirty[i] = 1;
        b.dirtySlots.pushBack(i);
    }

    void Scene2DBase::reserve(SceneMotion motion, uint32_t count) {
        Block& b = blocks[static_cast<uint32_t>(motion)];
        if (count > b.reserved) { b.reserved = count; }
    }

    void Scene2DBase::writeInstance(Block& b, uint32_t i, const RenderItem2DBase& item, const cmat3& m) {
        SceneInstanceData2D& d = b.instances[i];
        d.model = m;
        d.user = item.userData;
        if (boundsType == SceneBounds2D::AABB) {
            const AABB2D w = bound(item.getLocalAABB(), m);
            b.cx[i] = (w.min.x + w.max.x) * 0.5f; b.cy[i] = (w.min.y + w.max.y) * 0.5f;
            b.ex[i] = (w.max.x - w.min.x) * 0.5f; b.ey[i] = (w.max.y - w.min.y) * 0.5f;
        }
        else {
            const Circle w = bound(item.getLocalCircle(), m);
            b.cx[i] = w.center.x; b.cy[i] = w.center.y;
            b.r[i] = w.radius;
        }
    }

    Scene2DBase::BoundsView Scene2DBase::bounds(SceneMotion motion) const {
        const Block& b = blocks[static_cast<uint32_t>(motion)];
        BoundsView v{};
        v.cx = b.cx.data(); v.cy = b.cy.data();
        if (boundsType == SceneBounds2D::AABB) { v.ex = b.ex.data(); v.ey = b.ey.data(); }
        else { v.r = b.r.data(); }
        v.items = b.items.data();
        v.count = static_cast<uint32_t>(b.items.size());
        return v;
    }

    void Scene2DBase::upload() {
        // 세트 3 레이아웃: 동적 UBO 하나. 세트 호환은 타입별 개수로 판정하므로(레지스터는 파이프라인 쪽) 셰이더 없이 기술자로 만듭니다.
        ShaderSetLayout layout{};
        yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
        yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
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
                o.size = sizeof(SceneInstanceData2D);
                o.count = n;
                o.dynamic = true;
                o.fixed = true;
                o.initialData = b.instances.data();
                buffer = Graphics::createUniformBuffer(o);
                created = true;
            }
            else if (yr::max(n, b.reserved) > b.capacity) {
                const uint32_t cap = yr::max(yr::max(n, b.reserved), b.capacity * 2);
                UniformBufferCreationOptions o;
                o.size = sizeof(SceneInstanceData2D);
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
                        YR_DEBUG_ALERT("Scene2D: 세트 3 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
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
                b.buffer.updateRange(b.instances.data(), 0, n);
                for (uint32_t i : b.dirtySlots) { b.slotDirty[i] = 0; }
                b.dirtySlots.clear();
                continue;
            }
            if (!b.buffer) { continue; }
            if (motion == SceneMotion::DYNAMIC) {
                b.buffer.updateRange(b.instances.data(), 0, n);
            }
            else {
                // 바뀐 칸을 번호순으로 놓고 이어진 구간마다 한 번 올립니다. 빠진 뒤 남은 번호(n 이상)는 맨 뒤로 모입니다.
                yr::sort(b.dirtySlots.begin(), b.dirtySlots.end());
                const size_t k = b.dirtySlots.size();
                for (size_t j = 0; j < k && b.dirtySlots[j] < n;) {
                    const uint32_t first = b.dirtySlots[j];
                    uint32_t last = first;
                    while (++j < k && b.dirtySlots[j] == last + 1 && b.dirtySlots[j] < n) { last = b.dirtySlots[j]; }
                    b.buffer.updateRange(&b.instances[first], first, last - first + 1);
                }
                for (uint32_t i : b.dirtySlots) { b.slotDirty[i] = 0; }
                b.dirtySlots.clear();
            }
        }
    }

    // ================================================================ View2D

    View2D::View2D() {}

    View2D::~View2D() {
        // 그래프 연결(씬 선행·노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 그래프 연결이 아니라 여기서 비웁니다.
        for (Link& l : links) {
            Array<View2D*>& v = l.scene->views;
            v.erase(yr::find(v.begin(), v.end(), this));
        }
        for (const Target& t : targets) {
            if (!hasSuccessor(t.graph)) { continue; }   // 노드가 먼저 소멸함(또는 윗단이 키를 덮어씀): 건드리지 않음
            if (t.pass && t.pass->getRecorder() == this) { t.pass->setRecorder(nullptr); }
            if (t.present && t.present->getRecorder() == this) { t.present->setRecorder(nullptr); }
        }
    }

    void View2D::setEnabled(bool on) {
        enabled = on;
        freeze(!on);
        if (on) { return; }
        // 얼면 실행이 없으므로 목록을 여기서 비웁니다(낡은 목록으로 그리지 않게).
        for (Link& l : links) {
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { l.count[k] = 0; }
            l.sorted[0].invalidate();
            l.sorted[1].invalidate();
        }
    }

    void View2D::setSortMode(ViewSortMode2D mode, const vec2& axis) {
        if (mode == ViewSortMode2D::AXIS) {
            const float len = axis.length();
            if (!(len > 0.0f) || !std::isfinite(len)) { YR_DEBUG_ALERT("View2D::setSortMode: 축이 0 이거나 유한하지 않음"); return; }
            sortAxis = vec2(axis.x / len, axis.y / len);
        }
        sortMode = mode;
    }

    bool View2D::addScene(Scene2DBase* scene) {
        if (!scene) { YR_DEBUG_ALERT("View2D::addScene: nullptr"); return false; }
        for (const Link& l : links) {
            if (l.scene == scene) { YR_DEBUG_ALERT("View2D::addScene: 이미 있는 씬"); return false; }
        }
        links.emplaceBack();
        Link& l = links.back();
        l.scene = scene;
        l.revision = scene->revision;
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { l.count[k] = 0; }
        scene->views.pushBack(this);
        setPredecessor(int(links.size() - 1), static_cast<ExecGraph*>(scene));
        return true;
    }

    void View2D::removeScene(Scene2DBase* scene) {
        for (const Link& l : links) {
            if (l.scene != scene) { continue; }
            Array<View2D*>& v = scene->views;
            v.erase(yr::find(v.begin(), v.end(), this));
            dropScene(scene);
            return;
        }
        YR_DEBUG_ALERT("View2D::removeScene: 보고 있지 않은 씬");
    }

    void View2D::dropScene(Scene2DBase* scene) {
        for (size_t i = 0; i < links.size(); ++i) {
            if (links[i].scene != scene) { continue; }
            links.erase(links.begin() + std::ptrdiff_t(i));
            // 선행 키 = 씬 번호. 뒤 씬들을 한 칸씩 당기고 끝 칸을 비웁니다(빠진 씬은 덮이거나 비워지며 끊김).
            for (size_t j = i; j < links.size(); ++j) { setPredecessor(int(j), static_cast<ExecGraph*>(links[j].scene)); }
            setPredecessor(int(links.size()), nullptr);
            return;
        }
    }

    bool View2D::addTarget(PassGraph* node, int key, const ScenePass* passes, uint32_t count) {
        if (!node) { YR_DEBUG_ALERT("View2D::addTarget: nullptr"); return false; }
        if (count > SCENE_PASS_MAX || (count && !passes)) { YR_DEBUG_ALERT("View2D::addTarget: 종류 목록이 잘못됨", count); return false; }
        for (const Target& t : targets) {
            if (t.pass == node) { YR_DEBUG_ALERT("View2D::addTarget: 이미 있는 노드"); return false; }
        }
        if (count && node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("View2D::addTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        Target added{ node, nullptr, {}, count, key, node, false };
        for (uint32_t i = 0; i < count; ++i) {
            if (!passes[i].isValid()) { YR_DEBUG_ALERT("View2D::addTarget: 빈 종류", i); return false; }
            for (uint32_t j = 0; j < i; ++j) {
                if (passes[j] == passes[i]) { YR_DEBUG_ALERT("View2D::addTarget: 겹친 종류", i); return false; }
            }
            added.passes[i] = passes[i];
            if (detail::isHeightMarginPass(passes[i])) { added.margin = true; }
        }
        if (count) { node->setRecorder(this); }   // 0 이면 그리지 않으므로 윗단 콜백(세트 1 을 읽는 것 등)을 그대로 둠
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
        targets.pushBack(added);
        return true;
    }

    bool View2D::addTarget(PresentGraph* node, int key, const ScenePass* passes, uint32_t count) {
        if (!node) { YR_DEBUG_ALERT("View2D::addTarget: nullptr"); return false; }
        if (count > SCENE_PASS_MAX || (count && !passes)) { YR_DEBUG_ALERT("View2D::addTarget: 종류 목록이 잘못됨", count); return false; }
        for (const Target& t : targets) {
            if (t.present == node) { YR_DEBUG_ALERT("View2D::addTarget: 이미 있는 노드"); return false; }
        }
        if (count && node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("View2D::addTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        Target added{ nullptr, node, {}, count, key, node, false };
        for (uint32_t i = 0; i < count; ++i) {
            if (!passes[i].isValid()) { YR_DEBUG_ALERT("View2D::addTarget: 빈 종류", i); return false; }
            for (uint32_t j = 0; j < i; ++j) {
                if (passes[j] == passes[i]) { YR_DEBUG_ALERT("View2D::addTarget: 겹친 종류", i); return false; }
            }
            added.passes[i] = passes[i];
        }
        if (count) { node->setRecorder(this); }   // 0 이면 그리지 않으므로 윗단 콜백(세트 1 을 읽는 것 등)을 그대로 둠
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
        targets.pushBack(added);
        return true;
    }

    void View2D::removeTarget(GfxGraph* node) {
        for (size_t i = 0; node && i < targets.size(); ++i) {
            const Target& t = targets[i];
            if (static_cast<GfxGraph*>(t.pass) != node && static_cast<GfxGraph*>(t.present) != node) { continue; }
            if (hasSuccessor(t.graph)) {   // 노드가 살아 있고 이 보기가 아직 선행일 때만
                if (t.pass && t.pass->getRecorder() == this) { t.pass->setRecorder(nullptr); }
                if (t.present && t.present->getRecorder() == this) { t.present->setRecorder(nullptr); }
                if (node->getPredecessor(t.key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(t.key, nullptr); }
            }
            targets.erase(targets.begin() + std::ptrdiff_t(i));
            return;
        }
        YR_DEBUG_ALERT("View2D::removeTarget: 등록하지 않은 노드");
    }

    void View2D::precede(ExecGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View2D::precede: nullptr"); return; }
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
    }

    void View2D::precede(GfxGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View2D::precede: nullptr"); return; }
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
    }

    void View2D::unprecede(ExecGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View2D::unprecede: nullptr"); return; }
        if (hasSuccessor(node) && node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
    }

    void View2D::unprecede(GfxGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View2D::unprecede: nullptr"); return; }
        if (hasSuccessor(node) && node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
    }

    View2D::VisibleList View2D::visible(uint32_t sceneIndex, SceneMotion motion) const {
        VisibleList r{ nullptr, nullptr, 0 };
        if (sceneIndex >= links.size()) { YR_DEBUG_ALERT("View2D::visible: 씬 번호가 범위 밖", sceneIndex); return r; }
        const Link& l = links[sceneIndex];
        const uint32_t k = static_cast<uint32_t>(motion);
        if (l.count[k] == 0) { return r; }
        if (l.revision != l.scene->revision) { YR_DEBUG_ALERT("View2D::visible: 컬링 뒤 씬이 바뀜(해제·갱신)"); return r; }
        r.indices = l.indices[k].data();
        r.keys = l.keys[k].data();
        r.count = l.count[k];
        return r;
    }

    uint32_t View2D::viewSlot(const RenderPass& pass) const {
        const ClipConvention clip = pass.clipConvention();
        const uint32_t rotation = pass.rotationQuarters(), w = pass.width(), h = pass.height();
        uint32_t sameRotation = UINT32_MAX, sameClip = UINT32_MAX;
        for (uint32_t i = 0; i < combos.size(); ++i) {
            const Combo& c = combos[i];
            if (c.clip != clip) { continue; }
            if (c.rotation == rotation) {
                if (c.width == w && c.height == h) { return i; }
                if (sameRotation == UINT32_MAX) { sameRotation = i; }
            }
            if (sameClip == UINT32_MAX) { sameClip = i; }
        }
        if (sameRotation != UINT32_MAX) { return sameRotation; }
        if (sameClip != UINT32_MAX) { return sameClip; }
        return 0;
    }

    bool View2D::setHeightMargin(float margin) {
        if (!(margin >= 0.0f) || !std::isfinite(margin)) { YR_DEBUG_ALERT("View2D::setHeightMargin: 음수이거나 유한하지 않음"); return false; }
        heightMargin = margin;
        return true;
    }

    uint32_t View2D::slotFor(const RenderPass& pass, bool margin) const {
        const ClipConvention clip = pass.clipConvention();
        const uint32_t rotation = pass.rotationQuarters(), w = pass.width(), h = pass.height();
        for (uint32_t i = 0; i < combos.size(); ++i) {
            const Combo& c = combos[i];
            if (c.clip == clip && c.rotation == rotation && c.width == w && c.height == h && c.margin == margin) { return i; }
        }
        return viewSlot(pass);
    }

    void View2D::record(RenderPass& pass) {
        if (!set) { return; }   // 꺼진 보기는 목록이 비어 그릴 것이 없음(setEnabled)
        // 노드의 종류들: 패스 노드는 패스 핸들로, 못 찾으면 첫 화면 노드.
        const Target* target = nullptr;
        for (const Target& t : targets) {
            if (t.pass && hasSuccessor(t.graph) && t.pass->getPass().get() == pass.get()) { target = &t; break; }
        }
        if (!target) {
            for (const Target& t : targets) {
                if (t.present && hasSuccessor(t.graph)) { target = &t; break; }
            }
        }
        if (!target) { YR_DEBUG_ALERT("View2D::record: 등록하지 않은 노드의 패스(그리지 않음)"); return; }
        const uint32_t viewIndex = slotFor(pass, target->margin);
        const TargetLayout layout = pass.targetLayout();
        const ShaderResourceSet* frame = frameSet && *frameSet ? frameSet : nullptr;
        // 여유 띠 노드(setHeightMargin)는 화면 원점이 안쪽에 있어 가위 사각도 그만큼 옮깁니다.
        const int32_t scissorDx = combos[viewIndex].margin ? int32_t(detail::heightMarginOffset(combos[viewIndex].width, heightMargin)) : 0;
        const int32_t scissorDy = combos[viewIndex].margin ? int32_t(detail::heightMarginOffset(combos[viewIndex].height, heightMargin)) : 0;

        // 씬마다(쌓기) 노드의 종류 순서대로, 보기 갱신 때 정렬해 둔 순서를 훑습니다. NONE(또는 이번 프레임에 정렬하지 않은 순서)은
        // 모은 순서이고(씬마다 한 번 모음), 그 배열은 스레드마다 하나라 동시에 불려도 서로 건드리지 않습니다.
        using Entry = detail::ViewSortCache::Entry;
        static thread_local Array<Entry> gatheredHere;
        // 가위 사각(spec-31 OS3b): 패스의 가위는 처음에 전체라고 보고, 항목의 사각이 지금 것과 다를 때만 바꾸며 끝에 전체로 돌립니다.
        // 월드 경계 → 카메라 공간(논리 픽셀) 사상은 이 패스 조합의 view 행렬.
        const cmat3& toCam = slots[viewIndex].view;
        bool scissorFull = true;
        ScissorRect2D scissorNow;
        uint32_t culled = 0;
        for (const Link& l : links) {
            const Scene2DBase& sc = *l.scene;
            bool gatheredScene = false;
            for (uint32_t p = 0; p < target->passCount; ++p) {
                const ScenePass kind = target->passes[p];
                const ViewSortOrder order = kind.sortOrder();
                const uint32_t sortSlot = order == ViewSortOrder::FRONT_TO_BACK ? 0 : order == ViewSortOrder::BACK_TO_FRONT ? 1 : 2;
                const Array<Entry>* list;
                if (sortSlot < 2 && l.sorted[sortSlot].isValid()) {
                    if (l.revision != sc.revision) { YR_DEBUG_ALERT("View2D::record: 컬링 뒤 씬이 바뀜(해제·갱신)"); continue; }
                    list = &l.sorted[sortSlot].result();
                }
                else {
                    if (!gatheredScene) {
                        gatheredHere.clear();
                        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                            const VisibleList v = visible(static_cast<uint32_t>(&l - links.data()), static_cast<SceneMotion>(k));
                            for (uint32_t j = 0; j < v.count; ++j) { gatheredHere.pushBack({ 0.0f, 0, static_cast<uint8_t>(k), v.indices[j], nullptr }); }
                        }
                        gatheredScene = true;
                    }
                    list = &gatheredHere;
                }
                for (const Entry& e : *list) {
                    const ShaderResourceSet& instanceSet = sc.blocks[e.motion].set;
                    if (!instanceSet) { continue; }
                    const auto& item = *sc.blocks[e.motion].items[e.index];
                    const Material* m = item.passMaterial(kind);
                    const Pipeline* pipeline = m ? m->pipeline(kind, layout) : nullptr;
                    if (!pipeline) { continue; }
                    const SceneGeometry& d = item.getGeometry();
                    if (d.kind == SceneGeometryKind::NONE) { continue; }
                    if (item.hasScissorRect()) {
                        ScissorRect2D r = item.getScissorRect();
                        r.x += scissorDx;
                        r.y += scissorDy;
                        // 월드 경계(AABB: 가운데·반 크기 / 원: 가운데·반지름)를 카메라 공간 축 정렬 상자로 감쌈.
                        const Scene2DBase::BoundsView bv = sc.bounds(static_cast<SceneMotion>(e.motion));
                        const float cx = bv.cx[e.index], cy = bv.cy[e.index];
                        const float ex = bv.ex ? bv.ex[e.index] : bv.r[e.index], ey = bv.ey ? bv.ey[e.index] : bv.r[e.index];
                        const float* m = toCam.entry;
                        const float px = m[0] * cx + m[4] * cy + m[8] + float(scissorDx), py = m[1] * cx + m[5] * cy + m[9] + float(scissorDy);
                        const float hx = std::fabs(m[0]) * ex + std::fabs(m[4]) * ey, hy = std::fabs(m[1]) * ex + std::fabs(m[5]) * ey;
                        if (r.width == 0 || r.height == 0 || px + hx <= float(r.x) || px - hx >= float(r.x) + float(r.width) ||
                            py + hy <= float(r.y) || py - hy >= float(r.y) + float(r.height)) {
                            ++culled;
                            continue;
                        }
                        if (scissorFull || r.x != scissorNow.x || r.y != scissorNow.y || r.width != scissorNow.width || r.height != scissorNow.height) {
                            pass.setScissor(r.x, r.y, r.width, r.height);
                            scissorNow = r;
                            scissorFull = false;
                        }
                    }
                    else if (!scissorFull) {
                        pass.setScissor(0, 0, pass.width(), pass.height());
                        scissorFull = true;
                    }
                    const uint32_t dynamicIndices[2] = { viewIndex, e.index };
                    DrawItem di;
                    di.pipeline = pipeline;
                    if (frame) { di.sets[SCENE_FRAME_SET] = frame; }
                    di.sets[SCENE_VIEW_SET] = &set;
                    if (m->getSet()) { di.sets[2] = &m->getSet(); }
                    di.sets[SCENE_INSTANCE_SET] = &instanceSet;
                    di.dynamicIndices = dynamicIndices;
                    di.dynamicIndexCount = 2;
                    if (d.mesh) { di.mesh = &d.mesh; }
                    if (d.instances) { di.instances = &d.instances; }
                    di.first = d.first;
                    di.count = d.count;
                    di.firstInstance = d.firstInstance;
                    di.instanceCount = d.instanceCount;
                    pass.record(di);
                }
            }
        }
        if (!scissorFull) { pass.setScissor(0, 0, pass.width(), pass.height()); }
        if (culled) { scissorCulled.fetch_add(culled, std::memory_order_relaxed); }
    }

    void View2D::execute() {
        scissorCulled.store(0, std::memory_order_relaxed);
        // 먼저 소멸한 노드(또는 윗단이 키를 덮어써 이 보기를 당기지 않는 노드)는 목록에서 뺍니다.
        targets.erase(yr::removeIf(targets.begin(), targets.end(), [this](const Target& t) { return !hasSuccessor(t.graph); }), targets.end());
        for (Link& l : links) {
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { l.count[k] = 0; }
            l.sorted[0].invalidate();
            l.sorted[1].invalidate();
        }

        // 1. 카메라.
        const cmat3 g = camera.getGlobalTransform();
        cmat3 view;
        if (!g.affineInverse2D(&view)) {
            if (!alerted) { YR_DEBUG_ALERT("View2D: 카메라 전역 행렬이 역이 없음(스케일 0 등)"); alerted = true; }
            return;
        }
        const vec2 eye(g.entry[8], g.entry[9]);

        // 2. 패스 조합. 크기가 0 인(아직 없는) 패스는 건너뜁니다.
        combos.clear();
        for (const Target& t : targets) {
            Combo c{};
            c.margin = t.margin && t.pass;
            if (t.pass) {
                const RenderPass& rp = t.pass->getPass();
                if (!rp) { continue; }
                c.width = rp.width(); c.height = rp.height();
                c.clip = rp.clipConvention();
                c.rotation = static_cast<uint8_t>(rp.rotationQuarters());
            }
            else {
                c.width = t.present->passWidth(); c.height = t.present->passHeight();
                c.clip = NATIVE_CLIP_CONVENTION;
                c.rotation = static_cast<uint8_t>(t.present->passRotationQuarters());
            }
            if (c.width == 0 || c.height == 0) { continue; }
            bool seen = false;
            for (const Combo& d : combos) {
                if (d.width == c.width && d.height == c.height && d.clip == c.clip && d.rotation == c.rotation && d.margin == c.margin) { seen = true; break; }
            }
            if (!seen) { combos.pushBack(c); }
        }

        // 3. 세트 1 칸. 픽셀 투영의 x·y 행만 씁니다. 화면 회전은 View3D 와 같게 클립 (x, y) 에 곱합니다.
        // 카메라 공간에서 조합들이 덮는 범위(여유 띠 조합은 원점이 안쪽이라 음수 쪽으로 넓음).
        float minX = 0.0f, minY = 0.0f, maxWidth = 0.0f, maxHeight = 0.0f;
        slots.resize(combos.size());
        for (size_t i = 0; i < combos.size(); ++i) {
            const Combo& c = combos[i];
            const float w = float(c.width), h = float(c.height);
            const float ox = c.margin ? float(detail::heightMarginOffset(c.width, heightMargin)) : 0.0f;
            const float oy = c.margin ? float(detail::heightMarginOffset(c.height, heightMargin)) : 0.0f;
            minX = yr::min(minX, -ox);
            minY = yr::min(minY, -oy);
            maxWidth = yr::max(maxWidth, w - ox);
            maxHeight = yr::max(maxHeight, h - oy);
            const cmat4 p = projectionPixels<cmat4>(w, h, c.clip);
            cmat3 proj(p._11, p._12, p._14,
                       p._21, p._22, p._24,
                       0.0f, 0.0f, 1.0f);
            if (c.margin) {   // 카메라 점 → 패스 픽셀 = 점 + (ox, oy)
                cmat3 shift;
                shift.entry[8] = ox;
                shift.entry[9] = oy;
                proj = proj * shift;
            }
            if (c.rotation != 0) {
                cmat3 r;
                r.entry[0] = r.entry[5] = 0.0f;
                if (c.rotation == 1) { r.entry[4] = -1.0f; r.entry[1] = 1.0f; }
                else if (c.rotation == 2) { r.entry[0] = -1.0f; r.entry[5] = -1.0f; }
                else { r.entry[4] = 1.0f; r.entry[1] = -1.0f; }
                proj = r * proj;
            }
            SceneViewData2D& d = slots[i];
            d.view = view;
            d.proj = proj;
            d.viewProj = proj * view;
            d.cameraPosition = vec4(eye.x, eye.y, 0.0f, 1.0f);
            d.targetSize = vec4(w, h, 1.0f / w, 1.0f / h);
        }

        // 4. 세트 1 버퍼. 모자라면 두 배로 새로 만들고, 칸은 매 갱신 모두 올립니다.
        const uint32_t n = static_cast<uint32_t>(slots.size());
        if (n > capacity) {
            const uint32_t cap = yr::max(n, capacity * 2);
            UniformBufferCreationOptions o;
            o.size = sizeof(SceneViewData2D);
            o.count = cap;
            o.dynamic = true;
            o.fixed = false;
            UniformBuffer nb = Graphics::createUniformBuffer(o);
            ShaderResourceSet ns;
            if (nb) {
                ShaderSetLayout layout{};
                yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                const UniformBuffer* buffers[1] = { &nb };
                ShaderResourceSetCreationOptions so;
                so.layout = &layout;
                so.dynamicUniformBuffers = buffers;
                so.dynamicUniformBufferCount = 1;
                ns = Graphics::createShaderResourceSet(so);
            }
            if (ns) {
                buffer = nb;
                set = ns;
                capacity = cap;
            }
            else {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !alerted) {
                    YR_DEBUG_ALERT("View2D: 세트 1 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    alerted = true;
                }
                buffer = UniformBuffer();
                set = ShaderResourceSet();
                capacity = 0;
            }
        }
        if (buffer) {
            buffer.updateRange(slots.data(), 0, n);
        }

        // 5. 컬링 사각형: 카메라 공간 [0, 가장 넓은 너비] × [0, 가장 높은 높이] 를 카메라 전역 행렬로 감쌉니다. 조합이 없으면 컬링하지 않습니다.
        if (combos.empty()) { return; }
        rect = bound(Rect(vec2((minX + maxWidth) * 0.5f, (minY + maxHeight) * 0.5f), vec2((maxWidth - minX) * 0.5f, (maxHeight - minY) * 0.5f), complex()), g);

        // 6-0. 광원(spec-32 HLa): 방향광은 늘, 점·스폿은 원(자리, 범위)이 컬링 사각형에 닿으면.
        for (Link& l : links) {
            const Scene2DBase& sc = *l.scene;
            l.visibleLights.clear();
            for (uint32_t i = 0; i < sc.lightData.size(); ++i) {
                const SceneLightData2D& d = sc.lightData[i];
                if (d.directionType.w < 0.5f || intersects(Circle(vec2(d.positionRange.x, d.positionRange.y), d.positionRange.w), rect)) {
                    l.visibleLights.pushBack(i);
                }
            }
        }

        // 6. (씬, 구분)마다 컬링과 정렬 기준값.
        for (Link& l : links) {
            const Scene2DBase& sc = *l.scene;
            l.revision = sc.revision;
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                const Scene2DBase::BoundsView b = sc.bounds(static_cast<SceneMotion>(k));
                if (b.count == 0) { continue; }
                Array<uint32_t>& idx = l.indices[k];
                Array<float>& key = l.keys[k];
                if (idx.size() < b.count) { idx.resize(b.count); key.resize(b.count); }
                const uint32_t m = sc.boundsKind() == SceneBounds2D::AABB
                    ? cullAABBs2D(rect, b.cx, b.cy, b.ex, b.ey, b.count, idx.data())
                    : cullCircles(rect, b.cx, b.cy, b.r, b.count, idx.data());
                for (uint32_t j = 0; j < m; ++j) {
                    const uint32_t i = idx[j];
                    const float x = b.cx[i], y = b.cy[i];
                    float v;
                    if (sortMode == ViewSortMode2D::DISTANCE) {
                        const float dx = x - eye.x, dy = y - eye.y;
                        v = std::sqrt(dx * dx + dy * dy);
                    }
                    else { v = sortAxis.x * x + sortAxis.y * y; }
                    key[j] = v;
                }
                l.count[k] = m;
            }
        }

        // 7. 정렬: 등록된 노드의 종류들이 쓰는 순서마다 씬별로 한 번(record 는 훑기만). 쓰지 않는 순서는 지난 결과도 버립니다.
        bool need[2] = { false, false };
        for (const Target& t : targets) {
            for (uint32_t p = 0; p < t.passCount; ++p) {
                const ViewSortOrder o = t.passes[p].sortOrder();
                if (o == ViewSortOrder::FRONT_TO_BACK) { need[0] = true; }
                else if (o == ViewSortOrder::BACK_TO_FRONT) { need[1] = true; }
            }
        }
        for (Link& l : links) {
            if (need[0] || need[1]) {
                const Scene2DBase& sc = *l.scene;
                gathered.clear();
                for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                    const Scene2DBase::Block& b = sc.blocks[k];
                    for (uint32_t j = 0; j < l.count[k]; ++j) {
                        const uint32_t i = l.indices[k][j];
                        const RenderItem2DBase& item = *b.items[i];
                        gathered.pushBack({ l.keys[k][j] + item.getSortBias(), item.getSortPriority(), static_cast<uint8_t>(k), i, &item });
                    }
                }
            }
            if (need[0]) { l.sorted[0].sort(gathered, ViewSortOrder::FRONT_TO_BACK); }
            else { l.sorted[0].clear(); }
            if (need[1]) { l.sorted[1].sort(gathered, ViewSortOrder::BACK_TO_FRONT); }
            else { l.sorted[1].clear(); }
        }

        // 8. 파이프라인: 노드마다 그 타깃 배치로, 노드의 종류마다 보이는 항목의 머티리얼을 준비합니다(record 는 찾기만). 화면 노드는
        //    스왑체인이 아직 없으면(색 NONE) 건너뜁니다. 바로 앞 항목과 같은 머티리얼은 다시 부르지 않습니다.
        for (const Target& t : targets) {
            TargetLayout layout;
            if (t.pass) {
                const RenderPass& rp = t.pass->getPass();
                if (!rp) { continue; }
                layout = rp.targetLayout();
            }
            else {
                layout = t.present->targetLayout();
                if (layout.color[0] == TextureFormat::NONE) { continue; }
            }
            for (uint32_t p = 0; p < t.passCount; ++p) {
                const ScenePass kind = t.passes[p];
                const Material* last = nullptr;
                for (const Link& l : links) {
                    const Scene2DBase& sc = *l.scene;
                    for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                        const Scene2DBase::Block& b = sc.blocks[k];
                        for (uint32_t j = 0; j < l.count[k]; ++j) {
                            const auto* item = b.items[l.indices[k][j]];
                            Material* m = item->passMaterial(kind);
                            if (!m) { continue; }
#ifndef NDEBUG
                            // 메시 꼴과 조리법의 정점 꼴(SceneGeometry::vertexLayout, spec-07b Q2)
                            const MeshVertexLayout& vl = item->getGeometry().vertexLayout;
                            const PipelineCreationOptions* po = vl.empty() ? nullptr : m->passOptions(kind);
                            if (po && !vl.matches(*po)) {
                                YR_DEBUG_ALERT("View2D: 항목 메시의 정점 꼴이 머티리얼 조리법과 다름", kind.index(), uint32_t(vl.stride), po->vertexStride);
                            }
#endif
                            if (m == last) { continue; }
                            m->prepare(kind, layout);
                            last = m;
                        }
                    }
                }
            }
        }
    }

    // ================================================================ Scene2D<Source>

    template<class Source>
    void Scene2D<Source>::execute() {
        ++revision;
        // 1. 대기 목록: 첫 당김 후 구분의 구획 끝에 붙입니다.
        for (size_t p = 0; p < pending.items.size(); ++p) {
            RenderItem2DBase* item = pending.items[p];
            const uint32_t slot = pending.registrationSlot[p];
            RenderItem2DBase::Registration& reg = item->registrations[slot];
            Block& b = blocks[static_cast<uint32_t>(item->motion)];
            const uint32_t i = static_cast<uint32_t>(b.items.size());
            const cmat3 m = static_cast<RenderItem2D<Source>*>(item)->source.getGlobalTransform();
            b.items.pushBack(item);
            b.registrationSlot.pushBack(slot);
            if (boundsType == SceneBounds2D::AABB) {
                b.cx.push(0); b.cy.push(0);
                b.ex.push(0); b.ey.push(0);
            }
            else {
                b.cx.push(0); b.cy.push(0);
                b.r.push(0);
            }
            b.instances.emplaceBack();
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
                const cmat3 m = static_cast<RenderItem2D<Source>*>(b.items[i])->source.getGlobalTransform();
                writeInstance(b, i, *b.items[i], m);
            }
        }

        // 3. SEMI: 마지막으로 쓴 행렬·사용자 값과 메모리가 다를 때만 다시 씀.
        {
            Block& b = blocks[static_cast<uint32_t>(SceneMotion::SEMI)];
            for (uint32_t i = 0; i < b.items.size(); ++i) {
                const cmat3 m = static_cast<RenderItem2D<Source>*>(b.items[i])->source.getGlobalTransform();
                const SceneInstanceData2D& d = b.instances[i];
                if (std::memcmp(&m, &d.model, sizeof(cmat3)) == 0 && std::memcmp(&b.items[i]->userData, &d.user, sizeof(vec4)) == 0) { continue; }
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
                const RenderItem2D<Source>* item = static_cast<const RenderItem2D<Source>*>(b.items[i]);
                bool moved;
                if constexpr (std::is_same_v<Source, TransformTap<2>>) { moved = item->source.isDirty(); }
                else {
                    const cmat3 m = item->source.getGlobalTransform();
                    moved = std::memcmp(&m, &b.instances[i].model, sizeof(cmat3)) != 0;
                }
                if (moved) { YR_DEBUG_ALERT("Scene2D: STATIC 으로 등록한 항목이 움직임(계약 위반)", i); }
            }
        }
#endif

        // 5. 광원(spec-32 HLa, 몸통은 yr_light2d.cpp).
        pullLights();

        // 6. 세트 3.
        upload();
    }

    template class Scene2D<TransformTap<2>>;
    template class Scene2D<TransformRef<2, Affine::TRANSLATE>>;
    template class Scene2D<TransformRef<2, Affine::ROTATE>>;
    template class Scene2D<TransformRef<2, Affine::SCALE>>;
    template class Scene2D<TransformRef<2, Affine::UNIFORM_SCALE>>;
    template class Scene2D<TransformRef<2, Affine::TRANSLATE_ROTATE>>;
    template class Scene2D<TransformRef<2, Affine::TRANSLATE_SCALE>>;
    template class Scene2D<TransformRef<2, Affine::TRANSLATE_UNIFORM_SCALE>>;
    template class Scene2D<TransformRef<2, Affine::ROTATE_SCALE>>;
    template class Scene2D<TransformRef<2, Affine::ROTATE_UNIFORM_SCALE>>;
    template class Scene2D<TransformRef<2, Affine::AFFINE>>;
    template class Scene2D<TransformRef<2, Affine::UNIFORM_SCALE_AFFINE>>;
}
