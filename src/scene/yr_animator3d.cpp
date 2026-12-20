#include "yr_animator3d.h"

#include "../core/yr_model_asset.h"
#include "../core/yr_log.h"
#include "../core/yr_stage.h"
#include "yr_stage_scene.h"

#include <cmath>

namespace yr {

    bool Animator3D::bind(const ModelAsset& model, const Array<Transform3D<>*>& targets) {
        if (targets.size() != model.nodeCount()) { return false; }
        UniquePtr<AnimRig> r(new AnimRig());
        if (!AnimRig::fromModel(model, r.get())) { return false; }
        rig_ = static_cast<UniquePtr<AnimRig>&&>(r);
        targets_ = targets.clone();
        animated_.clear();
        player.setRig(rig_.get());
        return true;
    }

    void Animator3D::setClip(const AnimClipAsset* c, AnimLoop l) {
        animated_.clear();
        if (!rig_) { return; }
        player.setClip(c, l);
        if (!c) { return; }
        // 채널이 닿는 노드 표(노드 수만큼 표시 → 오름차순 목록)
        Array<uint8_t> mark(rig_->nodeCount(), uint8_t(0));
        for (uint32_t ch = 0; ch < uint32_t(c->channels().size()); ++ch) {
            const uint32_t n = player.channelNode(ch);
            if (n != AnimPlayer::NONE) { mark[n] = 1; }
        }
        for (uint32_t n = 0; n < rig_->nodeCount(); ++n) { if (mark[n]) { animated_.pushBack(n); } }
    }

    void Animator3D::start() {
        double s = double(speed) * double(TimelinePlayer::SPEED_ONE);
        if (!(s == s)) { s = 0; }
        if (s > 2147483647.0) { s = 2147483647.0; }
        if (s < -2147483647.0) { s = -2147483647.0; }
        player.time().setSpeed(int32_t(std::llround(s)));
        player.time().play();
    }

    bool Animator3D::applyExpose() {
        if (!rig_) { return expose.empty(); }
        bool ok = true;
        size_t at = 0;
        const size_t n = expose.size();
        while (at < n) {
            size_t end = at;
            while (end < n && expose[end] != ',') { ++end; }
            // "이름:r" · "이름:rw"(앞뒤 빈칸은 건너뜀)
            size_t b = at, e = end;
            while (b < e && expose[b] == ' ') { ++b; }
            while (e > b && expose[e - 1] == ' ') { --e; }
            size_t colon = e;
            while (colon > b && expose[colon - 1] != ':') { --colon; }
            if (b < e) {
                if (colon == b) { ok = false; }
                else {
                    const StringView name(expose.data() + b, colon - 1 - b);
                    const StringView mode(expose.data() + colon, e - colon);
                    const uint32_t node = rig_->find(name);
                    if (node == AnimPlayer::NONE) { ok = false; }
                    else if (mode == StringView("r", 1)) { player.expose(node, AnimAccess::READ); }
                    else if (mode == StringView("rw", 2)) { player.expose(node, AnimAccess::READ_WRITE); }
                    else { ok = false; }
                }
            }
            at = end + 1;
        }
        return ok;
    }

    Transform3D<>* Animator3D::attachPoint(StringView jointName) const {
        if (!rig_) { return nullptr; }
        const uint32_t n = rig_->find(jointName);
        return n == AnimPlayer::NONE ? nullptr : targets_[n];
    }

    void Animator3D::apply() {
        const float* T = player.poseTranslation().data();
        const float* R = player.poseRotation().data();
        const float* S = player.poseScale().data();
        for (uint32_t n : animated_) {
            Transform3D<>* t = targets_[n];
            if (!t) { continue; }
            t->setLocalPosition(vec3(T[n * 3], T[n * 3 + 1], T[n * 3 + 2]));
            t->setLocalRotation(quat(R[n * 4], R[n * 4 + 1], R[n * 4 + 2], R[n * 4 + 3]));
            t->setLocalScale(vec3(S[n * 3], S[n * 3 + 1], S[n * 3 + 2]));
        }
    }

    void Animator3D::onReady(const Entity& e) {
        const auto r = e.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        if (!r || !r->model || !r->model->model) { LOGWARN("Animator: 같은 노드에 모델 RenderItem 이 없어 잇지 않음"); return; }
        if (r->form != StageRenderItem::Form::FLAT) { LOGWARN("Animator: 장 파일의 EXPAND 모델은 받지 않음(펼친 노드는 bind 로)"); return; }
        if (!bind(*r->model->model, r->inner)) { LOGWARN("Animator: 모델 골격·노드로 리그를 짓지 못함"); return; }
        if (!applyExpose()) { LOGWARN("Animator: expose 에 모르는 관절·꼴이 있음: ", expose); }
        if (clip) { setClip(clip.get(), loop); }
        if (play && clip) { start(); }
        apply();
    }

    bool Animator3D::registerPart(StageRegistry& registry) {
        static const StageEnumName LOOP_NAMES[] = { { "ONCE", int64_t(AnimLoop::ONCE) }, { "REPEAT", int64_t(AnimLoop::REPEAT) },
                                                    { "PINGPONG", int64_t(AnimLoop::PINGPONG) } };
        return registry.registerPart<Animator3D, 0, ANIMATOR3D_PRIORITY>("Animator", {
            StageRegistry::field<&Animator3D::clip>("clip"),
            StageRegistry::enumField<&Animator3D::loop>("loop", { LOOP_NAMES[0], LOOP_NAMES[1], LOOP_NAMES[2] }),
            StageRegistry::field<&Animator3D::speed>("speed"),
            StageRegistry::field<&Animator3D::play>("play"),
            StageRegistry::field<&Animator3D::expose>("expose"),
        });
    }

    void Animator3D::update(size_t dtNs, const Entity&) {
        if (!rig_) { return; }
        player.advance(uint64_t(dtNs));
        player.sample();
        // 행렬(관절 행렬·붙임점·덮어쓰기)은 열린 관절이나 골격이 있을 때만 — 닫힌 노드 TRS 만이면 Transform 이 전역을 셈
        if (player.exposedCount() || rig_->skinCount()) { player.build(); }
        apply();
    }
}
