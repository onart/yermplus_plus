// probesynth 블록(spec-09b RT3a): 프로브 GI 바탕의 합성 값 확인. 지금은 앞 조각인 gfx 검사입니다.
//   3D 텍스처(TextureType::TEXTURE_3D)  4×4×4 RGBA8 을 선형 샘플러로 z 넷에서 읽어 CPU 삼선형과 비교(허용 2)
//   RG16_FLOAT                          8×8 을 가장 가까운 샘플러로 읽어 RG 를 비교(허용 1)
//   큐브                                면마다 2×2, 가장 가까움(허용 0)
//   저장 3D(GfxFeature::STORAGE_TEXTURE_3D)  컴퓨트(probesynth_fill.comp)가 8×8×8 RGBA16F 에 쓴 값을 z 칸마다 texelFetch 로 읽어 비교(허용 1).
//                                       거짓인 백엔드(GLES·WebGL)는 저장 3D 만들기가 UNSUPPORTED·STORAGE_TEXTURE_TYPE 인지 보고 그 사각형을 건너뜀
//   한 세트에 2D·3D·큐브 텍스처 변수 셋 + 샘플러 변수 둘(yr_shader_format.h "바인딩 모델") — 위 넷이 모두 이 세트(와 같은 꼴의 둘째 세트)로 그림
//   실패 길: 2D 에 depth 2 → INVALID_ARGUMENT, 3D 압축 → UNSUPPORTED·FORMAT_SAMPLED(장치가 그 압축을 샘플링하면), 3D 저장 텍스처의
//   복사 받는 쪽은 만들어지고(z 조각 원본, spec-04r G10b) 밉 범위 밖은 INVALID_ARGUMENT
// 프로브 부분(ProbeGI·LitIndirectMode::PROBES·세트 1 프로브 판 — 컴퓨트·저장 3D 가 있는 백엔드): 256×128 HDR 에 정사영 카메라((0, 0, −5), +Z 를
//   봄)로 평면 넷을 세로 띠(64 px)로 그립니다. 띠 k 는 z = {0, 5, 15, 40}[k] 라 클립맵 계단 k 에 듭니다(첫 칸 0.5, 칸 32). 깊이·법선 선행
//   (depthNormalPrepass, RG16F + D32 sampledAfter) → 시험 컴퓨트(probesynth_probes.comp: 기록·안쪽 irradiance·클립맵에 정한 값) → ProbeGI(테두리)
//   → 주 패스(깊이 shareFrom + LOAD, 불투명만 EQUAL). 표면 프로브는 왼쪽 두 띠의 타일만 유효(위치 = 그 띠 평면 위 점, 법선 −Z)라
//   띠 0·1 은 표면 값(띠 경계는 깊이 가중으로 이웃 띠 프로브가 빠져 모자란 만큼 부피), 띠 2·3 은 부피(계단 값). 기대값은 probe_sample.glsl 의
//   식을 CPU 로 셈(팔면체 −Z = 모서리라 테두리 모서리 규칙을 탐)하고 블록 타깃의 (0, 120) 에 옮긴 것과 허용 2 로 비교합니다.
//   deferred 길(같은 장면): G 버퍼·조명 사슬(누적·기본색·법선·깊이 sampledAfter) → ProbeIndirectLighting(보통 패스) 결과를 (DX, PY) 에
//   옮겨 같은 기대값과 비교합니다. 장면 환경광을 0 이 아니게 두어 G 버퍼 쓰기가 넣은 반구 환경광을 빼는 셈도 봅니다(forward 는 프로브가 대신함).
//   못 하는 백엔드(GLES·WebGL)는 ProbeGI::create·LitPipeline::create(PROBES) 가 실패하는지만 봅니다.
// 사각형 밖은 지운 색이어야 합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_scene.h"
#include "ktx2_vert_yrsh.h"
#include "probesynth_mixed_frag_yrsh.h"
#include "probesynth_fill_comp_yrsh.h"
#include "probesynth_probes_comp_yrsh.h"
#include "probesynth_blit_frag_yrsh.h"

