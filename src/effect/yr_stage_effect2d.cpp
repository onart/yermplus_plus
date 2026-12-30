// 장 부품 Effect2D(spec-68 FX1c). 뜻은 yr_stage_effect2d.h 머리 주석.
#include "yr_stage_effect2d.h"

#include "../core/yr_log.h"

#include <cmath>

namespace yr {

    bool StageEffect2D::build() {
        slot->emitters.clear();
        live = false;
        slot->stamp = effect->effect().stamp();
        const StageScene2DContext* ctx = pools->context ? &pools->context->scene2D() : nullptr;
        if (!ctx || !ctx->pipeline()) { return true; }
        const Array<EffectAsset::Draw>& draws = effect->draws();
        for (const EffectAsset::Draw& d : draws) {
            const int32_t priority = draw.sortPriority + d.priority;
            if (priority < -32768 || priority > 32767) {
                YR_DEBUG_ALERT("Effect2D: 이미터의 priority + sortPriority 가 int16 밖", priority);
                slot->emitters.clear();
                return false;
            }
            UniquePtr<detail::StageEffect2DSlot::Emitter> e = makeUnique<detail::StageEffect2DSlot::Emitter>();
            if (d.afterimage) {
                AfterimageDraw2D a;
                a.surface = d.surface;
                a.color = draw.color;
                a.sortPriority = int16_t(priority);
                a.sortBias = draw.sortBias;
                if (draw.hasScissor()) { a.scissor = ScissorRect2D{ int32_t(draw.scissor.x), int32_t(draw.scissor.y), uint32_t(draw.scissor.z), uint32_t(draw.scissor.w) }; }
                e->afterimage = makeUnique<Afterimage2D>();
                if (!ctx->scene() || !e->afterimage->create(*ctx->pipeline(), *ctx->scene(), a) || (slot->hasLook && !e->afterimage->setLook(slot->look))) {
                    slot->emitters.clear();
                    return false;
                }
                slot->emitters.pushBack(std::move(e));
                continue;
            }
            const Texture* texture = d.draw.sheet ? d.draw.sheet->texture() : nullptr;
            if (!e->material.setColor(draw.color) || !e->material.setTexture(texture) || !e->material.create(*ctx->pipeline(), d.surface)) {
                slot->emitters.clear();
                return false;
            }
            if (d.ribbon) { e->strip = makeUnique<EffectStripBatch2D>(); }
            e->item.setMaterial(&e->material);
            e->item.setSortPriority(int16_t(priority));
            e->item.setSortBias(draw.sortBias);
            if (draw.hasScissor()) {
                e->item.setScissorRect(int32_t(draw.scissor.x), int32_t(draw.scissor.y), uint32_t(draw.scissor.z), uint32_t(draw.scissor.w));
            }
            slot->emitters.pushBack(std::move(e));
        }
        if (!refresh()) {
            slot->emitters.clear();
            return false;
        }
        for (const UniquePtr<detail::StageEffect2DSlot::Emitter>& e : slot->emitters) {
            if (!e->afterimage && ctx->scene() && !ctx->scene()->add(&e->item)) {
                slot->emitters.clear();
                return false;
            }
        }
        live = true;
        return true;
    }

    bool StageEffect2D::refresh() {
        for (uint32_t i = 0; i < slot->emitters.size(); ++i) {
            detail::StageEffect2DSlot::Emitter& e = *slot->emitters[i];
            if (e.afterimage) {
                if (!e.afterimage->update(slot->player, i)) { return false; }
                continue;
            }
            if (e.strip) {
                if (!e.strip->update(slot->player, i, effect->draws()[i].strip)) { return false; }
                e.strip->apply(&e.item);
                continue;
            }
            if (!e.batch.update(slot->player, i, effect->draws()[i].draw)) { return false; }
            e.batch.apply(&e.item);
        }
        return true;
    }

    bool StageEffect2D::setLook(const AfterimageLook2D& look) const {
        slot->look = look;
        slot->hasLook = true;
        bool ok = true;
        for (const UniquePtr<detail::StageEffect2DSlot::Emitter>& e : slot->emitters) { if (e->afterimage) { ok = e->afterimage->setLook(look) && ok; } }
        return ok;
    }

