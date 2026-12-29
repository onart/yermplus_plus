// devicerevive 블록(spec-62 4단계): GPU 가 쓰는 자원과 다른 자원을 든 자원이 앱의 손 없이 제자리에서 되살아나는지. 처음에 만든 노드·핸들을
// 끝까지 그대로 쓰고, 앱이 하는 일은 처음 내용이 있던 고정 저장 버퍼(StorageBuffer::recreate)와 고정 메시(Mesh::recreate)를 다시 채우는 것뿐.
//   그림 96x16(칸 16x16 여섯)
//     0  MSAA 4 + 깊이 패스의 결과      1  지우는 패스 뒤에 shareFrom + LOAD 로 왼쪽 반만 그림      2  같은 것을 렌더 타깃 텍스처에
//     3  사슬(HDR → 입력 첨부 → LOAD 첨부)의 결과      4  칸 0 을 복사 받은 텍스처(CopyTarget)      5  스텐실 보기(지움 7)
//     되살린 뒤에는 1·2 의 지우는 패스를 돌리지 않습니다: LOAD 가 자기 지움 값에서 시작해야 같은 그림이 됩니다.
//   컴퓨트(COMPUTE·STORAGE_TEXTURE)  저장 버퍼 합과 저장 텍스처 횟수 — 되살린 뒤 0 에서 다시 쌓임
//   자원 표(TEXTURE_TABLE)  칸 0·2 가 그대로 읽히고, 잃기 전에 비운 칸을 다시 내줌
//   광선(RAY_QUERY)  인스턴스 둘 — TLAS 를 다시 채우지 않아도 맞음. 두 번째 잃음에서는 메시를 한 번 늦게 채움: 그 전에는 모두 빗나가고 채운 뒤 맞음
//   끝까지 디버그 알림 수가 처음과 같아야 합니다. 흉내가 없는 빌드(NDEBUG)·백엔드는 notImplemented 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_device_lost.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_hdr_frag_yrsh.h"
#include "subpass_tone_frag_yrsh.h"
#include "texturetable_fetch_comp_yrsh.h"
#include "texturetarget_fill_frag_yrsh.h"
#include "devicerevive_show_frag_yrsh.h"
#include "devicerevive_stencil_frag_yrsh.h"
#include "devicerevive_sum_comp_yrsh.h"
#include "devicerevive_trace_comp_yrsh.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t CELL = 16, CELLS = 6, W = CELL * CELLS, H = CELL;
        constexpr uint32_t SLOTS = 8, STENCIL = 7;
        constexpr uint32_t LOSE_AT = 6;        // 틀이 찍기를 끝내고(--frames 3) 그 읽기도 받은 뒤
        constexpr Duration WAIT_LIMIT = Duration::s(5);   // 다음 일을 기다리는 한도. 화면 노드가 없어 tick 이 헛돌므로 tick 수가 아니라 시각으로
        constexpr uint8_t BASE[4] = { 64, 32, 16, 255 };   // LOAD 패스들의 지움 값
        constexpr uint32_t ADD[4] = { 1, 10, 100, 1000 };
        constexpr uint8_t TEXEL[3][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 } };

        /// 화면 전체 삼각형 하나(널 메시)씩.
        class Fullscreen final : public PassRecorder {
        public:
            Pipeline pipeline;
            ShaderResourceSet set;
            float push[4] = {};
            bool hasPush = false;
            const Fullscreen* next = nullptr;   // 같은 패스에 이어 그릴 것

            void record(RenderPass& pass) override {
                for (const Fullscreen* f = this; f; f = f->next) {
                    DrawItem d;
                    d.pipeline = &f->pipeline;
                    if (f->set) { d.sets[0] = &f->set; }
                    d.count = 3;
                    if (f->hasPush) {
                        d.push = f->push;
                        d.pushSize = sizeof(f->push);
                    }
                    pass.record(d);
                }
            }
        };

        class DeviceReviveBlock final : public GpuTestBlock, public ComputeRecorder, public DeviceListener {
        public:
            DeviceReviveBlock() : DeviceListener(0) {}
            ~DeviceReviveBlock() override { Graphics::setDeviceLostPolicy(DeviceLostPolicy::NOTIFY); }

            bool setup(PassGraph& target) override {
                (void)target;
#ifdef NDEBUG
                GpuTest::notImplemented("device loss simulation (debug builds only)");
                step = Step::DONE;
                return true;
#else
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::RECREATE);
                compute = Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_BUFFER)
                    && Graphics::supports(GfxFeature::STORAGE_TEXTURE);
                table = compute && Graphics::supports(GfxFeature::TEXTURE_TABLE);
                rays = compute && Graphics::supports(GfxFeature::RAY_QUERY);
                stencil = Graphics::supports(GfxFeature::STENCIL_SAMPLING);
                if (!compute) { GpuTest::skipped("COMPUTE"); }
                if (!table) { GpuTest::skipped("TEXTURE_TABLE"); }
                if (!rays) { GpuTest::skipped("RAY_QUERY"); }
                if (!stencil) { GpuTest::skipped("STENCIL_SAMPLING"); }
                if (!buildPasses() || (compute && !buildCompute())) {
                    YR_LOG("[devicerevive] setup: result %u reason %u\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                alertsBefore = debugAlertCount();
                waitStart = TimePoint::now();
                return true;
#endif
            }

            void onDeviceLost() override { ++lost; }

            void onDeviceRestored() override {
                ++restored;
                runs = 0;
                expect(!detail::isLostObject(sharedPass[1].get()) && !detail::isLostObject(targetPass[1].get()) && !detail::isLostObject(msaaPass.get())
                    && !detail::isLostObject(chain.get()) && !detail::isLostObject(chain.pass(1).get()) && !detail::isLostObject(showPass.get()),
                    "passes and the chain are alive");
                expect(!detail::isLostObject(show.set.get()) && !detail::isLostObject(tone.set.get()) && !detail::isLostObject(snapshot.get()),
                    "their sets and the copy target are alive");
                if (stencil) { expect(!detail::isLostObject(stencilPass.stencilTarget().get()) && !detail::isLostObject(showStencil.set.get()), "the stencil view is alive"); }
                if (!compute) { return; }
                expect(!detail::isLostObject(total.get()) && !detail::isLostObject(counts.get()) && !detail::isLostObject(sumPipe.get()),
                    "GPU-written resources and compute pipelines are alive");
                expect(!detail::isLostObject(sumSet.get()) && detail::isLostObject(add.get()) && detail::isLostObject(addSet.get()), "the buffer with initial data waits for the owner");
                StorageBuffer copy = add;
                expect(copy.recreate(addOptions()) && !detail::isLostObject(add.get()), "StorageBuffer::recreate through a copy");
                expect(!copy.recreate(addOptions()), "recreate refuses a live buffer");
                if (table) { expect(!detail::isLostObject(slots.get()) && !detail::isLostObject(fetchSet.get()), "the texture table is alive"); }
                if (rays) {
                    expect(!detail::isLostObject(tlas.get()) && !detail::isLostObject(traceSet.get()) && detail::isLostObject(blas.get()), "the TLAS is alive, the BLAS waits for its mesh");
                    if (restored == 1) { expect(mesh.recreate(triangle()), "Mesh::recreate"); }
                }
            }

            void update(uint32_t frame) override {
#ifdef NDEBUG
                (void)frame;
#else
                if (step != Step::DONE && TimePoint::now() - waitStart > WAIT_LIMIT) {
                    YR_LOG("[devicerevive] step %u lost %u restored %u pending %u\n", unsigned(step), lost, restored, pending);
                    expect(false, "the next step arrived in time");
                    step = Step::DONE;
                }
                if (step == Step::DONE || pending != 0) { return; }
                if (drawing) {   // 낸 그림과 값이 모두 옴
                    drawing = false;
                    verify();
                    if (runs < 2) {
                        if (step == Step::SECOND && rays) { refillMesh(); }
                        return;
                    }
                    if (step == Step::SECOND) {
                        expect(debugAlertCount() == alertsBefore, "no debug alert through the losses");
                        step = Step::DONE;
                        return;
                    }
                    ready = true;
                }
                if (ready) {
                    if (step == Step::BEFORE && (frame < LOSE_AT || !captured)) { return; }
                    ready = false;
                    if (table && step == Step::BEFORE) { slots.remove(1); }
                    // d3d12 의 흉내는 디바이스를 떼기만 하고, 엔진은 일을 내거나 걸린 읽기를 살필 때 알아챔(vulkan·gles3 는 바로 보고)
                    Graphics::readback(image, [](const ReadbackResult&, void*) {}, nullptr);
                    if (!detail::simulateDeviceLost()) {
                        GpuTest::notImplemented("device loss simulation");
                        step = Step::DONE;
                        return;
                    }
                    step = step == Step::BEFORE ? Step::FIRST : Step::SECOND;
                    waitStart = TimePoint::now();
                    return;
                }
                if (step != Step::BEFORE && restored != uint32_t(step)) { return; }
                if (step != Step::BEFORE && runs == 0 && compute) {
                    expect(!detail::isLostObject(addSet.get()), "the set of the refilled buffer is alive");
                    if (rays) { expect(detail::isLostObject(blas.get()) == (step == Step::SECOND), "the BLAS follows its mesh"); }
                }
                if (step == Step::FIRST && runs == 0) {
                    // 지우는 패스를 뺌: 되살린 타깃은 LOAD 여도 지움 값에서 시작해야 함
                    sharedNode[1]->setPredecessor(0, &computeNode);
                    targetNode[1]->setPredecessor(0, sharedNode[1].get());
                    if (table) { expect(slots.add(colors[1]) == 1, "the slot emptied before the loss is given out again"); }
                }
                draw();
#endif
            }

            void record(ComputePass& pass) override {
                if (!compute) { return; }
                pass.bindPipeline(sumPipe);
                pass.bindSet(0, sumSet);
                pass.bindSet(1, addSet);
                pass.dispatch(1, 1);
                if (table) {
                    pass.bindPipeline(fetchPipe);
                    pass.bindTable(0, slots);
                    pass.bindSet(1, fetchSet);
                    pass.dispatch(1);
                }
                if (rays) {
                    if (!blasBuilt) {   // 앱은 처음 한 번만 — 되살린 BLAS 는 TLAS 빌드가 다시 지음
                        pass.build(blas);
                        pass.memoryBarrier();
                        blasBuilt = true;
                    }
                    pass.build(tlas);
                    pass.memoryBarrier();
                    pass.bindPipeline(tracePipe);
                    pass.bindSet(0, traceSet);
                    pass.dispatch(1);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& color) override {
                (void)frame;
                (void)color;
                captured = true;
                return true;
            }

            bool busy() const override { return step != Step::DONE || pending != 0; }   // 걸어 둔 읽기가 이 블록을 부르므로 다 온 뒤에

            bool passed() const override {
                YR_LOG("[devicerevive] checks %u, failed %u\n", checks, failed);
                return failed == 0;
            }

        private:
            enum class Step : uint32_t { BEFORE, FIRST, SECOND, DONE };   // 값 = 겪은 잃음 수
            enum Read : uint32_t { IMAGE, TOTAL, COUNTS, FETCHED, HITS, READS };
            struct Pending { DeviceReviveBlock* self; uint32_t which; };

            void expect(bool ok, const char* what) {
                ++checks;
                if (!ok) { ++failed; }
                YR_LOG("[devicerevive] %s: %s\n", ok ? "ok" : "FAILED", what);
            }

            void draw() {
                drawing = true;
                ++runs;
                waitStart = TimePoint::now();
                for (Array<uint8_t>& r : read) { r.clear(); }
                msaaNode->copyColorAfter(0, snapshot);
                showNode->copyColorAfter(0, image);
                showNode->run(uint64_t(Context::frameSN));
                for (uint32_t i = 0; i < READS; ++i) { reads[i] = { this, i }; }
                pending = 1 + (compute ? 2 : 0) + (table ? 1 : 0) + (rays ? 1 : 0);
                Graphics::readback(image, &DeviceReviveBlock::onRead, &reads[IMAGE]);
                if (compute) {
                    Graphics::readback(total, 0, 16, &DeviceReviveBlock::onRead, &reads[TOTAL]);
                    Graphics::readback(counts, 0, 0, 0, 0, &DeviceReviveBlock::onRead, &reads[COUNTS]);
                }
                if (table) { Graphics::readback(fetched, 0, SLOTS * 16, &DeviceReviveBlock::onRead, &reads[FETCHED]); }
                if (rays) { Graphics::readback(hits, 0, 16, &DeviceReviveBlock::onRead, &reads[HITS]); }
            }

            static void onRead(const ReadbackResult& r, void* user) {
                auto p = static_cast<Pending*>(user);
                --p->self->pending;
                if (r.result != GfxResult::OK) {
                    YR_LOG("[devicerevive] read %u: result %u\n", p->which, unsigned(r.result));
                    return;
                }
                Array<uint8_t>& out = p->self->read[p->which];
                out.resize(size_t(r.size));
                std::memcpy(out.data(), r.data, size_t(r.size));
            }

            /// 그리기 하나의 결과. runs = 만든(되살린) 뒤 몇 번째 그리기인지.
            void verify() {
                YR_LOG("[devicerevive] step %u run %u\n", unsigned(step), runs);
                const Array<uint8_t>& px = read[IMAGE];
                uint32_t wrong[CELLS] = {};
                uint32_t chainInk = 0;
                if (px.size() == W * H * 4) {
                    if (step == Step::BEFORE && runs == 1) {
                        first.resize(px.size());
                        std::memcpy(first.data(), px.data(), px.size());
                    }
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            const uint8_t* got = px.data() + (y * W + x) * 4;
                            const uint32_t cell = x / CELL, cx = x % CELL;
                            uint8_t want[4] = { 0, uint8_t(cx * 8), uint8_t(y * 8), 255 };
                            if (cell == 1 || cell == 2) {
                                want[0] = uint8_t(40 * cell);
                                if (cx >= CELL / 2) { std::memcpy(want, BASE, 4); }
                            }
                            else if (cell == 3) {   // 톤 매핑은 드라이버마다 반올림이 다를 수 있어 처음 그림과 맞춤
                                std::memcpy(want, first.data() + (y * W + x) * 4, 4);
                                if (got[0] > 32) { ++chainInk; }
                            }
                            else if (cell == 5) {
                                want[0] = stencil ? uint8_t(STENCIL) : 0;
                                want[1] = want[2] = 0;
                            }
                            if (std::memcmp(got, want, 4) != 0) { ++wrong[cell]; }
                        }
                    }
                }
                YR_LOG("[devicerevive] wrong pixels %u %u %u %u %u %u, chain ink %u\n", wrong[0], wrong[1], wrong[2], wrong[3], wrong[4], wrong[5], chainInk);
                expect(px.size() == W * H * 4 && wrong[0] + wrong[1] + wrong[2] + wrong[3] + wrong[4] + wrong[5] == 0 && chainInk > 64, "the image");
                if (compute) {
                    uint32_t v[16] = {};
                    bool ok = read[TOTAL].size() == 16;
                    if (ok) { std::memcpy(v, read[TOTAL].data(), 16); }
                    for (uint32_t i = 0; i < 4; ++i) { ok = ok && v[i] == ADD[i] * runs; }
                    expect(ok, "the storage buffer counts from zero");
                    ok = read[COUNTS].size() == 64;
                    if (ok) { std::memcpy(v, read[COUNTS].data(), 64); }
                    for (uint32_t c : v) { ok = ok && c == runs; }
                    expect(ok, "the storage texture counts from zero");
                }
                if (table) {
                    float v[SLOTS][4] = {};
                    bool ok = read[FETCHED].size() == sizeof(v);
                    if (ok) { std::memcpy(v, read[FETCHED].data(), sizeof(v)); }
                    for (uint32_t s = 0; s < SLOTS; ++s) {
                        const float want[4] = { s == 0 ? 1.0f : 0.0f, s == 1 ? 1.0f : 0.0f, s == 2 ? 1.0f : 0.0f, 1.0f };
                        ok = ok && std::memcmp(v[s], want, 16) == 0;
                    }
                    expect(ok, "the texture table");
                }
                if (rays) {
                    const bool waiting = step == Step::SECOND && runs == 1;   // 메시를 아직 채우지 않음
                    const uint32_t want[4] = { waiting ? 0u : 10u, waiting ? 0u : 11u, 0, 0 };
                    uint32_t v[4] = {};
                    if (read[HITS].size() == 16) { std::memcpy(v, read[HITS].data(), 16); }
                    YR_LOG("[devicerevive] hits %u %u %u %u\n", v[0], v[1], v[2], v[3]);
                    expect(read[HITS].size() == 16 && std::memcmp(v, want, 16) == 0, waiting ? "rays miss while the mesh is empty" : "the rays");
                }
            }

            static ShaderModule module(const void* data, size_t size) {
                ShaderModuleCreationOptions o{ data, size };
                return Graphics::createShaderModule(o);
            }

            static bool makePipeline(Fullscreen& f, const ShaderModule& vs, const ShaderModule& fs, const RenderPass& pass) {
                PipelineCreationOptions p;
                p.vertexShader = &vs;
                p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.targets = pass.targetLayout();
                f.pipeline = Graphics::createPipeline(p);
                return bool(f.pipeline);
            }

            static void fillPush(Fullscreen& f, float id, bool half) {
                f.push[0] = id;
                f.push[2] = half ? 1.0f : 0.0f;
                f.hasPush = true;
            }

            /// LOAD 로 이어 그리는 짝(k = 0 지움, 1 이어 그림)의 공통 옵션.
            static RenderPassCreationOptions loadOptions(uint32_t k) {
                RenderPassCreationOptions o;
                o.width = o.height = CELL;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].load = k ? LoadOp::LOAD : LoadOp::CLEAR;
                for (int i = 0; i < 4; ++i) { o.color[0].clear[i] = float(BASE[i]) / 255.0f; }
                o.color[0].sampledAfter = true;
                return o;
            }

            bool buildPasses() {
                const ShaderModule vs = module(subpass_full_vert_yrsh, subpass_full_vert_yrsh_size);
                const ShaderModule fill = module(texturetarget_fill_frag_yrsh, texturetarget_fill_frag_yrsh_size);
                const ShaderModule hdrFrag = module(subpass_hdr_frag_yrsh, subpass_hdr_frag_yrsh_size);
                const ShaderModule toneFrag = module(subpass_tone_frag_yrsh, subpass_tone_frag_yrsh_size);
                const ShaderModule showFrag = module(devicerevive_show_frag_yrsh, devicerevive_show_frag_yrsh_size);
                if (!vs || !fill || !hdrFrag || !toneFrag || !showFrag) { return false; }

                RenderPassCreationOptions mo;
                mo.width = mo.height = CELL;
                mo.sampleCount = 4;
                mo.color[0].format = TextureFormat::RGBA8_UNORM;
                mo.color[0].sampledAfter = true;
                mo.color[0].copySource = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                msaaPass = Graphics::createRenderPass(mo);
                if (!msaaPass || !makePipeline(msaa, vs, fill, msaaPass)) { return false; }
                fillPush(msaa, 0.0f, false);
                snapshot = Graphics::createColorCopyTarget(msaaPass, 0, CopyTargetKind::TEXTURE);

                TextureCreationOptions to;
                to.width = to.height = CELL;
                to.renderTarget = true;
                const Texture canvas = Graphics::createTexture(to);
                if (!snapshot || !canvas) { return false; }
                for (uint32_t k = 0; k < 2; ++k) {
                    RenderPassCreationOptions so = loadOptions(k);
                    if (k) { so.color[0].shareFrom = sharedPass[0]; }
                    sharedPass[k] = Graphics::createRenderPass(so);
                    RenderPassCreationOptions co = loadOptions(k);
                    co.color[0].texture = canvas;
                    targetPass[k] = Graphics::createRenderPass(co);
                    if (!sharedPass[k] || !targetPass[k]) { return false; }
                }
                if (!makePipeline(shared, vs, fill, sharedPass[1]) || !makePipeline(onTexture, vs, fill, targetPass[1])) { return false; }
                fillPush(shared, 1.0f, true);
                fillPush(onTexture, 2.0f, true);

                RenderPassChainCreationOptions co;
                co.width = co.height = CELL;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                co.color[0].store = StoreOp::DISCARD;
                co.color[1].format = TextureFormat::RGBA8_UNORM;
                co.color[1].load = LoadOp::LOAD;   // 모든 픽셀을 덮으므로 내용은 상관없고, 되살린 뒤 첫 실행 길을 봄
                co.color[1].sampledAfter = true;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0x1;
                co.subpasses[1].colorMask = 0x2;
                co.subpasses[1].inputMask = 0x1;
                chain = Graphics::createRenderPassChain(co);
                if (!chain || !makePipeline(hdr, vs, hdrFrag, chain.pass(0)) || !makePipeline(tone, vs, toneFrag, chain.pass(1))) { return false; }
                ShaderResourceSetCreationOptions inputs;
                inputs.shader = &toneFrag;
                inputs.inputChain = &chain;
                inputs.inputSubpass = 1;
                tone.set = Graphics::createShaderResourceSet(inputs);

                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[3] = 1.0f;
                po.color[0].copySource = true;
                showPass = Graphics::createRenderPass(po);
                if (!tone.set || !showPass || !makePipeline(show, vs, showFrag, showPass)) { return false; }
                const Texture shown[5] = { msaaPass.colorTarget(0), sharedPass[1].colorTarget(0), canvas, chain.colorTarget(1), snapshot.texture() };
                const Texture* list[5] = { &shown[0], &shown[1], &shown[2], &shown[3], &shown[4] };
                ShaderResourceSetCreationOptions ss;
                ss.shader = &showFrag;
                ss.textures = list;
                ss.textureCount = 5;
                show.set = Graphics::createShaderResourceSet(ss);
                image = Graphics::createColorCopyTarget(showPass, 0, CopyTargetKind::BUFFER);
                if (!show.set || !image) { return false; }

                if (stencil) {
                    RenderPassCreationOptions so;
                    so.width = so.height = CELL;
                    so.depth.format = TextureFormat::D24_UNORM_S8_UINT;
                    so.depth.clearStencil = STENCIL;
                    so.depth.stencilSampledAfter = true;
                    stencilPass = Graphics::createRenderPass(so);
                    const ShaderModule stencilFrag = module(devicerevive_stencil_frag_yrsh, devicerevive_stencil_frag_yrsh_size);
                    if (!stencilPass || !stencilFrag || !makePipeline(showStencil, vs, stencilFrag, showPass)) { return false; }
                    const Texture view = stencilPass.stencilTarget();
                    const Texture* views[1] = { &view };
                    ShaderResourceSetCreationOptions vo;
                    vo.shader = &stencilFrag;
                    vo.textures = views;
                    vo.textureCount = 1;
                    showStencil.set = Graphics::createShaderResourceSet(vo);
                    if (!showStencil.set) { return false; }
                    show.next = &showStencil;
                }

                // 한 줄로 이음: 컴퓨트 → 1(지움 → LOAD) → 2(지움 → LOAD) → MSAA → 스텐실 → 사슬 둘 → 모으는 패스
                computeNode.setRecorder(this);
                GfxGraph* last = &computeNode;
                for (uint32_t k = 0; k < 2; ++k) {
                    sharedNode[k] = makeUnique<PassGraph>(sharedPass[k], k ? &shared : nullptr);
                    sharedNode[k]->setPredecessor(0, last);
                    last = sharedNode[k].get();
                }
                for (uint32_t k = 0; k < 2; ++k) {
                    targetNode[k] = makeUnique<PassGraph>(targetPass[k], k ? &onTexture : nullptr);
                    targetNode[k]->setPredecessor(0, last);
                    last = targetNode[k].get();
                }
                msaaNode = makeUnique<PassGraph>(msaaPass, &msaa);
                msaaNode->setPredecessor(0, last);
                last = msaaNode.get();
                if (stencil) {
                    stencilNode = makeUnique<PassGraph>(stencilPass);
                    stencilNode->setPredecessor(0, last);
                    last = stencilNode.get();
                }
                sub0 = makeUnique<SubpassGraph>(chain, 0, &hdr);
                sub1 = makeUnique<SubpassGraph>(chain, 1, &tone);
                sub0->setPredecessor(0, last);
                sub1->setPredecessor(0, sub0.get());
                showNode = makeUnique<PassGraph>(showPass, &show);
                showNode->setPredecessor(0, sub1.get());
                return true;
            }

            static StorageBufferCreationOptions addOptions() {
                StorageBufferCreationOptions o;
                o.size = 16;
                o.initialData = ADD;
                return o;
            }

            static MeshCreationOptions triangle() {
                static const float v[9] = { -1, -1, 0, 1, -1, 0, 0, 1, 0 };
                MeshCreationOptions o;
                o.vertices = v;
                o.vertexCount = 3;
                o.vertexStride = 12;
                return o;
            }

            void refillMesh() {
                expect(mesh.recreate(triangle()) && !detail::isLostObject(blas.get()), "the BLAS is alive after its mesh is refilled");
            }

            static ComputePipeline computePipeline(const ShaderModule& shader) {
                ComputePipelineCreationOptions o;
                o.computeShader = &shader;
                return shader ? Graphics::createComputePipeline(o) : ComputePipeline();
            }

            bool buildCompute() {
                add = Graphics::createStorageBuffer(addOptions());
                StorageBufferCreationOptions bo;
                bo.writable = true;
                bo.size = 16;
                total = Graphics::createStorageBuffer(bo);
                TextureCreationOptions co;
                co.format = TextureFormat::R32_UINT;
                co.width = co.height = 4;
                co.storage = true;
                counts = Graphics::createTexture(co);
                const ShaderModule sum = module(devicerevive_sum_comp_yrsh, devicerevive_sum_comp_yrsh_size);
                sumPipe = computePipeline(sum);
                if (!add || !total || !counts || !sumPipe) { return false; }
                const StorageBuffer* sums[1] = { &total };
                const StorageBuffer* inputs[1] = { &add };
                const Texture* images[1] = { &counts };
                ShaderResourceSetCreationOptions so;
                so.shader = &sum;
                so.storageBuffers = sums;
                so.storageBufferCount = 1;
                so.storageTextures = images;
                so.storageTextureCount = 1;
                sumSet = Graphics::createShaderResourceSet(so);
                ShaderResourceSetCreationOptions ao;
                ao.shader = &sum;
                ao.set = 1;
                ao.storageBuffers = inputs;
                ao.storageBufferCount = 1;
                addSet = Graphics::createShaderResourceSet(ao);
                if (!sumSet || !addSet) { return false; }

                if (table) {
                    TextureTableCreationOptions to;
                    to.slotCount = SLOTS;
                    slots = Graphics::createTextureTable(to);
                    bo.size = SLOTS * 16;
                    fetched = Graphics::createStorageBuffer(bo);
                    const ShaderModule fetch = module(texturetable_fetch_comp_yrsh, texturetable_fetch_comp_yrsh_size);
                    fetchPipe = computePipeline(fetch);
                    if (!slots || !fetched || !fetchPipe) { return false; }
                    for (uint32_t i = 0; i < 3; ++i) {
                        TextureCreationOptions o;
                        o.width = o.height = 1;
                        o.data = TEXEL[i];
                        colors[i] = Graphics::createTexture(o);
                        if (!colors[i] || slots.add(colors[i]) != i) { return false; }
                    }
                    const StorageBuffer* out[1] = { &fetched };
                    ShaderResourceSetCreationOptions fo;
                    fo.shader = &fetch;
                    fo.set = 1;
                    fo.storageBuffers = out;
                    fo.storageBufferCount = 1;
                    fetchSet = Graphics::createShaderResourceSet(fo);
                    if (!fetchSet) { return false; }
                }

                if (rays) {
                    mesh = Graphics::createMesh(triangle());
                    blas = mesh ? Graphics::createBottomLevel(mesh) : AccelerationStructure();
                    tlas = Graphics::createTopLevel(4);
                    bo.size = 16;
                    hits = Graphics::createStorageBuffer(bo);
                    const ShaderModule trace = module(devicerevive_trace_comp_yrsh, devicerevive_trace_comp_yrsh_size);
                    tracePipe = computePipeline(trace);
                    if (!blas || !tlas || !hits || !tracePipe) { return false; }
                    AccelerationInstance inst[2];
                    for (uint32_t i = 0; i < 2; ++i) {
                        inst[i].transform[3] = 4.0f * float(i);
                        inst[i].customIndex = 10 + i;
                        inst[i].bottomLevel = &blas;
                    }
                    if (!tlas.update(inst, 2)) { return false; }
                    const StorageBuffer* out[1] = { &hits };
                    const AccelerationStructure* structures[1] = { &tlas };
                    ShaderResourceSetCreationOptions ro;
                    ro.shader = &trace;
                    ro.storageBuffers = out;
                    ro.storageBufferCount = 1;
                    ro.accelerationStructures = structures;
                    ro.accelerationStructureCount = 1;
                    traceSet = Graphics::createShaderResourceSet(ro);
                    if (!traceSet) { return false; }
                }
                return true;
            }

            Step step = Step::BEFORE;
            TimePoint waitStart;
            uint32_t lost = 0, restored = 0, runs = 0, pending = 0, checks = 0, failed = 0, alertsBefore = 0;
            bool captured = false, drawing = false, ready = false, blasBuilt = false;
            bool compute = false, table = false, rays = false, stencil = false;
            Array<uint8_t> read[READS], first;
            Pending reads[READS] = {};

            RenderPass msaaPass, sharedPass[2], targetPass[2], stencilPass, showPass;
            RenderPassChain chain;
            CopyTarget snapshot, image;
            Fullscreen msaa, shared, onTexture, hdr, tone, show, showStencil;
            StorageBuffer add, total, fetched, hits;
            Texture counts, colors[3];
            TextureTable slots;
            Mesh mesh;
            AccelerationStructure blas, tlas;
            ComputePipeline sumPipe, fetchPipe, tracePipe;
            ShaderResourceSet sumSet, addSet, fetchSet, traceSet;
            ComputeGraph computeNode;
            UniquePtr<PassGraph> sharedNode[2], targetNode[2], msaaNode, stencilNode, showNode;
            UniquePtr<SubpassGraph> sub0, sub1;
        };
    }

    GpuTestBlock* createDeviceReviveBlock() { return new DeviceReviveBlock; }
}
