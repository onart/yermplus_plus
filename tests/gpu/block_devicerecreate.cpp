// devicerecreate 블록(spec-62 2·3단계): DeviceLostPolicy::RECREATE 와 애셋 관리자의 AssetDeviceLostMode::RELOAD, 제자리 되살리기.
//   잃기 전   애셋 관리자로 읽은 텍스처 둘(k/uastc·k/raw — ktx2 블록의 팩)을 오프스크린에 나란히 그려 읽어 둠. 화면 노드도 돎.
//   잃음 1    같은 tick 에 onDeviceLost → 디바이스 다시 만들기 → 애셋 다시 읽기 → 앱의 onDeviceRestored(우선순위 0). 그 안에서 텍스처 핸들은
//             주소 그대로 새 내용이고, 앱이 타깃(렌더 패스)만 다시 만들고 옛 파이프라인·세트·메시 핸들로 그린 그림이 잃기 전과 바이트로
//             같아야 함. 화면은 다시 READY. 왼쪽 둘은 애셋 텍스처 세트(관리자가 채움), 오른쪽 둘은 유니폼 버퍼 둘(고정·갱신) + 텍스처:
//             하나는 작은 텍스처(엔진이 되살림), 하나는 큰 텍스처(앱이 Texture::recreate). 메시는 갱신 가능(엔진)과 고정(앱이 Mesh::recreate)을
//             번갈아 쓰고, 다시 채우기는 복사한 핸들로 함. 갱신 가능 버퍼·메시는 만든 뒤 고친 내용이 남아야 함.
//   잃음 2~4  되살리자마자 잃기를 세 번 더: 두 번은 되살리고 세 번째는 그만둠(디바이스 없이 남고, 앱은 정상 종료).
// 저장 버퍼·컴퓨트를 쓰지 않아 gles3 도 돕니다. 흉내가 없는 빌드(NDEBUG)·백엔드는 notImplemented 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_device_lost.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#if defined(YR_LIGHT2D)
#include "../../src/scene/yr_light2d.h"
#endif
#include "ktx2_vert_yrsh.h"
#include "ktx2_2d_frag_yrsh.h"
#include "devicekeep_frag_yrsh.h"
#include "yr_gputest_ktx2_yrpack.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t CELL = 64, CELLS = 4, W = CELL * CELLS, H = CELL;
        constexpr uint32_t BIG = 32;           // 앱이 다시 채우는 텍스처 한 변(256 바이트보다 큼)
        constexpr uint32_t LOSE_AT = 6;        // 틀이 찍기를 끝내고(--frames 3) 그 읽기도 받은 뒤
        constexpr uint32_t WAIT_LIMIT = 600;   // 다음 일을 기다리는 tick 한도
        const char* const PATHS[2] = { "k/uastc", "k/raw" };

        class DeviceRecreateBlock final : public GpuTestBlock, public PassRecorder, public DeviceListener {
        public:
            DeviceRecreateBlock() : DeviceListener(0) {}
            ~DeviceRecreateBlock() override { Graphics::setDeviceLostPolicy(DeviceLostPolicy::NOTIFY); }

            bool setup(PassGraph& target) override {
                (void)target;
#ifdef NDEBUG
                GpuTest::notImplemented("device loss simulation (debug builds only)");
                step = Step::DONE;
                return true;
#else
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached && !attachAssetPack(yr_gputest_ktx2_yrpack, yr_gputest_ktx2_yrpack_size)) {
                    YR_LOG("[devicerecreate] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                    return false;
                }
                attached = true;
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::RECREATE);
                assets.setDeviceLostMode(AssetDeviceLostMode::RELOAD);
                assets.addLoader<Texture>();
                for (uint32_t i = 0; i < 2; ++i) {
                    AssetReceipt<Texture> slot;
                    assets.order<Texture>(PATHS[i], &slot);
                    assets.wait(slot.order());
                    textures[i] = slot.ref();
                    if (!textures[i]) { YR_LOG("[devicerecreate] %s: result %u detail %u\n", PATHS[i], unsigned(slot.result()), slot.detail()); return false; }
                    address[i] = textures[i].get();
                }
                if (!build()) { return false; }
#if defined(YR_LIGHT2D)
                if (!lighting.create() || !lighting.setShadowMode(Shadow2DMode::REFERENCE)) { return report("Lighting2D"); }
#endif
                cells.reset(new PassGraph(pass));
                cells->setRecorder(this);
                screen.reset(new PresentGraph(Window::getMainWindow()));
                return true;
#endif
            }

            void onDeviceLost() override {
                ++lost;
                lostFrame = int64_t(Context::frameSN);
            }

            void onDeviceRestored() override {
                ++restored;
                if (restored != 1) { return; }
                expect(lostFrame == int64_t(Context::frameSN), "the device came back in the tick of the loss");
                expect(Graphics::isDeviceReady(), "isDeviceReady inside onDeviceRestored");
                expect(textures[0].get() == address[0] && textures[1].get() == address[1], "asset handles keep their address");
                expect(!detail::isLostObject(textures[0]->get()) && !detail::isLostObject(assetCopy.get()), "a copied handle of an asset texture is alive");
                expect(!detail::isLostObject(vert.get()) && !detail::isLostObject(nearest.get()) && !detail::isLostObject(pipe.get())
                    && !detail::isLostObject(keepPipe.get()), "shader, sampler and pipelines are alive");
                expect(!detail::isLostObject(fixedColor.get()) && !detail::isLostObject(updatedColor.get()) && !detail::isLostObject(quads[0].get())
                    && !detail::isLostObject(small.get()), "uniform buffers, the updatable mesh and the small texture are alive");
                expect(!detail::isLostObject(sets[2].get()) && !detail::isLostObject(updatedSet.get()), "the sets of engine-kept objects are alive");
                expect(detail::isLostObject(big.get()) && detail::isLostObject(quads[1].get()) && detail::isLostObject(sets[3].get()),
                    "the big texture, the fixed mesh and the set of the big texture wait for the owner");
#if defined(YR_LIGHT2D)
                expect(lighting.isCreated() && lighting.getShadowMode() == Shadow2DMode::REFERENCE, "Lighting2D is created again before the app hears");
#endif
                // 앱의 몫: 타깃, 큰 텍스처, 고정 메시(복사한 핸들로 채워도 원래 핸들이 삶)
                rebuilt = buildTarget();
                expect(rebuilt, "the render pass inside onDeviceRestored");
                TextureCreationOptions wrong = bigOptions();
                wrong.format = TextureFormat::R32_UINT;
                Texture bigCopy = big;
                expect(!bigCopy.recreate(wrong) && detail::isLostObject(big.get()), "recreate refuses another sample type");
                expect(bigCopy.recreate(bigOptions()) && !detail::isLostObject(big.get()), "Texture::recreate through a copy");
                expect(!bigCopy.recreate(bigOptions()), "recreate refuses a live texture");
                for (uint32_t i = 1; i < CELLS; i += 2) {
                    Vtx q[4];
                    Mesh meshCopy = quads[i];
                    expect(meshCopy.recreate(quadOptions(i, q)) && !detail::isLostObject(quads[i].get()), "Mesh::recreate through a copy");
                }
                if (rebuilt) { cells->setPass(pass); }
            }

            void update(uint32_t frame) override {
#ifdef NDEBUG
                (void)frame;
#else
                if (step != Step::DONE && ++waited > WAIT_LIMIT) {
                    YR_LOG("[devicerecreate] step %u lost %u restored %u\n", unsigned(step), lost, restored);
                    expect(false, "the next step arrived in time");
                    step = Step::DONE;
                }
                switch (step) {
                    case Step::BEFORE:
                        if (!requested) { draw(&before); }
                        if (frame < LOSE_AT || !captured || before.empty()) { return; }
                        expect(screen->surfaceStatus() == SurfaceStatus::READY, "the screen was ready before the loss");
                        if (!lose()) {
                            GpuTest::notImplemented("device loss simulation");
                            step = Step::DONE;
                            return;
                        }
                        next(Step::RESTORING);
                        return;
                    case Step::RESTORING:
                        if (restored == 0) { return; }
                        if (!rebuilt) { step = Step::DONE; return; }
                        for (const ShaderResourceSet& s : sets) { expect(!detail::isLostObject(s.get()), "the set is alive after the restore"); }
                        requested = false;
                        next(Step::AFTER);
                        return;
                    case Step::AFTER: {
                        if (!requested) { draw(&after); }
                        if (after.empty() || waited < 4) { return; }
                        expect(before.size() == after.size() && std::memcmp(before.data(), after.data(), before.size()) == 0, "the image is the same as before the loss");
                        uint32_t drawn = 0;
                        for (size_t i = 0; i + 4 <= before.size(); i += 4) {
                            if (std::memcmp(before.data() + i, before.data(), 4) != 0) { ++drawn; }
                        }
                        expect(drawn > W * H / 4, "the image is not a flat color");
                        expect(screen->surfaceStatus() == SurfaceStatus::READY, "the screen is ready again");
                        expect(lost == 1 && restored == 1, "one loss, one restore");
                        lose();
                        next(Step::QUICK);
                        return;
                    }
                    case Step::QUICK:
                        if (lost < 4) {
                            if (restored == lost && lost > seen) {   // 되살렸으면 바로 다시 잃게
                                seen = lost;
                                lose();
                            }
                            return;
                        }
                        expect(restored == 3, "the fourth quick loss is not restored");
                        expect(!Graphics::isDeviceReady(), "no device after giving up");
                        next(Step::DONE);
                        return;
                    case Step::DONE:
                        return;
                }
#endif
            }

            void record(RenderPass& p) override {
                for (uint32_t i = 0; i < CELLS; ++i) {
                    if (i == 0) { p.bindPipeline(pipe); }
                    else if (i == 2) {
                        p.bindPipeline(keepPipe);
                        p.bindSet(1, updatedSet);
                    }
                    p.bindSet(0, sets[i]);
                    p.draw(&quads[i]);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& color) override {
                (void)frame;
                (void)color;
                captured = true;
                return true;
            }

            bool busy() const override { return step != Step::DONE; }

            bool passed() const override {
                YR_LOG("[devicerecreate] checks %u, failed %u\n", checks, failed);
                return failed == 0;
            }

        private:
            enum class Step : uint8_t { BEFORE, RESTORING, AFTER, QUICK, DONE };
            struct Vtx { float clip[4]; float uv[2]; };

            void next(Step s) {
                step = s;
                waited = 0;
            }

            static bool lose() {
#ifdef NDEBUG
                return false;
#else
                return detail::simulateDeviceLost();
#endif
            }

            void expect(bool ok, const char* what) {
                ++checks;
                if (!ok) { ++failed; }
                YR_LOG("[devicerecreate] %s: %s\n", ok ? "ok" : "FAILED", what);
            }

            void draw(Array<uint8_t>* out) {
                requested = true;
                reading = out;
                cells->copyColorAfter(0, copy);
                cells->run(uint64_t(Context::frameSN));
                Graphics::readback(copy, &DeviceRecreateBlock::onRead, this);
            }

            static void onRead(const ReadbackResult& r, void* user) {
                auto self = static_cast<DeviceRecreateBlock*>(user);
                if (r.result != GfxResult::OK || r.size != W * H * 4) {
                    YR_LOG("[devicerecreate] read: result %u size %u\n", unsigned(r.result), unsigned(r.size));
                    self->expect(false, "reading the image");
                    self->step = Step::DONE;
                    return;
                }
                self->reading->resize(W * H * 4);
                std::memcpy(self->reading->data(), r.data, W * H * 4);
            }

            /// 타깃. 되살린 뒤 앱이 다시 만드는 것.
            bool buildTarget() {
                RenderPassCreationOptions ro;
                ro.width = W;
                ro.height = H;
                ro.color[0].format = TextureFormat::RGBA8_UNORM;
                ro.color[0].copySource = true;
                pass = Graphics::createRenderPass(ro);
                if (!pass) { return report("pass"); }
                copy = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                return copy || report("copy target");
            }

            TextureCreationOptions bigOptions() {
                texels.resize(BIG * BIG * 4);
                for (uint32_t i = 0; i < BIG * BIG; ++i) {
                    texels[i * 4] = uint8_t(i % BIG * 7);
                    texels[i * 4 + 1] = uint8_t(i / BIG * 7);
                    texels[i * 4 + 2] = uint8_t((i ^ (i >> 5)) & 1 ? 200 : 40);
                    texels[i * 4 + 3] = 255;
                }
                TextureCreationOptions o;
                o.width = o.height = BIG;
                o.format = TextureFormat::RGBA8_UNORM;
                o.data = texels.data();
                return o;
            }

            /// 칸 i 의 사각형. 홀수 칸은 고정 메시.
            static MeshCreationOptions quadOptions(uint32_t i, Vtx (&q)[4]) {
                static const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                const float x0 = -1.0f + 2.0f * float(i) / CELLS, x1 = x0 + 2.0f / CELLS;
                q[0] = { { x0, -1, 0.5f, 1 }, { 0, 0 } };
                q[1] = { { x1, -1, 0.5f, 1 }, { 1, 0 } };
                q[2] = { { x0, 1, 0.5f, 1 }, { 0, 1 } };
                q[3] = { { x1, 1, 0.5f, 1 }, { 1, 1 } };
                MeshCreationOptions mo;
                mo.vertices = q;
                mo.vertexCount = 4;
                mo.vertexStride = sizeof(Vtx);
                mo.indices = idx;
                mo.indexCount = 6;
                mo.indexSize = 2;
                mo.fixed = i % 2 == 1;
                return mo;
            }

            /// GPU 객체 한 벌(처음 한 번).
            bool build() {
                if (!buildTarget()) { return false; }
                ShaderModuleCreationOptions vo{ ktx2_vert_yrsh, ktx2_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ ktx2_2d_frag_yrsh, ktx2_2d_frag_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                frag = Graphics::createShaderModule(fo);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                ShaderModuleCreationOptions ko{ devicekeep_frag_yrsh, devicekeep_frag_yrsh_size };
                ShaderModule keepFrag = Graphics::createShaderModule(ko);   // 놓아도 파이프라인이 되살아나야 함
                if (!vert || !frag || !nearest || !keepFrag) { return report("shaders, sampler"); }
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                PipelineCreationOptions po;
                po.vertexAttributes = va;
                po.vertexAttributeCount = 2;
                po.vertexStride = sizeof(Vtx);
                po.vertexShader = &vert;
                po.fragmentShader = &frag;
                po.cullMode = Culling::NONE;
                po.targets = pass.targetLayout();
                pipe = Graphics::createPipeline(po);
                po.fragmentShader = &keepFrag;
                keepPipe = Graphics::createPipeline(po);
                if (!pipe || !keepPipe) { return report("pipelines"); }
                assetCopy = *textures[0];

                const float fixedValue[4] = { 1.0f, 0.5f, 1.0f, 1.0f }, wrongValue[4] = { 0.0f, 0.0f, 0.0f, 0.0f }, updatedValue[4] = { 0.75f, 1.0f, 0.5f, 1.0f };
                UniformBufferCreationOptions uo;
                uo.size = sizeof(fixedValue);
                uo.fixed = true;
                uo.initialData = fixedValue;
                fixedColor = Graphics::createUniformBuffer(uo);
                uo.fixed = false;
                uo.initialData = wrongValue;
                updatedColor = Graphics::createUniformBuffer(uo);
                const uint8_t four[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 };
                TextureCreationOptions to;
                to.width = to.height = 2;
                to.format = TextureFormat::RGBA8_UNORM;
                to.data = four;
                small = Graphics::createTexture(to);
                big = Graphics::createTexture(bigOptions());
                if (!fixedColor || !updatedColor || !small || !big || !updatedColor.update(updatedValue)) { return report("buffers, textures"); }

                const UniformBuffer* updated[1] = { &updatedColor };
                ShaderResourceSetCreationOptions us;
                us.shader = &keepFrag;
                us.set = 1;
                us.uniformBuffers = updated;
                us.uniformBufferCount = 1;
                updatedSet = Graphics::createShaderResourceSet(us);
                if (!updatedSet) { return report("updated set"); }
                for (uint32_t i = 0; i < CELLS; ++i) {
                    const Texture* t[1] = { i < 2 ? textures[i].get() : i == 2 ? &small : &big };
                    const UniformBuffer* u[1] = { &fixedColor };
                    const Sampler* s[1] = { &nearest };
                    ShaderResourceSetCreationOptions o;
                    o.shader = i < 2 ? &frag : &keepFrag;
                    o.uniformBuffers = u;
                    o.uniformBufferCount = i < 2 ? 0 : 1;
                    o.set = 0;
                    o.textures = t;
                    o.textureCount = 1;
                    o.samplers = s;
                    o.samplerCount = 1;
                    sets[i] = Graphics::createShaderResourceSet(o);
                    Vtx q[4];
                    MeshCreationOptions mo = quadOptions(i, q);
                    if (mo.fixed) { quads[i] = Graphics::createMesh(mo); }
                    else {   // 다른 칸의 내용으로 만들고 제 내용으로 고침
                        Vtx other[4];
                        MeshCreationOptions first = quadOptions(i + 1, other);
                        first.fixed = false;
                        quads[i] = Graphics::createMesh(first);
                        if (!quads[i] || !quads[i].updateRange(q, 0, 4, nullptr, 0, 0)) { return report("updatable mesh"); }
                    }
                    if (!sets[i] || !quads[i]) { return report("set, mesh"); }
                }
                return true;
            }

            static bool report(const char* what) {
                YR_LOG("[devicerecreate] %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return false;
            }

            Step step = Step::BEFORE;
            uint32_t waited = 0, checks = 0, failed = 0;
            uint32_t lost = 0, restored = 0, seen = 1;
            int64_t lostFrame = -1;
            bool captured = false, requested = false, rebuilt = false;
            Array<uint8_t> before, after;
            Array<uint8_t>* reading = nullptr;
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
            AssetManager assets{ 0 };   // 스레드 없는 웹 빌드: 주문 자리에서 바로
#else
            AssetManager assets{ 1 };
#endif
            AssetRef<Texture> textures[2];
            const Texture* address[2]{};
            RenderPass pass;
            CopyTarget copy;
            ShaderModule vert, frag;
            Sampler nearest;
            Pipeline pipe, keepPipe;
            UniformBuffer fixedColor, updatedColor;
            Texture small, big, assetCopy;
            Array<uint8_t> texels;
            ShaderResourceSet sets[CELLS], updatedSet;
            Mesh quads[CELLS];
#if defined(YR_LIGHT2D)
            Lighting2D lighting;
#endif
            UniquePtr<PassGraph> cells;
            UniquePtr<PresentGraph> screen;
        };
    }

    GpuTestBlock* createDeviceRecreateBlock() { return new DeviceRecreateBlock; }
}
