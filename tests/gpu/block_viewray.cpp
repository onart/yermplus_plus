// viewray 블록(spec-09a RT1 §3-7): 광선 기법 공용 조각(src/shaders/scene/view_ray.glsl)과 세트 1 칸의 광선 칸(invViewProj·prevViewProj·
// pixelToNdc)을 봅니다. 찍는 패스의 왼쪽 절반 = 래스터, 오른쪽 절반 = 식.
//   래스터  View3D 가 바닥 + 기울인 상자 셋을 이 백엔드 오프스크린 패스의 실제 클립 규약(Vulkan Y_FLIPPED, D3D·GL·WebGPU STANDARD,
//           GLES·WebGL Z_MINUS1_Y_FLIPPED)으로 그립니다. 조각 셰이더(viewray_raster.frag)가 FragCoord·저장 깊이 → 월드와 보간한 월드,
//           월드 → 저장 깊이와 FragCoord.z, 픽셀 광선과의 거리, prevViewProj 를 견줍니다. 카메라는 프레임마다 평행 이동(δ)하고,
//           frame % 3 == 1 인 프레임(1·4·7·10 …)은 cutHistory 를 불러 δ = 0 으로 봅니다(첫 프레임도 지난 값 = 이번 값이라 같음).
//   식      클립 규약 넷 × 화면 회전 넷의 보기 값을 블록이 엔진과 같은 식(View3D 의 투영·회전·역·pixelToNdc)으로 만들어 넣고,
//           조각 셰이더(viewray_sweep.frag)가 깊이 → 월드 → 깊이 왕복을 봅니다(띠 16 개, 위부터 규약 STANDARD·Y_FLIPPED·Z_MINUS1·
//           Z_MINUS1_Y_FLIPPED × 회전 0~3). 오프스크린 패스에 없는 규약(Z_MINUS1)·회전은 여기서만 봅니다.
// 검사: 모든 성분이 허용치 안(8비트 127 이하, 지난 행렬 성분 A ≥ 207), 래스터 절반에 그린 픽셀이 넉넉히 있음.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_material.h"
#include "../../src/math/yr_projection.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "viewray_raster_vert_yrsh.h"
#include "viewray_raster_frag_yrsh.h"
#include "viewray_sweep_frag_yrsh.h"
#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        class ViewRayBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ViewRayBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(0.9f, 0.1f, INFINITY);
                cam.setLocalPosition(camStart);
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.35f));
            }
            ~ViewRayBlock() override {
                if (target) { target->setRecorder(nullptr); }
                view.removeTarget(sceneNode.get());
                if (sweepNode) { sweepNode->setRecorder(nullptr); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64 || (W & 1u)) { YR_LOG("[viewray] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;
                if (!buildScene() || !buildSweep()) { return false; }

                RenderPassCreationOptions so;
                so.width = half;
                so.height = H;
                so.color[0].format = TextureFormat::RGBA8_UNORM;
                so.color[0].sampledAfter = true;
                so.depth.format = TextureFormat::D32_FLOAT;
                RenderPass sp = Graphics::createRenderPass(so);
                if (!sp) { YR_LOG("[viewray] scene pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                sceneNode = makeUnique<PassGraph>(sp);
                YR_LOG("[viewray] offscreen clip convention %u\n", unsigned(sp.clipConvention()));
                if (!view.addTarget(sceneNode.get(), 0, &kind, 1)) { YR_LOG("[viewray] addTarget\n"); return false; }

                RenderPassCreationOptions wo;
                wo.width = half;
                wo.height = H;
                wo.color[0].format = TextureFormat::RGBA8_UNORM;
                wo.color[0].sampledAfter = true;
                RenderPass wp = Graphics::createRenderPass(wo);
                if (!wp) { YR_LOG("[viewray] sweep pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                sweepNode = makeUnique<PassGraph>(wp);
                sweepNode->setRecorder(&sweepRecorder);
                PipelineCreationOptions sweepOpts;
                sweepOpts.vertexShader = &fullVs;
                sweepOpts.fragmentShader = &sweepFs;
                sweepOpts.cullMode = Culling::NONE;
                sweepOpts.targets = wp.targetLayout();
                sweepRecorder.pipeline = Graphics::createPipeline(sweepOpts);
                if (!sweepRecorder.pipeline) { YR_LOG("[viewray] sweep pipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }

                PipelineCreationOptions bp;
                bp.vertexShader = &fullVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = Graphics::createPipeline(bp);
                const Texture results[2] = { sp.colorTarget(0), wp.colorTarget(0) };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[viewray] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, sceneNode.get());
                node.setPredecessor(1, sweepNode.get());
                return true;
            }

            void update(uint32_t frame) override {
                // 카메라를 δ 만큼 옮기고 항목의 사용자 값에 δ 를 줍니다(DYNAMIC 이라 이번 씬 갱신에 들어감). frame % 3 == 1 이면 끊김.
                const bool cut = frame % 3 == 1;
                const vec3 delta(0.013f, 0.007f, -0.011f);
                cam.setLocalPosition(camStart + delta * float(frame));
                if (cut) { view.cutHistory(); }
                const vec4 user = cut ? vec4(0, 0, 0, 0) : vec4(delta.x, delta.y, delta.z, 0);
                floorItem.setUserData(user);
                for (RenderItem3D<>& it : boxItem) { it.setUserData(user); }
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
                    YR_LOG("[viewray] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t drawn = 0, overRaster = 0, overSweep = 0, firstX = 0, firstY = 0;
                uint8_t worst[2][4] = {};
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const uint8_t* q = p + (size_t(y) * W + x) * 4;
                        const bool raster = x < half;
                        if (raster && q[3] < 128) { continue; }   // 배경
                        drawn += raster ? 1u : 0u;
                        for (int c = 0; c < 4; ++c) {
                            const uint8_t v = c == 3 ? uint8_t(255 - q[3]) : q[c];   // A: (255 − A) × 127 / 48 이 127 눈금
                            if (v > worst[raster ? 0 : 1][c]) { worst[raster ? 0 : 1][c] = v; }
                        }
                        const bool bad = q[0] > 127 || q[1] > 127 || q[2] > 127 || q[3] < 207;
                        if (bad) {
                            if (overRaster + overSweep == 0) { firstX = x; firstY = y; }
                            (raster ? overRaster : overSweep) += 1;
                        }
                    }
                }
                YR_LOG("[viewray] frame %u (cut %u): raster drawn %u of %u, over raster %u, over sweep %u (first %u,%u); worst raster world/depth/ray/prev %u %u %u %u, sweep depth/xy/ray %u %u %u (127 = tolerance)\n",
                       frame, unsigned(frame % 3 == 1), drawn, half * H, overRaster, overSweep, firstX, firstY, worst[0][0], worst[0][1], worst[0][2],
                       unsigned(worst[0][3]) * 127u / 48u, worst[1][0], worst[1][1], worst[1][2]);
                return overRaster == 0 && overSweep == 0 && drawn > half * H / 3;
            }

        private:
            /// 식 절반의 기록 콜백.
            struct SweepRecorder final : PassRecorder {
                Pipeline pipeline;
                ShaderResourceSet set;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = &pipeline;
                    d.sets[0] = &set;
                    d.count = 3;
                    pass.record(d);
                }
            };
            /// 셰이더의 YrSweepView 와 같은 꼴(std140).
            struct SweepView {
                cmat4 viewProj;
                cmat4 invViewProj;
                vec4 pixelToNdc;
            };
            struct SweepData {
                SweepView views[16];
                vec4 size;
            };

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            const vec3 camStart{ 0.3f, 2.2f, -1.5f };
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, floorT, boxT[3];
            RenderItem3D<> floorItem, boxItem[3];
            ScenePass kind;
            Material material;
            ShaderModule vs, fs, fullVs, sweepFs, blitFs;
            Mesh floorMesh, boxMesh;
            UniquePtr<PassGraph> sceneNode, sweepNode;
            SweepRecorder sweepRecorder;
            UniformBuffer sweepBuffer;
            Pipeline blit;
            ShaderResourceSet blitSet;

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

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, const vec3& at, const vec3& h) {
                t.setLocalPosition(at);
                it.setLocalAABB(AABB3D(vec4(-h.x, -h.y, -h.z, 0), vec4(h.x, h.y, h.z, 0)));
                it.setMotion(SceneMotion::DYNAMIC);
                it.setMaterial(&material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            bool buildScene() {
                ShaderModuleCreationOptions so{ viewray_raster_vert_yrsh, viewray_raster_vert_yrsh_size };
                vs = Graphics::createShaderModule(so);
                so = { viewray_raster_frag_yrsh, viewray_raster_frag_yrsh_size };
                fs = Graphics::createShaderModule(so);
                so = { subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                fullVs = Graphics::createShaderModule(so);
                so = { viewray_sweep_frag_yrsh, viewray_sweep_frag_yrsh_size };
                sweepFs = Graphics::createShaderModule(so);
                so = { subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                if (!vs || !fs || !fullVs || !sweepFs || !blitFs) { YR_LOG("[viewray] shader modules (%u)\n", unsigned(Graphics::lastResult())); return false; }
                kind = ScenePass::create(ViewSortOrder::FRONT_TO_BACK);
                static const VertexAttribute attr{ 0, 0, 3, VertexType::F32, false };
                PipelineCreationOptions po;
                po.vertexAttributes = &attr;
                po.vertexAttributeCount = 1;
                po.vertexStride = 12;
                po.vertexShader = &vs;
                po.fragmentShader = &fs;
                po.depthStencil.depthTest = true;
                po.depthStencil.depthWrite = true;
                po.depthStencil.comparison = CompareOp::GREATER;
                if (!kind.isValid() || !material.setPass(kind, po)) { YR_LOG("[viewray] material\n"); return false; }
                {
                    const vec3 c(0, 0, 0), u(0, 0, 12), v(8, 0, 0);
                    floorMesh = makeQuads(&c, &u, &v, 1);
                }
                {
                    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1), h(0.7f, 0.7f, 0.7f);
                    const vec3 us[6] = { Y * h.y, Z * h.z, Z * h.z, X * h.x, X * h.x, Y * h.y };
                    const vec3 vs_[6] = { Z * h.z, Y * h.y, X * h.x, Z * h.z, Y * h.y, X * h.x };
                    const vec3 cs[6] = { X * h.x, X * -h.x, Y * h.y, Y * -h.y, Z * h.z, Z * -h.z };
                    boxMesh = makeQuads(cs, us, vs_, 6);
                }
                if (!floorMesh || !boxMesh) { YR_LOG("[viewray] meshes (%u)\n", unsigned(Graphics::lastResult())); return false; }
                place(floorItem, floorT, floorMesh, 6, vec3(0, -0.7f, 9.0f), vec3(8, 0.01f, 12));
                const vec3 at[3] = { vec3(-1.5f, 0.0f, 4.5f), vec3(0.6f, 0.3f, 7.5f), vec3(2.0f, -0.1f, 14.0f) };
                for (int i = 0; i < 3; ++i) {
                    boxT[i].setLocalRotation(quat::rotation(vec3(0.3f, 1, 0.2f) / vec3(0.3f, 1, 0.2f).length(), 0.5f * float(i + 1)));
                    place(boxItem[i], boxT[i], boxMesh, 36, at[i], vec3(1.3f, 1.3f, 1.3f));
                }
                return true;
            }

            /// 규약 넷 × 회전 넷의 보기 값(View3D::execute 3 단계와 같은 식).
            bool buildSweep() {
                SweepData data{};
                const ClipConvention clips[4] = { ClipConvention::STANDARD, ClipConvention::Y_FLIPPED, ClipConvention::Z_MINUS1, ClipConvention::Z_MINUS1_Y_FLIPPED };
                const cmat4 g = cmat4::TRS(vec3(0.4f, 1.5f, -2.0f), quat::rotation(vec3(0.2f, 1, 0) / vec3(0.2f, 1, 0).length(), 0.6f), vec3(1, 1, 1));
                cmat4 viewM;
                if (!g.affineInverse(&viewM)) { return false; }
                const float w = 640.0f, h = 360.0f;
                for (int c = 0; c < 4; ++c) {
                    for (int rot = 0; rot < 4; ++rot) {
                        SweepView& v = data.views[c * 4 + rot];
                        cmat4 proj = (rot & 1) ? perspective<cmat4>(0.9f, w / h, 0.1f, 500.0f, clips[c]) : perspectiveInfinite<cmat4>(0.9f, w / h, 0.1f, clips[c]);
                        if (rot != 0) {
                            cmat4 r;
                            r.entry[0] = r.entry[5] = 0.0f;
                            if (rot == 1) { r.entry[4] = -1.0f; r.entry[1] = 1.0f; }
                            else if (rot == 2) { r.entry[0] = -1.0f; r.entry[5] = -1.0f; }
                            else { r.entry[4] = 1.0f; r.entry[1] = -1.0f; }
                            proj = r * proj;
                        }
                        cmat4 invProj;
                        if (!proj.inverse(&invProj)) { return false; }
                        v.viewProj = proj * viewM;
                        v.invViewProj = g * invProj;
                        const float pw = (rot & 1) ? h : w, ph = (rot & 1) ? w : h;
                        const bool zm = clips[c] == ClipConvention::Z_MINUS1 || clips[c] == ClipConvention::Z_MINUS1_Y_FLIPPED;
                        v.pixelToNdc = vec4(2.0f / pw, (clips[c] == ClipConvention::STANDARD ? -2.0f : 2.0f) / ph, zm ? 2.0f : 1.0f, 0.0f);
                    }
                }
                data.size = vec4(float(half), float(H), 0, 0);
                UniformBufferCreationOptions uo;
                uo.size = sizeof(SweepData);
                uo.fixed = true;
                uo.initialData = &data;
                sweepBuffer = Graphics::createUniformBuffer(uo);
                const UniformBuffer* ubs[1] = { &sweepBuffer };
                ShaderResourceSetCreationOptions ss;
                ss.shader = &sweepFs;
                ss.set = 0;
                ss.uniformBuffers = ubs;
                ss.uniformBufferCount = 1;
                sweepRecorder.set = sweepBuffer ? Graphics::createShaderResourceSet(ss) : ShaderResourceSet();
                if (!sweepRecorder.set) { YR_LOG("[viewray] sweep set (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createViewRayBlock() { return new ViewRayBlock(); }
}
