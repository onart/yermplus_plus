#include "yr_tool_view.h"

#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/scene/yr_stage_scene2d.h"

#include <cmath>
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    StageView::StageView() = default;

    StageView::~StageView() {
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        lighting_.clearTarget();
        lighting_.setGBufferNode(nullptr);
        if (gbuffer_) { view2d_.removeTarget(gbuffer_.get()); }
        if (comp_) { compView_.removeTarget(comp_.get()); }
#endif
        if (node_) { view_.removeTarget(node_.get()); }
        if (node2d_) { view2d_.removeTarget(node2d_.get()); }
    }

    bool StageView::create() {
        if (!lit_.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT)) {
            LOGERROR("[tool] view: LitPipeline", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        if (!gray_.create(lit_, LitMode::SOLID)) {
            LOGERROR("[tool] view: default material", unsigned(Graphics::lastResult()));
            return false;
        }
        gray_.setBaseColor(vec4(0.62f, 0.63f, 0.66f, 1.0f));
        gray_.setRoughness(0.8f);
        gray_.setMetallic(0.0f);
        // 엷은 반구 환경광(툴 고정 값 — 빛 없는 장도 모양이 보이게)
        scene_.setAmbient(vec3(0.32f, 0.33f, 0.36f), vec3(0.12f, 0.12f, 0.13f));
        view_.addScene(&scene_);
        // 기본 카메라: (0, 3, 6) 에서 원점(요 π 로 −Z 를 보고, 피치로 고개 숙임)
        fallback_.setLocalPosition(vec3(0, 3, 6));
        fallback_.setLocalRotation(quat::fromEuler(3.14159265f, std::atan2(3.0f, 6.0f), 0.0f));
        view_.camera.attachTo(&fallback_);
        view_.setPerspective(1.04719755f, 0.1f, INFINITY);
        if (!sprite_.create()) {
            LOGERROR("[tool] view: SpritePipeline", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        view2d_.addScene(&scene2d_);
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        // HL 조명(J2D-4): 조명 패스와 그 결과를 얹을 화면 고정 스프라이트(보기 카메라 없음 — 월드 = 화면 픽셀)
        if (!lighting_.create() || !compMaterial_.create(sprite_, SpriteMode::BLENDED)) {
            LOGERROR("[tool] view: Lighting2D", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        lighting_.setView(&view2d_);
        compItem_.setMaterial(&compMaterial_);
        compView_.addScene(&compScene_);
#endif
        return true;
    }

#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
    bool StageView::buildLit(const RenderPass& pass3d) {
        const uint32_t width = width_, height = height_;
        const float margin = view2d_.getHeightMargin();
        // G 버퍼: 화면 + 사방 round(화면 × 여유 띠), 첨부 셋(scene/yr_light2d.h 머리말 "G 버퍼")
        RenderPassCreationOptions go;
        go.width = width + 2 * uint32_t(std::lround(double(width) * margin));
        go.height = height + 2 * uint32_t(std::lround(double(height) * margin));
        go.color[0].format = TextureFormat::RGBA8_UNORM;
        go.color[0].sampledAfter = true;
        go.color[1].format = TextureFormat::RGBA16_FLOAT;
        go.color[1].sampledAfter = true;
        go.color[2].format = TextureFormat::RG8_UNORM;
        go.color[2].sampledAfter = true;
        RenderPass gp = Graphics::createRenderPass(go);
        // 조명: 화면 크기(빛 받는 것이 없는 픽셀은 알베도 지움 값 = 알파 0)
        RenderPassCreationOptions lo;
        lo.width = width;
        lo.height = height;
        lo.color[0].format = TextureFormat::RGBA8_UNORM;
        lo.color[0].sampledAfter = true;
        RenderPass lp = Graphics::createRenderPass(lo);
        // 섞기: 3D 색을 빌려 LOAD
        RenderPassCreationOptions co;
        co.width = width;
        co.height = height;
        co.color[0].format = TextureFormat::RGBA8_UNORM;
        co.color[0].load = LoadOp::LOAD;
        co.color[0].sampledAfter = true;
        co.color[0].copySource = true;
        co.color[0].shareFrom = pass3d;
        co.color[0].shareIndex = 0;
        RenderPass cp = Graphics::createRenderPass(co);
        if (!gp || !lp || !cp) {
            LOGERROR("[tool] viewport light passes", width, height, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        UniquePtr<PassGraph> g = makeUnique<PassGraph>(gp);
        UniquePtr<PassGraph> l = makeUnique<PassGraph>(lp);
        UniquePtr<PassGraph> k = makeUnique<PassGraph>(cp);
        // 옛것을 떼고 새것을 잇기
        lighting_.clearTarget();
        lighting_.setGBufferNode(nullptr);
        if (gbuffer_) { view2d_.removeTarget(gbuffer_.get()); }
        if (comp_) { compView_.removeTarget(comp_.get()); }
        const ScenePass gk = sprite_.gbuffer();
        if (!view2d_.addTarget(g.get(), 0, &gk, 1) || !compView_.addTarget(k.get(), 0, &sprite_.pass(), 1) ||
            !lighting_.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2)) || !lighting_.setTarget(l.get(), 0)) {
            LOGERROR("[tool] viewport light wiring");
            view2d_.removeTarget(g.get());
            compView_.removeTarget(k.get());
            lighting_.clearTarget();
            for (UniquePtr<PassGraph>* o : { &gbuffer_, &lit2d_, &comp_ }) {
                if (*o) { retired_.pushBack({ ticks_ + 4, std::move(*o) }); }
            }
            if (node2d_) { node2d_->setPredecessor(1, node_.get()); }
            return false;
        }
        lighting_.setGBufferNode(g.get());
        l->setPredecessor(1, g.get());   // 조명 노드는 G 버퍼 뒤(0 은 Lighting2D 의 기록 자리)
        // 섞기 선행: 0 = 섞기 보기, 1 = 3D 노드, 2 = 조명 노드
        k->setPredecessor(1, node_.get());
        k->setPredecessor(2, l.get());
        // 화면을 덮는 스프라이트 하나(조명 결과)
        Sprite s;
        s.size = vec2(float(width), float(height));
        litTexture_ = lp.colorTarget(0);
        if (!compMaterial_.setTexture(&litTexture_, nullptr) || !compBatch_.update(&s, 1)) { return false; }
        compBatch_.apply(&compItem_);
        if (!compRegistered_) { compRegistered_ = compScene_.add(&compItem_); }
        for (UniquePtr<PassGraph>* o : { &gbuffer_, &lit2d_, &comp_ }) {
            if (*o) { retired_.pushBack({ ticks_ + 4, std::move(*o) }); }
        }
        gbuffer_ = std::move(g);
        lit2d_ = std::move(l);
        comp_ = std::move(k);
        if (node2d_) { node2d_->setPredecessor(1, comp_.get()); }
        return true;
    }
#endif

    PassGraph* StageView::resize(uint32_t width, uint32_t height, UniquePtr<PassGraph>* old, UniquePtr<PassGraph>* old2d) {
        RenderPassCreationOptions o;
        o.width = width;
        o.height = height;
        o.color[0].format = TextureFormat::RGBA8_UNORM;
        for (int k = 0; k < 4; ++k) { o.color[0].clear[k] = CLEAR[k]; }
        o.color[0].sampledAfter = true;
        o.color[0].copySource = true;   // 뷰포트 캡처(T7 op.capture — 겹그리기 패스가 빌려 복사)
        o.depth.format = TextureFormat::D32_FLOAT;
        o.depth.store = StoreOp::STORE;
        o.depth.sampledAfter = true;
        RenderPass pass = Graphics::createRenderPass(o);
        if (!pass) {
            LOGERROR("[tool] viewport pass", width, height, unsigned(Graphics::lastResult()));
            return nullptr;
        }
        // 2D: 3D 패스의 색을 빌려 이어 그림(깊이 없음)
        RenderPassCreationOptions o2;
        o2.width = width;
        o2.height = height;
        o2.color[0].format = TextureFormat::RGBA8_UNORM;
        o2.color[0].load = LoadOp::LOAD;
        o2.color[0].sampledAfter = true;
        o2.color[0].copySource = true;
        o2.color[0].shareFrom = pass;
        o2.color[0].shareIndex = 0;
        RenderPass pass2d = Graphics::createRenderPass(o2);
        if (!pass2d) {
            LOGERROR("[tool] viewport 2D pass", width, height, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return nullptr;
        }
        // 보기는 패스 핸들로 노드를 찾으므로 노드째 바꿈
        if (node_) { view_.removeTarget(node_.get()); }
        if (node2d_) { view2d_.removeTarget(node2d_.get()); }
        UniquePtr<PassGraph> fresh = makeUnique<PassGraph>(pass);
        UniquePtr<PassGraph> fresh2d = makeUnique<PassGraph>(pass2d);
        if (!view_.addTarget(fresh.get(), 0, lit_.passes(), LitPipeline::PASS_COUNT) ||
            !view2d_.addTarget(fresh2d.get(), 0, &sprite_.pass(), 1)) {
            LOGERROR("[tool] viewport addTarget");
            view_.removeTarget(fresh.get());
            if (node_) { view_.addTarget(node_.get(), 0, lit_.passes(), LitPipeline::PASS_COUNT); }
            if (node2d_) { view2d_.addTarget(node2d_.get(), 0, &sprite_.pass(), 1); }
            return nullptr;
        }
        // 2D 노드의 선행: 0 = 2D 보기(addTarget), 1 = 섞기 노드(조명 사슬이 없으면 3D 노드)
        fresh2d->setPredecessor(1, fresh.get());
        *old = std::move(node_);
        *old2d = std::move(node2d_);
        node_ = std::move(fresh);
        node2d_ = std::move(fresh2d);
        width_ = width;
        height_ = height;
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (!buildLit(pass)) { LOGERROR("[tool] viewport: HL 조명 노드 없이 그림"); }
#endif
        return node_.get();
    }

    bool StageView::stageCamera2D(cmat3* out) const {
        if (!attached2d_ || attached2d_ == &toolTransform2D_) { return false; }
        *out = static_cast<const CameraRig2D*>(attached2d_)->transform.getGlobalTransform();
        return true;
    }

    bool StageView::frame(const Stage& stage, const ToolCamera* tool, const ToolCamera2D* tool2d) {
        ++ticks_;
        for (size_t i = retired_.size(); i-- > 0;) {
            if (ticks_ >= retired_[i].at) { retired_.erase(retired_.begin() + ptrdiff_t(i)); }
        }
        const StageCamera* cam = nullptr;
        const StageCamera2D* cam2d = nullptr;
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        const StageLighting2D* lighting = nullptr;
#endif
        for (uint32_t i = 0; i < stage.nodeSlots(); ++i) {
            const Stage::NodeView v = stage.nodeView(i);
            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
            if (!lighting) {
                const auto l = v.entity.getComponent<StageLighting2D, NEVER, 0, Reap::MarkCompact>();
                if (l) { lighting = l.operator->(); }
            }
#endif
            if (!cam2d) {
                const auto c = v.entity.getComponent<StageCamera2D>();
                if (c && c->rig) { cam2d = c.operator->(); }
            }
            if (!cam) {
                const auto c = v.entity.getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                if (c && c->transform) { cam = c.operator->(); }
            }
            // 머티리얼 없는 항목: 툴의 회색으로 보여 줌
            const auto r = v.entity.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
            if (!r) { continue; }
            if (r->item && !r->item->getMaterial()) { r->item->setMaterial(&gray_); }
            for (RenderItem3D<>* it : r->items) {
                if (it && !it->getMaterial()) { it->setMaterial(&gray_); }
            }
        }
        // 2D 카메라: 툴 2D 카메라(2D 보기), 아니면 장의 첫 Camera2D 의 리그, 없으면 떼어 원점 고정
        if (tool2d) {
            tool2d->apply(&toolTransform2D_);
            if (attached2d_ != &toolTransform2D_) {
                view2d_.camera.attachTo(&toolTransform2D_);
                attached2d_ = &toolTransform2D_;
            }
        }
        else if (cam2d) {
            if (attached2d_ != cam2d->rig) {
                cam2d->applyTo(view2d_);
                attached2d_ = cam2d->rig;
            }
        }
        else if (attached2d_) {
            view2d_.camera.detach();
            attached2d_ = nullptr;
        }
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        // HL 조명 설정: 장의 첫 Lighting2D(없으면 그 기본값). 여유 띠가 바뀌면 G 버퍼 크기가 달라져 조명 노드를 새로.
        {
            const StageLighting2D defaults;
            const StageLighting2D& l = lighting ? *lighting : defaults;
            const float margin = view2d_.getHeightMargin();
            l.applyTo(lighting_, view2d_);
            if (view2d_.getHeightMargin() != margin && node_ && !buildLit(node_->getPass())) {
                LOGERROR("[tool] viewport: HL 조명 노드 없이 그림");
            }
        }
#endif
        if (tool) {
            tool->apply(&toolTransform_);
            if (attached_ != &toolTransform_) {
                view_.camera.attachTo(&toolTransform_);
                view_.setPerspective(TOOL_FOV, TOOL_NEAR, INFINITY);
                attached_ = &toolTransform_;
            }
            lens_ = Lens();
            lens_.global = toolTransform_.getGlobalTransform();
            return false;
        }
        if (cam && cam->applyTo(view_)) {
            attached_ = cam->transform;
            lens_.global = cam->transform->getGlobalTransform();
            lens_.perspective = cam->projection == StageCamera::Projection::PERSPECTIVE;
            lens_.fovY = cam->fovY;
            lens_.zNear = cam->zNear;
            lens_.zFar = cam->zFar > 0.0f ? cam->zFar : INFINITY;
            lens_.height = cam->height;
            return true;
        }
        if (attached_ != &fallback_) {
            view_.camera.attachTo(&fallback_);
            view_.setPerspective(1.04719755f, 0.1f, INFINITY);
            attached_ = &fallback_;
        }
        lens_ = Lens();
        lens_.global = fallback_.getGlobalTransform();
        return false;
    }
}
