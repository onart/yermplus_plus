// 2D 잔상(spec-68 FX1e). 뜻은 yr_afterimage2d.h 머리 주석.
#include "yr_afterimage2d.h"

#include "../core/yr_algorithm.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "../scene/yr_sprite_anim.h"

#include <cstring>
#include <utility>

namespace yr {
    bool AfterimageLook2D::capture(const SpriteAnimRenderer& renderer) {
        const SpriteCut* cut = renderer.animation() ? renderer.animator.currentCut() : nullptr;
        const SpriteSheet* sheet = cut ? renderer.animation()->sheet(cut->sheet) : nullptr;
        if (!sheet || !sheet->texture()) { return false; }
        const cmat3 m = renderer.item.source.getGlobalTransform();
        const float sx = std::sqrt(m._11 * m._11 + m._21 * m._21);
        if (!(sx > 0.0f)) { return false; }
        sprite = sheet->sprite(cut->sprite);
        sprite.size = vec2(sprite.size.x * sx, sprite.size.y * (m._11 * m._22 - m._12 * m._21) / sx);
        sprite.angle += std::atan2(m._21, m._11);
        sprite.color = renderer.getColor();
        texture = *sheet->texture();
        return true;
    }

    bool Afterimage2D::create(const SpritePipeline& pipeline_, Scene2D<>& scene_, const AfterimageDraw2D& draw_) {
        if (pipeline || !pipeline_.isCreated() || draw_.surface.flow != EffectFlow::NONE || draw_.surface.scroll.patternCount || !std::isfinite(draw_.sortBias)) {
            YR_DEBUG_ALERT("Afterimage2D::create: 이미 만들었거나 인자가 맞지 않음");
            return false;
        }
        pipeline = &pipeline_;
        scene = &scene_;
        draw = draw_;
        return true;
    }

    bool Afterimage2D::setLook(const AfterimageLook2D& look) {
        if (!pipeline) { YR_DEBUG_ALERT("Afterimage2D::setLook: 만들기 전"); return false; }
        const Sprite& s = look.sprite;
        if (!std::isfinite(s.size.x + s.size.y + s.pivot.x + s.pivot.y + s.angle + s.uv.x + s.uv.y + s.uv.z + s.uv.w)) {
            YR_DEBUG_ALERT("Afterimage2D::setLook: 유한하지 않은 값");
            return false;
        }
        uint32_t shade = 0;
        while (shade < shades.size() && (shades[shade]->texture.get() != look.texture.get() || shades[shade]->sampler.get() != look.sampler.get())) { ++shade; }
        if (shade == shades.size()) {
            UniquePtr<Shade> made = makeUnique<Shade>();
            made->texture = look.texture;
            made->sampler = look.sampler;
            if (!made->material.setColor(draw.color) || !made->material.setTexture(look.texture ? &look.texture : nullptr, look.sampler ? &look.sampler : nullptr) ||
                !made->material.create(*pipeline, draw.surface)) { return false; }
            shades.pushBack(std::move(made));
        }
        // 지금 모습의 칸을 아직 아무 잔상도 안 쓰면 그 자리에 덮어씁니다.
        uint32_t slot = current;
        if (slot == AfterimageTrack::NONE || used[slot]) {
            slot = 0;
            while (slot < looks.size() && (used[slot] || slot == current)) { ++slot; }
            if (slot == looks.size()) {
                looks.pushBack(Look());
                used.pushBack(0);
            }
        }
        looks[slot] = Look{ s, shade };
        current = slot;
        return true;
    }

