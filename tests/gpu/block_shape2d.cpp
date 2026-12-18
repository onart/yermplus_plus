// shape2d 블록(spec-31 OS1a): 2D 빌트인 SDF 도형(ShapeMaterial·ShapeBatch·ShapeRenderer)을 View2D·Scene2D 로 그리고 CPU 기준과 비교합니다.
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255, 스프라이트와 같은 종류 SpritePipeline::pass()):
//   P  우선순위 −1, 스프라이트 SOLID 빨강: A 의 사각형·둥근 사각형 밑에 깔림(도형과 스프라이트가 한 종류에서 우선순위로 섞임).
//   A  우선순위 0, 아래층 ShapeBatch 하나에 종류를 섞음: 사각형, 둥근 사각형 + 테두리, 반투명 원 + 테두리, 타원, 캡슐(기울임),
//      테두리만 있는 원, 타원 + 두꺼운 테두리, 돌린 반투명 둥근 사각형 위에 나중에 넣은 원(묶음 안 순서 = 넣은 순서).
//   B  우선순위 1, 윗단 ShapeRenderer(엔티티 컴포넌트 Manager<…, NEVER, 0, Reap::MarkOnly>): 항목 Transform 이 (470, 250) 에
//      0.3 라디안 돌리고 2 배 키움(테두리도 2 배), 머티리얼 색 (1, 0.5, 1, 1).
//   Q  우선순위 2, 스프라이트 BLENDED 흰색 알파 0.5: A 의 둥근 사각형 위에 덮임.
//   R  ShapeRenderer 를 붙였다가 removeComponent 로 뗌: 뗄 때 소멸해 씬에서 빠져야 함(그 자리는 지움 색).
// 장면은 장 파일 stages/shape2d.yrstage(spec-53 J2D-6 — 도형·스프라이트마다 노드, A 의 "묶음 안 순서"는 같은 우선순위 항목의 y 정렬이
// 맡음, B 는 부모 Transform 아래 두 자식)가 놓고, R(컴포넌트 붙였다 떼기)과 묶음 API 검사는 블록 코드에 남습니다.
// 검사: 모든 픽셀을 CPU 로 칠한 값(셰이더와 같은 식 — 픽셀 폭도 같은 해석식)과 비교합니다. 덮임이 0·1 로 정해진 픽셀(모든 도형 경계에서
// 1.5 픽셀 밖)은 성분 차 TOLERANCE(1), AA 띠 안 픽셀은 AA_TOLERANCE(따로 세어 띠의 최대 차를 보임). 스프라이트 가장자리 0.02 안은 뺍니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_generic_update.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/scene/yr_material2d_asset.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stages_yrpack.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        using ShapeRenderers = Manager<ShapeRenderer, NEVER, 0, Reap::MarkOnly>;

        class Shape2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 1;
            static constexpr int AA_TOLERANCE = 1;
            static constexpr float B_ANGLE = 0.3f;
            static constexpr float B_SCALE = 2.0f;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Shape2DBlock() override {
                if (target) { view.removeTarget(target); }
                entityR.destroy();
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[shape2d] pipeline\n"); return false; }
                // CPU 기준(장 파일과 같은 값).
                // A: 아래층(장에서는 노드마다 항목 — 같은 우선순위라 y 정렬, 겹치는 돌린 둥근 사각형·원은 원이 아래라 나중).
                shapesA.pushBack(SdfShape::rect(vec2(60, 40), vec2(40, 15), 0xFF00C000u));
                SdfShape s = SdfShape::roundRect(vec2(160, 40), vec2(40, 25), 10, 0xFFC04000u);
                s.strokeWidth = 4; s.strokeColor = 0xFFFFFFFFu;
                shapesA.pushBack(s);
                s = SdfShape::circle(vec2(260, 40), 24, 0x8000FFFFu);
                s.strokeWidth = 3; s.strokeColor = 0xFF000000u;
                shapesA.pushBack(s);
                shapesA.pushBack(SdfShape::ellipse(vec2(360, 40), vec2(40, 18), 0xFFFF00FFu));
                shapesA.pushBack(SdfShape::capsule(vec2(420, 20), vec2(500, 70), 8, 0xFFFFFF00u));
                s = SdfShape::circle(vec2(570, 45), 30, 0x00000000u);
                s.strokeWidth = 2; s.strokeColor = 0xFFFFFFFFu;
                shapesA.pushBack(s);
                s = SdfShape::ellipse(vec2(100, 140), vec2(60, 28), 0xFF2080FFu);
                s.strokeWidth = 6; s.strokeColor = 0xFF402010u;
                shapesA.pushBack(s);
                s = SdfShape::roundRect(vec2(240, 140), vec2(55, 22), 6, 0xA04080FFu);
                s.angle = 0.4f;
                shapesA.pushBack(s);
                shapesA.pushBack(SdfShape::circle(vec2(275, 150), 18, 0xFF0000E0u));
                // P·Q: 스프라이트.
                spriteP = Rect{ vec2(30, 10), vec2(150, 60) };
                spriteQ = Rect{ vec2(150, 30), vec2(40, 50) };
                // B: 부모 Transform (470, 250)·0.3·2 아래 둘.
                s = SdfShape::roundRect(vec2(0, 0), vec2(30, 15), 5, 0xFF80FF40u);
                s.strokeWidth = 2; s.strokeColor = 0xFFFFFFFFu;
                shapesB.pushBack(s);
                shapesB.pushBack(SdfShape::capsule(vec2(-30, 30), vec2(30, 30), 4, 0xFFFFFFFFu));

                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[shape2d] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                if (!context.registerParts(registry)) { YR_LOG("[shape2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/shape2d.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[shape2d] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                // 장의 도형 노드는 저마다 한 개짜리 묶음.
                bool same = true;
                for (uint32_t i = 0; i < shapesA.size(); ++i) {
                    const char key[3] = { 'a', char('0' + i), 0 };
                    const auto x = stage.find(StageKey(key)).getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>();
                    if (!x || !x->renderer || x->renderer->batch().count() != 1) { std::printf("[shape2d] stage shape a%u\n", i); same = false; }
                }
                if (!matR.create(pipe)) { std::printf("[shape2d] material R\n"); return false; }

                // R: 붙였다가 뗌.
                ShapeRenderer* r = entityR.addComponent<ShapeRenderers>().operator->();
                const SdfShape gone = SdfShape::rect(vec2(100, 300), vec2(40, 30), 0xFFFFFFFFu);
                bool ok = r && r->setShapes(&gone, 1);
                if (ok) { r->item.setMaterial(&matR); ok = scene.add(&r->item); }
                if (!ok) { std::printf("[shape2d] component R\n"); return false; }

                entityR.removeComponent<ShapeRenderers>();
                const bool removed = !entityR.getComponent<ShapeRenderers>();
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[shape2d] view\n"); return false; }
                std::printf("[shape2d] stage shapes same %d, component R removed %d\n", int(same), int(removed));
                return same && removed && checkBatch();
            }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[shape2d] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                const float bc = std::cos(B_ANGLE), bs = std::sin(B_ANGLE);
                int checked = 0, banded = 0, skipped = 0, over = 0, maxDiff = 0, maxBand = 0, wx = -1, wy = -1, covered = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        float c[4] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f, 1.0f };   // 미리 곱한 꼴(알파 1)
                        bool skip = false, band = false, any = false;
                        const float x = float(px) + 0.5f, y = float(py) + 0.5f;
                        // P(스프라이트 SOLID).
                        if (sprite(spriteP, x, y, skip)) { c[0] = 1; c[1] = 0; c[2] = 0; c[3] = 1; any = true; }
                        // A(항목 Transform 없음).
                        for (const SdfShape& s : shapesA) { any |= shade(s, x, y, 1, 0, 0, 1, vec4(1, 1, 1, 1), c, band); }
                        // B(이동·회전·확대의 역).
                        const float dx = x - 470.0f, dy = y - 250.0f;
                        const float lx = (bc * dx + bs * dy) / B_SCALE, ly = (-bs * dx + bc * dy) / B_SCALE;
                        for (const SdfShape& s : shapesB) { any |= shade(s, lx, ly, B_SCALE * bc, B_SCALE * bs, -B_SCALE * bs, B_SCALE * bc, vec4(1, 0.5f, 1, 1), c, band); }
                        // Q(스프라이트 BLENDED 흰색 알파 0.5).
                        if (sprite(spriteQ, x, y, skip)) {
                            for (int k = 0; k < 3; ++k) { c[k] = 0.5f + c[k] * 0.5f; }
                            c[3] = 0.5f + c[3] * 0.5f;
                            any = true;
                        }
                        if (skip) { ++skipped; continue; }
                        if (any) { ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(c[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (band) { ++banded; maxBand = yr::max(maxBand, diff); }
                        if (diff > (band ? AA_TOLERANCE : TOLERANCE)) {
                            if (over < 8) { std::printf("[shape2d] (%u,%u)%s got %u %u %u %u, want %ld %ld %ld %ld\n", px, py, band ? " band" : "", q[0], q[1], q[2], q[3],
                                                        std::lround(c[0] * 255), std::lround(c[1] * 255), std::lround(c[2] * 255), std::lround(c[3] * 255)); }
                            ++over;
                        }
                        if (!band && diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[shape2d] %ux%u: checked %d (covered %d, AA band %d), skipped %d, over: %d, max %d at (%d,%d), band max %d\n",
                            W, H, checked, covered, banded, skipped, over, maxDiff, wx, wy, maxBand);
                return covered > 0 && banded > 0 && over == 0;
            }

        private:
            struct Rect { vec2 pos; vec2 size; };

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            ShapeMaterial matR;
            Array<SdfShape> shapesA, shapesB;
            Rect spriteP, spriteQ;
            Entity entityR;
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;

            /// 스프라이트 안인가(가장자리 0.02 안이면 skip).
            static bool sprite(const Rect& r, float x, float y, bool& skip) {
                const float cx = (x - r.pos.x) / r.size.x, cy = (y - r.pos.y) / r.size.y;
                const float ex = yr::min(std::abs(cx), std::abs(cx - 1.0f)) * r.size.x, ey = yr::min(std::abs(cy), std::abs(cy - 1.0f)) * r.size.y;
                if ((ex < 0.02f && cy > -0.01f && cy < 1.01f) || (ey < 0.02f && cx > -0.01f && cx < 1.01f)) { skip = true; }
                return cx >= 0 && cx < 1 && cy >= 0 && cy < 1;
            }

            /// 모양 틀 점 (u, v) 의 거리와 기울기 방향 n(셰이더 sdf_shape.frag 와 같은 식).
            static float distance(const SdfShape& s, float u, float v, float& nx, float& ny) {
                const float hx = s.halfSize.x, hy = s.halfSize.y;
                if (s.kind == SdfShapeKind::ELLIPSE) {
                    const float sx = yr::max(hx, 1e-6f), sy = yr::max(hy, 1e-6f);
                    const float ux = u / sx, uy = v / sy, lu = std::sqrt(ux * ux + uy * uy);
                    const float gx = ux / (sx * yr::max(lu, 1e-6f)), gy = uy / (sy * yr::max(lu, 1e-6f));
                    const float lg = std::sqrt(gx * gx + gy * gy);
                    if (lu <= 1e-6f) { nx = 1; ny = 0; return -yr::min(sx, sy); }   // 가운데: 방향 없음, 깊이 안쪽
                    nx = gx / lg; ny = gy / lg;
                    return (lu - 1.0f) / lg;
                }
                const float r = yr::max(0.0f, yr::min(s.cornerRadius, yr::min(hx, hy)));
                const float qx = std::abs(u) - (hx - r), qy = std::abs(v) - (hy - r);
                const float ox = yr::max(qx, 0.0f), oy = yr::max(qy, 0.0f), lo = std::sqrt(ox * ox + oy * oy);
                if (lo > 0.0f) { nx = ox / lo; ny = oy / lo; }
                else if (qx > qy) { nx = 1; ny = 0; }
                else { nx = 0; ny = 1; }
                if (u < 0) { nx = -nx; }
                if (v < 0) { ny = -ny; }
                return lo + yr::min(yr::max(qx, qy), 0.0f) - r;
            }

            /// 항목 지역 점 (lx, ly) 에 도형 s 를 덮어 칠합니다(c 는 미리 곱한 꼴). (m00, m10, m01, m11) = 항목 지역 → 화면 픽셀 선형 사상(열 우선).
            /// 덮였으면 true, 경계에서 1.5 픽셀 안이면 band.
            static bool shade(const SdfShape& s, float lx, float ly, float m00, float m10, float m01, float m11, const vec4& m, float* c, bool& band) {
                const float ca = std::cos(s.angle), sa = std::sin(s.angle);
                const float dx = lx - s.center.x, dy = ly - s.center.y;
                const float u = ca * dx + sa * dy, v = -sa * dx + ca * dy;
                float nx, ny;
                const float d = distance(s, u, v, nx, ny);
                // 모양 틀 축 ax = (ca, sa), ay = (−sa, ca) 이 화면에서 되는 a·b, 픽셀 기울기 = L^-T n(셰이더와 같음).
                const float axx = m00 * ca + m01 * sa, axy = m10 * ca + m11 * sa;
                const float bxx = -m00 * sa + m01 * ca, bxy = -m10 * sa + m11 * ca;
                const float det = axx * bxy - bxx * axy, inv = std::abs(det) > 1e-12f ? 1.0f / det : 0.0f;
                const float gx = (bxy * nx - axy * ny) * inv, gy = (-bxx * nx + axx * ny) * inv;
                const float w = yr::max(std::sqrt(gx * gx + gy * gy), 1e-6f);
                const float sw = yr::max(s.strokeWidth, 0.0f);
                if (std::abs(d) < 1.5f * w || (sw > 0.0f && std::abs(d + sw) < 1.5f * w)) { band = true; }
                const float outer = yr::clamp(0.5f - d / w, 0.0f, 1.0f);
                const float inner = sw > 0.0f ? yr::clamp(0.5f - (d + sw) / w, 0.0f, 1.0f) : outer;
                if (outer <= 0.0f) { return false; }
                const uint32_t fc = s.fillColor, sc = s.strokeColor;
                const float mm[4] = { m.x, m.y, m.z, m.w };
                float f[4], k4[4];
                for (int k = 0; k < 4; ++k) {
                    f[k] = float((fc >> (8 * k)) & 255u) / 255.0f * mm[k];
                    k4[k] = float((sc >> (8 * k)) & 255u) / 255.0f * mm[k];
                }
                const float fa = f[3] * inner, sa2 = k4[3] * (outer - inner);
                const float a = fa + sa2;
                for (int k = 0; k < 3; ++k) { c[k] = f[k] * fa + k4[k] * sa2 + c[k] * (1.0f - a); }
                c[3] = a + c[3] * (1.0f - a);
                return true;
            }

            /// 묶음의 용량·경계·거절과 도우미(캡슐·원)의 꼴.
            static bool checkBatch() {
                ShapeBatch b;
                SdfShape s[3] = { SdfShape::rect(vec2(10, 20), vec2(4, 6), 0xFFFFFFFFu),
                                  SdfShape::capsule(vec2(0, 0), vec2(0, 10), 2, 0xFFFFFFFFu),   // 세로: 가운데 (0, 5), 반 크기 (7, 2), 90°
                                  SdfShape::ellipse(vec2(-5, -5), vec2(3, 1), 0xFFFFFFFFu) };
                s[2].angle = 1.5707963f;   // 돌린 타원: 경계 (−6..−4, −8..−2)
                const SdfShape& cap = s[1];
                const bool capsuleOk = std::abs(cap.center.y - 5) < 1e-5f && std::abs(cap.halfSize.x - 7) < 1e-5f && std::abs(cap.halfSize.y - 2) < 1e-5f
                    && std::abs(cap.cornerRadius - 2) < 1e-5f && std::abs(cap.angle - 1.5707963f) < 1e-5f;
                const SdfShape circ = SdfShape::circle(vec2(1, 2), 3, 0xFFFFFFFFu);
                const bool circleOk = circ.kind == SdfShapeKind::ROUND_RECT && circ.halfSize.x == 3 && circ.halfSize.y == 3 && circ.cornerRadius == 3;
                bool ok = b.update(s, 3) && b.count() == 3 && b.capacity() == 3 && b.update(s, 1) && b.capacity() == 3 && b.update(s, 3);
                const AABB2D& a = b.bounds();
                const bool boundsOk = std::abs(a.min.x + 6) < 1e-4f && std::abs(a.min.y + 8) < 1e-4f && std::abs(a.max.x - 14) < 1e-4f && std::abs(a.max.y - 26) < 1e-4f;
#ifdef NDEBUG   // 디버그에서는 거절이 YR_DEBUG_ALERT 로 멈춤
                SdfShape bad = s[0];
                bad.halfSize.x = -1;
                SdfShape nan = s[0];
                nan.strokeWidth = std::nanf("");
                const bool rejects = !b.update(&bad, 1) && !b.update(&nan, 1) && b.count() == 3;
#else
                const bool rejects = true;
#endif
                std::printf("[shape2d] batch ok %d, bounds (%g,%g)-(%g,%g) ok %d, capsule %d, circle %d, rejects %d\n",
                            int(ok), a.min.x, a.min.y, a.max.x, a.max.y, int(boundsOk), int(capsuleOk), int(circleOk), int(rejects));
                return ok && boundsOk && capsuleOk && circleOk && rejects;
            }
        };
    }

    GpuTestBlock* createShape2DBlock() { return new Shape2DBlock(); }
}
