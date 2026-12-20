// 시험용 가짜 2D 그리기·애셋 앞면(test_stage_scene2d, spec-53 J2D-2). 그리기 부품이 부르는 묶음·렌더러 멤버와, 시트·타일셋·글자가 읽히게
// 텍스처(Ktx2File)·글꼴(Font)을 여기서 정의합니다(진짜 소스는 구운 셰이더 헤더·basisu·GPU 가 있어야 함 — fake_sprite.cpp 와 같은 길).
//   묶음·렌더러  받은 값을 주인(묶음·렌더러 주소)마다 기록합니다(fakeDraw2D 로 시험이 읽음). 같은 주인이 다시 받으면 덮어씁니다.
//   텍스처       KTX2 대신 글 "너비 높이"(예 "32 16"). "bad" 로 시작하면 BAD_MAGIC. 만든 텍스처는 크기만 듭니다.
//   글꼴         바이트와 무관한 고정 글꼴(바이트가 "bad" 로 시작하면 CORRUPT): em 16, 비트맵 굽기 하나(16 px), 페이지 둘 —
//                'A' 는 페이지 0, 'B' 는 페이지 1, ' ' 는 그림 없음. 전진폭 8.
//   타일맵       setMap 은 애셋을 복사하고 층마다 머티리얼(가짜 create 로 셈)과 청크 항목을 만듭니다. refresh 는 층 우선순위를 항목에 옮깁니다.

#include "fake_draw2d.h"

