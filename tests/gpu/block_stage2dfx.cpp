// stage2dfx 블록(spec-53 J2D-4): 2D 장의 패스·효과 부품 — LIT 머티리얼(.yrmat2d 빛 텍스처 키), Light2D 셋(방향·점·스폿), Lighting2D(환경광·
// HORIZON 그림자·여유 띠), 공통 칸 scissor·mask, Mask2D(돌린·늘인 노드 포함) — 을 왼쪽은 코드로 손으로 놓고 오른쪽은 장 파일로 놓아 두 절반이
// 바이트까지 같은지(차 0) 봅니다. 절반마다 G 버퍼 노드(화면 + 띠) → Lighting2D 조명 노드 → 같은 색을 빌린 앞 노드(빛 안 받는 것) 사슬입니다.
// 텍스처·글꼴·타일맵은 stage2d 블록과 같은 팩(spriteanim·textarea·tilemap)과 블록 안 메모리 팩입니다. 매 프레임 도는 것(TileMap)은 애니 없는
// 타일셋이라 dt 와 무관합니다.
// 검사: 두 절반의 모든 바이트가 같음, 그려진 픽셀이 넉넉히 있음, 장이 READY·칸 오류 0·빛 셋·Lighting2D 값이 맞음.
#if defined(YR_LIGHT2D)   // YERM_LIGHT2D 를 끄면 블록이 없음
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
        const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
  { "key": "litspr", "parts": [ { "type": "Transform2D", "position": [30, 30] },
      { "type": "Sprite", "texture": "s/b.tex", "size": [96, 96], "material": "fx/litn.yrmat2d" } ] },
  { "key": "litbox", "parts": [ { "type": "Transform2D", "position": [210, 80] },
      { "type": "Shape", "size": [110, 70], "cornerRadius": 12, "color": [0.8, 0.7, 0.5, 1], "material": "fx/litshape.yrmat2d" } ] },
  { "key": "sun", "parts": [ { "type": "Transform2D", "rotation": 0.5 },
      { "type": "Light2D", "kind": "DIRECTIONAL", "color": [1, 0.95, 0.9], "intensity": 0.5, "elevation": 0.8 } ] },
  { "key": "lamp", "parts": [ { "type": "Transform2D", "position": [140, 130] },
      { "type": "Light2D", "color": [1, 0.6, 0.3], "intensity": 1.5, "range": 220, "height": 50, "sourceRadius": 4 } ] },
  { "key": "spot", "parts": [ { "type": "Transform2D", "position": [20, 250], "rotation": -0.9 },
      { "type": "Light2D", "kind": "SPOT", "color": [0.4, 0.7, 1], "intensity": 2, "range": 300, "height": 40, "innerAngle": 0.3, "outerAngle": 0.6 } ] },
  { "key": "env", "parts": [ { "type": "Lighting2D", "ambient": [0.08, 0.08, 0.12], "shadow": "HORIZON", "heightMargin": 0.125 } ] },
  { "key": "clip", "parts": [ { "type": "Transform2D", "position": [20, 170] },
      { "type": "Sprite", "texture": "s/b.tex", "size": [120, 80], "scissor": [30, 185, 70, 40] } ] },
  { "key": "m", "parts": [ { "type": "Transform2D", "position": [170, 170] },
      { "type": "Mask2D", "texture": "s/a.tex", "size": [100, 80], "channel": "RED", "invert": true } ] },
  { "key": "masked", "parts": [ { "type": "Transform2D", "position": [170, 170] },
      { "type": "Sprite", "texture": "s/b.tex", "size": [100, 80], "mask": "@m" } ] },
  { "key": "m2", "parts": [ { "type": "Transform2D", "position": [80, 300], "rotation": 0.4, "scale": [1.5, 1] },
      { "type": "Mask2D", "texture": "s/a.tex", "size": [60, 40], "pivot": [0.5, 0.5] } ] },
  { "key": "mshape", "parts": [ { "type": "Transform2D", "position": [80, 300] },
      { "type": "Shape", "shape": "ELLIPSE", "size": [120, 70], "color": [0.9, 0.3, 0.6, 1], "mask": "@m2" } ] },
  { "key": "mtext", "parts": [ { "type": "Transform2D", "position": [150, 236] },
      { "type": "Text", "font": "ta/mono", "text": "Masked text", "size": 16, "mask": "@m" } ] },
  { "key": "m3", "parts": [ { "type": "Transform2D", "position": [200, 270] },
      { "type": "Mask2D", "texture": "s/b.tex", "size": [100, 70] } ] },
  { "key": "tiles", "parts": [ { "type": "Transform2D", "position": [190, 262] },
      { "type": "TileMap", "map": "fx/level.tilemap", "mask": "@m3", "scissor": [195, 266, 100, 60] } ] }
] })";

        const char* const MAT_LITN = R"({ "kind": "sprite", "mode": "LIT", "normalTexture": "s/a.tex", "height": 6, "specular": [0.3, 0.7] })";
        const char* const MAT_LITSHAPE = R"({ "kind": "shape", "mode": "LIT", "height": 10 })";

        constexpr uint8_t BG[3] = { 24, 28, 36 };
        constexpr uint32_t TILES_X = 12, TILES_Y = 8;

        /// 타일맵 글(층 하나, 타일셋 B 의 번호 1~20, 칸 바이트 = u16 번호 LE·뒤집기·0 의 base64).
        String levelText() {
            Array<uint8_t> raw;
            for (uint32_t y = 0; y < TILES_Y; ++y) {
                for (uint32_t x = 0; x < TILES_X; ++x) {
                    const uint16_t n = uint16_t(1 + (5 * x + 3 * y) % 20);
                    raw.pushBack(uint8_t(n & 255)); raw.pushBack(uint8_t(n >> 8)); raw.pushBack(uint8_t((x + 2 * y) % 4)); raw.pushBack(0);
                }
            }
            static const char* const A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            String out("{ \"cell\": [10, 10], \"layers\": [ { \"name\": \"g\", \"tileset\": \"m/b.tileset\", \"size\": [12, 8], \"chunk\": 4, \"cells\": \"");
            for (size_t i = 0; i < raw.size(); i += 3) {
                const uint32_t b = (uint32_t(raw[i]) << 16) | (i + 1 < raw.size() ? uint32_t(raw[i + 1]) << 8 : 0u) | (i + 2 < raw.size() ? uint32_t(raw[i + 2]) : 0u);
                out.pushBack(A[(b >> 18) & 63]);
                out.pushBack(A[(b >> 12) & 63]);
                out.pushBack(i + 1 < raw.size() ? A[(b >> 6) & 63] : '=');
                out.pushBack(i + 2 < raw.size() ? A[b & 63] : '=');
            }
            out.append("\" } ] }");
            return out;
        }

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
                YR_LOG("[stage2dfx] load %s: result %u detail %u\n", path, unsigned(r.result()), r.detail());
                return false;
            }
            *out = r.ref();
            return true;
        }

        /// 절반 하나의 사슬: G 버퍼 → 조명 → 앞(빛 안 받는 것, 조명 노드의 색을 빌려 LOAD).
        struct Half {
            Scene2D<> scene;
            View2D view;
            UniquePtr<PassGraph> gbuffer, lit, front;
            Lighting2D lighting;
            Texture result;

            ~Half() {
                lighting.clearTarget();
                lighting.setGBufferNode(nullptr);
                if (gbuffer) { view.removeTarget(gbuffer.get()); }
                if (front) { view.removeTarget(front.get()); }
            }

            bool build(SpritePipeline& pipe, uint32_t w, uint32_t h) {
                const float margin = view.getHeightMargin();
                RenderPassCreationOptions go;
                go.width = w + 2 * uint32_t(std::lround(double(w) * margin));
                go.height = h + 2 * uint32_t(std::lround(double(h) * margin));
                go.color[0].format = TextureFormat::RGBA8_UNORM;
                go.color[0].clear[0] = BG[0] / 255.0f; go.color[0].clear[1] = BG[1] / 255.0f; go.color[0].clear[2] = BG[2] / 255.0f; go.color[0].clear[3] = 0.0f;
                go.color[0].sampledAfter = true;
                go.color[1].format = TextureFormat::RGBA16_FLOAT;
                go.color[1].sampledAfter = true;
                go.color[2].format = TextureFormat::RG8_UNORM;
                go.color[2].sampledAfter = true;
                RenderPass gp = Graphics::createRenderPass(go);
                RenderPassCreationOptions lo;
                lo.width = w;
                lo.height = h;
                lo.color[0].format = TextureFormat::RGBA8_UNORM;
                lo.color[0].sampledAfter = true;
                RenderPass lp = Graphics::createRenderPass(lo);
                if (!gp || !lp) { YR_LOG("[stage2dfx] passes (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                RenderPassCreationOptions fo;
                fo.width = w;
                fo.height = h;
                fo.color[0].format = TextureFormat::RGBA8_UNORM;
                fo.color[0].load = LoadOp::LOAD;
                fo.color[0].sampledAfter = true;
                fo.color[0].shareFrom = lp;
                fo.color[0].shareIndex = 0;
                RenderPass fp = Graphics::createRenderPass(fo);
                if (!fp) { YR_LOG("[stage2dfx] front pass (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gbuffer = makeUnique<PassGraph>(gp);
                lit = makeUnique<PassGraph>(lp);
                front = makeUnique<PassGraph>(fp);
                const ScenePass gk = pipe.gbuffer();
                const bool ok = view.addScene(&scene) && view.addTarget(gbuffer.get(), 0, &gk, 1) && lighting.create() &&
                                lighting.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2)) && lighting.setTarget(lit.get(), 0) &&
                                view.addTarget(front.get(), 0, &pipe.pass(), 1);
                if (!ok) { YR_LOG("[stage2dfx] wiring (%u)\n", unsigned(Graphics::lastResult())); return false; }
                lighting.setView(&view);
                lighting.setGBufferNode(gbuffer.get());
                lit->setPredecessor(1, gbuffer.get());
                front->setPredecessor(1, lit.get());
                result = lp.colorTarget(0);
                return true;
            }
        };

        class Stage2DFxBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~Stage2DFxBlock() override {
                if (target) { target->setRecorder(nullptr); }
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
                if (W < 640 || H < 360 || (W & 3u) || (H & 1u)) { YR_LOG("[stage2dfx] size must be at least 640x360, width a multiple of 4, height even\n"); return false; }
                half = W / 2;
                if (!pipe.create()) { YR_LOG("[stage2dfx] SpritePipeline::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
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
                // 오른쪽 여유 띠는 장의 Lighting2D 가 정하므로 장을 먼저 놓고 노드를 만듦
                if (!buildStage() || !code.build(pipe, half, H) || !right.build(pipe, half, H) || !buildCode()) { return false; }
                const auto env = stage.find(StageKey("env")).getComponent<StageLighting2D, NEVER, 0, Reap::MarkCompact>();
                if (!env || !env->applyTo(right.lighting, right.view)) { YR_LOG("[stage2dfx] Lighting2D applyTo\n"); return false; }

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
                const Texture* list[2] = { &code.result, &right.result };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[stage2dfx] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, code.front.get());
                node.setPredecessor(1, right.front.get());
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
                    YR_LOG("[stage2dfx] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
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
                        drawn += (a[0] != BG[0] || a[1] != BG[1] || a[2] != BG[2]) ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                YR_LOG("[stage2dfx] frame %u: differing pixels %u of %u (first %u,%u, max byte diff %d), drawn %u, stage failures %u nodes %u, "
                       "materials %u/%u, lights %u/%u\n", frame, diff, total, firstX, firstY, worst, drawn, stage.failures(), unsigned(stage.nodeCount()),
                       stats.materialsCreated, stats.materials, code.lighting.lightCount(), right.lighting.lightCount());
                return diff == 0 && drawn > total / 8 && stageOk && right.lighting.lightCount() == 3;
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
                if (!ok) { YR_LOG("[stage2dfx] attachAssetPack (reason %u)\n", unsigned(lastAssetReason())); return false; }
                attached = true;
                return true;
            }

            /// 마스크(장의 StageMask2D::build 와 같은 식): 사각은 노드 지역의 (−pivot × size)–((1 − pivot) × size).
            static bool makeMask(const Texture* t, const Transform2D<>& node, vec2 size, vec2 pivot, MaskChannel channel, bool invert, Mask2D* out) {
                cmat3 toLocal;
                if (!node.getGlobalTransform().affineInverse2D(&toLocal)) { return false; }
                Mask2D m;
                m.texture = t;
                m.channel = channel;
                m.invert = invert;
                m.worldToMask = cmat3::scale2D(1.0f / size.x, 1.0f / size.y) * cmat3::translate2D(pivot.x * size.x, pivot.y * size.y) * toLocal;
                *out = m;
                return m.isValid();
            }

            /// 왼쪽: 장과 같은 값을 손으로(부품의 마무리 훅·mask 칸이 하는 일).
            bool buildCode() {
                if (!loadAsset(*assets, "s/b.tex", &texB) || !loadAsset(*assets, "s/a.tex", &texA) || !loadAsset(*assets, "ta/mono", &font) ||
                    !loadAsset(*assets, "fx/level.tilemap", &level)) {
                    return false;
                }
                Scene2D<>& scene = code.scene;
                bool ok = true;
                const auto place = [&](RenderItem2D<>& item, Material* material, Transform2D<>* t) {
                    item.setMaterial(material);
                    item.setSortPriority(0);
                    item.setSortBias(0.0f);
                    if (!item.setMotion(SceneMotion::DYNAMIC)) { return false; }
                    if (t) { item.source.attachTo(t); }
                    return scene.add(&item);
                };
                // litspr: LIT 스프라이트 + 법선 텍스처(s/a.tex), 높이 6, 정반사 (0.3, 0.7)
                litSprT.setLocalPosition(vec2(30, 30));
                {
                    Sprite s;
                    s.pivot = vec2(0, 0);
                    s.size = vec2(96, 96);
                    s.color = rgba8(1, 1, 1, 1);
                    ok = ok && litSpr.batch.update(&s, 1);
                    litSpr.batch.apply(&litSpr.item);
                    ok = ok && litSprM.setColor(vec4(1, 1, 1, 1)) && litSprM.setTexture(texB.get(), nullptr) && litSprM.create(pipe, SpriteMode::LIT) &&
                         litSprM.setHeight(6.0f, 1.0f) && litSprM.setSpecular(0.3f, 0.7f) && litSprM.setLightTextures(texA.get(), nullptr, nullptr);
                    ok = ok && place(litSpr.item, &litSprM, &litSprT);
                }
                // litbox: LIT 둥근 사각형, 높이 10
                litBoxT.setLocalPosition(vec2(210, 80));
                {
                    SdfShape s;
                    s.kind = SdfShapeKind::ROUND_RECT;
                    s.halfSize = vec2(55, 35);
                    s.center = vec2(0, 0);
                    s.cornerRadius = 12;
                    s.fillColor = rgba8(0.8f, 0.7f, 0.5f, 1);
                    s.strokeColor = rgba8(0, 0, 0, 1);
                    ok = ok && litBox.setShapes(&s, 1) && litBoxM.setColor(vec4(1, 1, 1, 1)) && litBoxM.create(pipe) && litBoxM.setLit(true) &&
                         litBoxM.setHeight(10.0f) && litBoxM.setSpecular(0.5f, 0.04f) && place(litBox.item, &litBoxM, &litBoxT);
                }
                // 빛 셋(노드 Transform2D 에 붙임)
                sunT.setLocalRotation(complex::rotation(0.5f));
                lampT.setLocalPosition(vec2(140, 130));
                spotT.setLocalPosition(vec2(20, 250));
                spotT.setLocalRotation(complex::rotation(-0.9f));
                {
                    struct L { SceneLight2D<>* light; Transform2D<>* t; LightType type; vec3 color; float intensity, range, height, inner, outer, elevation, radius; };
                    const L lights[3] = {
                        { &sun, &sunT, LightType::DIRECTIONAL, vec3(1, 0.95f, 0.9f), 0.5f, 256.0f, 64.0f, 0.0f, 0.785398163f, 0.8f, 0.0f },
                        { &lamp, &lampT, LightType::POINT, vec3(1, 0.6f, 0.3f), 1.5f, 220.0f, 50.0f, 0.0f, 0.785398163f, 0.785398163f, 4.0f },
                        { &spot, &spotT, LightType::SPOT, vec3(0.4f, 0.7f, 1), 2.0f, 300.0f, 40.0f, 0.3f, 0.6f, 0.785398163f, 0.0f },
                    };
                    for (const L& l : lights) {
                        ok = ok && l.light->setType(l.type) && l.light->setColor(l.color) && l.light->setIntensity(l.intensity) && l.light->setRange(l.range) &&
                             l.light->setHeight(l.height) && l.light->setSpotAngles(l.inner, l.outer) && l.light->setElevation(l.elevation) &&
                             l.light->setSourceRadius(l.radius);
                        if (ok) {
                            l.light->setCastShadow(true);
                            l.light->source.attachTo(l.t);
                            ok = scene.addLight(l.light);
                        }
                    }
                }
                ok = ok && code.lighting.setAmbient(vec3(0.08f, 0.08f, 0.12f)) && code.lighting.setShadowMode(Shadow2DMode::HORIZON) && code.view.setHeightMargin(0.125f);
                // clip: 가위
                clipT.setLocalPosition(vec2(20, 170));
                {
                    Sprite s;
                    s.pivot = vec2(0, 0);
                    s.size = vec2(120, 80);
                    s.color = rgba8(1, 1, 1, 1);
                    ok = ok && clip.batch.update(&s, 1);
                    clip.batch.apply(&clip.item);
                    clip.item.setScissorRect(30, 185, 70, 40);
                    ok = ok && clipM.setColor(vec4(1, 1, 1, 1)) && clipM.setTexture(texB.get(), nullptr) && clipM.create(pipe, SpriteMode::BLENDED);
                    ok = ok && place(clip.item, &clipM, &clipT);
                }
                // 마스크 노드 셋
                mT.setLocalPosition(vec2(170, 170));
                m2T.setLocalPosition(vec2(80, 300));
                m2T.setLocalRotation(complex::rotation(0.4f));
                m2T.setLocalScale(vec2(1.5f, 1));
                m3T.setLocalPosition(vec2(200, 270));
                Mask2D mask1, mask2, mask3;
                ok = ok && makeMask(texA.get(), mT, vec2(100, 80), vec2(0, 0), MaskChannel::RED, true, &mask1) &&
                     makeMask(texA.get(), m2T, vec2(60, 40), vec2(0.5f, 0.5f), MaskChannel::ALPHA, false, &mask2) &&
                     makeMask(texB.get(), m3T, vec2(100, 70), vec2(0, 0), MaskChannel::ALPHA, false, &mask3);
                // masked: 스프라이트만의 머티리얼에 mask1
                maskedT.setLocalPosition(vec2(170, 170));
                {
                    Sprite s;
                    s.pivot = vec2(0, 0);
                    s.size = vec2(100, 80);
                    s.color = rgba8(1, 1, 1, 1);
                    ok = ok && masked.batch.update(&s, 1);
                    masked.batch.apply(&masked.item);
                    ok = ok && maskedM.setColor(vec4(1, 1, 1, 1)) && maskedM.setTexture(texB.get(), nullptr) && maskedM.create(pipe, SpriteMode::BLENDED) &&
                         maskedM.setMask(&mask1);
                    ok = ok && place(masked.item, &maskedM, &maskedT);
                }
                // mshape: 타원 + 돌린·늘인 mask2
                mshapeT.setLocalPosition(vec2(80, 300));
                {
                    SdfShape s;
                    s.kind = SdfShapeKind::ELLIPSE;
                    s.halfSize = vec2(60, 35);
                    s.center = vec2(0, 0);
                    s.fillColor = rgba8(0.9f, 0.3f, 0.6f, 1);
                    s.strokeColor = rgba8(0, 0, 0, 1);
                    ok = ok && mshape.setShapes(&s, 1) && mshapeM.setColor(vec4(1, 1, 1, 1)) && mshapeM.create(pipe) && mshapeM.setMask(&mask2) &&
                         place(mshape.item, &mshapeM, &mshapeT);
                }
                // mtext: 글 페이지마다 mask1
                mtextT.setLocalPosition(vec2(150, 236));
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
                    const char* text = "Masked text";
                    ok = layout.layout(text, std::strlen(text), o) == TextLayout::Result::OK;
                    for (const GlyphQuad& q : layout.quads()) {
                        bool seen = false;
                        for (const uint16_t pg : textPages) { seen = seen || pg == q.page; }
                        if (!seen) { textPages.pushBack(q.page); }
                    }
                    for (const uint16_t page : textPages) {
                        auto run = makeUnique<detail::StageTextRun>();
                        auto m = makeUnique<GlyphMaterial>();
                        ok = ok && run->run.update(layout, 0, page, nullptr, rgba8(1, 1, 1, 1));
                        run->run.apply(&run->item);
                        ok = ok && m->setColor(vec4(1, 1, 1, 1)) && m->create(pipe, *font, page) && m->setMask(&mask1) && place(run->item, m.get(), &mtextT);
                        textRuns.pushBack(std::move(run));
                        textMats.pushBack(std::move(m));
                    }
                }
                // tiles: 층 머티리얼마다 mask3, 렌더러 가위
                tilesT.setLocalPosition(vec2(190, 262));
                ok = ok && tiles.setMap(level, pipe, SpriteMode::BLENDED, nullptr);
                for (uint32_t l = 0; ok && l < tiles.map.layerCount(); ++l) { ok = tiles.material(l)->setColor(vec4(1, 1, 1, 1)) && tiles.material(l)->setMask(&mask3); }
                tiles.setScissorRect(195, 266, 100, 60);
                ok = ok && tiles.refresh();
                for (uint32_t i = 0; ok && i < tiles.itemCount(); ++i) {
                    RenderItem2D<>& item = tiles.items()[i];
                    item.setSortBias(0.0f);
                    ok = item.setMotion(SceneMotion::DYNAMIC);
                    item.source.attachTo(&tilesT);
                    ok = ok && scene.add(&item);
                }
                if (!ok) { YR_LOG("[stage2dfx] code side (%u)\n", unsigned(Graphics::lastResult())); }
                return ok;
            }

            /// 오른쪽: 장 파일(메모리 팩).
            bool buildStage() {
                if (!context.registerParts(registry)) { YR_LOG("[stage2dfx] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "fx/scene.yrstage", registry)) {
                    YR_LOG("[stage2dfx] loadSync state %u reason %u result %u detail %u\n", unsigned(stage.state()), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                stats = context.stats();
                const auto env = stage.find(StageKey("env")).getComponent<StageLighting2D, NEVER, 0, Reap::MarkCompact>();
                const auto lamp2 = stage.find(StageKey("lamp")).getComponent<StageLight2D, NEVER, 0, Reap::MarkCompact>();
                stageOk = stage.failures() == 0 && stats.materialFailures == 0 && env && env->shadow == Shadow2DMode::HORIZON && lamp2 && lamp2->light &&
                          lamp2->light->getSourceRadius() == 4.0f;
                if (!stageOk) {
                    YR_LOG("[stage2dfx] stage failures %u reason %u result %u, materials %u/%u failures %u\n", stage.failures(), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), stats.materialsCreated, stats.materials, stats.materialFailures);
                }
                // 여유 띠를 먼저(오른쪽 G 버퍼 크기)
                if (!env || !right.view.setHeightMargin(env->heightMargin)) { YR_LOG("[stage2dfx] heightMargin\n"); return false; }
                return true;
            }

            void makePack(Array<uint8_t>* pack) const {
                struct File { AssetType type; const char* path; String bytes; };
                Array<File> files;
                files.pushBack({ AssetType::STAGE, "fx/scene.yrstage", STAGE_TEXT });
                files.pushBack({ AssetType::MATERIAL_2D, "fx/litn.yrmat2d", MAT_LITN });
                files.pushBack({ AssetType::MATERIAL_2D, "fx/litshape.yrmat2d", MAT_LITSHAPE });
                files.pushBack({ AssetType::TILE_MAP, "fx/level.tilemap", levelText() });
                for (size_t i = 0; i < files.size(); ++i) {
                    for (size_t j = i + 1; j < files.size(); ++j) {
                        const bool less = files[j].type != files[i].type ? uint32_t(files[j].type) < uint32_t(files[i].type)
                                                                         : std::strcmp(files[j].path, files[i].path) < 0;
                        if (less) { std::swap(files[i], files[j]); }
                    }
                }
                String chars("fx", 3);   // 묶음 이름 "fx" + NUL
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
            // 왼쪽(코드). 머티리얼을 항목보다 앞에(항목이 먼저 소멸해 씬에서 빠진 뒤 머티리얼이 놓임), 빛은 씬보다 뒤(먼저 소멸해 씬에서 빠짐)
            AssetRef<Texture> texA, texB;
            AssetRef<Font> font;
            AssetRef<TileMap> level;
            SpriteMaterial litSprM, clipM, maskedM;
            ShapeMaterial litBoxM, mshapeM;
            Array<UniquePtr<GlyphMaterial>> textMats;
            Half code;
            Transform2D<> litSprT, litBoxT, sunT, lampT, spotT, clipT, mT, m2T, m3T, maskedT, mshapeT, mtextT, tilesT;
            SceneLight2D<> sun, lamp, spot;
            detail::StageSpriteSlot litSpr, clip, masked;
            ShapeRenderer litBox, mshape;
            Array<uint16_t> textPages;
            Array<UniquePtr<detail::StageTextRun>> textRuns;
            TileMapRenderer tiles;
            // 오른쪽(장). 소멸 순서: stage(엔티티) → 수거 → context(풀) → right(씬)
            Half right;
            StageRegistry registry;
            StageScene2DContext context{ &right.scene, &pipe };
            Stage stage;
            StageScene2DContext::Stats stats;
            bool stageOk = false;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createStage2DFxBlock() { return new Stage2DFxBlock(); }
}
#endif // YR_LIGHT2D
