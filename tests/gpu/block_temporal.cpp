// temporal 블록(spec-09c RT4a): 시간 기반 바탕 — 깊이 선행 표면 + 모션 판(LitPipeline::depthSurfaceMotionPrepass), 세트 3 의 지난 model,
// 투영 지터(View3D::setJitter), 기록 핑퐁(TemporalHistory)을 봅니다. 찍는 패스가 곧 선행 패스입니다(색 0 RGBA16_FLOAT 표면, 색 1 RG16_FLOAT 모션).
//   장면  직교 카메라(원점, +Z, 화면 = 월드 x [camX, camX + 16] × y [0, 9])가 z = 6 의 바닥(STATIC, 거칠기 0.5·금속도 0)과 z = 5 의
//         상자 면(DYNAMIC 2×2, 거칠기 0.9·금속도 1, 프레임마다 위로 0.25·z 축 0.05 rad 회전)을 봅니다. 카메라는 프레임마다 +x 로 0.3.
//   A     프레임 3 의 모션(지터 끔)을 CPU 식과 픽셀마다 맞춤: 바닥은 카메라 이동만, 상자는 지난·이번 model(Transform3D 전역 행렬)로
//         월드 점을 옮김. 같은 프레임 표면으로 바닥·상자를 가르고 표면 값(법선 팔면체·거칠기·금속도)도 맞춤.
//   B     프레임 4 부터 모두 멈추고 지터를 켬(8 표본): 프레임 7 의 모션이 모든 픽셀에서 0(지터를 뺌), 프레임 6·7 의 표면이 상자 가장자리에서
//         달라야 함(지터가 들어감).
//   G 버퍼 같은 장면을 G 버퍼 모션 판(LitPipeline::gbufferMotion, gbufferMotionPassOptions — 첨부 3 RGBA16_FLOAT)으로 따로 그려 프레임 3 의
//         첨부 3 을 읽고, G·B 가 선행의 모션과 같고 R 이 금속도 인코딩(상자 252/255, 바닥 0)인지 맞춤.
//   기록  setup 에서 TemporalHistory 의 valid 순서(처음·이어짐·끊김·invalidate·크기 바뀜)를 봄(sampledAfter 아닌 옵션은 디버그 알림이라 여기서 안 봄).
// --frames 9 이상, 크기 256×144 이상.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_temporal.h"
#include "../../src/math/yr_projection.h"
#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"

namespace yr {
    namespace {
        class TemporalBlock final : public GpuTestBlock {
        public:
            static constexpr float SPAN_X = 16.0f, SPAN_Y = 9.0f, CAMERA_STEP = 0.3f, BOX_STEP = 0.25f, BOX_TURN = 0.05f;

            TemporalBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setProjectionMatrix(orthographic<cmat4>(0.0f, SPAN_X, 0.0f, SPAN_Y, 0.1f, 20.0f, ClipConvention::STANDARD));
                for (uint32_t i = 0; i < 4; ++i) { readers[i] = { this, i }; }
            }
            ~TemporalBlock() override {
                if (target) { view.removeTarget(target); }
                if (gNode) { view.removeTarget(gNode.get()); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[0].copySource = true;
                po.color[1].copySource = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 256 || H < 144) { YR_LOG("[temporal] size must be at least 256x144\n"); return false; }
                for (TextureFormat f : { TextureFormat::RGBA16_FLOAT, TextureFormat::RG16_FLOAT }) {
                    if (!Graphics::supportsFormat(f, FormatUsage::COLOR_TARGET)) { YR_LOG("[temporal] format %u is not a color target here\n", unsigned(f)); return false; }
                }
                historyOk = checkHistory();
                {   // 덧 종류를 켜지 않은 LitPipeline 은 그 종류가 빈 값(LitExtraKind)
                    LitPipeline plain;
                    plainOk = plain.create(LitOutput::HDR) && !plain.depthSurfacePrepass().isValid() && !plain.depthNormalMotionPrepass().isValid()
                        && !plain.depthSurfaceMotionPrepass().isValid() && !plain.gbufferMotion().isValid() && !plain.getExtraKinds().any();
                }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_PREPASS | LitExtraKind::NORMAL_MOTION_PREPASS | LitExtraKind::SURFACE_MOTION_PREPASS | LitExtraKind::GBUFFER_MOTION)) { YR_LOG("[temporal] LitPipeline::create\n"); return false; }
                bool ok = floorMat.create(lit, LitMode::SOLID) && floorMat.setRoughness(0.5f) && floorMat.setMetallic(0.0f) && floorMat.setDoubleSided(true)
                    && boxMat.create(lit, LitMode::SOLID) && boxMat.setRoughness(0.9f) && boxMat.setMetallic(1.0f) && boxMat.setDoubleSided(true);
                if (!ok) { YR_LOG("[temporal] materials\n"); return false; }
                floorMesh = quad(-4.0f, -4.0f, 44.0f, 14.0f, 6.0f);
                boxMesh = quad(-1.0f, -1.0f, 1.0f, 1.0f, 0.0f);
                if (!floorMesh || !boxMesh) { YR_LOG("[temporal] meshes\n"); return false; }
                place(floorItem, floorT, floorMesh, &floorMat, SceneMotion::STATIC, AABB3D(vec4(-4, -4, 5.9f, 0), vec4(44, 14, 6.1f, 0)));
                place(boxItem, boxT, boxMesh, &boxMat, SceneMotion::DYNAMIC, AABB3D(vec4(-1.5f, -1.5f, -0.1f, 0), vec4(1.5f, 1.5f, 0.1f, 0)));
                const ScenePass k = lit.depthSurfaceMotionPrepass();
                if (!boxMat.hasPass(k) || !floorMat.hasPass(lit.depthNormalMotionPrepass()) || !floorMat.hasPass(lit.depthSurfacePrepass())) {
                    YR_LOG("[temporal] prepass kinds missing\n");
                    return false;
                }
                for (uint32_t i = 0; i < 4; ++i) {
                    copies[i] = Graphics::createColorCopyTarget(node.getPass(), i % 2 == 0 ? 0 : 1, CopyTargetKind::BUFFER);
                    if (!copies[i]) { YR_LOG("[temporal] copy target %u (%u)\n", i, unsigned(Graphics::lastResult())); return false; }
                }
                if (!view.addTarget(target, 0, &k, 1)) { YR_LOG("[temporal] addTarget\n"); return false; }
                RenderPassCreationOptions go = lit.gbufferMotionPassOptions(W, H);
                go.color[3].copySource = true;
                RenderPass gp = Graphics::createRenderPass(go);
                if (!gp || !boxMat.hasPass(lit.gbufferMotion())) { YR_LOG("[temporal] G buffer motion pass (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                gNode = makeUnique<PassGraph>(gp);
                target->setPredecessor(-1, gNode.get());
                gCopy = Graphics::createColorCopyTarget(gp, 3, CopyTargetKind::BUFFER);
                const ScenePass gk = lit.gbufferMotion();
                if (!gCopy || !view.addTarget(gNode.get(), 0, &gk, 1)) { YR_LOG("[temporal] G buffer motion target\n"); return false; }
                pose(1);
                YR_LOG("[temporal] ready, history sequence %s\n", historyOk ? "ok" : "WRONG");
                return true;
            }

            void update(uint32_t frame) override {
                if (frame <= 3) { pose(frame); }
                if (frame == 3) {   // A: 표면(0)·모션(1)
                    target->copyColorAfter(0, copies[0]);
                    target->copyColorAfter(1, copies[1]);
                    gNode->copyColorAfter(3, gCopy);
                    boxNow = boxT.getGlobalTransform();
                    camNow = camX;
                    boxThen = boxPrev;   // pose(4) 가 지난 값을 덮기 전에 A 의 지난 값을 남김
                    camThen = camPrev;
                }
                else if (frame == 4) {
                    pose(4);   // 여기서 멈춤(5 부터 지난 = 이번)
                    view.setJitter(true, 8);
                    read(0); read(1);
                    ++pending;
                    Graphics::readback(gCopy, onGBuffer, this);
                }
                else if (frame == 6) { target->copyColorAfter(0, copies[2]); }
                else if (frame == 7) {
                    target->copyColorAfter(0, copies[0]);
                    target->copyColorAfter(1, copies[3]);
                    read(2);
                }
                else if (frame == 8) { read(0); read(3); }
            }

            bool busy() const override { return pending > 0; }
            bool passed() const override {
                YR_LOG("[temporal] A motion bad %u (max err %.4f px) surface bad %u, B still motion bad %u (max %.4f px), jitter edge pixels %u, reads %u, history %s\n",
                       motionBad, worstMotion, surfaceBad, stillBad, worstStill, edgeDiff, reads, historyOk ? "ok" : "WRONG");
                YR_LOG("[temporal] G buffer motion bad %u (read %d), LitMaterial %zu B\n", gBad, int(gRead), sizeof(LitMaterial));
                YR_LOG("[temporal] pipeline without extra kinds %s\n", plainOk ? "ok" : "WRONG");
                return plainOk && reads == 5 && gRead && gBad == 0 && motionBad == 0 && surfaceBad == 0 && stillBad == 0 && edgeDiff > 0 && historyOk && boxPixels > 100 && floorPixels > 100;
            }

        private:
            struct Reader { TemporalBlock* self; uint32_t index; };

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, floorT, boxT;
            LitPipeline lit;
            LitMaterial floorMat, boxMat;
            Mesh floorMesh, boxMesh;
            RenderItem3D<> floorItem, boxItem;
            CopyTarget copies[4];   // 0 표면(A·B 7), 1 모션 A, 2 표면 B 6, 3 모션 B 7
            Reader readers[4];
            cmat4 boxNow, boxPrev, boxThen;
            float camX = 0.0f, camNow = 0.0f, camPrev = 0.0f, camThen = 0.0f;
            Array<float> surface6, surfaceA;   // 표면 텍셀(가르기·지터 비교)
            uint32_t pending = 0, reads = 0, motionBad = 0, surfaceBad = 0, stillBad = 0, edgeDiff = 0, boxPixels = 0, floorPixels = 0, stage = 0;
            float worstMotion = 0.0f, worstStill = 0.0f;
            bool historyOk = false, gRead = false, plainOk = false;
            UniquePtr<PassGraph> gNode;
            CopyTarget gCopy;
            Array<float> motionA;   // A 의 선행 모션(G 버퍼 대조)
            Array<float> gbufferA;
            uint32_t gBad = 0;

            void pose(uint32_t frame) {
                boxPrev = boxT.getGlobalTransform();
                camPrev = camX;
                camX = CAMERA_STEP * float(frame);
                cam.setLocalPosition(vec3(camX, 0.0f, 0.0f));
                boxT.setLocalPosition(vec3(camX + 8.0f, 4.5f + BOX_STEP * float(frame), 5.0f));
                boxT.setLocalRotation(quat::rotation(vec3(0, 0, 1), BOX_TURN * float(frame)));
            }

            void read(uint32_t i) {
                ++pending;
                Graphics::readback(copies[i], onReadback, &readers[i]);
            }

            static Mesh quad(float x0, float y0, float x1, float y1, float z) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const V vtx[4] = { { x0, y0, z, 0, 0, -1, 0, 0, 0, 0, 0, 1 }, { x0, y1, z, 0, 0, -1, 0, 1, 0, 0, 0, 1 },
                                   { x1, y1, z, 0, 0, -1, 1, 1, 0, 0, 0, 1 }, { x1, y0, z, 0, 0, -1, 1, 0, 0, 0, 0, 1 } };
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = vtx; mo.vertexCount = 4; mo.vertexStride = sizeof(V);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, Material* material, SceneMotion motion, const AABB3D& box) {
                it.setLocalAABB(box);
                it.setMotion(motion);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            /// TemporalHistory 의 valid 순서와 거절.
            bool checkHistory() {
                RenderPassCreationOptions o;
                o.width = 32; o.height = 16;
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                o.color[0].sampledAfter = true;
                TemporalHistory h;
                bool ok = h.advance(o, false) && !h.valid() && h.current() && h.previous();
                const RenderPass first = h.current();
                ok = ok && h.advance(o, false) && h.valid() && h.previous().get() == first.get() && h.current().get() != first.get();
                ok = ok && h.advance(o, true) && !h.valid();                       // 끊김
                ok = ok && h.advance(o, false) && h.valid();
                h.invalidate();
                ok = ok && h.advance(o, false) && !h.valid() && h.advance(o, false) && h.valid();
                o.width = 48;                                                       // 크기 바뀜 → 다시 만듦
                ok = ok && h.advance(o, false) && !h.valid() && h.current().width() == 48 && h.advance(o, false) && h.valid();
                return ok;
            }

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                Reader* q = static_cast<Reader*>(user);
                TemporalBlock* self = q->self;
                --self->pending;
                ++self->reads;
                const bool surface = q->index == 0 || q->index == 2;
                const TextureFormat want = surface ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != want) {
                    YR_LOG("[temporal] readback %u: result %u %ux%u format %u\n", q->index, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    self->motionBad += 1000;
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                const size_t n = size_t(self->W) * self->H;
                if (surface) {
                    Array<float> v(n * 4);
                    for (uint32_t y = 0; y < self->H; ++y) {
                        for (uint32_t x = 0; x < self->W; ++x) {
                            for (int c = 0; c < 4; ++c) { v[(size_t(y) * self->W + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2); }
                        }
                    }
                    if (q->index == 2) { self->surface6 = std::move(v); }
                    else if (self->stage == 0) {
                        self->surfaceA = std::move(v);
                        self->checkSurface();
                        self->stage = 1;
                        if (!self->motionA.empty() && !self->gbufferA.empty()) { self->checkGBuffer(); }
                    }
                    else {   // B 프레임 7: 프레임 6 과 상자 가장자리에서 다름(지터)
                        for (size_t i = 0; i < n && self->surface6.size() == v.size(); ++i) {
                            if ((v[i * 4 + 3] > 0.5f) != (self->surface6[i * 4 + 3] > 0.5f)) { ++self->edgeDiff; }
                        }
                    }
                    return;
                }
                // 모션: A 는 CPU 식, B 는 0
                for (uint32_t y = 0; y < self->H; ++y) {
                    for (uint32_t x = 0; x < self->W; ++x) {
                        const float mx = half(p + size_t(y) * r.rowBytes + size_t(x) * 4), my = half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + 2);
                        if (q->index == 3) {
                            const float e = yr::max(std::fabs(mx), std::fabs(my));
                            self->worstStill = yr::max(self->worstStill, e);
                            if (!(e <= 1e-3f)) {
                                if (self->stillBad < 3) { YR_LOG("[temporal] still motion (%u, %u): %g %g\n", x, y, mx, my); }
                                ++self->stillBad;
                            }
                            continue;
                        }
                        if (self->motionA.empty()) { self->motionA.assign(size_t(self->W) * self->H * 2, 0.0f); }
                        self->motionA[(size_t(y) * self->W + x) * 2] = mx;
                        self->motionA[(size_t(y) * self->W + x) * 2 + 1] = my;
                        float ex, ey;
                        self->expectedMotion(x, y, &ex, &ey);
                        const float e = yr::max(std::fabs(mx - ex), std::fabs(my - ey));
                        self->worstMotion = yr::max(self->worstMotion, e);
                        if (!(e <= 0.03f)) {
                            if (self->motionBad < 3) { YR_LOG("[temporal] motion (%u, %u): %g %g want %g %g\n", x, y, mx, my, ex, ey); }
                            ++self->motionBad;
                        }
                    }
                }
                if (q->index == 1 && !self->surfaceA.empty() && !self->gbufferA.empty()) { self->checkGBuffer(); }
            }

            static void onGBuffer(const ReadbackResult& r, void* user) {
                TemporalBlock* self = static_cast<TemporalBlock*>(user);
                --self->pending;
                self->gRead = r.result == GfxResult::OK && r.data && r.width == self->W && r.height == self->H && r.format == TextureFormat::RGBA16_FLOAT;
                if (!self->gRead) { YR_LOG("[temporal] G buffer readback: result %u format %u\n", unsigned(r.result), unsigned(r.format)); return; }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->gbufferA.resize(size_t(self->W) * self->H * 4);
                for (uint32_t y = 0; y < self->H; ++y) {
                    for (uint32_t x = 0; x < self->W; ++x) {
                        for (int c = 0; c < 4; ++c) { self->gbufferA[(size_t(y) * self->W + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2); }
                    }
                }
                if (!self->motionA.empty() && !self->surfaceA.empty()) { self->checkGBuffer(); }
            }

            /// 선행(A 의 표면·모션)과 G 버퍼(A)가 다 온 뒤(셋 중 마지막 읽기에서).
            void checkGBuffer() {
                if (gbufferA.size() != size_t(W) * H * 4 || motionA.size() != size_t(W) * H * 2) { ++gBad; return; }
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float* g = &gbufferA[(size_t(y) * W + x) * 4];
                        const float* m = &motionA[(size_t(y) * W + x) * 2];
                        const float metal = isBox(x, y) ? 252.0f / 255.0f : 0.0f;
                        if (!(std::fabs(g[0] - metal) < 1e-3f && std::fabs(g[1] - m[0]) < 1e-3f && std::fabs(g[2] - m[1]) < 1e-3f && g[3] == 0.0f)) {
                            if (gBad < 3) { YR_LOG("[temporal] G buffer (%u, %u): %g %g %g %g vs motion %g %g\n", x, y, g[0], g[1], g[2], g[3], m[0], m[1]); }
                            ++gBad;
                        }
                    }
                }
            }