#include "../../../src/core/yr_ktx2.h"
#include "../../../src/font/yr_font.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        Array<FakeDraw2DRecord*> g_records;

        FakeDraw2DRecord& recordOf(const void* owner) {
            for (FakeDraw2DRecord* r : g_records) {
                if (r->owner == owner) { return *r; }
            }
            FakeDraw2DRecord* r = new FakeDraw2DRecord();
            r->owner = owner;
            g_records.pushBack(r);
            return *r;
        }

        struct FakeTexture : detail::GfxObject {
            uint32_t w = 0, h = 0;
        };
    }

    const FakeDraw2DRecord* fakeDraw2D(const void* owner) {
        for (FakeDraw2DRecord* r : g_records) {
            if (r->owner == owner) { return r; }
        }
        return nullptr;
    }

    FakeDraw2DRecord& fakeDraw2DWrite(const void* owner) { return recordOf(owner); }

    void TileMapRenderer::setScissorRect(int32_t x, int32_t y, uint32_t width, uint32_t height) noexcept {
        FakeDraw2DRecord& r = recordOf(this);
        r.scissorOn = true;
        r.scissor[0] = x; r.scissor[1] = y; r.scissor[2] = int32_t(width); r.scissor[3] = int32_t(height);
    }
    void TileMapRenderer::clearScissorRect() noexcept { recordOf(this).scissorOn = false; }

    void fakeDraw2DReset() {
        for (FakeDraw2DRecord* r : g_records) { delete r; }
        g_records.clear();
    }

    // ---- 묶음·렌더러

    bool SpriteBatch::update(const Sprite* sprites, uint32_t count) {
        FakeDraw2DRecord& r = recordOf(this);
        ++r.updates;
        r.count = count;
        if (count) { r.sprite = sprites[0]; }
        instanceCount = count;
        return true;
    }
    void SpriteBatch::apply(RenderItem2DBase*) const {}

    bool NineSliceRenderer::setSlices(const NineSlice* s, uint32_t count) {
        FakeDraw2DRecord& r = recordOf(this);
        ++r.updates;
        r.count = count;
        if (count) { r.slice = s[0]; }
        return true;
    }

    // 모양 만들기 둘(PhysicsWorld2D 디버그 그리기가 씀, test_physics2d). 진짜는 GPU 머티리얼과 같은 yr_shape2d.cpp 에 있어 같은 식을 옮김.
    SdfShape SdfShape::circle(const vec2& center, float radius, uint32_t fill) {
        SdfShape s;
        s.center = center;
        s.halfSize = vec2(radius, radius);
        s.cornerRadius = radius;
        s.fillColor = fill;
        return s;
    }

    SdfShape SdfShape::capsule(const vec2& a, const vec2& b, float radius, uint32_t fill) {
        SdfShape s;
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        s.center = vec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        s.halfSize = vec2(len * 0.5f + radius, radius);
        s.angle = len > 0.0f ? std::atan2(dy, dx) : 0.0f;
        s.cornerRadius = radius;
        s.fillColor = fill;
        return s;
    }

    bool ShapeRenderer::setShapes(const SdfShape* s, uint32_t count) {
        FakeDraw2DRecord& r = recordOf(this);
        ++r.updates;
        r.count = count;
        if (count) { r.shape = s[0]; }
        return true;
    }

    bool PolylineRenderer::setLines(const Polyline* l, uint32_t count) {
        FakeDraw2DRecord& r = recordOf(this);
        ++r.updates;
        r.count = count;
        if (count) {
            r.line = l[0];
            r.line.points = nullptr;
            r.points.clear();
            for (uint32_t i = 0; i < l[0].count; ++i) { r.points.pushBack(l[0].points[i]); }
        }
        return true;
    }

    bool PolygonRenderer::setPolygons(const Polygon* p, uint32_t count) {
        FakeDraw2DRecord& r = recordOf(this);
        ++r.updates;
        r.count = count;
        if (count) {
            r.color = p[0].color;
            r.points.clear();
            for (uint32_t i = 0; i < p[0].count; ++i) { r.points.pushBack(p[0].points[i]); }
        }
        return true;
    }

    bool ShapeMaterial::setGradient(const Gradient2D* g) {
        FakeDraw2DRecord& r = recordOf(this);
        r.gradientOn = g != nullptr;
        if (g) { r.gradient = *g; }
        return true;
    }
    bool PolylineMaterial::setGradient(const Gradient2D* g) {
        FakeDraw2DRecord& r = recordOf(this);
        r.gradientOn = g != nullptr;
        if (g) { r.gradient = *g; }
        return true;
    }
    bool PolygonMaterial::setGradient(const Gradient2D* g) {
        FakeDraw2DRecord& r = recordOf(this);
        r.gradientOn = g != nullptr;
        if (g) { r.gradient = *g; }
        return true;
    }

    bool GlyphRun::update(const TextLayout& layout, uint16_t font, uint16_t page, const uint32_t*, uint32_t color) {
        FakeDraw2DRecord& r = recordOf(this);
        ++r.updates;
        r.count = 0;
        for (const GlyphQuad& q : layout.quads()) { r.count += q.font == font && q.page == page ? 1u : 0u; }
        r.page = page;
        r.color = color;
        instanceCount = r.count;
        return true;
    }
    void GlyphRun::apply(RenderItem2DBase*) const {}

    // ---- 타일맵 렌더러

    bool TileMapRenderer::setMap(AssetRef<TileMap> a, const SpritePipeline& pipeline, SpriteMode mode, const Sampler*) {
        if (!a.get()) { return false; }
        itemArray = UniquePtr<RenderItem2D<>[]>();
        materials = UniquePtr<TileMaterial[]>();
        map.copyFrom(*a.get());
        asset = static_cast<AssetRef<TileMap>&&>(a);
        const uint32_t layers = map.layerCount();
        uint32_t total = 0;
        for (uint32_t l = 0; l < layers; ++l) { total += map.layer(l).chunkCount(); }
        materials = UniquePtr<TileMaterial[]>(new TileMaterial[layers ? layers : 1]);
        itemArray = UniquePtr<RenderItem2D<>[]>(new RenderItem2D<>[total ? total : 1]);
        states.clear();
        uint32_t first = 0;
        for (uint32_t l = 0; l < layers; ++l) {
            if (!materials[l].create(pipeline, mode)) { return false; }
            LayerState s{};
            s.firstItem = first;
            states.pushBack(std::move(s));
            for (uint32_t k = 0; k < map.layer(l).chunkCount(); ++k) { itemArray[first + k].setMaterial(&materials[l]); }
            first += map.layer(l).chunkCount();
        }
        totalItems = total;
        built = true;
        return refresh();
    }

    bool TileMapRenderer::refresh() {
        if (!built) { return false; }
        for (uint32_t l = 0; l < map.layerCount(); ++l) {
            for (uint32_t k = 0; k < map.layer(l).chunkCount(); ++k) { itemArray[states[l].firstItem + k].setSortPriority(map.layer(l).getSortPriority()); }
        }
        return true;
    }

    bool TileMapRenderer::tick(uint64_t) {
        ++recordOf(this).ticks;
        return refresh();
    }

    TileMaterial* TileMapRenderer::material(uint32_t layer) noexcept { return layer < states.size() ? &materials[layer] : nullptr; }

    // ---- 텍스처

    Ktx2File::Result Ktx2File::open(Array<uint8_t>&& bytes, Ktx2File* out) {
        if (bytes.size() >= 3 && std::memcmp(bytes.data(), "bad", 3) == 0) { return Result::BAD_MAGIC; }
        String text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        char* end = nullptr;
        const unsigned long w = std::strtoul(text.cStr(), &end, 10);
        const unsigned long h = std::strtoul(end, nullptr, 10);
        out->width_ = uint32_t(w);
        out->height_ = uint32_t(h);
        return Result::OK;
    }

    // 핸들은 Graphics 만 만들 수 있어 가짜 createTexture 를 거칩니다(크기만 듦).
    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        FakeTexture* t = new FakeTexture();
        t->w = o.width;
        t->h = o.height;
        return Texture(t);
    }

    Ktx2File::Result Ktx2File::createTexture(Texture* out, const TextureFormat*, uint32_t) const {
        TextureCreationOptions o;
        o.width = width_;
        o.height = height_;
        *out = Graphics::createTexture(o);
        return Result::OK;
    }

    uint32_t Texture::width() const { return get() ? static_cast<const FakeTexture*>(get())->w : 0; }
    uint32_t Texture::height() const { return get() ? static_cast<const FakeTexture*>(get())->h : 0; }

    // ---- 글꼴

    Font::Result Font::create(const FontCreationOptions& o, Font* out) {
        if (o.size >= 3 && std::memcmp(o.data, "bad", 3) == 0) { return Result::CORRUPT; }
        Font f;
        f.unitsPerEm_ = 16;
        f.ascent_ = 12;
        f.descent_ = -4;
        f.lineGap_ = 0;
        FontStrike s{};
        s.mode = FontStrikeMode::BITMAP;
        s.emPixels = 16.0f;
        s.firstPage = 0;
        s.pageCount = 2;
        f.strikes_.pushBack(s);
        // 글리프 0 없음, 1 'A', 2 'B', 3 ' '
        for (int i = 0; i < 4; ++i) { f.glyphs_.pushBack(FontGlyph{ 8, 0, 0, 0 }); }
        const FontGlyphRect none{ FONT_NO_PAGE, 0, 0, 0, 0, 0, 0, 0 };
        f.rects_.pushBack(none);
        f.rects_.pushBack(FontGlyphRect{ 0, 0, 0, 8, 12, 0, -12, 0 });
        f.rects_.pushBack(FontGlyphRect{ 1, 0, 0, 8, 12, 0, -12, 0 });
        f.rects_.pushBack(none);
        f.codepoints_.pushBack(FontCodepoint{ 32, 3 });
        f.codepoints_.pushBack(FontCodepoint{ 65, 1 });
        f.codepoints_.pushBack(FontCodepoint{ 66, 2 });
        for (int p = 0; p < 2; ++p) {
            TextureCreationOptions to;
            to.width = to.height = 64;
            f.pages_.pushBack(Graphics::createTexture(to));
            f.pageFormats_.pushBack(TextureFormat::R8_UNORM);
            f.pageWidths_.pushBack(64);
            f.pageHeights_.pushBack(64);
        }
        *out = std::move(f);
        return Result::OK;
    }

    uint32_t Font::glyphIndex(uint32_t codepoint) const {
        for (const FontCodepoint& c : codepoints_) {
            if (c.codepoint == codepoint) { return c.glyph; }
        }
        return FONT_NO_GLYPH;
    }
    const FontGlyph& Font::glyph(uint32_t g) const {
        static const FontGlyph none{};
        return g < glyphs_.size() ? glyphs_[g] : none;
    }
    int32_t Font::kerning(uint32_t, uint32_t) const { return 0; }
    uint32_t Font::verticalSubstitute(uint32_t g) const { return g; }
    uint32_t Font::findStrike(FontStrikeMode mode, float emPixels) const {
        for (uint32_t s = 0; s < strikes_.size(); ++s) {
            if (strikes_[s].mode == mode && (mode == FontStrikeMode::SDF || strikes_[s].emPixels == emPixels)) { return s; }
        }
        return FONT_NO_STRIKE;
    }
    const FontStrike& Font::strike(uint32_t s) const {
        static const FontStrike none{};
        return s < strikes_.size() ? strikes_[s] : none;
    }
    const FontGlyphRect& Font::glyphRect(uint32_t s, uint32_t g) const {
        static const FontGlyphRect none{ FONT_NO_PAGE, 0, 0, 0, 0, 0, 0, 0 };
        return s < strikes_.size() && g < glyphs_.size() ? rects_[size_t(s) * glyphs_.size() + g] : none;
    }
    const Texture& Font::page(uint32_t p) const {
        static const Texture none;
        return p < pages_.size() ? pages_[p] : none;
    }
    TextureFormat Font::pageFormat(uint32_t p) const { return p < pageFormats_.size() ? pageFormats_[p] : TextureFormat::NONE; }
    uint32_t Font::pageWidth(uint32_t p) const { return p < pageWidths_.size() ? pageWidths_[p] : 0; }
    uint32_t Font::pageHeight(uint32_t p) const { return p < pageHeights_.size() ? pageHeights_[p] : 0; }
}
