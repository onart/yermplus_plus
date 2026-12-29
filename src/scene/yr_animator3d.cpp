#include "yr_animator3d.h"

#include "../core/yr_mesh_asset.h"
#include "../core/yr_model_asset.h"
#include "../core/yr_log.h"
#include "../core/yr_stage.h"
#include "yr_lit.h"
#include "yr_skinning.h"
#include "yr_stage_scene.h"

#include <cmath>

namespace yr {

    Animator3D::~Animator3D() {
        // 항목은 건드리지 않음(머리말 "스킨" — 장은 엔티티째로 뗌). 일감만 놓고 사본은 멤버와 함께 사라짐.
        if (skinning_) {
            for (const SkinnedNode& s : skinned_) {
                if (s.job != Skinning::NONE) { skinning_->remove(s.job); }
            }
        }
    }

    Animator3D::Animator3D(Animator3D&& o) noexcept
        : clip(std::move(o.clip)), loop(o.loop), speed(o.speed), play(o.play), expose(std::move(o.expose)), player(std::move(o.player)),
          rig_(std::move(o.rig_)), targets_(std::move(o.targets_)), animated_(std::move(o.animated_)), skinning_(o.skinning_),
          skinned_(std::move(o.skinned_)), skinItems_(std::move(o.skinItems_)), originalMaterials_(std::move(o.originalMaterials_)),
          skinMaterials_(std::move(o.skinMaterials_)), paletteScratch_(std::move(o.paletteScratch_)) {
        o.skinning_ = nullptr;
        o.skinned_.clear();
        o.skinItems_.clear();
        o.originalMaterials_.clear();
        o.skinMaterials_.clear();
    }

    Animator3D& Animator3D::operator=(Animator3D&& o) noexcept {
        if (this == &o) { return *this; }
        releaseSkinning();
        clip = std::move(o.clip);
        loop = o.loop;
        speed = o.speed;
        play = o.play;
        expose = std::move(o.expose);
        player = std::move(o.player);
        rig_ = std::move(o.rig_);
        targets_ = std::move(o.targets_);
        animated_ = std::move(o.animated_);
        skinning_ = o.skinning_;
        skinned_ = std::move(o.skinned_);
        skinItems_ = std::move(o.skinItems_);
        originalMaterials_ = std::move(o.originalMaterials_);
        skinMaterials_ = std::move(o.skinMaterials_);
        paletteScratch_ = std::move(o.paletteScratch_);
        o.skinning_ = nullptr;
        o.skinned_.clear();
        o.skinItems_.clear();
        o.originalMaterials_.clear();
        o.skinMaterials_.clear();
        return *this;
    }

    void Animator3D::releaseSkinning() {
        if (skinning_) {
            for (const SkinnedNode& s : skinned_) {
                if (s.job != Skinning::NONE) { skinning_->remove(s.job); }
            }
        }
        for (size_t i = 0; i < skinItems_.size(); ++i) { skinItems_[i]->setMaterial(originalMaterials_[i]); }   // 정점 길 되돌림
        skinItems_.clear();
        originalMaterials_.clear();
        skinMaterials_.clear();
        skinned_.clear();
        skinning_ = nullptr;
    }

