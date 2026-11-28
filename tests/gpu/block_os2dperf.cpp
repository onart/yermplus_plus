// os2dperf 블록(spec-31 OS1f·OS2c·OS3d): 2D 빌트인(SDF 도형·폴리라인·다각형·스프라이트·컷 애니메이션 묶음·9-slice·타일맵·그라디언트·마스크·가위)을
// 수만 개씩 그려 단계마다 잽니다.
// 통과 기준 없는 실측입니다(uiperf 꼴). 빌드 하나·실행 한 번에서 단계를 시간차로 바꾸고, 단계 데이터는 블록이 식(LCG)으로 만듭니다.
// 단계(프레임은 1 부터, 단계마다 PHASE 프레임, 앞 WARM 프레임은 빼고 셈). 수는 YR_OS2DPERF_SCALE(기본 1)을 곱함:
//   sdf_mixed   SDF 5만(둥근 사각·타원을 번갈아, 셋에 하나 테두리) 묶음 하나 — 조각 셰이더의 종류 분기가 이웃 픽셀마다 갈림
//   sdf_sorted  같은 도형을 종류별로 모은 묶음 하나(그리는 순서만 바뀜)
//   sdf_split   종류마다 묶음 하나(그리기 둘)
//   line_mixed  폴리라인 2천 × 점 26(구간 5만), 이음 MITER·ROUND·BEVEL 을 줄마다 돌림
//   line_miter  같은 점, MITER 만
//   polygon     오목 다각형(별 꼴, 점 10) 5천 — 매 프레임 삼각화
//   sprite      스프라이트 5만(흰 텍스처 × 색)
//   spriteanim  컷 애니메이션 렌더러 1만을 SpriteAnimGroup 하나로 — 매 프레임 렌더러마다 tick + 묶음 refresh
//   nineslice   9-slice 2만(흰 텍스처, 여백 3)
//   tilemap_view  타일맵 1024×1024 칸 × 층 넷(칸 4 픽셀, 청크 32 → 층마다 청크 1024, 빈 칸 약 1/4, 번호 1~8 은 애니 타일 —
//                 흰 텍스처 × 층 색 반투명). 카메라가 프레임마다 움직여 씬 컬링이 청크를 고름(화면에 층마다 약 1.4만 칸). 매 프레임 tick(애니 표).
//                 맵 한 변은 1024 × √배율.
//   tilemap_edit  같은 맵·같은 카메라, 매 프레임 setTile 1천 칸(무작위, × 배율) → 더러운 청크만 다시 올림 + refresh.
//   sdf_plain     sdf_sorted 와 같은 도형·같은 보통 머티리얼을 그라디언트·마스크 바로 앞에서 다시 — 비교 기준. 같은 그림도 실행 앞쪽 단계(0~2)는
//                 GPU 값이 작게 나와(vulkan 0.12 대 뒤쪽 0.6 ms — GPU 클럭 상태로 보임, 2026-11-28) 떨어진 단계끼리는 견주지 않음.
//   sdf_gradient  sdf_sorted 와 같은 도형, 머티리얼에 선형 띠(멈춤 넷) — 그라디언트 조각 셰이더 변형의 값(sdf_plain 과 견줌)
//   sdf_mask      sdf_sorted 와 같은 도형, 화면 크기 마스크(160×90 텍스처 LINEAR, Mask2D::fromRect) — 마스크 변형의 값
//   sprite_mask   sprite 와 같은 스프라이트, 같은 마스크 — 스프라이트 마스크 변형의 값
//   scissor       sprite 의 스프라이트를 항목 64 개로 나눠(i % 64) 항목마다 다른 가위 사각(16×4 격자를 화면 두 배 너비에 — 절반은 화면 밖이라
//                 기록 때 건너뜀). 가위 바꾸기·가위 컬링의 값(draws 는 넣은 항목 수, 건너뛴 수는 View2D::scissorCulledCount).
// 매 프레임 그 단계의 데이터를 다시 올립니다(update + apply — CPU 「올리기」 시간). GPU 는 단계 이름의 구간(GpuScope)으로 감싸 testrec 의
// <이름>.win.gpu.tsv 에 단계마다 한 줄로 나옵니다. 기록(View2D::record) CPU 시간도 잽니다.
// 찍을 프레임은 마지막 단계 뒤 하나(--frames 641). 결과는 끝(passed)에 YR_LOG 로 냅니다(단계마다 올리기·기록 중앙값/최소 ms, 개수, tick 간격).
#include "yr_gputest.h"
#include "yr_gputest_spriteanim_yrpack.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_nine_slice.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_sprite_anim.h"
#include "../../src/scene/yr_tile_map.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 40;
        constexpr uint32_t WARM = 5;
        constexpr uint32_t PHASES = 16;
        // 타일맵 둘은 끝에: tilemap_edit 가 동적 메시 수천 개를 매 프레임 다시 만든 뒤에는 다음 단계들의 GPU 값이 크게 늘어(같은 머티리얼의
        // SDF 5만이 0.12 → 1.5 ms, vulkan 2026-11-28) 뒤에 둔 단계를 잴 수 없음.
        const char* const NAMES[PHASES] = { "sdf_mixed", "sdf_sorted", "sdf_split", "line_mixed", "line_miter", "polygon", "sprite", "spriteanim", "nineslice",
                                            "sdf_plain", "sdf_gradient", "sdf_mask", "sprite_mask", "scissor", "tilemap_view", "tilemap_edit" };
        constexpr uint32_t TILE_VIEW = 14, TILE_EDIT = 15;
        constexpr uint32_t SCISSOR_ITEMS = 64;
        constexpr uint64_t TICK_NS = 16666667ull;
        using GroupTransform = Transform2D<Affine::UNIFORM_SCALE_AFFINE>;

        double median(Array<double> v) {
            if (v.empty()) { return 0; }
            yr::sort(v.begin(), v.end());
            return v[v.size() / 2];
        }
        double minimum(const Array<double>& v) {
            double m = v.empty() ? 0 : v[0];
            for (double x : v) { m = yr::min(m, x); }
            return m;
        }

        /// 결정적 수열(LCG).
        struct Lcg {
            uint32_t s;
            float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
            float range(float a, float b) { return a + (b - a) * next(); }
            uint32_t color() { s = s * 1664525u + 1013904223u; return (s >> 8) | 0xFF000000u; }
        };

        class Os2dPerfBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~Os2dPerfBlock() override {
                if (node) { view.removeTarget(node); node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                width = float(pass.width());
                height = float(pass.height());
                const char* scaleText = std::getenv("YR_OS2DPERF_SCALE");
                scale = scaleText ? float(std::strtod(scaleText, nullptr)) : 1.0f;
                if (!(scale > 0.0f) || scale > 20.0f) { scale = 1.0f; }
                if (!pipe.create()) { YR_LOG("[os2dperf] pipeline\n"); return false; }
                bool ok = shapeMat.create(pipe) && lineMat.create(pipe) && polyMat.create(pipe) && spriteMat.create(pipe, SpriteMode::BLENDED) &&
                          nineMat.create(pipe, SpriteMode::BLENDED);
                if (!ok) { YR_LOG("[os2dperf] materials\n"); return false; }
                makeData();
                if (!makeAnim() || !makeTiles() || !makeEffects()) { return false; }
                items[0].setMaterial(&shapeMat);
                items[1].setMaterial(&shapeMat);
                items[2].setMaterial(&lineMat);
                items[3].setMaterial(&polyMat);
                items[4].setMaterial(&spriteMat);
                items[5].setMaterial(&nineMat);
                if (!view.addScene(&scene) || !view.addTarget(&target, 0, &pipe.pass(), 1)) { YR_LOG("[os2dperf] view\n"); return false; }
                view.camera.attachTo(&camera);   // 타일맵 단계만 움직임(그 밖은 (0, 0))
                target.setRecorder(this);   // 단계 이름의 GPU 구간으로 감싸 보기의 record 를 부름
                YR_LOG("[os2dperf] %.0fx%.0f scale %.2f: sdf %u, line segments %u (%u lines), polygons %u, sprites %u, spriteanim %u, nineslice %u, "
                       "tilemap %ux%u x 4 layers (%u chunks, %u tiles), edits %u\n",
                       width, height, scale, uint32_t(shapes.size()), segments, uint32_t(lines.size()), uint32_t(polygons.size()), uint32_t(sprites.size()),
                       animCount, uint32_t(slices.size()), mapSide, mapSide, tiles.itemCount(), tileCount, edits);
                return true;
            }

            void update(uint32_t frame) override {
                const auto now = TimePoint::now();
                const uint32_t phase = (frame - 1) / PHASE;
                const bool counted = phase < PHASES && (frame - 1) % PHASE >= WARM;
                if (counted && frame > 1) { ticks[phase].pushBack((now - last).seconds() * 1e3); }
                last = now;
                readGpu();
                if (phase >= PHASES) { return; }   // 찍는 프레임: 마지막 단계 그대로
                if (phase == TILE_VIEW || phase == TILE_EDIT) {   // 타일맵: 카메라를 맵 위에서 대각으로 움직임(청크 경계를 넘나들게)
                    const float t = float(frame);
                    const float span = float(mapSide) * CELL;
                    camera.setLocalPosition(vec2(std::fmod(100.0f + t * 37.0f, yr::max(span - width, 1.0f)), std::fmod(80.0f + t * 23.0f, yr::max(span - height, 1.0f))));
                }

                const auto t0 = TimePoint::now();
                const bool ok = upload(phase);
                const auto t1 = TimePoint::now();
                if (!ok) { failed = true; }
                if (phase != current) { enter(phase); }   // 올린 뒤(경계가 있어야 씬이 받음)
                recording = counted;
                if (counted) { uploadMs[phase].pushBack((t1 - t0).seconds() * 1e3); }
            }

            void record(RenderPass& pass) override {
                const uint32_t phase = current < PHASES ? current : PHASES - 1;
                const auto t0 = TimePoint::now();
                {
                    GpuScope scope(pass, NAMES[phase]);
                    view.record(pass);
                }
                const auto t1 = TimePoint::now();
                if (recording && current < PHASES) { recordMs[current].pushBack((t1 - t0).seconds() * 1e3); }
            }

            bool passed() const override {
                for (uint32_t p = 0; p < PHASES; ++p) {
                    YR_LOG("[os2dperf] %-11s upload %.3f/%.3f  record %.3f/%.3f ms (median/min)  gpu %.4f ms (%u samples)  count %u draws %u  tick %.3f/%.3f ms\n",
                           NAMES[p], median(uploadMs[p].clone()), minimum(uploadMs[p]), median(recordMs[p].clone()), minimum(recordMs[p]), double(gpuMs[p]),
                           gpuSamples[p], counts[p], draws[p], median(ticks[p].clone()), minimum(ticks[p]));
                }
                YR_LOG("[os2dperf] scissor: culled %u of %u items per record\n", scissorCulled, SCISSOR_ITEMS);
                return !failed;
            }

        private:
            /// GPU 측정(1 초 창 평균, 몇 프레임 늦음)에서 단계 구간 "<노드>/<단계>" 의 값을 붙잡아 둠. 구간 이름이 단계마다 달라 창 안 평균은
            /// 그 단계 프레임만 셈 — 표본이 가장 많을 때의 값을 씀(실행 끝 [gpu] 줄에는 뒤 단계만 남으므로 블록이 냄).
            void readGpu() {
                const GpuProfile prof = Context::gpuProfile();
                for (const GpuProfileEntry& e : prof.entries) {
                    if (!e.scope) { continue; }
                    const char* slash = std::strrchr(e.name, '/');
                    const char* name = slash ? slash + 1 : e.name;
                    for (uint32_t p = 0; p < PHASES; ++p) {
                        if (std::strcmp(name, NAMES[p]) == 0 && e.samples >= gpuSamples[p]) { gpuMs[p] = e.averageMs; gpuSamples[p] = e.samples; }
                    }
                }
            }

            /// 단계 데이터(LCG, 화면 안).
            void makeData() {
                Lcg r{ 12345u };
                const uint32_t nShapes = uint32_t(50000.0f * scale);
                for (uint32_t i = 0; i < nShapes; ++i) {
                    const vec2 c(r.range(0, width), r.range(0, height));
                    const vec2 h(r.range(2, 8), r.range(2, 8));
                    SdfShape s = (i & 1) ? SdfShape::ellipse(c, h, r.color()) : SdfShape::roundRect(c, h, r.range(0, 3), r.color());
                    if (i % 3 == 0) { s.strokeWidth = 1.0f; s.strokeColor = r.color(); }
                    s.angle = r.range(0, 3.14159f);
                    shapes.pushBack(s);
                }
                for (const SdfShape& s : shapes) { if (s.kind == SdfShapeKind::ROUND_RECT) { sorted.pushBack(s); rects.pushBack(s); } }
                for (const SdfShape& s : shapes) { if (s.kind == SdfShapeKind::ELLIPSE) { sorted.pushBack(s); ellipses.pushBack(s); } }

                const uint32_t nLines = uint32_t(2000.0f * scale), perLine = 26;
                linePoints.resize(size_t(nLines) * perLine);
                for (uint32_t l = 0; l < nLines; ++l) {
                    vec2 p(r.range(0, width), r.range(0, height));
                    for (uint32_t k = 0; k < perLine; ++k) {
                        p = vec2(yr::clamp(p.x + r.range(-12, 12), 0.0f, width), yr::clamp(p.y + r.range(-12, 12), 0.0f, height));
                        linePoints[size_t(l) * perLine + k] = p;
                    }
                    Polyline pl;
                    pl.points = linePoints.data() + size_t(l) * perLine;
                    pl.count = perLine;
                    pl.width = 2.0f;
                    pl.color = r.color();
                    pl.join = l % 3 == 0 ? LineJoin::MITER : (l % 3 == 1 ? LineJoin::ROUND : LineJoin::BEVEL);
                    pl.cap = l % 2 ? LineCap::ROUND : LineCap::BUTT;
                    lines.pushBack(pl);
                    pl.join = LineJoin::MITER;
                    pl.cap = LineCap::BUTT;
                    miters.pushBack(pl);
                }
                segments = nLines * (perLine - 1);

                const uint32_t nPolys = uint32_t(5000.0f * scale), perPoly = 10;
                polyPoints.resize(size_t(nPolys) * perPoly);
                for (uint32_t i = 0; i < nPolys; ++i) {
                    const vec2 c(r.range(0, width), r.range(0, height));
                    const float big = r.range(5, 10), small = big * 0.45f, turn = r.range(0, 1);
                    for (uint32_t k = 0; k < perPoly; ++k) {
                        const float a = (float(k) + turn) * (6.2831853f / float(perPoly));
                        const float rad = (k & 1) ? small : big;
                        polyPoints[size_t(i) * perPoly + k] = vec2(c.x + rad * std::cos(a), c.y + rad * std::sin(a));
                    }
                    Polygon pg;
                    pg.points = polyPoints.data() + size_t(i) * perPoly;
                    pg.count = perPoly;
                    pg.color = r.color();
                    polygons.pushBack(pg);
                }

                const uint32_t nSprites = uint32_t(50000.0f * scale);
                for (uint32_t i = 0; i < nSprites; ++i) {
                    Sprite s;
                    s.position = vec2(r.range(0, width), r.range(0, height));
                    s.size = vec2(r.range(4, 10), r.range(4, 10));
                    s.pivot = vec2(0.5f, 0.5f);
                    s.angle = r.range(0, 3.14159f);
                    s.color = r.color() & 0xC0FFFFFFu;
                    sprites.pushBack(s);
                }

                const uint32_t nSlices = uint32_t(20000.0f * scale);
                for (uint32_t i = 0; i < nSlices; ++i) {
                    NineSlice n;
                    n.position = vec2(r.range(0, width), r.range(0, height));
                    n.size = vec2(r.range(8, 24), r.range(8, 24));
                    n.pivot = vec2(0.5f, 0.5f);
                    n.innerUv = vec4(0.25f, 0.25f, 0.75f, 0.75f);
                    n.border = vec4(3, 3, 3, 3);
                    n.color = r.color() & 0xC0FFFFFFu;
                    slices.pushBack(n);
                }
            }

            /// spriteanim 단계: 팩의 walk.anim(시트 A 하나)을 렌더러 animCount 개가 쓰고 묶음 하나에 넣음.
            bool makeAnim() {
                static bool attached = false;
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_spriteanim_yrpack, yr_gputest_spriteanim_yrpack_size)) {
                        YR_LOG("[os2dperf] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
                {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                    AssetManager assets(0);
#else
                    AssetManager assets(1);
#endif
                    assets.addLoader<Texture>();
                    assets.addLoader<SpriteSheet>();
                    assets.addLoader<SpriteAnimation>();
                    AssetReceipt<SpriteAnimation> slot;
                    assets.order<SpriteAnimation>("s/walk.anim", &slot);
                    assets.wait(slot.order());
                    if (slot.status() != AssetReceipt<SpriteAnimation>::Status::RECEIVED) {
                        YR_LOG("[os2dperf] walk.anim: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                        return false;
                    }
                    anim = slot.ref();
                }
                if (!group.setSheet(anim->sheet(0), pipe, SpriteMode::BLENDED)) { YR_LOG("[os2dperf] group sheet\n"); return false; }
                animCount = uint32_t(10000.0f * scale);
                renderers.reset(new SpriteAnimRenderer[animCount]);
                animTransforms.reset(new GroupTransform[animCount]);
                Lcg r{ 777u };
                for (uint32_t i = 0; i < animCount; ++i) {
                    SpriteAnimRenderer& a = renderers[i];
                    if (!a.setAnimation(anim, pipe, SpriteMode::BLENDED) || !a.animator.play("walk")) { YR_LOG("[os2dperf] renderer %u\n", i); return false; }
                    a.tick(uint64_t(r.range(0, 400)) * 1000000ull);   // 컷이 렌더러마다 어긋나게
                    animTransforms[i].setLocalPosition(vec2(r.range(0, width), r.range(0, height)));
                    animTransforms[i].setLocalRotation(complex(1, 0));
                    animTransforms[i].setLocalUniformScale(r.range(0.5f, 1.5f));
                    if (!group.join(&a, &animTransforms[i])) { YR_LOG("[os2dperf] join %u\n", i); return false; }
                }
                return true;
            }

            /// 타일맵 단계: 층 넷(흰 텍스처 × 층 색 반투명), 번호 1~64(1~8 은 애니 타일), 빈 칸 약 1/4.
            bool makeTiles() {
                mapSide = uint32_t(1024.0f * std::sqrt(scale));
                mapSide = yr::clamp(mapSide, 64u, 4096u);
                edits = uint32_t(1000.0f * scale);
                // 가상 텍스처 64×64 의 4×4 격자(256 타일) — 흰 1×1 텍스처를 쓰므로 uv 는 상관없음.
                static TileAnimFrame frames[8][2];
                TileAnimation anims[8];
                for (uint16_t i = 0; i < 8; ++i) {
                    frames[i][0] = TileAnimFrame{ uint16_t(1 + i), 100000000ull };
                    frames[i][1] = TileAnimFrame{ uint16_t(9 + i), 100000000ull };
                    anims[i] = TileAnimation{ uint16_t(1 + i), frames[i], 2 };
                }
                if (!tileSet.setGrid(64, 64, 4, 4, 0, 0, 16) || !tileSet.setAnimations(anims, 8)) { YR_LOG("[os2dperf] tile set\n"); return false; }
                TileMap& m = tiles.map;
                m.setCellSize(vec2(CELL, CELL));
                Array<TileCell> cells;
                cells.resize(size_t(mapSide) * mapSide);
                Lcg r{ 4242u };
                tileCount = 0;
                for (uint32_t l = 0; l < 4; ++l) {
                    if (m.addLayer(mapSide, mapSide, &tileSet, 32) != l) { YR_LOG("[os2dperf] layer %u\n", l); return false; }
                    for (TileCell& c : cells) {
                        const float v = r.next();
                        c.tile = v < 0.25f ? uint16_t(0) : uint16_t(1 + uint32_t(v * 1000.0f) % 64);
                        c.flags = uint8_t(uint32_t(v * 7919.0f) & 7u);
                        tileCount += c.tile ? 1 : 0;
                    }
                    m.layer(l).setTiles(cells.data(), uint32_t(cells.size()));
                }
                if (!tiles.build(pipe, SpriteMode::BLENDED)) { YR_LOG("[os2dperf] tile build\n"); return false; }
                const vec4 colors[4] = { vec4(0.3f, 0.6f, 0.3f, 0.9f), vec4(0.6f, 0.4f, 0.2f, 0.6f), vec4(0.2f, 0.4f, 0.8f, 0.5f), vec4(0.9f, 0.9f, 0.3f, 0.4f) };
                for (uint32_t l = 0; l < 4; ++l) {
                    if (!tiles.material(l)->setColor(colors[l])) { YR_LOG("[os2dperf] tile color %u\n", l); return false; }
                }
                camera.setLocalPosition(vec2(0, 0));
                return true;
            }

            /// 3단 단계(그라디언트·마스크·가위): 머티리얼·마스크 텍스처·가위 항목.
            bool makeEffects() {
                // 마스크: 160×90, 가운데가 밝은 둥근 알파(부드러운 값 — LINEAR).
                const uint32_t mw = 160, mh = 90;
                Array<uint8_t> px;
                px.resize(size_t(mw) * mh * 4);
                for (uint32_t y = 0; y < mh; ++y) {
                    for (uint32_t x = 0; x < mw; ++x) {
                        const float dx = (float(x) + 0.5f) / mw - 0.5f, dy = (float(y) + 0.5f) / mh - 0.5f;
                        const float v = yr::clamp(1.0f - 2.0f * std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                        uint8_t* q = px.data() + (size_t(y) * mw + x) * 4;
                        q[0] = q[1] = q[2] = 255;
                        q[3] = uint8_t(std::lround(v * 255.0f));
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = mw;
                to.height = mh;
                to.data = px.data();
                maskTex = Graphics::createTexture(to);
                if (!maskTex) { YR_LOG("[os2dperf] mask texture\n"); return false; }
                const Mask2D mask = Mask2D::fromRect(&maskTex, nullptr, AABB2D(vec2(0, 0), vec2(width, height)));
                Gradient2D g;
                g.a = vec2(0, 0);
                g.b = vec2(width, height);
                g.stopCount = 4;
                g.stops[0] = 0.0f; g.stops[1] = 0.3f; g.stops[2] = 0.7f; g.stops[3] = 1.0f;
                g.colors[0] = 0xFFFF4040u; g.colors[1] = 0xFF40FF40u; g.colors[2] = 0xFF4040FFu; g.colors[3] = 0x80FFFFFFu;
                if (!gradMat.create(pipe) || !gradMat.setGradient(&g) || !maskMat.create(pipe) || !maskMat.setMask(&mask) ||
                    !spriteMaskMat.create(pipe, SpriteMode::BLENDED) || !spriteMaskMat.setMask(&mask)) {
                    YR_LOG("[os2dperf] effect materials\n");
                    return false;
                }
                items[6].setMaterial(&gradMat);
                items[9].setMaterial(&shapeMat);
                items[7].setMaterial(&maskMat);
                items[8].setMaterial(&spriteMaskMat);
                // 가위: 16×4 격자를 화면 두 배 너비에(오른쪽 절반은 화면 밖).
                const uint32_t cw = uint32_t(width * 2.0f) / 16, ch = uint32_t(height) / 4;
                for (uint32_t i = 0; i < sprites.size(); ++i) { scissorSprites[i % SCISSOR_ITEMS].pushBack(sprites[i]); }
                for (uint32_t k = 0; k < SCISSOR_ITEMS; ++k) {
                    scissorItems[k].setMaterial(&spriteMat);
                    scissorItems[k].setScissorRect(int32_t((k % 16) * cw), int32_t((k / 16) * ch), cw - 2, ch - 2);
                }
                return true;
            }

            /// 단계 들어가기: 앞 단계 항목을 씬에서 빼고 이 단계 것을 넣음.
            void enter(uint32_t phase) {
                for (RenderItem2D<>* it : inScene) { scene.remove(it); }
                inScene.clear();
                const auto put = [&](RenderItem2D<>* it) { if (scene.add(it)) { inScene.pushBack(it); } };
                switch (phase) {
                case 0: case 1: put(&items[0]); break;
                case 2: put(&items[0]); put(&items[1]); break;
                case 3: case 4: put(&items[2]); break;
                case 5: put(&items[3]); break;
                case 6: put(&items[4]); break;
                case 7: put(&group.item); break;
                case 8: put(&items[5]); break;
                case 9: put(&items[9]); break;
                case 10: put(&items[6]); break;
                case 11: put(&items[7]); break;
                case 12: put(&items[8]); break;
                case 13:
                    for (uint32_t i = 0; i < SCISSOR_ITEMS; ++i) { put(&scissorItems[i]); }
                    break;
                case TILE_VIEW: case TILE_EDIT:
                    for (uint32_t i = 0; i < tiles.itemCount(); ++i) { put(&tiles.items()[i]); }
                    break;
                default: break;
                }
                if (phase != TILE_VIEW && phase != TILE_EDIT) { camera.setLocalPosition(vec2(0, 0)); }
                current = phase;
                draws[phase] = uint32_t(inScene.size());
            }

            /// 단계 데이터를 다시 올림(매 프레임).
            bool upload(uint32_t phase) {
                bool ok = true;
                switch (phase) {
                case 0: ok = shapeBatch[0].update(shapes.data(), uint32_t(shapes.size())); shapeBatch[0].apply(&items[0]); counts[0] = uint32_t(shapes.size()); break;
                case 1: ok = shapeBatch[0].update(sorted.data(), uint32_t(sorted.size())); shapeBatch[0].apply(&items[0]); counts[1] = uint32_t(sorted.size()); break;
                case 2:
                    ok = shapeBatch[0].update(rects.data(), uint32_t(rects.size())) && shapeBatch[1].update(ellipses.data(), uint32_t(ellipses.size()));
                    shapeBatch[0].apply(&items[0]);
                    shapeBatch[1].apply(&items[1]);
                    counts[2] = uint32_t(rects.size() + ellipses.size());
                    break;
                case 3: ok = lineBatch.update(lines.data(), uint32_t(lines.size())); lineBatch.apply(&items[2]); counts[3] = segments; break;
                case 4: ok = lineBatch.update(miters.data(), uint32_t(miters.size())); lineBatch.apply(&items[2]); counts[4] = segments; break;
                case 5: ok = polyBatch.update(polygons.data(), uint32_t(polygons.size())); polyBatch.apply(&items[3]); counts[5] = uint32_t(polygons.size()); break;
                case 6: ok = spriteBatch.update(sprites.data(), uint32_t(sprites.size())); spriteBatch.apply(&items[4]); counts[6] = uint32_t(sprites.size()); break;
                case 7:
                    for (uint32_t i = 0; i < animCount; ++i) { ok = renderers[i].tick(TICK_NS) && ok; }
                    ok = group.refresh() && ok;
                    counts[7] = animCount;
                    break;
                case 8: ok = nineBatch.update(slices.data(), uint32_t(slices.size())); nineBatch.apply(&items[5]); counts[8] = uint32_t(slices.size()); break;
                case TILE_VIEW: ok = tiles.tick(TICK_NS); counts[TILE_VIEW] = tileCount; break;
                case 9: ok = plainBatch.update(sorted.data(), uint32_t(sorted.size())); plainBatch.apply(&items[9]); counts[9] = uint32_t(sorted.size()); break;
                case 10: ok = gradBatch.update(sorted.data(), uint32_t(sorted.size())); gradBatch.apply(&items[6]); counts[10] = uint32_t(sorted.size()); break;
                case 11: ok = maskBatch.update(sorted.data(), uint32_t(sorted.size())); maskBatch.apply(&items[7]); counts[11] = uint32_t(sorted.size()); break;
                case 12: ok = spriteMaskBatch.update(sprites.data(), uint32_t(sprites.size())); spriteMaskBatch.apply(&items[8]); counts[12] = uint32_t(sprites.size()); break;
                case 13:
                    for (uint32_t k = 0; k < SCISSOR_ITEMS; ++k) {
                        ok = scissorBatches[k].update(scissorSprites[k].data(), uint32_t(scissorSprites[k].size())) && ok;
                        scissorBatches[k].apply(&scissorItems[k]);
                    }
                    counts[13] = uint32_t(sprites.size());
                    scissorCulled = yr::max(scissorCulled, view.scissorCulledCount());
                    break;
                case TILE_EDIT: {
                    TileMap& m = tiles.map;
                    for (uint32_t i = 0; i < edits; ++i) {
                        const uint32_t l = uint32_t(editRng.next() * 4.0f) % 4;
                        const uint32_t x = uint32_t(editRng.next() * float(mapSide)) % mapSide, y = uint32_t(editRng.next() * float(mapSide)) % mapSide;
                        TileCell c;
                        c.tile = uint16_t(1 + uint32_t(editRng.next() * 64.0f) % 64);
                        m.layer(l).setTile(x, y, c);
                    }
                    ok = tiles.refresh();
                    counts[TILE_EDIT] = edits;
                    break;
                }
                default: break;
                }
                return ok;
            }

            PassGraph* node = nullptr;
            float width = 0, height = 0, scale = 1;
            SpritePipeline pipe;
            ShapeMaterial shapeMat;
            PolylineMaterial lineMat;
            PolygonMaterial polyMat;
            SpriteMaterial spriteMat;
            NineSliceMaterial nineMat;
            ShapeBatch shapeBatch[2];
            PolylineBatch lineBatch;
            PolygonBatch polyBatch;
            SpriteBatch spriteBatch;
            NineSliceBatch nineBatch;
            RenderItem2D<> items[10];   // 6~8: sdf_gradient·sdf_mask·sprite_mask, 9: sdf_plain
            Array<SdfShape> shapes, sorted, rects, ellipses;
            Array<vec2> linePoints, polyPoints;
            Array<Polyline> lines, miters;
            Array<Polygon> polygons;
            Array<Sprite> sprites;
            Array<NineSlice> slices;
            uint32_t segments = 0;
            AssetRef<SpriteAnimation> anim;
            UniquePtr<SpriteAnimRenderer[]> renderers;
            UniquePtr<GroupTransform[]> animTransforms;
            SpriteAnimGroup<Affine::UNIFORM_SCALE_AFFINE> group;
            uint32_t animCount = 0;
            static constexpr float CELL = 4.0f;
            TileSet tileSet;
            TileMapRenderer tiles;
            Transform2D<> camera;
            Lcg editRng{ 999u };
            uint32_t mapSide = 0, tileCount = 0, edits = 0;
            ShapeMaterial gradMat, maskMat;
            SpriteMaterial spriteMaskMat;
            ShapeBatch gradBatch, maskBatch, plainBatch;
            SpriteBatch spriteMaskBatch;
            Texture maskTex;
            Array<Sprite> scissorSprites[SCISSOR_ITEMS];
            SpriteBatch scissorBatches[SCISSOR_ITEMS];
            RenderItem2D<> scissorItems[SCISSOR_ITEMS];
            uint32_t scissorCulled = 0;
            Array<RenderItem2D<>*> inScene;
            Scene2D<> scene;
            View2D view;
            uint32_t current = ~0u;
            bool recording = false, failed = false;
            TimePoint last;
            Array<double> uploadMs[PHASES], recordMs[PHASES], ticks[PHASES];
            uint32_t counts[PHASES] = {}, draws[PHASES] = {}, gpuSamples[PHASES] = {};
            float gpuMs[PHASES] = {};
        };
    }

    GpuTestBlock* createOs2dPerfBlock() { return new Os2dPerfBlock(); }
}
