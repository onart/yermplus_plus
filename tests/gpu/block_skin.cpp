// skin 블록(spec-58 AN4): 컴퓨트 스키닝(Skinning, src/scene/yr_skinning.h)과 GPU 쓰기 메시(MeshCreationOptions::gpuWritable)를 봅니다.
//   원본  손으로 만든 띠(2 열 × 9 줄 = 정점 18, 삼각형 16, 인덱스 U16) — 보폭 64 의 스킨 원본(Lit FLOAT 48 + JOINTS0 U16x4 + WEIGHTS0
//         정규화 U16x4). 관절은 (0, 1, 0, 7)(넷째 7 은 관절 수 3 에 맞춰 2 로 잘림), 무게는 (1 - t, 0.75 t, 0, 0.25 t) 에 열 1 은 절반(합이
//         1 이 아니어도 합으로 나눔), 맨 위 열 1 정점은 무게가 모두 0(관절 0 으로). 법선 (1, 0, 0)·접선 (0, 1, 0, -1) 이 돌아갑니다.
//   관절  0 항등, 1 원점 둘레 z 회전 0.3 + 0.25 f(라디안, f = 프레임), 2 회전 -반각 + 밀기 (0.1 sin f, 0.05). 프레임마다 setPalette.
//   그림  출력 메시 단어(정점 18 × 12 + 인덱스 24 = 240)를 맨 윗줄 픽셀에 바이트로(skin_dump.frag, meshStorage 를 조각 셰이더가 읽음) +
//         출력 메시를 그대로 정점·인덱스 버퍼로 그린 흰 띠(skin_mesh.vert — 컴퓨트가 쓴 메시를 그리기가 바로 읽는 길).
//   검사  CPU 스키닝과 견줘: 위치·법선·접선 xyz 차 ≤ 1e-5, uv·접선 w·인덱스는 비트로 같음. 흰 띠는 CPU 가 같은 삼각형을 픽셀 중심으로 덮은
//         그림과 다른 픽셀 ≤ 가장자리 몫(덮인 픽셀의 2% 와 40 중 큰 것), 덮인 픽셀 > 2000.
//   실패 길: gpuWritable + 갱신 가능(fixed=false) 메시는 UNSUPPORTED(WRITABLE_UPDATE), gpuWritable 아닌 메시의 meshStorage 는 INVALID_ARGUMENT.
// 판 skin_rt(YR_SKIN_RT=1): 흰 띠를 래스터 대신 ray query 로 그립니다 — 출력 메시의 BLAS 를 갱신 허용(allowUpdate)으로 만들고 컴퓨트
//   노드(스키닝 뒤)에서 프레임마다 ComputePass::refit(4 번째마다 rebuild) → memoryBarrier → TLAS build(인스턴스는 그대로 — refit 한
//   BLAS 를 가리켜 다시 빌드되는 길). 검사는 같습니다. RAY_QUERY 가 없는 백엔드는 그 판을 건너뜁니다(skipped).
//   컴퓨트·저장 버퍼가 없는 백엔드(GLES 3.0·WebGL2)는 Skinning::supported() 가 거짓이고 gpuWritable 메시가 UNSUPPORTED 인지 적은 뒤
//   그리지 않고 통과합니다(그쪽은 정점 셰이더 스키닝 — 판 skin_lit).
// 판 skin_lit(YR_SKIN_LIT=1, spec-58 AN4d 정점 셰이더 스키닝 — 모든 백엔드): 컴퓨트 없이 같은 원본 메시를 씬(TONEMAPPED LitPipeline)으로
//   그립니다. 머티리얼은 방출 흰색·기본색 검정·양면 LitMaterial 의 스킨 판 사본(createSkinnedCopy, lit_skin.vert)이고, 관절 행렬 텍스처
//   (R32_FLOAT 12 × 3, updatable)를 프레임마다 updateRegion. 카메라는 원점에서 +z, 직교(높이 2), 항목은 z = 3 — 띠의 x·y 가 화면 NDC
//   (x 는 화면비로 나눔). 검사는 밝은 픽셀(R > 64)이 CPU 덮임과 같은지(같은 허용). 거절 길: 만들기 전 사본·스킨 판 없는 머티리얼
//   (UnlitMaterial — Material 기본)의 사본은 nullptr.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_skinning.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_unlit.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/core/yr_unique_ptr.h"
#include "subpass_full_vert_yrsh.h"
#include "skin_dump_frag_yrsh.h"
#include "skin_mesh_vert_yrsh.h"
#include "skin_mesh_frag_yrsh.h"
#include "skin_rt_frag_yrsh.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360, ROWS = 9, VERTS = ROWS * 2, TRIS = (ROWS - 1) * 2, INDICES = TRIS * 3, JOINTS = 3;
        constexpr uint32_t OUT_WORDS = VERTS * 12 + INDICES / 2;

        struct SourceVertex {
            float pos[3], normal[3], uv[2], tangent[4];
            uint16_t joints[4], weights[4];
        };
        static_assert(sizeof(SourceVertex) == SKIN_SOURCE_STRIDE, "skin source stride");

        class SkinBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            ~SkinBlock() override {
                if (node) { node->setRecorder(nullptr); }
                if (litTarget) { view.removeTarget(litTarget); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po = GpuTestBlock::passOptions();
                if (std::getenv("YR_SKIN_LIT")) { po.depth.format = TextureFormat::D32_FLOAT; }   // lit 은 깊이 선행
                return po;
            }

            bool setup(PassGraph& target) override {
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[skin] size must be 640x360\n"); return false; }
                buildSource();
                if (std::getenv("YR_SKIN_LIT")) { return setupLit(target); }
                node = &target;
                target.setRecorder(this);
                MeshCreationOptions mo;
                mo.vertices = source;
                mo.vertexCount = VERTS;
                mo.vertexStride = SKIN_SOURCE_STRIDE;
                mo.indices = indices;
                mo.indexCount = INDICES;
                mo.indexSize = 2;
                mo.gpuWritable = true;
                rt = std::getenv("YR_SKIN_RT") != nullptr;
                if (rt && !Graphics::supports(GfxFeature::RAY_QUERY)) {
                    YR_LOG("[skin] skin_rt: no RAY_QUERY on this backend (reason %u)\n", unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("RAY_QUERY");
                    return true;
                }
                if (!Skinning::supported()) {
                    const Mesh m = Graphics::createMesh(mo);
                    YR_LOG("[skin] no compute skinning on this backend: gpuWritable mesh %s (result %u reason %u)\n", m ? "made" : "refused",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("COMPUTE");
                    return !m && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                // 실패 길: 갱신 가능 + gpuWritable, gpuWritable 아닌 메시의 meshStorage
                MeshCreationOptions bad = mo;
                bad.fixed = false;
                const Mesh refused = Graphics::createMesh(bad);
                const bool refusedOk = !refused && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::WRITABLE_UPDATE;
                MeshCreationOptions plain = mo;
                plain.gpuWritable = false;
                const Mesh plainMesh = Graphics::createMesh(plain);
                const StorageBuffer none = plainMesh ? Graphics::meshStorage(plainMesh) : StorageBuffer();
                const bool noneOk = plainMesh && !none && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                YR_LOG("[skin] refusals: writable update %s, meshStorage of a plain mesh %s\n", refusedOk ? "ok" : "WRONG", noneOk ? "ok" : "WRONG");
                if (!refusedOk || !noneOk) { return false; }

                sourceMesh = Graphics::createMesh(mo);
                if (!sourceMesh) { YR_LOG("[skin] source mesh (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                job = skinning.add(sourceMesh, VERTS, SKIN_SOURCE_STRIDE, INDICES, 2, JOINTS);
                if (job == Skinning::NONE) { YR_LOG("[skin] Skinning::add refused\n"); return false; }
                outputView = Graphics::meshStorage(skinning.output(job));
                if (!outputView) { YR_LOG("[skin] meshStorage of the output (result %u)\n", unsigned(Graphics::lastResult())); return false; }

                ShaderModuleCreationOptions fv{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                fullVert = Graphics::createShaderModule(fv);
                ShaderModuleCreationOptions df{ skin_dump_frag_yrsh, skin_dump_frag_yrsh_size };
                dumpFrag = Graphics::createShaderModule(df);
                ShaderModuleCreationOptions mv{ skin_mesh_vert_yrsh, skin_mesh_vert_yrsh_size };
                meshVert = Graphics::createShaderModule(mv);
                ShaderModuleCreationOptions mf{ skin_mesh_frag_yrsh, skin_mesh_frag_yrsh_size };
                meshFrag = Graphics::createShaderModule(mf);
                if (!fullVert || !dumpFrag || !meshVert || !meshFrag) { YR_LOG("[skin] shaders (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                PipelineCreationOptions p;
                p.vertexShader = &fullVert;
                p.fragmentShader = &dumpFrag;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                dumpPipe = Graphics::createPipeline(p);
                const VertexAttribute pos[1] = { { 0, 0, 3, VertexType::F32, false } };
                p.vertexShader = &meshVert;
                p.fragmentShader = &meshFrag;
                p.vertexAttributes = pos;
                p.vertexAttributeCount = 1;
                p.vertexStride = SKIN_OUTPUT_STRIDE;
                meshPipe = Graphics::createPipeline(p);
                const StorageBuffer* ob[1] = { &outputView };
                ShaderResourceSetCreationOptions s;
                s.shader = &dumpFrag;
                s.set = 0;
                s.storageBuffers = ob;
                s.storageBufferCount = 1;
                dumpSet = dumpPipe ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!dumpPipe || !meshPipe || !dumpSet) { YR_LOG("[skin] pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                if (rt && !setupRayQuery(target)) { return false; }
                ySign = (target.getPass().clipConvention() == ClipConvention::Y_FLIPPED || target.getPass().clipConvention() == ClipConvention::Z_MINUS1_Y_FLIPPED) ? -1.0f : 1.0f;
                target.setPredecessor(0, rt ? static_cast<ExecGraph*>(&accelNode) : static_cast<ExecGraph*>(&skinning));
                return true;
            }

            bool setupLit(PassGraph& target) {
                lit = true;
                if (!litPipe.create(LitOutput::TONEMAPPED)) { YR_LOG("[skin] lit pipeline (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                MeshCreationOptions mo;
                mo.vertices = source;
                mo.vertexCount = VERTS;
                mo.vertexStride = SKIN_SOURCE_STRIDE;
                mo.indices = indices;
                mo.indexCount = INDICES;
                mo.indexSize = 2;
                sourceMesh = Graphics::createMesh(mo);
                float rest[JOINTS * 12];
                palette(0, rest);
                TextureCreationOptions to;
                to.format = TextureFormat::R32_FLOAT;
                to.width = LIT_JOINT_TEXTURE_WIDTH;
                to.height = JOINTS;
                to.data = rest;
                to.updatable = true;
                joints = Graphics::createTexture(to);
                if (!sourceMesh || !joints) { YR_LOG("[skin] lit mesh / joint texture (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                // 거절 길: 만들기 전 사본, 스킨 판 없는 머티리얼(Material 기본)
                const bool beforeOk = !plainMaterial.createSkinnedCopy(joints);
                UnlitMaterial unlit;
                const bool unlitOk = !static_cast<Material&>(unlit).createSkinnedCopy(joints);
                plainMaterial.setBaseColor(vec4(0, 0, 0, 1));
                plainMaterial.setEmissive(vec3(1, 1, 1));
                plainMaterial.setDoubleSided(true);
                if (!plainMaterial.create(litPipe, LitMode::SOLID)) { YR_LOG("[skin] lit material\n"); return false; }
                skinMaterial.reset(plainMaterial.createSkinnedCopy(joints));
                YR_LOG("[skin] skin_lit refusals: copy before create %s, copy of a non-lit material %s; skinned copy %s\n", beforeOk ? "ok" : "WRONG",
                       unlitOk ? "ok" : "WRONG", skinMaterial ? "made" : "FAILED");
                if (!beforeOk || !unlitOk || !skinMaterial) { return false; }
                stripT.setLocalPosition(vec3(0, 0, 3));
                strip.setLocalAABB(AABB3D(vec4(-2, -2, -1, 0), vec4(2, 2, 1, 0)));   // 스킨 자세가 바인드 자세 밖으로 나가도 잘리지 않게
                strip.setMotion(SceneMotion::STATIC);
                strip.setMaterial(skinMaterial.get());
                SceneGeometry g;
                g.mesh = sourceMesh;
                g.count = INDICES;
                strip.setGeometry(g);
                strip.source.attachTo(&stripT);
                scene.add(&strip);
                scene.setAmbient(vec3(0, 0, 0), vec3(0, 0, 0));
                view.addScene(&scene);
                view.camera.attachTo(&camT);
                view.setOrthographic(2.0f, 0.1f, 100.0f);
                if (!view.addTarget(&target, 0, litPipe.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[skin] addTarget\n"); return false; }
                litTarget = &target;
                return true;
            }

            bool setupRayQuery(PassGraph& target) {
                BottomLevelCreationOptions bo;
                bo.allowUpdate = true;
                blas = Graphics::createBottomLevel(skinning.output(job), bo);
                tlas = Graphics::createTopLevel(1);
                if (!blas || !tlas) { YR_LOG("[skin] acceleration structures (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                AccelerationInstance inst;
                inst.bottomLevel = &blas;
                if (!tlas.update(&inst, 1)) { YR_LOG("[skin] tlas.update failed\n"); return false; }
                ShaderModuleCreationOptions rf{ skin_rt_frag_yrsh, skin_rt_frag_yrsh_size };
                rtFrag = Graphics::createShaderModule(rf);
                PipelineCreationOptions p;
                p.vertexShader = &fullVert;
                p.fragmentShader = &rtFrag;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                rtPipe = rtFrag ? Graphics::createPipeline(p) : Pipeline();
                const AccelerationStructure* as[1] = { &tlas };
                ShaderResourceSetCreationOptions s;
                s.shader = &rtFrag;
                s.set = 0;
                s.accelerationStructures = as;
                s.accelerationStructureCount = 1;
                rtSet = rtPipe ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!rtSet) { YR_LOG("[skin] ray query pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                accelNode.setRecorder(this);
                accelNode.setPredecessor(0, &skinning);
                return true;
            }

            void record(ComputePass& pass) override {   // 가속 구조 노드(skin_rt)
                pass.refit(blas, frameNow % 4 == 3);
                pass.memoryBarrier();
                pass.build(tlas);
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                frameNow = frame;
                palette(frame, pal);
                if (lit) {
                    if (!joints.updateRegion(pal, 0, 0, 0, 0, LIT_JOINT_TEXTURE_WIDTH, JOINTS)) { YR_LOG("[skin] frame %u: joint texture update failed\n", frame); paletteFailed = true; }
                    return;
                }
                if (!skinning.setPalette(job, pal, JOINTS)) { YR_LOG("[skin] frame %u: setPalette failed\n", frame); paletteFailed = true; }
            }

            void record(RenderPass& pass) override {
                if (skipped || lit) { return; }
                const uint32_t dumpPush[4] = { OUT_WORDS, 0, 0, 0 };
                pass.bindPipeline(dumpPipe);
                pass.bindSet(0, dumpSet);
                pass.push(dumpPush, sizeof(dumpPush));
                pass.draw(nullptr, 0, 3);
                if (rt) {
                    const uint32_t rtPush[4] = { W, H, 0, 0 };
                    pass.bindPipeline(rtPipe);
                    pass.bindSet(0, rtSet);
                    pass.push(rtPush, sizeof(rtPush));
                    pass.draw(nullptr, 0, 3);
                    return;
                }
                const float meshPush[4] = { ySign, 0.0f, 0.0f, 0.0f };
                pass.bindPipeline(meshPipe);
                pass.push(meshPush, sizeof(meshPush));
                pass.draw(&skinning.output(job));
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (paletteFailed) { return false; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[skin] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                float matrices[JOINTS * 12];
                palette(frame, matrices);
                float expect[VERTS * 12];
                cpuSkin(matrices, expect);
                // 단어 덤프(맨 윗줄 — skin_lit 은 없음)
                uint32_t badFloat = 0, badBits = 0;
                float worst = 0.0f;
                const float aspect = lit ? float(W) / float(H) : 1.0f;   // skin_lit: 직교 높이 2 → x 는 화면비로 나눔
                for (uint32_t i = 0; i < (lit ? 0u : OUT_WORDS); ++i) {
                    uint32_t got;
                    std::memcpy(&got, px + size_t(i) * 4, 4);
                    if (i >= VERTS * 12) {   // 인덱스
                        uint32_t want;
                        std::memcpy(&want, reinterpret_cast<const uint8_t*>(indices) + size_t(i - VERTS * 12) * 4, 4);
                        if (got != want && badBits++ < 4) { YR_LOG("[skin] index word %u: got %08x want %08x\n", i - VERTS * 12, got, want); }
                        continue;
                    }
                    const uint32_t c = i % 12;
                    float g;
                    std::memcpy(&g, &got, 4);
                    if (c == 6 || c == 7 || c == 11) {   // uv·접선 w 는 그대로
                        uint32_t want;
                        std::memcpy(&want, &expect[i], 4);
                        if (got != want && badBits++ < 4) { YR_LOG("[skin] vertex %u word %u: got %08x want %08x\n", i / 12, c, got, want); }
                        continue;
                    }
                    const float d = std::fabs(g - expect[i]);
                    if (!(d <= 1e-5f)) {
                        if (badFloat++ < 4) { YR_LOG("[skin] vertex %u word %u: got %.7g want %.7g\n", i / 12, c, double(g), double(expect[i])); }
                    }
                    else if (d > worst) { worst = d; }
                }
                // 흰 띠: CPU 가 덮은 픽셀과 견줌(덤프 줄 아래만)
                uint32_t covered = 0, wrong = 0;
                for (uint32_t y = lit ? 0u : 1u; y < H; ++y) {
                    for (uint32_t x = 0; x < W; ++x) {
                        const float nx = ((float(x) + 0.5f) / float(W) * 2.0f - 1.0f) * aspect, ny = 1.0f - (float(y) + 0.5f) / float(H) * 2.0f;
                        bool in = false;
                        for (uint32_t t = 0; t < TRIS && !in; ++t) {
                            const float* a = &expect[indices[t * 3] * 12];
                            const float* b = &expect[indices[t * 3 + 1] * 12];
                            const float* c = &expect[indices[t * 3 + 2] * 12];
                            const float e0 = (b[0] - a[0]) * (ny - a[1]) - (b[1] - a[1]) * (nx - a[0]);
                            const float e1 = (c[0] - b[0]) * (ny - b[1]) - (c[1] - b[1]) * (nx - b[0]);
                            const float e2 = (a[0] - c[0]) * (ny - c[1]) - (a[1] - c[1]) * (nx - c[0]);
                            in = (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
                        }
                        const uint8_t* g = px + (size_t(y) * W + x) * 4;
                        const bool white = lit ? g[0] > 64 : g[0] == 255 && g[1] == 255 && g[2] == 255;
                        covered += in ? 1u : 0u;
                        wrong += in != white ? 1u : 0u;
                    }
                }
                const uint32_t allowed = covered / 50 > 40 ? covered / 50 : 40;
                YR_LOG("[skin] frame %u: float words off %u (worst %.3g), bit words off %u, band covered %u wrong %u (allowed %u)\n", frame, badFloat,
                       double(worst), badBits, covered, wrong, allowed);
                return badFloat == 0 && badBits == 0 && covered > 2000 && wrong <= allowed;
            }

        private:
            void buildSource() {
                for (uint32_t r = 0; r < ROWS; ++r) {
                    const float t = float(r) / float(ROWS - 1);
                    for (uint32_t c = 0; c < 2; ++c) {
                        SourceVertex& v = source[r * 2 + c];
                        v.pos[0] = c ? 0.1f : -0.1f;
                        v.pos[1] = -0.8f + 1.6f * t;
                        v.pos[2] = 0.0f;
                        v.normal[0] = 1.0f; v.normal[1] = 0.0f; v.normal[2] = 0.0f;
                        v.uv[0] = float(c);
                        v.uv[1] = t;
                        v.tangent[0] = 0.0f; v.tangent[1] = 1.0f; v.tangent[2] = 0.0f; v.tangent[3] = -1.0f;
                        v.joints[0] = 0; v.joints[1] = 1; v.joints[2] = 0; v.joints[3] = 7;
                        const float scale = c ? 0.5f : 1.0f;
                        const float wv[4] = { (1.0f - t) * scale, 0.75f * t * scale, 0.0f, 0.25f * t * scale };
                        for (int k = 0; k < 4; ++k) { v.weights[k] = (r == ROWS - 1 && c == 1) ? uint16_t(0) : uint16_t(std::lround(wv[k] * 65535.0f)); }
                    }
                }
                for (uint32_t q = 0; q + 1 < ROWS; ++q) {
                    const uint16_t a = uint16_t(q * 2), b = uint16_t(a + 1), c = uint16_t(a + 2), d = uint16_t(a + 3);
                    const uint16_t tri[6] = { a, b, d, a, d, c };
                    std::memcpy(&indices[q * 6], tri, sizeof(tri));
                }
            }

            static void palette(uint32_t frame, float* m) {
                const float a = 0.3f + 0.25f * float(frame);
                const float c = std::cos(a), s = std::sin(a), c2 = std::cos(-0.5f * a), s2 = std::sin(-0.5f * a);
                const float m0[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
                const float m1[12] = { c, -s, 0, 0, s, c, 0, 0, 0, 0, 1, 0 };
                const float m2[12] = { c2, -s2, 0, 0.1f * std::sin(float(frame)), s2, c2, 0, 0.05f, 0, 0, 1, 0 };
                std::memcpy(m, m0, sizeof(m0));
                std::memcpy(m + 12, m1, sizeof(m1));
                std::memcpy(m + 24, m2, sizeof(m2));
            }

            // skin.comp 와 같은 식(무게를 합으로 나눔, 관절을 잘라 냄)
            void cpuSkin(const float* m, float* out) const {
                for (uint32_t i = 0; i < VERTS; ++i) {
                    const SourceVertex& v = source[i];
                    float w[4], sum = 0.0f;
                    for (int k = 0; k < 4; ++k) { w[k] = float(v.weights[k]) / 65535.0f; sum += w[k]; }
                    if (sum > 0.0f) { for (float& x : w) { x /= sum; } }
                    else { w[0] = 1.0f; w[1] = w[2] = w[3] = 0.0f; }
                    float r[12] = {};
                    for (int k = 0; k < 4; ++k) {
                        const uint32_t j = v.joints[k] < JOINTS ? v.joints[k] : JOINTS - 1;
                        for (int e = 0; e < 12; ++e) { r[e] += w[k] * m[j * 12 + e]; }
                    }
                    float* o = out + size_t(i) * 12;
                    float n[3], t[3];
                    for (int row = 0; row < 3; ++row) {
                        o[row] = r[row * 4] * v.pos[0] + r[row * 4 + 1] * v.pos[1] + r[row * 4 + 2] * v.pos[2] + r[row * 4 + 3];
                        n[row] = r[row * 4] * v.normal[0] + r[row * 4 + 1] * v.normal[1] + r[row * 4 + 2] * v.normal[2];
                        t[row] = r[row * 4] * v.tangent[0] + r[row * 4 + 1] * v.tangent[1] + r[row * 4 + 2] * v.tangent[2];
                    }
                    const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), tl = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                    for (int e = 0; e < 3; ++e) {
                        o[3 + e] = nl > 0.0f ? n[e] / nl : v.normal[e];
                        o[8 + e] = tl > 0.0f ? t[e] / tl : v.tangent[e];
                    }
                    o[6] = v.uv[0];
                    o[7] = v.uv[1];
                    o[11] = v.tangent[3];
                }
            }

            PassGraph* node = nullptr;
            bool skipped = false;
            bool paletteFailed = false;
            bool rt = false;            // YR_SKIN_RT=1
            bool lit = false;           // YR_SKIN_LIT=1
            uint32_t frameNow = 0;
            float ySign = 1.0f;
            SourceVertex source[VERTS];
            uint16_t indices[INDICES];
            float pal[JOINTS * 12];
            Skinning skinning;
            uint32_t job = Skinning::NONE;
            Mesh sourceMesh;
            StorageBuffer outputView;
            ShaderModule fullVert, dumpFrag, meshVert, meshFrag;
            Pipeline dumpPipe, meshPipe;
            ShaderResourceSet dumpSet;
            // skin_rt
            AccelerationStructure blas, tlas;
            ShaderModule rtFrag;
            Pipeline rtPipe;
            ShaderResourceSet rtSet;
            ComputeGraph accelNode;
            // skin_lit
            LitPipeline litPipe;
            LitMaterial plainMaterial;
            UniquePtr<Material> skinMaterial;
            Texture joints;
            Scene3D<> scene;
            View3D view;
            Transform3D<> camT, stripT;
            RenderItem3D<> strip;
            PassGraph* litTarget = nullptr;
        };
    }

    GpuTestBlock* createSkinBlock() { return new SkinBlock; }
}
