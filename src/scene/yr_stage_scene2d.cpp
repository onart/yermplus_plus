#include "yr_stage_scene2d.h"

#include <cmath>

#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "../core/yr_texture_asset.h"
#include "../font/yr_font_asset.h"

namespace yr {

    // ---------------------------------------------------------------- 짝 열쇠·몫

    size_t detail::StageMaterial2DKeyHash::operator()(const StageMaterial2DKey& k) const noexcept {
        uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(k.asset));
        h = h * 0x9E3779B97F4A7C15ull ^ uint64_t(reinterpret_cast<uintptr_t>(k.texture));
        h = h * 0x9E3779B97F4A7C15ull ^ uint64_t(reinterpret_cast<uintptr_t>(k.font));
        h = h * 0x9E3779B97F4A7C15ull ^ uint64_t(reinterpret_cast<uintptr_t>(k.owner));
        h = h * 0x9E3779B97F4A7C15ull ^ uint64_t(k.page);
        return detail::hashMix(h);
    }

    Material2DRef& Material2DRef::operator=(Material2DRef&& o) noexcept {
        if (this != &o) {
            reset();
            pools = std::move(o.pools);
            entry = o.entry;
            o.entry = nullptr;
        }
        return *this;
    }

    void Material2DRef::reset() {
        if (!entry) { return; }
        if (--entry->refs == 0) {
            // 마지막 몫: 짝을 캐시에서 빼면 머티리얼이 풀림(열쇠는 지우기 전에 베낌 — 지우면 entry 가 사라짐)
            const detail::StageMaterial2DKey key = entry->key;
            pools->materials.erase(key);
        }
        entry = nullptr;
        pools = SharedPtr<detail::StageScene2DPools>();
    }

    // ---------------------------------------------------------------- 접근자 칸

    namespace {
        /// 빌트인 머티리얼 칸의 값(정적 애셋을 가리킴).
        struct StageMaterial2DBuiltinHold final : StageAssetHold {
            const Material2DAsset* asset = nullptr;
        };

        bool setPosition2(StageTransform2D& t, const vec2& v) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) { return false; }
            t.transform->setLocalPosition(v);
            return true;
        }
        vec2 getPosition2(const StageTransform2D& t) { return t.transform->getLocalPosition(); }
        bool setRotation2(StageTransform2D& t, const float& a) {
            if (!std::isfinite(a)) { return false; }
            t.angle = a;
            t.transform->setLocalRotation(complex::rotation(a));
            return true;
        }
        float getRotation2(const StageTransform2D& t) {
            // 기억한 각의 회전 그대로면 그 각(한 바퀴 넘는 값·끝자리까지), 코드가 바꿨으면 지금 회전의 각
            const complex r = t.transform->getLocalRotation();
            const complex a = complex::rotation(t.angle);
            if (r.re == a.re && r.im == a.im) { return t.angle; }
            return std::atan2(r.im, r.re);
        }
        /// 방향(J2D-6): 회전을 단위 복소수 (x, y) 그대로(각에서 셈하지 않아 (0, −1) 같은 방향이 끝자리까지). 길이가 1 에서 1e-3 넘게
        /// 벗어나거나 유한하지 않으면 거절. 지금 회전과 비트까지 같으면 기억한 각을 두어(쓴 글에는 rotation 과 direction 이 함께 있음 —
        /// rotation 7 이 다시 읽어도 7) 아무것도 바꾸지 않습니다.
        bool setDirection2(StageTransform2D& t, const vec2& v) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !(std::fabs(v.x * v.x + v.y * v.y - 1.0f) <= 1e-3f)) { return false; }
            const complex r = t.transform->getLocalRotation();
            if (r.re == v.x && r.im == v.y) { return true; }
            t.angle = std::atan2(v.y, v.x);
            t.transform->setLocalRotation(complex(v.x, v.y));
            return true;
        }
        vec2 getDirection2(const StageTransform2D& t) {
            const complex r = t.transform->getLocalRotation();
            return vec2(r.re, r.im);
        }
        bool setScale2(StageTransform2D& t, const vec2& v) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) { return false; }
            t.transform->setLocalScale(v);
            return true;
        }
        vec2 getScale2(const StageTransform2D& t) { return t.transform->getLocalScale(); }

        /// 그리기 부품의 mask 칸(노드 참조 — 풀릴 때 부름, J2D-4): 가리킨 노드의 Mask2D 를 이 부품만의 머티리얼에 겁니다.
        /// false 면 칸 오류(Mask2D 없음·LIT·커스텀·마스크를 만들 수 없음). 편집 표식이면 텍스처 없는 마스크는 오류 없이 넘어갑니다.
        template<class P> bool setDrawMask(P& x, const Entity& target) {
            x.draw.mask = target;
            if (detail::EntityInternal::isEmpty(target)) { return true; }
            StageScene2DContext* ctx = x.pools ? x.pools->context : nullptr;
            if (!ctx) { return false; }
            const auto m = target.getComponent<StageMask2D, NEVER, 0, Reap::MarkCompact>();
            if (!m) { YR_DEBUG_ALERT("2D 그리기 부품: mask 노드에 Mask2D 가 없음"); return false; }
            Mask2D mask;
            if (!m->build(&mask, ctx->nearestSampler())) {
                if (ctx->editing() && !m->texture) { return true; }   // 편집 중간 상태
                YR_DEBUG_ALERT("2D 그리기 부품: Mask2D 를 만들 수 없음(texture·크기·행렬)");
                return false;
            }
            if constexpr (std::is_same_v<P, StageSpriteAnim2D> || std::is_same_v<P, StageTileMap2D>) {
                // 렌더러가 든 머티리얼(노드끼리 나누지 않음)에 바로
                constexpr Material2DKind kind = std::is_same_v<P, StageSpriteAnim2D> ? Material2DKind::SPRITE : Material2DKind::TILE;
                const Material2DAsset* a = x.material.asset ? x.material.asset : Material2DAsset::defaultFor(kind);
                if (a->mode == SpriteMode::LIT) { YR_DEBUG_ALERT("2D 그리기 부품: mask 는 LIT 머티리얼과 함께 쓰지 못함"); return false; }
                if (!x.live) { return true; }
                uint32_t count = 0;
                if constexpr (std::is_same_v<P, StageSpriteAnim2D>) { count = x.renderer->materialCountOf(); }
                else { count = x.renderer->map.layerCount(); }
                for (uint32_t i = 0; i < count; ++i) {
                    if (!x.renderer->material(i)->setMask(&mask)) { return false; }
                }
                return true;
            }
            else if constexpr (std::is_same_v<P, StageText2D>) {
                if (!x.slot) { return true; }
                for (size_t i = 0; i < x.pages.size() && i < x.slot->runs.size(); ++i) {
                    detail::StageTextRun& run = *x.slot->runs[i];
                    StageMaterial2D slot;
                    slot.asset = x.material.asset;
                    slot.instance = std::move(x.pages[i]);
                    Material2DTarget t;
                    t.font = x.font.get();
                    t.page = run.page;
                    t.owner = &run;
                    const bool ok = ctx->maskMaterial(Material2DKind::TEXT, slot, t, mask);
                    run.item.setMaterial(slot.get());
                    x.pages[i] = std::move(slot.instance);
                    if (!ok) { return false; }
                }
                return true;
            }
            else {
                Material2DKind kind = Material2DKind::SPRITE;
                RenderItem2D<>* item = nullptr;
                Material2DTarget t;
                t.texture = x.draw.texture;
                if constexpr (std::is_same_v<P, StageSprite2D>) {
                    if (!x.slot) { return true; }
                    t.owner = x.slot;
                    item = &x.slot->item;
                }
                else {
                    if (!x.renderer) { return true; }
                    t.owner = x.renderer;
                    item = &x.renderer->item;
                    kind = std::is_same_v<P, StageNineSlice2D> ? Material2DKind::NINE_SLICE :
                           std::is_same_v<P, StageShape2D> ? Material2DKind::SHAPE :
                           std::is_same_v<P, StagePolyline2D> ? Material2DKind::POLYLINE : Material2DKind::POLYGON;
                }
                const bool ok = ctx->maskMaterial(kind, x.material, t, mask);
                item->setMaterial(x.material.get());
                return ok;
            }
        }
        /// mask 칸 기술(노드 참조 접근자 칸 — StageRegistry::property 는 Entity 를 받지 않아 직접 채움). 다시 놓는 칸입니다.
        template<class P> StageFieldDesc maskField() {
            StageFieldDesc d;
            d.name = "mask";
            d.type = StageFieldType::NODE_REF;
            d.set = +[](void* part, const void* value) -> bool { return setDrawMask(*static_cast<P*>(part), *static_cast<const Entity*>(value)); };
            d.get = +[](const void* part, void* value) { *static_cast<Entity*>(value) = static_cast<const P*>(part)->draw.mask; };
            d.reinsertOnEdit = true;
            return d;
        }
    }

    // ---------------------------------------------------------------- 공통 칸·그라디언트

    bool StageDraw2D::toRgba8(const vec4& c, uint32_t* out) {
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const float x = c.entry[k];
            if (!(x >= 0.0f && x <= 1.0f)) { return false; }   // NaN 도 여기서 걸림
            v |= uint32_t(x * 255.0f + 0.5f) << (8 * k);
        }
        *out = v;
        return true;
    }

    bool StageDraw2D::check(uint32_t* rgba) const {
        if (!toRgba8(color, rgba)) { YR_DEBUG_ALERT("2D 그리기 부품: color 는 0~1 RGBA"); return false; }
        if (sortPriority < -32768 || sortPriority > 32767) { YR_DEBUG_ALERT("2D 그리기 부품: sortPriority 가 int16 밖", sortPriority); return false; }
        if (!std::isfinite(sortBias)) { YR_DEBUG_ALERT("2D 그리기 부품: sortBias 가 유한하지 않음"); return false; }
        if (uint32_t(motion) >= SCENE_MOTION_COUNT) { return false; }
        // 가위: 정수, 너비·높이 0 이상, int32 안(넓이 0 은 늘 그리지 않음 — 엔진 뜻 그대로)
        const vec4& s = scissor;
        if (!(std::floor(s.x) == s.x && std::floor(s.y) == s.y && std::floor(s.z) == s.z && std::floor(s.w) == s.w && s.z >= 0.0f && s.w >= 0.0f &&
              s.x >= -2147483648.0f && s.x < 2147483648.0f && s.y >= -2147483648.0f && s.y < 2147483648.0f && s.z < 4294967296.0f && s.w < 4294967296.0f)) {
            YR_DEBUG_ALERT("2D 그리기 부품: scissor 는 정수 x·y·너비·높이(너비·높이 0 이상)");
            return false;
        }
        return true;
    }

    bool StageDraw2D::applyTo(RenderItem2DBase& item) const {
        item.setSortPriority(int16_t(sortPriority));
        item.setSortBias(sortBias);
        if (hasScissor()) { item.setScissorRect(int32_t(scissor.x), int32_t(scissor.y), uint32_t(scissor.z), uint32_t(scissor.w)); }
        else { item.clearScissorRect(); }
        return item.setMotion(motion);
    }

    // ---------------------------------------------------------------- Mask2D·Lighting2D

    bool StageMask2D::build(Mask2D* out, const Sampler* nearest) const {
        const Texture* t = texture.get();
        if (!t) { return false; }
        const bool sized = size.x != 0.0f || size.y != 0.0f;
        const vec2 s = sized ? size : vec2(float(t->width()), float(t->height()));
        if (!(s.x > 0.0f && s.y > 0.0f && std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(pivot.x) && std::isfinite(pivot.y))) { return false; }
        // 월드 → 지역(전역 행렬의 역) → uv: u = (지역 x + pivot.x × 너비) / 너비
        cmat3 toLocal;
        if (self) {
            if (!self->getGlobalTransform().affineInverse2D(&toLocal)) { return false; }
        }
        Mask2D m;
        m.texture = t;
        m.sampler = filter == Filter::NEAREST ? nearest : nullptr;
        m.channel = channel;
        m.invert = invert;
        m.worldToMask = cmat3::scale2D(1.0f / s.x, 1.0f / s.y) * cmat3::translate2D(pivot.x * s.x, pivot.y * s.y) * toLocal;
        if (!m.isValid()) { return false; }
        *out = m;
        return true;
    }

