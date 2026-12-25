// 씬의 가리개 등록(SceneOccluderBase·Scene3DBase 의 가리개 묶음, S5). 선언은 yr_scene.h, 가림 계산은 yr_occlusion.cpp.
#include "yr_scene.h"
#include "../core/yr_log.h"
#include "../core/yr_algorithm.h"

#include <cmath>

namespace yr {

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
}
