// ShadowAtlas(그림자 맵 패스). 선언은 yr_scene.h.
#include "yr_scene.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"
#include "../core/yr_algorithm.h"

#include <cmath>

namespace yr {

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
}
