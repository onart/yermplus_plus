// stage2d 블록(spec-53 J2D-2): 2D 장 하나에 1단 부품을 모두 쓴 장면(Transform2D 부모 잇기·회전, Sprite 둘(시트·텍스처 uv), SpriteAnim,
// NineSlice, 도형 둘(테두리·RADIAL 띠), Polyline(LINEAR 띠), Polygon(ANGULAR 띠), Text, TileMap(층 둘), Camera2D)을 왼쪽은 코드로 손으로
// 놓고, 오른쪽은 장 파일(StageScene2DContext 의 빌트인 부품, 머티리얼 애셋 .yrmat2d)로 놓아 두 절반이 바이트까지 같은지(차 0) 봅니다.
// 시트·애니·텍스처는 spriteanim 팩, 타일셋·아틀라스는 tilemap 팩, 글꼴은 textarea 팩(ta/mono)을 그대로 쓰고, 장 파일·머티리얼 애셋·
// 이 블록의 타일맵(애니 없는 타일셋 B 만 — 실제 dt 로 도는 부품이 그림을 바꾸지 않게)은 블록 안의 메모리 팩입니다(EMBED 와 같은 길).
// 9-slice 판은 늘어난 텍셀 경계가 픽셀 가운데에 떨어지지 않는 크기(가운데 4 텍셀 → 80 px, 가장자리 2 텍셀 → 6 px)라 NEAREST 의 경계 판정이
// 구현마다 달라도 같습니다. 매 프레임 도는 부품(SpriteAnim·TileMap·Camera2D)은 멈춘 애니·애니 없는 타일·반감기 0 으로 가만한 대상을 따라 dt 와 무관합니다.
// 검사: 두 절반의 모든 바이트가 같음, 그려진 픽셀이 넉넉히 있음, 장이 READY·칸 오류 0·풀·짝 수가 맞음.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/font/yr_text_layout.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "yr_gputest_spriteanim_yrpack.h"
#include "yr_gputest_tilemap_yrpack.h"
#include "yr_gputest_textarea_yrpack.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        // 장 파일. %u 넷은 카메라 대상 자리(절반 너비/2, 높이/2)와 보기 크기(절반 너비, 높이).
        const char* const STAGE_FORMAT = R"({ "stage": 1, "nodes": [
  { "key": "spr1", "parts": [ { "type": "Transform2D", "position": [40, 70], "scale": [4, 4] },
      { "type": "Sprite", "sheet": "s/a.sheet", "sprite": "a1", "material": "j2d/tint.yrmat2d" } ] },
  { "key": "spr2", "parts": [ { "type": "Transform2D", "position": [100, 40] },
      { "type": "Sprite", "texture": "s/b.tex", "uv": [0, 0, 0.5, 1], "size": [32, 32], "flipY": true, "color": [0.5, 1, 1, 1] } ] },
  { "key": "anim", "parts": [ { "type": "Transform2D", "position": [170, 70], "scale": [4, 4] },
      { "type": "SpriteAnim", "animation": "s/hero.anim", "clip": "walk", "autoplay": false, "sortPriority": 2 } ] },
  { "key": "panel", "parts": [ { "type": "Transform2D", "position": [210, 20] },
      { "type": "NineSlice", "texture": "s/a.tex", "uv": [0, 0, 0.25, 0.5], "innerUv": [0.0625, 0.125, 0.1875, 0.375], "border": [6, 6, 6, 6],
        "size": [92, 60], "material": "j2d/pixel.yrmat2d" } ] },
  { "key": "box", "parts": [ { "type": "Transform2D", "position": [60, 140] },
      { "type": "Shape", "size": [80, 50], "cornerRadius": 10, "strokeWidth": 3, "strokeColor": [1, 1, 1, 1], "color": [0.2, 0.5, 0.9, 1] } ] },
  { "key": "orb", "parts": [ { "type": "Transform2D", "position": [160, 140] },
      { "type": "Shape", "shape": "ELLIPSE", "size": [60, 50], "gradient": "RADIAL", "gradientTo": [30, 25], "gradientOffsets": [0, 1],
        "gradientColors": [[1, 0.9, 0.2, 1], [0.8, 0.1, 0.1, 1]] } ] },
  { "key": "line", "parts": [
      { "type": "Polyline", "points": [[210, 120], [250, 160], [290, 120], [300, 165]], "width": 6, "join": "ROUND", "cap": "ROUND",
        "gradient": "LINEAR", "gradientFrom": [210, 0], "gradientTo": [300, 0], "gradientOffsets": [0, 0.5, 1],
        "gradientColors": [[1, 0, 0, 1], [0, 1, 0, 1], [0, 0, 1, 1]] } ] },
  { "key": "group", "parts": [ { "type": "Transform2D", "position": [80, 240], "rotation": 0.3 } ],
    "children": [
      { "key": "poly", "parts": [ { "type": "Transform2D", "position": [10, 0] },
          { "type": "Polygon", "points": [[-40, -30], [40, -30], [50, 20], [0, 45], [-50, 20]], "color": [0.3, 0.8, 0.4, 1],
            "gradient": "ANGULAR", "gradientTo": [0.5, 0], "gradientOffsets": [0, 1], "gradientColors": [[1, 1, 1, 1], [0.1, 0.3, 0.2, 1]] } ] } ] },
  { "key": "label", "parts": [ { "type": "Transform2D", "position": [150, 215] },
      { "type": "Text", "font": "ta/mono", "text": "Stage 2D!", "size": 16, "color": [1, 1, 0.6, 1] } ] },
  { "key": "tiles", "parts": [ { "type": "Transform2D", "position": [170, 250] },
      { "type": "TileMap", "map": "j2d/level.tilemap", "sortPriority": -5 } ] },
  { "key": "focus", "parts": [ { "type": "Transform2D", "position": [%u, %u] } ] },
  { "key": "cam", "parts": [ { "type": "Camera2D", "viewSize": [%u, %u], "follow": "@focus" } ] }
] })";

        const char* const MAT_TINT = R"({ "kind": "sprite", "color": [1, 0.75, 0.5, 1], "filter": "NEAREST" })";
        const char* const MAT_PIXEL = R"({ "kind": "nineslice", "mode": "SOLID", "filter": "NEAREST" })";

        constexpr uint32_t TILES_X = 12, TILES_Y = 8;

        /// 바닥 층(모든 칸)·장식 층(몇 칸)의 번호. 타일셋 B 는 20 타일(번호 1~20).
        uint16_t groundTile(uint32_t x, uint32_t y) { return uint16_t(1 + (3 * x + 7 * y) % 20); }
        uint16_t decoTile(uint32_t x, uint32_t y) { return (x + 2 * y) % 5 == 1 ? uint16_t(1 + (x * y + 4) % 20) : uint16_t(0); }

        /// 칸 바이트(u16 번호 LE, 뒤집기, 0)의 base64.
        String cellsBase64(bool deco) {
            Array<uint8_t> raw;
            for (uint32_t y = 0; y < TILES_Y; ++y) {
                for (uint32_t x = 0; x < TILES_X; ++x) {
                    const uint16_t n = deco ? decoTile(x, y) : groundTile(x, y);
                    const uint8_t flip = deco ? uint8_t(0) : uint8_t((x + y) % 4);
                    raw.pushBack(uint8_t(n & 255)); raw.pushBack(uint8_t(n >> 8)); raw.pushBack(flip); raw.pushBack(0);
                }
            }
            static const char* const A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            String out;
            for (size_t i = 0; i < raw.size(); i += 3) {
                const uint32_t b = (uint32_t(raw[i]) << 16) | (i + 1 < raw.size() ? uint32_t(raw[i + 1]) << 8 : 0u) | (i + 2 < raw.size() ? uint32_t(raw[i + 2]) : 0u);
                out.pushBack(A[(b >> 18) & 63]);
                out.pushBack(A[(b >> 12) & 63]);
                out.pushBack(i + 1 < raw.size() ? A[(b >> 6) & 63] : '=');
                out.pushBack(i + 2 < raw.size() ? A[b & 63] : '=');
            }
            return out;
        }

        /// 0~1 RGBA → RGBA8(장 부품과 같은 반올림).
        uint32_t rgba8(float r, float g, float b, float a) {
            const float c[4] = { r, g, b, a };
            uint32_t v = 0;
            for (int k = 0; k < 4; ++k) { v |= uint32_t(c[k] * 255.0f + 0.5f) << (8 * k); }
            return v;
        }

        template<class T> bool loadAsset(AssetManager& assets, const char* path, AssetRef<T>* out) {
            AssetReceipt<T> r;
            assets.order<T>(path, &r);
            assets.wait(r.order());
            if (r.status() != AssetReceipt<T>::Status::RECEIVED) {
                YR_LOG("[stage2d] load %s: result %u detail %u\n", path, unsigned(r.result()), r.detail());
                return false;
            }
            *out = r.ref();
            return true;
        }

        class Stage2DBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~Stage2DBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (codeNode) { codeView.removeTarget(codeNode.get()); }
                if (stageNode) { stageView.removeTarget(stageNode.get()); }
                // 장의 엔티티는 다음 수거 패스에서 떨어지고, 그때 풀 칸·짝 머티리얼이 놓입니다(풀은 컴포넌트가 함께 쥠).
                stage.unload();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64 || (W & 3u) || (H & 1u)) { YR_LOG("[stage2d] size must be at least 64x64, width a multiple of 4, height even\n"); return false; }
                half = W / 2;
                if (!pipe.create()) { YR_LOG("[stage2d] SpritePipeline::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!attachPacks()) { return false; }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<SpriteSheet>();
                assets->addLoader<SpriteAnimation>();
                assets->addLoader<TileSet>();
                assets->addLoader<TileMap>();
                assets->addLoader<Font>();
                if (!buildCode() || !buildStage()) { return false; }
                codeView.addScene(&codeScene);
                stageView.addScene(&stageScene);

                UniquePtr<PassGraph>* nodes[2] = { &codeNode, &stageNode };
                View2D* views[2] = { &codeView, &stageView };
                Texture results[2];
                for (int i = 0; i < 2; ++i) {
                    RenderPassCreationOptions fo;
                    fo.width = half;
                    fo.height = H;
                    fo.color[0].format = TextureFormat::RGBA8_UNORM;
                    fo.color[0].sampledAfter = true;
                    fo.color[0].clear[0] = 24.0f / 255.0f; fo.color[0].clear[1] = 28.0f / 255.0f; fo.color[0].clear[2] = 36.0f / 255.0f; fo.color[0].clear[3] = 1.0f;
                    RenderPass fp = Graphics::createRenderPass(fo);
                    if (!fp) { YR_LOG("[stage2d] pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    *nodes[i] = makeUnique<PassGraph>(fp);
                    if (!views[i]->addTarget(nodes[i]->get(), 0, &pipe.pass(), 1)) { YR_LOG("[stage2d] addTarget\n"); return false; }
                    results[i] = fp.colorTarget(0);
                }

                ShaderModuleCreationOptions so{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                blitVs = Graphics::createShaderModule(so);
                so = { subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                PipelineCreationOptions bp;
                bp.vertexShader = &blitVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = blitVs && blitFs ? Graphics::createPipeline(bp) : Pipeline();
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[stage2d] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, codeNode.get());
                node.setPredecessor(1, stageNode.get());
                return true;
            }

            void record(RenderPass& pass) override {
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push = int32_t(half);
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[stage2d] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t diff = 0, drawn = 0, firstX = 0, firstY = 0;
                int worst = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        const uint8_t* a = p + (size_t(y) * W + x) * 4;
                        const uint8_t* b = p + (size_t(y) * W + x + half) * 4;
                        bool same = true;
                        for (int c = 0; c < 4; ++c) {
                            const int d = std::abs(int(a[c]) - int(b[c]));
                            worst = yr::max(worst, d);
                            same = same && d == 0;
                        }
                        if (!same && diff++ == 0) { firstX = x; firstY = y; }
                        drawn += (a[0] != 24 || a[1] != 28 || a[2] != 36) ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera2D>();
                const vec2 center = cam && cam->rig ? cam->rig->getCenter() : vec2(-1, -1);
                YR_LOG("[stage2d] frame %u: differing pixels %u of %u (first %u,%u, max byte diff %d), drawn %u, stage failures %u nodes %u, "
                       "transforms %u materials %u/%u, camera (%.3f, %.3f)\n", frame, diff, total, firstX, firstY, worst, drawn, stage.failures(),
                       unsigned(stage.nodeCount()), stats.transforms, stats.materialsCreated, stats.materials, center.x, center.y);
                return diff == 0 && drawn > total / 8 && stageOk;
            }

        private:
            bool attachPacks() {
                static Array<uint8_t> pack;   // 팩은 떼지 않으므로 프로그램 끝까지
                static bool attached = false;
                if (attached) { return true; }
                makePack(&pack);
                const bool ok = attachAssetPack(yr_gputest_spriteanim_yrpack, yr_gputest_spriteanim_yrpack_size) &&
                                attachAssetPack(yr_gputest_tilemap_yrpack, yr_gputest_tilemap_yrpack_size) &&
                                attachAssetPack(yr_gputest_textarea_yrpack, yr_gputest_textarea_yrpack_size) &&
                                attachAssetPack(pack.data(), pack.size());
                if (!ok) { YR_LOG("[stage2d] attachAssetPack (reason %u)\n", unsigned(lastAssetReason())); return false; }
                attached = true;
                return true;
            }

            /// 오른쪽 장과 같은 값·같은 차례로 놓는 쪽(장 부품의 마무리 훅이 하는 일을 손으로).
            bool buildCode() {
                if (!loadAsset(*assets, "s/a.sheet", &sheetA) || !loadAsset(*assets, "s/b.tex", &texB) || !loadAsset(*assets, "s/a.tex", &texA) ||
                    !loadAsset(*assets, "s/hero.anim", &hero) || !loadAsset(*assets, "ta/mono", &font) || !loadAsset(*assets, "j2d/level.tilemap", &level)) {
                    return false;
                }
                SamplerCreationOptions no;
                no.magFilter = no.minFilter = no.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(no);
                if (!nearest) { YR_LOG("[stage2d] sampler\n"); return false; }
                bool ok = true;

                // spr1: 시트 스프라이트 a1, 머티리얼 tint(색 곱·NEAREST)
                spr1T.setLocalPosition(vec2(40, 70));
                spr1T.setLocalScale(vec2(4, 4));
                {
                    Sprite s = sheetA->sprite(sheetA->find("a1"));
                    s.color = rgba8(1, 1, 1, 1);
                    ok = ok && spr1.batch.update(&s, 1);
                    spr1.batch.apply(&spr1.item);
                    ok = ok && spr1M.setColor(vec4(1, 0.75f, 0.5f, 1)) && spr1M.setTexture(sheetA->texture(), &nearest) && spr1M.create(pipe, SpriteMode::BLENDED);
                    ok = ok && placeItem(spr1.item, &spr1M, &spr1T, 0, 0.0f);
                }
                // spr2: 텍스처 uv, 크기, 위아래 뒤집기
                spr2T.setLocalPosition(vec2(100, 40));
                {
                    Sprite s;
                    s.uv = vec4(0, 0, 0.5f, 1);
                    s.pivot = vec2(0, 0);
                    s.size = vec2(32, -32);
                    s.color = rgba8(0.5f, 1, 1, 1);
                    ok = ok && spr2.batch.update(&s, 1);
                    spr2.batch.apply(&spr2.item);
                    ok = ok && spr2M.setColor(vec4(1, 1, 1, 1)) && spr2M.setTexture(texB.get(), nullptr) && spr2M.create(pipe, SpriteMode::BLENDED);
                    ok = ok && placeItem(spr2.item, &spr2M, &spr2T, 0, 0.0f);
                }
                // anim: walk 에 멈춤(첫 컷)
                animT.setLocalPosition(vec2(170, 70));
                animT.setLocalScale(vec2(4, 4));
                ok = ok && anim.setAnimation(hero, pipe, SpriteMode::BLENDED, nullptr);
                for (uint32_t i = 0; ok && i < anim.materialCountOf(); ++i) { ok = anim.material(i)->setColor(vec4(1, 1, 1, 1)); }
                if (ok) {
                    anim.setColor(rgba8(1, 1, 1, 1));
                    anim.animator.setSpeed(1.0f);
                    ok = anim.animator.play("walk");
                    anim.animator.pause();
                    ok = ok && anim.refresh() && placeItem(anim.item, nullptr, &animT, 2, 0.0f);
                }
                // panel: 텍스처 9-slice, 머티리얼 pixel(SOLID·NEAREST)
                panelT.setLocalPosition(vec2(210, 20));
                {
                    NineSlice n;
                    n.uv = vec4(0, 0, 0.25f, 0.5f);
                    n.innerUv = vec4(0.0625f, 0.125f, 0.1875f, 0.375f);
                    n.border = vec4(6, 6, 6, 6);
                    n.pivot = vec2(0, 0);
                    n.size = vec2(92, 60);
                    n.color = rgba8(1, 1, 1, 1);
                    ok = ok && panel.setSlices(&n, 1);
                    ok = ok && panelM.setColor(vec4(1, 1, 1, 1)) && panelM.setTexture(texA.get(), &nearest) && panelM.create(pipe, SpriteMode::SOLID);
                    ok = ok && placeItem(panel.item, &panelM, &panelT, 0, 0.0f);
                }
                // box: 둥근 사각형 + 테두리
                boxT.setLocalPosition(vec2(60, 140));
                {
                    SdfShape s;
                    s.kind = SdfShapeKind::ROUND_RECT;
                    s.halfSize = vec2(40, 25);
                    s.center = vec2(0, 0);
                    s.cornerRadius = 10;
                    s.strokeWidth = 3;
                    s.fillColor = rgba8(0.2f, 0.5f, 0.9f, 1);
                    s.strokeColor = rgba8(1, 1, 1, 1);
                    ok = ok && box.setShapes(&s, 1) && boxM.setColor(vec4(1, 1, 1, 1)) && boxM.create(pipe) && placeItem(box.item, &boxM, &boxT, 0, 0.0f);
                }
                // orb: 타원 + RADIAL 띠(노드만의 머티리얼)
                orbT.setLocalPosition(vec2(160, 140));
                {
                    SdfShape s;
                    s.kind = SdfShapeKind::ELLIPSE;
                    s.halfSize = vec2(30, 25);
                    s.center = vec2(0, 0);
                    s.fillColor = rgba8(1, 1, 1, 1);
                    s.strokeColor = rgba8(0, 0, 0, 1);
                    Gradient2D g;
                    g.kind = GradientKind::RADIAL;
                    g.a = vec2(0, 0);
                    g.b = vec2(30, 25);
                    g.stopCount = 2;
                    g.stops[0] = 0; g.stops[1] = 1;
                    g.colors[0] = rgba8(1, 0.9f, 0.2f, 1); g.colors[1] = rgba8(0.8f, 0.1f, 0.1f, 1);
                    ok = ok && orb.setShapes(&s, 1) && orbM.setColor(vec4(1, 1, 1, 1)) && orbM.create(pipe) && orbM.setGradient(&g) &&
                         placeItem(orb.item, &orbM, &orbT, 0, 0.0f);
                }
                // line: Transform2D 없이 월드 자리, LINEAR 띠
                {
                    const vec2 pts[4] = { vec2(210, 120), vec2(250, 160), vec2(290, 120), vec2(300, 165) };
                    Polyline l;
                    l.points = pts;
                    l.count = 4;
                    l.width = 6;
                    l.miterLimit = 4;
                    l.color = rgba8(1, 1, 1, 1);
                    l.join = LineJoin::ROUND;
                    l.cap = LineCap::ROUND;
                    Gradient2D g;
                    g.kind = GradientKind::LINEAR;
                    g.a = vec2(210, 0);
                    g.b = vec2(300, 0);
                    g.stopCount = 3;
                    g.stops[0] = 0; g.stops[1] = 0.5f; g.stops[2] = 1;
                    g.colors[0] = rgba8(1, 0, 0, 1); g.colors[1] = rgba8(0, 1, 0, 1); g.colors[2] = rgba8(0, 0, 1, 1);
                    ok = ok && line.setLines(&l, 1) && lineM.setColor(vec4(1, 1, 1, 1)) && lineM.create(pipe) && lineM.setGradient(&g) &&
                         placeItem(line.item, &lineM, nullptr, 0, 0.0f);
                }
                // group(회전) → poly: 부모에 잇고(전역 보존) 지역 값을 넣음 — 장과 같은 차례
                groupT.setLocalPosition(vec2(80, 240));
                groupT.setLocalRotation(complex::rotation(0.3f));
                polyT.setLocalPosition(vec2(10, 0));
                {
                    const vec2 position = polyT.getLocalPosition();
                    const complex rotation = polyT.getLocalRotation();
                    const vec2 scale = polyT.getLocalScale();
                    const float shear = polyT.getLocalShear();
                    ok = ok && groupT.addChild(&polyT);
                    polyT.setLocalPosition(position);
                    polyT.setLocalRotation(rotation);
                    polyT.setLocalScale(scale);
                    polyT.setLocalShear(shear);
                }
                {
                    const vec2 pts[5] = { vec2(-40, -30), vec2(40, -30), vec2(50, 20), vec2(0, 45), vec2(-50, 20) };
                    Polygon shape;
                    shape.points = pts;
                    shape.count = 5;
                    shape.color = rgba8(0.3f, 0.8f, 0.4f, 1);
                    Gradient2D g;
                    g.kind = GradientKind::ANGULAR;
                    g.a = vec2(0, 0);
                    g.b = vec2(0.5f, 0);
                    g.stopCount = 2;
                    g.stops[0] = 0; g.stops[1] = 1;
                    g.colors[0] = rgba8(1, 1, 1, 1); g.colors[1] = rgba8(0.1f, 0.3f, 0.2f, 1);
                    ok = ok && poly.setPolygons(&shape, 1) && polyM.setColor(vec4(1, 1, 1, 1)) && polyM.create(pipe) && polyM.setGradient(&g) &&
                         placeItem(poly.item, &polyM, &polyT, 0, 0.0f);
                }
                // label: 글(페이지마다 항목·머티리얼)
                labelT.setLocalPosition(vec2(150, 215));
                if (ok) {
                    const Font* fonts[1] = { font.get() };
                    TextLayoutOptions o;
                    o.fonts = fonts;
                    o.fontCount = 1;
                    o.mode = FontStrikeMode::BITMAP;
                    o.size = 16.0f;
                    o.width = 0.0f;
                    o.height = 0.0f;
                    o.horizontalAlign = TextHorizontalAlign::LEFT;
                    o.verticalAlign = TextVerticalAlign::TOP;
                    o.lineSpacing = 1.0f;
                    o.letterSpacing = 0.0f;
                    o.wrap = true;
                    o.overflow = TextOverflow::NONE;
                    TextLayout layout;
                    const char* text = "Stage 2D!";
                    ok = layout.layout(text, std::strlen(text), o) == TextLayout::Result::OK;
                    for (const GlyphQuad& q : layout.quads()) {
                        bool seen = false;
                        for (const uint16_t pg : labelPages) { seen = seen || pg == q.page; }
                        if (!seen) { labelPages.pushBack(q.page); }
                    }
                    for (const uint16_t page : labelPages) {
                        auto run = makeUnique<detail::StageTextRun>();
                        auto m = makeUnique<GlyphMaterial>();
                        ok = ok && run->run.update(layout, 0, page, nullptr, rgba8(1, 1, 0.6f, 1));
                        run->run.apply(&run->item);
                        ok = ok && m->setColor(vec4(1, 1, 1, 1)) && m->create(pipe, *font, page) && placeItem(run->item, m.get(), &labelT, 0, 0.0f);
                        labelRuns.pushBack(std::move(run));
                        labelMats.pushBack(std::move(m));
                    }
                }
                // tiles: 타일맵(층 우선순위 + sortPriority, 층 머티리얼 색 = 애셋 색 × 칸 색)
                tilesT.setLocalPosition(vec2(170, 250));
                ok = ok && tiles.setMap(level, pipe, SpriteMode::BLENDED, nullptr);
                for (uint32_t l = 0; ok && l < tiles.map.layerCount(); ++l) {
                    TileLayer& layer = tiles.map.layer(l);
                    layer.setSortPriority(int16_t(int32_t(layer.getSortPriority()) - 5));
                    ok = tiles.material(l)->setColor(vec4(1, 1, 1, 1));
                }
                ok = ok && tiles.refresh();
                for (uint32_t i = 0; ok && i < tiles.itemCount(); ++i) {
                    RenderItem2D<>& item = tiles.items()[i];
                    item.setSortBias(0.0f);
                    ok = item.setMotion(SceneMotion::DYNAMIC);
                    item.source.attachTo(&tilesT);
                    ok = ok && codeScene.add(&item);
                }
                // 카메라: focus 를 반감기 0·흔들기 없이 따라가 바로 옮김
                focusT.setLocalPosition(vec2(float(half / 2), float(H / 2)));
                rig.setViewSize(vec2(float(half), float(H)));
                rig.setZoom(1.0f, true);
                rig.setDeadZone(vec2(0, 0), vec2(0, 0));
                rig.setHalfLife(0.0f);
                rig.setBounds(AABB2D());
                rig.setPixelSnap(false);
                rig.follow(&focusT);
                rig.snap();
                codeView.camera.attachTo(&rig.transform);
                if (!ok) { YR_LOG("[stage2d] code side (%u)\n", unsigned(Graphics::lastResult())); }
                return ok;
            }

            /// 항목에 머티리얼(nullptr 이면 그대로)·정렬·움직임을 넣고 Transform 에 이어 왼쪽 씬에 올립니다.
            bool placeItem(RenderItem2D<>& item, Material* material, Transform2D<>* t, int16_t priority, float bias) {
                if (material) { item.setMaterial(material); }
                item.setSortPriority(priority);
                item.setSortBias(bias);
                if (!item.setMotion(SceneMotion::DYNAMIC)) { return false; }
                if (t) { item.source.attachTo(t); }
                return codeScene.add(&item);
            }

            /// 오른쪽: 장 파일(메모리 팩).
            bool buildStage() {
                if (!context.registerParts(registry)) { YR_LOG("[stage2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "j2d/scene.yrstage", registry)) {
                    YR_LOG("[stage2d] loadSync state %u reason %u result %u detail %u\n", unsigned(stage.state()), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                stats = context.stats();
                // Transform2D 11 개(카메라 노드에는 없음), 짝: spr1·spr2·panel·box·orb·line·poly + 글 페이지 수(SpriteAnim·TileMap 은 렌더러가 자기 것)
                const uint32_t pairs = 7u + uint32_t(labelPages.size());
                stageOk = stage.failures() == 0 && stats.transforms == 11 && stats.materials == pairs && stats.materialsCreated == pairs && stats.materialFailures == 0;
                if (!stageOk) {
                    YR_LOG("[stage2d] stage failures %u reason %u result %u, pool transforms %u materials %u/%u (want %u) failures %u\n", stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stats.transforms, stats.materialsCreated, stats.materials, pairs,
                           stats.materialFailures);
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera2D>();
                if (!cam || !cam->applyTo(stageView)) { YR_LOG("[stage2d] camera\n"); return false; }
                return true;
            }

            void makePack(Array<uint8_t>* pack) const {
                // 항목은 (타입, 경로) 순
                struct File { AssetType type; const char* path; String bytes; };
                Array<File> files;
                char stageText[8192];
                std::snprintf(stageText, sizeof(stageText), STAGE_FORMAT, half / 2, H / 2, half, H);
                files.pushBack({ AssetType::STAGE, "j2d/scene.yrstage", stageText });
                files.pushBack({ AssetType::MATERIAL_2D, "j2d/tint.yrmat2d", MAT_TINT });
                files.pushBack({ AssetType::MATERIAL_2D, "j2d/pixel.yrmat2d", MAT_PIXEL });
                String map("{ \"cell\": [10, 10], \"layers\": [\n");
                map.append("  { \"name\": \"ground\", \"tileset\": \"m/b.tileset\", \"size\": [12, 8], \"chunk\": 4, \"cells\": \"");
                map.append(cellsBase64(false));
                map.append("\" },\n  { \"name\": \"deco\", \"tileset\": \"m/b.tileset\", \"size\": [12, 8], \"priority\": 2, \"cells\": \"");
                map.append(cellsBase64(true));
                map.append("\" } ] }");
                files.pushBack({ AssetType::TILE_MAP, "j2d/level.tilemap", std::move(map) });
                for (size_t i = 0; i < files.size(); ++i) {
                    for (size_t j = i + 1; j < files.size(); ++j) {
                        const bool less = files[j].type != files[i].type ? uint32_t(files[j].type) < uint32_t(files[i].type)
                                                                         : std::strcmp(files[j].path, files[i].path) < 0;
                        if (less) { std::swap(files[i], files[j]); }
                    }
                }
                String chars("s2", 3);   // 묶음 이름 "s2" + NUL
                Array<uint32_t> pathAt;
                for (const File& f : files) { pathAt.pushBack(uint32_t(chars.size())); chars.append(f.path); chars.pushBack('\0'); }
                const uint32_t n = uint32_t(files.size());
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + n * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                size_t raw = 0;
                for (const File& f : files) { raw += f.bytes.size(); }
                pack->assign(dataAt + raw, 0);
                PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack->size(), 1, 1, n, uint32_t(chars.size()) };
                PackBundle bu{ 0, 2, 0, 1 };
                PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                size_t at = sizeof(h);
                std::memcpy(pack->data(), &h, sizeof(h));
                std::memcpy(pack->data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                std::memcpy(pack->data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                uint64_t off = 0;
                for (uint32_t i = 0; i < n; ++i) {
                    const size_t len = files[i].bytes.size();
                    const PackEntry e{ files[i].type, pathAt[i], uint32_t(std::strlen(files[i].path)), 0, off, len };
                    std::memcpy(pack->data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack->data() + dataAt + off, files[i].bytes.data(), len);
                    off += len;
                }
                std::memcpy(pack->data() + at, chars.data(), chars.size());
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            SpritePipeline pipe;
            UniquePtr<AssetManager> assets;
            // 왼쪽(코드). 항목이 머티리얼보다 먼저 소멸하도록(씬에서 빠진 뒤 머티리얼이 놓임) 머티리얼을 앞에 둠
            AssetRef<SpriteSheet> sheetA;
            AssetRef<Texture> texA, texB;
            AssetRef<SpriteAnimation> hero;
            AssetRef<Font> font;
            AssetRef<TileMap> level;
            Sampler nearest;
            SpriteMaterial spr1M, spr2M;
            NineSliceMaterial panelM;
            ShapeMaterial boxM, orbM;
            PolylineMaterial lineM;
            PolygonMaterial polyM;
            Array<UniquePtr<GlyphMaterial>> labelMats;
            Scene2D<> codeScene;
            View2D codeView;
            Transform2D<> spr1T, spr2T, animT, panelT, boxT, orbT, groupT, polyT, labelT, tilesT, focusT;
            detail::StageSpriteSlot spr1, spr2;
            SpriteAnimRenderer anim;
            NineSliceRenderer panel;
            ShapeRenderer box, orb;
            PolylineRenderer line;
            PolygonRenderer poly;
            Array<uint16_t> labelPages;
            Array<UniquePtr<detail::StageTextRun>> labelRuns;
            TileMapRenderer tiles;
            CameraRig2D rig;
            // 오른쪽(장). 소멸 순서: stage(엔티티) → 수거 → context(풀) → stageScene
            Scene2D<> stageScene;
            View2D stageView;
            StageRegistry registry;
            StageScene2DContext context{ &stageScene, &pipe };
            Stage stage;
            StageScene2DContext::Stats stats;
            bool stageOk = false;
            UniquePtr<PassGraph> codeNode, stageNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createStage2DBlock() { return new Stage2DBlock(); }
}
