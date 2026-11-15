// sprite 블록(spec-10 H5): 2D 빌트인 스프라이트(SpritePipeline·SpriteMaterial·SpriteBatch)를 View2D·Scene2D 로 그리고 CPU 기준과 비교합니다.
// 장면(카메라 (4, 2), 지움 (32, 64, 96, 255)/255):
//   D  우선순위 −1, SOLID, 흰 텍스처 × 빨강: A 의 첫 스프라이트 밑에 깔려 가장자리만 보임(층 순서).
//   A  우선순위 0, SOLID, 8×8 텍스처(NEAREST): 그대로 64×64, 90° 돌림, 기준점 가운데 + uv 일부 + 알파 128 색(SOLID 는 섞지 않음), 너비 음수(뒤집음).
//   B  우선순위 1, BLENDED, 같은 텍스처, 알파 128 스프라이트가 A 와 배경에 겹침.
//   C  우선순위 2, BLENDED, 흰 텍스처 × (0.2, 0.8, 0.4, 0.75): 항목 Transform 이 (420.25, 60.75) 에 30° 돌림.
//   E  우선순위 3, 빈 묶음(그리지 않음, 알림 없음).
// 검사: 모든 픽셀을 CPU 로 칠한 값과 성분 차 TOLERANCE(1) 이하. 사각형 가장자리·텍셀 경계에서 0.02 안인 픽셀은 뺍니다(돌린 것의 부동소수 차).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_sprite.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        class SpriteBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 1;
            static constexpr uint32_t TEX = 8;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~SpriteBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[sprite] pipeline\n"); return false; }
                for (uint32_t y = 0; y < TEX; ++y) {
                    for (uint32_t x = 0; x < TEX; ++x) {
                        uint8_t* t = texels + (y * TEX + x) * 4;
                        t[0] = uint8_t(x * 32 + 16); t[1] = uint8_t(y * 32 + 16); t[2] = uint8_t((x * 5 + y * 3) * 9 & 255); t[3] = 255;
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM; to.width = TEX; to.height = TEX; to.data = texels;
                tex = Graphics::createTexture(to);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!tex || !nearest) { std::printf("[sprite] texture\n"); return false; }

                bool ok = matSolid.create(pipe, SpriteMode::SOLID) && matSolid.setTexture(&tex, &nearest);
                ok = ok && matBlend.create(pipe, SpriteMode::BLENDED) && matBlend.setTexture(&tex, &nearest);
                ok = ok && matRed.create(pipe, SpriteMode::SOLID) && matRed.setColor(vec4(1, 0, 0, 1));
                ok = ok && matWhite.create(pipe, SpriteMode::BLENDED) && matWhite.setColor(vec4(0.2f, 0.8f, 0.4f, 0.75f));
                if (!ok) { std::printf("[sprite] materials\n"); return false; }

                // D
                spritesD.pushBack(make(vec2(6, 6), vec2(80, 80), vec2(0, 0), 0.0f, vec4(0, 0, 1, 1), 0xFFFFFFFFu));
                // A
                spritesA.pushBack(make(vec2(10, 10), vec2(64, 64), vec2(0, 0), 0.0f, vec4(0, 0, 1, 1), 0xFFFFFFFFu));
                spritesA.pushBack(make(vec2(200, 10), vec2(32, 32), vec2(0, 0), 1.5707963f, vec4(0, 0, 1, 1), 0xFFFFFFFFu));
                spritesA.pushBack(make(vec2(260, 40), vec2(48, 32), vec2(0.5f, 0.5f), 0.0f, vec4(0.25f, 0.25f, 0.75f, 0.75f), 0x804080C0u));   // 알파 128: SOLID 는 섞지 않고 그대로 씀
                spritesA.pushBack(make(vec2(340, 10), vec2(-32, 32), vec2(0, 0), 0.0f, vec4(0, 0, 1, 1), 0xFFFFFFFFu));
                // B
                spritesB.pushBack(make(vec2(40, 40), vec2(64, 64), vec2(0, 0), 0.0f, vec4(0, 0, 1, 1), 0x80FFFFFFu));
                // C
                spritesC.pushBack(make(vec2(0, 0), vec2(100, 50), vec2(0.5f, 0.5f), 0.0f, vec4(0, 0, 1, 1), 0xFFFFFFFFu));
                cT.setLocalPosition(vec2(420.25f, 60.75f));
                cT.setLocalRotation(complex(std::cos(0.5235988f), std::sin(0.5235988f)));

                ok = batchD.update(spritesD.data(), uint32_t(spritesD.size())) && batchA.update(spritesA.data(), uint32_t(spritesA.size()))
                    && batchB.update(spritesB.data(), uint32_t(spritesB.size())) && batchC.update(spritesC.data(), uint32_t(spritesC.size()))
                    && batchE.update(nullptr, 0);
                if (!ok) { std::printf("[sprite] batches\n"); return false; }
                place(itemD, batchD, matRed, -1);
                place(itemA, batchA, matSolid, 0);
                place(itemB, batchB, matBlend, 1);
                place(itemC, batchC, matWhite, 2);
                itemC.source.attachTo(&cT);
                itemE.setLocalAABB(AABB2D(vec2(0, 0), vec2(1, 1)));   // 빈 묶음은 경계를 주지 않음
                place(itemE, batchE, matWhite, 3);
                for (RenderItem2D<>* it : { &itemD, &itemA, &itemB, &itemC, &itemE }) {
                    if (!scene.add(it)) { std::printf("[sprite] scene add\n"); return false; }
                }
                camT.setLocalPosition(vec2(4, 2));
                view.camera.attachTo(&camT);
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[sprite] view\n"); return false; }
                std::printf("[sprite] batch counts %u %u %u %u %u, capacity E %u\n", batchD.count(), batchA.count(), batchB.count(), batchC.count(), batchE.count(), batchE.capacity());
                return checkCapacity();
            }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[sprite] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                struct Layer { const Array<Sprite>* sprites; const SpriteMaterial* mat; bool textured; const Transform2D<>* t; };
                const Layer layers[4] = { { &spritesD, &matRed, false, nullptr }, { &spritesA, &matSolid, true, nullptr },
                                          { &spritesB, &matBlend, true, nullptr }, { &spritesC, &matWhite, false, &cT } };
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, covered = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        float c[4] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f, 1.0f };
                        bool skip = false, any = false;
                        const float wxp = float(px) + 0.5f + 4.0f, wyp = float(py) + 0.5f + 2.0f;   // 카메라 (4, 2)
                        for (const Layer& L : layers) {
                            float lx = wxp, ly = wyp;
                            if (L.t) {   // 항목 Transform 의 역(이동 + 회전)
                                const float dx = wxp - 420.25f, dy = wyp - 60.75f, ca = std::cos(0.5235988f), sa = std::sin(0.5235988f);
                                lx = ca * dx + sa * dy; ly = -sa * dx + ca * dy;
                            }
                            for (const Sprite& s : *L.sprites) {
                                const float ca = std::cos(s.angle), sa = std::sin(s.angle);
                                const float dx = lx - s.position.x, dy = ly - s.position.y;
                                const float rx = ca * dx + sa * dy, ry = -sa * dx + ca * dy;
                                const float cx = rx / s.size.x + s.pivot.x, cy = ry / s.size.y + s.pivot.y;
                                const float ex = yr::min(std::abs(cx), std::abs(cx - 1.0f)) * std::abs(s.size.x);
                                const float ey = yr::min(std::abs(cy), std::abs(cy - 1.0f)) * std::abs(s.size.y);
                                const bool inside = cx >= 0 && cx < 1 && cy >= 0 && cy < 1;
                                if ((ex < 0.02f && cy > -0.01f && cy < 1.01f) || (ey < 0.02f && cx > -0.01f && cx < 1.01f)) { skip = true; }
                                if (!inside) { continue; }
                                any = true;
                                float t[4] = { 1, 1, 1, 1 };
                                if (L.textured) {
                                    const float u = (s.uv.x + (s.uv.z - s.uv.x) * cx) * TEX, v = (s.uv.y + (s.uv.w - s.uv.y) * cy) * TEX;
                                    const float fu = u - std::floor(u), fv = v - std::floor(v);
                                    if (yr::min(fu, 1 - fu) < 0.02f || yr::min(fv, 1 - fv) < 0.02f) { skip = true; }
                                    const uint32_t tx = yr::min(uint32_t(u), TEX - 1), ty = yr::min(uint32_t(v), TEX - 1);
                                    for (int k = 0; k < 4; ++k) { t[k] = texels[(ty * TEX + tx) * 4 + k] / 255.0f; }
                                }
                                const vec4& m = L.mat->getColor();
                                const float mc[4] = { m.x, m.y, m.z, m.w };
                                float src[4];
                                for (int k = 0; k < 4; ++k) { src[k] = t[k] * mc[k] * float((s.color >> (8 * k)) & 255u) / 255.0f; }
                                if (L.mat->getMode() == SpriteMode::SOLID) { for (int k = 0; k < 4; ++k) { c[k] = src[k]; } }
                                else {
                                    for (int k = 0; k < 3; ++k) { c[k] = src[k] * src[3] + c[k] * (1 - src[3]); }
                                    c[3] = src[3] + c[3] * (1 - src[3]);
                                }
                            }
                        }
                        if (skip) { ++skipped; continue; }
                        if (any) { ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(c[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 5) { std::printf("[sprite] (%u,%u) got %u %u %u %u\n", px, py, q[0], q[1], q[2], q[3]); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[sprite] %ux%u: checked %d (covered %d), skipped %d, over %d: %d, max %d at (%d,%d)\n", W, H, checked, covered, skipped, TOLERANCE, over, maxDiff, wx, wy);
                return covered > 0 && over == 0;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            SpriteMaterial matSolid, matBlend, matRed, matWhite;
            Texture tex;
            Sampler nearest;
            uint8_t texels[TEX * TEX * 4];
            Array<Sprite> spritesD, spritesA, spritesB, spritesC;
            SpriteBatch batchD, batchA, batchB, batchC, batchE;
            Transform2D<> cT, camT;
            RenderItem2D<> itemD, itemA, itemB, itemC, itemE;
            Scene2D<> scene;
            View2D view;

            /// 용량(3 → 2 같음 → 4 = max(4, 6) 이라 6 → 0 비움·용량 그대로 → 15 = max(15, 12) → reserve 20)과 지역 경계.
            static bool checkCapacity() {
                Array<Sprite> s(15, make(vec2(10, 20), vec2(4, 6), vec2(0, 0), 0.0f, vec4(0, 0, 1, 1), 0xFFFFFFFFu));
                s[1] = make(vec2(30, 0), vec2(-5, 5), vec2(0, 0), 0.0f, vec4(0, 0, 1, 1), 0xFFFFFFFFu);
                s[2] = make(vec2(0, 50), vec2(2, 4), vec2(0.5f, 0.5f), 1.5707963f, vec4(0, 0, 1, 1), 0xFFFFFFFFu);   // 돌려 (−2..2, 49..51)
                SpriteBatch b;
                struct Step { uint32_t n, count, cap; } steps[5] = { { 3, 3, 3 }, { 2, 2, 3 }, { 4, 4, 6 }, { 0, 0, 6 }, { 15, 15, 15 } };
                bool ok = true;
                for (const Step& st : steps) {
                    ok = ok && b.update(s.data(), st.n) && b.count() == st.count && b.capacity() == st.cap;
                    if (!ok) { std::printf("[sprite] capacity step %u: count %u cap %u\n", st.n, b.count(), b.capacity()); return false; }
                }
                ok = b.reserve(20) && b.capacity() == 20 && b.count() == 0 && b.bounds().isEmpty() && b.update(s.data(), 3);
                const AABB2D& a = b.bounds();
                const bool boundsOk = std::abs(a.min.x + 2) < 1e-4f && std::abs(a.min.y) < 1e-4f && std::abs(a.max.x - 30) < 1e-4f && std::abs(a.max.y - 51) < 1e-4f;
#ifdef NDEBUG   // 디버그에서는 거절이 YR_DEBUG_ALERT 로 멈춤
                Sprite bad = s[0];
                bad.position.x = std::nanf("");
                const bool rejects = !b.update(&bad, 1) && b.count() == 3;   // 거절하면 이전 내용 그대로
#else
                const bool rejects = true;
#endif
                std::printf("[sprite] capacity ok %d, bounds (%g,%g)-(%g,%g) ok %d, rejects NaN %d\n", int(ok), a.min.x, a.min.y, a.max.x, a.max.y, int(boundsOk), int(rejects));
                return ok && boundsOk && rejects;
            }

            static Sprite make(const vec2& p, const vec2& size, const vec2& pivot, float angle, const vec4& uv, uint32_t color) {
                Sprite s;
                s.position = p; s.size = size; s.pivot = pivot; s.angle = angle; s.uv = uv; s.color = color;
                return s;
            }
            static void place(RenderItem2D<>& item, const SpriteBatch& batch, SpriteMaterial& mat, int16_t priority) {
                batch.apply(&item);
                item.setMaterial(&mat);
                item.setSortPriority(priority);
            }
        };
    }

    GpuTestBlock* createSpriteBlock() { return new SpriteBlock(); }
}
