// deferredperf 블록(spec-06f S7e): forward·forward+·deferred(빌트인 사슬)·deferred+클러스터의 프레임 시간을 빛 수 × 출력 모드로 잽니다.
// 통과 기준 없는 실측입니다(fontperf 꼴). 해상도는 시험 틀 --size, 엮음 대 폴백은 --env YR_CHAIN_UNMERGED=1(Vulkan 만 — 사슬을 서브패스마다
// 따로 렌더 패스로)로 따로 돌려 비교합니다.
// 장면: 바닥(20 × 30) + 상자 10 × 10, 방향광 하나 + 점광(LCG 자리, 반경 2), 그림자 없음. 카메라는 바닥을 내려다봐 화면이 거의 다 그려짐.
// 구성(차례로 PHASE 프레임씩, 앞 WARM 프레임은 빼고 셈): 출력 HDR·TONEMAPPED 마다
//   빛 32 에서 forward(블록 경로)·deferred(블록 경로) — 클러스터 없는 경로는 빛 블록(SCENE_LIGHT_MAX = 32)까지만 셈하므로 32 에서만,
//   빛 32·256·1024·4096 에서 forward+·deferred+클러스터(저장 버퍼가 있을 때만, 씬 상한 4096·클러스터 상한 256).
//   HDR 은 forward → ToneMapper 패스, deferred → 사슬의 톤 매핑 서브패스. 결과를 찍는 패스(RGBA8_SRGB)로 옮김(전체 화면 하나).
// 잼(fontperf 와 같음):
//   처리량  구성 끝 프레임의 1×1 자기 읽기 콜백 시각 − 구성 WARM 뒤 첫 update 시각, 을 그 사이 프레임 수로 나눔(ms/프레임, GPU 몫 포함 —
//           읽기 한 번의 지연이 덤으로 붙음).
//   tick    블록 update 사이 시간의 중앙값(ms). 시험 틀은 GPU 를 기다리지 않으므로 CPU 쪽 몫(보기 갱신·클러스터 만들기 포함)만 봅니다.
// 찍을 프레임은 구성 수 × PHASE 뒤(예 --frames 1000 — 구성 20 이면 800 뒤). 결과는 끝(passed)에 YR_LOG 로 냅니다(android 는 logcat 태그 yerm).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 40;
        constexpr uint32_t WARM = 8;
        constexpr uint32_t MAX_LIGHTS = 4096;
        constexpr int GRID = 10;   // 상자 GRID × GRID

        double median(std::vector<double> v) {
            if (v.empty()) { return 0; }
            std::sort(v.begin(), v.end());
            return v[v.size() / 2];
        }

        quat fromZ(const vec3& d) {
            const vec3 z(0, 0, 1);
            const vec3 axis(z.y * d.z - z.z * d.y, z.z * d.x - z.x * d.z, z.x * d.y - z.y * d.x);
            const float s = axis.length(), c = z.dot(d);
            if (s < 1e-6f) { return quat(); }
            return quat::rotation(axis / s, std::atan2(s, c));
        }

        Mesh makeQuads(const vec3* centers, const vec3* us, const vec3* vs, const vec3* ns, int faces) {
            struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
            std::vector<V> vtx;
            std::vector<uint16_t> idx;
            for (int f = 0; f < faces; ++f) {
                const vec3 c = centers[f], u = us[f], v = vs[f], n = ns[f];
                const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };
                const uint16_t b = uint16_t(vtx.size());
                for (int i = 0; i < 4; ++i) { vtx.push_back({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }); }
                const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                idx.insert(idx.end(), q, q + 6);
            }
            MeshCreationOptions mo;
            mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
            mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
            return Graphics::createMesh(mo);
        }

        /// 출력 모드 하나의 장면·보기·노드 전부(forward 쪽과 deferred 사슬 쪽).
        class Rig {
        public:
            explicit Rig(LitOutput o) : output(o), pointT(new Transform3D<>[MAX_LIGHTS]), points(new SceneLight<>[MAX_LIGHTS]) {}
            ~Rig() {
                if (sub[LitPipeline::GBUFFER_SUBPASS]) { deferredView.removeTarget(sub[LitPipeline::GBUFFER_SUBPASS].get()); }
                if (sub[LitPipeline::FORWARD_SUBPASS]) { deferredView.removeTarget(sub[LitPipeline::FORWARD_SUBPASS].get()); }
                if (forwardNode) { forwardView.removeTarget(forwardNode.get()); }
                lighting.clearTarget();
                chainTone.clearTarget();
                forwardTone.clearTarget();
            }

            LitOutput output;
            View3D deferredView, forwardView;
            GfxGraph* deferredLast = nullptr;
            GfxGraph* forwardLast = nullptr;
            Texture deferredResult, forwardResult;
            uint32_t active = 0;   // 씬에 든 점광 수

            bool build(uint32_t w, uint32_t h, bool storage) {
                const bool hdr = output == LitOutput::HDR;
                const char* tag = hdr ? "HDR" : "TONEMAPPED";
                if (!lit.create(output)) { YR_LOG("[deferredperf] %s LitPipeline::create\n", tag); return false; }
                // ---- 장면 ----
                cam.setLocalPosition(vec3(0, 7.0f, -6.0f));
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.55f));
                scene.setAmbient(vec3(0.04f, 0.045f, 0.06f), vec3(0.015f, 0.01f, 0.008f));
                vec3 d(0.4f, -0.8f, 0.3f); d = d / d.length();
                dirT.setLocalRotation(fromZ(d));
                dir.setType(LightType::DIRECTIONAL); dir.setIntensity(0.4f); dir.setColor(vec3(1.0f, 0.95f, 0.85f));
                dir.source.attachTo(&dirT);
                scene.addLight(&dir);
                uint32_t r = 12345;
                auto rnd = [&r]() { r = r * 1664525u + 1013904223u; return float(r >> 8) / float(1u << 24); };
                for (uint32_t i = 0; i < MAX_LIGHTS; ++i) {
                    pointT[i].setLocalPosition(vec3(-10.0f + 20.0f * rnd(), 0.2f + 1.3f * rnd(), 1.0f + 28.0f * rnd()));
                    points[i].setType(LightType::POINT); points[i].setRange(2.0f); points[i].setIntensity(1.5f);
                    points[i].setColor(vec3(0.3f + 0.7f * rnd(), 0.3f + 0.7f * rnd(), 0.3f + 0.7f * rnd()));
                    points[i].source.attachTo(&pointT[i]);
                }
                struct M { vec4 base; float metal, rough; };
                const M ms[4] = { { vec4(0.7f, 0.7f, 0.65f, 1), 0.0f, 0.8f }, { vec4(0.9f, 0.3f, 0.2f, 1), 0.0f, 0.4f },
                                  { vec4(0.9f, 0.8f, 0.4f, 1), 1.0f, 0.3f }, { vec4(0.3f, 0.6f, 0.9f, 1), 0.2f, 0.5f } };
                bool ok = true;
                for (int i = 0; i < 4; ++i) {
                    ok = ok && mats[i].create(lit, LitMode::SOLID) && mats[i].setBaseColor(ms[i].base) && mats[i].setMetallic(ms[i].metal)
                        && mats[i].setRoughness(ms[i].rough);
                }
                {
                    const vec3 c(0, 0, 0), u(0, 0, 15), v(10, 0, 0), n(0, 1, 0);
                    floorMesh = makeQuads(&c, &u, &v, &n, 1);
                }
                {
                    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1), e(0.4f, 0.4f, 0.4f);
                    const vec3 ns[6] = { X, X * -1.0f, Y, Y * -1.0f, Z, Z * -1.0f };
                    const vec3 us[6] = { Y * e.y, Z * e.z, Z * e.z, X * e.x, X * e.x, Y * e.y };
                    const vec3 vs[6] = { Z * e.z, Y * e.y, X * e.x, Z * e.z, Y * e.y, X * e.x };
                    const vec3 cs[6] = { X * e.x, X * -e.x, Y * e.y, Y * -e.y, Z * e.z, Z * -e.z };
                    boxMesh = makeQuads(cs, us, vs, ns, 6);
                }
                if (!ok || !floorMesh || !boxMesh) { YR_LOG("[deferredperf] %s materials or meshes (%u)\n", tag, unsigned(Graphics::lastResult())); return false; }
                place(floorItem, floorT, floorMesh, 6, vec3(0, -0.4f, 15.0f), vec3(10, 0.01f, 15), &mats[0]);
                for (int i = 0; i < GRID * GRID; ++i) {
                    const vec3 at(-9.0f + 2.0f * float(i % GRID), 0.0f, 2.0f + 2.8f * float(i / GRID));
                    boxT[i].setLocalRotation(quat::rotation(vec3(0, 1, 0), 0.37f * float(i)));
                    place(boxItem[i], boxT[i], boxMesh, 36, at, vec3(0.6f, 0.6f, 0.6f), &mats[1 + i % 3]);
                }
                for (View3D* v : { &deferredView, &forwardView }) {
                    v->addScene(&scene);
                    v->camera.attachTo(&cam);
                    v->setPerspective(0.9f, 0.1f, 100.0f);
                    v->setExposure(0.8f);
                    if (storage && !v->setLightClusterLimits(MAX_LIGHTS, 256)) { YR_LOG("[deferredperf] cluster limits\n"); return false; }
                }
                for (ToneMapper* t : { &chainTone, &forwardTone }) { t->setExposure(0.8f); }

                // ---- deferred: 빌트인 사슬 ----
                const RenderPassChainCreationOptions co = lit.gbufferChainOptions(w, h);
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[deferredperf] %s chain (%u, reason %u)\n", tag, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                for (uint32_t k = 0; k < co.subpassCount; ++k) {
                    sub[k] = std::make_unique<SubpassGraph>(chain, k);
                    if (k > 0) { sub[k]->setPredecessor(1, sub[k - 1].get()); }
                }
                deferredLast = sub[co.subpassCount - 1].get();
                const ScenePass gk = lit.gbuffer();
                const ScenePass fk[2] = { lit.forwardOnly(), lit.transparent() };
                if (!deferredView.addTarget(sub[LitPipeline::GBUFFER_SUBPASS].get(), 0, &gk, 1) ||
                    !deferredView.addTarget(sub[LitPipeline::FORWARD_SUBPASS].get(), 0, fk, 2)) {
                    YR_LOG("[deferredperf] %s addTarget(SubpassGraph)\n", tag);
                    return false;
                }
                if (!lighting.create(lit)) { YR_LOG("[deferredperf] %s DeferredLighting::create\n", tag); return false; }
                lighting.setView(&deferredView, 0);
                if (!lighting.setTarget(sub[LitPipeline::LIGHTING_SUBPASS].get(), 0)) { return false; }
                if (hdr && (!chainTone.create() || !chainTone.setTarget(sub[LitPipeline::TONEMAP_SUBPASS].get(), 0))) {
                    YR_LOG("[deferredperf] chain ToneMapper\n");
                    return false;
                }
                deferredResult = chain.colorTarget(hdr ? 1 : 0);

                // ---- forward: 깊이 선행 → 불투명 → 반투명 (→ HDR 이면 ToneMapper) ----
                RenderPassCreationOptions fo;
                fo.width = w;
                fo.height = h;
                fo.color[0].format = hdr ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass fp = Graphics::createRenderPass(fo);
                if (!fp) { YR_LOG("[deferredperf] %s forward pass (%u)\n", tag, unsigned(Graphics::lastResult())); return false; }
                forwardNode = std::make_unique<PassGraph>(fp);
                if (!forwardView.addTarget(forwardNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[deferredperf] forward addTarget\n"); return false; }
                forwardLast = forwardNode.get();
                forwardResult = fp.colorTarget(0);
                if (hdr) {
                    RenderPassCreationOptions lo;
                    lo.width = w;
                    lo.height = h;
                    lo.color[0].format = TextureFormat::RGBA8_SRGB;
                    lo.color[0].sampledAfter = true;
                    RenderPass lp = Graphics::createRenderPass(lo);
                    if (!lp) { YR_LOG("[deferredperf] forward LDR pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    ldrNode = std::make_unique<PassGraph>(lp);
                    forwardHdr = fp.colorTarget(0);
                    if (!forwardTone.create() || !forwardTone.setSource(&forwardHdr) || !forwardTone.setTarget(ldrNode.get(), 0)) {
                        YR_LOG("[deferredperf] forward ToneMapper\n");
                        return false;
                    }
                    ldrNode->setPredecessor(1, forwardNode.get());
                    forwardLast = ldrNode.get();
                    forwardResult = lp.colorTarget(0);
                }
                return true;
            }

            bool merged() const { return chain.merged(); }

            /// 씬의 점광을 count 개로(뒤에서 넣고 뺌).
            void setPointLights(uint32_t count) {
                while (active < count) { scene.addLight(&points[active++]); }
                while (active > count) { scene.removeLight(&points[--active]); }
            }

        private:
            LitPipeline lit;
            LitMaterial mats[4];
            Mesh floorMesh, boxMesh;
            Scene3D<> scene;
            Transform3D<> cam, dirT;
            SceneLight<> dir;
            std::unique_ptr<Transform3D<>[]> pointT;
            std::unique_ptr<SceneLight<>[]> points;
            Transform3D<> floorT, boxT[GRID * GRID];
            RenderItem3D<> floorItem, boxItem[GRID * GRID];
            RenderPassChain chain;
            std::unique_ptr<SubpassGraph> sub[4];
            DeferredLighting lighting;
            ToneMapper chainTone, forwardTone;
            std::unique_ptr<PassGraph> forwardNode, ldrNode;
            Texture forwardHdr;

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, const vec3& at, const vec3& e, LitMaterial* material) {
                t.setLocalPosition(at);
                it.setLocalAABB(AABB3D(vec4(-e.x, -e.y, -e.z, 0), vec4(e.x, e.y, e.z, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }
        };

        class DeferredPerfBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~DeferredPerfBlock() override {
                if (target) { target->setRecorder(nullptr); target->setPredecessor(0, nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_SRGB;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (!Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET)) {
                    YR_LOG("[deferredperf] RGBA16_FLOAT color target unsupported\n");
                    return false;
                }
                const bool storage = Graphics::supports(GfxFeature::STORAGE_BUFFER);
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
                if (!blit) { YR_LOG("[deferredperf] blit pipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
                for (int r = 0; r < 2; ++r) {
                    rigs[r] = std::make_unique<Rig>(r == 0 ? LitOutput::HDR : LitOutput::TONEMAPPED);
                    if (!rigs[r]->build(W, H, storage)) { return false; }
                    for (int p = 0; p < 2; ++p) {
                        const Texture res = p == 0 ? rigs[r]->deferredResult : rigs[r]->forwardResult;
                        const Texture both[2] = { res, res };
                        const Texture* list[2] = { &both[0], &both[1] };
                        ShaderResourceSetCreationOptions bs;
                        bs.shader = &blitFs;
                        bs.set = 0;
                        bs.textures = list;
                        bs.textureCount = 2;
                        blitSets[r][p] = Graphics::createShaderResourceSet(bs);
                        if (!blitSets[r][p]) { YR_LOG("[deferredperf] blit set (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    }
                }
                merged = rigs[0]->merged();
                // 구성 차례
                auto add = [this](int r, bool deferred, bool clusters, uint32_t n) {
                    Config c;
                    c.rig = r; c.deferred = deferred; c.clusters = clusters; c.lights = n;
                    configs.push_back(c);
                };
                for (int r = 0; r < 2; ++r) {
                    add(r, false, false, 32);
                    add(r, true, false, 32);
                    if (!storage) { continue; }
                    for (uint32_t n : { 32u, 256u, 1024u, 4096u }) {
                        add(r, false, true, n);
                        add(r, true, true, n);
                    }
                }
                tiny = Graphics::createColorCopyTarget(node.getPass(), 0, CopyTargetKind::BUFFER, 1, 1);
                if (!tiny) { YR_LOG("[deferredperf] copy target\n"); return false; }
                own.resize(configs.size());
                node.setRecorder(this);
                YR_LOG("[deferredperf] %ux%u, storage %u, configs %zu (capture after frame %zu), lights: 1 directional + point lights\n",
                    W, H, unsigned(storage), configs.size(), configs.size() * PHASE);
                return true;
            }

            void record(RenderPass& pass) override {
                if (!current) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = current;
                const int32_t push = int32_t(W);   // 늘 results[0]
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            void update(uint32_t frame) override {
                const auto now = std::chrono::steady_clock::now();
                const uint32_t n = uint32_t(configs.size());
                if (frame > 1) {
                    const uint32_t f = frame - 1;   // 간격은 앞 프레임의 몫
                    const uint32_t p = (f - 1) / PHASE;
                    if (p < n && (f - 1) % PHASE >= WARM) { configs[p].ticks.push_back(std::chrono::duration<double, std::milli>(now - last).count()); }
                }
                last = now;
                if (frame == 0) { return; }
                const uint32_t p = (frame - 1) / PHASE, in = (frame - 1) % PHASE;
                if (in == 0 && p < n) { apply(configs[p]); }
                if (in == WARM && p < n) { configs[p].start = now; }
                if (in == PHASE - 1 && p < n) { target->copyColorAfter(0, tiny, 0, 0); }
                if (in == 0 && p > 0 && p <= n) {
                    own[p - 1] = { this, p - 1 };
                    ++pending;
                    Graphics::readback(tiny, onOwn, &own[p - 1]);
                }
            }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (frame <= configs.size() * PHASE) { YR_LOG("[deferredperf] capture frame must be after %zu (got %u)\n", configs.size() * PHASE, frame); return false; }
                return true;
            }
            bool busy() const override { return pending > 0 || done < configs.size(); }
            bool passed() const override {
                YR_LOG("[deferredperf] %ux%u, chain merged %u (YR_CHAIN_UNMERGED=1 runs Vulkan chains unmerged)\n", W, H, unsigned(merged));
                YR_LOG("[deferredperf] output      path         lights  ms/frame  tick-median\n");
                for (const Config& c : configs) {
                    const char* path = c.deferred ? (c.clusters ? "deferred+cl" : "deferred") : (c.clusters ? "forward+" : "forward");
                    YR_LOG("[deferredperf] %-10s  %-11s  %6u  %8.3f  %8.3f%s\n", c.rig == 0 ? "HDR" : "TONEMAPPED", path, c.lights, c.msPerFrame,
                        median(c.ticks), c.ok ? "" : "  (clusters refused)");
                }
                return !failed && done == configs.size();
            }

        private:
            struct Config {
                int rig = 0;
                bool deferred = false;
                bool clusters = false;
                uint32_t lights = 0;   // 방향광 1 + 점광 lights − 1
                bool ok = true;
                std::chrono::steady_clock::time_point start;
                std::vector<double> ticks;
                double msPerFrame = 0;
            };
            struct Own { DeferredPerfBlock* self; uint32_t phase; };

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            std::unique_ptr<Rig> rigs[2];
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSets[2][2];   // [rig][0 deferred, 1 forward]
            ShaderResourceSet* current = nullptr;
            std::vector<Config> configs;
            std::vector<Own> own;
            CopyTarget tiny;
            std::chrono::steady_clock::time_point last;
            uint32_t pending = 0, done = 0;
            bool failed = false;
            bool merged = false;

            void apply(Config& c) {
                Rig& r = *rigs[c.rig];
                r.setPointLights(c.lights - 1);
                View3D& v = c.deferred ? r.deferredView : r.forwardView;
                c.ok = v.setLightClustersEnabled(c.clusters) || !c.clusters;
                target->setPredecessor(0, c.deferred ? r.deferredLast : r.forwardLast);
                current = &blitSets[c.rig][c.deferred ? 0 : 1];
            }

            static void onOwn(const ReadbackResult& r, void* user) {
                const auto now = std::chrono::steady_clock::now();
                const Own* o = static_cast<const Own*>(user);
                DeferredPerfBlock* self = o->self;
                --self->pending;
                if (r.result != GfxResult::OK) { YR_LOG("[deferredperf] own readback %u failed\n", o->phase); self->failed = true; return; }
                Config& c = self->configs[o->phase];
                c.msPerFrame = std::chrono::duration<double, std::milli>(now - c.start).count() / double(PHASE - WARM);
                ++self->done;
            }
        };
    }

    GpuTestBlock* createDeferredPerfBlock() { return new DeferredPerfBlock(); }
}
