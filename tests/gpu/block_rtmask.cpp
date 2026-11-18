// rtmask 블록(spec-09d RTD-a): 광선 그림자 마스크(LitShadowMode::RAY_MASK, RayShadowMask)를 기준 판과 같은 장면으로 그려 찍는 패스의 두 칸
// (왼쪽 기준 | 오른쪽 마스크)을 비교합니다. 기준은 그림자 맵(SHADOW_MAP, 기본) 또는 ray query 인라인(RAY_QUERY, YR_RTMASK_REF=inline)이고
// — 한 실행에 LitPipeline 둘 — 모두 LitOutput::HDR(RGBA16F) forward 입니다.
// 마스크 칸은 깊이·법선 선행(LitPipeline::depthNormalPrepass) → RayShadowMask → 주 패스(깊이 공유 + LOAD)이고 그림자 아틀라스를 주지 않습니다
// (spec-09d 축 5 — 마스크 판은 그림자 종류가 없음). 기준 칸은 아틀라스(방향광 캐스케이드 하나 + 스폿 칸 하나).
// 장면: 바닥 + 불투명 상자 넷 + 반투명 상자 하나(BLENDED — 두 판 모두 그림자 없음, spec-09d 축 6) + 점광 바로 위 불투명 상자 하나(빛을 지나친
// 광선이 맞는 자리), 방향광·스폿(그림자 칸 있음)·점광(칸 없음),
// 모든 빛에 광선 그림자 표시(SceneLightBase::setRayShadow). 씬 하나에 SceneAccelBuilder 하나.
// 프레임(--frames 6,7,8,9,10 으로 찍음, 앞은 데움):
//   6   방향광만(점·스폿 세기 0 — 마스크 패스의 미리 거름), FULL. 검사: |차| > 0.02 + 0.03 × 값 픽셀이 인라인 기준 ≤ 0.25%(같은 광선 — 실측
//       274 픽셀은 모두 반투명 상자: 마스크 판의 반투명 면은 뒤 불투명 면의 마스크를 읽는 알려진 틀림, yr_ray_shadow_mask.h "읽는 계약"),
//       그림자 맵 기준 ≤ 0.8%(PCF·바이어스 가장자리 + 반투명, 실측 0.72%).
//   7   빛 셋, FULL. 검사: 마스크가 기준보다 밝은 픽셀 ≤ 0.45%(마스크는 점광 그림자를 더할 뿐, 실측 0.39%), 어두운 픽셀 0.2%~4%(점광
//       그림자가 지되 빛을 지나친 광선의 거짓 그림자는 없음, 실측 2.8%).
//   8   HALF, 9 QUARTER. 검사: 프레임 7(FULL) 과 다른 픽셀 ≤ 0.4%·0.71%(깊이 인식 업샘플의 가장자리, 실측 0.32%·0.61% — 돌연변이로
//       무게·대표 픽셀 자리를 잡는 문턱).
//   10  FULL, 점광 광선 그림자 끔. 검사: 프레임 7 보다 밝은 픽셀 ≥ 0.2%, 어두운 픽셀 ≤ 0.1%, 기준과의 차는 프레임 6 과 같은 문턱(표시 비트가
//       빛 번호에 맞음).
// RAY_QUERY 가 없는 백엔드는 LitPipeline::create(…, RAY_MASK)·RayShadowMask::create 가 실패하는 길(lastResult·lastReason)을 적고 아무것도
// 그리지 않은 채 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ray_shadow_mask.h"
#include "../../src/math/yr_projection.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        // 시험 손잡이 YR_PREPASS=surface(spec-09c RT4a): 깊이 선행을 표면 판(depthSurfacePrepass, RGBA16_FLOAT — 법선 맵 적용 법선)으로.
        const bool SURFACE_PREPASS = std::getenv("YR_PREPASS") && std::strcmp(std::getenv("YR_PREPASS"), "surface") == 0;
        class RtMaskBlock final : public GpuTestBlock, public PassRecorder {
        public:
            RtMaskBlock() {
                const char* ref = std::getenv("YR_RTMASK_REF");
                inlineRef = ref && std::strcmp(ref, "inline") == 0;
                for (View3D* v : { &refView, &maskView }) {
                    v->addScene(&scene);
                    v->camera.attachTo(&cam);
                    v->setPerspective(fovY, zNear, 100.0f);
                    v->setExposure(0.8f);
                }
                cam.setLocalPosition(vec3(0, 2.2f, -1.0f));
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.3f));
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                dirDir = vec3(0.6f, -0.5f, 0.5f);
                dirDir = dirDir / dirDir.length();
                dirT.setLocalRotation(fromZ(dirDir));
                dir.setType(LightType::DIRECTIONAL); dir.setIntensity(1.4f); dir.setColor(vec3(1.0f, 0.95f, 0.85f));
                dir.source.attachTo(&dirT);
                spotPos = vec3(-2.5f, 3.5f, 5.0f);
                spotDir = vec3(-0.6f, -0.6f, 9.0f) - spotPos;
                spotDir = spotDir / spotDir.length();
                spotT.setLocalPosition(spotPos);
                spotT.setLocalRotation(fromZ(spotDir));
                spot.setType(LightType::SPOT); spot.setRange(spotRange); spot.setIntensity(spotIntensity); spot.setColor(vec3(1.0f, 0.5f, 0.3f));
                spot.setSpotAngles(0.35f, spotOuter);
                spot.source.attachTo(&spotT);
                pointT.setLocalPosition(vec3(1.6f, 1.6f, 8.0f));
                point.setType(LightType::POINT); point.setRange(7.0f); point.setIntensity(pointIntensity); point.setColor(vec3(0.3f, 0.6f, 1.0f));
                point.source.attachTo(&pointT);
                for (SceneLight<>* l : { &dir, &spot, &point }) {
                    l->setRayShadow(true);
                    scene.addLight(l);
                }
                for (View3D* v : { &cascadeView, &spotView }) {
                    v->addScene(&scene);
                    v->setLightsEnabled(false);
                }
                cascadeView.camera.attachTo(&cascadeT);
                spotView.camera.attachTo(&spotT);
            }
            ~RtMaskBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (refNode) { refView.removeTarget(refNode.get()); }   // 건너뛴 길(RAY_QUERY 없음)에서는 노드가 없음
                if (preNode) { maskView.removeTarget(preNode.get()); }
                if (maskNode) { maskView.removeTarget(maskNode.get()); }
                maskView.setRayShadowMask(nullptr);
                mask.setAccel(nullptr);
                atlas.clearTarget();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64 || (W & 1u)) { YR_LOG("[rtmask] size must be at least 64x64 with an even width\n"); return false; }
                pw = W / 2;
                const bool rq = Graphics::supports(GfxFeature::RAY_QUERY);
                if (!maskLit.create(LitOutput::HDR, LitShadowMode::RAY_MASK, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, SURFACE_PREPASS ? BitFlags<LitExtraKind>(LitExtraKind::SURFACE_PREPASS) : BitFlags<LitExtraKind>{})) {
                    YR_LOG("[rtmask] LitPipeline::create(RAY_MASK) failed: RAY_QUERY %u result %u reason %u\n", unsigned(rq),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    const bool expected = !rq && Graphics::lastResult() == GfxResult::UNSUPPORTED && !maskLit.isCreated();
                    const bool nodeFails = !mask.create();
                    YR_LOG("[rtmask] RayShadowMask::create %s: result %u reason %u\n", nodeFails ? "failed" : "succeeded",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    if (expected) { GpuTest::skipped("RAY_QUERY"); }
                    return expected && nodeFails;
                }
                if (maskLit.getShadowMode() != LitShadowMode::RAY_MASK || maskLit.shadow().isValid()) {
                    YR_LOG("[rtmask] mask pipeline: shadow mode getter or a shadow kind registered\n");
                    return false;
                }
                if (!mask.create()) { YR_LOG("[rtmask] RayShadowMask::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!refLit.create(LitOutput::HDR, inlineRef ? LitShadowMode::RAY_QUERY : LitShadowMode::SHADOW_MAP) || !buildScene() || !buildShadow()) {
                    return false;
                }
                YR_LOG("[rtmask] reference: %s\n", inlineRef ? "ray query inline" : "shadow map");

                RenderPassCreationOptions fo;
                fo.width = pw;
                fo.height = H;
                fo.color[0].format = TextureFormat::RGBA16_FLOAT;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass rp = Graphics::createRenderPass(fo);
                RenderPassCreationOptions pre;
                pre.width = pw;
                pre.height = H;
                pre.color[0].format = SURFACE_PREPASS ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                if (SURFACE_PREPASS) { YR_LOG("[rtmask] prepass: surface (RGBA16_FLOAT, depthSurfacePrepass)\n"); }
                pre.color[0].sampledAfter = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass pp = rp ? Graphics::createRenderPass(pre) : RenderPass();
                fo.depth.load = LoadOp::LOAD;
                fo.depth.shareFrom = pp;
                RenderPass kp = pp ? Graphics::createRenderPass(fo) : RenderPass();
                if (!kp) { YR_LOG("[rtmask] panel passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                refNode = makeUnique<PassGraph>(rp);
                preNode = makeUnique<PassGraph>(pp);
                maskNode = makeUnique<PassGraph>(kp);
                refNode->setPredecessor(-5, &atlasNode);   // 인라인 판의 스폿도 그림자 맵
                if (!accel.setScene(&scene)) { YR_LOG("[rtmask] SceneAccelBuilder::setScene\n"); return false; }
                refNode->setPredecessor(-6, &accel);
                RayShadowMaskInput in;
                in.depth = pp.depthTarget();
                in.normal = pp.colorTarget(0);
                maskView.setRayShadowMask(&mask);
                if (!mask.setInput(in) || !mask.setAccel(&accel) || maskView.getRayShadowMask() != &mask) { YR_LOG("[rtmask] mask setInput / setAccel\n"); return false; }
                if (!refView.addTarget(refNode.get(), 0, refLit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[rtmask] reference addTarget\n"); return false; }
                const ScenePass preKind = (SURFACE_PREPASS ? maskLit.depthSurfacePrepass() : maskLit.depthNormalPrepass());
                const ScenePass mainKinds[2] = { maskLit.opaque(), maskLit.transparent() };
                if (!maskView.addTarget(preNode.get(), 0, &preKind, 1) || !maskView.addTarget(maskNode.get(), 0, mainKinds, 2)) {
                    YR_LOG("[rtmask] mask addTarget\n");
                    return false;
                }
                // 그래프: 선행(보기 뒤) → 마스크(빌더 뒤) → 마스크 주 패스
                mask.setPredecessor(0, preNode.get());
                mask.setPredecessor(1, &accel);
                maskNode->setPredecessor(1, &mask);   // 키 0 은 보기(addTarget)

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
                const Texture results[2] = { rp.colorTarget(0), kp.colorTarget(0) };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[rtmask] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, refNode.get());
                node.setPredecessor(1, maskNode.get());
                return cascade();
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                const bool dirOnly = frame == 6;
                spot.setIntensity(dirOnly ? 0.0f : spotIntensity);
                point.setIntensity(dirOnly ? 0.0f : pointIntensity);
                point.setRayShadow(frame != 10);
                mask.setResolution(frame == 8 ? RayShadowMaskResolution::HALF : frame == 9 ? RayShadowMaskResolution::QUARTER : RayShadowMaskResolution::FULL);
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push = int32_t(pw);
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[rtmask] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                Array<float> refPanel(size_t(pw) * H * 3), maskPanel(size_t(pw) * H * 3);
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < pw; ++x) {
                        for (int c = 0; c < 3; ++c) {
                            refPanel[(size_t(y) * pw + x) * 3 + c] = value(x, y, c);
                            maskPanel[(size_t(y) * pw + x) * 3 + c] = value(pw + x, y, c);
                        }
                    }
                }
                struct Diff { uint32_t over, darker, brighter, lit; float worst; };
                // a 를 기준으로 b 의 차: 성분마다 |차| ≤ 0.02 + 0.03 × 값 을 넘으면 넘음(합이 작으면 어두움)
                auto compare = [&](const Array<float>& a, const Array<float>& b) {
                    Diff d{ 0, 0, 0, 0, 0.0f };
                    for (size_t i = 0; i < size_t(pw) * H; ++i) {
                        bool bad = false, any = false;
                        float sa = 0.0f, sb = 0.0f;
                        for (int c = 0; c < 3; ++c) {
                            const float va = a[i * 3 + c], vb = b[i * 3 + c];
                            bad = bad || std::abs(va - vb) > 0.02f + 0.03f * yr::max(std::abs(va), std::abs(vb));
                            d.worst = yr::max(d.worst, std::abs(va - vb));
                            any = any || vb > 0.02f;
                            sa += va;
                            sb += vb;
                        }
                        d.lit += any ? 1u : 0u;
                        if (bad) {
                            ++d.over;
                            if (sb < sa) { ++d.darker; } else { ++d.brighter; }
                        }
                    }
                    return d;
                };
                const uint32_t total = pw * H;
                const Diff vsRef = compare(refPanel, maskPanel);
                YR_LOG("[rtmask] frame %u (%s): mask vs %s over %u of %u (darker %u, brighter %u, max %.4g), lit %u\n",
                       frame, frame == 6 ? "directional, FULL" : frame == 8 ? "HALF" : frame == 9 ? "QUARTER" : frame == 10 ? "point ray shadow off" : "FULL",
                       inlineRef ? "inline" : "shadow map", vsRef.over, total, vsRef.darker, vsRef.brighter, vsRef.worst, vsRef.lit);
                if (vsRef.lit < total / 4) { YR_LOG("[rtmask] frame %u: too few lit pixels\n", frame); return false; }
                const uint32_t sameLimit = inlineRef ? total / 400 : total / 125;   // 프레임 6·10 의 기준과 차(머리말)
                if (frame == 6) { return vsRef.over <= sameLimit; }
                if (frame == 7) {
                    full = std::move(maskPanel);
                    return vsRef.brighter <= total * 45 / 10000 && vsRef.darker >= total / 500 && vsRef.darker <= total * 4 / 100;
                }
                if (frame == 10 && vsRef.over > sameLimit) { return false; }
                if (full.empty()) { YR_LOG("[rtmask] frame %u: no frame 7 reference (capture 7 too) — not judged\n", frame); return true; }
                const Diff vsFull = compare(full, maskPanel);
                YR_LOG("[rtmask] frame %u: vs frame 7 (FULL) over %u (darker %u, brighter %u, max %.4g)\n", frame, vsFull.over, vsFull.darker, vsFull.brighter, vsFull.worst);
                if (frame == 8) { return vsFull.over <= total / 250; }
                if (frame == 9) { return vsFull.over <= total / 140; }
                if (frame == 10) { return vsFull.brighter >= total / 500 && vsFull.darker <= total / 1000; }
                return true;
            }

        private:
            static constexpr uint32_t ATLAS = 2048;
            const float fovY = 0.9f, zNear = 0.1f, splitFar = 40.0f;
            const float spotRange = 16.0f, spotOuter = 0.6f, spotIntensity = 30.0f, pointIntensity = 6.0f;
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, pw = 0;
            bool skipped = false, inlineRef = false;
            View3D refView, maskView, cascadeView, spotView;
            Scene3D<> scene;
            SceneAccelBuilder accel;
            RayShadowMask mask;
            Transform3D<> cam, dirT, spotT, pointT, cascadeT;
            SceneLight<> dir, spot, point;
            vec3 dirDir, spotPos, spotDir;
            LitPipeline refLit, maskLit;
            LitMaterial refMats[6], maskMats[6];   // 5 = 반투명
            Mesh floorMesh, boxMesh;
            Transform3D<> floorT, boxT[6];
            RenderItem3D<> floorItem, boxItem[6];
            UniquePtr<PassGraph> refNode, preNode, maskNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            Texture atlasTex;
            Array<float> full;   // 프레임 7 의 마스크 칸

            static quat fromZ(const vec3& d) {
                const vec3 z(0, 0, 1);
                const vec3 axis(z.y * d.z - z.z * d.y, z.z * d.x - z.x * d.z, z.x * d.y - z.y * d.x);
                const float s = axis.length(), c = z.dot(d);
                if (s < 1e-6f) { return quat(); }
                return quat::rotation(axis / s, std::atan2(s, c));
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

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, const vec3& at, const vec3& half_, int material) {
                t.setLocalPosition(at);
                it.setLocalAABB(AABB3D(vec4(-half_.x, -half_.y, -half_.z, 0), vec4(half_.x, half_.y, half_.z, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(&refMats[material]);
                for (const ScenePass k : { (SURFACE_PREPASS ? maskLit.depthSurfacePrepass() : maskLit.depthNormalPrepass()), maskLit.opaque(), maskLit.transparent() }) { it.setPassMaterial(k, &maskMats[material]); }
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            /// 아틀라스 2048²: 방향광 캐스케이드(왼쪽 위 1024²) + 스폿(오른쪽 위 1024²).
            bool buildShadow() {
                RenderPassCreationOptions ao;
                ao.width = ATLAS; ao.height = ATLAS;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                if (!ap) { YR_LOG("[rtmask] atlas pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                atlasNode.setPass(ap);
                atlasTex = ap.depthTarget();
                const ScenePass sk = refLit.shadow();
                const float cell = float(ATLAS / 2);
                if (!atlas.setTarget(&atlasNode, 1, &sk, 1) || !atlas.addView(&cascadeView, 10, 0.0f, 0.0f, cell, cell)
                    || !atlas.addView(&spotView, 11, cell, 0.0f, cell, cell)) {
                    YR_LOG("[rtmask] shadow setup\n");
                    return false;
                }
                refView.setShadowAtlas(&atlasTex);
                return true;
            }

            bool cascade() {
                CsmCascade c;
                if (!csmCascade(cam.getGlobalTransform(), fovY, float(pw) / float(H), dirDir, zNear, splitFar, ATLAS / 2, &c)) { YR_LOG("[rtmask] csmCascade\n"); return false; }
                cascadeT.setLocalPosition(c.position);
                cascadeT.setLocalRotation(c.rotation);
                cascadeView.setProjectionMatrix(c.projection);
                ShadowSlot slot;
                slot.viewProj = c.viewProj;
                slot.rect = vec4(0.0f, 0.0f, 0.5f, 0.5f);
                slot.splitFar = splitFar;
                if (!dir.setShadow(&slot, 1, 0.03f, 0.0f)) { YR_LOG("[rtmask] dir setShadow\n"); return false; }
                const cmat4 proj = perspective<cmat4>(2.0f * spotOuter, 1.0f, 0.2f, spotRange, ClipConvention::STANDARD);
                spotView.setProjectionMatrix(proj);
                cmat4 inv;
                if (!spotT.getGlobalTransform().affineInverse(&inv)) { YR_LOG("[rtmask] spot inverse\n"); return false; }
                ShadowSlot s;
                s.viewProj = proj * inv;
                s.rect = vec4(0.5f, 0.0f, 0.5f, 0.5f);
                if (!spot.setShadow(&s, 1, 0.03f, 0.0f)) { YR_LOG("[rtmask] spot setShadow\n"); return false; }
                return true;
            }

            bool buildScene() {
                struct M { vec4 base; float metal, rough; vec3 emissive; };
                const M ms[6] = {
                    { vec4(0.7f, 0.7f, 0.65f, 1), 0.0f, 0.8f, vec3(0, 0, 0) },        // 바닥
                    { vec4(0.9f, 0.2f, 0.15f, 1), 0.0f, 0.35f, vec3(0, 0, 0) },
                    { vec4(0.95f, 0.8f, 0.4f, 1), 1.0f, 0.25f, vec3(0, 0, 0) },        // 금속
                    { vec4(0.2f, 0.5f, 0.9f, 1), 0.3f, 0.6f, vec3(0.6f, 0.3f, 0.1f) }, // 방출
                    { vec4(0.6f, 0.9f, 0.5f, 1), 0.0f, 0.1f, vec3(0, 0, 0) },          // 매끈
                    { vec4(0.3f, 0.9f, 0.9f, 0.4f), 0.0f, 0.5f, vec3(0, 0, 0) },       // 반투명
                };
                bool ok = true;
                for (int i = 0; i < 6; ++i) {
                    const LitMode mode = i == 5 ? LitMode::BLENDED : LitMode::SOLID;
                    for (LitMaterial* m : { &refMats[i], &maskMats[i] }) {
                        ok = ok && m->create(m == &refMats[i] ? refLit : maskLit, mode) && m->setBaseColor(ms[i].base) && m->setMetallic(ms[i].metal)
                            && m->setRoughness(ms[i].rough) && m->setEmissive(ms[i].emissive);
                    }
                }
                // 판 표시: 마스크 판은 불투명·반투명만(깊이·법선 선행은 보통 판), 반투명 표시는 BLENDED 만
                if (ok && (!maskMats[0].usesRayShadowMaskViewSet(maskLit.opaque()) || maskMats[0].usesRayShadowMaskViewSet((SURFACE_PREPASS ? maskLit.depthSurfacePrepass() : maskLit.depthNormalPrepass()))
                           || !maskMats[5].usesRayShadowMaskViewSet(maskLit.transparent()) || refMats[0].usesRayShadowMaskViewSet(refLit.opaque())
                           || !refMats[5].isTranslucent() || refMats[0].isTranslucent())) {
                    YR_LOG("[rtmask] mask view set / translucent flags\n");
                    return false;
                }
                {
                    const vec3 c(0, 0, 0), u(0, 0, 15), v(10, 0, 0), n(0, 1, 0);
                    floorMesh = makeQuads(&c, &u, &v, &n, 1);
                }
                {
                    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1), h(0.6f, 0.6f, 0.6f);
                    const vec3 ns[6] = { X, X * -1.0f, Y, Y * -1.0f, Z, Z * -1.0f };
                    const vec3 us[6] = { Y * h.y, Z * h.z, Z * h.z, X * h.x, X * h.x, Y * h.y };
                    const vec3 vs[6] = { Z * h.z, Y * h.y, X * h.x, Z * h.z, Y * h.y, X * h.x };
                    const vec3 cs[6] = { X * h.x, X * -h.x, Y * h.y, Y * -h.y, Z * h.z, Z * -h.z };
                    boxMesh = makeQuads(cs, us, vs, ns, 6);
                }
                if (!ok || !floorMesh || !boxMesh) { YR_LOG("[rtmask] materials or meshes (%u)\n", unsigned(Graphics::lastResult())); return false; }
                place(floorItem, floorT, floorMesh, 6, vec3(0, -0.6f, 10.0f), vec3(10, 0.01f, 15), 0);
                // 5 = 반투명, 6 = 점광 바로 위(빛을 지나친 광선이 맞는 자리 — 점·스폿 광선은 빛 앞에서 멈춤)
                const vec3 at[6] = { vec3(-1.4f, 0.0f, 6.5f), vec3(0.2f, 0.0f, 8.0f), vec3(1.6f, 0.0f, 6.0f), vec3(-0.4f, 0.0f, 10.5f), vec3(2.2f, 0.8f, 10.0f),
                                     vec3(1.6f, 2.6f, 8.0f) };
                for (int i = 0; i < 6; ++i) {
                    boxT[i].setLocalRotation(quat::rotation(vec3(0, 1, 0), 0.4f * float(i + 1)));
                    place(boxItem[i], boxT[i], boxMesh, 36, at[i], vec3(0.9f, 0.9f, 0.9f), i == 5 ? 1 : 1 + i);
                }
                return true;
            }
        };
    }

    GpuTestBlock* createRtMaskBlock() { return new RtMaskBlock; }
}
