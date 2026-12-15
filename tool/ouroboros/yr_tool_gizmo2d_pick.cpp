#include "yr_tool_gizmo2d.h"

// 2D 고르기(spec-53 J2D-5): 장 2D 부품의 그리기 항목을 모아 경계로 맞힘. 셈(yr_tool_gizmo2d.cpp)과 나눠 단위 시험이 엔진 씬 없이 셈만 짓게.
#include "../../src/scene/yr_stage_scene2d.h"

#include <cstring>

namespace yr::tool {

    // ---------------------------------------------------------------- 고르기

    namespace {
        void pushItem(const RenderItem2D<>& item, Array<Item2D>* out) {
            Item2D it;
            it.item = &item;
            it.global = Affine2D::from(item.source.getGlobalTransform());
            out->pushBack(it);
        }
        bool wants(const char* part, const char* name) { return !part || !part[0] || std::strcmp(part, name) == 0; }
    }

    uint32_t nodeItems2D(const Entity& e, const char* part, Array<Item2D>* out) {
        const size_t before = out->size();
        if (wants(part, "Sprite")) {
            if (const auto c = e.getComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->slot) { pushItem(c->slot->item, out); }
            }
        }
        if (wants(part, "SpriteAnim")) {
            if (const auto c = e.getComponent<StageSpriteAnim2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->live && c->renderer) { pushItem(c->renderer->item, out); }
            }
        }
        if (wants(part, "NineSlice")) {
            if (const auto c = e.getComponent<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->renderer) { pushItem(c->renderer->item, out); }
            }
        }
        if (wants(part, "Shape")) {
            if (const auto c = e.getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->renderer) { pushItem(c->renderer->item, out); }
            }
        }
        if (wants(part, "Polyline")) {
            if (const auto c = e.getComponent<StagePolyline2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->renderer) { pushItem(c->renderer->item, out); }
            }
        }
        if (wants(part, "Polygon")) {
            if (const auto c = e.getComponent<StagePolygon2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->renderer) { pushItem(c->renderer->item, out); }
            }
        }
        if (wants(part, "Text")) {
            if (const auto c = e.getComponent<StageText2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->slot) {
                    for (const UniquePtr<detail::StageTextRun>& r : c->slot->runs) {
                        if (r) { pushItem(r->item, out); }
                    }
                }
            }
        }
        if (wants(part, "TileMap")) {
            if (const auto c = e.getComponent<StageTileMap2D, NEVER, 0, Reap::MarkCompact>()) {
                if (c->live && c->renderer) {
                    RenderItem2D<>* items = c->renderer->items();
                    for (uint32_t i = 0; items && i < c->renderer->itemCount(); ++i) { pushItem(items[i], out); }
                }
            }
        }
        return uint32_t(out->size() - before);
    }

    bool nodeGlobal2D(const Entity& e, Affine2D* out) {
        const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
        if (!t || !t->transform) { return false; }
        *out = Affine2D::from(t->transform->getGlobalTransform());
        return true;
    }

    bool itemCorners2D(const Item2D& it, vec2 out[4]) {
        vec2 lo, hi;
        if (it.item->getLocalBoundsKind() == SceneBounds2D::AABB) {
            const AABB2D b = it.item->getLocalAABB();
            if (b.isEmpty()) { return false; }
            lo = b.min;
            hi = b.max;
        }
        else {
            const Circle c = it.item->getLocalCircle();
            if (!(c.radius >= 0.0f)) { return false; }
            lo = c.center - vec2(c.radius, c.radius);
            hi = c.center + vec2(c.radius, c.radius);
        }
        out[0] = it.global.point(vec2(lo.x, lo.y));
        out[1] = it.global.point(vec2(hi.x, lo.y));
        out[2] = it.global.point(vec2(hi.x, hi.y));
        out[3] = it.global.point(vec2(lo.x, hi.y));
        return true;
    }

    bool itemContains2D(const Item2D& it, const vec2& p) {
        Affine2D inv;
        if (!it.global.inverse(&inv)) { return false; }
        const vec2 l = inv.point(p);
        if (it.item->getLocalBoundsKind() == SceneBounds2D::AABB) {
            const AABB2D b = it.item->getLocalAABB();
            if (b.isEmpty()) { return false; }
            return l.x >= b.min.x && l.x <= b.max.x && l.y >= b.min.y && l.y <= b.max.y;
        }
        const Circle c = it.item->getLocalCircle();
        return (l - c.center).length() <= c.radius;
    }

    void itemOrder2D(const Item2D& it, int32_t* priority, float* key) {
        vec2 c[4];
        vec2 center = it.global.t;
        if (itemCorners2D(it, c)) { center = (c[0] + c[2]) * 0.5f; }
        *priority = it.item->getSortPriority();
        // View2D AXIS (0, −1): 값 = −y, BACK_TO_FRONT 는 큰 값부터 그림 → 작은 값이 앞
        *key = -center.y + it.item->getSortBias();
    }
}
