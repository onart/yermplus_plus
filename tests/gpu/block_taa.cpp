// taa 블록(spec-09c RT4b): TAA(TemporalAA) — 깊이 선행 모션(LitPipeline::depthNormalMotionPrepass) + HDR 주 패스(opaque) → TemporalAA →
// ToneMapper(곡선 NONE, 노출 1, 찍는 RGBA16_FLOAT 타깃에 sRGB 인코딩). 프레임마다 ToneMapper::setSource(&taa.output()) 를 그래프 전에 부릅니다.
//   장면  직교 카메라(화면 = 월드 x [camX, camX + 16] × y [0, 9], 16 px/월드)가 z = 6 의 바닥 체커(1×1 칸, 방출 두 색, STATIC)와 z = 5 의
//         상자 면(3×3, z 축 0.3 rad 기울임, 방출 한 색, DYNAMIC)을 봅니다. 기본색은 검정·환경광 0 이라 HDR = 방출 그대로.
//   A     프레임 1(기록 없음)과 3(정지, 기록 있음): 결과 = 이번 HDR(톤 매핑 sRGB 로 비교). 프레임 3 의 선행 모션이 0(정지 — 모서리 픽셀의
//         맞는 기록이 클리핑에 끌리지 않는지도 여기서 봄).
//   B     프레임 5~10: 카메라 +x 1.5 px(바닥 기록이 텍셀 사이 — Catmull-Rom 이 쌍선형과 다름), 상자 화면 −y 3 px 씩. 프레임 9·10 의 결과가
//         CPU 로 되풀이한 TAA(해석적 이번 색·깊이·모션, 3×3 최근접 깊이 모션, Catmull-Rom 다섯 탭을 쌍선형으로, 클리핑, 밝기 가중, 반정밀도
//         기록)와 모든 픽셀에서 같음 — 두 프레임은 기록 핑퐁의 서로 다른 짝이라 톤 매핑 원본 맞바꿈도 봄. 허용 차 sRGB 0.006, android 빌드만
//         0.03(S23 Adreno 가 상자 가장자리에서 최대 0.023 — 원인 미확정).
//   C     프레임 11~30: 멈추고 지터 켬(8 표본, 11 에 invalidate). 프레임 30 의 결과가 CPU 로 되풀이한 TAA(프레임마다 지터 표본 자리의
//         해석적 덮임으로 이번 색을 짓고 taa.frag 와 같은 클리핑·밝기 가중 섞기, 기록은 반정밀도로 반올림)와 모든 픽셀에서 같고, 상자
//         기울어진 가장자리에 사이 값(계단 없앰)이 있음.
//   D     프레임 32 cutHistory·34 invalidate: 그 프레임은 기록 없음(historyUsed 거짓) → 결과 = 이번 HDR. 33 은 다시 기록 있음.
//   E     프레임 36 날카롭게 하기 1 + 끊김: 결과 = max(c + (c − 십자 평균), 0)(CPU).
//   거절  setup 에서 MSAA(표본 4) 타깃 보기: TemporalAA::setView·View3D::setJitter·지터 켠 보기의 addTarget 이 조용히 false + TEMPORAL_MULTISAMPLE.
// --frames 40 이상, 크기 256×144.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_temporal.h"
#include "../../src/math/yr_projection.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        class TaaBlock final : public GpuTestBlock {
        public:
            static constexpr float SPAN_X = 16.0f, SPAN_Y = 9.0f, PX = 16.0f, BOX_TURN = 0.3f, BOX_HALF = 1.5f;
            static constexpr uint32_t CHECKS = 8;
            static constexpr uint32_t CHECK_FRAMES[CHECKS] = { 1, 3, 9, 10, 30, 32, 34, 36 };

            TaaBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setProjectionMatrix(orthographic<cmat4>(0.0f, SPAN_X, 0.0f, SPAN_Y, 0.1f, 20.0f, ClipConvention::STANDARD));
                scene.setAmbient(vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 0.0f));
                for (uint32_t i = 0; i < CHECKS; ++i) { readers[i * 2] = { this, i, false }; readers[i * 2 + 1] = { this, i, true }; }
            }
            ~TaaBlock() override {
                if (preNode) { view.removeTarget(preNode.get()); }
                if (hdrNode) { view.removeTarget(hdrNode.get()); }
                if (msaaNode) { rejectView.removeTarget(msaaNode.get()); }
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
                if (W != 256 || H != 144) { YR_LOG("[taa] size must be 256x144\n"); return false; }
                for (TextureFormat f : { TextureFormat::RGBA16_FLOAT, TextureFormat::RG16_FLOAT }) {
                    if (!Graphics::supportsFormat(f, FormatUsage::COLOR_TARGET)) { YR_LOG("[taa] format %u is not a color target here\n", unsigned(f)); return false; }
                }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::NORMAL_MOTION_PREPASS)) {
                    YR_LOG("[taa] LitPipeline::create\n");
                    return false;
                }
                bool ok = true;
                for (uint32_t i = 0; i < 3; ++i) {
                    ok = ok && mats[i].create(lit, LitMode::SOLID) && mats[i].setBaseColor(vec4(0, 0, 0, 1)) && mats[i].setEmissive(EMISSIVE[i]) && mats[i].setDoubleSided(true);
                }
                if (!ok) { YR_LOG("[taa] materials\n"); return false; }
                checker[0] = checkerMesh(0);
                checker[1] = checkerMesh(1);
                boxMesh = quadMesh(-BOX_HALF, -BOX_HALF, BOX_HALF, BOX_HALF, 0.0f);
                if (!checker[0] || !checker[1] || !boxMesh) { YR_LOG("[taa] meshes\n"); return false; }
                place(floorItems[0], floorT, checker[0], &mats[0], SceneMotion::STATIC, uint32_t(CHECKER_QUADS) * 6, AABB3D(vec4(-4, -2, 5.9f, 0), vec4(44, 11, 6.1f, 0)));
                place(floorItems[1], floorT, checker[1], &mats[1], SceneMotion::STATIC, uint32_t(CHECKER_QUADS) * 6, AABB3D(vec4(-4, -2, 5.9f, 0), vec4(44, 11, 6.1f, 0)));
                place(boxItem, boxT, boxMesh, &mats[2], SceneMotion::DYNAMIC, 6, AABB3D(vec4(-2.2f, -2.2f, -0.1f, 0), vec4(2.2f, 2.2f, 0.1f, 0)));

                // 선행(모션) → HDR 주 패스(깊이 이어받음) → TAA → 톤 매핑(찍는 노드)
                RenderPassCreationOptions pre;
                pre.width = W; pre.height = H;
                pre.color[0].format = TextureFormat::RG16_FLOAT;
                pre.color[1].format = TextureFormat::RG16_FLOAT;
                pre.color[1].sampledAfter = true;
                pre.color[1].copySource = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass pp = Graphics::createRenderPass(pre);
                RenderPassCreationOptions fo;
                fo.width = W; fo.height = H;
                fo.color[0].format = TextureFormat::RGBA16_FLOAT;
                fo.color[0].sampledAfter = true;
                fo.color[0].copySource = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                fo.depth.load = LoadOp::LOAD;
                fo.depth.store = StoreOp::STORE;
                fo.depth.sampledAfter = true;   // TAA 가 읽음(이어받은 깊이를 주 패스가 셰이더 읽기로 넘김)
                fo.depth.shareFrom = pp;
                RenderPass hp = pp ? Graphics::createRenderPass(fo) : RenderPass();
                if (!hp) { YR_LOG("[taa] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                preNode = std::make_unique<PassGraph>(pp);
                hdrNode = std::make_unique<PassGraph>(hp);
                taaNode = std::make_unique<PassGraph>(RenderPass());
                const ScenePass preKind = lit.depthNormalMotionPrepass();
                const ScenePass mainKind = lit.opaque();
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(hdrNode.get(), 0, &mainKind, 1)) { YR_LOG("[taa] addTarget\n"); return false; }
                hdrNode->setPredecessor(1, preNode.get());
                if (!taa.create() || !taa.setView(&view) || !taa.setSources(hp.colorTarget(0), hp.depthTarget(), pp.colorTarget(1), TemporalAAMotion::RG)
                    || !taa.setTarget(taaNode.get(), 0) || !taa.setRenderScale(1.0f)) {
                    YR_LOG("[taa] TemporalAA setup (result %u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                taaNode->setPredecessor(1, hdrNode.get());
                taaNode->setPredecessor(2, preNode.get());
                if (!tone.create()) { YR_LOG("[taa] ToneMapper::create\n"); return false; }
                tone.setCurve(ToneMapCurve::NONE);
                tone.setExposure(1.0f);
                if (!tone.setTarget(target, 0)) { YR_LOG("[taa] ToneMapper::setTarget\n"); return false; }
                target->setPredecessor(1, taaNode.get());
                for (uint32_t i = 0; i < CHECKS; ++i) {
                    hdrCopies[i] = Graphics::createColorCopyTarget(hp, 0, CopyTargetKind::BUFFER);
                    outCopies[i] = Graphics::createColorCopyTarget(node.getPass(), 0, CopyTargetKind::BUFFER);
                    if (!hdrCopies[i] || !outCopies[i]) { YR_LOG("[taa] copy targets (%u)\n", unsigned(Graphics::lastResult())); return false; }
                }
                motionCopy = Graphics::createColorCopyTarget(pp, 1, CopyTargetKind::BUFFER);
                rejectOk = checkRejections();
                pose(0);
                YR_LOG("[taa] ready, MSAA rejections %s\n", rejectOk ? "ok" : "WRONG");
                return true;
            }

            void update(uint32_t frame) override {
                if (frame >= 2 && frame - 1 < sizeof(used)) { used[frame - 1] = taa.historyUsed(); }   // 틀은 읽기가 남으면 --frames 뒤로도 돎
                if (frame == 3) { preNode->copyColorAfter(1, motionCopy); }
                if (frame == 4) { ++pending; Graphics::readback(motionCopy, onMotion, this); }
                if (frame >= 5 && frame <= 10) { pose(frame - 4); }
                if (frame == 11) { view.setJitter(true, 8); taa.invalidate(); }   // C 는 깨끗한 기록에서(B 의 드러남 고스트를 지움)
                if (frame == 32 || frame == 36) { view.cutHistory(); }
                if (frame == 34) { taa.invalidate(); }
                if (frame == 36) { taa.setSharpen(1.0f); }
                if (frame == 37) { taa.setSharpen(0.0f); }
                tone.setSource(&taa.output());   // 이번 실행이 그릴 TAA 결과(번갈아 — 세트는 맞바꿈)
                for (uint32_t i = 0; i < CHECKS; ++i) {
                    if (CHECK_FRAMES[i] == frame) {
                        hdrNode->copyColorAfter(0, hdrCopies[i]);
                        target->copyColorAfter(0, outCopies[i]);
                        checkCam[i] = camX;
                    }
                    if (CHECK_FRAMES[i] + 1 == frame) {
                        pending += 2;
                        Graphics::readback(hdrCopies[i], onReadback, &readers[i * 2]);
                        Graphics::readback(outCopies[i], onReadback, &readers[i * 2 + 1]);
                    }
                }
            }

            bool busy() const override { return pending > 0; }
            bool passed() const override {
                const bool flags = !used[1] && used[2] && used[3] && used[10] && used[30] && !used[32] && used[33] && !used[34] && !used[36];
                YR_LOG("[taa] history used 1:%d 3:%d 30:%d 32:%d 33:%d 34:%d 36:%d — %s\n", int(used[1]), int(used[3]), int(used[30]), int(used[32]),
                       int(used[33]), int(used[34]), int(used[36]), flags ? "ok" : "WRONG");
                YR_LOG("[taa] equal-to-current bad: A1 %u A3 %u B9 %u B10 %u C %u D32 %u D34 %u (checked %u px), E sharpen bad %u, max err %.5f\n",
                       bad[0], bad[1], bad[2], bad[3], bad[4], bad[5], bad[6], checkedB, bad[7], worstEqual);
                YR_LOG("[taa] C edge pixels %u (antialiased %u), mean err %.4f, max err %.4f; colors bad %u; reads %u; rejections %s\n",
                       edgePixels, aaPixels, edgePixels ? edgeErrSum / float(edgePixels) : 0.0f, edgeErrMax, colorBad, reads, rejectOk ? "ok" : "WRONG");
                bool allBad = false;
                for (uint32_t i = 0; i < CHECKS; ++i) { allBad = allBad || bad[i] != 0; }
                YR_LOG("[taa] still frame 3 motion max %g px at (%u, %u) (read %d)\n", motionMax, motionX, motionY, int(motionRead));
                return flags && rejectOk && motionRead && motionMax < 1e-3f && reads == CHECKS * 2 && !allBad && colorBad == 0 && checkedB == 2 * W * H && edgePixels > 50 && aaPixels > 30
                    && edgeErrMax < 0.01f;
            }

        private:
            struct Reader { TaaBlock* self; uint32_t check; bool out; };
            static constexpr int CHECKER_X0 = -4, CHECKER_X1 = 44, CHECKER_Y0 = -2, CHECKER_Y1 = 11;
            static constexpr int CHECKER_QUADS = (CHECKER_X1 - CHECKER_X0) * (CHECKER_Y1 - CHECKER_Y0) / 2;
            static inline const vec3 EMISSIVE[3] = { vec3(0.05f, 0.10f, 0.20f), vec3(0.30f, 0.25f, 0.05f), vec3(0.90f, 0.60f, 0.30f) };

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, floorT, boxT;
            LitPipeline lit;
            LitMaterial mats[3];   // 체커 둘·상자
            Mesh checker[2], boxMesh;
            RenderItem3D<> floorItems[2], boxItem;
            std::unique_ptr<PassGraph> preNode, hdrNode, taaNode, msaaNode;
            TemporalAA taa;
            ToneMapper tone;
            View3D rejectView;
            CopyTarget hdrCopies[CHECKS], outCopies[CHECKS];
            Reader readers[CHECKS * 2];
            std::vector<float> hdrData[CHECKS], outData[CHECKS];
            float checkCam[CHECKS]{};
            float camX = 0.0f, boxY = 0.0f;
            bool used[41]{};
            uint32_t pending = 0, reads = 0, bad[CHECKS]{}, colorBad = 0, checkedB = 0, edgePixels = 0, aaPixels = 0;
            float worstEqual = 0.0f, edgeErrSum = 0.0f, edgeErrMax = 0.0f;
            bool rejectOk = false;
            CopyTarget motionCopy;
            float motionMax = 0.0f;
            bool motionRead = false;
            uint32_t motionX = 0, motionY = 0;
            static void onMotion(const ReadbackResult& r, void* user) {
                TaaBlock* self = static_cast<TaaBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data) { return; }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < r.height; ++y) {
                    for (uint32_t x = 0; x < r.width; ++x) {
                        const float m = std::max(std::fabs(half(p + size_t(y) * r.rowBytes + size_t(x) * 4)), std::fabs(half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + 2)));
                        if (m > self->motionMax) { self->motionMax = m; self->motionX = x; self->motionY = y; }
                    }
                }
                self->motionRead = true;
            }

            /// 프레임 n 의 자세: 카메라 x = 1.5 px × n, 상자는 카메라 기준 x 고정·y 위로 3 px × n(화면 −y).
            void pose(uint32_t n) {
                camX = 1.5f / PX * float(n);
                boxY = 4.0f + 3.0f / PX * float(n);
                cam.setLocalPosition(vec3(camX, 0.0f, 0.0f));
                boxT.setLocalPosition(vec3(camX + 8.0f, boxY, 5.0f));
                boxT.setLocalRotation(quat::rotation(vec3(0, 0, 1), BOX_TURN));
            }

            /// MSAA(표본 4) 타깃과의 조합 거절(spec-09c Q13) — 모두 조용히 false + TEMPORAL_MULTISAMPLE.
            bool checkRejections() {
                if (!Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, 4)) {
                    YR_LOG("[taa] 4x MSAA RGBA8 not supported here, rejections skipped\n");
                    return true;
                }
                RenderPassCreationOptions mo;
                mo.width = 32; mo.height = 32;
                mo.color[0].format = TextureFormat::RGBA8_UNORM;
                mo.sampleCount = 4;
                RenderPass mp = Graphics::createRenderPass(mo);
                if (!mp) { YR_LOG("[taa] MSAA pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                msaaNode = std::make_unique<PassGraph>(mp);
                bool ok = rejectView.addTarget(msaaNode.get(), 0, nullptr, 0);   // 지터 끔: 받음(세트 1 조합만)
                const bool viewRejected = !taa.setView(&rejectView) && Graphics::lastReason() == GfxReason::TEMPORAL_MULTISAMPLE;
                const bool jitterRejected = !rejectView.setJitter(true, 8) && Graphics::lastReason() == GfxReason::TEMPORAL_MULTISAMPLE && !rejectView.isJitterOn();
                ok = ok && viewRejected && jitterRejected && taa.setView(&view);   // 거절은 아무것도 안 바꿈 — 원래 보기로
                View3D jittered;
                ok = ok && jittered.setJitter(true, 8);
                PassGraph other(mp);
                const bool addRejected = !jittered.addTarget(&other, 0, nullptr, 0) && Graphics::lastReason() == GfxReason::TEMPORAL_MULTISAMPLE;
                YR_LOG("[taa] rejections: setView %d setJitter %d addTarget %d\n", int(viewRejected), int(jitterRejected), int(addRejected));
                return ok && addRejected;
            }

            static Mesh quadMesh(float x0, float y0, float x1, float y1, float z) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const V vtx[4] = { { x0, y0, z, 0, 0, -1, 0, 0, 0, 0, 0, 1 }, { x0, y1, z, 0, 0, -1, 0, 1, 0, 0, 0, 1 },
                                   { x1, y1, z, 0, 0, -1, 1, 1, 0, 0, 0, 1 }, { x1, y0, z, 0, 0, -1, 1, 0, 0, 0, 0, 1 } };
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = vtx; mo.vertexCount = 4; mo.vertexStride = sizeof(V);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            /// 체커 칸 중 (x + y) 홀짝이 parity 인 것들(z = 6).
            static Mesh checkerMesh(int parity) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                std::vector<V> vtx;
                std::vector<uint16_t> idx;
                for (int y = CHECKER_Y0; y < CHECKER_Y1; ++y) {
                    for (int x = CHECKER_X0; x < CHECKER_X1; ++x) {
                        if (((x + y) & 1) != parity) { continue; }
                        const uint16_t b = uint16_t(vtx.size());
                        const float x0 = float(x), x1 = float(x + 1), y0 = float(y), y1 = float(y + 1);
                        vtx.push_back({ x0, y0, 6, 0, 0, -1, 0, 0, 0, 0, 0, 1 });
                        vtx.push_back({ x0, y1, 6, 0, 0, -1, 0, 1, 0, 0, 0, 1 });
                        vtx.push_back({ x1, y1, 6, 0, 0, -1, 1, 1, 0, 0, 0, 1 });
                        vtx.push_back({ x1, y0, 6, 0, 0, -1, 1, 0, 0, 0, 0, 1 });
                        for (uint16_t k : { 0, 1, 2, 0, 2, 3 }) { idx.push_back(uint16_t(b + k)); }
                    }
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, Material* material, SceneMotion motion, uint32_t count, const AABB3D& box) {
                it.setLocalAABB(box);
                it.setMotion(motion);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }
            static float encode(float c) {
                c = std::min(std::max(c, 0.0f), 1.0f);
                return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
            }
            static float decode(float e) { return e <= 0.04045f ? e / 12.92f : std::pow((e + 0.055f) / 1.055f, 2.4f); }

            static void onReadback(const ReadbackResult& r, void* user) {
                Reader* q = static_cast<Reader*>(user);
                TaaBlock* self = q->self;
                --self->pending;
                ++self->reads;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[taa] readback %u/%d: result %u %ux%u format %u\n", q->check, int(q->out), unsigned(r.result), r.width, r.height, unsigned(r.format));
                    self->bad[q->check] += 1000;
                    return;
                }
                std::vector<float> v(size_t(self->W) * self->H * 3);
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < self->H; ++y) {
                    for (uint32_t x = 0; x < self->W; ++x) {
                        for (int c = 0; c < 3; ++c) { v[(size_t(y) * self->W + x) * 3 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2); }
                    }
                }
                (q->out ? self->outData : self->hdrData)[q->check] = std::move(v);
                if (!self->hdrData[q->check].empty() && !self->outData[q->check].empty()) { self->evaluate(q->check); }
            }

            const float* at(const std::vector<float>& v, int x, int y) const {
                x = std::min(std::max(x, 0), int(W) - 1);
                y = std::min(std::max(y, 0), int(H) - 1);
                return &v[(size_t(y) * W + size_t(x)) * 3];
            }

            /// 상자 덮임(월드 점이 기울어진 상자 안인가).
            bool insideBox(float wx, float wy, float cx) const {
                const float dx = wx - (cx + 8.0f), dy = wy - boxY;
                const float c = std::cos(BOX_TURN), s = std::sin(BOX_TURN);
                const float lx = c * dx + s * dy, ly = -s * dx + c * dy;
                return std::fabs(lx) <= BOX_HALF && std::fabs(ly) <= BOX_HALF;
            }

            std::vector<float> sim;          // C: CPU 로 되풀이한 프레임 30 TAA(선형)
            std::vector<uint8_t> simMask;    // 픽셀마다 8 지터 표본의 상자 덮임 비트
            std::vector<uint8_t> simFloor;   // 픽셀의 바닥 체커 색 번호

            static float toHalf(float v) {   // RGBA16_FLOAT 저장 반올림(가까운 짝수, 정규 범위만)
                if (v == 0.0f || !std::isfinite(v)) { return v; }
                int e;
                const float m = std::frexp(v, &e);   // v = m · 2^e, 0.5 ≤ |m| < 1
                const float scale = std::ldexp(1.0f, 11);
                return std::ldexp(std::nearbyint(m * scale) / scale, e);
            }

            /// 프레임 11(기록 없음) ~ 30 의 이번 색(픽셀 가운데 − 그 프레임 지터 자리가 상자 안이면 상자 색, 아니면 바닥 체커)을 taa.frag 와
            /// 같은 식(3×3 YCoCg 평균 ± 표준편차 ∪ 이번 색 상자로 자름, 밝기 가중 섞기 0.1, 정지라 기록은 같은 픽셀)으로 되풀이.
            void simulate(float camAt) {
                const size_t n = size_t(W) * H;
                simMask.assign(n, 0);
                simFloor.assign(n, 0);
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float wx0 = camAt + (float(x) + 0.5f) / PX, wy0 = SPAN_Y - (float(y) + 0.5f) / PX;
                        simFloor[size_t(y) * W + x] = uint8_t(((int(std::floor(wx0)) + int(std::floor(wy0))) & 1) ? 1 : 0);
                        for (uint32_t k = 1; k <= 8; ++k) {
                            float hx = 0.0f, fx = 0.5f;
                            for (uint32_t q = k; q > 0; q /= 2) { hx += fx * float(q % 2); fx *= 0.5f; }
                            float hy = 0.0f, fy = 1.0f / 3.0f;
                            for (uint32_t q = k; q > 0; q /= 3) { hy += fy * float(q % 3); fy /= 3.0f; }
                            const float sx = float(x) + 0.5f - (hx - 0.5f), sy = float(y) + 0.5f - (hy - 0.5f);
                            if (insideBox(camAt + sx / PX, SPAN_Y - sy / PX, camAt)) { simMask[size_t(y) * W + x] |= uint8_t(1u << (k - 1)); }
                        }
                    }
                }
                std::vector<float> cur(n * 3), out(n * 3);
                for (uint32_t f = 11; f <= 30; ++f) {
                    const uint32_t bit = (f - 11) % 8;
                    for (size_t p = 0; p < n; ++p) {
                        const vec3& c = (simMask[p] >> bit) & 1u ? EMISSIVE[2] : EMISSIVE[simFloor[p]];
                        cur[p * 3] = c.x; cur[p * 3 + 1] = c.y; cur[p * 3 + 2] = c.z;
                    }
                    if (f == 11) { out = cur; for (float& v : out) { v = toHalf(v); } continue; }
                    std::vector<float> next(n * 3);
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            const float* cc = at(cur, int(x), int(y));
                            float m1[3]{}, m2[3]{};
                            for (int dy = -1; dy <= 1; ++dy) {
                                for (int dx = -1; dx <= 1; ++dx) {
                                    const float* q = at(cur, int(x) + dx, int(y) + dy);
                                    const float yy[3] = { 0.25f * q[0] + 0.5f * q[1] + 0.25f * q[2], 0.5f * q[0] - 0.5f * q[2], -0.25f * q[0] + 0.5f * q[1] - 0.25f * q[2] };
                                    for (int c = 0; c < 3; ++c) { m1[c] += yy[c]; m2[c] += yy[c] * yy[c]; }
                                }
                            }
                            const float cy[3] = { 0.25f * cc[0] + 0.5f * cc[1] + 0.25f * cc[2], 0.5f * cc[0] - 0.5f * cc[2], -0.25f * cc[0] + 0.5f * cc[1] - 0.25f * cc[2] };
                            const float* hh = at(out, int(x), int(y));
                            float hy[3] = { 0.25f * hh[0] + 0.5f * hh[1] + 0.25f * hh[2], 0.5f * hh[0] - 0.5f * hh[2], -0.25f * hh[0] + 0.5f * hh[1] - 0.25f * hh[2] };
                            float centerBox[3], extent[3], v[3], mx = 0.0f;
                            for (int c = 0; c < 3; ++c) {
                                const float mean = m1[c] / 9.0f, sigma = std::sqrt(std::max(m2[c] / 9.0f - mean * mean, 0.0f));
                                const float lo = std::min(mean - sigma, cy[c]), hi = std::max(mean + sigma, cy[c]);
                                centerBox[c] = 0.5f * (hi + lo);
                                extent[c] = 0.5f * (hi - lo) + 1e-5f;
                                v[c] = hy[c] - centerBox[c];
                                mx = std::max(mx, std::fabs(v[c] / extent[c]));
                            }
                            if (mx > 1.0f) { for (int c = 0; c < 3; ++c) { hy[c] = centerBox[c] + v[c] / mx; } }
                            const float hist[3] = { std::max(hy[0] + hy[1] - hy[2], 0.0f), std::max(hy[0] + hy[2], 0.0f), std::max(hy[0] - hy[1] - hy[2], 0.0f) };
                            const float wc = 0.1f / (1.0f + cy[0]), wh = 0.9f / (1.0f + std::max(hy[0], 0.0f));
                            float* o = &next[(size_t(y) * W + x) * 3];
                            for (int c = 0; c < 3; ++c) { o[c] = toHalf((cc[c] * wc + hist[c] * wh) / std::max(wc + wh, 1e-6f)); }
                        }
                    }
                    out.swap(next);
                }
                sim = out;
            }

            std::vector<float> simB[2], simBCurrent[2];   // B: CPU 로 되풀이한 프레임 9·10 TAA 와 그 이번 색(선형)

            /// 프레임 4(정지 — 결과 = 이번 색) 다음 5 ~ 10 을 taa.frag 와 같은 식으로 되풀이. 이번 색·깊이는 픽셀 가운데의 해석적 덮임(상자가
            /// 가까움), 모션은 상자 (0, +3)·바닥 (+1.5, 0) 물리 픽셀(지난 − 이번). 기록은 Catmull-Rom 다섯 탭을 쌍선형(가장자리 고정)으로 읽음.
            void simulateB() {
                const size_t n = size_t(W) * H;
                std::vector<float> cur(n * 3), out(n * 3);
                std::vector<uint8_t> box(n);
                const float c = std::cos(BOX_TURN), sn = std::sin(BOX_TURN);
                for (uint32_t f = 4; f <= 10; ++f) {
                    const float camF = 1.5f / PX * float(f - 4), boxF = 4.0f + 3.0f / PX * float(f - 4);
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            const float wx = camF + (float(x) + 0.5f) / PX, wy = SPAN_Y - (float(y) + 0.5f) / PX;
                            const float dx = wx - (camF + 8.0f), dy = wy - boxF;
                            const float lx = c * dx + sn * dy, ly = -sn * dx + c * dy;
                            const size_t q = size_t(y) * W + x;
                            box[q] = std::fabs(lx) <= BOX_HALF && std::fabs(ly) <= BOX_HALF;
                            const vec3& col = box[q] ? EMISSIVE[2] : EMISSIVE[((int(std::floor(wx)) + int(std::floor(wy))) & 1) ? 1 : 0];
                            cur[q * 3] = col.x; cur[q * 3 + 1] = col.y; cur[q * 3 + 2] = col.z;
                        }
                    }
                    if (f >= 9) { simBCurrent[f - 9] = cur; }
                    if (f == 4) { out = cur; for (float& v : out) { v = toHalf(v); } continue; }
                    std::vector<float> next(n * 3);
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            const float* cc = at(cur, int(x), int(y));
                            float m1[3]{}, m2[3]{};
                            bool nearBox = box[size_t(y) * W + x] != 0;
                            for (int dy = -1; dy <= 1; ++dy) {
                                for (int dx = -1; dx <= 1; ++dx) {
                                    const int qx = std::min(std::max(int(x) + dx, 0), int(W) - 1), qy = std::min(std::max(int(y) + dy, 0), int(H) - 1);
                                    const float* q = at(cur, qx, qy);
                                    const float yy[3] = { 0.25f * q[0] + 0.5f * q[1] + 0.25f * q[2], 0.5f * q[0] - 0.5f * q[2], -0.25f * q[0] + 0.5f * q[1] - 0.25f * q[2] };
                                    for (int k = 0; k < 3; ++k) { m1[k] += yy[k]; m2[k] += yy[k] * yy[k]; }
                                    nearBox = nearBox || box[size_t(qy) * W + qx] != 0;   // 최근접 깊이 = 상자(가까움)
                                }
                            }
                            float* o = &next[(size_t(y) * W + x) * 3];
                            const float px = float(x) + 0.5f + (nearBox ? 0.0f : 1.5f), py = float(y) + 0.5f + (nearBox ? 3.0f : 0.0f);
                            if (!(px >= 0.0f && py >= 0.0f && px <= float(W) && py <= float(H))) {   // 화면 밖에서 들어옴: 이번 값만
                                for (int k = 0; k < 3; ++k) { o[k] = toHalf(cc[k]); }
                                continue;
                            }
                            // Catmull-Rom 다섯 탭(셰이더와 같은 무게), 탭마다 쌍선형
                            const float t1x = std::floor(px - 0.5f) + 0.5f, t1y = std::floor(py - 0.5f) + 0.5f;
                            const float fx = px - t1x, fy = py - t1y;
                            const float w0x = fx * (-0.5f + fx * (1.0f - 0.5f * fx)), w1x = 1.0f + fx * fx * (-2.5f + 1.5f * fx);
                            const float w2x = fx * (0.5f + fx * (2.0f - 1.5f * fx)), w3x = fx * fx * (-0.5f + 0.5f * fx);
                            const float w0y = fy * (-0.5f + fy * (1.0f - 0.5f * fy)), w1y = 1.0f + fy * fy * (-2.5f + 1.5f * fy);
                            const float w2y = fy * (0.5f + fy * (2.0f - 1.5f * fy)), w3y = fy * fy * (-0.5f + 0.5f * fy);
                            const float w12x = w1x + w2x, w12y = w1y + w2y;
                            const float tx[3] = { t1x - 1.0f, t1x + w2x / w12x, t1x + 2.0f }, ty[3] = { t1y - 1.0f, t1y + w2y / w12y, t1y + 2.0f };
                            const int taps[5][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 }, { 1, 2 } };
                            const float wt[5] = { w12x * w0y, w0x * w12y, w12x * w12y, w3x * w12y, w12x * w3y };
                            float hist[3]{}, wsum = 0.0f;
                            for (int t = 0; t < 5; ++t) {
                                const float sx = tx[taps[t][0]] - 0.5f, sy = ty[taps[t][1]] - 0.5f;   // 텍셀 가운데 기준
                                const float bx = std::floor(sx), by = std::floor(sy), ax = sx - bx, ay = sy - by;
                                const float* t00 = at(out, int(bx), int(by));
                                const float* t10 = at(out, int(bx) + 1, int(by));
                                const float* t01 = at(out, int(bx), int(by) + 1);
                                const float* t11 = at(out, int(bx) + 1, int(by) + 1);
                                for (int k = 0; k < 3; ++k) {
                                    const float v = (t00[k] * (1 - ax) + t10[k] * ax) * (1 - ay) + (t01[k] * (1 - ax) + t11[k] * ax) * ay;
                                    hist[k] += v * wt[t];
                                }
                                wsum += wt[t];
                            }
                            for (int k = 0; k < 3; ++k) { hist[k] = std::max(hist[k] / wsum, 0.0f); }
                            const float cy[3] = { 0.25f * cc[0] + 0.5f * cc[1] + 0.25f * cc[2], 0.5f * cc[0] - 0.5f * cc[2], -0.25f * cc[0] + 0.5f * cc[1] - 0.25f * cc[2] };
                            float hy[3] = { 0.25f * hist[0] + 0.5f * hist[1] + 0.25f * hist[2], 0.5f * hist[0] - 0.5f * hist[2], -0.25f * hist[0] + 0.5f * hist[1] - 0.25f * hist[2] };
                            float centerBox[3], extent[3], v[3], mx = 0.0f;
                            for (int k = 0; k < 3; ++k) {
                                const float mean = m1[k] / 9.0f, sigma = std::sqrt(std::max(m2[k] / 9.0f - mean * mean, 0.0f));
                                const float lo = std::min(mean - sigma, cy[k]), hi = std::max(mean + sigma, cy[k]);
                                centerBox[k] = 0.5f * (hi + lo);
                                extent[k] = 0.5f * (hi - lo) + 1e-5f;
                                v[k] = hy[k] - centerBox[k];
                                mx = std::max(mx, std::fabs(v[k] / extent[k]));
                            }
                            if (mx > 1.0f) { for (int k = 0; k < 3; ++k) { hy[k] = centerBox[k] + v[k] / mx; } }
                            const float hc[3] = { std::max(hy[0] + hy[1] - hy[2], 0.0f), std::max(hy[0] + hy[2], 0.0f), std::max(hy[0] - hy[1] - hy[2], 0.0f) };
                            const float wc = 0.1f / (1.0f + cy[0]), wh = 0.9f / (1.0f + std::max(hy[0], 0.0f));
                            for (int k = 0; k < 3; ++k) { o[k] = toHalf((cc[k] * wc + hc[k] * wh) / std::max(wc + wh, 1e-6f)); }
                        }
                    }
                    out.swap(next);
                    if (f >= 9) { simB[f - 9] = out; }
                }
            }

            void evaluate(uint32_t i) {
                const std::vector<float>& h = hdrData[i];
                const std::vector<float>& o = outData[i];
                const uint32_t frame = CHECK_FRAMES[i];
                // 상자가 쓸고 가는 열(B): 상자 중심 x = 화면 가운데(128 px) ± 반대각선 + 여유
                if (frame == 30) { simulate(checkCam[i]); }
                if ((frame == 9 || frame == 10) && simB[0].empty()) { simulateB(); }
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float* hc = at(h, int(x), int(y));
                        const float* oc = at(o, int(x), int(y));
                        if (frame == 30) {   // C: CPU 로 되풀이한 TAA 와 픽셀마다 같음, 가장자리는 사이 값
                            // 반정밀도 기록을 20 프레임 되풀이한 반올림 차(선형 ~0.003)까지 받음
                            compareEqual(i, &sim[(size_t(y) * W + x) * 3], oc, 6e-3f, x, y);
                            const uint8_t m = simMask[size_t(y) * W + x];
                            if (m != 0 && m != 0xFF) {   // 지터 표본 중 일부만 상자: 가장자리
                                ++edgePixels;
                                const float* r = &sim[(size_t(y) * W + x) * 3];
                                float e = 0.0f;
                                for (int c = 0; c < 3; ++c) { e = std::max(e, std::fabs(decode(oc[c]) - r[c])); }
                                edgeErrSum += e;
                                edgeErrMax = std::max(edgeErrMax, e);
                                bool between = false;
                                const vec3& floorColor = EMISSIVE[simFloor[size_t(y) * W + x]];
                                for (int c = 0; c < 3; ++c) {
                                    const float lin = decode(oc[c]);
                                    const float lo = std::min(EMISSIVE[2][c], floorColor[c]), hi = std::max(EMISSIVE[2][c], floorColor[c]);
                                    between = between || (lin > lo + 0.02f && lin < hi - 0.02f);
                                }
                                if (between) { ++aaPixels; }
                            }
                            continue;
                        }
                        if (frame == 9 || frame == 10) {   // B: CPU 로 되풀이한 TAA, HDR 은 해석적 이번 색
                            const std::vector<float>& sb = simB[frame - 9];
                            const float* want = &sb[(size_t(y) * W + x) * 3];
#ifdef __ANDROID__
                            // S23(Adreno) 는 움직이는 상자 가장자리에서 최대 0.023 다름(쌍선형 부분 텍셀 정밀도로 추정, 원인 미확정 —
                            // 사용자 결정 2026-11-14: android 만 0.03)
                            constexpr float bTol = 3e-2f;
#else
                            constexpr float bTol = 6e-3f;
#endif
                            compareEqual(i, want, oc, bTol, x, y);
                            const float* cb = &simBCurrent[frame - 9][(size_t(y) * W + x) * 3];
                            if (!(std::fabs(cb[0] - hc[0]) < 2e-3f && std::fabs(cb[1] - hc[1]) < 2e-3f && std::fabs(cb[2] - hc[2]) < 2e-3f)) {
                                if (colorBad < 3) { YR_LOG("[taa] frame %u HDR (%u, %u) = %g %g %g, analytic %g %g %g\n", frame, x, y, hc[0], hc[1], hc[2], cb[0], cb[1], cb[2]); }
                                ++colorBad;
                            }
                            ++checkedB;
                            continue;
                        }
                        if (frame == 36) {   // E: 날카롭게 하기 1 + 끊김
                            float want[3];
                            for (int c = 0; c < 3; ++c) {
                                const float cross = (at(h, int(x) - 1, int(y))[c] + at(h, int(x) + 1, int(y))[c] + at(h, int(x), int(y) - 1)[c] + at(h, int(x), int(y) + 1)[c]) * 0.25f;
                                want[c] = std::max(hc[c] + (hc[c] - cross), 0.0f);
                            }
                            compareEqual(i, want, oc, 4e-3f, x, y);
                            continue;
                        }
                        compareEqual(i, hc, oc, 3e-3f, x, y);
                        if (frame == 1) {   // HDR 가 방출 셋 중 하나(셰이딩이 방출 그대로인지)
                            bool any = false;
                            for (const vec3& e : EMISSIVE) { any = any || (std::fabs(hc[0] - e.x) < 2e-3f && std::fabs(hc[1] - e.y) < 2e-3f && std::fabs(hc[2] - e.z) < 2e-3f); }
                            // 상자 가장자리(래스터 덮임 경계)는 셋 중 하나 그대로입니다(MSAA 없음)
                            if (!any) {
                                if (colorBad < 3) { YR_LOG("[taa] HDR (%u, %u) = %g %g %g is not an emissive color\n", x, y, hc[0], hc[1], hc[2]); }
                                ++colorBad;
                            }
                        }
                    }
                }
            }

            /// 결과(sRGB 인코딩 톤 매핑) = encode(want).
            void compareEqual(uint32_t i, const float* want, const float* out, float tol, uint32_t x = 0, uint32_t y = 0) {
                float e = 0.0f;
                for (int c = 0; c < 3; ++c) { e = std::max(e, std::fabs(encode(want[c]) - out[c])); }
                worstEqual = std::max(worstEqual, e);
                if (!(e <= tol)) {
                    if (bad[i] < 3) { YR_LOG("[taa] frame %u (%u, %u): out %g %g %g, want encode(%g %g %g)\n", CHECK_FRAMES[i], x, y, out[0], out[1], out[2], want[0], want[1], want[2]); }
                    ++bad[i];
                }
            }
        };
    }

    GpuTestBlock* createTaaBlock() { return new TaaBlock; }
}
