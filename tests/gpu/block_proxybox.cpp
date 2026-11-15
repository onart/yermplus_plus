// proxybox 블록(spec-09a RT1 §3-7): 기하 종류 칸과 대리 상자 래스터, 씬 전체 인스턴스 저장 버퍼를 봅니다.
//   장면  View3D 가 바닥(STATIC, TRIANGLES) + 돌린 상자(DYNAMIC, 프레임마다 +x 로 조금씩 옮김) + 구(STATIC, PROCEDURAL_AABB — 윗단이 준
//         대리 상자 메시를 proxybox_sphere.frag 로 그려 광선 · 구 교점의 깊이를 보수적 깊이로 씀)를 그립니다. 상자와 구가 겹쳐 서로 가립니다.
//         카메라 바로 앞을 다 덮는 초록 사각형(SEMI, NONE)은 그리지 않아야 합니다. 대표값 시험용 항목(SEMI, TRIANGLES, LitMaterial)은
//         카메라 뒤라 컬링됩니다.
//   검사  색: 픽셀마다 CPU 광선 추적(바닥·상자·구 중 가장 가까운 것)과 견줘 종류가 다른 픽셀이 0.5% 이하(실루엣 가장자리), 초록 0,
//         구가 상자를 가리는 픽셀·상자가 구를 가리는 픽셀이 각각 넉넉히 있고 그 안의 어긋남이 2% 이하.
//         저장 버퍼(저장 버퍼가 있는 백엔드): 프레임 6 의 update 에서 읽어(프레임 5 씬 갱신의 결과) 칸마다 world·prevWorld(DYNAMIC 은
//         지난 프레임 위치)·ids·대표값을 봅니다. 없는 백엔드는 instanceRecords 가 빈 핸들인지 봅니다. 찍는 프레임은 6 보다 커야 합니다(기본 10).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/math/yr_projection.h"
#include "viewray_raster_vert_yrsh.h"
#include "proxybox_color_frag_yrsh.h"
#include "proxybox_sphere_frag_yrsh.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstring>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        class ProxyBoxBlock final : public GpuTestBlock {
        public:
            ProxyBoxBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, 0.1f, INFINITY);
                cam.setLocalPosition(CAM_POS);
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), CAM_PITCH));
            }
            ~ProxyBoxBlock() override {
                view.removeTarget(target);
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.depth.format = TextureFormat::D32_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (!buildScene()) { return false; }
                if (!view.addTarget(&node, 0, &kind, 1)) { YR_LOG("[proxybox] addTarget\n"); return false; }
                return true;
            }

            void update(uint32_t frame) override {
                if (frame == RECORD_FRAME) { requestRecords(); }
                boxT.setLocalPosition(boxAt(frame));
            }

            bool busy() const override { return recordsPending; }
            bool passed() const override { return recordsOk; }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[proxybox] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                if (frame <= RECORD_FRAME) { YR_LOG("[proxybox] frames must be after %u (storage buffer read)\n", RECORD_FRAME); return false; }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                const vec3 boxC = boxAt(frame);
                const float tanHalf = std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                const quat rot = quat::rotation(vec3(1, 0, 0), CAM_PITCH);
                const cmat4 camM = cmat4::TRS(CAM_POS, rot, vec3(1, 1, 1));
                const cmat4 boxM = cmat4::TRS(boxC, quat::rotation(vec3(0, 1, 0), BOX_YAW), vec3(1, 1, 1));
                cmat4 boxInv;
                boxM.affineInverse(&boxInv);
                uint32_t mismatch = 0, green = 0, sphereOverBox = 0, boxOverSphere = 0, badSob = 0, badBos = 0, sphereSeen = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float nx = (float(x) + 0.5f) / float(W) * 2.0f - 1.0f, ny = 1.0f - (float(y) + 0.5f) / float(H) * 2.0f;
                        const vec4 dv(nx * tanHalf * aspect, ny * tanHalf, 1.0f, 0.0f);
                        const vec4 dw4 = camM * dv;
                        vec3 d(dw4.x, dw4.y, dw4.z);
                        d = d / d.length();
                        const vec3 o = CAM_POS;
                        // 바닥: y = FLOOR_Y, x·z 범위 안
                        float tFloor = INFINITY;
                        if (d.y < 0.0f) {
                            const float t = (FLOOR_Y - o.y) / d.y;
                            const vec3 h = o + d * t;
                            if (std::abs(h.x) <= 6.0f && h.z >= 0.0f && h.z <= 20.0f) { tFloor = t; }
                        }
                        // 상자: 지역 공간 슬랩
                        float tBox = INFINITY;
                        {
                            const vec4 lo4 = boxInv * vec4(o.x, o.y, o.z, 1.0f), ld4 = boxInv * vec4(d.x, d.y, d.z, 0.0f);
                            const float lo[3] = { lo4.x, lo4.y, lo4.z }, ld[3] = { ld4.x, ld4.y, ld4.z };
                            float t0 = 0.0f, t1 = INFINITY;
                            bool hit = true;
                            for (int a = 0; a < 3 && hit; ++a) {
                                if (std::abs(ld[a]) < 1e-9f) { hit = std::abs(lo[a]) <= BOX_HALF; continue; }
                                float ta = (-BOX_HALF - lo[a]) / ld[a], tb = (BOX_HALF - lo[a]) / ld[a];
                                if (ta > tb) { std::swap(ta, tb); }
                                t0 = yr::max(t0, ta); t1 = yr::min(t1, tb);
                                hit = t0 <= t1;
                            }
                            if (hit) { tBox = t0; }
                        }
                        // 구
                        float tSphere = INFINITY;
                        {
                            const vec3 oc = o - SPHERE_C;
                            const float b = oc.dot(d), c = oc.dot(oc) - SPHERE_R * SPHERE_R, h = b * b - c;
                            if (h >= 0.0f) { const float t = -b - std::sqrt(h); if (t > 0.0f) { tSphere = t; } }
                        }
                        int expect = 0;   // 0 배경, 1 바닥, 2 상자, 3 구
                        float best = INFINITY;
                        if (tFloor < best) { best = tFloor; expect = 1; }
                        if (tBox < best) { best = tBox; expect = 2; }
                        if (tSphere < best) { best = tSphere; expect = 3; }
                        const uint8_t* q = p + (size_t(y) * W + x) * 4;
                        const int got = classify(q);
                        if (got == 4) { ++green; }
                        if (got != expect) { ++mismatch; }
                        if (expect == 3) { ++sphereSeen; }
                        if (expect == 3 && tBox < INFINITY) { ++sphereOverBox; badSob += got != 3 ? 1u : 0u; }
                        if (expect == 2 && tSphere < INFINITY) { ++boxOverSphere; badBos += got != 2 ? 1u : 0u; }
                    }
                }
                const uint32_t total = W * H;
                YR_LOG("[proxybox] frame %u: mismatch %u of %u (allow %u), green %u, sphere %u, sphere over box %u (bad %u), box over sphere %u (bad %u)\n",
                       frame, mismatch, total, total / 200, green, sphereSeen, sphereOverBox, badSob, boxOverSphere, badBos);
                return mismatch <= total / 200 && green == 0 && sphereOverBox > 200 && boxOverSphere > 200 && badSob * 50 <= sphereOverBox &&
                       badBos * 50 <= boxOverSphere;
            }

        private:
            static constexpr float FOV = 0.9f;
            static constexpr float CAM_PITCH = 0.22f;
            static constexpr float FLOOR_Y = -0.8f;
            static constexpr float BOX_HALF = 0.6f;
            static constexpr float BOX_YAW = 0.5f;
            static constexpr float SPHERE_R = 0.8f;
            static constexpr uint32_t RECORD_FRAME = 6;
            const vec3 CAM_POS{ 0.0f, 1.3f, -1.5f };
            const vec3 SPHERE_C{ 0.0f, 0.2f, 5.0f };

            static vec3 boxAt(uint32_t frame) { return vec3(0.75f + 0.002f * float(frame), 0.1f, 4.9f); }

            /// 읽은 색 → 종류(0 배경, 1 바닥 회색, 2 상자 빨강, 3 구 파랑, 4 초록).
            static int classify(const uint8_t* q) {
                if (q[3] < 128) { return 0; }
                const int r = q[0], g = q[1], b = q[2];
                if (g > 200 && r < 60 && b < 60) { return 4; }
                if (r > 200 && g < 60 && b < 60) { return 2; }
                if (b > 200 && r < 60 && g < 60) { return 3; }
                if (std::abs(r - 128) < 8 && std::abs(g - 128) < 8 && std::abs(b - 128) < 8) { return 1; }
                return 5;
            }

            static Mesh makeBox(float h) {
                const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);
                const vec3 us[6] = { Y * h, Z * h, Z * h, X * h, X * h, Y * h };
                const vec3 vs_[6] = { Z * h, Y * h, X * h, Z * h, Y * h, X * h };
                const vec3 cs[6] = { X * h, X * -h, Y * h, Y * -h, Z * h, Z * -h };
                return makeQuads(cs, us, vs_, 6);
            }

            static Mesh makeQuads(const vec3* centers, const vec3* us, const vec3* vs_, int faces) {
                Array<float> vtx;
                Array<uint16_t> idx;
                for (int f = 0; f < faces; ++f) {
                    const vec3 c = centers[f], u = us[f], v = vs_[f];
                    const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };   // (b − a) × (c − a) 가 바깥 법선
                    const uint16_t b = uint16_t(vtx.size() / 3);
                    for (int i = 0; i < 4; ++i) { vtx.pushBack(corner[i].x); vtx.pushBack(corner[i].y); vtx.pushBack(corner[i].z); }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size() / 3); mo.vertexStride = 12;
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, SceneGeometryKind k, SceneMotion motion,
                       Material* mat, const vec3& at, const vec3& h, const vec4& user) {
                t.setLocalPosition(at);
                it.setLocalAABB(AABB3D(vec4(-h.x, -h.y, -h.z, 0), vec4(h.x, h.y, h.z, 0)));
                it.setMotion(motion);
                it.setMaterial(mat);
                it.setUserData(user);
                SceneGeometry g; g.mesh = m; g.count = count; g.kind = k;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            bool buildScene() {
                ShaderModuleCreationOptions so{ viewray_raster_vert_yrsh, viewray_raster_vert_yrsh_size };
                vs = Graphics::createShaderModule(so);
                so = { proxybox_color_frag_yrsh, proxybox_color_frag_yrsh_size };
                colorFs = Graphics::createShaderModule(so);
                so = { proxybox_sphere_frag_yrsh, proxybox_sphere_frag_yrsh_size };
                sphereFs = Graphics::createShaderModule(so);
                if (!vs || !colorFs || !sphereFs) { YR_LOG("[proxybox] shader modules (%u)\n", unsigned(Graphics::lastResult())); return false; }
                kind = ScenePass::create(ViewSortOrder::FRONT_TO_BACK);
                static const VertexAttribute attr{ 0, 0, 3, VertexType::F32, false };
                PipelineCreationOptions po;
                po.vertexAttributes = &attr;
                po.vertexAttributeCount = 1;
                po.vertexStride = 12;
                po.vertexShader = &vs;
                po.fragmentShader = &colorFs;
                po.depthStencil.depthTest = true;
                po.depthStencil.depthWrite = true;
                po.depthStencil.comparison = CompareOp::GREATER;
                bool ok = kind.isValid() && colorMat.setPass(kind, po);
                po.fragmentShader = &sphereFs;
                ok = ok && sphereMat.setPass(kind, po);
                if (!ok) { YR_LOG("[proxybox] materials\n"); return false; }
                litMat.setBaseColor(vec4(0.9f, 0.6f, 0.3f, 1.0f));
                litMat.setEmissive(vec3(0.4f, 0.2f, 0.1f));
                {
                    const vec3 c(0, 0, 10), u(0, 0, 10), v(6, 0, 0);
                    floorMesh = makeQuads(&c, &u, &v, 1);
                    const vec3 qc(0, 0, 0), qu(3, 0, 0), qv(0, 3, 0);
                    quadMesh = makeQuads(&qc, &qu, &qv, 1);
                }
                boxMesh = makeBox(BOX_HALF);
                proxyMesh = makeBox(SPHERE_R);
                if (!floorMesh || !quadMesh || !boxMesh || !proxyMesh) { YR_LOG("[proxybox] meshes (%u)\n", unsigned(Graphics::lastResult())); return false; }
                place(floorItem, floorT, floorMesh, 6, SceneGeometryKind::TRIANGLES, SceneMotion::STATIC, &colorMat, vec3(0, FLOOR_Y, 0),
                      vec3(6, 0.01f, 20), vec4(0.5f, 0.5f, 0.5f, 0));
                floorItem.setRepresentativeColor(vec3(0.25f, 0.5f, 0.75f), vec3(0.1f, 0.2f, 0.3f));
                place(sphereItem, sphereT, proxyMesh, 36, SceneGeometryKind::PROCEDURAL_AABB, SceneMotion::STATIC, &sphereMat, SPHERE_C,
                      vec3(SPHERE_R, SPHERE_R, SPHERE_R), vec4(0.0f, 0.0f, 1.0f, SPHERE_R));
                boxT.setLocalRotation(quat::rotation(vec3(0, 1, 0), BOX_YAW));
                place(boxItem, boxT, boxMesh, 36, SceneGeometryKind::TRIANGLES, SceneMotion::DYNAMIC, &colorMat, boxAt(0),
                      vec3(BOX_HALF, BOX_HALF, BOX_HALF), vec4(1.0f, 0.0f, 0.0f, 0));
                // 카메라 앞 0.6 에서 화면을 다 덮는 사각형(카메라를 보도록 돌림). NONE 이라 그리지 않아야 함.
                quadT.setLocalRotation(quat::rotation(vec3(1, 0, 0), CAM_PITCH) * quat::rotation(vec3(0, 1, 0), 3.14159265f));
                const vec4 fwd = cmat4::rotate(quat::rotation(vec3(1, 0, 0), CAM_PITCH)) * vec4(0, 0, 1, 0);
                place(noneItem, quadT, quadMesh, 6, SceneGeometryKind::NONE, SceneMotion::SEMI, &colorMat,
                      CAM_POS + vec3(fwd.x, fwd.y, fwd.z) * 0.6f, vec3(3, 3, 0.01f), vec4(0.0f, 1.0f, 0.0f, 0));
                place(repItem, repT, boxMesh, 36, SceneGeometryKind::TRIANGLES, SceneMotion::SEMI, &litMat, vec3(0, 0, -20),
                      vec3(BOX_HALF, BOX_HALF, BOX_HALF), vec4(0, 0, 0, 0));
                return true;
            }

            void requestRecords() {
                const StorageBuffer& b = scene.instanceRecords();
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    recordsOk = !b;
                    YR_LOG("[proxybox] no storage buffers: instanceRecords empty %u\n", unsigned(!b));
                    return;
                }
                if (!b) { YR_LOG("[proxybox] instanceRecords is empty\n"); recordsOk = false; return; }
                bases[0] = scene.instanceRecordBase(SceneMotion::STATIC);
                bases[1] = scene.instanceRecordBase(SceneMotion::DYNAMIC);
                bases[2] = scene.instanceRecordBase(SceneMotion::SEMI);
                recordsPending = true;
                Graphics::readback(b, 0, 0, &ProxyBoxBlock::onRecords, this);
            }

            static void onRecords(const ReadbackResult& r, void* user) {
                ProxyBoxBlock* self = static_cast<ProxyBoxBlock*>(user);
                self->recordsPending = false;
                self->recordsOk = r.result == GfxResult::OK && self->checkRecords(static_cast<const uint8_t*>(r.data), r.size);
            }

            bool checkRecords(const uint8_t* data, size_t size) {
                struct Expect {
                    uint32_t motion, index, kind;
                    vec3 world, prev;
                    quat rot;
                    vec4 albedo, emissive;
                };
                const quat id;
                const quat quadRot = quat::rotation(vec3(1, 0, 0), CAM_PITCH) * quat::rotation(vec3(0, 1, 0), 3.14159265f);
                const vec4 fwd = cmat4::rotate(quat::rotation(vec3(1, 0, 0), CAM_PITCH)) * vec4(0, 0, 1, 0);
                const vec3 quadAt = CAM_POS + vec3(fwd.x, fwd.y, fwd.z) * 0.6f;
                const Expect e[5] = {
                    { 0, 0, 0, vec3(0, FLOOR_Y, 0), vec3(0, FLOOR_Y, 0), id, vec4(0.25f, 0.5f, 0.75f, 1), vec4(0.1f, 0.2f, 0.3f, 0) },
                    { 0, 1, 1, SPHERE_C, SPHERE_C, id, vec4(0, 0, 0, 1), vec4(0, 0, 0, 0) },
                    { 1, 0, 0, boxAt(RECORD_FRAME - 1), boxAt(RECORD_FRAME - 2), quat::rotation(vec3(0, 1, 0), BOX_YAW), vec4(0, 0, 0, 1), vec4(0, 0, 0, 0) },
                    { 2, 0, 2, quadAt, quadAt, quadRot, vec4(0, 0, 0, 1), vec4(0, 0, 0, 0) },
                    { 2, 1, 0, vec3(0, 0, -20), vec3(0, 0, -20), id, vec4(0.9f, 0.6f, 0.3f, 1), vec4(0.4f, 0.2f, 0.1f, 0) },
                };
                bool ok = true;
                for (int i = 0; i < 5; ++i) {
                    const size_t at = size_t(bases[e[i].motion] + e[i].index) * sizeof(SceneInstanceRecord);
                    if (at + sizeof(SceneInstanceRecord) > size) { YR_LOG("[proxybox] record %d out of the buffer (%zu > %zu)\n", i, at, size); return false; }
                    SceneInstanceRecord r;
                    std::memcpy(&r, data + at, sizeof(r));
                    const cmat4 mw = cmat4::TRS(e[i].world, e[i].rot, vec3(1, 1, 1)), mp = cmat4::TRS(e[i].prev, e[i].rot, vec3(1, 1, 1));
                    float worst = 0.0f;
                    for (int row = 0; row < 3; ++row) {
                        for (int col = 0; col < 4; ++col) {
                            worst = yr::max(worst, std::abs(r.world[row].entry[col] - mw.entry[col * 4 + row]));
                            worst = yr::max(worst, std::abs(r.prevWorld[row].entry[col] - mp.entry[col * 4 + row]));
                        }
                    }
                    for (int c = 0; c < 4; ++c) {
                        worst = yr::max(worst, std::abs(r.albedo.entry[c] - e[i].albedo.entry[c]));
                        worst = yr::max(worst, std::abs(r.emissive.entry[c] - e[i].emissive.entry[c]));
                    }
                    const bool idsOk = r.ids.x == e[i].motion && r.ids.y == e[i].index && r.ids.z == e[i].kind && r.ids.w == 0;
                    if (!idsOk || worst > 1e-5f) {
                        YR_LOG("[proxybox] record %d (motion %u index %u): ids %u %u %u %u, worst %.3g\n", i, e[i].motion, e[i].index,
                               r.ids.x, r.ids.y, r.ids.z, r.ids.w, worst);
                        ok = false;
                    }
                }
                YR_LOG("[proxybox] storage records (bases %u %u %u, %zu bytes): %s\n", bases[0], bases[1], bases[2], size, ok ? "ok" : "BAD");
                return ok;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, floorT, sphereT, boxT, quadT, repT;
            RenderItem3D<> floorItem, sphereItem, boxItem, noneItem, repItem;
            ScenePass kind;
            Material colorMat, sphereMat;
            LitMaterial litMat;
            ShaderModule vs, colorFs, sphereFs;
            Mesh floorMesh, quadMesh, boxMesh, proxyMesh;
            uint32_t bases[3] = {};
            bool recordsPending = false;
            bool recordsOk = false;
        };
    }

    GpuTestBlock* createProxyBoxBlock() { return new ProxyBoxBlock(); }
}