#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
    bool StageLighting2D::applyTo(Lighting2D& lighting, View2D& view) const {
        return lighting.setAmbient(ambient) && lighting.setShadowMode(shadow) && view.setHeightMargin(heightMargin);
    }
#endif

    bool StageGradient2D::build(Gradient2D* out, bool* on) const {
        *on = false;
        if (kind == Kind::NONE) { return true; }
        if (uint32_t(kind) > uint32_t(Kind::ANGULAR) || offsets.size() != colors.size() || offsets.empty() ||
            offsets.size() > Gradient2D::MAX_STOPS) {
            YR_DEBUG_ALERT("2D 그라디언트: gradientOffsets·gradientColors 는 같은 길이 1~8", uint32_t(offsets.size()), uint32_t(colors.size()));
            return false;
        }
        Gradient2D g;
        g.kind = GradientKind(uint32_t(kind) - 1);
        g.spread = spread;
        g.a = from;
        g.b = to;
        g.stopCount = uint32_t(offsets.size());
        for (uint32_t i = 0; i < g.stopCount; ++i) {
            g.stops[i] = offsets[i];
            if (!StageDraw2D::toRgba8(colors[i], &g.colors[i])) { YR_DEBUG_ALERT("2D 그라디언트: 색은 0~1 RGBA", i); return false; }
        }
        if (!g.isValid()) { YR_DEBUG_ALERT("2D 그라디언트: 띠 값이 맞지 않음(위치 차례·두 점·반지름)"); return false; }
        *out = g;
        *on = true;
        return true;
    }

    // ---------------------------------------------------------------- StageCamera2D

    bool StageCamera2D::applyTo(View2D& view) const {
        if (!rig) { return false; }
        view.camera.attachTo(&rig->transform);
        return true;
    }

    void StageCamera2D::bindFollow() {
        followed = follow;
        if (!rig) { return; }
        if (!detail::EntityInternal::isEmpty(follow)) {
            const auto t = follow.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
            if (t) { rig->follow(t->transform); return; }
            YR_DEBUG_ALERT("Camera2D: follow 노드에 Transform2D 가 없음 — 원점을 봄");
            rig->follow(vec2(0, 0));
            return;
        }
        if (self) { rig->follow(self); }
        else { rig->follow(vec2(0, 0)); }
    }

    void StageCamera2D::update(size_t dtNs, const Entity&) {
        if (!rig) { return; }
        if (!(follow == followed)) { bindFollow(); }
        rig->update(uint64_t(dtNs));
    }

    // ---------------------------------------------------------------- StageScene2DContext

    StageScene2DContext::StageScene2DContext(Scene2D<>* scene, const SpritePipeline* pipeline)
        : scene_(scene), pipeline_(pipeline), pools(makeShared<detail::StageScene2DPools>()) {
        pools->context = this;
        if (pipeline_) {
            // filter NEAREST 머티리얼이 나눌 샘플러(밉도 NEAREST — 픽셀 아트)
            SamplerCreationOptions o;
            o.magFilter = Filter::NEAREST;
            o.minFilter = Filter::NEAREST;
            o.mipFilter = Filter::NEAREST;
            nearest_ = Graphics::createSampler(o);
        }
    }

    // 풀·캐시는 남은 컴포넌트·몫이 쥐고 있으면 그것들이 떨어질 때 풀립니다.
    StageScene2DContext::~StageScene2DContext() { pools->context = nullptr; }

    StageScene2DContext::Stats StageScene2DContext::stats() {
        Stats s;
        s.transforms = pools->transforms.size();
        s.materials = uint32_t(pools->materials.size());
        for (auto& e : pools->materials) { s.materialsCreated += e.second->material ? 1u : 0u; }
        s.materialFailures = materialFailures;
        return s;
    }

    bool StageScene2DContext::materialLocal(void*, const String& path, UniquePtr<StageAssetHold>* out, AssetLoadResult* result, uint32_t* detail) {
        if (!path.startsWith(Material2DAsset::PREFIX)) { return false; }
        const Material2DAsset* a = Material2DAsset::builtin(path.view());
        if (!a) {
            *result = AssetLoadResult::DECODE;
            *detail = 1;   // 모르는 빌트인 경로
            return true;
        }
        auto h = makeUnique<StageMaterial2DBuiltinHold>();
        h->type = typeId<StageMaterial2DBuiltinHold>();
        h->asset = a;
        *out = std::move(h);
        *result = AssetLoadResult::OK;
        *detail = 0;
        return true;
    }

    AssetOrder StageScene2DContext::MaterialHold::load(AssetManager& assets, const char* path, StageAssetDone done) {
        return assets.load<Material2DAsset>(path, [done = std::move(done)](AssetRef<Material2DAsset> r, AssetLoadResult result, uint32_t detail) {
            UniquePtr<StageAssetHold> hold;
            if (result == AssetLoadResult::OK && r.get()) {
                auto h = makeUnique<MaterialHold>();
                h->type = typeId<MaterialHold>();
                h->ref = std::move(r);
                hold = std::move(h);
            }
            done(std::move(hold), result, detail);
        });
    }

    bool StageScene2DContext::materialAssign(StageMaterial2D& slot, const StageAssetHold* hold) {
        if (!hold) { return false; }
        slot.customHold = SharedPtr<StageAssetHold>();
        slot.custom = nullptr;
        if (hold->type == typeId<MaterialHold>()) {
            const MaterialHold& h = *static_cast<const MaterialHold*>(hold);
            slot.ref = h.ref;
            slot.asset = slot.ref.get();
            slot.customHold = h.custom;
            slot.custom = h.customMaterial;
            return slot.asset != nullptr;
        }
        if (hold->type == typeId<StageMaterial2DBuiltinHold>()) {
            slot.ref = AssetRef<Material2DAsset>();
            slot.asset = static_cast<const StageMaterial2DBuiltinHold*>(hold)->asset;
            return true;
        }
        return false;
    }

    bool StageScene2DContext::acquireMaterial(Material2DKind kind, StageMaterial2D& slot, const Material2DTarget& target) {
        slot.instance.reset();
        const Material2DAsset* a = slot.asset ? slot.asset : Material2DAsset::defaultFor(kind);
        if (!a || a->kind != kind) { return false; }
        if (!a->customPath.empty()) {
            // 커스텀(registerParts<M> 의 형식): 몫 없이 받은 머티리얼 그대로(파이프라인 없는 시험에서도 받은 것이 있으면 됨)
            if (!slot.custom) { YR_DEBUG_ALERT("2D 머티리얼: custom 칸을 받을 형식이 없거나 받지 못함(registerParts<M>)", a->customPath); return false; }
            return true;
        }
        if (kind == Material2DKind::TEXT && !target.font) { return false; }

        // 대상 가운데 이 종류가 쓰지 않는 것은 열쇠에서 뺌(도형에 텍스처를 줘도 같은 짝)
        detail::StageMaterial2DKey key;
        key.asset = a;
        key.owner = target.owner;
        if (kind == Material2DKind::SPRITE || kind == Material2DKind::NINE_SLICE || kind == Material2DKind::TILE) { key.texture = target.texture; }
        if (kind == Material2DKind::TEXT) {
            key.font = target.font;
            key.page = target.page;
        }

        if (UniquePtr<detail::StageMaterial2DEntry>* found = pools->materials.find(key)) {
            detail::StageMaterial2DEntry* e = found->get();
            ++e->refs;
            slot.instance.pools = pools;
            slot.instance.entry = e;
            return true;
        }

        auto e = makeUnique<detail::StageMaterial2DEntry>();
        e->key = key;
        if (pipeline_) {
            const Sampler* sampler = a->nearest && nearest_ ? &nearest_ : nullptr;
            // 종류마다 실제 머티리얼(만들기 전 setter 는 기억했다가 create 때 올림 — LIT 값은 만든 뒤에)
            const bool lit = a->mode == SpriteMode::LIT;
            if (kind == Material2DKind::SPRITE) {
                auto m = makeUnique<SpriteMaterial>();
                bool ok = m->setColor(a->color) && m->setTexture(target.texture, sampler) && m->create(*pipeline_, a->mode);
                if (ok && lit) { ok = m->setHeight(a->height, a->heightScale) && m->setSpecular(a->roughness, a->specularIntensity); }
                if (ok && a->hasLightTextures()) { ok = m->setLightTextures(a->lightTextures[0], a->lightTextures[1], a->lightTextures[2]); }
                if (ok) { e->material = std::move(m); }
            }
            else if (kind == Material2DKind::NINE_SLICE) {
                auto m = makeUnique<NineSliceMaterial>();
                bool ok = m->setColor(a->color) && m->setTexture(target.texture, sampler) && m->create(*pipeline_, a->mode);
                if (ok && lit) { ok = m->setHeight(a->height, a->heightScale) && m->setSpecular(a->roughness, a->specularIntensity); }
                if (ok && a->hasLightTextures()) { ok = m->setLightTextures(a->lightTextures[0], a->lightTextures[1], a->lightTextures[2]); }
                if (ok) { e->material = std::move(m); }
            }
            else if (kind == Material2DKind::SHAPE) {
                auto m = makeUnique<ShapeMaterial>();
                bool ok = m->setColor(a->color) && m->create(*pipeline_);
                if (ok && lit) { ok = m->setLit(true) && m->setHeight(a->height) && m->setSpecular(a->roughness, a->specularIntensity); }
                if (ok) { e->material = std::move(m); }
            }
            else if (kind == Material2DKind::POLYLINE) {
                auto m = makeUnique<PolylineMaterial>();
                bool ok = m->setColor(a->color) && m->create(*pipeline_);
                if (ok && lit) { ok = m->setLit(true) && m->setHeight(a->height) && m->setSpecular(a->roughness, a->specularIntensity); }
                if (ok) { e->material = std::move(m); }
            }
            else if (kind == Material2DKind::POLYGON) {
                auto m = makeUnique<PolygonMaterial>();
                bool ok = m->setColor(a->color) && m->create(*pipeline_);
                if (ok && lit) { ok = m->setLit(true) && m->setHeight(a->height) && m->setSpecular(a->roughness, a->specularIntensity); }
                if (ok) { e->material = std::move(m); }
            }
            else if (kind == Material2DKind::TILE) {
                // 격자(setGrid)는 타일맵 부품이 owner 몫에 넣음(J2D-2)
                auto m = makeUnique<TileMaterial>();
                bool ok = m->setColor(a->color) && m->setTexture(target.texture, sampler) && m->create(*pipeline_, a->mode);
                if (ok && lit) { ok = m->setHeight(a->height, a->heightScale) && m->setSpecular(a->roughness, a->specularIntensity); }
                if (ok && a->hasLightTextures()) { ok = m->setLightTextures(a->lightTextures[0], a->lightTextures[1], a->lightTextures[2]); }
                if (ok) { e->material = std::move(m); }
            }
            else if (kind == Material2DKind::TEXT) {
                auto m = makeUnique<GlyphMaterial>();
                bool ok = m->setColor(a->color) && m->create(*pipeline_, *target.font, target.page);
                if (ok && a->snapSet) { ok = m->setSnap(a->snap); }
                if (ok) { e->material = std::move(m); }
            }
            else {
                YR_DEBUG_ALERT("StageScene2DContext::acquireMaterial: 모르는 종류", uint32_t(kind));
                return false;
            }
            if (!e->material) {
                // 실패는 캐시에 남기지 않음(디바이스가 생긴 뒤 다시 놓으면 됨)
                ++materialFailures;
                return false;
            }
        }
        e->refs = 1;
        detail::StageMaterial2DEntry* raw = e.get();
        pools->materials.tryEmplace(key, std::move(e));
        slot.instance.pools = pools;
        slot.instance.entry = raw;
        return true;
    }

    bool StageScene2DContext::maskMaterial(Material2DKind kind, StageMaterial2D& slot, const Material2DTarget& target, const Mask2D& mask) {
        const Material2DAsset* a = slot.asset ? slot.asset : Material2DAsset::defaultFor(kind);
        if (!a || slot.custom || !a->customPath.empty() || a->mode == SpriteMode::LIT) {
            YR_DEBUG_ALERT("2D 그리기 부품: mask 는 커스텀·LIT 머티리얼과 함께 쓰지 못함");
            return false;
        }
        // 이 부품만의 몫(그라디언트처럼 이미 owner 몫이면 그대로 — 다시 받으면 띠가 사라짐)
        if (!slot.instance || slot.instance.entry->key.owner != target.owner) {
            if (!acquireMaterial(kind, slot, target)) { return false; }
        }
        Material* m = slot.instance.get();
        if (!m) { return true; }   // 파이프라인 없음
        bool ok = false;
        if (kind == Material2DKind::SPRITE) { ok = static_cast<SpriteMaterial*>(m)->setMask(&mask); }
        else if (kind == Material2DKind::NINE_SLICE) { ok = static_cast<NineSliceMaterial*>(m)->setMask(&mask); }
        else if (kind == Material2DKind::SHAPE) { ok = static_cast<ShapeMaterial*>(m)->setMask(&mask); }
        else if (kind == Material2DKind::POLYLINE) { ok = static_cast<PolylineMaterial*>(m)->setMask(&mask); }
        else if (kind == Material2DKind::POLYGON) { ok = static_cast<PolygonMaterial*>(m)->setMask(&mask); }
        else if (kind == Material2DKind::TILE) { ok = static_cast<TileMaterial*>(m)->setMask(&mask); }
        else if (kind == Material2DKind::TEXT) { ok = static_cast<GlyphMaterial*>(m)->setMask(&mask); }
        if (!ok) { YR_DEBUG_ALERT("2D 그리기 부품: setMask 실패", uint32_t(kind)); }
        return ok;
    }

    bool StageScene2DContext::registerCommon(StageRegistry& registry, const CustomFormat& custom) {
        editing_ = registry.editing();
        bool ok = true;

        // ---- Transform2D
        {
            StageRegistry::Part p;
            p.name = "Transform2D";
            p.typeId = typeId<StageTransform2D>();
            p.context = this;
            p.fields = {
                StageRegistry::property<&setPosition2, &getPosition2>("position"),
                StageRegistry::property<&setRotation2, &getRotation2, UiAngle>("rotation", {}),
                StageRegistry::property<&setDirection2, &getDirection2>("direction"),
                StageRegistry::property<&setScale2, &getScale2>("scale"),
            };
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageTransform2D* t = e.addComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!t->transform) {
                    t->pools = ctx.pools;
                    t->ticket = ctx.pools->transforms.emplace();
                    t->transform = ctx.pools->transforms.find(t->ticket);
                }
                return t;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageTransform2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            // 부모 노드에 Transform2D 가 있으면 그 자식으로 잇습니다(같은 차원만). addChild 는 전역을 보존하므로(지역을 역산) 지역 칸 값을 다시 넣습니다.
            p.finish = +[](void*, void* part, const Entity&, const Entity& parent) -> bool {
                StageTransform2D& t = *static_cast<StageTransform2D*>(part);
                if (detail::EntityInternal::isEmpty(parent)) { return true; }
                const auto parentPart = parent.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (!parentPart) { return true; }
                Transform2D<>* pt = parentPart->transform;
                const vec2 position = t.transform->getLocalPosition();
                const complex rotation = t.transform->getLocalRotation();
                const vec2 scale = t.transform->getLocalScale();
                const float shear = t.transform->getLocalShear();
                if (!pt->addChild(t.transform)) { return false; }
                t.transform->setLocalPosition(position);
                t.transform->setLocalRotation(rotation);
                t.transform->setLocalScale(scale);
                t.transform->setLocalShear(shear);
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- 그리기 부품(J2D-2) 공통: 이름 표
        const std::initializer_list<StageEnumName> motionNames{ { "STATIC", int64_t(SceneMotion::STATIC) }, { "DYNAMIC", int64_t(SceneMotion::DYNAMIC) },
                                                                { "SEMI", int64_t(SceneMotion::SEMI) } };
        const std::initializer_list<StageEnumName> gradientNames{
            { "NONE", int64_t(StageGradient2D::Kind::NONE) }, { "LINEAR", int64_t(StageGradient2D::Kind::LINEAR) },
            { "RADIAL", int64_t(StageGradient2D::Kind::RADIAL) }, { "ANGULAR", int64_t(StageGradient2D::Kind::ANGULAR) } };
        const std::initializer_list<StageEnumName> spreadNames{ { "PAD", int64_t(GradientSpread::PAD) }, { "REPEAT", int64_t(GradientSpread::REPEAT) },
                                                                { "REFLECT", int64_t(GradientSpread::REFLECT) } };

        // ---- Sprite
        {
            StageRegistry::Part p;
            p.name = "Sprite";
            p.typeId = typeId<StageSprite2D>();
            p.context = this;
            p.fields = {
                materialField<StageSprite2D, &StageSprite2D::material>(),
                StageRegistry::nestedField<&StageSprite2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StageSprite2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StageSprite2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StageSprite2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StageSprite2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StageSprite2D>(),
                StageRegistry::field<&StageSprite2D::sheet>("sheet"),
                StageRegistry::field<&StageSprite2D::sprite>("sprite"),
                StageRegistry::field<&StageSprite2D::texture>("texture"),
                StageRegistry::field<&StageSprite2D::uv>("uv"),
                StageRegistry::field<&StageSprite2D::size>("size"),
                StageRegistry::field<&StageSprite2D::pivot>("pivot"),
                StageRegistry::field<&StageSprite2D::angle, UiAngle>("angle", {}),
                StageRegistry::field<&StageSprite2D::flipX>("flipX"),
                StageRegistry::field<&StageSprite2D::flipY>("flipY"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageSprite2D* x = e.addComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->slot) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->sprites.emplace();
                    x->slot = ctx.pools->sprites.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageSprite2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageSprite2D& x = *static_cast<StageSprite2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                Sprite s;
                const Texture* texture = nullptr;
                const bool sized = x.size.x != 0.0f || x.size.y != 0.0f;
                if (x.sheet) {
                    // 시트: 자리·크기·원점·uv 는 시트의 것, size 를 주면 크기만 바꿈(원점 비율 그대로)
                    const SpriteSheet& sheet = *x.sheet;
                    const uint32_t i = x.sprite.empty() ? 0u : sheet.find(x.sprite.view());
                    if (i == SpriteSheet::NONE || i >= sheet.sprites().size()) {
                        YR_DEBUG_ALERT("Sprite: 시트에 없는 스프라이트", x.sprite);
                        return false;
                    }
                    s = sheet.sprite(i);
                    texture = sheet.texture();
                    if (sized) { s.size = x.size; }
                }
                else {
                    texture = x.texture.get();
                    s.uv = x.uv;
                    s.pivot = x.pivot;
                    if (sized) { s.size = x.size; }
                    else if (texture) { s.size = vec2(std::fabs(x.uv.z - x.uv.x) * float(texture->width()), std::fabs(x.uv.w - x.uv.y) * float(texture->height())); }
                    else { s.size = vec2(1, 1); }
                }
                s.angle = x.angle;
                if (x.flipX) { s.size.x = -s.size.x; }
                if (x.flipY) { s.size.y = -s.size.y; }
                s.color = rgba;
                if (!x.slot->batch.update(&s, 1)) { return false; }
                x.slot->batch.apply(&x.slot->item);
                Material2DTarget target;
                target.texture = texture;
                x.draw.texture = texture;
                if (!ctx.acquireMaterial(Material2DKind::SPRITE, x.material, target)) { return false; }
                RenderItem2D<>& item = x.slot->item;
                item.setMaterial(x.material.get());
                if (!x.draw.applyTo(item)) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { item.source.attachTo(t->transform); }
                return !ctx.scene_ || ctx.scene_->add(&item);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- SpriteAnim
        {
            StageRegistry::Part p;
            p.name = "SpriteAnim";
            p.typeId = typeId<StageSpriteAnim2D>();
            p.context = this;
            p.fields = {
                materialField<StageSpriteAnim2D, &StageSpriteAnim2D::material>(),
                StageRegistry::nestedField<&StageSpriteAnim2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StageSpriteAnim2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StageSpriteAnim2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StageSpriteAnim2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StageSpriteAnim2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StageSpriteAnim2D>(),
                StageRegistry::field<&StageSpriteAnim2D::animation>("animation"),
                StageRegistry::field<&StageSpriteAnim2D::clip>("clip"),
                StageRegistry::field<&StageSpriteAnim2D::autoplay>("autoplay"),
                StageRegistry::field<&StageSpriteAnim2D::speed>("speed"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageSpriteAnim2D* x = e.addComponent<StageSpriteAnim2D>().operator->();
                if (!x->renderer) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->anims.emplace();
                    x->renderer = ctx.pools->anims.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageSpriteAnim2D>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageSpriteAnim2D>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageSpriteAnim2D>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageSpriteAnim2D& x = *static_cast<StageSpriteAnim2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                if (!(x.speed >= 0.0f) || !std::isfinite(x.speed)) { YR_DEBUG_ALERT("SpriteAnim: speed 는 0 이상 유한"); return false; }
                const Material2DAsset* a = x.material.asset ? x.material.asset : Material2DAsset::defaultFor(Material2DKind::SPRITE);
                if (a->kind != Material2DKind::SPRITE) { YR_DEBUG_ALERT("SpriteAnim: sprite 종류 머티리얼이어야 함"); return false; }
                if (!a->customPath.empty()) { YR_DEBUG_ALERT("SpriteAnim: 커스텀 머티리얼은 쓰지 못함(렌더러가 시트마다 만듦)"); return false; }
                if (!x.animation) {
                    if (ctx.editing_) { return true; }   // 편집 중간 상태: 등록하지 않음
                    YR_DEBUG_ALERT("SpriteAnim: animation 이 없음");
                    return false;
                }
                if (!ctx.pipeline_) { return true; }   // 렌더러를 만들지 않음(시험·GPU 없는 툴)
                SpriteAnimRenderer& r = *x.renderer;
                if (!r.setAnimation(x.animation, *ctx.pipeline_, a->mode, a->nearest && ctx.nearest_ ? &ctx.nearest_ : nullptr)) { return false; }
                // 머티리얼 애셋 값을 시트마다의 머티리얼에 옮김(노드끼리 나누지 않음)
                for (uint32_t i = 0; i < r.materialCountOf(); ++i) {
                    SpriteMaterial& m = *r.material(i);
                    bool ok = m.setColor(a->color);
                    if (ok && a->mode == SpriteMode::LIT) { ok = m.setHeight(a->height, a->heightScale) && m.setSpecular(a->roughness, a->specularIntensity); }
                    if (ok && a->hasLightTextures()) { ok = m.setLightTextures(a->lightTextures[0], a->lightTextures[1], a->lightTextures[2]); }
                    if (!ok) { return false; }
                }
                r.setColor(rgba);
                r.animator.setSpeed(x.speed);
                const bool played = x.clip.empty() ? r.animator.play(uint32_t(0)) : r.animator.play(x.clip.view());
                if (!played) { YR_DEBUG_ALERT("SpriteAnim: 없는 클립", x.clip); return false; }
                if (!x.autoplay) { r.animator.pause(); }
                if (!r.refresh() || !x.draw.applyTo(r.item)) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { r.item.source.attachTo(t->transform); }
                x.live = true;
                return !ctx.scene_ || ctx.scene_->add(&r.item);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- NineSlice
        {
            StageRegistry::Part p;
            p.name = "NineSlice";
            p.typeId = typeId<StageNineSlice2D>();
            p.context = this;
            p.fields = {
                materialField<StageNineSlice2D, &StageNineSlice2D::material>(),
                StageRegistry::nestedField<&StageNineSlice2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StageNineSlice2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StageNineSlice2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StageNineSlice2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StageNineSlice2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StageNineSlice2D>(),
                StageRegistry::field<&StageNineSlice2D::sheet>("sheet"),
                StageRegistry::field<&StageNineSlice2D::sprite>("sprite"),
                StageRegistry::field<&StageNineSlice2D::texture>("texture"),
                StageRegistry::field<&StageNineSlice2D::uv>("uv"),
                StageRegistry::field<&StageNineSlice2D::innerUv>("innerUv"),
                StageRegistry::field<&StageNineSlice2D::border>("border"),
                StageRegistry::field<&StageNineSlice2D::size>("size"),
                StageRegistry::field<&StageNineSlice2D::pivot>("pivot"),
                StageRegistry::field<&StageNineSlice2D::borderScale>("borderScale"),
                StageRegistry::field<&StageNineSlice2D::angle, UiAngle>("angle", {}),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageNineSlice2D* x = e.addComponent<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->renderer) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->nineSlices.emplace();
                    x->renderer = ctx.pools->nineSlices.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageNineSlice2D& x = *static_cast<StageNineSlice2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                NineSlice n;
                const Texture* texture = nullptr;
                const bool sized = x.size.x != 0.0f || x.size.y != 0.0f;
                if (x.sheet) {
                    const SpriteSheet& sheet = *x.sheet;
                    const uint32_t i = x.sprite.empty() ? 0u : sheet.find(x.sprite.view());
                    if (i == SpriteSheet::NONE || i >= sheet.sprites().size()) {
                        YR_DEBUG_ALERT("NineSlice: 시트에 없는 스프라이트", x.sprite);
                        return false;
                    }
                    const vec2 pixels = sheet.sprite(i).size;
                    n = sheet.nineSlice(i, sized ? x.size : vec2(std::fabs(pixels.x), std::fabs(pixels.y)), x.borderScale);
                    texture = sheet.texture();
                }
                else {
                    texture = x.texture.get();
                    n.uv = x.uv;
                    n.innerUv = x.innerUv;
                    n.border = x.border;
                    n.pivot = x.pivot;
                    if (sized) { n.size = x.size; }
                    else if (texture) { n.size = vec2(std::fabs(x.uv.z - x.uv.x) * float(texture->width()), std::fabs(x.uv.w - x.uv.y) * float(texture->height())); }
                    else { n.size = vec2(1, 1); }
                }
                n.color = rgba;
                n.angle = x.angle;
                if (!x.renderer->setSlices(&n, 1)) { return false; }
                Material2DTarget target;
                target.texture = texture;
                x.draw.texture = texture;
                if (!ctx.acquireMaterial(Material2DKind::NINE_SLICE, x.material, target)) { return false; }
                RenderItem2D<>& item = x.renderer->item;
                item.setMaterial(x.material.get());
                if (!x.draw.applyTo(item)) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { item.source.attachTo(t->transform); }
                return !ctx.scene_ || ctx.scene_->add(&item);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Shape
        {
            StageRegistry::Part p;
            p.name = "Shape";
            p.typeId = typeId<StageShape2D>();
            p.context = this;
            p.fields = {
                materialField<StageShape2D, &StageShape2D::material>(),
                StageRegistry::nestedField<&StageShape2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StageShape2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StageShape2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StageShape2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StageShape2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StageShape2D>(),
                StageRegistry::enumField<&StageShape2D::shape>("shape", { { "ROUND_RECT", int64_t(SdfShapeKind::ROUND_RECT) },
                                                                           { "ELLIPSE", int64_t(SdfShapeKind::ELLIPSE) } }),
                StageRegistry::field<&StageShape2D::size>("size"),
                StageRegistry::field<&StageShape2D::pivot>("pivot"),
                StageRegistry::field<&StageShape2D::center>("center"),
                StageRegistry::field<&StageShape2D::angle, UiAngle>("angle", {}),
                StageRegistry::field<&StageShape2D::cornerRadius>("cornerRadius"),
                StageRegistry::field<&StageShape2D::strokeWidth>("strokeWidth"),
                StageRegistry::field<&StageShape2D::strokeColor>("strokeColor"),
                StageRegistry::nestedEnumField<&StageShape2D::gradient, &StageGradient2D::kind>("gradient", gradientNames),
                StageRegistry::nestedEnumField<&StageShape2D::gradient, &StageGradient2D::spread>("gradientSpread", spreadNames),
                StageRegistry::nestedField<&StageShape2D::gradient, &StageGradient2D::from>("gradientFrom"),
                StageRegistry::nestedField<&StageShape2D::gradient, &StageGradient2D::to>("gradientTo"),
                StageRegistry::nestedField<&StageShape2D::gradient, &StageGradient2D::offsets>("gradientOffsets"),
                StageRegistry::nestedField<&StageShape2D::gradient, &StageGradient2D::colors>("gradientColors"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageShape2D* x = e.addComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->renderer) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->shapes.emplace();
                    x->renderer = ctx.pools->shapes.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageShape2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageShape2D& x = *static_cast<StageShape2D*>(part);
                uint32_t rgba = 0, stroke = 0;
                if (!x.draw.check(&rgba)) { return false; }
                if (!StageDraw2D::toRgba8(x.strokeColor, &stroke)) { YR_DEBUG_ALERT("Shape: strokeColor 는 0~1 RGBA"); return false; }
                if (!(x.size.x >= 0.0f && x.size.y >= 0.0f)) { YR_DEBUG_ALERT("Shape: size 는 0 이상"); return false; }
                SdfShape s;
                s.kind = x.shape;
                s.halfSize = x.size * 0.5f;
                s.center = (vec2(0.5f, 0.5f) - x.pivot) * x.size + x.center;
                s.angle = x.angle;
                s.cornerRadius = x.cornerRadius;
                s.strokeWidth = x.strokeWidth;
                s.fillColor = rgba;
                s.strokeColor = stroke;
                if (!x.renderer->setShapes(&s, 1)) { return false; }
                Gradient2D g;
                bool gradient = false;
                if (!x.gradient.build(&g, &gradient)) { return false; }
                Material2DTarget target;
                if (gradient) { target.owner = x.renderer; }   // 띠는 머티리얼 상태라 이 노드만의 것
                if (gradient && x.material.custom) { YR_DEBUG_ALERT("SHAPE: 그라디언트는 커스텀 머티리얼과 함께 쓰지 못함"); return false; }
                if (!ctx.acquireMaterial(Material2DKind::SHAPE, x.material, target)) { return false; }
                if (gradient && x.material.instance.get() && !static_cast<ShapeMaterial*>(x.material.instance.get())->setGradient(&g)) { return false; }
                RenderItem2D<>& item = x.renderer->item;
                item.setMaterial(x.material.get());
                if (!x.draw.applyTo(item)) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { item.source.attachTo(t->transform); }
                return !ctx.scene_ || ctx.scene_->add(&item);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Polyline
        {
            StageRegistry::Part p;
            p.name = "Polyline";
            p.typeId = typeId<StagePolyline2D>();
            p.context = this;
            p.fields = {
                materialField<StagePolyline2D, &StagePolyline2D::material>(),
                StageRegistry::nestedField<&StagePolyline2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StagePolyline2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StagePolyline2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StagePolyline2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StagePolyline2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StagePolyline2D>(),
                StageRegistry::field<&StagePolyline2D::points>("points"),
                StageRegistry::field<&StagePolyline2D::width>("width"),
                StageRegistry::field<&StagePolyline2D::pixelWidth>("pixelWidth"),
                StageRegistry::enumField<&StagePolyline2D::join>("join", { { "MITER", int64_t(LineJoin::MITER) }, { "ROUND", int64_t(LineJoin::ROUND) },
                                                                            { "BEVEL", int64_t(LineJoin::BEVEL) } }),
                StageRegistry::enumField<&StagePolyline2D::cap>("cap", { { "BUTT", int64_t(LineCap::BUTT) }, { "ROUND", int64_t(LineCap::ROUND) },
                                                                          { "SQUARE", int64_t(LineCap::SQUARE) } }),
                StageRegistry::field<&StagePolyline2D::miterLimit>("miterLimit"),
                StageRegistry::field<&StagePolyline2D::closed>("closed"),
                StageRegistry::nestedEnumField<&StagePolyline2D::gradient, &StageGradient2D::kind>("gradient", gradientNames),
                StageRegistry::nestedEnumField<&StagePolyline2D::gradient, &StageGradient2D::spread>("gradientSpread", spreadNames),
                StageRegistry::nestedField<&StagePolyline2D::gradient, &StageGradient2D::from>("gradientFrom"),
                StageRegistry::nestedField<&StagePolyline2D::gradient, &StageGradient2D::to>("gradientTo"),
                StageRegistry::nestedField<&StagePolyline2D::gradient, &StageGradient2D::offsets>("gradientOffsets"),
                StageRegistry::nestedField<&StagePolyline2D::gradient, &StageGradient2D::colors>("gradientColors"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StagePolyline2D* x = e.addComponent<StagePolyline2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->renderer) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->polylines.emplace();
                    x->renderer = ctx.pools->polylines.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StagePolyline2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StagePolyline2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StagePolyline2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StagePolyline2D& x = *static_cast<StagePolyline2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                if (x.points.size() < 2) {
                    if (ctx.editing_) { return true; }   // 편집 중간 상태: 등록하지 않음
                    YR_DEBUG_ALERT("Polyline: points 는 2 개 이상", uint32_t(x.points.size()));
                    return false;
                }
                Polyline l;
                l.points = x.points.data();
                l.count = uint32_t(x.points.size());
                l.width = x.width;
                l.miterLimit = x.miterLimit;
                l.color = rgba;
                l.join = x.join;
                l.cap = x.cap;
                l.closed = x.closed;
                l.pixelWidth = x.pixelWidth;
                if (!x.renderer->setLines(&l, 1)) { return false; }
                Gradient2D g;
                bool gradient = false;
                if (!x.gradient.build(&g, &gradient)) { return false; }
                Material2DTarget target;
                if (gradient) { target.owner = x.renderer; }
                if (gradient && x.material.custom) { YR_DEBUG_ALERT("POLYLINE: 그라디언트는 커스텀 머티리얼과 함께 쓰지 못함"); return false; }
                if (!ctx.acquireMaterial(Material2DKind::POLYLINE, x.material, target)) { return false; }
                if (gradient && x.material.instance.get() && !static_cast<PolylineMaterial*>(x.material.instance.get())->setGradient(&g)) { return false; }
                RenderItem2D<>& item = x.renderer->item;
                item.setMaterial(x.material.get());
                if (!x.draw.applyTo(item)) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { item.source.attachTo(t->transform); }
                return !ctx.scene_ || ctx.scene_->add(&item);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Polygon
        {
            StageRegistry::Part p;
            p.name = "Polygon";
            p.typeId = typeId<StagePolygon2D>();
            p.context = this;
            p.fields = {
                materialField<StagePolygon2D, &StagePolygon2D::material>(),
                StageRegistry::nestedField<&StagePolygon2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StagePolygon2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StagePolygon2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StagePolygon2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StagePolygon2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StagePolygon2D>(),
                StageRegistry::field<&StagePolygon2D::points>("points"),
                StageRegistry::nestedEnumField<&StagePolygon2D::gradient, &StageGradient2D::kind>("gradient", gradientNames),
                StageRegistry::nestedEnumField<&StagePolygon2D::gradient, &StageGradient2D::spread>("gradientSpread", spreadNames),
                StageRegistry::nestedField<&StagePolygon2D::gradient, &StageGradient2D::from>("gradientFrom"),
                StageRegistry::nestedField<&StagePolygon2D::gradient, &StageGradient2D::to>("gradientTo"),
                StageRegistry::nestedField<&StagePolygon2D::gradient, &StageGradient2D::offsets>("gradientOffsets"),
                StageRegistry::nestedField<&StagePolygon2D::gradient, &StageGradient2D::colors>("gradientColors"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StagePolygon2D* x = e.addComponent<StagePolygon2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->renderer) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->polygons.emplace();
                    x->renderer = ctx.pools->polygons.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StagePolygon2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StagePolygon2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StagePolygon2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StagePolygon2D& x = *static_cast<StagePolygon2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                if (x.points.size() < 3) {
                    if (ctx.editing_) { return true; }
                    YR_DEBUG_ALERT("Polygon: points 는 3 개 이상", uint32_t(x.points.size()));
                    return false;
                }
                Polygon shape;
                shape.points = x.points.data();
                shape.count = uint32_t(x.points.size());
                shape.color = rgba;
                if (!x.renderer->setPolygons(&shape, 1)) { return false; }
                Gradient2D g;
                bool gradient = false;
                if (!x.gradient.build(&g, &gradient)) { return false; }
                Material2DTarget target;
                if (gradient) { target.owner = x.renderer; }
                if (gradient && x.material.custom) { YR_DEBUG_ALERT("POLYGON: 그라디언트는 커스텀 머티리얼과 함께 쓰지 못함"); return false; }
                if (!ctx.acquireMaterial(Material2DKind::POLYGON, x.material, target)) { return false; }
                if (gradient && x.material.instance.get() && !static_cast<PolygonMaterial*>(x.material.instance.get())->setGradient(&g)) { return false; }
                RenderItem2D<>& item = x.renderer->item;
                item.setMaterial(x.material.get());
                if (!x.draw.applyTo(item)) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { item.source.attachTo(t->transform); }
                return !ctx.scene_ || ctx.scene_->add(&item);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Text
        {
            StageRegistry::Part p;
            p.name = "Text";
            p.typeId = typeId<StageText2D>();
            p.context = this;
            p.fields = {
                materialField<StageText2D, &StageText2D::material>(),
                StageRegistry::nestedField<&StageText2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StageText2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StageText2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StageText2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StageText2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StageText2D>(),
                StageRegistry::field<&StageText2D::font>("font"),
                StageRegistry::field<&StageText2D::text>("text"),
                StageRegistry::field<&StageText2D::size>("size"),
                StageRegistry::enumField<&StageText2D::strike>("strike", { { "BITMAP", int64_t(FontStrikeMode::BITMAP) },
                                                                            { "SDF", int64_t(FontStrikeMode::SDF) } }),
                StageRegistry::field<&StageText2D::box>("box"),
                StageRegistry::enumField<&StageText2D::align>("align", { { "LEFT", int64_t(TextHorizontalAlign::LEFT) },
                                                                          { "CENTER", int64_t(TextHorizontalAlign::CENTER) },
                                                                          { "RIGHT", int64_t(TextHorizontalAlign::RIGHT) } }),
                StageRegistry::enumField<&StageText2D::valign>("valign", { { "TOP", int64_t(TextVerticalAlign::TOP) },
                                                                            { "MIDDLE", int64_t(TextVerticalAlign::MIDDLE) },
                                                                            { "BOTTOM", int64_t(TextVerticalAlign::BOTTOM) } }),
                StageRegistry::field<&StageText2D::lineSpacing>("lineSpacing"),
                StageRegistry::field<&StageText2D::letterSpacing>("letterSpacing"),
                StageRegistry::field<&StageText2D::wrap>("wrap"),
                StageRegistry::enumField<&StageText2D::overflow>("overflow", { { "NONE", int64_t(TextOverflow::NONE) },
                                                                                { "CLIP", int64_t(TextOverflow::CLIP) },
                                                                                { "ELLIPSIS", int64_t(TextOverflow::ELLIPSIS) } }),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageText2D* x = e.addComponent<StageText2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->slot) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->texts.emplace();
                    x->slot = ctx.pools->texts.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageText2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageText2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageText2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageText2D& x = *static_cast<StageText2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                if (x.material.asset && !x.material.asset->customPath.empty()) { YR_DEBUG_ALERT("Text: 커스텀 머티리얼은 쓰지 못함(페이지마다 만듦)"); return false; }
                if (!x.font) {
                    if (ctx.editing_) { return true; }
                    YR_DEBUG_ALERT("Text: font 가 없음");
                    return false;
                }
                const Font* fonts[1] = { x.font.get() };
                TextLayoutOptions o;
                o.fonts = fonts;
                o.fontCount = 1;
                o.mode = x.strike;
                o.size = x.size;
                o.width = x.box.x;
                o.height = x.box.y;
                o.horizontalAlign = x.align;
                o.verticalAlign = x.valign;
                o.lineSpacing = x.lineSpacing;
                o.letterSpacing = x.letterSpacing;
                o.wrap = x.wrap;
                o.overflow = x.overflow;
                TextLayout layout;
                if (layout.layout(x.text.data(), x.text.size(), o) != TextLayout::Result::OK) { return false; }
                // 배치 결과에 나온 페이지(처음 나온 차례)마다 항목 하나
                Array<uint16_t> pages;
                for (const GlyphQuad& q : layout.quads()) {
                    bool seen = false;
                    for (const uint16_t pg : pages) { seen = seen || pg == q.page; }
                    if (!seen) { pages.pushBack(q.page); }
                }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                x.slot->runs.clear();
                x.pages.clear();
                for (const uint16_t page : pages) {
                    UniquePtr<detail::StageTextRun> run = makeUnique<detail::StageTextRun>();
                    if (!run->run.update(layout, 0, page, nullptr, rgba)) { return false; }
                    run->page = page;
                    run->run.apply(&run->item);
                    StageMaterial2D m;
                    m.asset = x.material.asset;   // 애셋은 x.material 이 살려 둠
                    Material2DTarget target;
                    target.font = x.font.get();
                    target.page = page;
                    if (!ctx.acquireMaterial(Material2DKind::TEXT, m, target)) { return false; }
                    run->item.setMaterial(m.instance.get());
                    if (!x.draw.applyTo(run->item)) { return false; }
                    if (t) { run->item.source.attachTo(t->transform); }
                    if (ctx.scene_ && !ctx.scene_->add(&run->item)) { return false; }
                    x.pages.pushBack(std::move(m.instance));
                    x.slot->runs.pushBack(std::move(run));
                }
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- TileMap
        {
            StageRegistry::Part p;
            p.name = "TileMap";
            p.typeId = typeId<StageTileMap2D>();
            p.context = this;
            p.fields = {
                materialField<StageTileMap2D, &StageTileMap2D::material>(),
                StageRegistry::nestedField<&StageTileMap2D::draw, &StageDraw2D::color>("color"),
                StageRegistry::nestedField<&StageTileMap2D::draw, &StageDraw2D::sortPriority>("sortPriority"),
                StageRegistry::nestedField<&StageTileMap2D::draw, &StageDraw2D::sortBias>("sortBias"),
                StageRegistry::nestedEnumField<&StageTileMap2D::draw, &StageDraw2D::motion>("motion", motionNames),
                StageRegistry::nestedField<&StageTileMap2D::draw, &StageDraw2D::scissor>("scissor"),
                maskField<StageTileMap2D>(),
                StageRegistry::field<&StageTileMap2D::map>("map"),
                StageRegistry::field<&StageTileMap2D::animate>("animate"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.fields[0].assetMore = custom.more;   // 머티리얼 칸: 커스텀 받기(registerParts<M>)
            p.fields[0].assetJoin = custom.join;
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageTileMap2D* x = e.addComponent<StageTileMap2D>().operator->();
                if (!x->renderer) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->tileMaps.emplace();
                    x->renderer = ctx.pools->tileMaps.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageTileMap2D>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageTileMap2D>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageTileMap2D>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageTileMap2D& x = *static_cast<StageTileMap2D*>(part);
                uint32_t rgba = 0;
                if (!x.draw.check(&rgba)) { return false; }
                const Material2DAsset* a = x.material.asset ? x.material.asset : Material2DAsset::defaultFor(Material2DKind::TILE);
                if (a->kind != Material2DKind::TILE) { YR_DEBUG_ALERT("TileMap: tile 종류 머티리얼이어야 함"); return false; }
                if (!a->customPath.empty()) { YR_DEBUG_ALERT("TileMap: 커스텀 머티리얼은 쓰지 못함(렌더러가 층마다 만듦)"); return false; }
                if (!x.map) {
                    if (ctx.editing_) { return true; }
                    YR_DEBUG_ALERT("TileMap: map 이 없음");
                    return false;
                }
                // 층 우선순위 + sortPriority 가 int16 안인지(렌더러 없이도 같은 판정)
                for (uint32_t l = 0; l < x.map->layerCount(); ++l) {
                    const int32_t prio = int32_t(x.map->layer(l).getSortPriority()) + x.draw.sortPriority;
                    if (prio < -32768 || prio > 32767) { YR_DEBUG_ALERT("TileMap: 층 우선순위 + sortPriority 가 int16 밖", l, prio); return false; }
                }
                if (!ctx.pipeline_) { return true; }
                TileMapRenderer& r = *x.renderer;
                if (!r.setMap(x.map, *ctx.pipeline_, a->mode, a->nearest && ctx.nearest_ ? &ctx.nearest_ : nullptr)) { return false; }
                for (uint32_t l = 0; l < r.map.layerCount(); ++l) {
                    TileLayer& layer = r.map.layer(l);
                    layer.setSortPriority(int16_t(int32_t(layer.getSortPriority()) + x.draw.sortPriority));
                    TileMaterial& m = *r.material(l);
                    bool ok = m.setColor(a->color * x.draw.color);
                    if (ok && a->mode == SpriteMode::LIT) { ok = m.setHeight(a->height, a->heightScale) && m.setSpecular(a->roughness, a->specularIntensity); }
                    if (ok && a->hasLightTextures()) { ok = m.setLightTextures(a->lightTextures[0], a->lightTextures[1], a->lightTextures[2]); }
                    if (!ok) { return false; }
                }
                // 가위는 build 가 새로 만든 항목에도 이어지게 렌더러에(refresh 앞)
                if (x.draw.hasScissor()) { r.setScissorRect(int32_t(x.draw.scissor.x), int32_t(x.draw.scissor.y), uint32_t(x.draw.scissor.z), uint32_t(x.draw.scissor.w)); }
                else { r.clearScissorRect(); }
                if (!r.refresh()) { return false; }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                RenderItem2D<>* items = r.items();
                for (uint32_t i = 0; i < r.itemCount(); ++i) {
                    items[i].setSortBias(x.draw.sortBias);
                    if (!items[i].setMotion(x.draw.motion)) { return false; }
                    if (t) { items[i].source.attachTo(t->transform); }
                    if (ctx.scene_ && !ctx.scene_->add(&items[i])) { return false; }
                }
                x.live = true;
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Camera2D
        {
            StageRegistry::Part p;
            p.name = "Camera2D";
            p.typeId = typeId<StageCamera2D>();
            p.context = this;
            p.fields = {
                StageRegistry::field<&StageCamera2D::viewSize>("viewSize"),
                StageRegistry::field<&StageCamera2D::zoom>("zoom"),
                StageRegistry::field<&StageCamera2D::follow>("follow"),
                StageRegistry::field<&StageCamera2D::offset>("offset"),
                StageRegistry::field<&StageCamera2D::deadZone>("deadZone"),
                StageRegistry::field<&StageCamera2D::halfLife>("halfLife"),
                StageRegistry::field<&StageCamera2D::bounds>("bounds"),
                StageRegistry::field<&StageCamera2D::pixelSnap>("pixelSnap"),
            };
            // follow 는 매 프레임 update 가 따라 잇고, 나머지는 놓을 때 리그에 넣음
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = d.type != StageFieldType::NODE_REF; }
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageCamera2D* x = e.addComponent<StageCamera2D>().operator->();
                if (!x->rig) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->cameras.emplace();
                    x->rig = ctx.pools->cameras.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageCamera2D>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageCamera2D>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageCamera2D>::each(fn, user); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                StageCamera2D& x = *static_cast<StageCamera2D*>(part);
                const vec4& b = x.bounds;
                const bool noBounds = b.x == 0.0f && b.y == 0.0f && b.z == 0.0f && b.w == 0.0f;
                if (!(x.viewSize.x > 0.0f && x.viewSize.y > 0.0f && std::isfinite(x.viewSize.x) && std::isfinite(x.viewSize.y)) ||
                    !(x.zoom > 0.0f && std::isfinite(x.zoom)) || !(x.halfLife >= 0.0f && std::isfinite(x.halfLife)) ||
                    !(x.deadZone.x >= 0.0f && x.deadZone.y >= 0.0f && std::isfinite(x.deadZone.x) && std::isfinite(x.deadZone.y)) ||
                    !std::isfinite(x.offset.x) || !std::isfinite(x.offset.y) ||
                    !(noBounds || (b.x < b.z && b.y < b.w && std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.z) && std::isfinite(b.w)))) {
                    YR_DEBUG_ALERT("Camera2D: viewSize·zoom 양수, deadZone·halfLife 0 이상, bounds 는 넷 다 0 이거나 min < max(모두 유한)");
                    return false;
                }
                CameraRig2D& rig = *x.rig;
                rig.setViewSize(x.viewSize);
                rig.setZoom(x.zoom, true);
                rig.setDeadZone(x.deadZone, x.offset);
                rig.setHalfLife(x.halfLife);
                rig.setBounds(noBounds ? AABB2D() : AABB2D(vec2(b.x, b.y), vec2(b.z, b.w)));
                rig.setPixelSnap(x.pixelSnap);
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                x.self = t ? t->transform : nullptr;
                x.bindFollow();
                rig.snap();
                return true;
            };
            // 노드 참조를 푼 뒤(준비 훅): follow 대상으로 다시 잇고 바로 옮김
            p.ready = +[](void*, void* part, const Entity&) {
                StageCamera2D& x = *static_cast<StageCamera2D*>(part);
                x.bindFollow();
                if (x.rig) { x.rig->snap(); }
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Mask2D(J2D-4): 값만 듭니다. 가리키는 그리기 부품의 mask 칸이 풀릴 때 마스크를 만들어 겁니다.
        {
            StageRegistry::Part p;
            p.name = "Mask2D";
            p.typeId = typeId<StageMask2D>();
            p.context = this;
            p.fields = {
                StageRegistry::field<&StageMask2D::texture>("texture"),
                StageRegistry::field<&StageMask2D::size>("size"),
                StageRegistry::field<&StageMask2D::pivot>("pivot"),
                StageRegistry::enumField<&StageMask2D::channel>("channel", { { "RED", int64_t(MaskChannel::RED) }, { "ALPHA", int64_t(MaskChannel::ALPHA) } }),
                StageRegistry::field<&StageMask2D::invert>("invert"),
                StageRegistry::enumField<&StageMask2D::filter>("filter", { { "NEAREST", int64_t(Filter::NEAREST) }, { "LINEAR", int64_t(Filter::LINEAR) } }),
            };
            p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<StageMask2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageMask2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageMask2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageMask2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void*, void* part, const Entity& e, const Entity&) -> bool {
                StageMask2D& x = *static_cast<StageMask2D*>(part);
                if (!(x.size.x >= 0.0f && x.size.y >= 0.0f && std::isfinite(x.size.x) && std::isfinite(x.size.y) && std::isfinite(x.pivot.x) &&
                      std::isfinite(x.pivot.y))) {
                    YR_DEBUG_ALERT("Mask2D: size 는 0 이상, pivot 은 유한");
                    return false;
                }
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                x.self = t ? t->transform : nullptr;
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Light2D(J2D-4)
        {
            StageRegistry::Part p;
            p.name = "Light2D";
            p.typeId = typeId<StageLight2D>();
            p.context = this;
            p.fields = {
                StageRegistry::enumField<&StageLight2D::type>("kind", { { "DIRECTIONAL", int64_t(LightType::DIRECTIONAL) }, { "POINT", int64_t(LightType::POINT) },
                                                                        { "SPOT", int64_t(LightType::SPOT) } }),
                StageRegistry::field<&StageLight2D::color>("color"),
                StageRegistry::field<&StageLight2D::intensity>("intensity"),
                StageRegistry::field<&StageLight2D::range>("range"),
                StageRegistry::field<&StageLight2D::height>("height"),
                StageRegistry::field<&StageLight2D::innerAngle, UiAngle>("innerAngle", {}),
                StageRegistry::field<&StageLight2D::outerAngle, UiAngle>("outerAngle", {}),
                StageRegistry::field<&StageLight2D::elevation, UiAngle>("elevation", {}),
                StageRegistry::field<&StageLight2D::castShadow>("castShadow"),
                StageRegistry::field<&StageLight2D::sourceRadius>("sourceRadius"),
            };
            for (StageFieldDesc& d : p.fields) { d.reinsertOnEdit = true; }
            p.add = +[](void* c, const Entity& e) -> void* {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageLight2D* x = e.addComponent<StageLight2D, NEVER, 0, Reap::MarkCompact>().operator->();
                if (!x->light) {
                    x->pools = ctx.pools;
                    x->ticket = ctx.pools->lights.emplace();
                    x->light = ctx.pools->lights.find(x->ticket);
                }
                return x;
            };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageLight2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageLight2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageLight2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void* c, void* part, const Entity& e, const Entity&) -> bool {
                StageScene2DContext& ctx = *static_cast<StageScene2DContext*>(c);
                StageLight2D& x = *static_cast<StageLight2D*>(part);
                SceneLight2D<>& l = *x.light;
                // 엔진 setter 가 값을 보고 알림(종류를 먼저 — 광원 크기 검사가 지금 종류로 봄)
                if (!l.setType(x.type) || !l.setColor(x.color) || !l.setIntensity(x.intensity) || !l.setRange(x.range) || !l.setHeight(x.height) ||
                    !l.setSpotAngles(x.innerAngle, x.outerAngle) || !l.setElevation(x.elevation) || !l.setSourceRadius(x.sourceRadius)) {
                    return false;
                }
                l.setCastShadow(x.castShadow);
                const auto t = e.getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                if (t) { l.source.attachTo(t->transform); }
                return !ctx.scene_ || ctx.scene_->addLight(&l);
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }

        // ---- Lighting2D(J2D-4): 값만 듭니다(윗단이 applyTo).
        {
            StageRegistry::Part p;
            p.name = "Lighting2D";
            p.typeId = typeId<StageLighting2D>();
            p.context = this;
            p.fields = {
                StageRegistry::field<&StageLighting2D::ambient>("ambient"),
                StageRegistry::enumField<&StageLighting2D::shadow>("shadow", { { "NONE", int64_t(Shadow2DMode::NONE) },
                                                                               { "REFERENCE", int64_t(Shadow2DMode::REFERENCE) },
                                                                               { "HORIZON", int64_t(Shadow2DMode::HORIZON) } }),
                StageRegistry::field<&StageLighting2D::heightMargin>("heightMargin"),
            };
            p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<StageLighting2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<StageLighting2D, NEVER, 0, Reap::MarkCompact>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<StageLighting2D, NEVER, 0, Reap::MarkCompact>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<StageLighting2D, NEVER, 0, Reap::MarkCompact>::each(fn, user); };
            p.finish = +[](void*, void* part, const Entity&, const Entity&) -> bool {
                const StageLighting2D& x = *static_cast<const StageLighting2D*>(part);
                const vec3& a = x.ambient;
                if (!(a.x >= 0.0f && a.y >= 0.0f && a.z >= 0.0f && std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z)) ||
                    !(x.heightMargin >= 0.0f && std::isfinite(x.heightMargin))) {
                    YR_DEBUG_ALERT("Lighting2D: ambient 는 0 이상 유한, heightMargin 은 0 이상 유한");
                    return false;
                }
                return true;
            };
            ok = registry.registerPart(std::move(p)) && ok;
        }
        return ok;
    }
}