    uint32_t Animator3D::attachSkinning(Skinning* skinning, const ModelAsset& model, const Array<const MeshAsset*>& meshes, const Array<RenderItem3D<>*>& items) {
        releaseSkinning();
        if (!rig_ || rig_->skinCount() != model.skinCount()) { return 0; }
        const bool compute = skinning && Skinning::supported();
        skinning_ = compute ? skinning : nullptr;
        // 출력 꼴의 지문(Lit FLOAT 48 바이트, 디버그 대조용)
        MeshVertexLayout outLayout;
        outLayout.add(VertexSemantic::POSITION, VertexType::F32, 3, false, 0);
        outLayout.add(VertexSemantic::NORMAL, VertexType::F32, 3, false, 12);
        outLayout.add(VertexSemantic::TEXCOORD0, VertexType::F32, 2, false, 24);
        outLayout.add(VertexSemantic::TANGENT, VertexType::F32, 4, false, 32);
        outLayout.stride = uint16_t(SKIN_OUTPUT_STRIDE);
        size_t item = 0;
        for (uint32_t n = 0; n < model.nodeCount(); ++n) {
            const ModelNode& node = model.node(n);
            if (node.mesh == MODEL_FILE_NONE) { continue; }
            const MeshAsset* m = node.mesh < meshes.size() ? meshes[node.mesh] : nullptr;
            const uint32_t parts = m ? m->partCount() : 0;
            const size_t first = item;
            item += parts;
            if (node.skin == MODEL_FILE_NONE || !m) { continue; }
            if (item > items.size()) { LOGWARN("Animator: 스킨 메시 노드의 항목이 모자람", n); break; }
            const MeshVertexAttribute* j = m->findAttribute(VertexSemantic::JOINTS0);
            const MeshVertexAttribute* w = m->findAttribute(VertexSemantic::WEIGHTS0);
            if (m->vertexStride() != SKIN_SOURCE_STRIDE || !j || !w || j->offset != 48 || w->offset != 56) {
                LOGWARN("Animator: 스킨 원본 꼴(Lit FLOAT + 관절·가중치, 보폭 64)이 아니라 스킨하지 않음", model.node(n).name);
                continue;
            }
            const uint32_t jointCount = uint32_t(model.skin(node.skin).joints.size());
            if (!compute) {   // 정점 길(머리말 "스킨"): 관절 행렬 텍스처 하나 + 항목마다 스킨 판 머티리얼 사본
                Array<float> rest(size_t(jointCount) * 12, 0.0f);   // 처음은 항등(첫 update 가 덮음)
                for (uint32_t k = 0; k < jointCount; ++k) { rest[size_t(k) * 12] = rest[size_t(k) * 12 + 5] = rest[size_t(k) * 12 + 10] = 1.0f; }
                TextureCreationOptions to;
                to.format = TextureFormat::R32_FLOAT;
                to.width = LIT_JOINT_TEXTURE_WIDTH;
                to.height = jointCount;
                to.updatable = true;   // 데이터 없이 만듦: 디바이스를 되살리면 엔진이 빈 채로 되살리고 다음 update 가 채움(spec-62)
                Texture joints = jointCount ? Graphics::createTexture(to) : Texture();
                if (!joints || !joints.updateRegion(rest.data(), 0, 0, 0, 0, LIT_JOINT_TEXTURE_WIDTH, jointCount)) { LOGWARN("Animator: 관절 행렬 텍스처를 만들지 못함", model.node(n).name, uint32_t(Graphics::lastResult())); continue; }
                const size_t mark = skinItems_.size();
                bool ok = true;
                for (size_t i = first; i < item && ok; ++i) {
                    Material* original = items[i]->getMaterial();
                    Material* copy = original ? original->createSkinnedCopy(joints) : nullptr;
                    if (!copy) { ok = false; break; }
                    skinMaterials_.pushBack(UniquePtr<Material>(copy));
                    skinItems_.pushBack(items[i]);
                    originalMaterials_.pushBack(original);
                }
                if (!ok) {   // 한 부분이라도 스킨 판이 없으면 그 노드는 통째로 스킨하지 않음(되돌림)
                    LOGWARN("Animator: 스킨 판이 없는 머티리얼이라 스킨하지 않음", model.node(n).name);
                    while (skinItems_.size() > mark) {
                        skinItems_.popBack();
                        originalMaterials_.popBack();
                        skinMaterials_.popBack();
                    }
                    continue;
                }
                for (size_t k = mark; k < skinItems_.size(); ++k) { skinItems_[k]->setMaterial(skinMaterials_[k].get()); }
                skinned_.pushBack(SkinnedNode{ n, node.skin, Skinning::NONE, joints });
                continue;
            }
            const uint32_t job = skinning->add(m->mesh(), m->vertexCount(), m->vertexStride(), m->indexCount(), m->indexSize(), jointCount);
            if (job == Skinning::NONE) { continue; }
            for (size_t i = first; i < item; ++i) {
                SceneGeometry g = items[i]->getGeometry();
                g.mesh = skinning->output(job);
                g.vertexLayout = outLayout;
                g.deforming = true;   // BLAS 는 실행마다 refit(SceneAccelBuilder)
                items[i]->setGeometry(g);
            }
            skinned_.pushBack(SkinnedNode{ n, node.skin, job, Texture() });
        }
        if (skinned_.empty()) { skinning_ = nullptr; }
        return uint32_t(skinned_.size());
    }

