// gbuffer·gbuffer_tm 블록(spec-06f S7b): 빌트인 lit 의 G 버퍼 쓰기 종류(LitPipeline::gbuffer)를 첨부 넷 + 깊이의 보통 패스에 그리고
// 첨부마다 CPU 기준과 비교합니다(yr_lit.h 머리말 "G 버퍼"). gbuffer 는 LitOutput::HDR, gbuffer_tm 은 TONEMAPPED 입니다.
// 장면: 직교 카메라(원점, +Z)가 z = 5 의 16×9 칸 격자를 봅니다. 칸마다 화면을 보는 사각형 하나이고, 정점 법선은 칸마다 다른 단위 벡터
//   (축 여섯 + 피보나치 구 — 팔면체 접힘 쪽 포함, 기하와 무관), uv 는 칸 텍셀 가운데(NEAREST)라 기본색·금속도·거칠기·방출이 칸마다 다릅니다.
//   칸 20 에는 BLENDED 머티리얼, 칸 21 에는 조각 셰이더를 바꾼 SOLID(forward 전용 종류로 감)를 두어 G 버퍼에 그려지지 않아야 합니다.
// 검사(칸 가운데 픽셀): 첨부 1 sRGB 왕복 ±1·A 255, 첨부 2 팔면체 법선 각 오차 ≤ 0.0025 rad·거칠기 ±1, 첨부 3 금속도 6비트 ±1·모델 0·방출
//   (TONEMAPPED sqrt 인코딩 ±1 / HDR 0), 첨부 0(HDR: 환경광 + 방출, 상대·절대 4e-3 + 텍스처 sRGB 풀기 0.6 바이트 / TONEMAPPED: 지운 값 그대로), 칸 20·21 은 모든 첨부가
//   배경(칸 사이 픽셀)과 같음. 첨부 0 은 틀이 찍고(백엔드끼리 비교), 1~3 은 블록이 프레임 1 에 복사해 프레임 2 에 읽습니다.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/math/yr_projection.h"
#include "scene/lit_frag_yrsh.h"
#include "scene/lit_tonemap_frag_yrsh.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace yr {
    namespace {
        class GBufferBlock final : public GpuTestBlock {
        public:
            static constexpr uint32_t COLS = 16, ROWS = 9, TILES = COLS * ROWS;
            static constexpr uint32_t BLENDED_TILE = 20, CUSTOM_TILE = 21;
            static constexpr float EMISSIVE = 6.0f;

            explicit GBufferBlock(LitOutput o) : output(o) {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setProjectionMatrix(orthographic<cmat4>(0.0f, float(COLS), 0.0f, float(ROWS), 0.1f, 20.0f, ClipConvention::STANDARD));
                scene.setAmbient(sky, ground);
                for (uint32_t i = 0; i < 3; ++i) { readers[i] = { this, i + 1 }; }
            }
            ~GBufferBlock() override {
                if (target) { view.removeTarget(target); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = output == LitOutput::HDR ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
                po.color[1].format = TextureFormat::RGBA8_SRGB;
                po.color[2].format = TextureFormat::RGBA8_UNORM;
                po.color[3].format = TextureFormat::RGBA8_UNORM;
                const float clear[4][4] = { { 0.1f, 0.2f, 0.3f, 1.0f }, { 0.25f, 0.5f, 0.75f, 1.0f }, { 0.6f, 0.4f, 0.2f, 0.8f }, { 0.3f, 0.7f, 0.1f, 0.5f } };
                for (uint32_t i = 0; i < 4; ++i) {
                    std::memcpy(po.color[i].clear, clear[i], sizeof(clear[i]));
                    po.color[i].copySource = true;
                }
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.copySource = true;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 160 || H < 90) { YR_LOG("[gbuffer] size must be at least 160x90\n"); return false; }
                if (output == LitOutput::HDR && !Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET)) {
                    YR_LOG("[gbuffer] RGBA16_FLOAT color target unsupported\n");
                    return false;
                }
                if (!build()) { return false; }
                for (uint32_t i = 1; i < 4; ++i) {
                    copies[i - 1] = Graphics::createColorCopyTarget(node.getPass(), i, CopyTargetKind::BUFFER);
                    if (!copies[i - 1]) { YR_LOG("[gbuffer] copy target %u (%u)\n", i, unsigned(Graphics::lastResult())); return false; }
                }
                return true;
            }

            void update(uint32_t frame) override {
                if (frame == 1) {
                    for (uint32_t i = 1; i < 4; ++i) { target->copyColorAfter(i, copies[i - 1]); }
                }
                else if (frame == 2) {   // 프레임 1 의 제출 뒤라 그 복사가 들어 있음
                    for (uint32_t i = 0; i < 3; ++i) {
                        ++pending;
                        Graphics::readback(copies[i], onReadback, &readers[i]);
                    }
                }
            }

            bool check(uint32_t, const ReadbackResult& color) override { return checkTarget(0, color); }
            bool busy() const override { return pending > 0; }
            bool passed() const override {
                if (checkedTargets != 3) { YR_LOG("[gbuffer] attachments 1..3 checked %u of 3 (needs at least 2 frames)\n", checkedTargets); return false; }
                return auxOk;
            }

        private:
            struct Reader { GBufferBlock* self; uint32_t index; };

            LitOutput output;
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, itemT, blendedT, customT;
            LitPipeline lit;
            LitMaterial mat, blendedMat, customMat;
            ShaderModule customFragment;
            Texture baseTex, mrTex, emissiveTex;
            Sampler nearest;
            Mesh tilesMesh, blendedMesh, customMesh;
            RenderItem3D<> item, blendedItem, customItem;
            CopyTarget copies[3];
            Reader readers[3];
            uint32_t pending = 0, checkedTargets = 0;
            bool auxOk = true;
            vec3 normals[TILES];
            uint8_t baseBytes[TILES * 4], mrBytes[TILES * 4], emissiveBytes[TILES * 4];
            const vec3 sky = vec3(0.3f, 0.35f, 0.45f), ground = vec3(0.12f, 0.08f, 0.05f);

            static float decodeSrgb(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

            /// gbuffer.glsl 의 yrGBufferDecodeNormal 과 같은 식.
            static vec3 decodeNormal(const uint8_t* b) {
                const float px = float((uint32_t(b[0]) << 4) | (b[2] >> 4)) / 4095.0f * 2.0f - 1.0f;
                const float py = float((uint32_t(b[1]) << 4) | (b[2] & 15u)) / 4095.0f * 2.0f - 1.0f;
                vec3 n(px, py, 1.0f - std::abs(px) - std::abs(py));
                if (n.z < 0.0f) {
                    const float ox = n.x, oy = n.y;
                    n.x = (1.0f - std::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
                    n.y = (1.0f - std::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
                }
                return n / n.length();
            }

            /// 칸 t(행 r 은 아래에서부터) 가운데 픽셀.
            void tilePixel(uint32_t t, uint32_t* x, uint32_t* y) const {
                const uint32_t c = t % COLS, r = t / COLS;
                *x = uint32_t((float(c) + 0.5f) / COLS * W);
                *y = uint32_t((1.0f - (float(r) + 0.5f) / ROWS) * H);
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                Reader* q = static_cast<Reader*>(user);
                --q->self->pending;
                if (r.result != GfxResult::OK || !r.data) {
                    YR_LOG("[gbuffer] readback attachment %u failed (%u)\n", q->index, unsigned(r.result));
                    q->self->auxOk = false;
                    return;
                }
                ++q->self->checkedTargets;
                if (!q->self->checkTarget(q->index, r)) { q->self->auxOk = false; }
            }

            bool checkTarget(uint32_t a, const ReadbackResult& img) const {
                const TextureFormat want = a == 0 ? (output == LitOutput::HDR ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB)
                                         : a == 1 ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNORM;
                if (img.format != want || img.width != W || img.height != H) {
                    YR_LOG("[gbuffer] attachment %u: format %u size %ux%u\n", a, unsigned(img.format), img.width, img.height);
                    return false;
                }
                const bool half = img.format == TextureFormat::RGBA16_FLOAT;
                const size_t texel = half ? 8 : 4;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                auto at = [&](uint32_t x, uint32_t y) { return pix + (size_t(y) * W + x) * texel; };
                auto halfAt = [&](uint32_t x, uint32_t y, int c) {
                    uint16_t h; std::memcpy(&h, at(x, y) + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                const uint8_t* bg = at(1, 1);   // 칸 밖(지운 값)
                int fails = 0;
                float worstAngle = 0.0f, worstRel = 0.0f;
                int worstByte = 0;
                for (uint32_t t = 0; t < TILES; ++t) {
                    uint32_t x, y;
                    tilePixel(t, &x, &y);
                    const uint8_t* p = at(x, y);
                    char why[160] = {};
                    if (t == BLENDED_TILE || t == CUSTOM_TILE || (a == 0 && output == LitOutput::TONEMAPPED)) {
                        if (std::memcmp(p, bg, texel) != 0) {
                            std::snprintf(why, sizeof(why), "not background: bytes %u %u %u %u vs %u %u %u %u", p[0], p[1], p[2], p[3], bg[0], bg[1], bg[2], bg[3]);
                        }
                    }
                    else if (a == 0) {
                        const vec3 n = normals[t];
                        const float w = n.y * 0.5f + 0.5f;
                        float worst = 0.0f;
                        for (int c = 0; c < 3; ++c) {
                            const float bb = baseBytes[t * 4 + c], eb = emissiveBytes[t * 4 + c];
                            const float base = decodeSrgb(bb / 255.0f);
                            const float amb = ground.entry[c] * (1.0f - w) + sky.entry[c] * w;
                            const float e = EMISSIVE * decodeSrgb(eb / 255.0f);
                            const float want = amb * base + e, got = halfAt(x, y, c);
                            // 하드웨어 sRGB 텍스처 풀기가 바이트로 ±0.2 쯤 어긋남(Vulkan 실측) → 풀기 0.6 바이트 + half·계산 4e-3
                            const float decodeTol = 0.5f * (amb * (decodeSrgb(std::min(bb + 0.6f, 255.0f) / 255.0f) - decodeSrgb(std::max(bb - 0.6f, 0.0f) / 255.0f))
                                + EMISSIVE * (decodeSrgb(std::min(eb + 0.6f, 255.0f) / 255.0f) - decodeSrgb(std::max(eb - 0.6f, 0.0f) / 255.0f)));
                            const float err = std::abs(got - want) / (4e-3f + 4e-3f * std::abs(want) + decodeTol);
                            worst = std::max(worst, err);
                        }
                        worstRel = std::max(worstRel, worst);
                        if (worst > 1.0f || halfAt(x, y, 3) != 1.0f) { std::snprintf(why, sizeof(why), "accumulation off by %.3g of tolerance, a %g", worst, halfAt(x, y, 3)); }
                    }
                    else if (a == 1) {
                        int d = 0;
                        for (int c = 0; c < 3; ++c) { d = std::max(d, std::abs(int(p[c]) - int(baseBytes[t * 4 + c]))); }
                        worstByte = std::max(worstByte, d);
                        if (d > 1 || p[3] != 255) { std::snprintf(why, sizeof(why), "base %u %u %u %u vs %u %u %u", p[0], p[1], p[2], p[3], baseBytes[t * 4], baseBytes[t * 4 + 1], baseBytes[t * 4 + 2]); }
                    }
                    else if (a == 2) {
                        const vec3 n = decodeNormal(p);
                        const float ang = std::acos(std::min(1.0f, std::max(-1.0f, n.dot(normals[t]))));
                        worstAngle = std::max(worstAngle, ang);
                        const int rough = int(std::lround(std::min(std::max(mrBytes[t * 4 + 1] / 255.0f, 0.045f), 1.0f) * 255.0f));
                        if (ang > 0.0025f || std::abs(int(p[3]) - rough) > 1) {
                            std::snprintf(why, sizeof(why), "normal error %.5f rad (%g %g %g), roughness %u vs %d", ang, normals[t].x, normals[t].y, normals[t].z, p[3], rough);
                        }
                    }
                    else {
                        const int metal = int(std::lround(mrBytes[t * 4 + 2] / 255.0f * 63.0f));
                        int d = std::abs(int(p[0] >> 2) - metal);
                        bool ok = d <= 1 && (p[0] & 3u) == 0;
                        for (int c = 0; c < 3; ++c) {
                            int want = 0;
                            if (output == LitOutput::TONEMAPPED) {
                                const float e = EMISSIVE * decodeSrgb(emissiveBytes[t * 4 + c] / 255.0f);
                                want = int(std::lround(std::sqrt(std::min(e / 8.0f, 1.0f)) * 255.0f));
                            }
                            const int dc = std::abs(int(p[1 + c]) - want);
                            d = std::max(d, dc);
                            ok = ok && dc <= 1;
                        }
                        worstByte = std::max(worstByte, d);
                        if (!ok) { std::snprintf(why, sizeof(why), "material %u %u %u %u (metal %d)", p[0], p[1], p[2], p[3], metal); }
                    }
                    if (why[0]) {
                        if (fails < 8) { YR_LOG("[gbuffer] attachment %u tile %u (%u,%u): %s\n", a, t, x, y, why); }
                        ++fails;
                    }
                }
                YR_LOG("[gbuffer] attachment %u (%s): %d failing tiles, worst byte %d, worst normal %.5f rad, worst accumulation %.3g of tolerance\n",
                    a, output == LitOutput::HDR ? "HDR" : "TONEMAPPED", fails, worstByte, worstAngle, worstRel);
                return fails == 0;
            }

            static Mesh quads(const std::vector<uint32_t>& tiles, const vec3* normals, const vec2* uvs) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                std::vector<V> vtx;
                std::vector<uint16_t> idx;
                for (uint32_t t : tiles) {
                    const float cx = float(t % COLS) + 0.5f, cy = float(t / COLS) + 0.5f;
                    // u = +Y, v = +X → (b − a) × (c − a) = -Z(카메라 쪽)
                    const float corner[4][2] = { { cx - 0.4f, cy - 0.4f }, { cx - 0.4f, cy + 0.4f }, { cx + 0.4f, cy + 0.4f }, { cx + 0.4f, cy - 0.4f } };
                    const uint16_t b = uint16_t(vtx.size());
                    for (int i = 0; i < 4; ++i) {
                        vtx.push_back({ corner[i][0], corner[i][1], 5.0f, normals[t].x, normals[t].y, normals[t].z, uvs[t].x, uvs[t].y, 0, 0, 0, 1 });
                    }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, Material* material) {
                it.setLocalAABB(AABB3D(vec4(0, 0, 4.9f, 0), vec4(float(COLS), float(ROWS), 5.1f, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            Texture texture(const uint8_t* data, TextureFormat format) {
                TextureCreationOptions to;
                to.format = format;
                to.width = COLS;
                to.height = ROWS;
                to.data = data;
                return Graphics::createTexture(to);
            }

            bool build() {
                // 법선: 축 여섯 + 피보나치 구(칸 20·21 은 쓰지 않지만 채움)
                const vec3 axes[6] = { vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1) };
                for (uint32_t t = 0; t < TILES; ++t) {
                    if (t < 6) { normals[t] = axes[t]; continue; }
                    const float k = float(t - 6) + 0.5f, z = 1.0f - 2.0f * k / float(TILES - 6), r = std::sqrt(std::max(0.0f, 1.0f - z * z));
                    const float phi = k * 2.39996323f;
                    normals[t] = vec3(r * std::cos(phi), r * std::sin(phi), z);
                }
                vec2 uvs[TILES];
                for (uint32_t t = 0; t < TILES; ++t) {
                    const uint32_t c = t % COLS, r = t / COLS;
                    uvs[t] = vec2((float(c) + 0.5f) / COLS, (float(r) + 0.5f) / ROWS);   // 텍셀 t = 데이터 행 r, 열 c
                    baseBytes[t * 4 + 0] = uint8_t((t * 37u) % 256u);
                    baseBytes[t * 4 + 1] = uint8_t((t * 91u + 40u) % 256u);
                    baseBytes[t * 4 + 2] = uint8_t((t * 53u + 90u) % 256u);
                    baseBytes[t * 4 + 3] = 255;
                    mrBytes[t * 4 + 0] = 255;
                    mrBytes[t * 4 + 1] = uint8_t(20u + (t * 29u) % 236u);   // 거칠기
                    mrBytes[t * 4 + 2] = uint8_t((t * 67u) % 256u);         // 금속도
                    mrBytes[t * 4 + 3] = 255;
                    const bool glow = t % 3 == 0;
                    emissiveBytes[t * 4 + 0] = glow ? uint8_t((t * 13u) % 256u) : 0;
                    emissiveBytes[t * 4 + 1] = glow ? uint8_t((t * 71u) % 256u) : 0;
                    emissiveBytes[t * 4 + 2] = glow ? uint8_t((t * 101u) % 256u) : 0;
                    emissiveBytes[t * 4 + 3] = 255;
                }
                baseTex = texture(baseBytes, TextureFormat::RGBA8_SRGB);
                mrTex = texture(mrBytes, TextureFormat::RGBA8_UNORM);
                emissiveTex = texture(emissiveBytes, TextureFormat::RGBA8_SRGB);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!baseTex || !mrTex || !emissiveTex || !nearest) { YR_LOG("[gbuffer] textures (%u)\n", unsigned(Graphics::lastResult())); return false; }

                if (!lit.create(output)) { YR_LOG("[gbuffer] LitPipeline::create\n"); return false; }
                bool ok = mat.create(lit, LitMode::SOLID) && mat.setBaseColor(vec4(1, 1, 1, 1)) && mat.setMetallic(1.0f) && mat.setRoughness(1.0f)
                    && mat.setEmissive(vec3(EMISSIVE, EMISSIVE, EMISSIVE)) && mat.setSampler(&nearest) && mat.setTexture(LitTexture::BASE_COLOR, &baseTex)
                    && mat.setTexture(LitTexture::METALLIC_ROUGHNESS, &mrTex) && mat.setTexture(LitTexture::EMISSIVE, &emissiveTex);
                ok = ok && blendedMat.create(lit, LitMode::BLENDED);
                ShaderModuleCreationOptions sm;
                sm.data = output == LitOutput::HDR ? lit_frag_yrsh : lit_tonemap_frag_yrsh;
                sm.size = output == LitOutput::HDR ? lit_frag_yrsh_size : lit_tonemap_frag_yrsh_size;
                customFragment = Graphics::createShaderModule(sm);   // "바꾼" 조각 셰이더(내용은 빌트인과 같아도 윗단 것으로 줌)
                ok = ok && customFragment && customMat.create(lit, LitMode::SOLID, &customFragment);
                if (!ok) { YR_LOG("[gbuffer] materials (%u)\n", unsigned(Graphics::lastResult())); return false; }
                // 종류 배정(머리말 "G 버퍼")
                const bool kinds = mat.hasPass(lit.gbuffer()) && !mat.hasPass(lit.forwardOnly())
                    && !blendedMat.hasPass(lit.gbuffer()) && !blendedMat.hasPass(lit.forwardOnly())
                    && !customMat.hasPass(lit.gbuffer()) && customMat.hasPass(lit.forwardOnly()) && customMat.hasPass(lit.opaque());
                if (!kinds) { YR_LOG("[gbuffer] kind assignment wrong\n"); return false; }

                std::vector<uint32_t> tiles;
                for (uint32_t t = 0; t < TILES; ++t) {
                    if (t != BLENDED_TILE && t != CUSTOM_TILE) { tiles.push_back(t); }
                }
                tilesMesh = quads(tiles, normals, uvs);
                blendedMesh = quads({ BLENDED_TILE }, normals, uvs);
                customMesh = quads({ CUSTOM_TILE }, normals, uvs);
                if (!tilesMesh || !blendedMesh || !customMesh) { YR_LOG("[gbuffer] meshes\n"); return false; }
                place(item, itemT, tilesMesh, uint32_t(tiles.size()) * 6, &mat);
                place(blendedItem, blendedT, blendedMesh, 6, &blendedMat);
                place(customItem, customT, customMesh, 6, &customMat);
                const ScenePass k = lit.gbuffer();
                if (!view.addTarget(target, 0, &k, 1)) { YR_LOG("[gbuffer] addTarget\n"); return false; }
                YR_LOG("[gbuffer] ready (%s)\n", output == LitOutput::HDR ? "HDR" : "TONEMAPPED");
                return true;
            }
        };
    }

    GpuTestBlock* createGBufferBlock() { return new GBufferBlock(LitOutput::HDR); }
    GpuTestBlock* createGBufferTonemappedBlock() { return new GBufferBlock(LitOutput::TONEMAPPED); }
}
