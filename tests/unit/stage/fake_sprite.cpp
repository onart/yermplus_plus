// 시험용 가짜 2D 머티리얼(test_stage_scene2d, spec-53 J2D-1). 2D 머티리얼 소스(yr_sprite.cpp 등)는 구운 셰이더 헤더가 있어야
// 컴파일되므로, 맥락이 부르는 멤버 함수만 여기서 정의합니다(fake_gfx.cpp 와 같은 길). create 는 만든 수를 세고, g_fake2dFail 이면 실패합니다.
// setter 는 값을 받아 들이기만 합니다(머티리얼 안의 값은 보지 않음 — 시험은 짝 캐시·몫만 봄).

#include "../../../src/scene/yr_sprite.h"
#include "../../../src/scene/yr_nine_slice.h"
#include "../../../src/scene/yr_shape2d.h"
#include "../../../src/scene/yr_tile_map.h"
#include "../../../src/font/yr_glyph_run.h"
#include "../../../src/scene/yr_light2d.h"
#include "fake_draw2d.h"

#include <cmath>

namespace yr {
    int g_fake2dCreated = 0;
    bool g_fake2dFail = false;

    namespace {
        /// 진짜와 같은 거절(맞지 않는 마스크·LIT) 뒤 기록.
        bool fakeMask(const void* owner, const Mask2D* m, bool lit) {
            if (m && (!m->isValid() || lit)) { return false; }
            FakeDraw2DRecord& r = fakeDraw2DWrite(owner);
            r.maskOn = m != nullptr;
            if (m) { r.mask = *m; }
            ++r.maskSets;
            return true;
        }
        bool fakeLight(const void* owner, const Texture* n, const Texture* h, const Texture* s) {
            FakeDraw2DRecord& r = fakeDraw2DWrite(owner);
            r.light[0] = n; r.light[1] = h; r.light[2] = s;
            return true;
        }
    }

    bool SpriteMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, mode == SpriteMode::LIT); }
    bool SpriteMaterial::setLightTextures(const Texture* n, const Texture* h, const Texture* s) { return fakeLight(this, n, h, s); }
    bool NineSliceMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, mode == SpriteMode::LIT); }
    bool NineSliceMaterial::setLightTextures(const Texture* n, const Texture* h, const Texture* s) { return fakeLight(this, n, h, s); }
    bool ShapeMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, litOn); }
    bool PolylineMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, litOn); }
    bool PolygonMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, litOn); }
    bool TileMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, mode == SpriteMode::LIT); }
    bool TileMaterial::setLightTextures(const Texture* n, const Texture* h, const Texture* s) { return fakeLight(this, n, h, s); }
    bool GlyphMaterial::setMask(const Mask2D* m) { return fakeMask(this, m, false); }

    // Lighting2D 는 만들지 않음(ExecGraph) — 장 맥락의 applyTo 가 링크되게 값 검사만(진짜와 같은 거절)
    bool Lighting2D::setAmbient(const vec3& c) {
        if (!(c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f) || !std::isfinite(c.x + c.y + c.z)) { return false; }
        ambient = c;
        return true;
    }
    bool Lighting2D::setShadowMode(Shadow2DMode m) {
        if (uint32_t(m) > uint32_t(Shadow2DMode::HORIZON)) { return false; }
        shadowMode = m;
        return true;
    }

    bool SpriteMaterial::create(const SpritePipeline&, SpriteMode m) { if (g_fake2dFail) { return false; } mode = m; ++g_fake2dCreated; return true; }
    bool SpriteMaterial::setColor(const vec4& c) { block.color = c; return true; }
    bool SpriteMaterial::setTexture(const Texture*, const Sampler*) { return true; }
    bool SpriteMaterial::setHeight(float, float) { return true; }
    bool SpriteMaterial::setSpecular(float, float) { return true; }

    bool NineSliceMaterial::create(const SpritePipeline&, SpriteMode m) { if (g_fake2dFail) { return false; } mode = m; ++g_fake2dCreated; return true; }
    bool NineSliceMaterial::setColor(const vec4&) { return true; }
    bool NineSliceMaterial::setTexture(const Texture*, const Sampler*) { return true; }
    bool NineSliceMaterial::setHeight(float, float) { return true; }
    bool NineSliceMaterial::setSpecular(float, float) { return true; }

    bool ShapeMaterial::create(const SpritePipeline&) { if (g_fake2dFail) { return false; } ++g_fake2dCreated; return true; }
    bool ShapeMaterial::setColor(const vec4&) { return true; }
    bool ShapeMaterial::setLit(bool on) { litOn = on; return true; }
    bool ShapeMaterial::setHeight(float) { return true; }
    bool ShapeMaterial::setSpecular(float, float) { return true; }

    bool PolylineMaterial::create(const SpritePipeline&) { if (g_fake2dFail) { return false; } ++g_fake2dCreated; return true; }
    bool PolylineMaterial::setColor(const vec4&) { return true; }
    bool PolylineMaterial::setLit(bool) { return true; }
    bool PolylineMaterial::setHeight(float) { return true; }
    bool PolylineMaterial::setSpecular(float, float) { return true; }

    bool PolygonMaterial::create(const SpritePipeline&) { if (g_fake2dFail) { return false; } ++g_fake2dCreated; return true; }
    bool PolygonMaterial::setColor(const vec4&) { return true; }
    bool PolygonMaterial::setLit(bool) { return true; }
    bool PolygonMaterial::setHeight(float) { return true; }
    bool PolygonMaterial::setSpecular(float, float) { return true; }

    bool TileMaterial::create(const SpritePipeline&, SpriteMode m) { if (g_fake2dFail) { return false; } mode = m; ++g_fake2dCreated; return true; }
    bool TileMaterial::setColor(const vec4& c) { data.color = c; return true; }
    bool TileMaterial::setTexture(const Texture*, const Sampler*) { return true; }
    bool TileMaterial::setHeight(float, float) { return true; }
    bool TileMaterial::setSpecular(float, float) { return true; }

    bool GlyphMaterial::create(const SpritePipeline&, const Font&, uint32_t) { if (g_fake2dFail) { return false; } ++g_fake2dCreated; return true; }
    bool GlyphMaterial::setColor(const vec4&) { return true; }
    bool GlyphMaterial::setSnap(bool on) { snap = on; return true; }
}
