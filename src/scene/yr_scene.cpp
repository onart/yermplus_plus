#include "yr_scene.h"
#include "yr_cluster.h"
#include "yr_material.h"
#include "yr_probe_gi.h"
#include "yr_ray_shadow_mask.h"
#include "yr_ambient_occlusion.h"
#include "yr_screen_reflection.h"
#include "yr_contact_shadow.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_algorithm.h"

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

        // ================================================================ ViewSortCache

        bool ViewSortCache::less(const Entry& a, const Entry& b) const {
            if (a.priority != b.priority) { return a.priority < b.priority; }
            if (a.key != b.key) { return direction == ViewSortOrder::BACK_TO_FRONT ? a.key > b.key : a.key < b.key; }
            if (a.motion != b.motion) { return a.motion < b.motion; }
            return a.index < b.index;
        }

        void ViewSortCache::clear() {
            sorted.clear();
            valid = false;
        }

        void ViewSortCache::radixSort(Array<Entry>& v) {
            const size_t n = v.size();
            if (n < 2) { return; }
            tmp.resize(n);
            keys.resize(n);
            tmpKeys.resize(n);
            const bool descending = direction == ViewSortOrder::BACK_TO_FRONT;
            for (size_t i = 0; i < n; ++i) {
                uint32_t u;
                std::memcpy(&u, &v[i].key, sizeof(u));
                u = (u & 0x80000000u) ? ~u : (u | 0x80000000u);   // float 의 대소 = 부호 없는 정수의 대소
                if (descending) { u = ~u; }
                keys[i] = (uint64_t(uint16_t(int32_t(v[i].priority) + 32768)) << 32) | u;
            }
            for (uint32_t shift = 0; shift < 48; shift += 8) {
                size_t count[257] = {};
                for (size_t i = 0; i < n; ++i) { ++count[((keys[i] >> shift) & 0xFF) + 1]; }
                if (count[((keys[0] >> shift) & 0xFF) + 1] == n) { continue; }   // 이 자리가 모두 같음
                for (uint32_t b = 0; b < 256; ++b) { count[b + 1] += count[b]; }
                for (size_t i = 0; i < n; ++i) {
                    const size_t d = count[(keys[i] >> shift) & 0xFF]++;
                    tmp[d] = v[i];
                    tmpKeys[d] = keys[i];
                }
                v.swap(tmp);
                keys.swap(tmpKeys);
            }
        }

        void ViewSortCache::sort(const Array<Entry>& entries, ViewSortOrder order) {
            if (order != direction) {   // 다른 순서의 지난 결과는 이어 쓰지 않음
                sorted.clear();
                direction = order;
            }
            valid = true;
            const uint32_t n = static_cast<uint32_t>(entries.size());
            // 1. 이번 항목의 자리 표시.
            for (uint32_t j = 0; j < n; ++j) {
                Array<uint32_t>& m = mark[entries[j].motion];
                if (m.size() <= entries[j].index) { m.resize(size_t(entries[j].index) + 1, 0); }
                m[entries[j].index] = j + 1;
            }
            // 2. 지난 순서에서 이어지는 것(같은 자리에 같은 항목). 가져간 자리는 표시를 지웁니다.
            old.clear();
            for (const Entry& e : sorted) {
                Array<uint32_t>& m = mark[e.motion];
                if (e.index >= m.size() || m[e.index] == 0) { continue; }
                const Entry& now = entries[m[e.index] - 1];
                if (now.item != e.item) { continue; }
                m[e.index] = 0;
                old.pushBack(now);
                if (old.back().key == 0.0f) { old.back().key = 0.0f; }   // -0 → +0
            }
            // 3. 나머지(새로 보이거나 자리가 바뀜)는 모은 순서대로. 남은 표시를 모두 지웁니다.
            fresh.clear();
            for (uint32_t j = 0; j < n; ++j) {
                uint32_t& m = mark[entries[j].motion][entries[j].index];
                if (m == 0) { continue; }
                m = 0;
                fresh.pushBack(entries[j]);
                if (fresh.back().key == 0.0f) { fresh.back().key = 0.0f; }
            }
            // 4. 이어진 것은 삽입 정렬. 옮김이 한도를 넘으면 전부 기수 정렬.
            const size_t budget = size_t(n) * 4 + 64;
            size_t moves = 0;
            for (size_t i = 1; i < old.size() && moves <= budget; ++i) {
                const Entry x = old[i];
                size_t j = i;
                while (j > 0 && less(x, old[j - 1])) {
                    old[j] = old[j - 1];
                    --j;
                    ++moves;
                }
                old[j] = x;
            }
            if (moves > budget) {
                sorted.assign(entries.data(), entries.size());
                for (Entry& e : sorted) { if (e.key == 0.0f) { e.key = 0.0f; } }
                radixSort(sorted);
                return;
            }
            // 5. 나머지를 정렬해 병합.
            if (fresh.size() <= 32) {
                for (size_t i = 1; i < fresh.size(); ++i) {
                    const Entry x = fresh[i];
                    size_t j = i;
                    while (j > 0 && less(x, fresh[j - 1])) {
                        fresh[j] = fresh[j - 1];
                        --j;
                    }
                    fresh[j] = x;
                }
            }
            else { radixSort(fresh); }
            sorted.resize(old.size() + fresh.size());
            // 두 정렬 줄 병합(같으면 old 먼저 — std::merge 와 같음)
            size_t a = 0, b = 0, o = 0;
            while (a < old.size() && b < fresh.size()) { sorted[o++] = less(fresh[b], old[a]) ? fresh[b++] : old[a++]; }
            while (a < old.size()) { sorted[o++] = old[a++]; }
            while (b < fresh.size()) { sorted[o++] = fresh[b++]; }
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

    bool RenderItem3DBase::setRepresentativeColor(const vec3& albedo, const vec3& emissive) {
        const float v[6] = { albedo.x, albedo.y, albedo.z, emissive.x, emissive.y, emissive.z };
        for (float x : v) {
            if (!(x >= 0.0f) || !std::isfinite(x)) { YR_DEBUG_ALERT("RenderItem3D::setRepresentativeColor: 음수이거나 유한하지 않은 성분"); return false; }
        }
        representativeAlbedo = vec4(albedo.x, albedo.y, albedo.z, 1.0f);
        representativeEmissive = vec4(emissive.x, emissive.y, emissive.z, 0.0f);
        hasRepresentative = true;
        return true;
    }

    bool RenderItem3DBase::getRepresentativeColor(vec3* albedo, vec3* emissive) const {
        if (!hasRepresentative) { return false; }
        *albedo = vec3(representativeAlbedo.x, representativeAlbedo.y, representativeAlbedo.z);
        *emissive = vec3(representativeEmissive.x, representativeEmissive.y, representativeEmissive.z);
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

    bool RenderItem3DBase::setPassMaterial(ScenePass kind, Material* m) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem3D::setPassMaterial: 빈 종류"); return false; }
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

    Material* RenderItem3DBase::getPassMaterial(ScenePass kind) const {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem3D::getPassMaterial: 빈 종류"); return nullptr; }
        for (uint32_t i = 0; i < overrideCount; ++i) {
            if (overrides[i].kind == kind.index()) { return overrides[i].material; }
        }
        return nullptr;
    }

    bool RenderItem3DBase::setPassHidden(ScenePass kind, bool hidden) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem3D::setPassHidden: 빈 종류"); return false; }
        const uint16_t bit = static_cast<uint16_t>(1u << kind.index());
        hiddenPasses = static_cast<uint16_t>(hidden ? (hiddenPasses | bit) : (hiddenPasses & ~bit));
        return true;
    }

    Material* RenderItem3DBase::passMaterial(ScenePass kind) const {
        if (!kind.isValid()) { YR_DEBUG_ALERT("RenderItem3D::passMaterial: 빈 종류"); return nullptr; }
        if ((hiddenPasses >> kind.index()) & 1u) { return nullptr; }
        for (uint32_t i = 0; i < overrideCount; ++i) {
            if (overrides[i].kind == kind.index()) { return overrides[i].material; }
        }
        return material;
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

    // ================================================================ SceneLightBase

    SceneLightBase::~SceneLightBase() {
        // 뒤에서부터 빼면 기록을 옮길 일이 없습니다.
        while (registrationCount > 0) {
            const Registration& r = registrations[registrationCount - 1];
            r.scene->removeLightAt(motion, r.pending, r.index);
            --registrationCount;
        }
        if (registrations != inlineRegistrations) { delete[] registrations; }
    }

    bool SceneLightBase::setType(LightType t) {
        if (t != LightType::DIRECTIONAL && t != LightType::POINT && t != LightType::SPOT) {
            YR_DEBUG_ALERT("SceneLight::setType: 종류가 열거형 밖", static_cast<uint32_t>(t));
            return false;
        }
        params.type = static_cast<uint32_t>(t);
        return true;
    }

    bool SceneLightBase::setContactShadow(LightContactShadow mode) {
        if (mode != LightContactShadow::BY_TYPE && mode != LightContactShadow::ON && mode != LightContactShadow::OFF) {
            YR_DEBUG_ALERT("SceneLight::setContactShadow: 열거형 밖", static_cast<uint32_t>(mode));
            return false;
        }
        contactShadow = mode;
        return true;
    }

    bool SceneLightBase::setColor(const vec3& c) {
        if (!(c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f && std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z))) {
            YR_DEBUG_ALERT("SceneLight::setColor: 음수이거나 유한하지 않은 성분");
            return false;
        }
        params.color[0] = c.x; params.color[1] = c.y; params.color[2] = c.z;
        return true;
    }

    bool SceneLightBase::setIntensity(float i) {
        if (!(i >= 0.0f && std::isfinite(i))) { YR_DEBUG_ALERT("SceneLight::setIntensity: 음수이거나 유한하지 않음"); return false; }
        params.intensity = i;
        return true;
    }

    bool SceneLightBase::setRange(float r) {
        if (!(r > 0.0f && std::isfinite(r))) { YR_DEBUG_ALERT("SceneLight::setRange: 0 이하이거나 유한하지 않음"); return false; }
        params.range = r;
        return true;
    }

    bool SceneLightBase::setSpotAngles(float inner, float outer) {
        if (!(inner >= 0.0f && inner <= outer && outer < 1.57079632f)) { YR_DEBUG_ALERT("SceneLight::setSpotAngles: 0 ≤ inner ≤ outer < π/2 가 아님"); return false; }
        params.inner = inner;
        params.outer = outer;
        return true;
    }

    bool SceneLightBase::setShadow(const ShadowSlot* slots, uint32_t count, float normalOffset, float blendWidth) {
        const LightType t = getType();
        const uint32_t most = t == LightType::DIRECTIONAL ? MAX_SHADOW_SLOTS : t == LightType::SPOT ? 1u : 0u;
        if (!slots || count == 0 || count > most) {
            YR_DEBUG_ALERT("SceneLight::setShadow: 칸 수가 종류에 맞지 않음(방향광 1~4, 스폿 1, 점광 없음)", count);
            return false;
        }
        if (!(normalOffset >= 0.0f && std::isfinite(normalOffset) && blendWidth >= 0.0f && std::isfinite(blendWidth))) {
            YR_DEBUG_ALERT("SceneLight::setShadow: 법선 오프셋·섞기 폭이 음수이거나 유한하지 않음");
            return false;
        }
        float lastFar = 0.0f;
        for (uint32_t i = 0; i < count; ++i) {
            const ShadowSlot& c = slots[i];
            for (float e : c.viewProj.entry) {
                if (!std::isfinite(e)) { YR_DEBUG_ALERT("SceneLight::setShadow: 행렬이 유한하지 않음", i); return false; }
            }
            const vec4& r = c.rect;
            if (!(r.x >= 0.0f && r.y >= 0.0f && r.z > 0.0f && r.w > 0.0f && r.x + r.z <= 1.0f && r.y + r.w <= 1.0f)) {
                YR_DEBUG_ALERT("SceneLight::setShadow: 칸 사각형이 0~1 밖이거나 크기 0", i);
                return false;
            }
            if (t == LightType::DIRECTIONAL && !(c.splitFar > lastFar && std::isfinite(c.splitFar))) {
                YR_DEBUG_ALERT("SceneLight::setShadow: splitFar 가 양의 오름차순이 아님", i);
                return false;
            }
            lastFar = c.splitFar;
        }
        for (uint32_t i = 0; i < count; ++i) { shadowSlots[i] = slots[i]; }
        shadowCount = count;
        shadowNormalOffset = normalOffset;
        shadowBlendWidth = blendWidth;
        return true;
    }

    bool SceneLightBase::setMotion(SceneMotion m) {
        if (registrationCount > 0) { YR_DEBUG_ALERT("SceneLight::setMotion: 등록된 동안 움직임 구분을 바꿀 수 없음"); return false; }
        motion = m;
        return true;
    }

    void SceneLightBase::pushRegistration(const Registration& r) {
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

    void SceneLightBase::dropRegistration(uint32_t i) {
        const uint32_t last = uint32_t(registrationCount) - 1;
        if (i != last) {
            registrations[i] = registrations[last];
            const Registration& moved = registrations[i];
            moved.scene->setLightRegistrationSlot(motion, moved.pending, moved.index, i);
        }
        --registrationCount;
    }

    // ================================================================ SceneOccluderBase

    SceneOccluderBase::~SceneOccluderBase() {
        // 뒤에서부터 빼면 기록을 옮길 일이 없습니다.
        while (registrationCount > 0) {
            const Registration& r = registrations[registrationCount - 1];
            r.scene->removeOccluderAt(motion, r.pending, r.index);
            --registrationCount;
        }
        if (registrations != inlineRegistrations) { delete[] registrations; }
    }

    bool SceneOccluderBase::setBox(const vec4& center, const vec4& halfExtent) {
        if (!(std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z)
              && halfExtent.x > 0.0f && halfExtent.y > 0.0f && halfExtent.z > 0.0f
              && std::isfinite(halfExtent.x) && std::isfinite(halfExtent.y) && std::isfinite(halfExtent.z))) {
            YR_DEBUG_ALERT("SceneOccluder::setBox: 유한하지 않거나 반 크기가 0 이하");
            return false;
        }
        params = { { center.x, center.y, center.z }, { halfExtent.x, halfExtent.y, halfExtent.z }, static_cast<uint32_t>(OccluderShape::BOX) };
        return true;
    }

    bool SceneOccluderBase::setQuad(const vec4& center, const vec2& halfSize) {
        if (!(std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z)
              && halfSize.x > 0.0f && halfSize.y > 0.0f && std::isfinite(halfSize.x) && std::isfinite(halfSize.y))) {
            YR_DEBUG_ALERT("SceneOccluder::setQuad: 유한하지 않거나 반 크기가 0 이하");
            return false;
        }
        params = { { center.x, center.y, center.z }, { halfSize.x, halfSize.y, 0.0f }, static_cast<uint32_t>(OccluderShape::QUAD) };
        return true;
    }

    bool SceneOccluderBase::setSphere(const vec4& center, float radius) {
        if (!(std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z) && radius > 0.0f && std::isfinite(radius))) {
            YR_DEBUG_ALERT("SceneOccluder::setSphere: 유한하지 않거나 반지름이 0 이하");
            return false;
        }
        params = { { center.x, center.y, center.z }, { radius, 0.0f, 0.0f }, static_cast<uint32_t>(OccluderShape::SPHERE) };
        return true;
    }

    bool SceneOccluderBase::setMotion(SceneMotion m) {
        if (registrationCount > 0) { YR_DEBUG_ALERT("SceneOccluder::setMotion: 등록된 동안 움직임 구분을 바꿀 수 없음"); return false; }
        motion = m;
        return true;
    }

    void SceneOccluderBase::pushRegistration(const Registration& r) {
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

    void SceneOccluderBase::dropRegistration(uint32_t i) {
        const uint32_t last = uint32_t(registrationCount) - 1;
        if (i != last) {
            registrations[i] = registrations[last];
            const Registration& moved = registrations[i];
            moved.scene->setOccluderRegistrationSlot(motion, moved.pending, moved.index, i);
        }
        --registrationCount;
    }

    // ================================================================ Scene3DBase

    Scene3DBase::Scene3DBase(SceneBounds bounds) : boundsType(bounds) {}

    Scene3DBase::~Scene3DBase() {
        // 항목·빛 쪽 기록만 지웁니다. 같은 항목의 다른 기록이 옮겨지며 이 씬의 역참조를 고칠 수 있으므로 배열은 끝까지 둡니다.
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            Block& b = blocks[k];
            for (size_t i = 0; i < b.items.size(); ++i) { b.items[i]->dropRegistration(b.registrationSlot[i]); }
            LightBlock& lb = lightBlocks[k];
            for (size_t i = 0; i < lb.lights.size(); ++i) { lb.lights[i]->dropRegistration(lb.registrationSlot[i]); }
            OccluderBlock& ob = occluderBlocks[k];
            for (size_t i = 0; i < ob.occluders.size(); ++i) { ob.occluders[i]->dropRegistration(ob.registrationSlot[i]); }
        }
        for (size_t i = 0; i < pending.items.size(); ++i) { pending.items[i]->dropRegistration(pending.registrationSlot[i]); }
        for (size_t i = 0; i < lightPending.lights.size(); ++i) { lightPending.lights[i]->dropRegistration(lightPending.registrationSlot[i]); }
        for (size_t i = 0; i < occluderPending.occluders.size(); ++i) { occluderPending.occluders[i]->dropRegistration(occluderPending.registrationSlot[i]); }
        for (View3D* v : views) { v->dropScene(this); }
        if (accel) { accel->scene = nullptr; }   // 선행 연결은 ExecGraph 소멸자가 끊음
    }

    bool Scene3DBase::addLightItem(SceneLightBase* light) {
        if (!light) { YR_DEBUG_ALERT("Scene3D::addLight: nullptr"); return false; }
        for (uint32_t s = 0; s < light->registrationCount; ++s) {
            if (light->registrations[s].scene == this) { YR_DEBUG_ALERT("Scene3D::addLight: 이미 이 씬에 등록된 빛"); return false; }
        }
        if (light->registrationCount == UINT16_MAX) { YR_DEBUG_ALERT("Scene3D::addLight: 한 빛의 등록 수 한도"); return false; }
        const uint32_t index = static_cast<uint32_t>(lightPending.lights.size());
        const uint32_t slot = light->registrationCount;
        lightPending.lights.pushBack(light);
        lightPending.registrationSlot.pushBack(slot);
        light->pushRegistration({ this, index, true });
        return true;
    }

    void Scene3DBase::removeLightItem(SceneLightBase* light) {
        if (light) {
            for (uint32_t s = 0; s < light->registrationCount; ++s) {
                const SceneLightBase::Registration r = light->registrations[s];
                if (r.scene != this) { continue; }
                removeLightAt(light->motion, r.pending, r.index);
                light->dropRegistration(s);
                return;
            }
        }
        YR_DEBUG_ALERT("Scene3D::removeLight: 이 씬에 등록되지 않은 빛");
    }

    void Scene3DBase::removeLightAt(SceneMotion motion, bool isPending, uint32_t i) {
        if (isPending) {
            const uint32_t last = static_cast<uint32_t>(lightPending.lights.size() - 1);
            if (i != last) {
                lightPending.lights[i] = lightPending.lights[last];
                lightPending.registrationSlot[i] = lightPending.registrationSlot[last];
                lightPending.lights[i]->registrations[lightPending.registrationSlot[i]].index = i;
            }
            lightPending.lights.popBack();
            lightPending.registrationSlot.popBack();
            return;
        }
        // 빛 블록은 보기 갱신 때의 사본이라 revision 은 그대로 둡니다(항목 컬링 결과를 무효로 하지 않음).
        LightBlock& b = lightBlocks[static_cast<uint32_t>(motion)];
        const uint32_t last = static_cast<uint32_t>(b.lights.size() - 1);
        if (i != last) {
            b.lights[i] = b.lights[last];
            b.registrationSlot[i] = b.registrationSlot[last];
            b.lights[i]->registrations[b.registrationSlot[i]].index = i;
            b.data[i] = b.data[last];
            b.models[i] = b.models[last];
            b.params[i] = b.params[last];
        }
        b.lights.popBack();
        b.registrationSlot.popBack();
        b.data.popBack();
        b.models.popBack();
        b.params.popBack();
        b.cx.swapRemove(i); b.cy.swapRemove(i); b.cz.swapRemove(i);
        b.r.swapRemove(i);
    }

    void Scene3DBase::setLightRegistrationSlot(SceneMotion motion, bool isPending, uint32_t i, uint32_t slot) {
        if (isPending) { lightPending.registrationSlot[i] = slot; }
        else { lightBlocks[static_cast<uint32_t>(motion)].registrationSlot[i] = slot; }
    }

    void Scene3DBase::writeLight(LightBlock& b, uint32_t i, const SceneLightBase& light, const cmat4& m) {
        const SceneLightBase::Params& p = light.params;
        // 방향은 +Z 축. 길이가 0(크기 0)이거나 유한하지 않으면 +Z 로 둡니다.
        vec4 dir(m.entry[8], m.entry[9], m.entry[10], 0.0f);
        const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        if (len > 0.0f && std::isfinite(len)) { dir = vec4(dir.x / len, dir.y / len, dir.z / len, 0.0f); }
        else { dir = vec4(0.0f, 0.0f, 1.0f, 0.0f); }
        const vec4 pos(m.entry[12], m.entry[13], m.entry[14], 1.0f);
        const LightType type = static_cast<LightType>(p.type);
        SceneLightData& d = b.data[i];
        d.positionRange = vec4(pos.x, pos.y, pos.z, p.range);
        d.directionType = vec4(dir.x, dir.y, dir.z, float(p.type));
        d.colorIntensity = vec4(p.color[0], p.color[1], p.color[2], p.intensity);
        d.spot = vec4(std::cos(p.inner), std::cos(p.outer), -1.0f, 0.0f);   // 그림자 칸은 보기가 채움
        b.models[i] = m;
        b.params[i] = p;
        if (type == LightType::DIRECTIONAL) {
            b.cx[i] = 0.0f; b.cy[i] = 0.0f; b.cz[i] = 0.0f; b.r[i] = 0.0f;
        }
        else if (type == LightType::POINT) {
            b.cx[i] = pos.x; b.cy[i] = pos.y; b.cz[i] = pos.z; b.r[i] = p.range;
        }
        else {
            // 비추는 곳(꼭짓점 pos 에서 거리 range 이하, 축 dir 과의 각 outer 이하)을 감싸는 구. 테두리 원은 축 거리 range cos,
            // 반지름 range sin 입니다. 반각 45° 이하면 꼭짓점과 테두리 원을 지나는 구(중심 range / (2 cos), 반지름 같음),
            // 넘으면 테두리 원의 구(중심 range cos, 반지름 range sin). 둘 다 축 끝(거리 range)을 품습니다.
            const float c = std::cos(p.outer);
            float t, radius;
            if (p.outer <= 0.785398163f) { t = p.range / (2.0f * c); radius = t; }
            else { t = p.range * c; radius = p.range * std::sin(p.outer); }
            b.cx[i] = pos.x + dir.x * t; b.cy[i] = pos.y + dir.y * t; b.cz[i] = pos.z + dir.z * t; b.r[i] = radius;
        }
    }

    Scene3DBase::LightView Scene3DBase::lights(SceneMotion motion) const {
        const LightBlock& b = lightBlocks[static_cast<uint32_t>(motion)];
        LightView v{};
        v.cx = b.cx.data(); v.cy = b.cy.data(); v.cz = b.cz.data(); v.r = b.r.data();
        v.data = b.data.data();
        v.lights = b.lights.data();
        v.count = static_cast<uint32_t>(b.lights.size());
        return v;
    }

    bool Scene3DBase::addOccluderItem(SceneOccluderBase* occluder) {
        if (!occluder) { YR_DEBUG_ALERT("Scene3D::addOccluder: nullptr"); return false; }
        for (uint32_t s = 0; s < occluder->registrationCount; ++s) {
            if (occluder->registrations[s].scene == this) { YR_DEBUG_ALERT("Scene3D::addOccluder: 이미 이 씬에 등록된 가리개"); return false; }
        }
        if (occluder->registrationCount == UINT16_MAX) { YR_DEBUG_ALERT("Scene3D::addOccluder: 한 가리개의 등록 수 한도"); return false; }
        const uint32_t index = static_cast<uint32_t>(occluderPending.occluders.size());
        const uint32_t slot = occluder->registrationCount;
        occluderPending.occluders.pushBack(occluder);
        occluderPending.registrationSlot.pushBack(slot);
        occluder->pushRegistration({ this, index, true });
        return true;
    }

    void Scene3DBase::removeOccluderItem(SceneOccluderBase* occluder) {
        if (occluder) {
            for (uint32_t s = 0; s < occluder->registrationCount; ++s) {
                const SceneOccluderBase::Registration r = occluder->registrations[s];
                if (r.scene != this) { continue; }
                removeOccluderAt(occluder->motion, r.pending, r.index);
                occluder->dropRegistration(s);
                return;
            }
        }
        YR_DEBUG_ALERT("Scene3D::removeOccluder: 이 씬에 등록되지 않은 가리개");
    }

    void Scene3DBase::removeOccluderAt(SceneMotion motion, bool isPending, uint32_t i) {
        if (isPending) {
            const uint32_t last = static_cast<uint32_t>(occluderPending.occluders.size() - 1);
            if (i != last) {
                occluderPending.occluders[i] = occluderPending.occluders[last];
                occluderPending.registrationSlot[i] = occluderPending.registrationSlot[last];
                occluderPending.occluders[i]->registrations[occluderPending.registrationSlot[i]].index = i;
            }
            occluderPending.occluders.popBack();
            occluderPending.registrationSlot.popBack();
            return;
        }
        // 가리개는 보기 갱신 안에서만 읽으므로 revision 은 그대로 둡니다(항목 컬링 결과를 무효로 하지 않음).
        OccluderBlock& b = occluderBlocks[static_cast<uint32_t>(motion)];
        const uint32_t last = static_cast<uint32_t>(b.occluders.size() - 1);
        if (i != last) {
            b.occluders[i] = b.occluders[last];
            b.registrationSlot[i] = b.registrationSlot[last];
            b.occluders[i]->registrations[b.registrationSlot[i]].index = i;
            b.data[i] = b.data[last];
            b.models[i] = b.models[last];
            b.params[i] = b.params[last];
        }
        b.occluders.popBack();
        b.registrationSlot.popBack();
        b.data.popBack();
        b.models.popBack();
        b.params.popBack();
        b.cx.swapRemove(i); b.cy.swapRemove(i); b.cz.swapRemove(i);
        b.ex.swapRemove(i); b.ey.swapRemove(i); b.ez.swapRemove(i);
    }

    void Scene3DBase::setOccluderRegistrationSlot(SceneMotion motion, bool isPending, uint32_t i, uint32_t slot) {
        if (isPending) { occluderPending.registrationSlot[i] = slot; }
        else { occluderBlocks[static_cast<uint32_t>(motion)].registrationSlot[i] = slot; }
    }

    void Scene3DBase::writeOccluder(OccluderBlock& b, uint32_t i, const SceneOccluderBase& occluder, const cmat4& m) {
        const SceneOccluderBase::Params& p = occluder.params;
        const float* e = m.entry;
        // 열 0·1·2 가 선형 부분, 12~14 가 이동입니다.
        const vec4 c0(e[0], e[1], e[2], 0.0f), c1(e[4], e[5], e[6], 0.0f), c2(e[8], e[9], e[10], 0.0f);
        const vec4 center(c0.x * p.center[0] + c1.x * p.center[1] + c2.x * p.center[2] + e[12],
                          c0.y * p.center[0] + c1.y * p.center[1] + c2.y * p.center[2] + e[13],
                          c0.z * p.center[0] + c1.z * p.center[1] + c2.z * p.center[2] + e[14], 0.0f);
        SceneOccluderData& d = b.data[i];
        const OccluderShape shape = static_cast<OccluderShape>(p.shape);
        d.shape = shape;
        d.center = center;
        d.axisX = d.axisY = d.axisZ = vec4(0.0f, 0.0f, 0.0f, 0.0f);
        float ex = 0.0f, ey = 0.0f, ez = 0.0f;
        if (shape == OccluderShape::BOX || shape == OccluderShape::QUAD) {
            // 반 축 = 열 × 반 크기(사각형은 z 축 없음). 감싸는 상자의 반 크기는 축 절대값의 합.
            d.axisX = vec4(c0.x * p.extent[0], c0.y * p.extent[0], c0.z * p.extent[0], 0.0f);
            d.axisY = vec4(c1.x * p.extent[1], c1.y * p.extent[1], c1.z * p.extent[1], 0.0f);
            if (shape == OccluderShape::BOX) { d.axisZ = vec4(c2.x * p.extent[2], c2.y * p.extent[2], c2.z * p.extent[2], 0.0f); }
            ex = std::fabs(d.axisX.x) + std::fabs(d.axisY.x) + std::fabs(d.axisZ.x);
            ey = std::fabs(d.axisX.y) + std::fabs(d.axisY.y) + std::fabs(d.axisZ.y);
            ez = std::fabs(d.axisX.z) + std::fabs(d.axisY.z) + std::fabs(d.axisZ.z);
        }
        else if (shape == OccluderShape::SPHERE) {
            // 안쪽 반지름 = r × 선형 부분의 최소 특잇값(타원체 안에 드는 가장 큰 구). G = LᵀL 의 가장 작은 고윳값을 대칭 3×3 닫힌 꼴
            // (삼각함수, double)로 구하고, 반올림에 대비해 가장 큰 고윳값의 1e-9 배를 빼 안쪽으로 둡니다.
            const double a0[3] = { c0.x, c0.y, c0.z }, a1[3] = { c1.x, c1.y, c1.z }, a2[3] = { c2.x, c2.y, c2.z };
            const double g00 = a0[0] * a0[0] + a0[1] * a0[1] + a0[2] * a0[2], g11 = a1[0] * a1[0] + a1[1] * a1[1] + a1[2] * a1[2];
            const double g22 = a2[0] * a2[0] + a2[1] * a2[1] + a2[2] * a2[2];
            const double g01 = a0[0] * a1[0] + a0[1] * a1[1] + a0[2] * a1[2], g02 = a0[0] * a2[0] + a0[1] * a2[1] + a0[2] * a2[2];
            const double g12 = a1[0] * a2[0] + a1[1] * a2[1] + a1[2] * a2[2];
            const double q = (g00 + g11 + g22) / 3.0;
            const double off = g01 * g01 + g02 * g02 + g12 * g12;
            const double p2 = (g00 - q) * (g00 - q) + (g11 - q) * (g11 - q) + (g22 - q) * (g22 - q) + 2.0 * off;
            double lmin = q, lmax = q;
            if (p2 > 0.0) {
                const double pp = std::sqrt(p2 / 6.0);
                const double b00 = (g00 - q) / pp, b11 = (g11 - q) / pp, b22 = (g22 - q) / pp, b01 = g01 / pp, b02 = g02 / pp, b12 = g12 / pp;
                const double detB = b00 * (b11 * b22 - b12 * b12) - b01 * (b01 * b22 - b12 * b02) + b02 * (b01 * b12 - b11 * b02);
                const double phi = std::acos(yr::clamp(detB * 0.5, -1.0, 1.0)) / 3.0;
                lmax = q + 2.0 * pp * std::cos(phi);
                lmin = q + 2.0 * pp * std::cos(phi + 2.0943951023931957);
            }
            const double l = lmin - 1e-9 * std::fabs(lmax);
            const double r = l > 0.0 ? double(p.extent[0]) * std::sqrt(l) : 0.0;
            d.center.w = std::isfinite(r) ? float(r * (1.0 - 1e-7)) : 0.0f;   // float 로 내릴 때 올림되지 않게
            ex = ey = ez = d.center.w;
        }
        else {
            YR_DEBUG_ALERT("Scene3D: 가리개 모양이 열거형 밖이거나 아직 없는 MESH", p.shape);   // 설정 함수가 없어 올 수 없음
        }
        b.cx[i] = center.x; b.cy[i] = center.y; b.cz[i] = center.z;
        b.ex[i] = ex; b.ey[i] = ey; b.ez[i] = ez;
        b.models[i] = m;
        b.params[i] = p;
    }

    Scene3DBase::OccluderView Scene3DBase::occluders(SceneMotion motion) const {
        const OccluderBlock& b = occluderBlocks[static_cast<uint32_t>(motion)];
        OccluderView v{};
        v.cx = b.cx.data(); v.cy = b.cy.data(); v.cz = b.cz.data();
        v.ex = b.ex.data(); v.ey = b.ey.data(); v.ez = b.ez.data();
        v.data = b.data.data();
        v.occluders = b.occluders.data();
        v.count = static_cast<uint32_t>(b.occluders.size());
        return v;
    }

    void Scene3DBase::setAmbient(const vec3& sky, const vec3& ground) {
        const float v[6] = { sky.x, sky.y, sky.z, ground.x, ground.y, ground.z };
        for (float f : v) {
            if (!(f >= 0.0f && std::isfinite(f))) { YR_DEBUG_ALERT("Scene3D::setAmbient: 음수이거나 유한하지 않은 성분"); return; }
        }
        ambientSky = vec4(sky.x, sky.y, sky.z, 0.0f);
        ambientGround = vec4(ground.x, ground.y, ground.z, 0.0f);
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
        pending.items.pushBack(item);
        pending.registrationSlot.pushBack(slot);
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
            b.records[i] = b.records[last];
            b.records[i].ids.y = i;
            if (motion == SceneMotion::SEMI) { markSlot(b, i); }   // 옮겨진 칸을 다시 올림
        }
        b.items.popBack();
        b.registrationSlot.popBack();
        b.instances.popBack();
        b.records.popBack();
        if (motion == SceneMotion::STATIC) { b.stale = true; b.recordStale = true; }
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
        b.dirtySlots.pushBack(i);
    }

    void Scene3DBase::reserve(SceneMotion motion, uint32_t count) {
        Block& b = blocks[static_cast<uint32_t>(motion)];
        if (count > b.reserved) { b.reserved = count; }
    }

    void Scene3DBase::writeInstance(Block& b, uint32_t i, const RenderItem3DBase& item, const cmat4& m, bool fresh) {
        SceneInstanceData& d = b.instances[i];
        d.model = m;
        if (!m.normalMatrix(&d.normal)) { std::memset(&d.normal, 0, sizeof(d.normal)); }
        d.user = item.userData;
        // 인스턴스 저장 버퍼 칸(spec-09a RT1): 3×4 행 우선, 지난 행렬은 이 칸이 마지막으로 쓴 행렬(새 칸이면 지금 행렬).
        SceneInstanceRecord& r = b.records[i];
        for (int row = 0; row < 3; ++row) {
            r.prevWorld[row] = fresh ? vec4(m.entry[row], m.entry[4 + row], m.entry[8 + row], m.entry[12 + row]) : r.world[row];
            r.world[row] = vec4(m.entry[row], m.entry[4 + row], m.entry[8 + row], m.entry[12 + row]);
            d.prevModel[row] = r.prevWorld[row];   // 세트 3 의 지난 model(spec-09c RT4a)도 같은 규칙
        }
        r.ids = uvec4(static_cast<uint32_t>(item.motion), i, static_cast<uint32_t>(item.geometry.kind), 0u);
        if (item.hasRepresentative) {
            r.albedo = item.representativeAlbedo;
            r.emissive = item.representativeEmissive;
        }
        else {
            vec3 albedo(0, 0, 0), emissive(0, 0, 0);
            if (!item.material || !item.material->getRepresentativeColor(&albedo, &emissive)) { albedo = vec3(0, 0, 0); emissive = vec3(0, 0, 0); }
            r.albedo = vec4(albedo.x, albedo.y, albedo.z, 1.0f);
            r.emissive = vec4(emissive.x, emissive.y, emissive.z, 0.0f);
        }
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
        // 인스턴스 저장 버퍼(저장 버퍼가 있는 백엔드만, 끝에서 uploadRecords)는 세트 3 과 같은 SEMI 칸을 올리므로, 세트 3 이 비우기 전에
        // 정렬된 사본을 둡니다.
        const bool records = Graphics::supports(GfxFeature::STORAGE_BUFFER);
        if (records) {
            const Block& semi = blocks[static_cast<uint32_t>(SceneMotion::SEMI)];
            recordDirty.assign(semi.dirtySlots.data(), semi.dirtySlots.size());
            yr::sort(recordDirty.begin(), recordDirty.end());
        }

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
                o.size = sizeof(SceneInstanceData);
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
        if (records) { uploadRecords(); }
        if (accel) { accel->gather(); }   // 머리말 "광선": 인스턴스 저장 버퍼 칸 번호가 정해진 뒤
    }

    void Scene3DBase::uploadRecords() {
        // 구획 용량: 모자라면 max(필요, 두 배)로 늘리고 버퍼를 새로 만들어 모든 구획을 통째로 올립니다(구획 시작이 바뀜).
        uint32_t need[SCENE_MOTION_COUNT];
        bool grow = !recordBuffer;
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            const Block& b = blocks[k];
            need[k] = yr::max(static_cast<uint32_t>(b.items.size()), k == 0 ? 0u : b.reserved);
            if (need[k] > b.recordCapacity) { grow = true; }
        }
        uint32_t total = 0;
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { total += need[k]; }
        if (grow && total == 0) {
            // 칸이 없으면 버퍼를 만들지 않습니다(빈 핸들).
            recordBuffer = StorageBuffer();
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { blocks[k].recordCapacity = 0; recordBase[k] = 0; blocks[k].recordStale = false; }
            return;
        }
        if (grow) {
            uint32_t cap[SCENE_MOTION_COUNT];
            uint32_t sum = 0;
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                cap[k] = need[k] > blocks[k].recordCapacity ? yr::max(need[k], blocks[k].recordCapacity * 2) : blocks[k].recordCapacity;
                sum += cap[k];
            }
            StorageBufferCreationOptions o;
            o.size = static_cast<uint32_t>(sizeof(SceneInstanceRecord)) * sum;
            o.count = 1;
            o.dynamic = false;
            o.writable = false;
            o.fixed = false;
            StorageBuffer buffer = Graphics::createStorageBuffer(o);
            if (!buffer) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !recordAlerted) {
                    YR_DEBUG_ALERT("Scene3D: 인스턴스 저장 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    recordAlerted = true;
                }
                recordBuffer = StorageBuffer();
                for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { blocks[k].recordCapacity = 0; recordBase[k] = 0; }
                return;
            }
            recordBuffer = buffer;
            uint32_t base = 0;
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                Block& b = blocks[k];
                b.recordCapacity = cap[k];
                recordBase[k] = base;
                base += cap[k];
                const uint32_t n = static_cast<uint32_t>(b.records.size());
                if (n) { recordBuffer.update(b.records.data(), 0, recordBase[k] * static_cast<uint32_t>(sizeof(SceneInstanceRecord)), n * static_cast<uint32_t>(sizeof(SceneInstanceRecord))); }
                b.recordStale = false;
            }
            return;
        }
        // 같은 버퍼: STATIC 은 등록·해제가 있던 갱신에 구획 전부, DYNAMIC 은 매 갱신 전부, SEMI 는 세트 3 과 같은 칸(upload 가 dirtySlots 를
        // 비우기 전에 recordDirty 로 옮겨 둠).
        const uint32_t stride = static_cast<uint32_t>(sizeof(SceneInstanceRecord));
        for (uint32_t k = 0; k < 2; ++k) {
            Block& b = blocks[k];
            const uint32_t n = static_cast<uint32_t>(b.records.size());
            if (k == 0 && !b.recordStale) { continue; }
            if (n) { recordBuffer.update(b.records.data(), 0, recordBase[k] * stride, n * stride); }
            b.recordStale = false;
        }
        Block& b = blocks[static_cast<uint32_t>(SceneMotion::SEMI)];
        const uint32_t n = static_cast<uint32_t>(b.records.size());
        const size_t count = recordDirty.size();
        for (size_t j = 0; j < count && recordDirty[j] < n;) {
            const uint32_t first = recordDirty[j];
            uint32_t last = first;
            while (++j < count && recordDirty[j] == last + 1 && recordDirty[j] < n) { last = recordDirty[j]; }
            recordBuffer.update(&b.records[first], 0, (recordBase[2] + first) * stride, (last - first + 1) * stride);
        }
    }

    // ================================================================ ScenePass

    ScenePass ScenePass::create(ViewSortOrder order) {
        static uint32_t created = 0;
        if (order != ViewSortOrder::NONE && order != ViewSortOrder::FRONT_TO_BACK && order != ViewSortOrder::BACK_TO_FRONT) {
            YR_DEBUG_ALERT("ScenePass::create: 정렬 순서가 열거형 밖", static_cast<uint32_t>(order));
            return {};
        }
        if (created >= SCENE_PASS_MAX) { YR_DEBUG_ALERT("ScenePass::create: 종류가 상한을 넘음", SCENE_PASS_MAX); return {}; }
        return ScenePass(static_cast<uint8_t>(created++), order);
    }

    // ================================================================ View3D

    View3D::View3D() : zFar(std::numeric_limits<float>::infinity()) {}

    View3D::~View3D() {
        if (probeGI) { probeGI->view = nullptr; }
        if (rayShadowMask) { rayShadowMask->view = nullptr; }
        if (ambientOcclusion) { ambientOcclusion->view = nullptr; }
        if (screenSpaceReflection) { screenSpaceReflection->view = nullptr; }
        if (contactShadow) { contactShadow->view = nullptr; }
        // 그래프 연결(씬 선행·노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 그래프 연결이 아니라 여기서 비웁니다.
        for (Link& l : links) {
            Array<View3D*>& v = l.scene->views;
            v.erase(yr::find(v.begin(), v.end(), this));
        }
        for (const Target& t : targets) {
            if (!hasSuccessor(t.graph)) { continue; }   // 노드가 먼저 소멸함(또는 윗단이 키를 덮어씀): 건드리지 않음
            if (t.pass && t.pass->getRecorder() == this) { t.pass->setRecorder(nullptr); }
            if (t.present && t.present->getRecorder() == this) { t.present->setRecorder(nullptr); }
            if (t.subpass && t.subpass->getRecorder() == this) { t.subpass->setRecorder(nullptr); }
        }
    }

    void View3D::setEnabled(bool on) {
        enabled = on;
        freeze(!on);
        if (on) { return; }
        // 얼면 실행이 없으므로 목록을 여기서 비웁니다(낡은 목록으로 그리지 않게).
        for (Link& l : links) {
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { l.count[k] = 0; }
            l.sorted[0].invalidate();
            l.sorted[1].invalidate();
            l.lights.counts = uvec4(0, 0, 0, 0);
        }
    }

    void View3D::setPerspective(float fovY_, float zNear_, float zFar_) {
        if (!(fovY_ > 0.0f && fovY_ < 3.14159265f && zNear_ > 0.0f && zFar_ > zNear_)) {
            YR_DEBUG_ALERT("View3D::setPerspective: 잘못된 인자");
            return;
        }
        fovY = fovY_; zNear = zNear_; zFar = zFar_;
        perspectiveMode = true;
        matrixMode = false;
    }

    void View3D::setOrthographic(float height, float zNear_, float zFar_) {
        if (!(height > 0.0f && zFar_ > zNear_ && std::isfinite(height) && std::isfinite(zNear_) && std::isfinite(zFar_))) {
            YR_DEBUG_ALERT("View3D::setOrthographic: 잘못된 인자");
            return;
        }
        orthoHeight = height; zNear = zNear_; zFar = zFar_;
        perspectiveMode = false;
        matrixMode = false;
    }

    void View3D::setProjectionMatrix(const cmat4& m) {
        for (float e : m.entry) {
            if (!std::isfinite(e)) { YR_DEBUG_ALERT("View3D::setProjectionMatrix: 유한하지 않은 성분"); return; }
        }
        projectionMatrix = m;
        matrixMode = true;
    }

    void View3D::setShadowAtlas(const Texture* depth) {
        shadowAtlas = depth ? *depth : Texture();
    }

    bool View3D::setOcclusionResolution(uint32_t width, uint32_t height) {
        if (width == 0 || height == 0 || width > OcclusionBuffer::MAX_SIZE || height > OcclusionBuffer::MAX_SIZE) {
            YR_DEBUG_ALERT("View3D::setOcclusionResolution: 크기가 0 이거나 상한을 넘음", width, height);
            return false;
        }
        occlusionWidth = width;
        occlusionHeight = height;
        return true;
    }

    bool View3D::setOcclusionMinSize(float ratio) {
        if (!(ratio >= 0.0f && std::isfinite(ratio))) { YR_DEBUG_ALERT("View3D::setOcclusionMinSize: 음수이거나 유한하지 않음"); return false; }
        occlusionMinSize = ratio;
        return true;
    }

    bool View3D::setLightClustersEnabled(bool on) {
        if (on && !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
            // 기능 확인용 호출도 정상이라 멈추지 않고 남기기만 합니다(있을 수 없는 상태가 아님).
            LOGWITH("View3D::setLightClustersEnabled: 저장 버퍼가 없는 백엔드(또는 디바이스 전) — 켜지 않음");
            return false;
        }
        lightClustersEnabled = on;
        return true;
    }

    bool View3D::setLightClusterGrid(uint32_t tilePixels, uint32_t slices, float depthNear, float depthFar) {
        if (tilePixels == 0 || slices == 0 || !(depthNear > 0.0f) || !(depthFar > depthNear) || !std::isfinite(depthFar)) {
            YR_DEBUG_ALERT("View3D::setLightClusterGrid: 잘못된 격자", tilePixels, slices, depthNear, depthFar);
            return false;
        }
        clusterTile = tilePixels;
        clusterSlices = slices;
        clusterNear = depthNear;
        clusterFar = depthFar;
        return true;
    }

    bool View3D::setLightClusterLimits(uint32_t sceneLights, uint32_t perCluster) {
        if (sceneLights < SCENE_LIGHT_MAX || perCluster == 0) {
            YR_DEBUG_ALERT("View3D::setLightClusterLimits: 씬 상한 < SCENE_LIGHT_MAX 이거나 클러스터 상한 0", sceneLights, perCluster);
            return false;
        }
        clusterSceneLimit = sceneLights;
        clusterMax = perCluster;
        return true;
    }

    const Array<uint32_t>& View3D::lightClusterSlot(uint32_t slot) const {
        static const Array<uint32_t> empty;
        return slot < clusterWords.size() ? clusterWords[slot] : empty;
    }

    void View3D::setProbeGI(ProbeGI* p) {
        if (p == probeGI) { return; }
        if (probeGI) { probeGI->view = nullptr; }
        if (p && p->view) { p->view->setProbeGI(nullptr); }
        probeGI = p;
        if (p) { p->view = this; }
        probeSet = ShaderResourceSet();
        for (const detail::GfxObject*& h : probeHandles) { h = nullptr; }
        probeRayMaskSet = ShaderResourceSet();
        for (const detail::GfxObject*& h : probeRayMaskHandles) { h = nullptr; }
        for (ShaderResourceSet& set : screenSets[1]) { set = ShaderResourceSet(); }
        std::memset(screenHandles[1], 0, sizeof(screenHandles[1]));
    }

    void View3D::setAmbientOcclusion(AmbientOcclusion* a) {
        if (a == ambientOcclusion) { return; }
        if (ambientOcclusion) { ambientOcclusion->view = nullptr; }
        if (a && a->view) { a->view->setAmbientOcclusion(nullptr); }
        ambientOcclusion = a;
        if (a) { a->view = this; }
        for (uint32_t pi = 0; pi < 2; ++pi) { for (ShaderResourceSet& set : screenSets[pi]) { set = ShaderResourceSet(); } }
        std::memset(screenHandles, 0, sizeof(screenHandles));
    }

    void View3D::setScreenSpaceReflection(ScreenSpaceReflection* r) {
        if (r == screenSpaceReflection) { return; }
        if (screenSpaceReflection) { screenSpaceReflection->view = nullptr; }
        if (r && r->view) { r->view->setScreenSpaceReflection(nullptr); }
        screenSpaceReflection = r;
        if (r) { r->view = this; }
        for (uint32_t pi = 0; pi < 2; ++pi) { for (ShaderResourceSet& set : screenSets[pi]) { set = ShaderResourceSet(); } }
        std::memset(screenHandles, 0, sizeof(screenHandles));
    }

    void View3D::setContactShadow(ContactShadow* c) {
        if (c == contactShadow) { return; }
        if (contactShadow) { contactShadow->view = nullptr; }
        if (c && c->view) { c->view->setContactShadow(nullptr); }
        contactShadow = c;
        if (c) { c->view = this; }
        contactAlerted = false;
        for (uint32_t pi = 0; pi < 2; ++pi) { for (ShaderResourceSet& set : screenSets[pi]) { set = ShaderResourceSet(); } }
        std::memset(screenHandles, 0, sizeof(screenHandles));
    }

    const ShaderResourceSet& View3D::screenSpaceViewSet(BitFlags<LitScreenSpace> effects, bool probes) const noexcept {
        static const ShaderResourceSet none;
        const uint32_t bits = effects.bits();
        return bits >= 1u && bits <= 7u ? screenSets[probes ? 1 : 0][bits - 1u] : none;
    }

    void View3D::setRayShadowMask(RayShadowMask* m) {
        if (m == rayShadowMask) { return; }
        if (rayShadowMask) { rayShadowMask->view = nullptr; }
        if (m && m->view) { m->view->setRayShadowMask(nullptr); }
        rayShadowMask = m;
        if (m) { m->view = this; }
        rayMaskSet = rayMaskClusterSet = probeRayMaskSet = ShaderResourceSet();
        for (const detail::GfxObject*& h : rayMaskHandles) { h = nullptr; }
        for (const detail::GfxObject*& h : rayMaskClusterHandles) { h = nullptr; }
        for (const detail::GfxObject*& h : probeRayMaskHandles) { h = nullptr; }
    }

    const ShaderResourceSet& View3D::rayQueryViewSet(uint32_t sceneIndex) const {
        static const ShaderResourceSet empty;
        if (sceneIndex >= links.size()) { YR_DEBUG_ALERT("View3D::rayQueryViewSet: 씬 번호가 범위 밖", sceneIndex); return empty; }
        return links[sceneIndex].rayQuerySet;
    }

    void View3D::setSortMode(ViewSortMode mode, const vec3& axis) {
        if (mode == ViewSortMode::AXIS) {
            const float len = axis.length();
            if (!(len > 0.0f) || !std::isfinite(len)) { YR_DEBUG_ALERT("View3D::setSortMode: 축이 0 이거나 유한하지 않음"); return; }
            sortAxis = vec4(axis.x / len, axis.y / len, axis.z / len, 0.0f);
        }
        sortMode = mode;
    }

    void View3D::setExposure(float e) {
        if (!(e > 0.0f && std::isfinite(e))) { YR_DEBUG_ALERT("View3D::setExposure: 0 이하이거나 유한하지 않음"); return; }
        exposure = e;
    }

    bool View3D::setJitter(bool on, uint32_t samples) {
        if (samples < 1 || samples > 64) { YR_DEBUG_ALERT("View3D::setJitter: 표본 수는 1 ~ 64", samples); return false; }
        if (on && maxTargetSamples() > 1) {   // 조합 거절(spec-09c Q13): 윗단이 지터·MSAA 중 하나를 고름
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEMPORAL_MULTISAMPLE);
            return false;
        }
        if (on && !jitterOn) { jitterIndex = 0; }   // 켤 때마다 수열 처음부터
        jitterOn = on;
        jitterCount = samples;
        return true;
    }

    uint32_t View3D::maxTargetSamples() const {
        uint32_t most = 1;
        for (const Target& t : targets) {
            if (!hasSuccessor(t.graph)) { continue; }   // 소멸한 노드(다음 갱신이 목록에서 뺌)
            uint32_t n = 1;
            if (t.pass || t.subpass) {
                const RenderPass rp = t.pass ? t.pass->getPass() : t.subpass->getChain().pass(t.subpass->getSubpass());
                if (rp) { n = rp.targetLayout().samples; }
            }
            else { n = t.present->targetLayout().samples; }
            most = yr::max(most, n);
        }
        return most;
    }

    void View3D::setToneMapCurve(ToneMapCurve c) {
        if (c != ToneMapCurve::ACES && c != ToneMapCurve::REINHARD && c != ToneMapCurve::NONE) {
            YR_DEBUG_ALERT("View3D::setToneMapCurve: 곡선이 열거형 밖", static_cast<uint32_t>(c));
            return;
        }
        toneMapCurve = c;
    }

    bool View3D::addScene(Scene3DBase* scene) {
        if (!scene) { YR_DEBUG_ALERT("View3D::addScene: nullptr"); return false; }
        for (const Link& l : links) {
            if (l.scene == scene) { YR_DEBUG_ALERT("View3D::addScene: 이미 있는 씬"); return false; }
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

    void View3D::removeScene(Scene3DBase* scene) {
        for (const Link& l : links) {
            if (l.scene != scene) { continue; }
            Array<View3D*>& v = scene->views;
            v.erase(yr::find(v.begin(), v.end(), this));
            dropScene(scene);
            return;
        }
        YR_DEBUG_ALERT("View3D::removeScene: 보고 있지 않은 씬");
    }

    void View3D::dropScene(Scene3DBase* scene) {
        for (size_t i = 0; i < links.size(); ++i) {
            if (links[i].scene != scene) { continue; }
            links.erase(links.begin() + std::ptrdiff_t(i));
            // 선행 키 = 씬 번호. 뒤 씬들을 한 칸씩 당기고 끝 칸을 비웁니다(빠진 씬은 덮이거나 비워지며 끊김).
            for (size_t j = i; j < links.size(); ++j) { setPredecessor(int(j), static_cast<ExecGraph*>(links[j].scene)); }
            setPredecessor(int(links.size()), nullptr);
            return;
        }
    }

    bool View3D::addTarget(PassGraph* node, int key, const ScenePass* passes, uint32_t count, bool setRecorder) {
        if (!node) { YR_DEBUG_ALERT("View3D::addTarget: nullptr"); return false; }
        if (count > SCENE_PASS_MAX || (count && !passes)) { YR_DEBUG_ALERT("View3D::addTarget: 종류 목록이 잘못됨", count); return false; }
        for (const Target& t : targets) {
            if (t.pass == node) { YR_DEBUG_ALERT("View3D::addTarget: 이미 있는 노드"); return false; }
        }
        if (setRecorder && count && node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("View3D::addTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        if (jitterOn && node->getPass() && node->getPass().targetLayout().samples > 1) {   // 조합 거절(spec-09c Q13)
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEMPORAL_MULTISAMPLE);
            return false;
        }
        Target added{ node, nullptr, {}, count, UINT32_MAX, key, node };
        for (uint32_t i = 0; i < count; ++i) {
            if (!passes[i].isValid()) { YR_DEBUG_ALERT("View3D::addTarget: 빈 종류", i); return false; }
            for (uint32_t j = 0; j < i; ++j) {
                if (passes[j] == passes[i]) { YR_DEBUG_ALERT("View3D::addTarget: 겹친 종류", i); return false; }
            }
            added.passes[i] = passes[i];
        }
        if (setRecorder && count) { node->setRecorder(this); }   // 0 이면 그리지 않으므로 윗단 콜백(세트 1 을 읽는 것 등)을 그대로 둠
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
        targets.pushBack(added);
        return true;
    }

    bool View3D::addTarget(PresentGraph* node, int key, const ScenePass* passes, uint32_t count, bool setRecorder) {
        if (!node) { YR_DEBUG_ALERT("View3D::addTarget: nullptr"); return false; }
        if (count > SCENE_PASS_MAX || (count && !passes)) { YR_DEBUG_ALERT("View3D::addTarget: 종류 목록이 잘못됨", count); return false; }
        for (const Target& t : targets) {
            if (t.present == node) { YR_DEBUG_ALERT("View3D::addTarget: 이미 있는 노드"); return false; }
        }
        if (setRecorder && count && node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("View3D::addTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        if (jitterOn && node->targetLayout().samples > 1) {   // 조합 거절(spec-09c Q13)
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEMPORAL_MULTISAMPLE);
            return false;
        }
        Target added{ nullptr, node, {}, count, UINT32_MAX, key, node };
        for (uint32_t i = 0; i < count; ++i) {
            if (!passes[i].isValid()) { YR_DEBUG_ALERT("View3D::addTarget: 빈 종류", i); return false; }
            for (uint32_t j = 0; j < i; ++j) {
                if (passes[j] == passes[i]) { YR_DEBUG_ALERT("View3D::addTarget: 겹친 종류", i); return false; }
            }
            added.passes[i] = passes[i];
        }
        if (setRecorder && count) { node->setRecorder(this); }   // 0 이면 그리지 않으므로 윗단 콜백(세트 1 을 읽는 것 등)을 그대로 둠
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
        targets.pushBack(added);
        return true;
    }

    bool View3D::addTarget(SubpassGraph* node, int key, const ScenePass* passes, uint32_t count, bool setRecorder) {
        if (!node) { YR_DEBUG_ALERT("View3D::addTarget: nullptr"); return false; }
        if (count > SCENE_PASS_MAX || (count && !passes)) { YR_DEBUG_ALERT("View3D::addTarget: 종류 목록이 잘못됨", count); return false; }
        for (const Target& t : targets) {
            if (t.subpass == node) { YR_DEBUG_ALERT("View3D::addTarget: 이미 있는 노드"); return false; }
        }
        if (setRecorder && count && node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("View3D::addTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        if (jitterOn) {   // 조합 거절(spec-09c Q13)
            const RenderPass rp = node->getChain().pass(node->getSubpass());
            if (rp && rp.targetLayout().samples > 1) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEMPORAL_MULTISAMPLE);
                return false;
            }
        }
        Target added{ nullptr, nullptr, {}, count, UINT32_MAX, key, node, node };
        for (uint32_t i = 0; i < count; ++i) {
            if (!passes[i].isValid()) { YR_DEBUG_ALERT("View3D::addTarget: 빈 종류", i); return false; }
            for (uint32_t j = 0; j < i; ++j) {
                if (passes[j] == passes[i]) { YR_DEBUG_ALERT("View3D::addTarget: 겹친 종류", i); return false; }
            }
            added.passes[i] = passes[i];
        }
        if (setRecorder && count) { node->setRecorder(this); }   // 0 이면 그리지 않으므로 윗단 콜백(세트 1 을 읽는 것 등)을 그대로 둠
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
        targets.pushBack(added);
        return true;
    }

    void View3D::removeTarget(GfxGraph* node) {
        for (size_t i = 0; node && i < targets.size(); ++i) {
            const Target& t = targets[i];
            if (static_cast<GfxGraph*>(t.pass) != node && static_cast<GfxGraph*>(t.present) != node && static_cast<GfxGraph*>(t.subpass) != node) { continue; }
            if (hasSuccessor(t.graph)) {   // 노드가 살아 있고 이 보기가 아직 선행일 때만
                if (t.pass && t.pass->getRecorder() == this) { t.pass->setRecorder(nullptr); }
                if (t.present && t.present->getRecorder() == this) { t.present->setRecorder(nullptr); }
                if (t.subpass && t.subpass->getRecorder() == this) { t.subpass->setRecorder(nullptr); }
                if (node->getPredecessor(t.key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(t.key, nullptr); }
            }
            targets.erase(targets.begin() + std::ptrdiff_t(i));
            return;
        }
        YR_DEBUG_ALERT("View3D::removeTarget: 등록하지 않은 노드");
    }

    void View3D::precede(ExecGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View3D::precede: nullptr"); return; }
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
    }

    void View3D::precede(GfxGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View3D::precede: nullptr"); return; }
        node->setPredecessor(key, static_cast<ExecGraph*>(this));
    }

    void View3D::unprecede(ExecGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View3D::unprecede: nullptr"); return; }
        if (hasSuccessor(node) && node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
    }

    void View3D::unprecede(GfxGraph* node, int key) {
        if (!node) { YR_DEBUG_ALERT("View3D::unprecede: nullptr"); return; }
        if (hasSuccessor(node) && node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
    }

    View3D::VisibleList View3D::visible(uint32_t sceneIndex, SceneMotion motion) const {
        VisibleList r{ nullptr, nullptr, 0 };
        if (sceneIndex >= links.size()) { YR_DEBUG_ALERT("View3D::visible: 씬 번호가 범위 밖", sceneIndex); return r; }
        const Link& l = links[sceneIndex];
        const uint32_t k = static_cast<uint32_t>(motion);
        if (l.count[k] == 0) { return r; }
        if (l.revision != l.scene->revision) { YR_DEBUG_ALERT("View3D::visible: 컬링 뒤 씬이 바뀜(해제·갱신)"); return r; }
        r.indices = l.indices[k].data();
        r.keys = l.keys[k].data();
        r.count = l.count[k];
        return r;
    }

    const SceneLightBlock& View3D::visibleLights(uint32_t sceneIndex) const {
        static const SceneLightBlock empty{};
        if (sceneIndex >= links.size()) { YR_DEBUG_ALERT("View3D::visibleLights: 씬 번호가 범위 밖", sceneIndex); return empty; }
        return links[sceneIndex].lights;
    }

    uint32_t View3D::viewSlot(const RenderPass& pass, uint32_t sceneIndex) const {
        if (sceneIndex >= yr::max<size_t>(links.size(), 1)) {
            YR_DEBUG_ALERT("View3D::viewSlot: 씬 번호가 범위 밖", sceneIndex);
            sceneIndex = 0;
        }
        return sceneIndex * static_cast<uint32_t>(combos.size()) + comboSlot(pass);
    }

    uint32_t View3D::comboSlot(const RenderPass& pass) const {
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

    void View3D::record(RenderPass& pass) {
        if (!set) { return; }   // 꺼진 보기는 목록이 비어 그릴 것이 없음(setEnabled)
        // 노드의 종류들: 패스 노드는 패스 핸들로, 못 찾으면 첫 화면 노드.
        const Target* target = nullptr;
        for (const Target& t : targets) {
            if (t.pass && hasSuccessor(t.graph) && t.pass->getPass().get() == pass.get()) { target = &t; break; }
            if (t.subpass && hasSuccessor(t.graph) && t.subpass->getChain().pass(t.subpass->getSubpass()).get() == pass.get()) { target = &t; break; }
        }
        if (!target) {
            for (const Target& t : targets) {
                if (t.present && hasSuccessor(t.graph)) { target = &t; break; }
            }
        }
        if (!target) { YR_DEBUG_ALERT("View3D::record: 등록하지 않은 노드의 패스(그리지 않음)"); return; }
        const uint32_t combo = comboSlot(pass), comboCount = static_cast<uint32_t>(combos.size());
        const TargetLayout layout = pass.targetLayout();
        // forward+: 이 조합에 클러스터 칸이 있으면 변형이 있는 머티리얼은 클러스터 판으로(머리말 "forward+").
        const bool clusteredPass = clusterSet && combo < clusterGrids.size() && clusterGrids[combo].ok;
        const ShaderResourceSet* frame = frameSet && *frameSet ? frameSet : nullptr;

        // 씬마다(쌓기) 노드의 종류 순서대로, 보기 갱신 때 정렬해 둔 순서를 훑습니다. NONE(또는 이번 프레임에 정렬하지 않은 순서)은
        // 모은 순서이고(씬마다 한 번 모음), 그 배열은 스레드마다 하나라 동시에 불려도 서로 건드리지 않습니다.
        using Entry = detail::ViewSortCache::Entry;
        static thread_local Array<Entry> gatheredHere;
        for (const Link& l : links) {
            const Scene3DBase& sc = *l.scene;
            const uint32_t viewIndex = static_cast<uint32_t>(&l - links.data()) * comboCount + combo;   // 세트 1 칸 (씬, 조합)
            const ShaderResourceSet* rayQuerySet = l.rayQuerySet ? &l.rayQuerySet : nullptr;   // 머리말 "광선"
            const bool maskScene = rayMaskSet && static_cast<uint32_t>(&l - links.data()) == rayMaskScene;
            const ShaderResourceSet* maskSet = maskScene ? &rayMaskSet : nullptr;   // 머리말 "마스크"
            const ShaderResourceSet* maskClusterSet = maskScene && rayMaskClusterSet ? &rayMaskClusterSet : nullptr;
            const ShaderResourceSet* probeMaskSet = maskScene && probeRayMaskSet ? &probeRayMaskSet : nullptr;
            bool gatheredScene = false;
            for (uint32_t p = 0; p < target->passCount; ++p) {
                const ScenePass kind = target->passes[p];
                const ViewSortOrder order = kind.sortOrder();
                const uint32_t sortSlot = order == ViewSortOrder::FRONT_TO_BACK ? 0 : order == ViewSortOrder::BACK_TO_FRONT ? 1 : 2;
                const Array<Entry>* list;
                if (sortSlot < 2 && l.sorted[sortSlot].isValid()) {
                    if (l.revision != sc.revision) { YR_DEBUG_ALERT("View3D::record: 컬링 뒤 씬이 바뀜(해제·갱신)"); continue; }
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
                    const bool rayQueryItem = m && m->usesRayQueryViewSet(kind);
                    if (rayQueryItem && !rayQuerySet) { continue; }   // 이 씬에 광선 판이 없음
                    const bool probeItem = m && m->usesProbeViewSet(kind);
                    const bool maskItem = m && m->usesRayShadowMaskViewSet(kind);
                    const uint32_t screenBits = m ? m->usesScreenSpaceViewSet(kind).bits() : 0u;
                    const bool aoItem = screenBits >= 1u && screenBits <= 7u;   // 화면 공간 판 항목(머리말 "화면 공간 판")
                    const ShaderResourceSet* screenSet = aoItem ? &screenSets[probeItem ? 1 : 0][screenBits - 1u] : nullptr;
                    if (aoItem && !*screenSet) { continue; }   // 그 조합의 판이 없음
                    if (probeItem && !aoItem && (maskItem ? !probeMaskSet : !probeSet)) { continue; }   // 프로브(마스크) 판이 없음(머리말 "프로브")
                    if (maskItem && !maskSet) { continue; }           // 이 씬에 마스크 판이 없음(머리말 "마스크")
                    // forward+ 변형: 마스크 판 항목은 forward+ 마스크 판이 있을 때만(없으면 보통 마스크 판 — 블록 빛의 번호는 같음)
                    const bool variant = !rayQueryItem && !probeItem && !aoItem && (!maskItem || maskClusterSet) && clusteredPass && m && m->hasLightClusterShaders(kind);
                    const Pipeline* pipeline = m ? m->pipeline(kind, layout, variant) : nullptr;
                    if (!pipeline) { continue; }
                    const SceneGeometry& d = item.getGeometry();
                    if (d.kind == SceneGeometryKind::NONE) { continue; }
                    // 동적 번호는 세트 순서, 세트 안에서는 UBO·저장 버퍼 순서: (세트 1 UBO 칸[, 저장 버퍼 칸], 세트 3 칸).
                    const uint32_t dynamicIndices[3] = { viewIndex, variant ? viewIndex : e.index, e.index };
                    DrawItem di;
                    di.pipeline = pipeline;
                    if (frame) { di.sets[SCENE_FRAME_SET] = frame; }
                    di.sets[SCENE_VIEW_SET] = aoItem ? screenSet : rayQueryItem ? rayQuerySet : probeItem ? (maskItem ? probeMaskSet : &probeSet)
                                            : maskItem ? (variant ? maskClusterSet : maskSet) : variant ? &clusterSet : &set;
                    if (m->getSet()) { di.sets[2] = &m->getSet(); }
                    di.sets[SCENE_INSTANCE_SET] = &instanceSet;
                    di.dynamicIndices = dynamicIndices;
                    di.dynamicIndexCount = variant ? 3 : 2;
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
    }

    void View3D::execute() {
        // 먼저 소멸한 노드(또는 윗단이 키를 덮어써 이 보기를 당기지 않는 노드)는 목록에서 뺍니다.
        targets.erase(yr::removeIf(targets.begin(), targets.end(), [this](const Target& t) { return !hasSuccessor(t.graph); }), targets.end());
        for (Link& l : links) {
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) { l.count[k] = 0; }
            l.sorted[0].invalidate();
            l.sorted[1].invalidate();
            l.lights.counts = uvec4(0, 0, 0, 0);
        }

        // ---------------------------------------------------------------- (A) 보기의 값만 씀: 카메라·조합·절두체·빛·컬링·가림·정렬

        // 1. 카메라.
        const cmat4 g = camera.getGlobalTransform();
        cmat4 view;
        if (!g.affineInverse(&view)) {
            if (!alerted) { YR_DEBUG_ALERT("View3D: 카메라 전역 행렬이 역이 없음(스케일 0 등)"); alerted = true; }
            return;
        }
        const vec4 eye(g.entry[12], g.entry[13], g.entry[14], 1.0f);

        // 2. 패스 조합. 크기가 0 인(아직 없는) 패스는 건너뜁니다.
        combos.clear();
        for (Target& t : targets) {
            t.combo = UINT32_MAX;
            Combo c{};
            if (t.pass || t.subpass) {
                const RenderPass rp = t.pass ? t.pass->getPass() : t.subpass->getChain().pass(t.subpass->getSubpass());
                if (!rp) { continue; }
                c.width = rp.width(); c.height = rp.height();
                c.clip = rp.clipConvention();
                c.rotation = static_cast<uint8_t>(rp.rotationQuarters());
                c.multisample = rp.targetLayout().samples > 1;
            }
            else {
                c.width = t.present->passWidth(); c.height = t.present->passHeight();
                c.clip = NATIVE_CLIP_CONVENTION;
                c.rotation = static_cast<uint8_t>(t.present->passRotationQuarters());
                c.multisample = t.present->targetLayout().samples > 1;
            }
            if (c.width == 0 || c.height == 0) { continue; }
            for (uint32_t i = 0; i < combos.size(); ++i) {
                Combo& d = combos[i];
                if (d.width == c.width && d.height == c.height && d.clip == c.clip && d.rotation == c.rotation) {
                    t.combo = i;
                    d.multisample = d.multisample || c.multisample;
                    break;
                }
            }
            if (t.combo == UINT32_MAX) {
                t.combo = static_cast<uint32_t>(combos.size());
                combos.pushBack(c);
            }
        }

        // 3. 조합마다의 값. 화면 회전 R 은 클립 (x, y) 에 곱합니다: 1 → (-y, x), 2 → (-x, -y), 3 → (y, -x)
        //    (Vulkan 화면 패스의 픽셀 대응 (px, py) → (H − py, px) 등과 짝, yr_gfx_vulkan.cpp setViewport 주석).
        float maxAspect = 0.0f;
        comboViews.resize(combos.size());
        // 투영 지터(spec-09c RT4a): Halton(2, 3) 의 번호 n = 1 .. jitterCount 를 돌며 −0.5 ~ 0.5 물리 픽셀. 모든 조합이 같은 픽셀 오프셋.
        vec2 jitterNow(0.0f, 0.0f);
        if (jitterOn) {
            const uint32_t n = jitterIndex % jitterCount + 1;
            float hx = 0.0f, fx = 0.5f;
            for (uint32_t k = n; k > 0; k /= 2) { hx += fx * float(k % 2); fx *= 0.5f; }
            float hy = 0.0f, fy = 1.0f / 3.0f;
            for (uint32_t k = n; k > 0; k /= 3) { hy += fy * float(k % 3); fy /= 3.0f; }
            jitterNow = vec2(hx - 0.5f, hy - 0.5f);
            jitterIndex = (jitterIndex + 1) % jitterCount;
        }
        for (size_t i = 0; i < combos.size(); ++i) {
            const Combo& c = combos[i];
            const float w = float(c.width), h = float(c.height), aspect = w / h;
            maxAspect = yr::max(maxAspect, aspect);
            cmat4 proj;
            if (matrixMode) {
                // STANDARD 행렬을 조합의 규약으로: y 뒤집기는 y 행의 부호, 깊이 -1~1 은 z' = 2z - w(저장 깊이가 STANDARD 의 z 와 같음).
                proj = projectionMatrix;
                if (c.clip == ClipConvention::Y_FLIPPED || c.clip == ClipConvention::Z_MINUS1_Y_FLIPPED) {
                    for (int k = 0; k < 4; ++k) { proj.entry[k * 4 + 1] = -proj.entry[k * 4 + 1]; }
                }
                if (c.clip == ClipConvention::Z_MINUS1 || c.clip == ClipConvention::Z_MINUS1_Y_FLIPPED) {
                    for (int k = 0; k < 4; ++k) { proj.entry[k * 4 + 2] = 2.0f * proj.entry[k * 4 + 2] - proj.entry[k * 4 + 3]; }
                }
            }
            else if (perspectiveMode) {
                proj = std::isinf(zFar) ? perspectiveInfinite<cmat4>(fovY, aspect, zNear, c.clip) : perspective<cmat4>(fovY, aspect, zNear, zFar, c.clip);
            }
            else {
                const float hh = orthoHeight * 0.5f, hw = hh * aspect;
                proj = orthographic<cmat4>(-hw, hw, -hh, hh, zNear, zFar, c.clip);
            }
            if (c.rotation != 0) {
                cmat4 r;
                r.entry[0] = r.entry[5] = 0.0f;
                if (c.rotation == 1) { r.entry[4] = -1.0f; r.entry[1] = 1.0f; }
                else if (c.rotation == 2) { r.entry[0] = -1.0f; r.entry[5] = -1.0f; }
                else { r.entry[4] = 1.0f; r.entry[1] = -1.0f; }
                proj = r * proj;
            }
            const bool swap = (c.rotation & 1u) != 0;
            const float pw = swap ? h : w, ph = swap ? w : h;
            const float kx = 2.0f / pw, ky = (c.clip == ClipConvention::STANDARD ? -2.0f : 2.0f) / ph;   // 물리 픽셀 → NDC(pixelToNdc.xy)
            // MSAA 조합(켠 뒤 타깃을 MSAA 로 갈아 끼움 — spec-09c Q13 조합 거절)은 알리고 지터 0.
            const vec2 jitterHere = c.multisample ? vec2(0.0f, 0.0f) : jitterNow;
            if (jitterOn && c.multisample && !jitterMsaaAlerted) {
                YR_DEBUG_ALERT("View3D: 지터를 켠 채 표본 수 > 1 타깃 — 그 조합은 지터 0(조합 거절, spec-09c Q13)");
                jitterMsaaAlerted = true;
            }
            if (jitterOn && !c.multisample) {   // 회전 뒤 NDC xy 를 jitter × k 만큼: 클립 x' = x + jx·kx·w(행 0 += jx·kx × 행 3), y 도 같음
                for (int col = 0; col < 4; ++col) {
                    proj.entry[col * 4 + 0] += jitterNow.x * kx * proj.entry[col * 4 + 3];
                    proj.entry[col * 4 + 1] += jitterNow.y * ky * proj.entry[col * 4 + 3];
                }
            }
            SceneViewData& d = comboViews[i];
            d.view = view;
            d.proj = proj;
            d.viewProj = proj * view;
            d.cameraPosition = eye;
            d.targetSize = vec4(w, h, 1.0f / w, 1.0f / h);
            d.toneMap = vec4(exposure, float(static_cast<uint32_t>(toneMapCurve)), 0.0f, 0.0f);
            // 광선 기법 칸(spec-09a RT1). 역은 카메라 전역 행렬 × proj 의 역(viewProj 를 통째로 뒤집는 것보다 오차가 작음).
            cmat4 invProj;
            if (!proj.inverse(&invProj)) {
                if (!alerted) { YR_DEBUG_ALERT("View3D: 투영 행렬이 역이 없음"); alerted = true; }
                invProj = cmat4();
            }
            d.invViewProj = g * invProj;
            d.prevViewProj = d.viewProj;
            d.jitter = vec4(jitterHere.x, jitterHere.y, jitterHere.x, jitterHere.y);   // 지난 값은 prevViewProj 와 같은 규칙
            if (!historyCut) {
                for (size_t k = 0; k < prevCombos.size(); ++k) {
                    const Combo& p = prevCombos[k];
                    if (p.width == c.width && p.height == c.height && p.clip == c.clip && p.rotation == c.rotation) {
                        d.prevViewProj = prevViewProjs[k];
                        d.jitter.z = c.multisample ? 0.0f : prevJitter.x;
                        d.jitter.w = c.multisample ? 0.0f : prevJitter.y;
                        break;
                    }
                }
            }
            const bool zMinus1 = c.clip == ClipConvention::Z_MINUS1 || c.clip == ClipConvention::Z_MINUS1_Y_FLIPPED;
            d.pixelToNdc = vec4(kx, ky, zMinus1 ? 2.0f : 1.0f, 0.0f);
        }
        prevCombos = combos.clone();
        prevViewProjs.resize(combos.size());
        for (size_t i = 0; i < combos.size(); ++i) { prevViewProjs[i] = comboViews[i].viewProj; }
        prevJitter = jitterNow;
        probeCut = historyCut;   // 프로브 노드의 재투영도 끊음(8d)
        historyCut = false;

        // 4. 컬링 절두체(규약 무관). 비율은 조합 중 가장 넓은 것, 조합이 없으면 1. 가림의 시점도 같은 카메라·비율의 STANDARD 투영입니다.
        //    가림의 투영 크기: 원근은 반지름 × occlusionScale / 거리, 직교는 반지름 × occlusionScale 이 화면 높이 비율입니다.
        const float aspect = maxAspect > 0.0f ? maxAspect : 1.0f;
        cmat4 occlusionViewProj;
        float occlusionScale;
        bool occlusionPerspective;
        if (matrixMode) {
            occlusionViewProj = projectionMatrix * view;
            frustum = frustumFromViewProj(occlusionViewProj, ClipConvention::STANDARD);
            occlusionScale = std::fabs(projectionMatrix.entry[5]);
            occlusionPerspective = projectionMatrix.entry[11] != 0.0f;
        }
        else if (perspectiveMode) {
            frustum = frustumFromPerspective(view, fovY, aspect, zNear, zFar);
            occlusionViewProj = (std::isinf(zFar) ? perspectiveInfinite<cmat4>(fovY, aspect, zNear, ClipConvention::STANDARD)
                                                  : perspective<cmat4>(fovY, aspect, zNear, zFar, ClipConvention::STANDARD)) * view;
            occlusionScale = 1.0f / std::tan(fovY * 0.5f);
            occlusionPerspective = true;
        }
        else {
            const float hh = orthoHeight * 0.5f, hw = hh * aspect;
            occlusionViewProj = orthographic<cmat4>(-hw, hw, -hh, hh, zNear, zFar, ClipConvention::STANDARD) * view;
            frustum = frustumFromViewProj(occlusionViewProj, ClipConvention::STANDARD);
            occlusionScale = 2.0f / orthoHeight;
            occlusionPerspective = false;
        }

        // 5. (씬)마다 빛: 점·스폿은 구를 컬링, 방향광은 늘 넣고, 상한을 넘으면 (방향광, 세기 / 거리², 구분·번호) 순으로 자릅니다.
        //    빛 고르기를 껐으면(setLightsEnabled) 환경광만 넣고 빛·그림자 칸은 0 입니다. forward+ 면 같은 순서로 씬 상한까지 더 골라
        //    점·스폿을 클러스터 빛 배열로 둡니다(블록에 든 것은 블록 값 그대로 — 그림자 칸 번호 포함).
        const bool clustered = lightClustersEnabled && lightsEnabled;
        for (Link& l : links) {
            const Scene3DBase& sc = *l.scene;
            l.clusterLights.clear();
            if (!lightsEnabled) {
                l.lights.ambientSky = sc.ambientSky;
                l.lights.ambientGround = sc.ambientGround;
                continue;   // counts 는 갱신 처음에 0
            }
            lightCandidates.clear();
            size_t directional = 0;
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                const Scene3DBase::LightView lv = sc.lights(static_cast<SceneMotion>(k));
                if (lv.count == 0) { continue; }
                if (lightIndices.size() < lv.count) { lightIndices.resize(lv.count); }
                const uint32_t m = cullSpheres(frustum, lv.cx, lv.cy, lv.cz, lv.r, lv.count, lightIndices.data());
                for (uint32_t j = 0; j < m; ++j) {
                    const uint32_t i = lightIndices[j];
                    const SceneLightData& d = lv.data[i];
                    if (d.directionType.w == float(static_cast<uint32_t>(LightType::DIRECTIONAL))) { continue; }   // 아래에서 늘 넣음
                    const float dx = lv.cx[i] - eye.x, dy = lv.cy[i] - eye.y, dz = lv.cz[i] - eye.z;
                    const float gap = yr::max(std::sqrt(dx * dx + dy * dy + dz * dz) - lv.r[i], 0.01f);
                    const float strength = d.colorIntensity.w * yr::max(d.colorIntensity.x, yr::max(d.colorIntensity.y, d.colorIntensity.z));
                    lightCandidates.pushBack({ strength / (gap * gap), static_cast<uint8_t>(k), i });
                }
                for (uint32_t i = 0; i < lv.count; ++i) {
                    if (lv.data[i].directionType.w == float(static_cast<uint32_t>(LightType::DIRECTIONAL))) {
                        lightCandidates.pushBack({ std::numeric_limits<float>::infinity(), static_cast<uint8_t>(k), i });
                        ++directional;
                    }
                }
            }
            const auto before = [](const LightCandidate& a, const LightCandidate& b) {
                if (a.score != b.score) { return a.score > b.score; }
                if (a.motion != b.motion) { return a.motion < b.motion; }
                return a.index < b.index;
            };
            const size_t blockCount = yr::min<size_t>(lightCandidates.size(), SCENE_LIGHT_MAX);
            const size_t chosen = clustered ? yr::max(blockCount, yr::min<size_t>(lightCandidates.size(), directional + clusterSceneLimit)) : blockCount;
            if (lightCandidates.size() > chosen) {
                yr::nthElement(lightCandidates.begin(), lightCandidates.begin() + std::ptrdiff_t(chosen), lightCandidates.end(), before);
            }
            yr::sort(lightCandidates.begin(), lightCandidates.begin() + std::ptrdiff_t(chosen), before);
            SceneLightBlock& lb = l.lights;
            lb.ambientSky = sc.ambientSky;
            lb.ambientGround = sc.ambientGround;
            // 그림자 칸: 아틀라스가 있으면 고른 빛 순서로, 빛의 칸이 다 들어갈 때만(방향광 캐스케이드, 스폿 1). 빛 값은 지금 것(setShadow).
            uint32_t shadowUsed = 0;
            for (size_t j = 0; j < blockCount; ++j) {
                const LightCandidate& c = lightCandidates[j];
                SceneLightData& d = lb.lights[j];
                d = sc.lightBlocks[c.motion].data[c.index];
                d.spot.z = -1.0f;
                d.spot.w = 0.0f;
                if (!shadowAtlas) { continue; }
                const SceneLightBase& light = *sc.lightBlocks[c.motion].lights[c.index];
                const uint32_t type = static_cast<uint32_t>(d.directionType.w + 0.5f);
                const uint32_t want = type == static_cast<uint32_t>(LightType::DIRECTIONAL) ? light.shadowCount
                    : type == static_cast<uint32_t>(LightType::SPOT) ? yr::min(light.shadowCount, 1u) : 0u;
                if (want == 0 || shadowUsed + want > SCENE_SHADOW_MAX) { continue; }
                for (uint32_t k = 0; k < want; ++k) {
                    const ShadowSlot& from = light.shadowSlots[k];
                    SceneShadowData& to = lb.shadows[shadowUsed + k];
                    to.viewProj = from.viewProj;
                    to.rect = from.rect;
                    to.params = vec4(from.splitFar, light.shadowNormalOffset, light.shadowBlendWidth, 0.0f);
                }
                d.spot.z = float(shadowUsed);
                d.spot.w = float(want);
                shadowUsed += want;
            }
            lb.counts = uvec4(static_cast<uint32_t>(blockCount), shadowUsed, static_cast<uint32_t>(yr::min(directional, blockCount)), 0);
            // 접촉 채널(머리말 "접촉"): 노드가 있으면 빛 번호 순서로 받는 빛에 채널 0~3 — spot.w = 칸 수 + 8 × (채널 + 1)
            if (contactShadow) {
                uint32_t channel = 0;
                for (size_t j = 0; j < blockCount; ++j) {
                    const LightCandidate& c = lightCandidates[j];
                    const LightContactShadow mode = sc.lightBlocks[c.motion].lights[c.index]->contactShadow;
                    SceneLightData& d = lb.lights[j];
                    const bool directionalLight = static_cast<uint32_t>(d.directionType.w + 0.5f) == static_cast<uint32_t>(LightType::DIRECTIONAL);
                    if (mode == LightContactShadow::OFF || (mode == LightContactShadow::BY_TYPE && !directionalLight)) { continue; }
                    if (channel == 4) {
                        if (!contactAlerted) {
                            YR_DEBUG_ALERT("View3D: 접촉 그림자를 받는 빛이 넷을 넘음 — 다섯째부터 접촉 그림자 없음", j);
                            contactAlerted = true;
                        }
                        break;
                    }
                    d.spot.w += 8.0f * float(channel + 1);
                    ++channel;
                }
            }
            // 광선 그림자 표시(머리말 "마스크"): 빛 번호(블록 번호)마다 한 비트.
            l.rayShadowBits.assign((blockCount + 31) / 32, 0u);
            for (size_t j = 0; j < blockCount; ++j) {
                const LightCandidate& c = lightCandidates[j];
                if (sc.lightBlocks[c.motion].lights[c.index]->rayShadow) { l.rayShadowBits[j >> 5] |= 1u << (j & 31); }
            }
            if (clustered) {
                // 빛 번호(마스크 클러스터 판, spec-09d RTD-b) = 블록 앞 방향광 수 + 빛 배열 번호 — 블록 안 빛은 블록 번호와 같음.
                const size_t front = lb.counts.z;
                for (size_t j = 0; j < chosen && l.clusterLights.size() < clusterSceneLimit; ++j) {
                    const LightCandidate& c = lightCandidates[j];
                    const SceneLightData& from = j < blockCount ? lb.lights[j] : sc.lightBlocks[c.motion].data[c.index];
                    if (from.directionType.w == float(static_cast<uint32_t>(LightType::DIRECTIONAL))) { continue; }
                    const size_t number = front + l.clusterLights.size();
                    if (sc.lightBlocks[c.motion].lights[c.index]->rayShadow) {
                        if (l.rayShadowBits.size() <= (number >> 5)) { l.rayShadowBits.resize((number >> 5) + 1, 0u); }
                        l.rayShadowBits[number >> 5] |= 1u << (number & 31);
                    }
                    l.clusterLights.pushBack(from);   // 블록 밖 빛은 씬 값 그대로(그림자 칸 -1·0)
                }
                l.rayShadowBits.resize(yr::max(l.rayShadowBits.size(), (front + l.clusterLights.size() + 31) / 32), 0u);
            }
        }

        // 6. (씬, 구분)마다 컬링, 가림(켰으면, 머리말 "가림"), 정렬 기준값. 가림 버퍼는 씬마다 지웁니다.
        bool occlude = false;
        if (occlusionEnabled && !links.empty()) {
            if (occlusion.width() != occlusionWidth || occlusion.height() != occlusionHeight) { occlusion.resize(occlusionWidth, occlusionHeight); }
            occlude = occlusion.width() == occlusionWidth && occlusion.height() == occlusionHeight && occlusion.setViewProj(occlusionViewProj);
        }
        for (Link& l : links) {
            const Scene3DBase& sc = *l.scene;
            l.revision = sc.revision;
            // 6a. 가리개: 절두체 → 최소 크기 → 가까운 순 → (예산까지) 자기 시험 뒤 그리기.
            uint32_t drawn = 0;
            if (occlude) {
                occlusion.clear();
                occluderCandidates.clear();
                for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                    const Scene3DBase::OccluderView ov = sc.occluders(static_cast<SceneMotion>(k));
                    if (ov.count == 0) { continue; }
                    if (occluderIndices.size() < ov.count) { occluderIndices.resize(ov.count); }
                    const uint32_t m = cullAABBs(frustum, ov.cx, ov.cy, ov.cz, ov.ex, ov.ey, ov.ez, ov.count, occluderIndices.data());
                    for (uint32_t j = 0; j < m; ++j) {
                        const uint32_t i = occluderIndices[j];
                        const float px = ov.cx[i] - eye.x, py = ov.cy[i] - eye.y, pz = ov.cz[i] - eye.z;
                        if (occlusionMinSize > 0.0f) {
                            const float radius = std::sqrt(ov.ex[i] * ov.ex[i] + ov.ey[i] * ov.ey[i] + ov.ez[i] * ov.ez[i]);
                            const float centerDistance = std::sqrt(px * px + py * py + pz * pz);
                            const bool inside = occlusionPerspective && centerDistance <= radius;
                            const float size = occlusionPerspective ? radius * occlusionScale / centerDistance : radius * occlusionScale;
                            if (!inside && size < occlusionMinSize) { continue; }
                        }
                        const float dx = yr::max(std::fabs(px) - ov.ex[i], 0.0f), dy = yr::max(std::fabs(py) - ov.ey[i], 0.0f);
                        const float dz = yr::max(std::fabs(pz) - ov.ez[i], 0.0f);
                        occluderCandidates.pushBack({ std::sqrt(dx * dx + dy * dy + dz * dz), static_cast<uint8_t>(k), i });
                    }
                }
                yr::sort(occluderCandidates.begin(), occluderCandidates.end(), [](const OccluderCandidate& a, const OccluderCandidate& b) {
                    if (a.distance != b.distance) { return a.distance < b.distance; }
                    if (a.motion != b.motion) { return a.motion < b.motion; }
                    return a.index < b.index;
                });
                for (const OccluderCandidate& c : occluderCandidates) {
                    if (occlusionBudget != 0 && drawn >= occlusionBudget) { break; }
                    const Scene3DBase::OccluderView ov = sc.occluders(static_cast<SceneMotion>(c.motion));
                    const uint32_t i = c.index;
                    if (!occlusion.testAABB(vec4(ov.cx[i], ov.cy[i], ov.cz[i], 0.0f), vec4(ov.ex[i], ov.ey[i], ov.ez[i], 0.0f))) { continue; }   // 이미 가림
                    const SceneOccluderData& d = ov.data[i];
                    if (d.shape == OccluderShape::BOX) { occlusion.drawBox(d.center, d.axisX, d.axisY, d.axisZ); }
                    else if (d.shape == OccluderShape::QUAD) { occlusion.drawQuad(d.center, d.axisX, d.axisY); }
                    else if (d.shape == OccluderShape::SPHERE) { occlusion.drawSphere(d.center, d.center.w); }
                    else if (d.shape == OccluderShape::MESH) { continue; }   // 아직 없음(설정 함수가 없어 오지 않음)
                    else { YR_DEBUG_ALERT("View3D: 가리개 모양이 열거형 밖", static_cast<uint32_t>(d.shape)); continue; }
                    ++drawn;
                }
            }
            for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                const Scene3DBase::BoundsView b = sc.bounds(static_cast<SceneMotion>(k));
                if (b.count == 0) { continue; }
                Array<uint32_t>& idx = l.indices[k];
                Array<float>& key = l.keys[k];
                if (idx.size() < b.count) { idx.resize(b.count); key.resize(b.count); }
                uint32_t m = sc.boundsKind() == SceneBounds::AABB
                    ? cullAABBs(frustum, b.cx, b.cy, b.cz, b.ex, b.ey, b.ez, b.count, idx.data())
                    : cullSpheres(frustum, b.cx, b.cy, b.cz, b.r, b.count, idx.data());
                // 6b. 가림: 다 가린 항목을 뺍니다(번호 순서는 그대로).
                if (drawn > 0 && m > 0) {
                    m = sc.boundsKind() == SceneBounds::AABB
                        ? occlusion.testAABBs(b.cx, b.cy, b.cz, b.ex, b.ey, b.ez, idx.data(), m, idx.data())
                        : occlusion.testSpheres(b.cx, b.cy, b.cz, b.r, idx.data(), m, idx.data());
                }
                for (uint32_t j = 0; j < m; ++j) {
                    const uint32_t i = idx[j];
                    const float x = b.cx[i], y = b.cy[i], z = b.cz[i];
                    float v;
                    if (sortMode == ViewSortMode::DISTANCE) {
                        const float dx = x - eye.x, dy = y - eye.y, dz = z - eye.z;
                        v = std::sqrt(dx * dx + dy * dy + dz * dz);
                    }
                    else if (sortMode == ViewSortMode::DEPTH) { v = view.entry[2] * x + view.entry[6] * y + view.entry[10] * z + view.entry[14]; }
                    else { v = sortAxis.x * x + sortAxis.y * y + sortAxis.z * z; }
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
                const Scene3DBase& sc = *l.scene;
                gathered.clear();
                for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                    const Scene3DBase::Block& b = sc.blocks[k];
                    for (uint32_t j = 0; j < l.count[k]; ++j) {
                        const uint32_t i = l.indices[k][j];
                        const RenderItem3DBase& item = *b.items[i];
                        gathered.pushBack({ l.keys[k][j] + item.getSortBias(), item.getSortPriority(), static_cast<uint8_t>(k), i, &item });
                    }
                }
            }
            if (need[0]) { l.sorted[0].sort(gathered, ViewSortOrder::FRONT_TO_BACK); }
            else { l.sorted[0].clear(); }
            if (need[1]) { l.sorted[1].sort(gathered, ViewSortOrder::BACK_TO_FRONT); }
            else { l.sorted[1].clear(); }
        }

        // 7b. forward+: 조합마다 격자(타일 픽셀 → 열·행)와 STANDARD·회전 전 투영을 맞추고(바뀐 것만 빌더에 줌), (씬, 조합)마다 클러스터
        //     칸을 만듭니다. 칸 번호는 세트 1 칸과 같습니다. 클러스터 수 상한을 넘는 조합은 칸 없이(보통 판으로) 그립니다.
        clusterFrame = false;
        if (clustered && !combos.empty()) {
            clusterBuilders.resize(combos.size());
            clusterGrids.resize(combos.size());
            for (size_t c = 0; c < combos.size(); ++c) {
                const Combo& cb = combos[c];
                ClusterGrid g{};
                g.columns = (cb.width + clusterTile - 1) / clusterTile;
                g.rows = (cb.height + clusterTile - 1) / clusterTile;
                g.slices = clusterSlices;
                g.scaleX = float(cb.width) / float(clusterTile);
                g.scaleY = float(cb.height) / float(clusterTile);
                g.depthNear = clusterNear;
                g.depthFar = clusterFar;
                const float a = float(cb.width) / float(cb.height);
                if (matrixMode) { g.projection = projectionMatrix; }
                else if (perspectiveMode) {
                    g.projection = std::isinf(zFar) ? perspectiveInfinite<cmat4>(fovY, a, zNear, ClipConvention::STANDARD)
                                                    : perspective<cmat4>(fovY, a, zNear, zFar, ClipConvention::STANDARD);
                }
                else {
                    const float hh = orthoHeight * 0.5f, hw = hh * a;
                    g.projection = orthographic<cmat4>(-hw, hw, -hh, hh, zNear, zFar, ClipConvention::STANDARD);
                }
                ClusterGrid& old = clusterGrids[c];
                const bool same = old.columns == g.columns && old.rows == g.rows && old.slices == g.slices && old.scaleX == g.scaleX &&
                                  old.scaleY == g.scaleY && old.depthNear == g.depthNear && old.depthFar == g.depthFar &&
                                  std::memcmp(old.projection.entry, g.projection.entry, sizeof(g.projection.entry)) == 0;
                if (same) { continue; }
                if (uint64_t(g.columns) * g.rows * g.slices > LightClusterBuilder::MAX_CLUSTERS) {
                    if (!clusterAlerted) { YR_DEBUG_ALERT("View3D: 클러스터 수가 상한을 넘음(그 조합은 보통 판)", g.columns, g.rows, g.slices); clusterAlerted = true; }
                    g.ok = false;
                }
                else {
                    LightClusterBuilder& b = clusterBuilders[c];
                    g.ok = b.setGrid(g.columns, g.rows, g.slices, g.scaleX, g.scaleY, g.depthNear, g.depthFar) && b.setProjection(g.projection);
                }
                old = g;
            }
            const size_t sceneCount = yr::max<size_t>(links.size(), 1);
            clusterWords.resize(sceneCount * combos.size());
            for (size_t sIndex = 0; sIndex < sceneCount; ++sIndex) {
                const Array<SceneLightData>* lights = sIndex < links.size() ? &links[sIndex].clusterLights : nullptr;
                for (size_t c = 0; c < combos.size(); ++c) {
                    Array<uint32_t>& w = clusterWords[sIndex * combos.size() + c];
                    if (!clusterGrids[c].ok) { w.clear(); continue; }
                    const uint32_t count = lights ? static_cast<uint32_t>(lights->size()) : 0;
                    clusterBuilders[c].build(view, count ? lights->data() : nullptr, count, clusterMax, &w);
                    clusterFrame = true;
                }
            }
        }
        else { clusterWords.clear(); }

        // ---------------------------------------------------------------- (B) tick 전용: 세트 1 버퍼·세트, 머티리얼 prepare

        // 8. 세트 1 칸((씬, 조합)마다, 씬이 없어도 씬 0 자리)과 버퍼. 모자라면 두 배로 새로 만들고, 칸은 매 갱신 모두 올립니다.
        //    고르지 않은 빛 칸은 지난 값이 남아도 됩니다(셰이더는 counts.x 까지만 읽음).
        const size_t sceneSlots = yr::max<size_t>(links.size(), 1);
        slots.resize(sceneSlots * combos.size());
        for (size_t s = 0; s < sceneSlots; ++s) {
            for (size_t c = 0; c < combos.size(); ++c) {
                Slot& d = slots[s * combos.size() + c];
                d.view = comboViews[c];
                if (s < links.size()) { d.lights = links[s].lights; }
                else { d.lights.ambientSky = d.lights.ambientGround = vec4(0, 0, 0, 0); d.lights.counts = uvec4(0, 0, 0, 0); }
            }
        }
        const uint32_t n = static_cast<uint32_t>(slots.size());
        //    아틀라스가 없으면 1×1 빈 깊이(돌지 않는 패스의 깊이 타깃, 처음부터 셰이더 읽기 상태)를 넣습니다. 아틀라스가 바뀌면 세트만 새로.
        if (!shadowAtlas && !emptyAtlasPass && n > 0) {
            RenderPassCreationOptions po;
            po.width = 1;
            po.height = 1;
            po.depth.format = TextureFormat::D32_FLOAT;
            po.depth.sampledAfter = true;
            emptyAtlasPass = Graphics::createRenderPass(po);
        }
        if (!shadowSampler && n > 0) {
            SamplerCreationOptions so;
            so.mipFilter = Filter::NEAREST;
            so.compare = true;
            so.compareOp = CompareOp::GTE;   // 받는 점의 깊이 ≥ 저장 깊이(역 Z 라 더 가깝거나 같음)면 빛을 받음
            shadowSampler = Graphics::createSampler(so);
        }
        const Texture atlas = shadowAtlas ? shadowAtlas : (emptyAtlasPass ? emptyAtlasPass.depthTarget() : Texture());
        if (n > capacity || (buffer && atlas.get() != setAtlas)) {
            const bool grow = n > capacity;
            const uint32_t cap = grow ? yr::max(n, capacity * 2) : capacity;
            UniformBuffer nb = buffer;
            if (grow) {
                UniformBufferCreationOptions o;
                o.size = sizeof(Slot);
                o.count = cap;
                o.dynamic = true;
                o.fixed = false;
                nb = Graphics::createUniformBuffer(o);
            }
            ShaderResourceSet ns;
            if (nb && atlas && shadowSampler) {
                ShaderSetLayout layout{};
                yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 1;
                const UniformBuffer* buffers[1] = { &nb };
                const Texture* textures[1] = { &atlas };
                const Sampler* samplers[1] = { &shadowSampler };
                ShaderResourceSetCreationOptions so;
                so.layout = &layout;
                so.dynamicUniformBuffers = buffers;
                so.dynamicUniformBufferCount = 1;
                so.textures = textures;
                so.textureCount = 1;
                so.samplers = samplers;
                so.samplerCount = 1;
                ns = Graphics::createShaderResourceSet(so);
            }
            if (ns) {
                buffer = nb;
                set = ns;
                capacity = cap;
                setAtlas = atlas.get();
            }
            else {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !alerted) {
                    YR_DEBUG_ALERT("View3D: 세트 1 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    alerted = true;
                }
                buffer = UniformBuffer();
                set = ShaderResourceSet();
                capacity = 0;
                setAtlas = nullptr;
            }
        }
        if (buffer) {
            buffer.updateRange(slots.data(), 0, n);
        }

        // 8b. forward+: 저장 버퍼(칸 = 세트 1 칸, 칸 크기 = 가장 큰 클러스터 칸, 모자라면 두 배로 새로)와 클러스터 판 세트 1
        //     (UBO 0 + 저장 버퍼 1 + 아틀라스 2 + 샘플러 3). UBO·아틀라스·저장 버퍼가 바뀌면 세트만 새로 만듭니다.
        if (clusterFrame && set) {
            uint32_t words = 1;
            for (const Array<uint32_t>& w : clusterWords) { words = yr::max(words, static_cast<uint32_t>(w.size())); }
            const uint32_t bytes = words * 4;
            const bool grow = n > clusterCapacity || bytes > clusterStride;
            const uint32_t cap = n > clusterCapacity ? yr::max(n, clusterCapacity * 2) : clusterCapacity;
            const uint32_t stride = bytes > clusterStride ? yr::max(bytes, clusterStride * 2) : clusterStride;
            StorageBuffer sb = clusterBuffer;
            if (grow) {
                StorageBufferCreationOptions o;
                o.size = stride;
                o.count = cap;
                o.dynamic = true;
                o.fixed = false;
                sb = Graphics::createStorageBuffer(o);
            }
            ShaderResourceSet ns = clusterSet;
            if (sb && (grow || buffer.get() != clusterSetBuffer || atlas.get() != clusterSetAtlas)) {
                ShaderSetLayout layout{};
                yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 1;
                layout.readonlyStorage = 2;   // DYNAMIC_STORAGE 읽기 전용
                const UniformBuffer* buffers[1] = { &buffer };
                const StorageBuffer* storages[1] = { &sb };
                const Texture* textures[1] = { &atlas };
                const Sampler* samplers[1] = { &shadowSampler };
                ShaderResourceSetCreationOptions so;
                so.layout = &layout;
                so.dynamicUniformBuffers = buffers;
                so.dynamicUniformBufferCount = 1;
                so.dynamicStorageBuffers = storages;
                so.dynamicStorageBufferCount = 1;
                so.textures = textures;
                so.textureCount = 1;
                so.samplers = samplers;
                so.samplerCount = 1;
                ns = Graphics::createShaderResourceSet(so);
            }
            if (sb && ns) {
                clusterBuffer = sb;
                clusterSet = ns;
                clusterCapacity = cap;
                clusterStride = stride;
                clusterSetBuffer = buffer.get();
                clusterSetAtlas = atlas.get();
                const uint32_t strideWords = clusterStride / 4;
                clusterStaging.resize(size_t(n) * strideWords);
                for (uint32_t i = 0; i < n; ++i) {
                    const Array<uint32_t>& w = clusterWords[i];
                    if (!w.empty()) { std::memcpy(clusterStaging.data() + size_t(i) * strideWords, w.data(), w.size() * 4); }
                }
                clusterBuffer.updateRange(clusterStaging.data(), 0, n);
            }
            else {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !clusterAlerted) {
                    YR_DEBUG_ALERT("View3D: 클러스터 저장 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    clusterAlerted = true;
                }
                clusterBuffer = StorageBuffer();
                clusterSet = ShaderResourceSet();
                clusterCapacity = clusterStride = 0;
                clusterSetBuffer = clusterSetAtlas = nullptr;
            }
        }
        else {
            clusterBuffer = StorageBuffer();
            clusterSet = ShaderResourceSet();
            clusterCapacity = clusterStride = 0;
            clusterSetBuffer = clusterSetAtlas = nullptr;
        }

        // 8c. 광선 판(머리말 "광선"): 씬마다 그 빌더의 TLAS 로 (UBO 0 + 아틀라스 1 + 샘플러 2 + TLAS 3). TLAS·UBO·아틀라스가 바뀌면 다시.
        const bool rayQuery = set && Graphics::supports(GfxFeature::RAY_QUERY);
        for (Link& l : links) {
            const SceneAccelBuilder* ab = rayQuery ? l.scene->accel : nullptr;
            const AccelerationStructure* tlas = ab && ab->topLevel() ? &ab->topLevel() : nullptr;
            if (!tlas) {
                l.rayQuerySet = ShaderResourceSet();
                l.rayQueryTlas = l.rayQueryBuffer = l.rayQueryAtlas = nullptr;
                continue;
            }
            if (l.rayQuerySet && tlas->get() == l.rayQueryTlas && buffer.get() == l.rayQueryBuffer && atlas.get() == l.rayQueryAtlas) { continue; }
            ShaderSetLayout layout{};
            yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
            yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
            layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
            layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 1;
            layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 1;
            layout.count[static_cast<uint32_t>(ShaderResourceType::ACCELERATION_STRUCTURE)] = 1;
            const UniformBuffer* buffers[1] = { &buffer };
            const Texture* textures[1] = { &atlas };
            const Sampler* samplers[1] = { &shadowSampler };
            const AccelerationStructure* structures[1] = { tlas };
            ShaderResourceSetCreationOptions so;
            so.layout = &layout;
            so.dynamicUniformBuffers = buffers;
            so.dynamicUniformBufferCount = 1;
            so.textures = textures;
            so.textureCount = 1;
            so.samplers = samplers;
            so.samplerCount = 1;
            so.accelerationStructures = structures;
            so.accelerationStructureCount = 1;
            l.rayQuerySet = Graphics::createShaderResourceSet(so);
            if (l.rayQuerySet) {
                l.rayQueryTlas = tlas->get();
                l.rayQueryBuffer = buffer.get();
                l.rayQueryAtlas = atlas.get();
            }
            else {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !rayQueryAlerted) {
                    YR_DEBUG_ALERT("View3D: 세트 1 광선 판을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    rayQueryAlerted = true;
                }
                l.rayQueryTlas = l.rayQueryBuffer = l.rayQueryAtlas = nullptr;
            }
        }

#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED: 끈 판은 노드(ProbeGI·RayShadowMask 등)를 만들 수 없어 판이 늘 빔
        // 8d. 프로브 판(머리말 "프로브"): 노드의 ProbeParams 를 쓰고(카메라로 클립맵 가운데), 든 핸들이 바뀌면 판을 다시 만듭니다.
        if (probeGI && set && probeGI->isCreated()) {
            const vec4 eye = comboViews.empty() ? vec4(0.0f) : comboViews[0].cameraPosition;
            // 프로브 노드의 컴퓨트가 읽는 세트 1 칸: 노드 빌더의 씬(없으면 씬 0) × 첫 조합(머리말 "프로브")
            uint32_t probeScene = 0;
            const SceneAccelBuilder* probeAccel = probeGI->getAccel();
            for (size_t k = 0; probeAccel && k < links.size(); ++k) {
                if (links[k].scene == probeAccel->getScene()) { probeScene = static_cast<uint32_t>(k); break; }
            }
            const cmat4 probeViewProj = comboViews.empty() ? cmat4() : comboViews[0].viewProj;
            const vec4 sky = probeScene < links.size() ? links[probeScene].lights.ambientSky : vec4(0.0f);
            const vec4 ground = probeScene < links.size() ? links[probeScene].lights.ambientGround : vec4(0.0f);
            probeGI->update(vec3(eye.x, eye.y, eye.z), probeViewProj, sky, ground, buffer, probeScene * static_cast<uint32_t>(combos.size()), probeCut);
            const uint32_t levels = probeGI->getOptions().clipmapLevels;
            const Texture* clip[12];
            for (uint32_t i = 0; i < 12; ++i) { clip[i] = &probeGI->clipmap[i < levels * 3 ? i : i % 3]; }
            const detail::GfxObject* now[17] = { probeGI->params.get(), buffer.get(), probeGI->records.get(), atlas.get(), probeGI->atlas.get() };
            for (uint32_t i = 0; i < 12; ++i) { now[5 + i] = clip[i]->get(); }
            if (!probeGI->records || !probeGI->atlas) {
                probeSet = ShaderResourceSet();
                for (const detail::GfxObject*& h : probeHandles) { h = nullptr; }
            }
            else if (!probeSet || std::memcmp(now, probeHandles, sizeof(now)) != 0) {
                ShaderSetLayout layout{};
                yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] = 1;
                layout.readonlyStorage = 1u;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 14;   // 아틀라스 · irradiance · 클립맵 12
                layout.textureSplits = (1u << 1) | (1u << 2);                                    // 변수 셋(yr_shader_format.h "바인딩 모델")
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 2;
                layout.samplerSplits = 1u << 1;
                const UniformBuffer* statics[1] = { &probeGI->params };
                const UniformBuffer* dynamics[1] = { &buffer };
                const StorageBuffer* storages[1] = { &probeGI->records };
                const Texture* textures[14] = { &atlas, &probeGI->atlas };
                for (uint32_t i = 0; i < 12; ++i) { textures[2 + i] = clip[i]; }
                const Sampler* samplers[2] = { &shadowSampler, &probeGI->linearSampler };
                ShaderResourceSetCreationOptions so;
                so.layout = &layout;
                so.uniformBuffers = statics;
                so.uniformBufferCount = 1;
                so.dynamicUniformBuffers = dynamics;
                so.dynamicUniformBufferCount = 1;
                so.storageBuffers = storages;
                so.storageBufferCount = 1;
                so.textures = textures;
                so.textureCount = 14;
                so.samplers = samplers;
                so.samplerCount = 2;
                probeSet = Graphics::createShaderResourceSet(so);
                if (probeSet) { std::memcpy(probeHandles, now, sizeof(now)); }
                else {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !probeAlerted) {
                        YR_DEBUG_ALERT("View3D: 세트 1 프로브 판을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                        probeAlerted = true;
                    }
                    for (const detail::GfxObject*& h : probeHandles) { h = nullptr; }
                }
            }
        }
        else if (probeSet) {
            probeSet = ShaderResourceSet();
            for (const detail::GfxObject*& h : probeHandles) { h = nullptr; }
        }

        // 8e. 마스크 판(머리말 "마스크"): 노드 빌더의 씬(없으면 씬 0)의 첫 조합 칸·빛 수·표시 비트와 세트 1 버퍼를 노드에 주고, 노드가 이번에
        //     돌면 든 핸들이 바뀔 때 판을 다시 만듭니다(정적 UBO 0 + 보통 판 UBO 1 + 단어 2 + 아틀라스 3 + 안내 4 + 비교 5 + 점 6).
        bool maskRunning = false;
        if (rayShadowMask && set && rayShadowMask->isCreated()) {
            uint32_t maskScene = 0;
            const SceneAccelBuilder* maskAccel = rayShadowMask->getAccel();
            for (size_t k = 0; maskAccel && k < links.size(); ++k) {
                if (links[k].scene == maskAccel->getScene()) { maskScene = static_cast<uint32_t>(k); break; }
            }
            if (maskAccel && maskScene < links.size() && links[maskScene].scene == maskAccel->getScene()) {
                const Link& ml = links[maskScene];   // 빛 블록은 5 단계, 세트 1 버퍼는 8 단계에서 만듦
                const uint32_t maskSlot = maskScene * static_cast<uint32_t>(combos.size());
                // 클러스터 판(yr_ray_shadow_mask.h 머리말 "빛"): 그 칸(첫 조합)에 클러스터가 있으면 빛 번호는 방향광 + 클러스터 빛 배열
                const bool maskClustered = clusterSet && !clusterGrids.empty() && clusterGrids[0].ok && maskSlot < clusterWords.size()
                                           && !clusterWords[maskSlot].empty();
                const uint32_t maskLights = maskClustered ? ml.lights.counts.z + static_cast<uint32_t>(ml.clusterLights.size()) : ml.lights.counts.x;
                maskRunning = rayShadowMask->update(rayQuery ? buffer : UniformBuffer(), maskSlot, maskLights, ml.rayShadowBits,
                                                    maskClustered ? &clusterBuffer : nullptr);
            }
            else {
                static const Array<uint32_t> none;
                rayShadowMask->update(UniformBuffer(), 0, 0, none, nullptr);   // 돌지 않음
            }
            rayMaskScene = maskScene;
            if (maskRunning) {
                const detail::GfxObject* now[6] = { rayShadowMask->params.get(), buffer.get(), rayShadowMask->words.get(), atlas.get(),
                    rayShadowMask->guideTexture.get(), rayShadowMask->pointSampler.get() };
                if (!rayMaskSet || std::memcmp(now, rayMaskHandles, sizeof(now)) != 0) {
                    ShaderSetLayout layout{};
                    yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                    yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                    layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)] = 1;
                    layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                    layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] = 1;
                    layout.readonlyStorage = 1u;
                    layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 2;   // 아틀라스 · 안내
                    layout.textureSplits = 1u << 1;                                                  // 변수 둘(yr_shader_format.h "바인딩 모델")
                    layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 2;           // 비교 · 점
                    layout.samplerSplits = 1u << 1;
                    const UniformBuffer* statics[1] = { &rayShadowMask->params };
                    const UniformBuffer* dynamics[1] = { &buffer };
                    const StorageBuffer* storages[1] = { &rayShadowMask->words };
                    const Texture* textures[2] = { &atlas, &rayShadowMask->guideTexture };
                    const Sampler* samplers[2] = { &shadowSampler, &rayShadowMask->pointSampler };
                    ShaderResourceSetCreationOptions so;
                    so.layout = &layout;
                    so.uniformBuffers = statics;
                    so.uniformBufferCount = 1;
                    so.dynamicUniformBuffers = dynamics;
                    so.dynamicUniformBufferCount = 1;
                    so.storageBuffers = storages;
                    so.storageBufferCount = 1;
                    so.textures = textures;
                    so.textureCount = 2;
                    so.samplers = samplers;
                    so.samplerCount = 2;
                    rayMaskSet = Graphics::createShaderResourceSet(so);
                    if (rayMaskSet) { std::memcpy(rayMaskHandles, now, sizeof(now)); }
                    else {
                        if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !rayMaskAlerted) {
                            YR_DEBUG_ALERT("View3D: 세트 1 마스크 판을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                            rayMaskAlerted = true;
                        }
                        for (const detail::GfxObject*& h : rayMaskHandles) { h = nullptr; }
                    }
                }
            }
        }
        if (!maskRunning && rayMaskSet) {
            rayMaskSet = ShaderResourceSet();
            for (const detail::GfxObject*& h : rayMaskHandles) { h = nullptr; }
        }
        // 8f. forward+ 마스크 판(머리말 "마스크"): 마스크 판 + 클러스터 칸(정적 UBO 0 + 보통 판 UBO 1 + 단어 2 + 클러스터 3 + 아틀라스 4 +
        //     안내 5 + 비교 6 + 점 7, 동적 번호는 UBO 칸·저장 버퍼 칸 순서이고 둘 다 viewSlot).
        if (maskRunning && rayMaskSet && clusterSet) {
            const detail::GfxObject* now[7] = { rayShadowMask->params.get(), buffer.get(), rayShadowMask->words.get(), clusterBuffer.get(), atlas.get(),
                rayShadowMask->guideTexture.get(), rayShadowMask->pointSampler.get() };
            if (!rayMaskClusterSet || std::memcmp(now, rayMaskClusterHandles, sizeof(now)) != 0) {
                ShaderSetLayout layout{};
                yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)] = 1;
                layout.readonlyStorage = 1u | 2u;   // 단어·클러스터 칸 읽기 전용
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 2;   // 아틀라스 · 안내
                layout.textureSplits = 1u << 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 2;           // 비교 · 점
                layout.samplerSplits = 1u << 1;
                const UniformBuffer* statics[1] = { &rayShadowMask->params };
                const UniformBuffer* dynamics[1] = { &buffer };
                const StorageBuffer* storages[1] = { &rayShadowMask->words };
                const StorageBuffer* dynamicStorages[1] = { &clusterBuffer };
                const Texture* textures[2] = { &atlas, &rayShadowMask->guideTexture };
                const Sampler* samplers[2] = { &shadowSampler, &rayShadowMask->pointSampler };
                ShaderResourceSetCreationOptions so;
                so.layout = &layout;
                so.uniformBuffers = statics;
                so.uniformBufferCount = 1;
                so.dynamicUniformBuffers = dynamics;
                so.dynamicUniformBufferCount = 1;
                so.storageBuffers = storages;
                so.storageBufferCount = 1;
                so.dynamicStorageBuffers = dynamicStorages;
                so.dynamicStorageBufferCount = 1;
                so.textures = textures;
                so.textureCount = 2;
                so.samplers = samplers;
                so.samplerCount = 2;
                rayMaskClusterSet = Graphics::createShaderResourceSet(so);
                if (rayMaskClusterSet) { std::memcpy(rayMaskClusterHandles, now, sizeof(now)); }
                else {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !rayMaskAlerted) {
                        YR_DEBUG_ALERT("View3D: 세트 1 forward+ 마스크 판을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                        rayMaskAlerted = true;
                    }
                    for (const detail::GfxObject*& h : rayMaskClusterHandles) { h = nullptr; }
                }
            }
        }
        else if (rayMaskClusterSet) {
            rayMaskClusterSet = ShaderResourceSet();
            for (const detail::GfxObject*& h : rayMaskClusterHandles) { h = nullptr; }
        }
        // 8g. 프로브 마스크 판(머리말 "마스크"·"프로브"): 프로브 판과 마스크 판을 합친 것(ProbeParams + 마스크 값 0 + 보통 판 UBO 1 + [기록, 단어] 2 +
        //     아틀라스 3 + irradiance 4 + 클립맵 5(12) + 안내 6 + 비교 7 + 선형 8 + 점 9 — light_layout.glsl 표). 세트마다 정적 UBO 가 하나라 두 노드의
        //     값(CPU 사본)을 이 보기의 버퍼 하나에 이어 씁니다.
        if (maskRunning && rayMaskSet && probeSet) {
            if (!probeMaskParams) {
                UniformBufferCreationOptions uo;
                uo.size = sizeof(probeGI->paramsCopy) + sizeof(rayShadowMask->paramsCopy);
                probeMaskParams = Graphics::createUniformBuffer(uo);
            }
            uint32_t joined[sizeof(probeGI->paramsCopy) / 4 + sizeof(rayShadowMask->paramsCopy) / 4];
            std::memcpy(joined, probeGI->paramsCopy, sizeof(probeGI->paramsCopy));
            std::memcpy(joined + sizeof(probeGI->paramsCopy) / 4, rayShadowMask->paramsCopy, sizeof(rayShadowMask->paramsCopy));
            if (probeMaskParams) { probeMaskParams.update(joined); }
            const uint32_t levels = probeGI->getOptions().clipmapLevels;
            const Texture* clip[12];
            for (uint32_t i = 0; i < 12; ++i) { clip[i] = &probeGI->clipmap[i < levels * 3 ? i : i % 3]; }
            const detail::GfxObject* now[20] = { probeMaskParams.get(), rayShadowMask->pointSampler.get(), buffer.get(), probeGI->records.get(),
                rayShadowMask->words.get(), atlas.get(), probeGI->atlas.get(), rayShadowMask->guideTexture.get() };
            for (uint32_t i = 0; i < 12; ++i) { now[8 + i] = clip[i]->get(); }
            if (probeMaskParams && (!probeRayMaskSet || std::memcmp(now, probeRayMaskHandles, sizeof(now)) != 0)) {
                ShaderSetLayout layout{};
                yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] = 2;      // 배열 하나(기록, 단어)
                layout.readonlyStorage = 1u;
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = 15;   // 아틀라스 · irradiance · 클립맵 12 · 안내
                layout.textureSplits = (1u << 1) | (1u << 2) | (1u << 14);                       // 변수 넷(yr_shader_format.h "바인딩 모델")
                layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = 3;            // 비교 · 선형 · 점
                layout.samplerSplits = (1u << 1) | (1u << 2);
                const UniformBuffer* statics[1] = { &probeMaskParams };
                const UniformBuffer* dynamics[1] = { &buffer };
                const StorageBuffer* storages[2] = { &probeGI->records, &rayShadowMask->words };
                const Texture* textures[15] = { &atlas, &probeGI->atlas };
                for (uint32_t i = 0; i < 12; ++i) { textures[2 + i] = clip[i]; }
                textures[14] = &rayShadowMask->guideTexture;
                const Sampler* samplers[3] = { &shadowSampler, &probeGI->linearSampler, &rayShadowMask->pointSampler };
                ShaderResourceSetCreationOptions so;
                so.layout = &layout;
                so.uniformBuffers = statics;
                so.uniformBufferCount = 1;
                so.dynamicUniformBuffers = dynamics;
                so.dynamicUniformBufferCount = 1;
                so.storageBuffers = storages;
                so.storageBufferCount = 2;
                so.textures = textures;
                so.textureCount = 15;
                so.samplers = samplers;
                so.samplerCount = 3;
                probeRayMaskSet = Graphics::createShaderResourceSet(so);
                if (probeRayMaskSet) { std::memcpy(probeRayMaskHandles, now, sizeof(now)); }
                else {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !rayMaskAlerted) {
                        YR_DEBUG_ALERT("View3D: 세트 1 프로브 마스크 판을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                        rayMaskAlerted = true;
                    }
                    for (const detail::GfxObject*& h : probeRayMaskHandles) { h = nullptr; }
                }
            }
        }
        else if (probeRayMaskSet) {
            probeRayMaskSet = ShaderResourceSet();
            for (const detail::GfxObject*& h : probeRayMaskHandles) { h = nullptr; }
        }

        // 8h. SSAO(머리말 "SSAO"): 노드에 세트 1 버퍼·첫 씬의 첫 조합 칸·끊김을 줍니다(노드는 그 프레임에만 돎).
        if (ambientOcclusion) { ambientOcclusion->update(set ? buffer : UniformBuffer(), 0, probeCut); }
        // 8h-2. SSR(머리말 "SSR"): SSAO 와 같음.
        if (screenSpaceReflection) { screenSpaceReflection->update(set ? buffer : UniformBuffer(), 0, probeCut); }
        // 8h-3. 접촉 그림자(머리말 "접촉"): 세트 1 버퍼·칸(끊김은 보지 않음).
        if (contactShadow) { contactShadow->update(set ? buffer : UniformBuffer(), 0); }

        // 8i. 화면 공간 판(머리말 "화면 공간 판"): 조합(비트 AO 1·SSR 2·접촉 4 의 일곱) × (보통·프로브)마다 노드 출력(가림·반사·접촉)과 점 샘플러를
        // 보통 판·프로브 판 뒤에 붙인 것. 켠 효과의 노드에 출력이 없거나(프로브 꼴은 프로브 판이 없거나) 하면 그 판을 비우고, 든 핸들이 바뀌면 다시 만듭니다.
        {
            const bool aoOut = ambientOcclusion && ambientOcclusion->outputTexture && ambientOcclusion->pointSampler;
            const bool ssrOut = screenSpaceReflection && screenSpaceReflection->output() && screenSpaceReflection->pointSampler;
            const bool contactOut = contactShadow && contactShadow->output() && contactShadow->pointSampler;
            const Sampler* point = aoOut ? &ambientOcclusion->pointSampler : ssrOut ? &screenSpaceReflection->pointSampler
                                 : contactOut ? &contactShadow->pointSampler : nullptr;
            const uint32_t levels = probeSet ? probeGI->getOptions().clipmapLevels : 0u;
            for (uint32_t pi = 0; pi < 2; ++pi) {
                for (uint32_t bits = 1; bits <= 7; ++bits) {
                    ShaderResourceSet& target = screenSets[pi][bits - 1];
                    const detail::GfxObject** handles = screenHandles[pi][bits - 1];
                    const bool wantAo = (bits & 1u) != 0, wantSsr = (bits & 2u) != 0, wantContact = (bits & 4u) != 0;
                    const bool ready = set && atlas && shadowSampler && (!wantAo || aoOut) && (!wantSsr || ssrOut) && (!wantContact || contactOut)
                                    && (pi == 0 || probeSet);
                    if (!ready) {
                        if (target) {
                            target = ShaderResourceSet();
                            std::memset(handles, 0, sizeof(screenHandles[0][0]));
                        }
                        continue;
                    }
                    // 텍스처: 보통 = 아틀라스 [가림] [반사] [접촉], 프로브 = 아틀라스 irradiance 클립맵 12 [가림] [반사] [접촉]
                    const Texture* textures[17];   // 많아야 아틀라스 1 + 프로브 아틀라스 1 + 클립맵 12 + 가림·반사·접촉 3(now·screenHandles 의 21 과 짝)
                    uint32_t textureCount = 0;
                    uint32_t textureSplits = 0;
                    textures[textureCount++] = &atlas;
                    if (pi == 1) {
                        textureSplits |= 1u << textureCount;
                        textures[textureCount++] = &probeGI->atlas;
                        textureSplits |= 1u << textureCount;
                        for (uint32_t i = 0; i < 12; ++i) { textures[textureCount++] = &probeGI->clipmap[i < levels * 3 ? i : i % 3]; }
                    }
                    if (wantAo) {
                        textureSplits |= 1u << textureCount;
                        textures[textureCount++] = &ambientOcclusion->outputTexture;
                    }
                    if (wantSsr) {
                        textureSplits |= 1u << textureCount;
                        textures[textureCount++] = &screenSpaceReflection->output();
                    }
                    if (wantContact) {
                        textureSplits |= 1u << textureCount;
                        textures[textureCount++] = &contactShadow->output();
                    }
                    const Sampler* samplers[3];
                    uint32_t samplerCount = 0;
                    samplers[samplerCount++] = &shadowSampler;
                    if (pi == 1) { samplers[samplerCount++] = &probeGI->linearSampler; }
                    samplers[samplerCount++] = point;
                    const detail::GfxObject* now[21] = {};
                    uint32_t h = 0;
                    now[h++] = buffer.get();
                    if (pi == 1) {
                        now[h++] = probeGI->params.get();
                        now[h++] = probeGI->records.get();
                    }
                    for (uint32_t i = 0; i < textureCount; ++i) { now[h++] = textures[i]->get(); }
                    now[h++] = point->get();
                    if (target && std::memcmp(now, handles, sizeof(now)) == 0) { continue; }
                    ShaderSetLayout layout{};
                    yr::fill(layout.d3d11Register, layout.d3d11Register + sizeof(layout.d3d11Register) / sizeof(layout.d3d11Register[0]), SHADER_NO_REGISTER);
                    yr::fill(layout.d3d12Register, layout.d3d12Register + sizeof(layout.d3d12Register) / sizeof(layout.d3d12Register[0]), SHADER_NO_REGISTER);
                    layout.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] = 1;
                    layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] = textureCount;
                    layout.textureSplits = textureSplits;                                          // 변수마다(yr_shader_format.h "바인딩 모델")
                    layout.count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)] = samplerCount;
                    layout.samplerSplits = pi == 1 ? (1u << 1) | (1u << 2) : 1u << 1;
                    const UniformBuffer* statics[1] = { pi == 1 ? &probeGI->params : nullptr };
                    const UniformBuffer* dynamics[1] = { &buffer };
                    const StorageBuffer* storages[1] = { pi == 1 ? &probeGI->records : nullptr };
                    ShaderResourceSetCreationOptions so;
                    if (pi == 1) {
                        layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)] = 1;
                        layout.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] = 1;
                        layout.readonlyStorage = 1u;
                        so.uniformBuffers = statics;
                        so.uniformBufferCount = 1;
                        so.storageBuffers = storages;
                        so.storageBufferCount = 1;
                    }
                    so.layout = &layout;
                    so.dynamicUniformBuffers = dynamics;
                    so.dynamicUniformBufferCount = 1;
                    so.textures = textures;
                    so.textureCount = textureCount;
                    so.samplers = samplers;
                    so.samplerCount = samplerCount;
                    target = Graphics::createShaderResourceSet(so);
                    if (target) { std::memcpy(handles, now, sizeof(now)); }
                    else {
                        if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !screenAlerted) {
                            YR_DEBUG_ALERT("View3D: 세트 1 화면 공간 판을 만들지 못함", pi, bits, static_cast<uint32_t>(Graphics::lastResult()));
                            screenAlerted = true;
                        }
                        std::memset(handles, 0, sizeof(screenHandles[0][0]));
                    }
                }
            }
        }
