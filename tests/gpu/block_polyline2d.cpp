// polyline2d 블록(spec-31 OS1b): 2D 빌트인 폴리라인(PolylineMaterial·PolylineBatch·PolylineRenderer)과 다각형 채움(PolygonMaterial·
// PolygonBatch·PolygonRenderer)을 View2D·Scene2D 로 그리고 CPU 기준과 비교합니다.
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255, 스프라이트와 같은 종류 SpritePipeline::pass()):
//   A  우선순위 0, 아래층 PolylineBatch 하나: 반투명 지그재그(MITER·BUTT — 이음이 두 번 칠해지면 더 진해짐), 불투명 ROUND·ROUND,
//      반투명 BEVEL·SQUARE, miterLimit 을 넘는 급한 꺾임(BEVEL 로), 반투명 닫힌 사각형(MITER, 끝 없음).
//   B  우선순위 1, 윗단 PolylineRenderer: 항목 Transform 이 (470, 170) 에 0.3 라디안 돌리고 2 배(지역 폭 4 → 8 픽셀), 그리고 픽셀 폭 3 선.
//   C  우선순위 2, 아래층 PolygonBatch: 반투명 별(오목), 불투명 L 자.
//   D  우선순위 3, 윗단 PolygonRenderer: (450, 290) 에 −0.2 라디안·1.5 배 오목 화살표.
// 장면은 장 파일 stages/polyline2d.yrstage(spec-53 J2D-6 — 묶음 A·C 는 선·다각형마다 노드 하나, B 는 Transform2D 부모 밑 자식 둘, 빌트인 yr:
// 머티리얼)가 놓고, 블록은 같은 값의 CPU 기준(아래 배열)과 수 검사를 듭니다.
// 검사: 모든 픽셀을 CPU 로 칠한 값과 비교합니다.
//   폴리라인: 셰이더와 같은 식(카메라 공간 거리, 끝 종류·BEVEL 평면)에, 픽셀의 주인 구간은 이음 이등분선 반평면으로 가립니다(래스터와 같은 뜻).
//             이등분선에서 0.02 픽셀 안은 뺍니다(래스터의 가르기와 부동소수 차).
//   다각형: 덮임 = clamp(0.5 − 경계까지 부호 거리)(곧은 가장자리에서 프린지와 같음). 꼭짓점에서 3 픽셀 안은 뺍니다(프린지의 이음 꼴이 다름).
//   덮임이 0·1 로 정해진 픽셀(모든 가장자리에서 1.5 픽셀 밖)은 성분 차 TOLERANCE, AA 띠는 AA_TOLERANCE.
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
        /// 지역 → 카메라 아핀(2×2 열 우선 + 이동).
        struct Affine2 {
            float m00 = 1, m10 = 0, m01 = 0, m11 = 1, tx = 0, ty = 0;
            vec2 apply(const vec2& p) const { return vec2(m00 * p.x + m01 * p.y + tx, m10 * p.x + m11 * p.y + ty); }
            static Affine2 make(const vec2& t, float angle, float scale) {
                Affine2 a;
                const float c = std::cos(angle) * scale, s = std::sin(angle) * scale;
                a.m00 = c; a.m10 = s; a.m01 = -s; a.m11 = c; a.tx = t.x; a.ty = t.y;
                return a;
            }
        };

        /// CPU 기준의 구간 하나(카메라 공간, 셰이더 polyline.vert 의 flat 값과 같은 것).
        struct RefSegment {
            vec2 p1, p2, u, tdS, tdE;
            float len, h;
            float kind[2];
            vec2 m[2];
            float off[2];
            bool hasPrev, hasNext;
            uint32_t color;
        };

        class Polyline2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 1;
            static constexpr int AA_TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Polyline2DBlock() override {
                if (target) { view.removeTarget(target); }
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[polyline2d] pipeline\n"); return false; }

                // CPU 기준(장 파일과 같은 값). A: 폴리라인 다섯.
                const vec2 zig[4] = { vec2(20, 30), vec2(80, 90), vec2(140, 30), vec2(200, 90) };
                const vec2 rnd[4] = { vec2(240, 30), vec2(300, 80), vec2(360, 40), vec2(420, 90) };
                const vec2 bev[3] = { vec2(460, 30), vec2(520, 90), vec2(580, 30) };
                const vec2 sharp[3] = { vec2(30, 150), vec2(150, 170), vec2(30, 190) };
                const vec2 rect[5] = { vec2(200, 140), vec2(320, 140), vec2(320, 210), vec2(200, 210), vec2(200, 210) };   // 끝 점 되풀이(하나로 침)
                for (const vec2& p : zig) { ptsA[0].pushBack(p); }
                for (const vec2& p : rnd) { ptsA[1].pushBack(p); }
                for (const vec2& p : bev) { ptsA[2].pushBack(p); }
                for (const vec2& p : sharp) { ptsA[3].pushBack(p); }
                for (const vec2& p : rect) { ptsA[4].pushBack(p); }
                Polyline l;
                l.width = 10; l.color = 0x80FFFFFFu; l.join = LineJoin::MITER; l.cap = LineCap::BUTT;
                linesA[0] = l;
                l.width = 12; l.color = 0xFF2090FFu; l.join = LineJoin::ROUND; l.cap = LineCap::ROUND;
                linesA[1] = l;
                l.width = 8; l.color = 0xA000FF00u; l.join = LineJoin::BEVEL; l.cap = LineCap::SQUARE;
                linesA[2] = l;
                l.width = 10; l.color = 0xC0FF8000u; l.join = LineJoin::MITER; l.cap = LineCap::BUTT; l.miterLimit = 4;
                linesA[3] = l;
                l.width = 6; l.color = 0x80FF00FFu; l.join = LineJoin::MITER; l.closed = true;
                linesA[4] = l;
                for (uint32_t i = 0; i < 5; ++i) { linesA[i].points = ptsA[i].data(); linesA[i].count = uint32_t(ptsA[i].size()); }

                // B: (470, 170) 에 0.3 라디안·2 배 — 지역 폭 선과 픽셀 폭 선.
                const vec2 vb[3] = { vec2(-30, -10), vec2(0, 10), vec2(30, -10) };
                const vec2 pb[2] = { vec2(-30, 20), vec2(30, 20) };
                for (const vec2& p : vb) { ptsB[0].pushBack(p); }
                for (const vec2& p : pb) { ptsB[1].pushBack(p); }
                l = Polyline();
                l.width = 4; l.color = 0xFF40C0FFu; l.join = LineJoin::ROUND; l.cap = LineCap::ROUND;
                linesB[0] = l;
                l = Polyline();
                l.width = 3; l.color = 0xFFFFFFFFu; l.pixelWidth = true;
                linesB[1] = l;
                for (uint32_t i = 0; i < 2; ++i) { linesB[i].points = ptsB[i].data(); linesB[i].count = uint32_t(ptsB[i].size()); }
                xfB = Affine2::make(vec2(470, 170), 0.3f, 2.0f);

                // C: 별(오목)·L 자. 장 파일의 별 꼭짓점은 아래 식을 %.9g 로 쓴 것.
                for (uint32_t i = 0; i < 10; ++i) {
                    const float a = 6.2831853f * float(i) / 10.0f - 1.5707963f, r = (i & 1) ? 22.0f : 55.0f;
                    ptsC[0].pushBack(vec2(100 + r * std::cos(a), 285 + r * std::sin(a)));
                }
                const vec2 lsh[6] = { vec2(200, 240), vec2(300, 240), vec2(300, 270), vec2(235, 270), vec2(235, 340), vec2(200, 340) };
                for (const vec2& p : lsh) { ptsC[1].pushBack(p); }
                polysC[0].points = ptsC[0].data(); polysC[0].count = uint32_t(ptsC[0].size()); polysC[0].color = 0x9900FFFFu;
                polysC[1].points = ptsC[1].data(); polysC[1].count = uint32_t(ptsC[1].size()); polysC[1].color = 0xFF8040C0u;

                // D: (450, 290) 에 −0.2 라디안·1.5 배 오목 화살표.
                const vec2 arrow[7] = { vec2(-50, -10), vec2(10, -10), vec2(10, -30), vec2(50, 0), vec2(10, 30), vec2(10, 10), vec2(-50, 10) };
                for (const vec2& p : arrow) { ptsD.pushBack(p); }
                polyD.points = ptsD.data(); polyD.count = uint32_t(ptsD.size()); polyD.color = 0xFF20A0FFu;
                xfD = Affine2::make(vec2(450, 290), -0.2f, 1.5f);

                // 장
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[polyline2d] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                if (!context.registerParts(registry)) { YR_LOG("[polyline2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "stages/polyline2d.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[polyline2d] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[polyline2d] view\n"); return false; }

                // 장 부품의 구간·정점·인덱스 수
                uint32_t segA = 0, segB = 0, vertC = 0, idxC = 0, vertD = 0, idxD = 0;
                bool found = true;
                auto line = [&](const char* key, uint32_t* seg) {
                    const auto x = stage.find(StageKey(key)).getComponent<StagePolyline2D, NEVER, 0, Reap::MarkCompact>();
                    if (!x || !x->renderer) { found = false; return; }
                    *seg += x->renderer->batch().count();
                };
                auto poly = [&](const char* key, uint32_t* vert, uint32_t* idx) {
                    const auto x = stage.find(StageKey(key)).getComponent<StagePolygon2D, NEVER, 0, Reap::MarkCompact>();
                    if (!x || !x->renderer) { found = false; return; }
                    *vert += x->renderer->batch().vertexCount();
                    *idx += x->renderer->batch().indexCount();
                };
                for (const char* k : { "a0", "a1", "a2", "a3", "a4" }) { line(k, &segA); }
                line("b0", &segB);
                line("b1", &segB);
                poly("c0", &vertC, &idxC);
                poly("c1", &vertC, &idxC);
                poly("d", &vertD, &idxD);
                std::printf("[polyline2d] segments A %u B %u, polygon C vertices %u indices %u, D %u %u\n", segA, segB, vertC, idxC, vertD, idxD);

                // CPU 기준 구간.
                for (uint32_t i = 0; i < 5; ++i) { addRef(linesA[i], Affine2(), 1.0f); }
                for (uint32_t i = 0; i < 2; ++i) { addRef(linesB[i], xfB, 2.0f); }
                return checkBatches(found && segA == 3 + 3 + 2 + 2 + 4 && segB == 3 && vertC == 32 && idxC == 3 * 8 + 6 * 10 + 3 * 4 + 6 * 6
                                    && vertD == 14 && idxD == 3 * 5 + 6 * 7);
            }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[polyline2d] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                // 다각형의 카메라 공간 꼭짓점.
                Array<vec2> camC[2], camD;
                for (uint32_t k = 0; k < 2; ++k) { for (const vec2& p : ptsC[k]) { camC[k].pushBack(p); } }
                for (const vec2& p : ptsD) { camD.pushBack(xfD.apply(p)); }
                int checked = 0, banded = 0, skipped = 0, over = 0, maxDiff = 0, maxBand = 0, wx = -1, wy = -1, covered = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        float c[4] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f, 1.0f };
                        bool skip = false, band = false, any = false;
                        const vec2 x(float(px) + 0.5f, float(py) + 0.5f);
                        for (const RefSegment& s : refs) { any |= shadeSegment(s, x, c, band, skip); }
                        for (uint32_t k = 0; k < 2; ++k) { any |= shadePolygon(camC[k], polysC[k].color, x, c, band, skip); }
                        any |= shadePolygon(camD, polyD.color, x, c, band, skip);
                        if (skip) { ++skipped; continue; }
                        if (any) { ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(c[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (band) { ++banded; maxBand = yr::max(maxBand, diff); }
                        if (diff > (band ? AA_TOLERANCE : TOLERANCE)) {
                            if (over < 8) { std::printf("[polyline2d] (%u,%u)%s got %u %u %u %u, want %ld %ld %ld %ld\n", px, py, band ? " band" : "", q[0], q[1], q[2], q[3],
                                                        std::lround(c[0] * 255), std::lround(c[1] * 255), std::lround(c[2] * 255), std::lround(c[3] * 255)); }
                            ++over;
                        }
                        if (!band && diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[polyline2d] %ux%u: checked %d (covered %d, AA band %d), skipped %d, over: %d, max %d at (%d,%d), band max %d\n",
                            W, H, checked, covered, banded, skipped, over, maxDiff, wx, wy, maxBand);
                return covered > 0 && banded > 0 && over == 0;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Array<vec2> ptsA[5], ptsB[2], ptsC[2], ptsD;
            Polyline linesA[5], linesB[2];
            Polygon polysC[2], polyD;
            Affine2 xfB, xfD;
            Array<RefSegment> refs;
            Scene2D<> scene;
            View2D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageScene2DContext context{ &scene, &pipe };
            Stage stage;

            static vec2 norm(const vec2& v) {
                const float l = std::sqrt(v.x * v.x + v.y * v.y);
                return vec2(v.x / l, v.y / l);
            }

            /// 폴리라인 하나의 구간을 카메라 공간 기준으로 더합니다(PolylineBatch::update + polyline.vert 와 같은 식).
            void addRef(const Polyline& L, const Affine2& xf, float scale) {
                Array<vec2> p;
                for (uint32_t i = 0; i < L.count; ++i) {
                    if (p.size() && p[p.size() - 1].x == L.points[i].x && p[p.size() - 1].y == L.points[i].y) { continue; }
                    p.pushBack(L.points[i]);
                }
                if (L.closed && p.size() > 2 && p[0].x == p[p.size() - 1].x && p[0].y == p[p.size() - 1].y) { p.popBack(); }
                const uint32_t n = uint32_t(p.size());
                const bool closed = L.closed && n > 2;
                const uint32_t segs = closed ? n : n - 1;
                const float h = L.pixelWidth ? L.width * 0.5f : L.width * 0.5f * scale;
                for (uint32_t i = 0; i < segs; ++i) {
                    const uint32_t i1 = i, i2 = (i + 1) % n;
                    RefSegment s;
                    s.hasPrev = closed || i > 0;
                    s.hasNext = closed || i + 2 < n;
                    const vec2 l1 = p[i1], l2 = p[i2];
                    const vec2 l0 = s.hasPrev ? p[(i1 + n - 1) % n] : vec2(l1.x * 2 - l2.x, l1.y * 2 - l2.y);
                    const vec2 l3 = s.hasNext ? p[(i2 + 1) % n] : vec2(l2.x * 2 - l1.x, l2.y * 2 - l1.y);
                    const vec2 c[4] = { xf.apply(l0), xf.apply(l1), xf.apply(l2), xf.apply(l3) };
                    s.p1 = c[1]; s.p2 = c[2];
                    const vec2 d(c[2].x - c[1].x, c[2].y - c[1].y);
                    s.len = std::sqrt(d.x * d.x + d.y * d.y);
                    s.u = vec2(d.x / s.len, d.y / s.len);
                    s.h = h;
                    s.color = L.color;
                    for (uint32_t e = 0; e < 2; ++e) {
                        const vec2 t0 = norm(vec2(c[e + 1].x - c[e].x, c[e + 1].y - c[e].y));
                        const vec2 t1 = norm(vec2(c[e + 2].x - c[e + 1].x, c[e + 2].y - c[e + 1].y));
                        const vec2 ts(t0.x + t1.x, t0.y + t1.y);
                        const float lts = std::sqrt(ts.x * ts.x + ts.y * ts.y);
                        const vec2 td = lts > 1e-4f ? vec2(ts.x / lts, ts.y / lts) : t0;
                        const float ch = yr::max(td.x * t1.x + td.y * t1.y, 0.0625f);
                        const float turn = t0.x * t1.y - t0.y * t1.x;
                        const float sg = turn >= 0.0f ? -1.0f : 1.0f;
                        s.m[e] = vec2(-td.y * sg, td.x * sg);
                        s.off[e] = h * ch;
                        const bool has = e == 0 ? s.hasPrev : s.hasNext;
                        float k = float(uint32_t(L.cap));
                        if (has) {
                            k = L.join == LineJoin::ROUND ? 1.0f : (L.join == LineJoin::BEVEL || 1.0f / ch > L.miterLimit ? 5.0f : 3.0f);
                            if (lts <= 1e-4f) { k = 1.0f; }
                        }
                        s.kind[e] = k;
                        (e == 0 ? s.tdS : s.tdE) = td;
                    }
                    refs.pushBack(s);
                }
            }

            static void blend(const uint32_t color, float a01, float* c) {
                const float a = float(color >> 24) / 255.0f * a01;
                for (int k = 0; k < 3; ++k) { c[k] = float((color >> (8 * k)) & 255u) / 255.0f * a + c[k] * (1.0f - a); }
                c[3] = a + c[3] * (1.0f - a);
            }

            /// 구간 s 가 픽셀 x 의 주인이면(이음 이등분선 반평면) 칠합니다.
            static bool shadeSegment(const RefSegment& s, const vec2& x, float* c, bool& band, bool& skip) {
                const vec2 r(x.x - s.p1.x, x.y - s.p1.y);
                const vec2 r2(x.x - s.p2.x, x.y - s.p2.y);
                if (s.hasPrev) {
                    const float side = r.x * s.tdS.x + r.y * s.tdS.y;
                    if (side < 0.0f) { return false; }
                    if (side < 0.02f) { skip = true; }
                }
                if (s.hasNext) {
                    const float side = r2.x * s.tdE.x + r2.y * s.tdE.y;
                    if (side > 0.0f) { return false; }
                    if (side > -0.02f) { skip = true; }
                }
                const float sa = r.x * s.u.x + r.y * s.u.y;
                const float cc = std::abs(s.u.x * r.y - s.u.y * r.x);
                float d = cc - s.h;
                const float oS = -sa, oE = sa - s.len;
                if (s.kind[0] < 0.5f) { d = yr::max(d, oS); } else if (s.kind[0] > 1.5f && s.kind[0] < 2.5f) { d = yr::max(d, oS - s.h); }
                else if (s.kind[0] > 4.5f) { d = yr::max(d, r.x * s.m[0].x + r.y * s.m[0].y - s.off[0]); }
                if (s.kind[1] < 0.5f) { d = yr::max(d, oE); } else if (s.kind[1] > 1.5f && s.kind[1] < 2.5f) { d = yr::max(d, oE - s.h); }
                else if (s.kind[1] > 4.5f) { d = yr::max(d, r2.x * s.m[1].x + r2.y * s.m[1].y - s.off[1]); }
                if (oS > 0.0f && s.kind[0] > 0.5f && s.kind[0] < 1.5f) { d = std::sqrt(r.x * r.x + r.y * r.y) - s.h; }
                if (oE > 0.0f && s.kind[1] > 0.5f && s.kind[1] < 1.5f) { d = std::sqrt(r2.x * r2.x + r2.y * r2.y) - s.h; }
                if (std::abs(d) < 1.5f) { band = true; }
                const float cov = yr::clamp(0.5f - d, 0.0f, 1.0f);
                if (cov <= 0.0f) { return false; }
                blend(s.color, cov, c);
                return true;
            }

            /// 다각형(카메라 공간)을 덮임 clamp(0.5 − 부호 거리)로 칠합니다. 꼭짓점 3 픽셀 안은 skip.
            static bool shadePolygon(const Array<vec2>& p, uint32_t color, const vec2& x, float* c, bool& band, bool& skip) {
                const size_t n = p.size();
                bool inside = false;
                float dmin = 1e30f;
                for (size_t i = 0, j = n - 1; i < n; j = i++) {
                    const vec2& a = p[j];
                    const vec2& b = p[i];
                    if ((b.y > x.y) != (a.y > x.y) && x.x < (a.x - b.x) * (x.y - b.y) / (a.y - b.y) + b.x) { inside = !inside; }
                    const float ex = a.x - b.x, ey = a.y - b.y, wx = x.x - b.x, wy = x.y - b.y;
                    const float t = yr::clamp((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0f, 1.0f);
                    const float dx = wx - ex * t, dy = wy - ey * t;
                    dmin = yr::min(dmin, std::sqrt(dx * dx + dy * dy));
                    if ((x.x - b.x) * (x.x - b.x) + (x.y - b.y) * (x.y - b.y) < 9.0f) { skip = true; }
                }
                const float d = inside ? -dmin : dmin;
                if (std::abs(d) < 1.5f) { band = true; }
                const float cov = yr::clamp(0.5f - d, 0.0f, 1.0f);
                if (cov <= 0.0f) { return false; }
                blend(color, cov, c);
                return true;
            }

            /// 묶음의 구간·정점·인덱스 수, 경계, 거절, 빈 묶음.
            static bool checkBatches(bool countsOk) {
                PolylineBatch b;
                const vec2 pts[3] = { vec2(0, 0), vec2(10, 0), vec2(10, 10) };
                Polyline l;
                l.points = pts; l.count = 3; l.width = 2; l.miterLimit = 4;
                bool ok = b.update(&l, 1) && b.count() == 2;
                const AABB2D& a = b.bounds();   // 반 폭 1 × miterLimit 4 = 4 만큼
                const bool boundsOk = std::abs(a.min.x + 4) < 1e-4f && std::abs(a.min.y + 4) < 1e-4f && std::abs(a.max.x - 14) < 1e-4f && std::abs(a.max.y - 14) < 1e-4f;
                Polyline one = l; one.count = 1;
                ok = ok && b.update(&one, 1) && b.count() == 0;
                l.closed = true;
                ok = ok && b.update(&l, 1) && b.count() == 3;
                PolygonBatch pb;
                Polygon pg; pg.points = pts; pg.count = 3;
                ok = ok && pb.update(&pg, 1) && pb.vertexCount() == 6 && pb.indexCount() == 3 + 18 && pb.update(nullptr, 0) && pb.indexCount() == 0;
#ifdef NDEBUG   // 디버그에서는 거절이 YR_DEBUG_ALERT 로 멈춤
                Polyline bad = l; bad.width = 0;
                Polyline bad2 = l; bad2.miterLimit = 0.5f;
                const vec2 nanPts[3] = { vec2(0, 0), vec2(std::nanf(""), 0), vec2(1, 1) };
                Polygon badPg; badPg.points = nanPts; badPg.count = 3;
                const bool rejects = !b.update(&bad, 1) && !b.update(&bad2, 1) && b.count() == 3 && !pb.update(&badPg, 1);
#else
                const bool rejects = true;
#endif
                std::printf("[polyline2d] counts ok %d, batch ok %d, bounds (%g,%g)-(%g,%g) ok %d, rejects %d\n",
                            int(countsOk), int(ok), a.min.x, a.min.y, a.max.x, a.max.y, int(boundsOk), int(rejects));
                return countsOk && ok && boundsOk && rejects;
            }
        };
    }

    GpuTestBlock* createPolyline2DBlock() { return new Polyline2DBlock(); }
}