    void StageEffect2D::pose(const Entity& e) {
        const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
        if (!t) { return; }
        const cmat3 m = t->transform->getGlobalTransform();
        slot->player.setPosition(vec3(m._13, m._23, 0));
        if (m._11 != 0.0f || m._21 != 0.0f) { slot->player.setAngle(std::atan2(m._21, m._11)); }
    }

    void StageEffect2D::update(size_t dtNs, const Entity& e) {
        if (!slot || !effect) { return; }
        EffectPlayer& p = slot->player;
        pose(e);
        const bool changed = slot->stamp != effect->effect().stamp();
        const AABB2D& area = pools->visible;
        bool away = !changed && live && effect->pausesOffscreen() && !area.isEmpty() && !contains(area, vec2(p.position().x, p.position().y));
        for (size_t i = 0; i < slot->emitters.size() && away; ++i) {
            const detail::StageEffect2DSlot::Emitter& m = *slot->emitters[i];
            away = !intersects(area, m.afterimage ? m.afterimage->bounds() : m.strip ? m.strip->bounds() : m.batch.bounds());
        }
        if (away && !p.isPaused()) {   // 이 갱신만 멈춤(신호 목록은 비고, 움직인 길은 버림)
            p.pause();
            p.update(uint64_t(dtNs));
            p.resume();
        }
        else { p.update(uint64_t(dtNs)); }   // 바뀐 정의는 재생기가 알아채 처음부터
        if (changed) {
            if (!build()) { YR_LOG("[effect] Effect2D: 다시 읽은 애셋의 그리기를 만들지 못함\n"); }
        }
        else if (live && !away) { refresh(); }
    }

    StageEffect2DContext::StageEffect2DContext(StageScene2DContext& scene2d) : scene2d(scene2d), pools(makeShared<detail::StageEffect2DPools>()) {
        pools->context = this;
    }

    // 풀은 남은 컴포넌트가 쥐고 있으면 그것들이 떨어질 때 풀립니다.
    StageEffect2DContext::~StageEffect2DContext() { pools->context = nullptr; }

    bool StageEffect2DContext::registerParts(StageRegistry& registry) {
        StageRegistry::Part p;
        p.name = "Effect2D";
        p.typeId = typeId<StageEffect2D>();
        p.context = this;
        p.fields = {
            StageRegistry::field<&StageEffect2D::effect>("effect"),
            StageRegistry::nestedField<&StageEffect2D::draw, &StageDraw2D::color>("color"),
            StageRegistry::nestedField<&StageEffect2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
            StageRegistry::nestedField<&StageEffect2D::draw, &StageDraw2D::sortBias>("sortBias"),
            StageRegistry::nestedField<&StageEffect2D::draw, &StageDraw2D::scissor>("scissor"),
            StageRegistry::field<&StageEffect2D::autoplay>("autoplay"),
            StageRegistry::field<&StageEffect2D::seed>("seed"),
        };
        for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
        p.add = +[](void* c, const Entity& e) -> void* {
            StageEffect2DContext& ctx = *static_cast<StageEffect2DContext*>(c);
            StageEffect2D* x = e.addComponent<StageEffect2D>().operator->();
            if (!x->slot) {
                x->pools = ctx.pools;
                x->ticket = ctx.pools->slots.emplace();
                x->slot = ctx.pools->slots.find(x->ticket);
            }
            return x;
        };
        p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageEffect2D>().operator->(); };
        p.remove = +[](void*, const Entity& e) { e.removeComponent<StageEffect2D>(); };
        p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageEffect2D>::each(fn, user); };
        p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
            StageEffect2DContext& ctx = *static_cast<StageEffect2DContext*>(c);
            StageEffect2D& x = *static_cast<StageEffect2D*>(part);
            uint32_t rgba = 0;
            if (!x.draw.check(&rgba)) { return false; }
            if (!x.effect) {
                if (ctx.scene2d.editing()) { return true; }
                YR_DEBUG_ALERT("Effect2D: effect 가 없음");
                return false;
            }
            const uint64_t order = ++ctx.placed;
            x.playSeed = x.seed ? uint64_t(uint32_t(x.seed)) : order << 32;
            x.slot->player.setEffect(&x.effect->effect());
            x.pose(e);
            if (x.autoplay) { x.play(); }
            return x.build();
        };
        return registry.registerPart(std::move(p));
    }
}