#include "../../src/core/yr_unique_ptr.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        const uint8_t CLEAR[4] = { 10, 20, 30, 255 };
        constexpr uint32_t VOL = 4;        // 3D 텍스처 한 변
        constexpr uint32_t FILL = 8;       // 저장 3D 한 변
        constexpr uint32_t FLAT = 8;       // RG16F 한 변
        constexpr uint32_t CUBE_SIZE = 2;  // 큐브 면 한 변
        constexpr uint32_t PW = 256, PH = 128, PX = 0, PY = 120, DX = 300;   // 프로브 부분 타깃 크기·블록 타깃 안 자리(forward PX, deferred DX)
        constexpr float BAND_Z[4] = { 0.0f, 5.0f, 15.0f, 40.0f };
        constexpr uint32_t TILE = 16, DIRS = 8;
        constexpr float PI_F = 3.14159265358979f;

        /// 그릴 사각형 하나.
        struct Place {
            int kind;           // 셰이더 push.x
            float select;       // push.y(z 좌표·면·z 칸)
            uint32_t x, y, w, h;
            int tol;            // 성분 차 상한
        };

        const Place PLACES[] = {
            { 0, 0.125f, 8, 8, 32, 32, 2 }, { 0, 0.375f, 48, 8, 32, 32, 2 }, { 0, 0.6f, 88, 8, 32, 32, 2 }, { 0, 0.875f, 128, 8, 32, 32, 2 },
            { 1, 0.0f, 176, 8, 32, 32, 1 },
            { 2, 0, 8, 56, 16, 16, 0 }, { 2, 1, 32, 56, 16, 16, 0 }, { 2, 2, 56, 56, 16, 16, 0 },
            { 2, 3, 80, 56, 16, 16, 0 }, { 2, 4, 104, 56, 16, 16, 0 }, { 2, 5, 128, 56, 16, 16, 0 },
            { 3, 0, 8, 88, 16, 16, 1 }, { 3, 1, 32, 88, 16, 16, 1 }, { 3, 2, 56, 88, 16, 16, 1 }, { 3, 3, 80, 88, 16, 16, 1 },
            { 3, 4, 104, 88, 16, 16, 1 }, { 3, 5, 128, 88, 16, 16, 1 }, { 3, 6, 152, 88, 16, 16, 1 }, { 3, 7, 176, 88, 16, 16, 1 },
        };
        constexpr uint32_t PLACE_COUNT = uint32_t(sizeof(PLACES) / sizeof(PLACES[0]));

        /// float → half(짝수 쪽 반올림 없이 — 시험 값은 반정밀도로 정확한 것만 씀).
        uint16_t toHalf(float f) {
            uint32_t u;
            std::memcpy(&u, &f, 4);
            const uint32_t sign = (u >> 16) & 0x8000u;
            const int32_t e = int32_t((u >> 23) & 0xFFu) - 127 + 15;
            if (f == 0.0f) { return uint16_t(sign); }
            return uint16_t(sign | (uint32_t(e) << 10) | ((u & 0x7FFFFFu) >> 13));
        }

        uint8_t volumeValue(uint32_t x, uint32_t y, uint32_t z, int c) {
            const uint32_t v[4] = { x * 60 + 10, y * 60 + 20, z * 60 + 30, 255 };
            return uint8_t(v[c]);
        }

        class ProbeSynthBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
            /// 프로브 채우기 노드의 기록 콜백(블록의 ComputeRecorder 는 저장 3D 채우기가 씀).
            struct ProbeFill final : ComputeRecorder {
                ProbeSynthBlock* block = nullptr;
                void record(ComputePass& pass) override { block->recordProbes(pass); }
            };
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 4; ++i) { o.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                return o;
            }

            ~ProbeSynthBlock() override {
                if (node) { node->setRecorder(nullptr); }
                if (preNode) { view.removeTarget(preNode.get()); }
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                deferredLight.clearTarget();
                indirect.clearTarget();
                if (mainNode) { view.removeTarget(mainNode.get()); }
                view.setProbeGI(nullptr);
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                W = pass.width();
                H = pass.height();
                if (W < DX + PW || H < 250) { YR_LOG("[probesynth] size must be at least 556x250\n"); return false; }
                if (!checkFailurePaths() || !makeTextures() || !makePipelines(pass) || !makeQuads(pass)) { return false; }
                if (storage3D) {
                    fillNode.setRecorder(this);
                    target.setPredecessor(0, &fillNode);
                }
                if (!setupProbes(target)) { return false; }
                target.setRecorder(this);
                return true;
            }

            void recordProbes(ComputePass& pass) {
                const uint32_t cols = probe.tileColumns(), rows = probe.tileRows(), cell = DIRS + 2;
                uint32_t push[8] = { cols, rows, DIRS, 0, probe.getOptions().clipmapCells, probe.getOptions().clipmapLevels, 0, 0 };
                pass.bindPipeline(probesPipe);
                for (uint32_t s = 0; s < 3; ++s) { pass.bindSet(s, probesSets[s]); }   // 0 은 원본 기록 + 클립맵 0(아래에서 텍스처마다 바꿈)
                pass.push(push, sizeof(push));
                pass.dispatch(2, (cols * rows + 15) / 16);
                push[3] = 1;
                pass.push(push, sizeof(push));
                pass.dispatch((cols * cell + 7) / 8, (rows * cell + 7) / 8);
                push[3] = 2;
                const uint32_t cells = push[4];
                for (uint32_t t = 0; t < push[5] * 3; ++t) {   // 계단·채널마다(set 3 = 그 텍스처 — D3D11 UAV 8, WebGPU 저장 배열 없음)
                    push[6] = t / 3;
                    push[7] = t % 3;
                    pass.bindSet(0, probesSets[t == 0 ? 0 : 2 + t]);
                    pass.push(push, sizeof(push));
                    pass.dispatch((cells + 7) / 8, (cells + 7) / 8, cells);
                }
            }

            void record(ComputePass& pass) override {
                pass.bindPipeline(fillPipe);
                pass.bindSet(0, fillSet);
                pass.dispatch(FILL / 4, FILL / 4, FILL / 4);
            }

            void record(RenderPass& pass) override {
                pass.bindPipeline(pipe);
                for (uint32_t i = 0; i < PLACE_COUNT; ++i) {
                    const Place& p = PLACES[i];
                    if (p.kind == 3 && !storage3D) { continue; }
                    pass.bindSet(0, p.kind == 3 ? fillReadSet : set);
                    const float select[4] = { float(p.kind), p.select, float(FILL), 0 };
                    pass.push(select, sizeof(select));
                    pass.draw(&quads[i]);
                }
                if (probesOn) {
                    pass.bindPipeline(blitPipe);
                    pass.bindSet(0, blitSet);
                    pass.draw(&blitQuad);
                    if (deferredOn) {
                        pass.bindSet(0, deferredBlitSet);
                        pass.draw(&deferredQuad);
                    }
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[probesynth] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* img = static_cast<const uint8_t*>(r.data);
                Array<uint8_t> covered(size_t(W) * H, 0);
                bool ok = true;
                for (const Place& p : PLACES) {
                    if (p.kind == 3 && !storage3D) { continue; }
                    int worst = 0;
                    uint32_t wx = 0, wy = 0;
                    for (uint32_t y = 0; y < p.h; ++y) {
                        for (uint32_t x = 0; x < p.w; ++x) {
                            covered[size_t(p.y + y) * W + p.x + x] = 1;
                            const float u = (float(x) + 0.5f) / float(p.w), v = (float(y) + 0.5f) / float(p.h);
                            int want[4];
                            expected(p, u, v, want);
                            const uint8_t* got = img + (size_t(p.y + y) * W + p.x + x) * 4;
                            for (int c = 0; c < 4; ++c) {
                                const int d = std::abs(int(got[c]) - want[c]);
                                if (d > worst) { worst = d; wx = x; wy = y; }
                            }
                        }
                    }
                    const bool good = worst <= p.tol;
                    YR_LOG("[probesynth] kind %d select %.3f at (%u,%u): max %d at (%u,%u)%s\n", p.kind, double(p.select), p.x, p.y, worst, wx, wy,
                           good ? "" : "  <-- over");
                    ok = ok && good;
                }
                for (uint32_t region = 0; region < (deferredOn ? 2u : 1u) && probesOn; ++region) {   // 0 forward, 1 deferred
                    const uint32_t ox = region == 0 ? PX : DX;
                    int worst = 0;
                    uint32_t wx = 0, wy = 0, over = 0;
                    for (uint32_t y = 0; y < PH; ++y) {
                        for (uint32_t x = 0; x < PW; ++x) {
                            covered[size_t(PY + y) * W + ox + x] = 1;
                            float e[3];
                            probeExpected(x, y, e);
                            const uint8_t* got = img + (size_t(PY + y) * W + ox + x) * 4;
                            for (int c = 0; c < 3; ++c) {
                                const int want = int(std::lround(255.0f * yr::min(yr::max(e[c], 0.0f), 1.0f)));
                                const int d = std::abs(int(got[c]) - want);
                                if (d > 2) { ++over; }
                                if (d > worst) { worst = d; wx = x; wy = y; }
                            }
                        }
                    }
                    YR_LOG("[probesynth] probes %s %ux%u: max %d at (%u,%u), over 2: %u%s\n", region == 0 ? "forward" : "deferred", PW, PH, worst, wx, wy,
                           over, over ? "  <-- over" : "");
                    ok = ok && over == 0;
                }
                if (!probesOn) {
                    YR_LOG("[probesynth] probes skipped on this backend (%s)\n", probesSkipOk ? "expected failure" : "WRONG");
                    ok = ok && probesSkipOk;
                }
                uint32_t stray = 0;
                for (uint32_t i = 0; i < W * H; ++i) {
                    if (!covered[i] && std::memcmp(img + size_t(i) * 4, CLEAR, 4) != 0) { ++stray; }
                }
                YR_LOG("[probesynth] frame %u: outside pixels not clear %u, storage 3D %s, failure paths %s\n", frame, stray,
                       storage3D ? "drawn" : "skipped (unsupported)", failuresOk ? "ok" : "WRONG");
                return ok && stray == 0 && failuresOk;
            }

        private:
            struct Vtx { float clip[4]; float uv[2]; };
            struct LitVtx { float pos[3]; float normal[3]; float uv[2]; float tangent[4]; };
            struct Record { float positionValid[4]; float normal[4]; };

            /// 프로브 부분 타일 tx 의 띠(가운데 픽셀이 든 64 px 띠).
            static uint32_t tileBand(uint32_t tx) { return (tx * TILE + TILE / 2) / 64; }

            /// 프로브 부분 픽셀 (x, y) 의 기대 출력(= E / π, probe_sample.glsl 의 식).
            void probeExpected(uint32_t x, uint32_t y, float* out) const {
                const uint32_t band = x / 64;
                const uint32_t cols = PW / TILE, rows = PH / TILE;
                const float tx = (float(x) + 0.5f) / float(TILE) - 0.5f, ty = (float(y) + 0.5f) / float(TILE) - 0.5f;
                const float bx = std::floor(tx), by = std::floor(ty);
                const float fx = tx - bx, fy = ty - by;
                float sum[3] = { 0, 0, 0 }, weight = 0;
                for (int k = 0; k < 4; ++k) {
                    const int cx = int(bx) + (k & 1), cy = int(by) + (k >> 1);
                    if (cx < 0 || cy < 0 || cx >= int(cols) || cy >= int(rows)) { continue; }
                    if (tileBand(uint32_t(cx)) > 1) { continue; }                 // 무효 기록
                    if (tileBand(uint32_t(cx)) != band) { continue; }             // 다른 평면: 깊이 가중 0
                    const float w = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                    if (w <= 0) { continue; }
                    const uint32_t i = uint32_t(cy) * cols + uint32_t(cx);
                    // 법선 −Z 는 팔면체 모서리: 안쪽 네 모서리 텍셀의 평균(테두리 모서리·변 규칙)
                    const float e[3] = { 0.1f + 0.15f * float(i % 5), 0.5f, 0.5f };
                    for (int c = 0; c < 3; ++c) { sum[c] += w * e[c]; }
                    weight += w;
                }
                const float level = float(band);
                const float vol[3] = { 0.1f + 0.2f * level + 0.05f, 0.55f, 0.25f };
                const float t = 0.5f;
                for (int c = 0; c < 3; ++c) {
                    out[c] = weight > 0 && weight >= t ? sum[c] / weight : (sum[c] + (t - weight) * vol[c]) / t;
                }
            }

            bool setupProbes(PassGraph& target) {
                ProbeGIOptions po;   // 기본: 방향 8, 칸 32, 계단 4, 첫 칸 0.5
                const bool made = probe.create(po);
                const bool litMade = made && lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::PROBES);
                if (!made || !litMade || !Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) {
                    const bool canProbes = Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D);
                    YR_LOG("[probesynth] probes: ProbeGI::create %d LitPipeline PROBES %d (result %u reason %u), backend can %d\n", int(made), int(litMade),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()), int(canProbes));
                    probesSkipOk = !canProbes && !made;
                    if (!Graphics::supports(GfxFeature::COMPUTE)) { GpuTest::skipped("COMPUTE"); }
                    if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }
                    return true;
                }
                // 패스: 깊이·법선 선행(RG16F + D32 sampledAfter·STORE) → 주(RGBA16F, 깊이 공유 + LOAD)
                RenderPassCreationOptions pre;
                pre.width = PW;
                pre.height = PH;
                pre.color[0].format = TextureFormat::RG16_FLOAT;
                pre.color[0].sampledAfter = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass prePass = Graphics::createRenderPass(pre);
                if (!prePass) { YR_LOG("[probesynth] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                RenderPassCreationOptions mo;
                mo.width = PW;
                mo.height = PH;
                mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                mo.color[0].sampledAfter = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prePass;
                RenderPass mainPass = Graphics::createRenderPass(mo);
                if (!mainPass) { YR_LOG("[probesynth] main pass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                preNode = makeUnique<PassGraph>(prePass);
                mainNode = makeUnique<PassGraph>(mainPass);

                // 씬: 띠 넷(평면, 법선 −Z), 정사영 카메라
                mat.create(lit, LitMode::SOLID);
                mat.setBaseColor(vec4(1, 1, 1, 1));
                mat.setDoubleSided(true);
                for (uint32_t k = 0; k < 4; ++k) {
                    const float x0 = -6.0f + 3.0f * float(k), x1 = x0 + 3.0f, z = BAND_Z[k];
                    const LitVtx v[4] = {
                        { { x0, -3.0f, z }, { 0, 0, -1 }, { 0, 0 }, { 0, 0, 0, 0 } }, { { x1, -3.0f, z }, { 0, 0, -1 }, { 1, 0 }, { 0, 0, 0, 0 } },
                        { { x0, 3.0f, z }, { 0, 0, -1 }, { 0, 1 }, { 0, 0, 0, 0 } }, { { x1, 3.0f, z }, { 0, 0, -1 }, { 1, 1 }, { 0, 0, 0, 0 } },
                    };
                    const uint16_t idx[6] = { 0, 2, 1, 1, 2, 3 };
                    MeshCreationOptions mc;
                    mc.vertices = v; mc.vertexCount = 4; mc.vertexStride = sizeof(LitVtx);
                    mc.indices = idx; mc.indexCount = 6; mc.indexSize = 2;
                    planeMesh[k] = Graphics::createMesh(mc);
                    if (!planeMesh[k]) { YR_LOG("[probesynth] plane mesh\n"); return false; }
                    planes[k].setLocalAABB(AABB3D(vec4(x0, -3.0f, z - 0.01f, 0), vec4(x1, 3.0f, z + 0.01f, 0)));
                    planes[k].setMaterial(&mat);
                    SceneGeometry g; g.mesh = planeMesh[k]; g.count = 6;
                    planes[k].setGeometry(g);
                    planes[k].source.attachTo(&planeT);
                    scene.add(&planes[k]);
                }
                cam.setLocalPosition(vec3(0, 0, -5.0f));
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setOrthographic(6.0f, 0.1f, 100.0f);
                view.setProbeGI(&probe);
                ProbeGIInput in;
                in.depth = prePass.depthTarget();
                in.normal = prePass.colorTarget(0);
                in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                if (!probe.setInput(in) || probe.tileColumns() != PW / TILE || probe.tileRows() != PH / TILE || !probe.probeRecords()) {
                    YR_LOG("[probesynth] ProbeGI::setInput (cols %u rows %u)\n", probe.tileColumns(), probe.tileRows());
                    return false;
                }
                const ScenePass preKind = lit.depthNormalPrepass(), mainKind = lit.opaque();
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(mainNode.get(), 0, &mainKind, 1)) {
                    YR_LOG("[probesynth] view addTarget\n");
                    return false;
                }

                // 시험 컴퓨트: 기록 원본(CPU) → ProbeGI 기록, 안쪽 irradiance, 클립맵
                const uint32_t cols = PW / TILE, rows = PH / TILE;
                Array<Record> recs(size_t(cols) * rows);
                for (uint32_t ty = 0; ty < rows; ++ty) for (uint32_t tx = 0; tx < cols; ++tx) {
                    Record& r = recs[size_t(ty) * cols + tx];
                    const uint32_t band = tileBand(tx);
                    r = { { 0.0f, 0.0f, BAND_Z[band], band <= 1 ? 1.0f : -1.0f }, { 0, 0, -1, 0 } };
                }
                StorageBufferCreationOptions so;
                so.size = uint32_t(recs.size() * sizeof(Record));
                so.initialData = recs.data();
                sourceRecords = Graphics::createStorageBuffer(so);
                ShaderModuleCreationOptions cm{ probesynth_probes_comp_yrsh, probesynth_probes_comp_yrsh_size };
                probesShader = Graphics::createShaderModule(cm);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &probesShader;
                probesPipe = probesShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                if (!sourceRecords || !probesPipe) { YR_LOG("[probesynth] probe fill (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                for (uint32_t s = 0; s < 14; ++s) {   // 세트 0(원본 + 클립맵 0) · 1 기록 · 2 안쪽 · 3~13 세트 0 판(원본 + 클립맵 1..11)
                    ShaderResourceSetCreationOptions ro;
                    ro.shader = &probesShader;
                    ro.set = s == 1 || s == 2 ? s : 0;
                    const StorageBuffer* src[1] = { &sourceRecords };
                    const StorageBuffer* dst[1] = { &probe.probeRecords() };
                    const Texture* interior[1] = { &probe.surfaceIrradiance() };
                    const Texture* clip[1] = { s == 0 ? &probe.clipmapSH(0) : s >= 3 ? &probe.clipmapSH(s - 2) : nullptr };
                    if (s == 0 || s >= 3) { ro.storageBuffers = src; ro.storageBufferCount = 1; ro.storageTextures = clip; ro.storageTextureCount = 1; }
                    if (s == 1) { ro.storageBuffers = dst; ro.storageBufferCount = 1; }
                    if (s == 2) { ro.storageTextures = interior; ro.storageTextureCount = 1; }
                    probesSets[s] = Graphics::createShaderResourceSet(ro);
                    if (!probesSets[s]) { YR_LOG("[probesynth] probe fill set %u (result %u reason %u)\n", s, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                probeFill.block = this;
                probesFillNode.setRecorder(&probeFill);

                // 옮기기: 주 패스 HDR → 블록 타깃 (PX, PY)
                ShaderModuleCreationOptions bo{ probesynth_blit_frag_yrsh, probesynth_blit_frag_yrsh_size };
                blitFrag = Graphics::createShaderModule(bo);
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                PipelineCreationOptions bp;
                bp.vertexAttributes = va; bp.vertexAttributeCount = 2; bp.vertexStride = sizeof(Vtx);
                bp.vertexShader = &vert; bp.fragmentShader = &blitFrag;
                bp.cullMode = Culling::NONE;
                bp.targets = target.getPass().targetLayout();
                blitPipe = blitFrag ? Graphics::createPipeline(bp) : Pipeline();
                const Texture hdrTex = mainPass.colorTarget(0);
                const Texture* bt[1] = { &hdrTex };
                const Sampler* bs[1] = { &nearest };
                ShaderResourceSetCreationOptions br;
                br.shader = &blitFrag;
                br.set = 0;
                br.textures = bt; br.textureCount = 1;
                br.samplers = bs; br.samplerCount = 1;
                blitSet = blitPipe ? Graphics::createShaderResourceSet(br) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[probesynth] blit (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                {
                    const ClipConvention conv = target.getPass().clipConvention();
                    const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                    Vtx q[4];
                    for (int v = 0; v < 4; ++v) {
                        const float u = (v & 1) ? 1.0f : 0.0f, t = (v & 2) ? 1.0f : 0.0f;
                        const float px = float(PX) + u * float(PW), py = float(PY) + t * float(PH);
                        const float yc = 1.0f - 2.0f * py / float(H);
                        q[v] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, 0.5f, 1.0f }, { u, t } };
                    }
                    const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mc;
                    mc.vertices = q; mc.vertexCount = 4; mc.vertexStride = sizeof(Vtx);
                    mc.indices = idx; mc.indexCount = 6; mc.indexSize = 2;
                    blitQuad = Graphics::createMesh(mc);
                    if (!blitQuad) { YR_LOG("[probesynth] blit mesh\n"); return false; }
                }

                // deferred 길: G 버퍼·조명 사슬 → ProbeIndirectLighting(보통 패스). WebGPU 는 깊이를 보통 텍스처로 못 읽어 아직 없음(yr_lit.h)
                deferredOn = std::strcmp(backendName(), "webgpu") != 0;
                if (!deferredOn) {
                    YR_LOG("[probesynth] deferred probes skipped on webgpu (depth as a plain texture)\n");
                    GpuTest::notImplemented("webgpu_depth_texture");   // 깊이를 보통 텍스처로 읽는 길이 WebGPU 에 아직 없음(yr_lit.h)
                }
                if (deferredOn) {
                scene.setAmbient(vec3(0.3f, 0.2f, 0.1f), vec3(0.1f, 0.2f, 0.3f));
                RenderPassChainCreationOptions co;
                co.width = PW;
                co.height = PH;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                co.color[0].sampledAfter = true;
                co.color[1].format = TextureFormat::RGBA8_SRGB;
                co.color[1].sampledAfter = true;
                co.color[2].format = TextureFormat::RGBA8_UNORM;
                co.color[2].sampledAfter = true;
                co.color[3].format = TextureFormat::RGBA8_UNORM;
                co.color[3].store = StoreOp::DISCARD;
                co.depth.format = TextureFormat::D32_FLOAT;
                co.depth.sampledAfter = true;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0xFu;
                co.subpasses[0].depth = SubpassDepth::READ_WRITE;
                co.subpasses[1].colorMask = 0x1u;
                co.subpasses[1].inputMask = 0xEu;
                co.subpasses[1].depth = SubpassDepth::INPUT;
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[probesynth] deferred chain (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gbufferNode = makeUnique<SubpassGraph>(chain, 0);
                lightingNode = makeUnique<SubpassGraph>(chain, 1);
                const ScenePass gk = lit.gbuffer();
                if (!view.addTarget(gbufferNode.get(), 0, &gk, 1) || !deferredLight.create(lit)) { YR_LOG("[probesynth] deferred G buffer\n"); return false; }
                deferredLight.setView(&view, 0);
                if (!deferredLight.setTarget(lightingNode.get(), 0)) { return false; }
                lightingNode->setPredecessor(1, gbufferNode.get());
                RenderPassCreationOptions ao;
                ao.width = PW;
                ao.height = PH;
                ao.color[0].format = TextureFormat::RGBA16_FLOAT;
                ao.color[0].sampledAfter = true;
                RenderPass addPass = Graphics::createRenderPass(ao);
                if (!addPass || !indirect.create(lit)
                    || !indirect.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget())) {
                    YR_LOG("[probesynth] ProbeIndirectLighting (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                addNode = makeUnique<PassGraph>(addPass);
                indirect.setView(&view, 0);
                if (!indirect.setTarget(addNode.get(), 0)) { return false; }
                addNode->setPredecessor(1, &probe);
                addNode->setPredecessor(2, lightingNode.get());
                {
                    const Texture addTex = addPass.colorTarget(0);
                    const Texture* bt[1] = { &addTex };
                    const Sampler* bs[1] = { &nearest };
                    ShaderResourceSetCreationOptions br;
                    br.shader = &blitFrag;
                    br.set = 0;
                    br.textures = bt; br.textureCount = 1;
                    br.samplers = bs; br.samplerCount = 1;
                    deferredBlitSet = Graphics::createShaderResourceSet(br);
                    const ClipConvention conv = target.getPass().clipConvention();
                    const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                    Vtx q[4];
                    for (int v = 0; v < 4; ++v) {
                        const float u = (v & 1) ? 1.0f : 0.0f, t = (v & 2) ? 1.0f : 0.0f;
                        const float px = float(DX) + u * float(PW), py = float(PY) + t * float(PH);
                        const float yc = 1.0f - 2.0f * py / float(H);
                        q[v] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, 0.5f, 1.0f }, { u, t } };
                    }
                    const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mc;
                    mc.vertices = q; mc.vertexCount = 4; mc.vertexStride = sizeof(Vtx);
                    mc.indices = idx; mc.indexCount = 6; mc.indexSize = 2;
                    deferredQuad = Graphics::createMesh(mc);
                    if (!deferredBlitSet || !deferredQuad) { YR_LOG("[probesynth] deferred blit\n"); return false; }
                }
                target.setPredecessor(2, addNode.get());
                }

                // 그래프: 선행 → 채우기 → ProbeGI(테두리) → 주 → 블록 타깃
                probesFillNode.setPredecessor(0, preNode.get());
                probe.setPredecessor(0, &probesFillNode);
                mainNode->setPredecessor(1, &probe);   // 키 0 은 보기(addTarget)
                target.setPredecessor(1, mainNode.get());
                probesOn = true;
                return true;
            }

            /// 사각형 p 의 (u, v) 픽셀 중심에서 기대하는 RGBA8.
            void expected(const Place& p, float u, float v, int* out) const {
                if (p.kind == 0) {   // 삼선형(가장자리 고정)
                    const float c[3] = { u * VOL - 0.5f, v * VOL - 0.5f, p.select * VOL - 0.5f };
                    int i0[3], i1[3];
                    float f[3];
                    for (int a = 0; a < 3; ++a) {
                        const float fl = std::floor(c[a]);
                        f[a] = c[a] - fl;
                        i0[a] = yr::clamp(int(fl), 0, int(VOL) - 1);
                        i1[a] = yr::clamp(int(fl) + 1, 0, int(VOL) - 1);
                    }
                    for (int ch = 0; ch < 4; ++ch) {
                        float sum = 0;
                        for (int k = 0; k < 8; ++k) {
                            const int x = (k & 1) ? i1[0] : i0[0], y = (k & 2) ? i1[1] : i0[1], z = (k & 4) ? i1[2] : i0[2];
                            const float w = ((k & 1) ? f[0] : 1 - f[0]) * ((k & 2) ? f[1] : 1 - f[1]) * ((k & 4) ? f[2] : 1 - f[2]);
                            sum += w * float(volumeValue(uint32_t(x), uint32_t(y), uint32_t(z), ch));
                        }
                        out[ch] = int(std::lround(sum));
                    }
                }
                else if (p.kind == 1) {
                    const uint32_t x = yr::min(uint32_t(u * FLAT), FLAT - 1), y = yr::min(uint32_t(v * FLAT), FLAT - 1);
                    out[0] = int(std::lround(255.0 * x / FLAT));
                    out[1] = int(std::lround(255.0 * y / FLAT));
                    out[2] = 0;
                    out[3] = 255;
                }
                else if (p.kind == 2) {
                    const uint32_t face = uint32_t(p.select + 0.5f);
                    const uint32_t x = yr::min(uint32_t(u * CUBE_SIZE), CUBE_SIZE - 1), y = yr::min(uint32_t(v * CUBE_SIZE), CUBE_SIZE - 1);
                    const uint8_t* t = cubeData.data() + ((size_t(face) * CUBE_SIZE + y) * CUBE_SIZE + x) * 4;
                    for (int c = 0; c < 4; ++c) { out[c] = t[c]; }
                }
                else {
                    const uint32_t x = yr::min(uint32_t(u * FILL), FILL - 1), y = yr::min(uint32_t(v * FILL), FILL - 1);
                    const uint32_t z = uint32_t(p.select + 0.5f);
                    const float val[4] = { float(x) / 8, float(y) / 8, float(z) / 8, float(x + y + z) / 8 };
                    for (int c = 0; c < 4; ++c) { out[c] = int(std::lround(255.0 * yr::min(val[c], 1.0f))); }
                }
            }

            bool checkFailurePaths() {
                failuresOk = true;
                const uint8_t texel[4] = { 1, 2, 3, 4 };
                TextureCreationOptions o;
                o.width = o.height = 1;
                o.depth = 2;   // 2D 에 깊이
                o.data = texel;
                Texture t = Graphics::createTexture(o);
                const bool bad2d = !t && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                YR_LOG("[probesynth] 2D with depth 2: %s result %u\n", t ? "made" : "empty", unsigned(Graphics::lastResult()));
                failuresOk = failuresOk && bad2d;
                if (Graphics::supportsFormat(TextureFormat::BC7_UNORM, FormatUsage::SAMPLED)) {
                    Array<uint8_t> blocks(16 * 2, 0);
                    TextureCreationOptions c;
                    c.type = TextureType::TEXTURE_3D;
                    c.format = TextureFormat::BC7_UNORM;
                    c.width = c.height = 4;
                    c.depth = 2;
                    c.data = blocks.data();
                    Texture ct = Graphics::createTexture(c);
                    const bool good = !ct && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::FORMAT_SAMPLED;
                    YR_LOG("[probesynth] compressed 3D: %s result %u reason %u\n", ct ? "made" : "empty", unsigned(Graphics::lastResult()),
                           unsigned(Graphics::lastReason()));
                    failuresOk = failuresOk && good;
                }
                storage3D = Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D);
                if (!storage3D) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }   // 3D 저장 텍스처 사각형을 그리지 않음
                YR_LOG("[probesynth] STORAGE_TEXTURE_3D %d, RG16_FLOAT sampled %d color target %d\n", int(storage3D),
                       int(Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::SAMPLED)),
                       int(Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)));
                return true;
            }

            bool makeTextures() {
                Array<uint8_t> vol(size_t(VOL) * VOL * VOL * 4);
                for (uint32_t z = 0; z < VOL; ++z) for (uint32_t y = 0; y < VOL; ++y) for (uint32_t x = 0; x < VOL; ++x) {
                    for (int c = 0; c < 4; ++c) { vol[((size_t(z) * VOL + y) * VOL + x) * 4 + c] = volumeValue(x, y, z, c); }
                }
                TextureCreationOptions vo;
                vo.type = TextureType::TEXTURE_3D;
                vo.width = vo.height = VOL;
                vo.depth = VOL;
                vo.data = vol.data();
                volume = Graphics::createTexture(vo);
                if (!volume) { YR_LOG("[probesynth] 3D texture (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                Array<uint16_t> flat(size_t(FLAT) * FLAT * 2);
                for (uint32_t y = 0; y < FLAT; ++y) for (uint32_t x = 0; x < FLAT; ++x) {
                    flat[(size_t(y) * FLAT + x) * 2] = toHalf(float(x) / FLAT);
                    flat[(size_t(y) * FLAT + x) * 2 + 1] = toHalf(float(y) / FLAT);
                }
                TextureCreationOptions fo;
                fo.format = TextureFormat::RG16_FLOAT;
                fo.width = fo.height = FLAT;
                fo.data = flat.data();
                flat2d = Graphics::createTexture(fo);
                if (!flat2d) { YR_LOG("[probesynth] RG16F texture (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                cubeData.resize(size_t(6) * CUBE_SIZE * CUBE_SIZE * 4);
                for (uint32_t f = 0; f < 6; ++f) for (uint32_t i = 0; i < CUBE_SIZE * CUBE_SIZE; ++i) {
                    uint8_t* t = cubeData.data() + (size_t(f) * CUBE_SIZE * CUBE_SIZE + i) * 4;
                    t[0] = uint8_t(40 * f + 15);
                    t[1] = uint8_t(60 * i + 5);
                    t[2] = uint8_t(200 - 30 * f);
                    t[3] = 255;
                }
                TextureCreationOptions co;
                co.type = TextureType::CUBE;
                co.width = co.height = CUBE_SIZE;
                co.data = cubeData.data();
                cube = Graphics::createTexture(co);
                if (!cube) { YR_LOG("[probesynth] cube texture (result %u)\n", unsigned(Graphics::lastResult())); return false; }

                TextureCreationOptions so;
                so.type = TextureType::TEXTURE_3D;
                so.format = TextureFormat::RGBA16_FLOAT;
                so.width = so.height = FILL;
                so.depth = FILL;
                so.storage = true;
                filled = Graphics::createTexture(so);
                if (!storage3D) {
                    const bool good = !filled && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::STORAGE_TEXTURE_TYPE;
                    YR_LOG("[probesynth] storage 3D on a backend without it: %s result %u reason %u\n", filled ? "made" : "empty",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    failuresOk = failuresOk && good;
                    return true;
                }
                if (!filled) { YR_LOG("[probesynth] storage 3D texture (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                // 3D 저장 텍스처는 z 조각 하나씩 복사 원본(spec-04r G10b) — 받는 쪽은 만들어지고, 밉 범위 밖은 INVALID_ARGUMENT
                CopyTarget ct = Graphics::createCopyTarget(filled, CopyTargetKind::BUFFER);
                CopyTarget far = Graphics::createCopyTarget(filled, CopyTargetKind::BUFFER, 0, 0, 1);
                const bool good = ct && !far && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                YR_LOG("[probesynth] copy target from a 3D texture: %s, mip 1 of 1: %s result %u\n", ct ? "made" : "empty", far ? "made" : "empty",
                       unsigned(Graphics::lastResult()));
                failuresOk = failuresOk && good;
                return true;
            }

            bool makePipelines(const RenderPass& pass) {
                ShaderModuleCreationOptions vo{ ktx2_vert_yrsh, ktx2_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ probesynth_mixed_frag_yrsh, probesynth_mixed_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                frag = Graphics::createShaderModule(fo);
                if (!vert || !frag) { YR_LOG("[probesynth] shaders (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                SamplerCreationOptions lo;
                linear = Graphics::createSampler(lo);
                SamplerCreationOptions no;
                no.magFilter = no.minFilter = no.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(no);
                if (!linear || !nearest) { YR_LOG("[probesynth] samplers\n"); return false; }
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                p.vertexShader = &vert; p.fragmentShader = &frag;
                p.cullMode = Culling::NONE;
                p.targets = pass.targetLayout();
                pipe = Graphics::createPipeline(p);
                if (!pipe) { YR_LOG("[probesynth] pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                for (int k = 0; k < (storage3D ? 2 : 1); ++k) {
                    const Texture* t[3] = { &flat2d, k == 0 ? &volume : &filled, &cube };
                    const Sampler* s[2] = { &linear, &nearest };
                    ShaderResourceSetCreationOptions ro;
                    ro.shader = &frag;
                    ro.set = 0;
                    ro.textures = t; ro.textureCount = 3;
                    ro.samplers = s; ro.samplerCount = 2;
                    (k == 0 ? set : fillReadSet) = Graphics::createShaderResourceSet(ro);
                    if (!(k == 0 ? set : fillReadSet)) {
                        YR_LOG("[probesynth] mixed set %d (result %u reason %u)\n", k, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                }
                if (!storage3D) { return true; }
                ShaderModuleCreationOptions co{ probesynth_fill_comp_yrsh, probesynth_fill_comp_yrsh_size };
                fillShader = Graphics::createShaderModule(co);
                if (!fillShader) { YR_LOG("[probesynth] fill shader (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                ComputePipelineCreationOptions cp;
                cp.computeShader = &fillShader;
                fillPipe = Graphics::createComputePipeline(cp);
                if (!fillPipe) { YR_LOG("[probesynth] fill pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const Texture* st[1] = { &filled };
                ShaderResourceSetCreationOptions fs;
                fs.shader = &fillShader;
                fs.set = 0;
                fs.storageTextures = st; fs.storageTextureCount = 1;
                fillSet = Graphics::createShaderResourceSet(fs);
                if (!fillSet) { YR_LOG("[probesynth] fill set (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                return true;
            }

            bool makeQuads(const RenderPass& pass) {
                const ClipConvention conv = pass.clipConvention();
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                for (uint32_t i = 0; i < PLACE_COUNT; ++i) {
                    const Place& p = PLACES[i];
                    Vtx q[4];
                    for (int v = 0; v < 4; ++v) {
                        const float u = (v & 1) ? 1.0f : 0.0f, t = (v & 2) ? 1.0f : 0.0f;
                        const float px = float(p.x) + u * float(p.w), py = float(p.y) + t * float(p.h);
                        const float yc = 1.0f - 2.0f * py / float(H);
                        q[v] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, 0.5f, 1.0f }, { u, t } };
                    }
                    const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mo;
                    mo.vertices = q; mo.vertexCount = 4; mo.vertexStride = sizeof(Vtx);
                    mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                    quads[i] = Graphics::createMesh(mo);
                    if (!quads[i]) { YR_LOG("[probesynth] mesh %u\n", i); return false; }
                }
                return true;
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            bool storage3D = false;
            bool failuresOk = true;
            Array<uint8_t> cubeData;
            Texture volume, flat2d, cube, filled;
            ShaderModule vert, frag, fillShader;
            Sampler linear, nearest;
            Pipeline pipe;
            ComputePipeline fillPipe;
            ShaderResourceSet set, fillReadSet, fillSet;
            ComputeGraph fillNode;
            Mesh quads[PLACE_COUNT];
            // 프로브 부분
            bool probesOn = false, probesSkipOk = false, deferredOn = false;
            Scene3D<> scene;
            View3D view;
            Transform3D<> cam, planeT;
            RenderItem3D<> planes[4];
            Mesh planeMesh[4];
            LitPipeline lit;
            LitMaterial mat;
            ProbeGI probe;
            UniquePtr<PassGraph> preNode, mainNode;
            ComputeGraph probesFillNode;
            ProbeFill probeFill;
            StorageBuffer sourceRecords;
            ShaderModule probesShader, blitFrag;
            ComputePipeline probesPipe;
            ShaderResourceSet probesSets[14], blitSet;
            Pipeline blitPipe;
            Mesh blitQuad;
            // deferred 길
            RenderPassChain chain;
            UniquePtr<SubpassGraph> gbufferNode, lightingNode;
            UniquePtr<PassGraph> addNode;
            DeferredLighting deferredLight;
            ProbeIndirectLighting indirect;
            ShaderResourceSet deferredBlitSet;
            Mesh deferredQuad;
        };
    }

    GpuTestBlock* createProbeSynthBlock() { return new ProbeSynthBlock; }
}
