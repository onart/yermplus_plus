// gradient2d 블록(spec-31 OS3a): 도형 셋의 그라디언트 변형(ShapeMaterial·PolygonMaterial·PolylineMaterial::setGradient)을 그리고 CPU 기준
// (Gradient2D::colorAt, 미리 곱한 알파로 지움 색 위에 섞음)과 비교합니다. 항목 Transform 은 항등이라 지역 = 화면 픽셀.
//   A  SDF 사각형 (30, 40)–(250, 100)(가운데 (140, 70)·반 (110, 30)), LINEAR (40, 0)→(240, 0) 멈춤 셋(빨강·초록·파랑), PAD(양 끝 밖도 그림)
//   B  SDF 사각형 가운데 (440, 75)·반 (150, 55)·테두리 4(검정), RADIAL 가운데 (440, 75)·반지름 (60, 30), REFLECT — 테두리는 띠를 타지 않음(검정 그대로)
//   C  다각형 사각 (60, 160)–(300, 330), ANGULAR 가운데 (180, 245)·시작 0.3, 멈춤 넷(빨강 0·빨강 0.5 | 파랑 0.5·투명 파랑 1 — 뚝 끊김·투명)
//   D  폴리라인 (340, 250)–(600, 250) 폭 30·BUTT, LINEAR (360, 0)→(400, 0) REPEAT(40 픽셀 주기), 노랑 → 하늘
//   E  만들기 전에 띠를 주고 만든 뒤 끈 ShapeMaterial(변형을 오가기) — 사각형 (560, 300)–(620, 340) 단색 주황
// A~D 는 장 파일 stages/gradient2d.yrstage(spec-53 J2D-6 — Shape·Polygon·Polyline 부품의 gradient 칸, 노드마다 제 머티리얼)가 놓고,
// E(머티리얼 띠를 만들기 전에 주고 끄기)와 거절 검사는 머티리얼 API 를 보므로 블록 코드에 남습니다.
// 검사: 모양 가장자리에서 2 픽셀 안·띠가 가파른 자리(이웃 반 픽셀 색이 4/255 넘게 다름 — 뚝 끊김·각도 이음·가운데)는 빼고, 성분 차 TOLERANCE.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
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
                stage.unload();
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
                if (!matE.create(pipe) || !matE.setGradient(nullptr)) { std::printf("[gradient2d] material E\n"); return false; }
                ShapeMaterial matCheck;   // 거절 검사(그리지 않음)
                if (!matCheck.create(pipe) || !matCheck.setGradient(&ga)) { std::printf("[gradient2d] material check\n"); return false; }
                Gradient2D bad = ga;
                bad.stopCount = 0;
                const bool rejects = !matCheck.setGradient(&bad) && matCheck.getGradient() && matCheck.getGradient()->stopCount == 3;

                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[gradient2d] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                if (!context.registerParts(registry)) { YR_LOG("[gradient2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/gradient2d.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[gradient2d] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                // 장 부품의 머티리얼이 띠를 들었는가(C 는 멈춤 넷).
                const auto sa = stage.find(StageKey("a")).getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>();
                const auto sc = stage.find(StageKey("c")).getComponent<StagePolygon2D, NEVER, 0, Reap::MarkCompact>();
                const ShapeMaterial* ma = sa ? static_cast<const ShapeMaterial*>(sa->material.get()) : nullptr;
                const PolygonMaterial* mc = sc ? static_cast<const PolygonMaterial*>(sc->material.get()) : nullptr;
                const bool flags = ma && ma->getGradient() && mc && mc->getGradient() && mc->getGradient()->stopCount == 4 && matE.getGradient() == nullptr;

                SdfShape e = SdfShape::rect(vec2(590, 320), vec2(30, 20), 0xFF2080F0u);
                if (!re.setShapes(&e, 1)) { std::printf("[gradient2d] shapes\n"); return false; }
                re.item.setMaterial(&matE);
                if (!scene.add(&re.item) || !view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) {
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
            ShapeMaterial matE;
            ShapeRenderer re;
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;
        };
    }

    GpuTestBlock* createGradient2DBlock() { return new Gradient2DBlock(); }
}
