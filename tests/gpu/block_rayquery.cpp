// rayquery 블록(spec-09a RT2): gfx 층의 가속 구조와 ray query 를 봅니다(씬 없이 직접).
//   장면  바닥(사각형) + 상자 A(고정) + 상자 B(프레임마다 +x 로 옮김) + 기둥(고정). 메시 셋은 위치 꼴이 다릅니다:
//         바닥 FLOAT3 오프셋 0, 상자 FLOAT3 오프셋 12(법선이 앞), 기둥 SNORM16X4 오프셋 0(법선이 뒤). BLAS 는 메시마다 하나(상자 둘이
//         같은 BLAS)이고 TLAS 는 인스턴스 넷(용량 8)입니다. 프레임 4 에서 상자 B 의 BLAS 를 같은 메시로 새로 만든 것으로 바꾸고 옛 핸들을
//         놓습니다(TLAS 만 쥔 BLAS 가 다시 빌드한 뒤에 놓이는 길). 빌드는 컴퓨트 노드(BLAS → memoryBarrier → TLAS)이고 패스 노드의 선행입니다.
//   그림  물체마다 rq_object 셰이더: 방향광 쪽으로 ray query 하나(맞으면 그늘). R = 보임, G = N·L, B = 물체 번호.
//   검사  픽셀마다 CPU 광선 추적(맨 앞 물체, 그 점에서 빛 쪽 광선이 상자·기둥에 맞는지)과 견줘: 물체 번호가 다른 픽셀 ≤ 0.5%,
//         번호가 같은 픽셀 중 보임이 다른 것 ≤ 0.5%(그늘 가장자리), 그늘 픽셀 > 1/160(상자·기둥 그늘), N·L 차 ≤ 3/255.
//         실패 길: 잘못된 위치 오프셋 INVALID_ARGUMENT, 갱신 가능 메시 UNSUPPORTED(NOT_IMPLEMENTED), 용량 초과 update false.
//   RAY_QUERY 가 없는 백엔드는 원인(lastReason)을 적고 아무것도 그리지 않은 채 통과합니다(그 길만 봄).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/math/yr_projection.h"
#include "rq_object_vert_yrsh.h"
#include "rq_object_frag_yrsh.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstring>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        class RayQueryBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.depth.format = TextureFormat::D32_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                W = node.getPass().width();
                H = node.getPass().height();
                node.setRecorder(this);
                if (!Graphics::supports(GfxFeature::RAY_QUERY)) {
                    AccelerationStructure t = Graphics::createTopLevel(4);
                    YR_LOG("[rayquery] no RAY_QUERY on this backend: createTopLevel %s result %u reason %u\n", t ? "made" : "empty",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("RAY_QUERY");
                    return !t && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                if (!buildResources(node)) { return false; }
                buildNode.setRecorder(this);
                node.setPredecessor(0, &buildNode);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                frameNow = frame;
                if (frame == SWAP_FRAME) {   // 상자 B 의 BLAS 를 새것으로(같은 메시), 옛 것은 놓음 — TLAS 만 쥠
                    boxB2 = Graphics::createBottomLevel(boxMesh);
                    if (!boxB2) { YR_LOG("[rayquery] second box BLAS (%u)\n", unsigned(Graphics::lastResult())); swapOk = false; }
                }
                AccelerationInstance inst[4];
                for (int i = 0; i < 4; ++i) {
                    const Obj o = object(i, frame);
                    const float m[12] = { o.h.x, 0, 0, o.c.x, 0, o.h.y == 0.0f ? 1.0f : o.h.y, 0, o.c.y, 0, 0, o.h.z, o.c.z };
                    std::memcpy(inst[i].transform, m, sizeof(m));
                    inst[i].customIndex = uint32_t(i + 1);
                }
                inst[0].bottomLevel = &groundBlas;
                inst[1].bottomLevel = &boxBlas;
                inst[2].bottomLevel = frame >= SWAP_FRAME && boxB2 ? &boxB2 : &boxBlas;
                inst[3].bottomLevel = &pillarBlas;
                if (!tlas.update(inst, 4)) { YR_LOG("[rayquery] frame %u: tlas.update failed\n", frame); updateOk = false; }
                // 프레임 SWAP + 2: 이번 인스턴스까지는 boxB2 를 쓰고 핸들을 놓음. 다음 update 에서 인스턴스가 boxBlas 로 돌아가면 boxB2 는
                // 지난 빌드의 builtRefs 만 쥐고, 그 다음 빌드가 끝난 뒤에 놓입니다.
                if (frame == SWAP_FRAME + 2 && boxB2) {
                    boxB2Built = boxB2.isBuilt();
                    boxB2 = AccelerationStructure{};   // 다음 update 부터 인스턴스는 boxBlas. 이 핸들은 TLAS(refs·builtRefs)만 쥠
                }
            }

            void record(ComputePass& pass) override {
                pass.build(groundBlas);
                pass.build(boxBlas);
                pass.build(pillarBlas);
                if (boxB2) { pass.build(boxB2); }
                pass.memoryBarrier();
                pass.build(tlas);
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                for (int i = 0; i < 4; ++i) {
                    const Obj o = object(i, frameNow);
                    Push pc;
                    pc.viewProj = viewProj;
                    pc.model[0] = vec4(o.h.x, 0, 0, o.c.x);
                    pc.model[1] = vec4(0, o.h.y == 0.0f ? 1.0f : o.h.y, 0, o.c.y);
                    pc.model[2] = vec4(0, 0, o.h.z, o.c.z);
                    pc.color = vec4(float(i + 1) * 40.0f / 255.0f, 0, 0, 0);
                    DrawItem d;
                    d.pipeline = i == 0 ? &groundPipe : i == 3 ? &pillarPipe : &boxPipe;
                    d.sets[0] = &set;
                    d.mesh = i == 0 ? &groundMesh : i == 3 ? &pillarMesh : &boxMesh;
                    d.push = &pc;
                    d.pushSize = sizeof(pc);
                    pass.record(d);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[rayquery] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                const vec3 fwd = norm(TARGET - EYE), right = norm(vec3(0, 1, 0).cross(fwd)), up = fwd.cross(right);
                const float tanHalf = std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                Obj objs[4];
                for (int i = 0; i < 4; ++i) { objs[i] = object(i, frame); }
                uint32_t idBad = 0, visBad = 0, ndlBad = 0, shadowed = 0, compared = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float nx = (float(x) + 0.5f) / float(W) * 2.0f - 1.0f, ny = 1.0f - (float(y) + 0.5f) / float(H) * 2.0f;
                        const vec3 d = norm(fwd + right * (nx * tanHalf * aspect) + up * (ny * tanHalf));
                        int id = 0;
                        float best = INFINITY;
                        vec3 n(0, 0, 0);
                        for (int i = 0; i < 4; ++i) {
                            vec3 hn;
                            const float t = hitBox(objs[i], EYE, d, &hn);
                            if (t < best) { best = t; id = i + 1; n = hn; }
                        }
                        const uint8_t* q = p + (size_t(y) * W + x) * 4;
                        const int gotId = int(std::lround(float(q[2]) / 40.0f));
                        if (gotId != id) { ++idBad; continue; }
                        if (id == 0) { continue; }
                        ++compared;
                        const float ndl = yr::max(n.dot(TO_LIGHT), 0.0f);
                        bool vis = true;
                        if (ndl > 0.0f) {
                            const vec3 o = EYE + d * best + n * PUSH_OUT;
                            for (int i = 1; i < 4 && vis; ++i) {
                                vec3 hn;
                                const float t = hitBox(objs[i], o, TO_LIGHT, &hn);
                                vis = !(t >= T_MIN && t <= T_MAX);
                            }
                        }
                        const bool gotVis = q[0] >= 128;
                        if (gotVis != vis) { ++visBad; }
                        if (!vis) { ++shadowed; }
                        if (std::abs(int(q[1]) - int(std::lround(ndl * 255.0f))) > 3) { ++ndlBad; }
                    }
                }
                const uint32_t total = W * H;
                YR_LOG("[rayquery] frame %u: id mismatch %u, visibility mismatch %u of %u compared, shadowed %u, N.L off %u (allow %u each)\n",
                       frame, idBad, visBad, compared, shadowed, ndlBad, total / 200);
                return idBad <= total / 200 && visBad <= total / 200 && ndlBad <= total / 200 && shadowed > total / 160;
            }

            bool passed() const override {
                if (skipped) { return true; }
                YR_LOG("[rayquery] tlas updates %s, swap %s (second BLAS built %d), memory: ground %llu box %llu pillar %llu tlas %llu bytes\n",
                       updateOk ? "ok" : "BAD", swapOk ? "ok" : "BAD", int(boxB2Built), (unsigned long long)groundBlas.memorySize(),
                       (unsigned long long)boxBlas.memorySize(), (unsigned long long)pillarBlas.memorySize(), (unsigned long long)tlas.memorySize());
                return updateOk && swapOk && boxB2Built && failuresOk;
            }

        private:
            struct Obj {
                vec3 c, h;   // 중심, 반 크기(바닥은 y 반 크기 0)
            };
            struct Push {
                cmat4 viewProj;
                vec4 model[3];
                vec4 color;
            };
            static_assert(sizeof(Push) == 128, "push 128B");
            struct LightBlock {
                vec4 toLight;
                vec4 params;
            };

            static constexpr float FOV = 0.9f;
            static constexpr uint32_t SWAP_FRAME = 4;
            static constexpr float PUSH_OUT = 1e-3f, T_MIN = 1e-3f, T_MAX = 100.0f;
            const vec3 EYE{ 0.0f, 4.0f, -3.0f };
            const vec3 TARGET{ 0.0f, 0.0f, 6.0f };
            const vec3 TO_LIGHT = norm(vec3(-0.6f, 1.0f, -0.4f));

            static vec3 norm(const vec3& v) { return v * (1.0f / v.length()); }

            /// 물체 i 의 상자(바닥은 두께 0). 상자 B 는 프레임마다 옮김.
            static Obj object(int i, uint32_t frame) {
                if (i == 0) { return { vec3(0, 0, 6), vec3(6, 0, 8) }; }
                if (i == 1) { return { vec3(-2.0f, 0.8f, 5.0f), vec3(0.8f, 0.8f, 0.8f) }; }
                if (i == 2) { return { vec3(0.3f + 0.06f * float(frame), 0.6f, 8.0f), vec3(0.6f, 0.6f, 0.6f) }; }
                return { vec3(2.5f, 1.5f, 4.0f), vec3(0.3f, 1.5f, 0.3f) };
            }

            /// 축 정렬 상자(두께 0 이면 판)와 광선의 가장 가까운 양의 t. 없으면 INFINITY. *n 은 맞은 면의 바깥 법선.
            static float hitBox(const Obj& b, const vec3& o, const vec3& d, vec3* n) {
                float t0 = 0.0f, t1 = INFINITY;
                int axis = -1;
                float sign = 0.0f;
                for (int a = 0; a < 3; ++a) {
                    const float oa = o.entry[a] - b.c.entry[a], da = d.entry[a], h = b.h.entry[a];
                    if (std::abs(da) < 1e-12f) {
                        if (std::abs(oa) > h) { return INFINITY; }
                        continue;
                    }
                    float ta = (-h - oa) / da, tb = (h - oa) / da;
                    const float sa = da > 0.0f ? -1.0f : 1.0f;   // 들어가는 면의 바깥 법선
                    if (ta > tb) { std::swap(ta, tb); }
                    if (ta > t0) { t0 = ta; axis = a; sign = sa; }
                    t1 = yr::min(t1, tb);
                    if (t0 > t1) { return INFINITY; }
                }
                if (axis < 0 || t0 <= 0.0f) { return INFINITY; }
                *n = vec3(0, 0, 0);
                n->entry[axis] = sign;
                return t0;
            }

            bool buildResources(PassGraph& node) {
                ShaderModuleCreationOptions so{ rq_object_vert_yrsh, rq_object_vert_yrsh_size };
                vs = Graphics::createShaderModule(so);
                so = { rq_object_frag_yrsh, rq_object_frag_yrsh_size };
                fs = Graphics::createShaderModule(so);
                if (!vs || !fs) { YR_LOG("[rayquery] shader modules (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                // 단위 상자 면 여섯(반 크기 1): 면마다 정점 넷·삼각형 둘
                struct Face { vec3 n, u, v; };
                const Face faces[6] = { { vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1) }, { vec3(-1, 0, 0), vec3(0, 0, 1), vec3(0, 1, 0) },
                                        { vec3(0, 1, 0), vec3(0, 0, 1), vec3(1, 0, 0) }, { vec3(0, -1, 0), vec3(1, 0, 0), vec3(0, 0, 1) },
                                        { vec3(0, 0, 1), vec3(1, 0, 0), vec3(0, 1, 0) }, { vec3(0, 0, -1), vec3(0, 1, 0), vec3(1, 0, 0) } };
                Array<uint16_t> idx;
                Array<float> box;              // 법선 f3, 위치 f3, 1 (28B)
                Array<uint8_t> pillar;         // 위치 snorm16×4, 법선 f3 (20B)
                for (int f = 0; f < 6; ++f) {
                    const uint16_t b = uint16_t(f * 4);
                    for (int k = 0; k < 4; ++k) {
                        const float su = (k == 1 || k == 2) ? 1.0f : -1.0f, sv = (k >= 2) ? 1.0f : -1.0f;
                        const vec3 pos = faces[f].n + faces[f].u * su + faces[f].v * sv;
                        const float bv[7] = { faces[f].n.x, faces[f].n.y, faces[f].n.z, pos.x, pos.y, pos.z, 1.0f };
                        box.insert(box.end(), bv, bv + 7);
                        const int16_t s[4] = { int16_t(pos.x * 32767.0f), int16_t(pos.y * 32767.0f), int16_t(pos.z * 32767.0f), 32767 };
                        const uint8_t* sb = reinterpret_cast<const uint8_t*>(s);
                        const uint8_t* nb = reinterpret_cast<const uint8_t*>(&faces[f].n.x);
                        pillar.insert(pillar.end(), sb, sb + 8);
                        pillar.insert(pillar.end(), nb, nb + 12);
                    }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                const float ground[4 * 7] = { -1, 0, -1, 1, 0, 1, 0,   1, 0, -1, 1, 0, 1, 0,   1, 0, 1, 1, 0, 1, 0,   -1, 0, 1, 1, 0, 1, 0 };   // 위치 f3, 1, 법선 f3
                const uint16_t groundIdx[6] = { 0, 1, 2, 0, 2, 3 };

                MeshCreationOptions mo;
                mo.vertices = ground; mo.vertexCount = 4; mo.vertexStride = 28;
                mo.indices = groundIdx; mo.indexCount = 6; mo.indexSize = 2;
                groundMesh = Graphics::createMesh(mo);
                mo = MeshCreationOptions{};
                mo.vertices = box.data(); mo.vertexCount = 24; mo.vertexStride = 28;
                mo.indices = idx.data(); mo.indexCount = 36; mo.indexSize = 2;
                mo.positionOffset = 12;
                boxMesh = Graphics::createMesh(mo);
                mo = MeshCreationOptions{};
                mo.vertices = pillar.data(); mo.vertexCount = 24; mo.vertexStride = 20;
                mo.indices = idx.data(); mo.indexCount = 36; mo.indexSize = 2;
                mo.positionFormat = MeshPositionFormat::SNORM16X4;
                pillarMesh = Graphics::createMesh(mo);
                if (!groundMesh || !boxMesh || !pillarMesh) { YR_LOG("[rayquery] meshes (%u)\n", unsigned(Graphics::lastResult())); return false; }

                groundBlas = Graphics::createBottomLevel(groundMesh);
                boxBlas = Graphics::createBottomLevel(boxMesh);
                pillarBlas = Graphics::createBottomLevel(pillarMesh);
                tlas = Graphics::createTopLevel(8);
                if (!groundBlas || !boxBlas || !pillarBlas || !tlas) {
                    YR_LOG("[rayquery] acceleration structures (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                failuresOk = checkFailures();

                PipelineCreationOptions po;
                po.vertexShader = &vs;
                po.fragmentShader = &fs;
                po.cullMode = Culling::NONE;
                po.depthStencil.depthTest = true;
                po.depthStencil.depthWrite = true;
                po.depthStencil.comparison = CompareOp::GREATER;
                po.targets = node.getPass().targetLayout();
                const VertexAttribute groundAttr[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 3, VertexType::F32, false } };
                const VertexAttribute boxAttr[2] = { { 0, 12, 4, VertexType::F32, false }, { 1, 0, 3, VertexType::F32, false } };
                const VertexAttribute pillarAttr[2] = { { 0, 0, 4, VertexType::I16, true }, { 1, 8, 3, VertexType::F32, false } };
                po.vertexAttributeCount = 2;
                po.vertexAttributes = groundAttr; po.vertexStride = 28;
                groundPipe = Graphics::createPipeline(po);
                po.vertexAttributes = boxAttr; po.vertexStride = 28;
                boxPipe = Graphics::createPipeline(po);
                po.vertexAttributes = pillarAttr; po.vertexStride = 20;
                pillarPipe = Graphics::createPipeline(po);
                if (!groundPipe || !boxPipe || !pillarPipe) { YR_LOG("[rayquery] pipelines (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                LightBlock lb{ vec4(TO_LIGHT.x, TO_LIGHT.y, TO_LIGHT.z, 0), vec4(PUSH_OUT, T_MIN, T_MAX, 0) };
                UniformBufferCreationOptions uo;
                uo.size = sizeof(lb);
                uo.fixed = true;
                uo.initialData = &lb;
                light = Graphics::createUniformBuffer(uo);
                const UniformBuffer* ubs[1] = { &light };
                const AccelerationStructure* as[1] = { &tlas };
                ShaderResourceSetCreationOptions sc;
                sc.shader = &fs;
                sc.set = 0;
                sc.uniformBuffers = ubs;
                sc.uniformBufferCount = 1;
                sc.accelerationStructures = as;
                sc.accelerationStructureCount = 1;
                set = light ? Graphics::createShaderResourceSet(sc) : ShaderResourceSet();
                if (!set) { YR_LOG("[rayquery] set (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                const float aspect = float(W) / float(H);
                const ClipConvention clip = node.getPass().clipConvention();
                viewProj = perspectiveInfinite<cmat4>(FOV, aspect, 0.1f, clip) * lookAt<cmat4>(EYE, TARGET, vec3(0, 1, 0));
                return true;
            }

            /// 실패 길(머리말 "검사").
            bool checkFailures() {
                bool ok = true;
                const float v[4 * 7] = {};
                MeshCreationOptions mo;
                mo.vertices = v; mo.vertexCount = 3; mo.vertexStride = 28;
                mo.positionOffset = 20;   // 20 + 12 > 28
                Mesh bad = Graphics::createMesh(mo);
                AccelerationStructure a = bad ? Graphics::createBottomLevel(bad) : AccelerationStructure();
                if (a || Graphics::lastResult() != GfxResult::INVALID_ARGUMENT) { YR_LOG("[rayquery] bad position offset: %u\n", unsigned(Graphics::lastResult())); ok = false; }
                mo.positionOffset = 0;
                mo.fixed = false;
                Mesh dyn = Graphics::createMesh(mo);
                a = dyn ? Graphics::createBottomLevel(dyn) : AccelerationStructure();
                if (a || Graphics::lastResult() != GfxResult::UNSUPPORTED || Graphics::lastReason() != GfxReason::NOT_IMPLEMENTED) {
                    YR_LOG("[rayquery] updatable mesh BLAS: %u reason %u\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); ok = false;
                }
                AccelerationInstance many[9];
                for (AccelerationInstance& i : many) { i.bottomLevel = &boxBlas; }
                if (tlas.update(many, 9)) { YR_LOG("[rayquery] update over capacity succeeded\n"); ok = false; }
                if (tlas.kind() != AccelerationStructureKind::TOP_LEVEL || tlas.capacity() != 8 || boxBlas.kind() != AccelerationStructureKind::BOTTOM_LEVEL
                    || boxBlas.capacity() != 0 || tlas.memorySize() == 0 || boxBlas.isBuilt()) {
                    YR_LOG("[rayquery] queries: kind %u capacity %u memory %llu built %d\n", unsigned(tlas.kind()), tlas.capacity(),
                           (unsigned long long)tlas.memorySize(), int(boxBlas.isBuilt()));
                    ok = false;
                }
                YR_LOG("[rayquery] failure paths %s\n", ok ? "ok" : "BAD");
                return ok;
            }

            uint32_t W = 0, H = 0;
            uint32_t frameNow = 1;
            bool skipped = false, updateOk = true, swapOk = true, boxB2Built = false, failuresOk = false;
            ComputeGraph buildNode;
            ShaderModule vs, fs;
            Mesh groundMesh, boxMesh, pillarMesh;
            AccelerationStructure groundBlas, boxBlas, pillarBlas, boxB2, tlas;
            Pipeline groundPipe, boxPipe, pillarPipe;
            UniformBuffer light;
            ShaderResourceSet set;
            cmat4 viewProj;
        };
    }

    GpuTestBlock* createRayQueryBlock() { return new RayQueryBlock(); }
}
