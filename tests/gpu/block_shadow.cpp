// shadow 블록: S4c 그림자 GPU 확인 장면(S4d 의 기운 판 포함)을 시험 틀로 옮긴 것. 원본은 scratchpad 프로브 probe_shadow_block.cpp(2026-11-06).
// 바닥·상자 셋·빛 셋·카메라는 장 파일 tests/gpu/stages/shadow.yrstage(spec-12 J3, 팩 yr_gputest_stages)를 놓아 만들고, 기운 판은 꼭짓점에
// 방향을 구워 넣은 메시라 코드로 같은 씬에 더합니다(옮기기 전 코드 배치와 이미지 차 0).
// 장면: 카메라 (0, 1.2, 0) 에서 +Z 로 0.2 rad 내려 봄. 바닥(y = -1.5, 법선 +Y) + 상자 셋(가림) + 기운 판. 방향광(CSM 3, 아틀라스 2048 의
// 1024 칸 셋)·스폿(그림자 칸 하나)·점광(그림자 없음) + 반구 환경광. 머티리얼은 lit SOLID 둘, TONEMAPPED 로 RGBA8_UNORM 타깃(셰이더가 sRGB 인코딩).
// 검사: 격자 48×27 의 바닥·판 점(카메라 광선이 상자에 먼저 맞으면, 그림자 가장자리 ±0.35 안이면, 상자 실루엣 가까우면 뺌)마다 빛 쪽 광선이
// 상자·판에 맞는지(CPU)로 0/1 을 곱해 셰이더와 같은 식으로 센 값과 찍은 픽셀의 성분 차가 TOLERANCE(2) 이하여야 함.
// 지난 프로브 결과(창 캡처): 640×360 lit 462·shadowed 58·skipped 776·캐스케이드 0 14 3·섞기 1·판 23, 984×721 429·70·797·0 19 2·2·34, 최대 차 2.
// YR_SHADOWOFF=1 이면 아틀라스를 주지 않음(그림자 없는 기준과 비교하는 역시험 — 기준도 그림자 없이 셈).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/math/yr_projection.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        struct Box { vec3 lo, hi; };
        struct Panel { vec3 c, u, v, n; };   // 중심, 반축 u·v(직교), 법선 = u × v 방향

        class ShadowBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 2;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 0.02f; po.color[0].clear[1] = 0.02f; po.color[0].clear[2] = 0.03f; po.color[0].clear[3] = 1.0f;
                po.depth.format = TextureFormat::D24_UNORM_S8_UINT;
                po.depth.store = StoreOp::STORE;
                po.depth.copySource = true;   // 백엔드끼리 깊이도 비교
                return po;
            }

            ShadowBlock() {
                const char* off = std::getenv("YR_SHADOWOFF");
                shadowOff = off && off[0] == '1';
                view.addScene(&scene);
                scene.setAmbient(vec3(0.05f, 0.06f, 0.08f), vec3(0.02f, 0.015f, 0.01f));
                // 빛은 장 파일(같은 값). 방향은 CPU 기준·캐스케이드가 씁니다.
                dirDir = vec3(0.75f, -0.55f, -0.35f); dirDir = dirDir / dirDir.length();
                spotPos = vec3(-1.5f, 3.0f, 13.0f);
                spotDir = vec3(-0.5f, -1.5f, 5.5f) - spotPos; spotDir = spotDir / spotDir.length();
            }
            ~ShadowBlock() override {
                if (target) { view.removeTarget(target); }
                atlas.clearTarget();
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!build()) { return false; }
                return cascades(node.getPass().width(), node.getPass().height());
            }

            bool check(uint32_t, const ReadbackResult& color) override {
                if (color.format != TextureFormat::RGBA8_UNORM) { std::printf("[shadow] unexpected format %u\n", unsigned(color.format)); return false; }
                return compareReference(color);
            }

        private:
            PassGraph* target = nullptr;
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            View3D view;
            View3D cascadeView[3];
            View3D spotView;
            Transform3D<> cascadeT[3];
            Scene3D<> scene;
            LitPipeline lit;
            LitMaterial mat2;
            Mesh panelMesh;
            Transform3D<> panelT;
            RenderItem3D<> panelItem;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            Transform3D<>* cam = nullptr;
            Transform3D<>* spotT = nullptr;
            SceneLight<>* spot = nullptr;
            SceneLight<>* dir = nullptr;
            Texture atlasTex;
            Box boxes[3];
            Panel panel;
            float splits[3] = { 0, 0, 0 };
            vec3 dirDir, spotPos, spotDir;
            bool shadowOff = false;
            const float fovY = 0.9f, zNear = 0.1f, zFar = 100.0f;
            const float spotInner = 0.3f, spotOuter = 0.55f, spotRange = 15.0f, normalOffset = 0.03f;
            static constexpr uint32_t ATLAS = 2048, CELL = 1024;

            static float encode(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }
            static float aces(float x) { x = yr::max(x, 0.0f); return yr::min(yr::max((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f), 1.0f); }

            /// 선분 o + t·d (0 < t < tMax) 가 상자에 맞는지.
            bool hitsBox(const vec3& o, const vec3& d, float tMax, float* tHit = nullptr) const {
                bool any = false;
                float best = tMax;
                for (const Box& b : boxes) {
                    float t0 = 1e-4f, t1 = best;
                    const float oo[3] = { o.x, o.y, o.z }, dd[3] = { d.x, d.y, d.z }, lo[3] = { b.lo.x, b.lo.y, b.lo.z }, hi[3] = { b.hi.x, b.hi.y, b.hi.z };
                    bool ok = true;
                    for (int a = 0; a < 3 && ok; ++a) {
                        if (std::abs(dd[a]) < 1e-9f) { ok = oo[a] >= lo[a] && oo[a] <= hi[a]; continue; }
                        float ta = (lo[a] - oo[a]) / dd[a], tb = (hi[a] - oo[a]) / dd[a];
                        if (ta > tb) { std::swap(ta, tb); }
                        t0 = yr::max(t0, ta); t1 = yr::min(t1, tb);
                        ok = t0 <= t1;
                    }
                    if (ok) { any = true; best = t0; }
                }
                {
                    const float dn = d.dot(panel.n);
                    if (std::abs(dn) > 1e-9f) {
                        const float t = (panel.c - o).dot(panel.n) / dn;
                        if (t > 1e-3f && t < best) {
                            const vec3 q = o + d * t - panel.c;
                            const float uu = panel.u.dot(panel.u), vv = panel.v.dot(panel.v);
                            if (std::abs(q.dot(panel.u)) <= uu && std::abs(q.dot(panel.v)) <= vv) { any = true; best = t; }
                        }
                    }
                }
                if (tHit) { *tHit = best; }
                return any;
            }
            /// 카메라 광선이 처음 맞는 것: 0 바닥, 1 판, 2 상자, -1 없음(바닥 밖).
            int firstHit(const vec3& o, const vec3& d, float* tOut) const {
                float tb = 1000.0f;
                const bool anyBox = hitsBoxOnly(o, d, 1000.0f, &tb);
                float tp = 1000.0f;
                const bool anyPanel = hitsBox(o, d, anyBox ? tb : 1000.0f, &tp) && tp < (anyBox ? tb : 1000.0f);
                float tf = d.y < -1e-3f ? (-1.5f - o.y) / d.y : 1e9f;
                const vec3 pf = o + d * tf;
                if (std::abs(pf.x) > 19.0f || pf.z > 59.0f) { tf = 1e9f; }
                float best = tf; int id = tf < 1e8f ? 0 : -1;
                if (anyBox && tb < best) { best = tb; id = 2; }
                if (anyPanel && tp < best) { best = tp; id = 1; }
                *tOut = best;
                return id;
            }
            bool hitsBoxOnly(const vec3& o, const vec3& d, float tMax, float* tHit) const {
                Panel keep = panel;
                const_cast<Panel&>(panel).n = vec3(0, 0, 0);   // 판 빼고
                const bool r = hitsBox(o, d, tMax, tHit);
                const_cast<Panel&>(panel) = keep;
                return r;
            }
            /// 빛 i(0 방향광, 1 스폿)가 점 p 에 닿는지(그림자를 주지 않으면 늘 1).
            bool litBy(int which, const vec3& p) const {
                if (shadowOff) { return true; }
                if (which == 0) { return !hitsBox(p, dirDir * -1.0f, 1000.0f); }
                const vec3 to = spotPos - p;
                const float d = to.length();
                return !hitsBox(p, to / d, d);
            }

            /// 셰이더와 같은 식. 바닥 점 p(법선 +Y), 빛마다 vis 를 곱함(방향광·스폿).
            vec3 shade(const vec3& p, const vec3& eye, const bool vis[2], const vec3& n, const vec3& base, float roughness) const {
                const float metallic = 0.0f;
                vec3 v = eye - p; v = v / v.length();
                const float nv = yr::max(n.dot(v), 1e-4f);
                const float a = roughness * roughness, a2 = a * a, k = (roughness + 1) * (roughness + 1) / 8.0f;
                const vec3 f0 = vec3(0.04f, 0.04f, 0.04f) * (1 - metallic) + base * metallic;
                vec3 color(0, 0, 0);
                const SceneLightBlock& b = view.visibleLights(0);
                for (uint32_t i = 0; i < b.counts.x; ++i) {
                    const SceneLightData& L = b.lights[i];
                    const int type = int(L.directionType.w + 0.5f);
                    if (type == 0 && !vis[0]) { continue; }
                    if (type == 2 && !vis[1]) { continue; }
                    vec3 l, radiance = vec3(L.colorIntensity.x, L.colorIntensity.y, L.colorIntensity.z) * L.colorIntensity.w;
                    const vec3 ldir(L.directionType.x, L.directionType.y, L.directionType.z);
                    if (type == 0) { l = ldir * -1.0f; }
                    else {
                        const vec3 to = vec3(L.positionRange.x, L.positionRange.y, L.positionRange.z) - p;
                        const float d2 = to.dot(to), d = std::sqrt(d2);
                        l = to / yr::max(d, 1e-6f);
                        const float q = d / L.positionRange.w;
                        const float win = yr::min(yr::max(1 - q * q * q * q, 0.0f), 1.0f);
                        radiance = radiance * (win * win / yr::max(d2, 1e-4f));
                        if (type == 2) {
                            const float cd = (l * -1.0f).dot(ldir);
                            const float s = yr::min(yr::max((cd - L.spot.y) / yr::max(L.spot.x - L.spot.y, 1e-4f), 0.0f), 1.0f);
                            radiance = radiance * (s * s);
                        }
                    }
                    const float nl = n.dot(l);
                    if (nl <= 0) { continue; }
                    vec3 h = l + v; h = h / h.length();
                    const float nh = yr::max(n.dot(h), 0.0f), vh = yr::max(v.dot(h), 0.0f);
                    const float dd = nh * nh * (a2 - 1) + 1;
                    const float D = a2 / (3.14159265358979f * dd * dd);
                    const float G = (nv / (nv * (1 - k) + k)) * (nl / (nl * (1 - k) + k));
                    const float fw = std::pow(1 - vh, 5.0f);
                    const vec3 F = f0 + (vec3(1, 1, 1) - f0) * fw;
                    const vec3 spec = F * (D * G / (4 * nv * nl));
                    const vec3 diff = vec3((1 - F.x) * (1 - metallic) * base.x, (1 - F.y) * (1 - metallic) * base.y, (1 - F.z) * (1 - metallic) * base.z) / 3.14159265358979f;
                    color = color + vec3((diff.x + spec.x) * radiance.x, (diff.y + spec.y) * radiance.y, (diff.z + spec.z) * radiance.z) * nl;
                }
                const vec3 sky(0.05f, 0.06f, 0.08f), ground(0.02f, 0.015f, 0.01f);
                const float w = n.y * 0.5f + 0.5f;
                const vec3 amb = ground * (1 - w) + sky * w;
                return color + vec3(amb.x * base.x, amb.y * base.y, amb.z * base.z);
            }

            /// 격자 48×27 의 바닥·판 점마다 CPU 기준값과 찍은 픽셀을 비교합니다(지난 프로브의 litref·shref 를 그대로 셈).
            bool compareReference(const ReadbackResult& img) const {
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int checked = 0, over = 0, maxDiff = 0, wx = -1, wy = -1;
                const float aspect = float(W) / float(H), t = std::tan(fovY * 0.5f);
                const cmat4 G = cam->getGlobalTransform();
                const vec3 eye = cam->getGlobalPosition();
                int nPanel = 0;
                int nLit = 0, nShadow = 0, nSkip = 0, perCascade[3] = { 0, 0, 0 }, inBlend = 0;
                const vec4 fw4 = G * vec4(0, 0, 1, 0);
                const vec3 fwd(fw4.x, fw4.y, fw4.z);
                for (int gy = 0; gy < 27; ++gy) {
                    for (int gx = 0; gx < 48; ++gx) {
                        const int px = int((gx + 0.5f) * W / 48.0f), py = int((gy + 0.5f) * H / 27.0f);
                        const float nx = 2.0f * (px + 0.5f) / W - 1.0f, ny = 1.0f - 2.0f * (py + 0.5f) / H;
                        const vec4 dw = G * vec4(nx * aspect * t, ny * t, 1.0f, 0.0f);
                        vec3 d(dw.x, dw.y, dw.z); d = d / d.length();
                        float tf = 0;
                        const int id = firstHit(eye, d, &tf);
                        if (id != 0 && id != 1) { ++nSkip; continue; }   // 상자 면·바닥 밖은 보지 않음
                        const vec3 p = eye + d * tf;
                        bool vis[2] = { litBy(0, p), litBy(1, p) };
                        bool edge = false;
                        const float m = 0.35f;
                        // 8 방향 × 반지름 둘(가늘게 늘어진 그림자 모서리도 잡게)
                        for (int j = 0; j < 16 && !edge; ++j) {
                            const float ang = float(j % 8) * 0.7853982f, r = j < 8 ? m : m * 0.5f;
                            const float ox = r * std::cos(ang), oz = r * std::sin(ang);
                            const vec3 q = id == 0 ? p + vec3(ox, 0, oz)
                                : p + panel.u * (ox / panel.u.length()) + panel.v * (oz / panel.v.length());
                            edge = litBy(0, q) != vis[0] || litBy(1, q) != vis[1];
                        }
                        if (edge) { ++nSkip; continue; }
                        // 화면에서 상자 실루엣 가까이도 뺌(이웃 픽셀 광선이 상자에 맞음)
                        bool nearBox = false;
                        for (int j = 0; j < 4 && !nearBox; ++j) {
                            const float ox = (j & 1 ? 3.0f : -3.0f) * 2.0f / W, oy = (j & 2 ? 3.0f : -3.0f) * 2.0f / H;
                            const vec4 dq = G * vec4((nx + ox) * aspect * t, (ny + oy) * t, 1.0f, 0.0f);
                            const vec3 e(dq.x, dq.y, dq.z);
                            float tq = 0;
                            nearBox = firstHit(eye, e / e.length(), &tq) != id;
                        }
                        if (nearBox) { ++nSkip; continue; }
                        (vis[0] && vis[1]) ? ++nLit : ++nShadow;
                        if (id == 1) { ++nPanel; }
                        if (!vis[0]) {   // 방향광 그림자 점: 뷰 공간 깊이로 캐스케이드·섞기 구간
                            const float z = (p - eye).dot(fwd);
                            const int ci = z < splits[0] ? 0 : z < splits[1] ? 1 : 2;
                            ++perCascade[ci];
                            if (ci < 2 && z > splits[ci] - 1.0f) { ++inBlend; }
                        }
                        const vec3 c = id == 0 ? shade(p, eye, vis, vec3(0, 1, 0), vec3(0.8f, 0.8f, 0.8f), 0.7f)
                                                     : shade(p, eye, vis, panel.n, vec3(0.7f, 0.75f, 0.8f), 0.5f);
                        const int r = int(encode(aces(c.x)) * 255.0f + 0.5f), g = int(encode(aces(c.y)) * 255.0f + 0.5f), b = int(encode(aces(c.z)) * 255.0f + 0.5f);
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        const int diff = yr::max(std::abs(int(q[0]) - r), yr::max(std::abs(int(q[1]) - g), std::abs(int(q[2]) - b)));
                        ++checked;
                        if (diff > TOLERANCE) { ++over; }
                        if (diff > maxDiff) { maxDiff = diff; wx = px; wy = py; }
                    }
                }
                std::printf("[shadow] shref %u %u lit %d shadowed %d skipped %d, dir shadow per cascade %d %d %d, in blend %d, panel %d\n",
                    W, H, nLit, nShadow, nSkip, perCascade[0], perCascade[1], perCascade[2], inBlend, nPanel);
                std::printf("[shadow] litref %ux%u: checked %d, over %d: %d, max %d at (%d,%d)\n", W, H, checked, TOLERANCE, over, maxDiff, wx, wy);
                return checked > 0 && over == 0;
            }
            static Mesh makeQuads(const vec3* centers, const vec3* us, const vec3* vs, const vec3* ns, int faces) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                Array<V> vtx;
                Array<uint16_t> idx;
                for (int f = 0; f < faces; ++f) {
                    const vec3 c = centers[f], u = us[f], v = vs[f], n = ns[f];
                    const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };   // (b − a) × (c − a) 가 바깥 법선
                    const uint16_t b = uint16_t(vtx.size());
                    for (int i = 0; i < 4; ++i) { vtx.pushBack({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }); }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }
            void placeItem(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, const vec3& at, const vec3& half, LitMaterial* material = nullptr) {
                t.setLocalPosition(at);
                it.setLocalAABB(AABB3D(vec4(-half.x, -half.y, -half.z, 0), vec4(half.x, half.y, half.z, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            bool build() {
                if (!lit.create(LitOutput::TONEMAPPED)) { return false; }
                // 장: 바닥(중심 (0, -1.5, 29), x ±20, z ±31, 법선 +Y)·상자 셋·빛 셋·카메라. 머티리얼은 시험 머티리얼 글.
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[shadow] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                materialContext.lit = &lit;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[shadow] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/shadow.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[shadow] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                {
                    const auto c = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                    const auto st = stage.find(StageKey("spot")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                    const auto sl = stage.find(StageKey("spot")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                    const auto dl = stage.find(StageKey("sun")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                    if (!c || !st || !sl || !dl || !c->transform || !c->applyTo(view)) { YR_LOG("[shadow] stage camera or lights\n"); return false; }
                    cam = c->transform;
                    spotT = st->transform;
                    spot = sl->light;
                    dir = dl->light;
                    const StageSceneContext::Stats ss = stageContext.stats();
                    if (ss.itemsRegistered != 4 || ss.lightsRegistered != 3) { YR_LOG("[shadow] stage items %u lights %u\n", ss.itemsRegistered, ss.lightsRegistered); return false; }
                }
                bool ok = true;
                const vec3 bh[3] = { vec3(0.5f, 0.5f, 0.5f), vec3(0.4f, 1.25f, 0.4f), vec3(0.3f, 0.5f, 12.0f) };
                const vec3 bc[3] = { vec3(0.3f, -1.0f, 7.0f), vec3(-1.2f, -0.25f, 9.5f), vec3(-4.5f, -1.0f, 18.0f) };   // 셋째: 긴 벽(그림자 띠가 캐스케이드 경계를 가로지름)
                for (int i = 0; i < 3; ++i) { boxes[i] = { bc[i] - bh[i], bc[i] + bh[i] }; }
                {
                    // 카메라에서 (-0.4, 0.1, 0.9) 쪽 6 거리. 법선은 빛 방향과 그 점에서 카메라 쪽의 반각(vh 작음)
                    const vec3 eye(0, 1.2f, 0);
                    vec3 d(-0.4f, 0.1f, 0.9f); d = d / d.length();
                    const vec3 c = eye + d * 6.0f;
                    vec3 n = dirDir * -1.0f - d; n = n / n.length();
                    const vec3 Y(0, 1, 0);
                    vec3 u(Y.y * n.z - Y.z * n.y, Y.z * n.x - Y.x * n.z, Y.x * n.y - Y.y * n.x); u = u / u.length();
                    const vec3 v(n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x);   // n × u → u × v = n
                    panel = { c, u * 0.9f, v * 0.6f, n };
                    const vec3 zero(0, 0, 0), pu = u * 0.9f, pv = v * 0.6f;
                    panelMesh = makeQuads(&zero, &pu, &pv, &n, 1);
                    std::printf("[shadow] panel %g %g %g n %g %g %g\n", c.x, c.y, c.z, n.x, n.y, n.z);
                }
                ok = ok && mat2.create(lit, LitMode::SOLID) && mat2.setBaseColor(vec4(0.7f, 0.75f, 0.8f, 1)) && mat2.setMetallic(0.0f) && mat2.setRoughness(0.5f);
                ok = ok && panelMesh;
                placeItem(panelItem, panelT, panelMesh, 6, panel.c, vec3(1.1f, 1.1f, 1.1f), &mat2);
                view.addTarget(target, 0, lit.passes(), LitPipeline::PASS_COUNT);
                // 아틀라스: 깊이만 2048², 셰이더가 읽음
                RenderPassCreationOptions ao;
                ao.width = ATLAS; ao.height = ATLAS;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                ok = ok && ap;
                if (!ok) { return false; }
                atlasNode.setPass(ap);
                atlasTex = atlasNode.getPass().depthTarget();
                const ScenePass sk = lit.shadow();
                ok = atlas.setTarget(&atlasNode, 1, &sk, 1);
                for (int i = 0; i < 3; ++i) {
                    cascadeView[i].addScene(&scene);
                    cascadeView[i].camera.attachTo(&cascadeT[i]);
                    ok = ok && atlas.addView(&cascadeView[i], 10 + i, float((i % 2) * CELL), float((i / 2) * CELL), float(CELL), float(CELL));
                }
                spotView.addScene(&scene);
                for (int i = 0; i < 3; ++i) { cascadeView[i].setLightsEnabled(false); }
                spotView.setLightsEnabled(false);   // S4d: 그림자 보기는 빛 블록을 읽지 않음
                spotView.camera.attachTo(spotT);
                spotView.setProjectionMatrix(perspective<cmat4>(2.0f * 0.6f, 1.0f, 0.2f, spotRange, ClipConvention::STANDARD));
                ok = ok && atlas.addView(&spotView, 13, float(CELL), float(CELL), float(CELL), float(CELL));
                target->setPredecessor(-5, &atlasNode);   // 아틀라스를 그린 뒤 찍을 패스가 읽음
                if (!shadowOff) { view.setShadowAtlas(&atlasTex); }
                ok = ok && csmSplits(zNear, 40.0f, 0.7f, 3, splits);
                // 스폿 칸
                {
                    ShadowSlot s;
                    cmat4 inv;
                    spotT->getGlobalTransform().affineInverse(&inv);
                    s.viewProj = perspective<cmat4>(2.0f * 0.6f, 1.0f, 0.2f, spotRange, ClipConvention::STANDARD) * inv;
                    s.rect = vec4(0.5f, 0.5f, 0.5f, 0.5f);
                    s.splitFar = 0.0f;
                    ok = ok && spot->setShadow(&s, 1, normalOffset, 0.0f);
                }
                std::printf("[shadow] ready %d last result %u splits %g %g %g off %d\n", int(ok), unsigned(Graphics::lastResult()), splits[0], splits[1], splits[2], int(shadowOff));
                return ok;
            }

            bool cascades(uint32_t W, uint32_t H) {
                const cmat4 camera = cam->getGlobalTransform();
                ShadowSlot slots[3];
                float near = zNear;
                for (int i = 0; i < 3; ++i) {
                    CsmCascade c;
                    if (!csmCascade(camera, fovY, float(W) / float(H), dirDir, near, splits[i], CELL, &c)) { std::printf("[shadow] csmCascade failed %d\n", i); return false; }
                    cascadeT[i].setLocalPosition(c.position);
                    cascadeT[i].setLocalRotation(c.rotation);
                    cascadeView[i].setProjectionMatrix(c.projection);
                    slots[i].viewProj = c.viewProj;
                    slots[i].rect = vec4(float((i % 2) * CELL) / ATLAS, float((i / 2) * CELL) / ATLAS, 0.5f, 0.5f);
                    slots[i].splitFar = splits[i];
                    near = splits[i];
                }
                if (!dir->setShadow(slots, 3, normalOffset, 1.0f)) { std::printf("[shadow] dir setShadow failed\n"); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createShadowBlock() { return new ShadowBlock; }
}