    void Animator3D::uploadPalettes() {
        // 관절 행렬(모델 공간)을 메시 노드 지역으로: inverse(노드 모델 행렬) · 관절 행렬. 3×4 행 우선.
        for (SkinnedNode& s : skinned_) {
            const float* m = player.nodeMatrix(s.node);
            // 아핀 역: A⁻¹ = adj(A)/det, t' = −A⁻¹ t
            const float a00 = m[0], a01 = m[1], a02 = m[2], a10 = m[4], a11 = m[5], a12 = m[6], a20 = m[8], a21 = m[9], a22 = m[10];
            const float c00 = a11 * a22 - a12 * a21, c01 = a02 * a21 - a01 * a22, c02 = a01 * a12 - a02 * a11;
            const float c10 = a12 * a20 - a10 * a22, c11 = a00 * a22 - a02 * a20, c12 = a02 * a10 - a00 * a12;
            const float c20 = a10 * a21 - a11 * a20, c21 = a01 * a20 - a00 * a21, c22 = a00 * a11 - a01 * a10;
            const float det = a00 * c00 + a01 * c10 + a02 * c20;
            const float k = det != 0.0f ? 1.0f / det : 0.0f;
            float inv[12] = { c00 * k, c01 * k, c02 * k, 0, c10 * k, c11 * k, c12 * k, 0, c20 * k, c21 * k, c22 * k, 0 };
            for (int r = 0; r < 3; ++r) { inv[r * 4 + 3] = -(inv[r * 4] * m[3] + inv[r * 4 + 1] * m[7] + inv[r * 4 + 2] * m[11]); }
            const uint32_t count = uint32_t(rig_->skin(s.skin).joints.size());
            paletteScratch_.resize(size_t(count) * 12);
            const float* src = player.skinMatrices(s.skin);
            for (uint32_t j = 0; j < count; ++j) {
                const float* b = src + size_t(j) * 12;
                float* o = paletteScratch_.data() + size_t(j) * 12;
                for (int r = 0; r < 3; ++r) {
                    const float* ir = inv + r * 4;
                    for (int c = 0; c < 4; ++c) { o[r * 4 + c] = ir[0] * b[c] + ir[1] * b[4 + c] + ir[2] * b[8 + c] + (c == 3 ? ir[3] : 0.0f); }
                }
            }
            if (s.job == Skinning::NONE) {   // 정점 길: 관절 j = 행 j(R32_FLOAT 12 텍셀)
                s.joints.updateRegion(paletteScratch_.data(), 0, 0, 0, 0, LIT_JOINT_TEXTURE_WIDTH, count);
                continue;
            }
            skinning_->setPalette(s.job, paletteScratch_.data(), count);
        }
    }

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

    void Animator3D::crossFade(const AssetRef<AnimClipAsset>& c, AnimLoop l, uint64_t durationNs) {
        if (!rig_) { return; }
        clip = c;
        loop = l;
        // 닿는 노드 = 새 클립 채널 ∪ (섞으면) 지금 닿는 노드(이전 층·고정 출발점이 닿음)
        Array<uint8_t> mark(rig_->nodeCount(), uint8_t(0));
        if (durationNs) { for (uint32_t n : animated_) { mark[n] = 1; } }
        player.crossFade(c.get(), l, durationNs);
        if (c) {
            for (uint32_t ch = 0; ch < uint32_t(c->channels().size()); ++ch) {
                const uint32_t n = player.channelNode(ch);
                if (n != AnimPlayer::NONE) { mark[n] = 1; }
            }
        }
        animated_.clear();
        for (uint32_t n = 0; n < rig_->nodeCount(); ++n) { if (mark[n]) { animated_.pushBack(n); } }
    }

