// gradient2d 블록(spec-31 OS3a): 도형 셋의 그라디언트 변형(ShapeMaterial·PolygonMaterial·PolylineMaterial::setGradient)을 그리고 CPU 기준
// (Gradient2D::colorAt, 미리 곱한 알파로 지움 색 위에 섞음)과 비교합니다. 항목 Transform 은 항등이라 지역 = 화면 픽셀.
//   A  SDF 사각형 (30, 40)–(250, 100)(가운데 (140, 70)·반 (110, 30)), LINEAR (40, 0)→(240, 0) 멈춤 셋(빨강·초록·파랑), PAD(양 끝 밖도 그림)
//   B  SDF 사각형 가운데 (440, 75)·반 (150, 55)·테두리 4(검정), RADIAL 가운데 (440, 75)·반지름 (60, 30), REFLECT — 테두리는 띠를 타지 않음(검정 그대로)
//   C  다각형 사각 (60, 160)–(300, 330), ANGULAR 가운데 (180, 245)·시작 0.3, 멈춤 넷(빨강 0·빨강 0.5 | 파랑 0.5·투명 파랑 1 — 뚝 끊김·투명)
//   D  폴리라인 (340, 250)–(600, 250) 폭 30·BUTT, LINEAR (360, 0)→(400, 0) REPEAT(40 픽셀 주기), 노랑 → 하늘
//   E  만들기 전에 띠를 주고 만든 뒤 끈 ShapeMaterial(변형을 오가기) — 사각형 (560, 300)–(620, 340) 단색 주황
// 검사: 모양 가장자리에서 2 픽셀 안·띠가 가파른 자리(이웃 반 픽셀 색이 4/255 넘게 다름 — 뚝 끊김·각도 이음·가운데)는 빼고, 성분 차 TOLERANCE.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_shape2d.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>

namespace yr {
    namespace {
        class Gradient2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Gradient2DBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[gradient2d] pipeline\n"); return false; }

                ga.kind = GradientKind::LINEAR;
                ga.a = vec2(40, 0); ga.b = vec2(240, 0);
                ga.stopCount = 3;
                ga.stops[0] = 0.0f; ga.stops[1] = 0.5f; ga.stops[2] = 1.0f;
                ga.colors[0] = 0xFF0000FFu; ga.colors[1] = 0xFF00FF00u; ga.colors[2] = 0xFFFF0000u;
                gb.kind = GradientKind::RADIAL;
                gb.spread = GradientSpread::REFLECT;
                gb.a = vec2(440, 75); gb.b = vec2(60, 30);
                gb.colors[0] = 0xFFFFFFFFu; gb.colors[1] = 0xFF804020u;
                gc.kind = GradientKind::ANGULAR;
                gc.a = vec2(180, 245); gc.b = vec2(0.3f, 0);
                gc.stopCount = 4;
                gc.stops[0] = 0.0f; gc.stops[1] = 0.5f; gc.stops[2] = 0.5f; gc.stops[3] = 1.0f;
                gc.colors[0] = 0xFF2020F0u; gc.colors[1] = 0xFF2020F0u; gc.colors[2] = 0xFFF02020u; gc.colors[3] = 0x00F02020u;
                gd.kind = GradientKind::LINEAR;
                gd.spread = GradientSpread::REPEAT;
                gd.a = vec2(360, 0); gd.b = vec2(400, 0);
                gd.colors[0] = 0xFF00F0F0u; gd.colors[1] = 0xFFF0C000u;

                if (!matE.setGradient(&ga)) { std::printf("[gradient2d] E remember\n"); return false; }   // 만들기 전: 기억
                if (!matA.create(pipe) || !matA.setGradient(&ga) || !matB.create(pipe) || !matB.setGradient(&gb) || !matC.create(pipe) || !matC.setGradient(&gc) ||
                    !matD.create(pipe) || !matD.setGradient(&gd) || !matE.create(pipe) || !matE.setGradient(nullptr)) {
                    std::printf("[gradient2d] materials\n");
                    return false;
                }
                const bool flags = matA.getGradient() && matE.getGradient() == nullptr && matC.getGradient()->stopCount == 4;
                Gradient2D bad = ga;
                bad.stopCount = 0;
                const bool rejects = !matA.setGradient(&bad) && matA.getGradient() && matA.getGradient()->stopCount == 3;

