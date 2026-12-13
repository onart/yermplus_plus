#include "yr_tool_view.h"

#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/scene/yr_stage_scene2d.h"

#include <cmath>
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    StageView::StageView() = default;

    StageView::~StageView() {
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
        return true;
    }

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
        // 2D 노드의 선행: 0 = 2D 보기(addTarget), 1 = 3D 노드
        fresh2d->setPredecessor(1, fresh.get());
        *old = std::move(node_);
        *old2d = std::move(node2d_);
        node_ = std::move(fresh);
        node2d_ = std::move(fresh2d);
        return node_.get();
    }

    bool StageView::frame(const Stage& stage, const ToolCamera* tool) {
        const StageCamera* cam = nullptr;
        const StageCamera2D* cam2d = nullptr;
        for (uint32_t i = 0; i < stage.nodeSlots(); ++i) {
            const Stage::NodeView v = stage.nodeView(i);
            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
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
        // 2D 카메라: 장의 첫 Camera2D 의 리그, 없으면 떼어 원점 고정
        if (cam2d) {
            if (attached2d_ != cam2d->rig) {
                cam2d->applyTo(view2d_);
                attached2d_ = cam2d->rig;
            }
        }
        else if (attached2d_) {
            view2d_.camera.detach();
            attached2d_ = nullptr;
        }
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