    bool Afterimage2D::update(const EffectPlayer& player, uint32_t emitter) {
        if (!pipeline) { YR_DEBUG_ALERT("Afterimage2D::update: 만들기 전"); return false; }
        if (emitter >= player.emitterCount()) { YR_DEBUG_ALERT("Afterimage2D::update: 없는 이미터", emitter); return false; }
        if (player.effect()->emitters()[emitter].space != EffectSpace::WORLD) { YR_DEBUG_ALERT("Afterimage2D::update: WORLD 이미터만", emitter); return false; }

        // 1. 태어난 것에 지금 모습을 주고, 남은 잔상이 쓰는 칸을 다시 셉니다.
        track.update(player, emitter, current);
        const Array<AfterimageTrack::Entry>& entries = track.entries();
        for (uint8_t& u : used) { u = 0; }
        for (const AfterimageTrack::Entry& e : entries) { if (e.look != AfterimageTrack::NONE) { used[e.look] = 1; } }

        // 2. 인스턴스(EffectBatch2D 와 같은 꼴)와 텍스처가 이어지는 구간.
        const EffectParticles& p = player.particles(emitter);
        const float* px = p.column(EffectColumn::POSITION_X);
        const float* py = p.column(EffectColumn::POSITION_Y);
        const float* sx = p.column(EffectColumn::SIZE_X);
        const float* sy = p.column(EffectColumn::SIZE_Y);
        const float* angle = p.column(EffectColumn::ROTATION);
        const float* color[4] = { p.column(EffectColumn::COLOR_R), p.column(EffectColumn::COLOR_G), p.column(EffectColumn::COLOR_B), p.column(EffectColumn::COLOR_A) };
        const float* additive = p.column(EffectColumn::ADDITIVE);
        const float* dissolve = p.column(EffectColumn::DISSOLVE);
        staging.resize(size_t(p.count()) * EffectBatch2D::INSTANCE_STRIDE);
        runs.clear();
        uint32_t n = 0;
        AABB2D b;
        for (uint32_t i = 0; i < p.count(); ++i) {
            if (entries[i].look == AfterimageTrack::NONE) { continue; }
            const Look& look = looks[entries[i].look];
            const Sprite& t = look.sprite;
            const float w = t.size.x * sx[i], h = t.size.y * sy[i], a = t.angle + angle[i] - entries[i].pose;
            const float c = std::cos(a), s = std::sin(a);
            const float ox = (0.5f - t.pivot.x) * w, oy = (0.5f - t.pivot.y) * h;
            const float cx = px[i] + c * ox - s * oy, cy = py[i] + s * ox + c * oy;
            const float ex = 0.5f * (std::fabs(c * w) + std::fabs(s * h)), ey = 0.5f * (std::fabs(s * w) + std::fabs(c * h));
            if (!std::isfinite(cx + cy + ex + ey)) { YR_DEBUG_ALERT("Afterimage2D::update: 유한하지 않은 값", i); return false; }
            b.min.x = yr::min(b.min.x, cx - ex); b.min.y = yr::min(b.min.y, cy - ey);
            b.max.x = yr::max(b.max.x, cx + ex); b.max.y = yr::max(b.max.y, cy + ey);
            if (runs.empty() || runs.back().shade != look.shade) { runs.pushBack(Run{ look.shade, n, 0 }); }
            ++runs.back().count;

            const float values[10] = { cx, cy, w, h, c, s, t.uv.x, t.uv.y, t.uv.z, t.uv.w };
            uint8_t* out = staging.data() + size_t(n++) * EffectBatch2D::INSTANCE_STRIDE;
            std::memcpy(out, values, sizeof(values));
            float bytes[8] = { color[0][i], color[1][i], color[2][i], color[3][i], additive[i], dissolve[i], 0.0f, float((p.ordinal()[i] * 0x9E3779B1u) >> 24) / 255.0f };
            for (uint32_t k = draw.surface.silhouette ? 3 : 0; k < 4; ++k) { bytes[k] *= float((t.color >> (8 * k)) & 255u) / 255.0f; }
            for (uint32_t k = 0; k < 8; ++k) { out[40 + k] = uint8_t(clamp(bytes[k], 0.0f, 1.0f) * 255.0f + 0.5f); }
            std::memcpy(out + 48, values + 6, 16);
        }

        // 3. 메시: 이미터의 최대 개수만큼 한 번 만들고 그 안에서 갱신.
        if (n > instanceCapacity) {
            MeshCreationOptions mo;
            mo.vertexCount = p.capacity();
            mo.vertexStride = EffectBatch2D::INSTANCE_STRIDE;
            mo.fixed = false;
            const Mesh m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("Afterimage2D::update: 메시를 만들지 못함", p.capacity(), static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
            instances = m;
            instanceCapacity = p.capacity();
        }
        if (n && !instances.update(staging.data(), n)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("Afterimage2D::update: 메시를 갱신하지 못함", n, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }

        // 4. 구간마다 항목. 정렬 기준값은 경계의 가운데에서 나오므로 경계를 같게 두고, 보정을 그 크기에서 구분되는 가장 작은 폭쯤으로 줄여 갑니다
        //    (BACK_TO_FRONT 는 큰 값이 먼저).
        const float reach = n ? std::fabs(b.min.x) + std::fabs(b.max.x) + std::fabs(b.min.y) + std::fabs(b.max.y) : 0.0f;
        const float step = (reach + std::fabs(draw.sortBias) + 1.0f) / 1048576.0f;
        for (uint32_t r = 0; r < runs.size(); ++r) {
            const bool fresh = r == items.size();
            if (fresh) {
                items.pushBack(makeUnique<RenderItem2D<>>());
                items[r]->setSortPriority(draw.sortPriority);
                if (draw.scissor.width && draw.scissor.height) { items[r]->setScissorRect(draw.scissor.x, draw.scissor.y, draw.scissor.width, draw.scissor.height); }
            }
            RenderItem2D<>& item = *items[r];
            SceneGeometry g;
            g.instances = instances;
            g.count = 4;
            g.firstInstance = runs[r].first;
            g.instanceCount = runs[r].count;
            item.setGeometry(g);
            item.setMaterial(&shades[runs[r].shade]->material);
            item.setSortBias(draw.sortBias - step * float(r));
            item.setLocalAABB(b);
            if (fresh && !scene->add(&item)) {
                items.popBack();
                return false;
            }
        }
        for (size_t r = runs.size(); r < items.size(); ++r) { items[r]->setMaterial(nullptr); }
        instanceCount = n;
        draws = uint32_t(runs.size());
        localBounds = b;
        return true;
    }
}