                SdfShape a = SdfShape::rect(vec2(140, 70), vec2(110, 30), 0xFFFFFFFFu);
                SdfShape b = SdfShape::rect(vec2(440, 75), vec2(150, 55), 0xFFFFFFFFu);
                b.strokeWidth = 4.0f;
                b.strokeColor = 0xFF000000u;
                SdfShape e = SdfShape::rect(vec2(590, 320), vec2(30, 20), 0xFF2080F0u);
                const vec2 quad[4] = { vec2(60, 160), vec2(300, 160), vec2(300, 330), vec2(60, 330) };
                Polygon pg;
                pg.points = quad;
                pg.count = 4;
                pg.color = 0xFFFFFFFFu;
                const vec2 line[2] = { vec2(340, 250), vec2(600, 250) };
                Polyline pl;
                pl.points = line;
                pl.count = 2;
                pl.width = 30.0f;
                pl.color = 0xFFFFFFFFu;
                pl.cap = LineCap::BUTT;
                if (!ra.setShapes(&a, 1) || !rb.setShapes(&b, 1) || !re.setShapes(&e, 1) || !rc.setPolygons(&pg, 1) || !rd.setLines(&pl, 1)) {
                    std::printf("[gradient2d] shapes\n");
                    return false;
                }
                ra.item.setMaterial(&matA);
                rb.item.setMaterial(&matB);
                rc.item.setMaterial(&matC);
                rd.item.setMaterial(&matD);
                re.item.setMaterial(&matE);
                if (!scene.add(&ra.item) || !scene.add(&rb.item) || !scene.add(&rc.item) || !scene.add(&rd.item) || !scene.add(&re.item) ||
                    !view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) {
                    std::printf("[gradient2d] scene\n");
                    return false;
                }
                std::printf("[gradient2d] flags %d, rejects %d\n", int(flags), int(rejects));
                return flags && rejects;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[gradient2d] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                const float bg[3] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f };
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, perShape[6] = {};
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        const vec2 p(float(px) + 0.5f, float(py) + 0.5f);
                        // 어느 모양 안쪽인가(가장자리 2 픽셀 안은 뺌). 겹치지 않음.
                        int which = -1;
                        bool edge = false;
                        const struct { float x0, y0, x1, y1; } boxes[5] = {
                            { 30, 40, 250, 100 }, { 290, 20, 590, 130 }, { 60, 160, 300, 330 }, { 340, 235, 600, 265 }, { 560, 300, 620, 340 } };
                        for (int k = 0; k < 5; ++k) {
                            const auto& bx = boxes[k];
                            if (p.x > bx.x0 - 2 && p.x < bx.x1 + 2 && p.y > bx.y0 - 2 && p.y < bx.y1 + 2) {
                                const bool in = p.x > bx.x0 + 2 && p.x < bx.x1 - 2 && p.y > bx.y0 + 2 && p.y < bx.y1 - 2;
                                if (in) { which = k; } else { edge = true; }
                            }
                        }
                        // B 의 테두리(안쪽 4 픽셀): 가운데 줄(안에서 2.3 ~ 3.2 — 덮임이 온전히 테두리)만 보고 나머지 띠 가장자리는 뺌.
                        bool stroke = false;
                        if (which == 1) {
                            const float dIn = yr::min(yr::min(p.x - 290, 590 - p.x), yr::min(p.y - 20, 130 - p.y));
                            stroke = dIn > 2.3f && dIn < 3.2f;
                            if (dIn < 6 && !stroke) { edge = true; }
                        }
                        if (edge) { ++skipped; continue; }
                        float want[4] = { bg[0], bg[1], bg[2], 1.0f };
                        if (which >= 0) {
                            vec4 src;
                            bool sharp = false;
                            const Gradient2D* g = which == 0 ? &ga : which == 1 ? &gb : which == 2 ? &gc : which == 3 ? &gd : nullptr;
                            if (stroke) { src = vec4(0, 0, 0, 1); }
                            else if (g) {
                                src = g->colorAt(p);
                                const vec2 nb[4] = { vec2(p.x + 0.5f, p.y), vec2(p.x - 0.5f, p.y), vec2(p.x, p.y + 0.5f), vec2(p.x, p.y - 0.5f) };
                                for (const vec2& q : nb) {
                                    const vec4 c = g->colorAt(q);
                                    if (std::fabs(c.x - src.x) > 4.0f / 255 || std::fabs(c.y - src.y) > 4.0f / 255 || std::fabs(c.z - src.z) > 4.0f / 255 ||
                                        std::fabs(c.w - src.w) > 4.0f / 255) { sharp = true; }
                                }
                            } else {
                                src = vec4(0xF0 / 255.0f, 0x80 / 255.0f, 0x20 / 255.0f, 1.0f);   // E 주황 0xFF2080F0
                            }
                            if (sharp) { ++skipped; continue; }
                            want[0] = src.x + bg[0] * (1 - src.w);
                            want[1] = src.y + bg[1] * (1 - src.w);
                            want[2] = src.z + bg[2] * (1 - src.w);
                            ++perShape[which];
                        }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(want[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[gradient2d] (%u,%u) shape %d got %u %u %u %u, want %.1f %.1f %.1f\n", px, py, which, q[0], q[1], q[2], q[3],
                                                        want[0] * 255, want[1] * 255, want[2] * 255); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[gradient2d] f%u %ux%u: checked %d (A %d B %d C %d D %d E %d), skipped %d, over: %d, max %d at (%d,%d)\n", frame, W, H, checked,
                            perShape[0], perShape[1], perShape[2], perShape[3], perShape[4], skipped, over, maxDiff, wx, wy);
                return over == 0 && perShape[0] > 0 && perShape[1] > 0 && perShape[2] > 0 && perShape[3] > 0 && perShape[4] > 0;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Gradient2D ga, gb, gc, gd;
            ShapeMaterial matA, matB, matE;
            PolygonMaterial matC;
            PolylineMaterial matD;
            ShapeRenderer ra, rb, re;
            PolygonRenderer rc;
            PolylineRenderer rd;
            Scene2D<> scene;
            View2D view;
        };
    }

    GpuTestBlock* createGradient2DBlock() { return new Gradient2DBlock(); }
}
