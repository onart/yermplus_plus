#include "yr_tool_view.h"

#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_stage_scene.h"

#include <cmath>
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    StageView::StageView() = default;

    StageView::~StageView() {
        if (node_) { view_.removeTarget(node_.get()); }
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
        return true;
    }

    PassGraph* StageView::resize(uint32_t width, uint32_t height, UniquePtr<PassGraph>* old) {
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
        // 보기는 패스 핸들로 노드를 찾으므로 노드째 바꿈
        if (node_) { view_.removeTarget(node_.get()); }
        UniquePtr<PassGraph> fresh = makeUnique<PassGraph>(pass);
        if (!view_.addTarget(fresh.get(), 0, lit_.passes(), LitPipeline::PASS_COUNT)) {
            LOGERROR("[tool] viewport addTarget");
            if (node_) { view_.addTarget(node_.get(), 0, lit_.passes(), LitPipeline::PASS_COUNT); }
            return nullptr;
        }
        *old = std::move(node_);
        node_ = std::move(fresh);
        return node_.get();
    }

    bool StageView::frame(const Stage& stage, const ToolCamera* tool) {
        const StageCamera* cam = nullptr;
        for (uint32_t i = 0; i < stage.nodeSlots(); ++i) {
            const Stage::NodeView v = stage.nodeView(i);
            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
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