    bool Animator3D::bindSpawned(const ModelAsset& model, const Array<const MeshAsset*>& meshes, const Array<Entity>& entities, Skinning* skinning) {
        if (entities.size() != model.nodeCount()) { return false; }
        Array<Transform3D<>*> targets;
        Array<RenderItem3D<>*> items;   // 메시가 있는 노드 차례 → 그 노드 항목(FLAT 의 StageRenderItem::items 와 같은 차례)
        targets.reserve(entities.size());
        for (uint32_t n = 0; n < model.nodeCount(); ++n) {
            const auto t = entities[n].getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
            if (!t || !t->transform) { return false; }
            targets.pushBack(t->transform);
            if (model.node(n).mesh == MODEL_FILE_NONE) { continue; }
            const auto r = entities[n].getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
            if (r) { for (RenderItem3D<>* it : r->items) { items.pushBack(it); } }
        }
        if (!bind(model, targets)) { return false; }
        if (model.skinCount()) { attachSkinning(skinning, model, meshes, items); }
        return true;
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

    void Animator3D::onReady(const Entity& e, Skinning* skinning) {
        const auto r = e.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        if (!r || !r->model || !r->model->model) { LOGWARN("Animator: 같은 노드에 모델 RenderItem 이 없어 잇지 않음"); return; }
        if (r->form != StageRenderItem::Form::FLAT) { LOGWARN("Animator: 장 파일의 EXPAND 모델은 받지 않음(펼친 노드는 bind 로)"); return; }
        if (!bind(*r->model->model, r->inner)) { LOGWARN("Animator: 모델 골격·노드로 리그를 짓지 못함"); return; }
        if (r->model->model->skinCount()) {   // Skinning 이 없으면 정점 길(attachSkinning)
            Array<const MeshAsset*> meshes;
            for (const AssetRef<MeshAsset>& m : r->model->meshes) { meshes.pushBack(m.get()); }
            attachSkinning(skinning, *r->model->model, meshes, r->items);
        }
        if (!applyExpose()) { LOGWARN("Animator: expose 에 모르는 관절·꼴이 있음: ", expose); }
        if (clip) { setClip(clip.get(), loop); }
        if (play && clip) { start(); }
        apply();
    }

    bool Animator3D::registerPart(StageRegistry& registry, Skinning* skinning) {
        static const StageEnumName LOOP_NAMES[] = { { "ONCE", int64_t(AnimLoop::ONCE) }, { "REPEAT", int64_t(AnimLoop::REPEAT) },
                                                    { "PINGPONG", int64_t(AnimLoop::PINGPONG) } };
        // 손으로 채운 기술(registerPart 템플릿과 같은 add·get·remove·each, 준비 훅이 맥락 = Skinning 을 받음). 편집 표식이면 update·준비 훅 없음.
        StageRegistry::Part p;
        p.name = "Animator";
        p.typeId = typeId<Animator3D>();
        p.context = skinning;
        p.fields = {
            StageRegistry::field<&Animator3D::clip>("clip"),
            StageRegistry::enumField<&Animator3D::loop>("loop", { LOOP_NAMES[0], LOOP_NAMES[1], LOOP_NAMES[2] }),
            StageRegistry::field<&Animator3D::speed>("speed"),
            StageRegistry::field<&Animator3D::play>("play"),
            StageRegistry::field<&Animator3D::expose>("expose"),
        };
        if (registry.editing()) {
            p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<Animator3D, NEVER, ANIMATOR3D_PRIORITY, Reap::MarkCompact>().operator->(); };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<Animator3D, NEVER, ANIMATOR3D_PRIORITY, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<Animator3D, NEVER, ANIMATOR3D_PRIORITY, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<Animator3D, NEVER, ANIMATOR3D_PRIORITY, Reap::MarkCompact>::each(fn, user); };
            return registry.registerPart(std::move(p));
        }
        p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>().operator->(); };
        p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>().operator->(); };
        p.remove = +[](void*, const Entity& e) { e.removeComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>(); };
        p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>::each(fn, user); };
        p.ready = +[](void* c, void* part, const Entity& e) { static_cast<Animator3D*>(part)->onReady(e, static_cast<Skinning*>(c)); };
        return registry.registerPart(std::move(p));
    }

    void Animator3D::update(size_t dtNs, const Entity&) {
        if (!rig_) { return; }
        player.advance(uint64_t(dtNs));
        player.sample();
        // 행렬(관절 행렬·붙임점·덮어쓰기)은 열린 관절이나 골격이 있을 때만 — 닫힌 노드 TRS 만이면 Transform 이 전역을 셈
        if (player.exposedCount() || rig_->skinCount()) { player.build(); }
        apply();
        if (!skinned_.empty()) { uploadPalettes(); }
    }
}