            bool isBox(uint32_t x, uint32_t y) const { return surfaceA.size() == size_t(W) * H * 4 && surfaceA[(size_t(y) * W + x) * 4 + 3] > 0.5f; }

            /// A 프레임 픽셀 (x, y) 의 지난 픽셀 − 이번 픽셀.
            void expectedMotion(uint32_t x, uint32_t y, float* mx, float* my) const {
                const float wx = camNow + (float(x) + 0.5f) / float(W) * SPAN_X, wy = (1.0f - (float(y) + 0.5f) / float(H)) * SPAN_Y;
                float px = wx, py = wy;
                if (isBox(x, y)) {   // 지역 = 이번 model 의 역 × 월드, 지난 월드 = 지난 model × 지역
                    cmat4 inv;
                    boxNow.inverse(&inv);
                    const vec4 local = inv * vec4(wx, wy, 5.0f, 1.0f);
                    const vec4 prev = boxThen * local;
                    px = prev.x; py = prev.y;
                }
                const float ppx = (px - camThen) / SPAN_X * float(W) - 0.5f, ppy = (1.0f - py / SPAN_Y) * float(H) - 0.5f;
                *mx = ppx - float(x);
                *my = ppy - float(y);
            }

            void checkSurface() {
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float* s = &surfaceA[(size_t(y) * W + x) * 4];
                        const bool box = s[3] > 0.5f;
                        (box ? boxPixels : floorPixels) += 1;
                        // 법선 (0, 0, −1) → 팔면체 (1, 1)(평평한 법선 맵의 8비트 치우침 0.004 만큼 안쪽), 거칠기·금속도는 머티리얼 값
                        const bool ok = std::fabs(s[0] - 1.0f) < 0.02f && std::fabs(s[1] - 1.0f) < 0.02f && std::fabs(s[2] - (box ? 0.9f : 0.5f)) < 2e-3f
                            && std::fabs(s[3] - (box ? 1.0f : 0.0f)) < 2e-3f;
                        if (!ok) {
                            if (surfaceBad < 3) { YR_LOG("[temporal] surface (%u, %u): %g %g %g %g\n", x, y, s[0], s[1], s[2], s[3]); }
                            ++surfaceBad;
                        }
                    }
                }
            }
        };
    }

    GpuTestBlock* createTemporalBlock() { return new TemporalBlock; }
}