#endif

        // 9. 파이프라인: 노드마다 그 타깃 배치로, 노드의 종류마다 보이는 항목의 머티리얼을 준비합니다(record 는 찾기만). 화면 노드는
        //    스왑체인이 아직 없으면(색 NONE) 건너뜁니다. 바로 앞 항목과 같은 머티리얼은 다시 부르지 않습니다.
        for (const Target& t : targets) {
            TargetLayout layout;
            if (t.pass || t.subpass) {
                const RenderPass rp = t.pass ? t.pass->getPass() : t.subpass->getChain().pass(t.subpass->getSubpass());
                if (!rp) { continue; }
                layout = rp.targetLayout();
            }
            else {
                layout = t.present->targetLayout();
                if (layout.color[0] == TextureFormat::NONE) { continue; }
            }
            const bool clusteredTarget = clusterSet && t.combo < clusterGrids.size() && clusterGrids[t.combo].ok;
            for (uint32_t p = 0; p < t.passCount; ++p) {
                const ScenePass kind = t.passes[p];
                const Material* last = nullptr;
                for (const Link& l : links) {
                    const Scene3DBase& sc = *l.scene;
                    for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
                        const Scene3DBase::Block& b = sc.blocks[k];
                        for (uint32_t j = 0; j < l.count[k]; ++j) {
                            const RenderItem3DBase* item = b.items[l.indices[k][j]];
                            Material* m = item->passMaterial(kind);
                            if (!m) { continue; }
#ifndef NDEBUG
                            // 메시 꼴과 조리법의 정점 꼴(SceneGeometry::vertexLayout, spec-07b Q2)
                            const MeshVertexLayout& vl = item->getGeometry().vertexLayout;
                            const PipelineCreationOptions* po = vl.empty() ? nullptr : m->passOptions(kind);
                            if (po && !vl.matches(*po)) {
                                YR_DEBUG_ALERT("View3D: 항목 메시의 정점 꼴이 머티리얼 조리법과 다름", kind.index(), uint32_t(vl.stride), po->vertexStride);
                            }
#endif
                            if (m == last) { continue; }
                            m->prepare(kind, layout, clusteredTarget);
                            last = m;
                        }
                    }
                }
            }
        }
    }

    // ================================================================ SceneAccelBuilder

    SceneAccelBuilder::SceneAccelBuilder() : ComputeGraph(this) { setDebugName("accel_build"); }   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)

    SceneAccelBuilder::~SceneAccelBuilder() {
        // 선행 연결은 ExecGraph 소멸자가 끊습니다. 씬 쪽 포인터만 비웁니다.
        if (scene && scene->accel == this) { scene->accel = nullptr; }
    }

    bool SceneAccelBuilder::setScene(Scene3DBase* scene_) {
        if (scene_ == scene) { return true; }
        if (scene_ && scene_->accel) { YR_DEBUG_ALERT("SceneAccelBuilder::setScene: 그 씬에 이미 다른 빌더가 있음"); return false; }
        if (scene) {
            scene->accel = nullptr;
            setPredecessor(0, nullptr);
        }
        scene = scene_;
        if (scene) {
            scene->accel = this;
            setPredecessor(0, static_cast<ExecGraph*>(scene));
        }
        return true;
    }

    uint64_t SceneAccelBuilder::memorySize() const {
        uint64_t n = tlas ? tlas.memorySize() : 0;
        for (const auto& kv : bottoms) {
            if (kv.second->blas) { n += kv.second->blas.memorySize(); }
        }
        return n;
    }

    size_t SceneAccelBuilder::BottomKeyHash::operator()(const BottomKey& k) const noexcept {
        uint64_t h = reinterpret_cast<uintptr_t>(k.mesh);
        h ^= (uint64_t(k.first) << 32 | k.count) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }

    void SceneAccelBuilder::gather() {
        if (!Graphics::supports(GfxFeature::RAY_QUERY)) { return; }
        for (auto& kv : bottoms) { kv.second->used = false; }
        deformingBottoms.clear();
        instances.clear();
        instanceBlas.clear();
        instanceFirst.clear();
        instanceMesh.clear();
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            const Scene3DBase::Block& b = scene->blocks[k];
            const uint32_t base = scene->instanceRecordBase(static_cast<SceneMotion>(k));
            for (uint32_t i = 0; i < static_cast<uint32_t>(b.items.size()); ++i) {
                const SceneGeometry& g = b.items[i]->getGeometry();
                if (g.kind != SceneGeometryKind::TRIANGLES || !g.mesh || g.instances || g.count == 0) { continue; }
                const BottomKey key{ g.mesh.get(), g.first, g.count };
                UniquePtr<Bottom>* found = bottoms.find(key);
                if (!found) {
                    auto owned = makeUnique<Bottom>();
                    Bottom& e = *owned;
                    e.mesh = g.mesh;
                    e.deforming = g.deforming;
                    BottomLevelCreationOptions bo;
                    bo.first = g.first;
                    bo.count = g.count;
                    bo.allowUpdate = g.deforming;
                    e.blas = Graphics::createBottomLevel(g.mesh, bo);
                    if (e.blas) { if (!e.deforming) { fresh.pushBack(e.blas); } }   // 모양이 바뀌는 것은 refit 이 처음 빌드도 함
                    // 갱신 가능 메시(UNSUPPORTED)는 머리말 "광선"대로 조용히 뺌
                    else if (Graphics::lastResult() != GfxResult::DEVICE_LOST && Graphics::lastResult() != GfxResult::UNSUPPORTED && !alerted) {
                        YR_DEBUG_ALERT("SceneAccelBuilder: BLAS 를 만들지 못함(그 메시는 넣지 않음)", static_cast<uint32_t>(Graphics::lastResult()));
                        alerted = true;
                    }
                    found = bottoms.tryEmplace(key, std::move(owned)).first;
                }
                Bottom& bottom = **found;
                if (bottom.deforming && !bottom.used && bottom.blas) { deformingBottoms.pushBack(&bottom); }   // 같은 BLAS 의 인스턴스가 여럿이어도 한 번
                bottom.used = true;
                if (!bottom.blas) { continue; }
                AccelerationInstance a;
                std::memcpy(a.transform, b.records[i].world, sizeof(a.transform));
                a.customIndex = base + i;
                const Material* material = b.items[i]->getMaterial();   // 머리말 "광선" — 반투명은 그림자 광선에 가리지 않음
                a.mask = material && material->isTranslucent() ? SCENE_RAY_MASK_TRANSLUCENT : SCENE_RAY_MASK_OPAQUE;
                a.bottomLevel = &bottom.blas;
                instances.pushBack(a);
                instanceBlas.pushBack(bottom.blas.get());
                if (geometryAccess == SceneGeometryAccess::POOL) {
                    instanceFirst.pushBack(g.first);
                    instanceMesh.pushBack(&bottom.mesh);
                }
            }
        }
        // 이번에 쓰지 않은 BLAS 는 놓습니다(지난 TLAS 가 쥔 참조는 그 제출이 끝난 뒤 풀림).
        for (auto it = bottoms.begin(); it != bottoms.end();) {
            if (it->second->used) { ++it; }
            else { it = bottoms.erase(it); }
        }

        // 기하 풀(SceneGeometryAccess::POOL): 인스턴스가 쓰는 메시(처음 나온 차례)가 지난 풀과 다르면 풀을 새로 만들어 통째로 복사하고,
        // 표(인스턴스 칸 번호 자리)를 다시 짜서 바뀌었으면 올립니다.
        if (geometryAccess == SceneGeometryAccess::POOL) {
            Array<const detail::GfxObject*> meshes;
            Array<uint32_t> meshOf(instances.size());
            Array<const Mesh*> handles;
            for (size_t k = 0; k < instances.size(); ++k) {
                const detail::GfxObject* m = instanceMesh[k]->get();
                const auto found = yr::find(meshes.begin(), meshes.end(), m);
                meshOf[k] = static_cast<uint32_t>(found - meshes.begin());
                if (found == meshes.end()) {
                    meshes.pushBack(m);
                    handles.pushBack(instanceMesh[k]);
                }
            }
            bool samePool = meshes.size() == poolMeshes.size() && pool;
            for (size_t k = 0; samePool && k < meshes.size(); ++k) { samePool = poolMeshes[k].mesh.get() == meshes[k]; }
            if (!samePool && !meshes.empty()) {
                Array<PoolMesh> next;
                uint64_t total = 0;
                for (const Mesh* handle : handles) {
                    PoolMesh p;
                    p.mesh = *handle;
                    p.layout = handle->byteLayout();
                    p.offset = static_cast<uint32_t>(total);
                    total = (total + p.layout.size + 15) & ~uint64_t(15);
                    next.pushBack(p);
                }
                StorageBuffer madePool;
                if (total > 0 && total <= UINT32_MAX) {
                    StorageBufferCreationOptions o;
                    o.size = static_cast<uint32_t>(total);
                    madePool = Graphics::createStorageBuffer(o);
                }
                if (madePool) {
                    pool = madePool;
                    poolMeshes.swap(next);
                    poolBytes = total;
                    poolDirty = true;
                }
                else if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !poolAlerted) {
                    YR_DEBUG_ALERT("SceneAccelBuilder: 기하 풀을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()), total);
                    poolAlerted = true;
                }
            }
            uint32_t need = 0;
            for (const AccelerationInstance& a : instances) { need = yr::max(need, a.customIndex + 1); }
            Array<uint32_t> words(size_t(yr::max(need, 1u)) * 8, 0u);
            const bool poolMatches = poolMeshes.size() == meshes.size();
            for (size_t k = 0; poolMatches && k < instances.size(); ++k) {
                const PoolMesh& p = poolMeshes[meshOf[k]];
                const MeshByteLayout& l = p.layout;
                uint32_t* e = &words[size_t(instances[k].customIndex) * 8];
                if (l.vertexStride == 0 || (l.vertexStride & 3u) || (l.positionOffset & 3u)) { continue; }   // 머리말: 4 의 배수만
                e[0] = p.offset;
                e[1] = l.vertexStride;
                e[2] = l.positionOffset;
                e[3] = static_cast<uint32_t>(l.positionFormat);
                e[4] = p.offset + l.indexOffset;
                e[5] = l.indexSize;
                e[6] = instanceFirst[k];
                e[7] = 1;
            }
            if (words != tableWords || !table) {
                const uint64_t bytes = words.size() * 4;
                if (!table || bytes > tableBytes) {
                    StorageBufferCreationOptions o;
                    o.size = static_cast<uint32_t>(yr::max<uint64_t>(bytes, tableBytes * 2));
                    o.fixed = false;
                    StorageBuffer made = Graphics::createStorageBuffer(o);
                    if (made) {
                        table = made;
                        tableBytes = o.size;
                    }
                    else if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !poolAlerted) {
                        YR_DEBUG_ALERT("SceneAccelBuilder: 기하 표를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                        poolAlerted = true;
                    }
                }
                if (table && table.update(words.data(), 0, 0, static_cast<uint32_t>(bytes))) { tableWords.swap(words); }
            }
        }
        instanceFirst.clear();
        instanceMesh.clear();
        const uint32_t count = static_cast<uint32_t>(instances.size());
        bool same = tlas && count == lastInstances.size();
        for (uint32_t i = 0; same && i < count; ++i) {
            const AccelerationInstance& a = instances[i];
            const AccelerationInstance& o = lastInstances[i];
            same = instanceBlas[i] == lastBlas[i] && a.customIndex == o.customIndex && a.mask == o.mask
                && std::memcmp(a.transform, o.transform, sizeof(a.transform)) == 0;
        }
        if (same) { return; }
        if (!tlas || count > tlas.capacity()) {
            const uint32_t cap = yr::max(count, tlas ? tlas.capacity() * 2 : 16u);
            AccelerationStructure t = Graphics::createTopLevel(cap);
            if (!t) {   // 지난 TLAS 그대로, 다음 씬 갱신에서 다시
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !alerted) {
                    YR_DEBUG_ALERT("SceneAccelBuilder: TLAS 를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    alerted = true;
                }
                return;
            }
            tlas = t;
        }
        if (!tlas.update(instances.data(), count)) {
            YR_DEBUG_ALERT("SceneAccelBuilder: TLAS 인스턴스를 바꾸지 못함(사용자 번호가 24비트를 넘음)", count);
            return;
        }
        lastInstances.swap(instances);
        lastBlas.swap(instanceBlas);
    }

    void SceneAccelBuilder::setGeometryAccess(SceneGeometryAccess access) {
        if (static_cast<uint32_t>(access) > static_cast<uint32_t>(SceneGeometryAccess::POOL)) {
            YR_DEBUG_ALERT("SceneAccelBuilder::setGeometryAccess: 열거형 밖", static_cast<uint32_t>(access));
            return;
        }
        geometryAccess = access;
        if (access == SceneGeometryAccess::NONE) {
            pool = table = StorageBuffer();
            poolMeshes.clear();
            tableWords.clear();
            poolBytes = tableBytes = 0;
            poolDirty = false;
        }
    }

    void SceneAccelBuilder::record(ComputePass& pass) {
        if (poolDirty && pool) {   // 기하 풀(머리말): 메시마다 버퍼 한 벌을 그 자리로
            for (const PoolMesh& p : poolMeshes) { pass.copyMesh(p.mesh, pool, p.offset); }
            poolDirty = false;
        }
        if (!tlas) { return; }
        for (const AccelerationStructure& b : fresh) { pass.build(b); }
        // 모양이 바뀌는 BLAS(스키닝 출력, spec-58 AN4): 앞 노드(Skinning)가 쓴 메시로 refit, 간격마다 처음부터
        for (Bottom* d : deformingBottoms) { pass.refit(d->blas, ++d->refits % SCENE_DEFORM_REBUILD_FRAMES == 0); }
        if (!fresh.empty() || !deformingBottoms.empty()) { pass.memoryBarrier(); }   // BLAS 쓰기 → TLAS 빌드의 읽기
        fresh.clear();
        deformingBottoms.clear();
        pass.build(tlas);
    }

    // ================================================================ ShadowAtlas

    ShadowAtlas::~ShadowAtlas() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백·보기 등록은 여기서(노드가 살아 있고 아직 이것이 선행일 때만).
        clearTarget();
    }

    bool ShadowAtlas::setTarget(PassGraph* node_, int key_, const ScenePass* passes_, uint32_t count) {
        if (!node_) { YR_DEBUG_ALERT("ShadowAtlas::setTarget: nullptr"); return false; }
        if (count == 0 || count > SCENE_PASS_MAX || !passes_) { YR_DEBUG_ALERT("ShadowAtlas::setTarget: 종류 목록이 잘못됨", count); return false; }
        for (uint32_t i = 0; i < count; ++i) {
            if (!passes_[i].isValid()) { YR_DEBUG_ALERT("ShadowAtlas::setTarget: 빈 종류", i); return false; }
        }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("ShadowAtlas::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        for (uint32_t i = 0; i < count; ++i) { passes[i] = passes_[i]; }
        passCount = count;
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    void ShadowAtlas::clearTarget() {
        if (node && hasSuccessor(node)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            for (const Entry& e : entries) {
                if (node->getPredecessor(e.key) == static_cast<ExecGraph*>(e.view)) { e.view->removeTarget(node); }   // 살아 있는 보기만
            }
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        entries.clear();
        node = nullptr;
        passCount = 0;
    }

    bool ShadowAtlas::addView(View3D* view, int key_, float x, float y, float width, float height) {
        if (!node || !hasSuccessor(node)) { YR_DEBUG_ALERT("ShadowAtlas::addView: 타깃이 없음"); return false; }
        if (!view) { YR_DEBUG_ALERT("ShadowAtlas::addView: nullptr"); return false; }
        if (key_ == key) { YR_DEBUG_ALERT("ShadowAtlas::addView: 아틀라스의 키와 같음", key_); return false; }
        if (!(width > 0.0f && height > 0.0f && std::isfinite(x) && std::isfinite(y) && std::isfinite(width) && std::isfinite(height))) {
            YR_DEBUG_ALERT("ShadowAtlas::addView: 칸이 잘못됨");
            return false;
        }
        for (const Entry& e : entries) {
            if (e.view == view) { YR_DEBUG_ALERT("ShadowAtlas::addView: 이미 있는 보기"); return false; }
        }
        if (!view->addTarget(node, key_, passes, passCount, false)) { return false; }   // 실패는 addTarget 이 알림
        entries.pushBack({ view, key_, x, y, width, height });
        return true;
    }

    void ShadowAtlas::removeView(View3D* view) {
        for (size_t i = 0; i < entries.size(); ++i) {
            const Entry& e = entries[i];
            if (e.view != view) { continue; }
            if (node && hasSuccessor(node) && node->getPredecessor(e.key) == static_cast<ExecGraph*>(e.view)) { e.view->removeTarget(node); }
            entries.erase(entries.begin() + std::ptrdiff_t(i));
            return;
        }
        YR_DEBUG_ALERT("ShadowAtlas::removeView: 등록하지 않은 보기");
    }

    void ShadowAtlas::execute() {
        // 노드가 먼저 소멸했으면 보기를 만지지 않고 비웁니다. 보기가 먼저 소멸했거나(그 키 자리가 비거나 바뀜) 윗단이 키를 덮어쓴 칸은 뺍니다.
        if (!node || !hasSuccessor(node)) { entries.clear(); node = nullptr; return; }
        entries.erase(yr::removeIf(entries.begin(), entries.end(),
                                     [this](const Entry& e) { return node->getPredecessor(e.key) != static_cast<ExecGraph*>(e.view); }),
                      entries.end());
    }

    void ShadowAtlas::record(RenderPass& pass) {
        for (const Entry& e : entries) {
            if (node->getPredecessor(e.key) != static_cast<ExecGraph*>(e.view)) { continue; }   // 실행 뒤 그래프는 바뀌지 않지만 안전망
            pass.setViewport(e.x, e.y, e.width, e.height);
            e.view->record(pass);
        }
    }

    // ================================================================ Scene3D<Source>

    template<class Source>
    void Scene3D<Source>::execute() {
        ++revision;
        // 1. 대기 목록: 첫 당김 후 구분의 구획 끝에 붙입니다.
        for (size_t p = 0; p < pending.items.size(); ++p) {
            RenderItem3DBase* item = pending.items[p];
            const uint32_t slot = pending.registrationSlot[p];
            RenderItem3DBase::Registration& reg = item->registrations[slot];
            Block& b = blocks[static_cast<uint32_t>(item->motion)];
            const uint32_t i = static_cast<uint32_t>(b.items.size());
            const cmat4 m = static_cast<RenderItem3D<Source>*>(item)->source.getGlobalTransform();
            b.items.pushBack(item);
            b.registrationSlot.pushBack(slot);
            if (boundsType == SceneBounds::AABB) {
                b.cx.push(0); b.cy.push(0); b.cz.push(0);
                b.ex.push(0); b.ey.push(0); b.ez.push(0);
            }
            else {
                b.cx.push(0); b.cy.push(0); b.cz.push(0);
                b.r.push(0);
            }
            b.instances.emplaceBack();
            b.records.emplaceBack();
            writeInstance(b, i, *item, m, true);
            if (item->motion == SceneMotion::STATIC) { b.stale = true; b.recordStale = true; }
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
                writeInstance(b, i, *b.items[i], m, false);
            }
        }

        // 3. SEMI: 마지막으로 쓴 행렬·사용자 값과 메모리가 다를 때만 다시 씀.
        {
            Block& b = blocks[static_cast<uint32_t>(SceneMotion::SEMI)];
            for (uint32_t i = 0; i < b.items.size(); ++i) {
                const cmat4 m = static_cast<RenderItem3D<Source>*>(b.items[i])->source.getGlobalTransform();
                const SceneInstanceData& d = b.instances[i];
                if (std::memcmp(&m, &d.model, sizeof(cmat4)) == 0 && std::memcmp(&b.items[i]->userData, &d.user, sizeof(vec4)) == 0) { continue; }
                writeInstance(b, i, *b.items[i], m, false);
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

        // 6. 빛: 항목과 같은 차례(대기 승격 → DYNAMIC 전부 → SEMI 는 행렬·값이 다를 때만 → 디버그 STATIC 검사). GPU 로 올리지 않고
        //    보기 갱신이 컬링해 세트 1 칸에 씁니다.
        for (size_t p = 0; p < lightPending.lights.size(); ++p) {
            SceneLightBase* light = lightPending.lights[p];
            const uint32_t slot = lightPending.registrationSlot[p];
            SceneLightBase::Registration& reg = light->registrations[slot];
            LightBlock& b = lightBlocks[static_cast<uint32_t>(light->motion)];
            const uint32_t i = static_cast<uint32_t>(b.lights.size());
            const cmat4 m = static_cast<SceneLight<Source>*>(light)->source.getGlobalTransform();
            b.lights.pushBack(light);
            b.registrationSlot.pushBack(slot);
            b.cx.push(0); b.cy.push(0); b.cz.push(0); b.r.push(0);
            b.data.emplaceBack();
            b.models.emplaceBack();
            b.params.emplaceBack();
            writeLight(b, i, *light, m);
            reg.index = i;
            reg.pending = false;
        }
        lightPending.lights.clear();
        lightPending.registrationSlot.clear();
        {
            LightBlock& b = lightBlocks[static_cast<uint32_t>(SceneMotion::DYNAMIC)];
            for (uint32_t i = 0; i < b.lights.size(); ++i) {
                writeLight(b, i, *b.lights[i], static_cast<SceneLight<Source>*>(b.lights[i])->source.getGlobalTransform());
            }
        }
        {
            LightBlock& b = lightBlocks[static_cast<uint32_t>(SceneMotion::SEMI)];
            for (uint32_t i = 0; i < b.lights.size(); ++i) {
                const cmat4 m = static_cast<SceneLight<Source>*>(b.lights[i])->source.getGlobalTransform();
                if (std::memcmp(&m, &b.models[i], sizeof(cmat4)) == 0
                    && std::memcmp(&b.lights[i]->params, &b.params[i], sizeof(SceneLightBase::Params)) == 0) { continue; }
                writeLight(b, i, *b.lights[i], m);
            }
        }
#ifndef NDEBUG
        {
            const LightBlock& b = lightBlocks[static_cast<uint32_t>(SceneMotion::STATIC)];
            for (uint32_t i = 0; i < b.lights.size(); ++i) {
                const SceneLight<Source>* light = static_cast<const SceneLight<Source>*>(b.lights[i]);
                bool moved;
                if constexpr (std::is_same_v<Source, TransformTap<3>>) { moved = light->source.isDirty(); }
                else {
                    const cmat4 m = light->source.getGlobalTransform();
                    moved = std::memcmp(&m, &b.models[i], sizeof(cmat4)) != 0;
                }
                if (moved) { YR_DEBUG_ALERT("Scene3D: STATIC 으로 등록한 빛이 움직임(계약 위반)", i); }
            }
        }
#endif

        // 7. 가리개: 빛과 같은 차례. GPU 로 올리지 않고 보기 갱신이 컬링해 가림 버퍼에 그립니다.
        for (size_t p = 0; p < occluderPending.occluders.size(); ++p) {
            SceneOccluderBase* occluder = occluderPending.occluders[p];
            const uint32_t slot = occluderPending.registrationSlot[p];
            SceneOccluderBase::Registration& reg = occluder->registrations[slot];
            OccluderBlock& b = occluderBlocks[static_cast<uint32_t>(occluder->motion)];
            const uint32_t i = static_cast<uint32_t>(b.occluders.size());
            const cmat4 m = static_cast<SceneOccluder<Source>*>(occluder)->source.getGlobalTransform();
            b.occluders.pushBack(occluder);
            b.registrationSlot.pushBack(slot);
            b.cx.push(0); b.cy.push(0); b.cz.push(0);
            b.ex.push(0); b.ey.push(0); b.ez.push(0);
            b.data.emplaceBack();
            b.models.emplaceBack();
            b.params.emplaceBack();
            writeOccluder(b, i, *occluder, m);
            reg.index = i;
            reg.pending = false;
        }
        occluderPending.occluders.clear();
        occluderPending.registrationSlot.clear();
        {
            OccluderBlock& b = occluderBlocks[static_cast<uint32_t>(SceneMotion::DYNAMIC)];
            for (uint32_t i = 0; i < b.occluders.size(); ++i) {
                writeOccluder(b, i, *b.occluders[i], static_cast<SceneOccluder<Source>*>(b.occluders[i])->source.getGlobalTransform());
            }
        }
        {
            OccluderBlock& b = occluderBlocks[static_cast<uint32_t>(SceneMotion::SEMI)];
            for (uint32_t i = 0; i < b.occluders.size(); ++i) {
                const cmat4 m = static_cast<SceneOccluder<Source>*>(b.occluders[i])->source.getGlobalTransform();
                if (std::memcmp(&m, &b.models[i], sizeof(cmat4)) == 0
                    && std::memcmp(&b.occluders[i]->params, &b.params[i], sizeof(SceneOccluderBase::Params)) == 0) { continue; }
                writeOccluder(b, i, *b.occluders[i], m);
            }
        }
#ifndef NDEBUG
        {
            const OccluderBlock& b = occluderBlocks[static_cast<uint32_t>(SceneMotion::STATIC)];
            for (uint32_t i = 0; i < b.occluders.size(); ++i) {
                const SceneOccluder<Source>* occluder = static_cast<const SceneOccluder<Source>*>(b.occluders[i]);
                bool moved;
                if constexpr (std::is_same_v<Source, TransformTap<3>>) { moved = occluder->source.isDirty(); }
                else {
                    const cmat4 m = occluder->source.getGlobalTransform();
                    moved = std::memcmp(&m, &b.models[i], sizeof(cmat4)) != 0;
                }
                if (moved) { YR_DEBUG_ALERT("Scene3D: STATIC 으로 등록한 가리개가 움직임(계약 위반)", i); }
            }
        }
#endif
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
