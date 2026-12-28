// 타일맵의 그리기 부분(TileMaterial·TileChunkBatch·TileMapRenderer, yr_tile_map.h). 데이터 부분은 yr_tile_map_data.cpp.
#include "yr_tile_map.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include <cmath>

#include "../core/yr_algorithm.h"
#include <cstring>

namespace yr {
    static_assert(sizeof(vec4) == 16, "TileMaterial 블록은 vec4 가 16B 라고 봄");

    // ---------------------------------------------------------------- TileMaterial

    bool TileMaterial::create(const SpritePipeline& pipeline, SpriteMode mode_) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("TileMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        if (mode_ != SpriteMode::SOLID && mode_ != SpriteMode::BLENDED && mode_ != SpriteMode::LIT && mode_ != SpriteMode::PMA) {
            YR_DEBUG_ALERT("TileMaterial::create: 모르는 모드", static_cast<uint32_t>(mode_));
            return false;
        }
#if !defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (mode_ == SpriteMode::LIT) { LOGWARN("[sprite] TileMaterial: LIT is not built (YERM_LIGHT2D is OFF)"); return false; }
#endif
        if (mode_ == SpriteMode::LIT && maskOn) { YR_DEBUG_ALERT("TileMaterial::create: LIT 는 마스크와 함께 쓰지 않음(먼저 setMask(nullptr))"); return false; }
        UniformBuffer ub = block;
        if (!ub) {
            UniformBufferCreationOptions uo;
            uo.size = sizeof(Block);
            uo.initialData = &data;
            ub = Graphics::createUniformBuffer(uo);
            if (!ub) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("TileMaterial::create: 블록 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        const UniformBuffer prevBlock = block;
        const SpriteMode prevMode = mode;
        const ScenePass prevKind = kind;
        block = ub;
        mode = mode_;
        kind = mode_ == SpriteMode::LIT ? pipeline.gbuffer() : pipeline.pass();
        white = pipeline.white;
        defaultSampler = pipeline.defaultSampler;
        shaders = pipeline.shaders;
        ShaderResourceSet s;
        if (!makeSet(&s) || !applyPass()) {
            block = prevBlock;
            mode = prevMode;
            kind = prevKind;
            return false;
        }
        if (prevKind.isValid() && prevKind != kind) { clearPass(prevKind); }   // 모드가 종류를 바꿈(LIT ↔ 보통)
        setSet(s);
        return true;
    }

    bool TileMaterial::applyPass() {
        // 인스턴스 꼴(TileChunkBatch::update 가 쓰는 것): u16 넷을 정수로.
        const VertexAttribute attributes[1] = {
            { 0, 0, 4, VertexType::U16, false },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 1;
        po.instanceStride = TileChunkBatch::INSTANCE_STRIDE;
        const bool lit = mode == SpriteMode::LIT, pma = mode == SpriteMode::PMA;
        po.vertexShader = &shaders->get(lit ? detail::SpriteShader::TILE_LIT_VERT : maskOn ? detail::SpriteShader::TILE_MASK_VERT : detail::SpriteShader::TILE_VERT);
        po.fragmentShader = &shaders->get(lit ? detail::SpriteShader::TILE_LIT_FRAG : pma ? (maskOn ? detail::SpriteShader::TILE_PMA_MASK_FRAG : detail::SpriteShader::TILE_PMA_FRAG) : maskOn ? detail::SpriteShader::TILE_MASK_FRAG : detail::SpriteShader::TILE_FRAG);
        po.topology = Topology::TRIANGLE_STRIP;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = mode == SpriteMode::BLENDED ? AlphaBlend::normal() : pma ? AlphaBlend::pma() : AlphaBlend::overwrite();
        po.alphaBlend[1] = AlphaBlend::overwrite();   // LIT 의 G 버퍼 칸 1·2
        po.alphaBlend[2] = AlphaBlend::overwrite();
        return setPass(kind, po);
    }

    bool TileMaterial::makeSet(ShaderResourceSet* out) const {
        const UniformBuffer* ubs[1] = { &block };
        const Texture* base = texture ? &texture : &white;
        const bool lit = mode == SpriteMode::LIT, pma = mode == SpriteMode::PMA;
        const Texture* ts[4] = { base, &maskTexture, &white, &white };
        if (lit) {   // 색, 법선, 높이, 스페큘러(없는 칸은 흰 텍스처 — 블록의 있음 표시로 거름)
            for (uint32_t i = 0; i < 3; ++i) { ts[1 + i] = litTextures[i] ? &litTextures[i] : &white; }
        }
        // 마스크 판은 샘플러 하나를 색·마스크가 나눔(yr_mask2d.h "샘플러"): 색 쪽 샘플러, 없으면 기본 옵션 샘플러.
        const Sampler* ss[1] = { sampler ? &sampler : &defaultSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &shaders->get(lit ? detail::SpriteShader::TILE_LIT_FRAG : pma ? (maskOn ? detail::SpriteShader::TILE_PMA_MASK_FRAG : detail::SpriteShader::TILE_PMA_FRAG) : maskOn ? detail::SpriteShader::TILE_MASK_FRAG : detail::SpriteShader::TILE_FRAG);
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = lit ? 4 : maskOn ? 2 : 1;
        o.samplers = ss;
        o.samplerCount = (lit || maskOn) ? 1 : (sampler ? 1 : 0);   // 보통 판에서 없으면 텍스처의 기본 샘플러
        *out = Graphics::createShaderResourceSet(o);
        if (!*out) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("TileMaterial: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    bool TileMaterial::upload() {
        if (!block) { return true; }
        return block.update(&data);
    }

    bool TileMaterial::setColor(const vec4& c) {
        data.color = c;
        return upload();
    }

    bool TileMaterial::setTexture(const Texture* texture_, const Sampler* sampler_) {
        texture = texture_ ? *texture_ : Texture();
        sampler = sampler_ ? *sampler_ : Sampler();
        if (!block) { return true; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        setSet(s);
        return true;
    }

    bool TileMaterial::setLightTextures(const Texture* normal, const Texture* height, const Texture* specular) {
        litTextures[0] = normal ? *normal : Texture();
        litTextures[1] = height ? *height : Texture();
        litTextures[2] = specular ? *specular : Texture();
        data.lit[0].z = height ? 1.0f : 0.0f;
        data.lit[0].w = normal ? 1.0f : 0.0f;
        if (!block) { return true; }
        if (!upload()) { return false; }
        if (mode != SpriteMode::LIT) { return true; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        setSet(s);
        return true;
    }

    bool TileMaterial::setHeight(float base, float scale) {
        if (!std::isfinite(base) || !std::isfinite(scale)) { YR_DEBUG_ALERT("TileMaterial::setHeight: 유한하지 않음"); return false; }
        data.lit[0].x = base;
        data.lit[0].y = scale;
        if (!block) { return true; }
        return upload();
    }

    bool TileMaterial::setSpecular(float roughness, float intensity) {
        if (!(roughness >= 0.0f && roughness <= 1.0f && intensity >= 0.0f && intensity <= 1.0f)) {
            YR_DEBUG_ALERT("TileMaterial::setSpecular: 0~1 밖");
            return false;
        }
        data.lit[1].x = roughness;
        data.lit[1].y = intensity;
        if (!block) { return true; }
        return upload();
    }

    bool TileMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("TileMaterial::setMask: 맞지 않는 마스크"); return false; }
        if (m && mode == SpriteMode::LIT) { YR_DEBUG_ALERT("TileMaterial::setMask: LIT 는 마스크와 함께 쓰지 않음"); return false; }
        const bool was = maskOn;
        if (m) {
            maskTexture = *m->texture;
            maskSampler = m->sampler ? *m->sampler : Sampler();
            mask = *m;
            mask.texture = &maskTexture;
            mask.sampler = m->sampler ? &maskSampler : nullptr;
            detail::packMask(*m, data.mask);
        }
        else {
            maskTexture = Texture();
            maskSampler = Sampler();
        }
        maskOn = m != nullptr;
        if (!block) { return true; }
        if (m && !upload()) { return false; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        if (was != maskOn && !applyPass()) { return false; }
        setSet(s);
        return true;
    }

    bool TileMaterial::setGrid(const TileSet& set, const vec2& cellSize, const vec2& origin) {
        if (!set.tileCount()) { YR_DEBUG_ALERT("TileMaterial::setGrid: 격자 없는 타일셋"); return false; }
        const float tw = float(set.textureWidth()), th = float(set.textureHeight());
        data.grid = vec4(cellSize.x, cellSize.y, origin.x, origin.y);
        data.atlas = vec4(float(set.margin()) / tw, float(set.margin()) / th,
                          float(set.tileWidth() + set.spacing()) / tw, float(set.tileHeight() + set.spacing()) / th);
        data.atlas2 = vec4(float(set.tileWidth()) / tw, float(set.tileHeight()) / th, float(set.columns()), 0.0f);
        for (uint32_t a = 0; a < ANIM_VECTORS * 4; ++a) { data.anim[a] = a < set.animationCount() ? set.animationTile(a) : 0u; }
        return upload();
    }

    bool TileMaterial::setAnimationTiles(const uint16_t* tiles, uint32_t n) {
        if (n && !tiles) { YR_DEBUG_ALERT("TileMaterial::setAnimationTiles: nullptr", n); return false; }
        if (n > TileSet::MAX_ANIMATIONS) { YR_DEBUG_ALERT("TileMaterial::setAnimationTiles: 너무 많음", n); return false; }
        bool changed = false;
        for (uint32_t a = 0; a < n; ++a) {
            if (data.anim[a] != tiles[a]) { data.anim[a] = tiles[a]; changed = true; }
        }
        return changed ? upload() : true;
    }

    // ---------------------------------------------------------------- TileChunkBatch

    bool TileChunkBatch::update(const TileLayer& layer, uint32_t chunk, const vec2& cellSize, const vec2& origin) {
        if (chunk >= layer.chunkCount()) { YR_DEBUG_ALERT("TileChunkBatch::update: 청크 범위 밖", chunk); return false; }
        const uint32_t n = layer.chunkSize();
        const uint32_t ky = chunk / layer.chunksX(), kx = chunk - ky * layer.chunksX();
        const uint32_t x0 = kx * n, y0 = ky * n;
        const uint32_t x1 = yr::min(x0 + n, layer.width()), y1 = yr::min(y0 + n, layer.height());

        // 1. 빈 칸이 아닌 칸을 인스턴스 꼴로(행 우선 = 넣은 순서 = 그리는 순서).
        const TileSet* set = layer.tileSet();
        staging.clear();
        uint32_t count = 0;
        bool reported = false;
        if (set) {
            staging.reserve(size_t(x1 - x0) * (y1 - y0) * 4);
            const TileCell* cells = layer.cells();
            for (uint32_t y = y0; y < y1; ++y) {
                for (uint32_t x = x0; x < x1; ++x) {
                    const TileCell c = cells[size_t(y) * layer.width() + x];
                    if (!c.tile) { continue; }
                    if (c.tile > set->tileCount()) {
                        if (!reported) { YR_DEBUG_ALERT("TileChunkBatch::update: 타일셋 범위 밖 번호(뺌)", c.tile, x, y); reported = true; }
                        continue;
                    }
                    const uint32_t a = set->animationOf(c.tile);
                    const uint16_t w = uint16_t((c.flags & 7u) | (a == TileSet::NONE ? 0u : (a + 1u) << 8));
                    staging.pushBack(uint16_t(x));
                    staging.pushBack(uint16_t(y));
                    staging.pushBack(c.tile);
                    staging.pushBack(w);
                    ++count;
                }
            }
        }

        // 2. 메시: 용량 안이면 갱신, 넘치면 두 배로 새로(NineSliceBatch 와 같음).
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (count > cap || !m) {   // 빈 묶음도 메시는 있어야 함
            cap = yr::max(yr::max(count, 1u), cap * 2);
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("TileChunkBatch::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint16_t EMPTY[4] = {};
        if (!m.update(count ? staging.data() : EMPTY, count)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("TileChunkBatch::update: 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = count;
        localBounds = AABB2D(vec2(origin.x + float(x0) * cellSize.x, origin.y + float(y0) * cellSize.y),
                             vec2(origin.x + float(x1) * cellSize.x, origin.y + float(y1) * cellSize.y));
        return true;
    }

    SceneGeometry TileChunkBatch::geometry() const {
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        g.instanceCount = instanceCount;
        return g;
    }

    void TileChunkBatch::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("TileChunkBatch::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (!localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }

    // ---------------------------------------------------------------- TileMapRenderer

    bool TileMapRenderer::build(const SpritePipeline& pipeline, SpriteMode mode) {
        const uint32_t layers = map.layerCount();
        uint32_t total = 0;
        for (uint32_t l = 0; l < layers; ++l) { total += map.layer(l).chunkCount(); }

        // 1. 새로 만듦(실패하면 버리고 이전 것 그대로).
        UniquePtr<TileMaterial[]> mats = makeUnique<TileMaterial[]>(yr::max(layers, 1u));
        UniquePtr<TileChunkBatch[]> bats = makeUnique<TileChunkBatch[]>(yr::max(total, 1u));
        UniquePtr<RenderItem2D<>[]> its = makeUnique<RenderItem2D<>[]>(yr::max(total, 1u));
        Array<LayerState> st;
        st.resize(layers);
        uint32_t first = 0;
        for (uint32_t l = 0; l < layers; ++l) {
            const TileLayer& layer = map.layer(l);
            TileMaterial& mat = mats[l];
            if (!mat.create(pipeline, mode)) { return false; }
            bool textured = false;
            if (l < states.size() && materials) {   // 이전 텍스처·색을 옮김
                const TileMaterial& old = materials[l];
                if (!mat.setColor(old.getColor())) { return false; }
                if (old.texture && !mat.setTexture(&old.texture, old.sampler ? &old.sampler : nullptr)) { return false; }
                textured = static_cast<bool>(old.texture);
            }
            if (!textured && layer.tileSet() && layer.tileSet()->texture() &&
                !mat.setTexture(layer.tileSet()->texture(), sampler ? &sampler : nullptr)) {
                return false;
            }
            if (layer.tileSet() && !mat.setGrid(*layer.tileSet(), map.getCellSize(), map.getOrigin())) { return false; }
            LayerState& s = st[l];
            s.firstItem = first;
            s.width = layer.width();
            s.height = layer.height();
            s.chunkSize = layer.chunkSize();
            s.set = layer.tileSet();
            s.animTiles.clear();
            for (uint32_t k = 0; k < layer.chunkCount(); ++k) {
                TileChunkBatch& b = bats[first + k];
                if (!b.update(layer, k, map.getCellSize(), map.getOrigin())) { return false; }
                RenderItem2D<>& it = its[first + k];
                b.apply(&it);
                it.setMaterial(&mat);
                it.setSortPriority(layer.getSortPriority());
                if (scissorOn) { it.setScissorRect(scissor.x, scissor.y, scissor.width, scissor.height); }
            }
            first += layer.chunkCount();
        }

        // 2. 바꿔 넣고 더러움을 지움.
        itemArray = static_cast<UniquePtr<RenderItem2D<>[]>&&>(its);
        batches = static_cast<UniquePtr<TileChunkBatch[]>&&>(bats);
        materials = static_cast<UniquePtr<TileMaterial[]>&&>(mats);
        states = static_cast<Array<LayerState>&&>(st);
        totalItems = total;
        builtCell = map.getCellSize();
        builtOrigin = map.getOrigin();
        built = true;
        for (uint32_t l = 0; l < layers; ++l) {
            TileLayer& layer = map.layer(l);
            for (uint32_t k = 0; k < layer.chunkCount(); ++k) { layer.clearChunkDirty(k); }
        }
        return refresh();
    }

    bool TileMapRenderer::setMap(AssetRef<TileMap> a, const SpritePipeline& pipeline, SpriteMode mode, const Sampler* s) {
        if (!a.get()) { YR_DEBUG_ALERT("TileMapRenderer::setMap: 빈 애셋"); return false; }
        // build 는 옮길 텍스처가 있으면 그것을 쓰므로, 이전 머티리얼을 버려 새 타일셋의 텍스처를 받게 함.
        itemArray = UniquePtr<RenderItem2D<>[]>();   // 항목(머티리얼을 가리킴)부터
        batches = UniquePtr<TileChunkBatch[]>();
        materials = UniquePtr<TileMaterial[]>();
        states.clear();
        totalItems = 0;
        built = false;
        sampler = s ? *s : Sampler();
        map.copyFrom(*a.get());
        asset = static_cast<AssetRef<TileMap>&&>(a);
        return build(pipeline, mode);
    }

    bool TileMapRenderer::refresh() {
        if (!built) { return false; }
        const uint32_t layers = map.layerCount();
        if (layers != states.size()) { YR_DEBUG_ALERT("TileMapRenderer::refresh: 층 수가 build 때와 다름(build 를 다시)"); return false; }
        const vec2 cs = map.getCellSize(), org = map.getOrigin();
        const bool gridChanged = cs.x != builtCell.x || cs.y != builtCell.y || org.x != builtOrigin.x || org.y != builtOrigin.y;
        bool ok = true;
        for (uint32_t l = 0; l < layers; ++l) {
            TileLayer& layer = map.layer(l);
            LayerState& s = states[l];
            if (layer.width() != s.width || layer.height() != s.height || layer.chunkSize() != s.chunkSize) {
                YR_DEBUG_ALERT("TileMapRenderer::refresh: 층 크기가 build 때와 다름(build 를 다시)", l);
                return false;
            }
            TileMaterial& mat = materials[l];
            const TileSet* set = layer.tileSet();
            if (set != s.set || gridChanged) {
                if (set && !mat.setGrid(*set, cs, org)) { ok = false; }
                s.set = set;
                s.animTiles.clear();
                if (gridChanged) { layer.markAllDirty(); }
            }
            // 애니: 표 번호마다 지금 번호, 바뀐 것이 있을 때만 올림.
            if (set && set->animationCount()) {
                const uint32_t n = set->animationCount();
                if (s.animTiles.size() != n) { s.animTiles.clear(); s.animTiles.resize(n, uint16_t(0)); }
                bool changed = false;
                for (uint32_t a = 0; a < n; ++a) {
                    const uint16_t t = set->animatedTile(a, map.getTime());
                    if (s.animTiles[a] != t) { s.animTiles[a] = t; changed = true; }
                }
                if (changed && !mat.setAnimationTiles(s.animTiles.data(), n)) { ok = false; }
            }
            // 더러운 청크·우선순위.
            for (uint32_t k = 0; k < layer.chunkCount(); ++k) {
                RenderItem2D<>& it = itemArray[s.firstItem + k];
                it.setSortPriority(layer.getSortPriority());
                if (!layer.dirtyChunkCount() || !layer.isChunkDirty(k)) { continue; }
                TileChunkBatch& b = batches[s.firstItem + k];
                if (!b.update(layer, k, cs, org)) { ok = false; continue; }
                b.apply(&it);
                layer.clearChunkDirty(k);
            }
        }
        builtCell = cs;
        builtOrigin = org;
        return ok;
    }

    bool TileMapRenderer::tick(uint64_t dtNs) {
        map.advance(dtNs);
        return refresh();
    }

    void TileMapRenderer::setScissorRect(int32_t x, int32_t y, uint32_t width, uint32_t height) noexcept {
        scissor = ScissorRect2D{ x, y, width, height };
        scissorOn = true;
        for (uint32_t i = 0; i < totalItems; ++i) { itemArray[i].setScissorRect(x, y, width, height); }
    }

    void TileMapRenderer::clearScissorRect() noexcept {
        scissorOn = false;
        for (uint32_t i = 0; i < totalItems; ++i) { itemArray[i].clearScissorRect(); }
    }

    RenderItem2D<>* TileMapRenderer::layerItems(uint32_t layer) noexcept {
        if (!built || layer >= states.size()) { return nullptr; }
        return &itemArray[states[layer].firstItem];
    }

    TileMaterial* TileMapRenderer::material(uint32_t layer) noexcept {
        if (!built || layer >= states.size()) { return nullptr; }
        return &materials[layer];
    }

    const TileChunkBatch* TileMapRenderer::batch(uint32_t item) const noexcept {
        if (!built || item >= totalItems) { return nullptr; }
        return &batches[item];
    }
}
