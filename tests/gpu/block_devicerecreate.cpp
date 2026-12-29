// devicerecreate 블록(spec-62 2·3단계): DeviceLostPolicy::RECREATE 와 애셋 관리자의 AssetDeviceLostMode::RELOAD, 제자리 되살리기.
//   잃기 전   애셋 관리자로 읽은 텍스처 둘(k/uastc·k/raw — ktx2 블록의 팩)을 오프스크린에 나란히 그려 읽어 둠. 화면 노드도 돎.
//   잃음 1    같은 tick 에(webgl 은 WEBGL_lose_context 로 진짜 잃고 브라우저가 되살린 뒤의 tick 에, webgpu 는 디바이스를 없애 진짜로 잃고 새 디바이스 응답이 온 뒤의 tick 에) onDeviceLost → 디바이스 다시 만들기 → 애셋 다시 읽기 → 앱의 onDeviceRestored(우선순위 0). 그 안에서 텍스처 핸들은
//             주소 그대로 새 내용이고, 앱이 타깃(렌더 패스)만 다시 만들고 옛 파이프라인·세트·메시 핸들로 그린 그림이 잃기 전과 바이트로
//             같아야 함. 화면은 다시 READY. 왼쪽 둘은 애셋 텍스처 세트(관리자가 채움), 오른쪽 둘은 유니폼 버퍼 둘(고정·갱신) + 텍스처:
//             하나는 작은 텍스처(엔진이 되살림), 하나는 큰 텍스처(앱이 Texture::recreate). 메시는 갱신 가능(엔진)과 고정(앱이 Mesh::recreate)을
//             번갈아 쓰고, 다시 채우기는 복사한 핸들로 함. 갱신 가능 버퍼·메시는 만든 뒤 고친 내용이 남아야 함.
//             그 위에 얹은 UI(문서 → 스타일 → 아틀라스 → 텍스처, 문서 → 글꼴)는 앱이 Root 를 다시 짓지 않아도 같은 그림이어야 함: 관리자는
//             텍스처·글꼴만 다시 읽고, 글을 빌려준 문서·스타일·아틀라스는 그대로 둠(enableReload 로 쓰는 쪽을 알아도). 클래스를 뺐다 넣어
//             속성을 처음부터 다시 풂.
//   잃음 2~4  되살리자마자 잃기를 세 번 더: 두 번은 되살리고 세 번째는 그만둠(디바이스 없이 남고, 앱은 정상 종료).
//   그만둔 뒤 몇 tick 더 돎(앱 요청 E42): 매 tick 움직이는 2D·3D 장면(항목마다 DYNAMIC·SEMI 하나씩)이 계속 갱신되고, 잃은 디바이스의 버퍼·메시·
//             텍스처·머티리얼 값을 고치면 알림 없이 false 와 DEVICE_LOST. 처음부터 끝까지 디버그 알림 수가 처음과 같아야 함.
// 저장 버퍼·컴퓨트를 쓰지 않아 gles3 도 돕니다. 흉내가 없는 빌드(NDEBUG)·백엔드는 notImplemented 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_device_lost.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/core/yr_transform.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_unlit.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"
#if defined(YR_LIGHT2D)
#include "../../src/scene/yr_light2d.h"
#endif
#include "ktx2_vert_yrsh.h"
#include "ktx2_2d_frag_yrsh.h"
#include "devicekeep_frag_yrsh.h"
#include "yr_gputest_ktx2_yrpack.h"
#include "yr_gputest_textarea_yrpack.h"
#include "yr_gputest_ui_yrpack.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t CELL = 64, CELLS = 4, W = CELL * CELLS, H = CELL;
        constexpr uint32_t BIG = 32;           // 앱이 다시 채우는 텍스처 한 변(256 바이트보다 큼)
        constexpr uint32_t LOSE_AT = 6;        // 틀이 찍기를 끝내고(--frames 3) 그 읽기도 받은 뒤
        constexpr Duration WAIT_LIMIT = Duration::s(5);   // 다음 일을 기다리는 한도. 화면 노드가 없어 tick 이 헛돌므로 tick 수가 아니라 시각으로
        const char* const PATHS[2] = { "k/uastc", "k/raw" };

        // icon 은 (8, 8) 16×16(왼쪽 반 자홍), label 은 (200, 8) 48×24 검은 바탕에 흰 비트맵 글자
        const char* const UI_DOC =
            "<ui reference=\"256 64\" style=\"dr/style\">\n"
            "  <box id=\"hud\" class=\"hud\" width=\"fill\" height=\"fill\">\n"
            "    <box id=\"icon\" class=\"icon\" width=\"16\" height=\"16\" margin=\"8\"/>\n"
            "    <text id=\"label\" class=\"label\" font=\"ta/mono\" font-mode=\"bitmap\" font-size=\"16\" text=\"Ag\"\n"
            "          width=\"48\" height=\"24\" anchor=\"top-right\" margin=\"8\"/>\n"
            "  </box>\n"
            "</ui>\n";
        const char* const UI_STYLE =
            "<style>\n"
            "  <rule select=\".icon\" image=\"dr/atlas#icon\" tint=\"#ffffff\"/>\n"
            "  <rule select=\".label\" background=\"#000000\" text-color=\"#ffffff\"/>\n"
            "</style>\n";
        const char* const UI_ATLAS =
            "<atlas texture=\"u/atlas.tex\">\n"
            "  <region name=\"icon\" rect=\"32 0 16 16\"/>\n"
            "</atlas>\n";

        class DeviceRecreateBlock final : public GpuTestBlock, public PassRecorder, public DeviceListener {
        public:
            DeviceRecreateBlock() : DeviceListener(0) {}
            ~DeviceRecreateBlock() override {
                if (node2D) { view2D.removeTarget(node2D.get()); }
                if (node3D) { view3D.removeTarget(node3D.get()); }
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::NOTIFY);
            }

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
                assets.enableReload();
                assets.addLoader<Texture>();
                for (uint32_t i = 0; i < 2; ++i) {
                    AssetReceipt<Texture> slot;
                    assets.order<Texture>(PATHS[i], &slot);
                    assets.wait(slot.order());
                    textures[i] = slot.ref();
                    if (!textures[i]) { YR_LOG("[devicerecreate] %s: result %u detail %u\n", PATHS[i], unsigned(slot.result()), slot.detail()); return false; }
                    address[i] = textures[i].get();
                }
                if (!build() || !buildUi() || !buildScenes()) { return false; }
#if defined(YR_LIGHT2D)
                if (!lighting.create() || !lighting.setShadowMode(Shadow2DMode::REFERENCE)) { return report("Lighting2D"); }
#endif
                cells.reset(new PassGraph(pass));
                cells->setRecorder(this);
                screen.reset(new PresentGraph(Window::getMainWindow()));
                alertsBefore = debugAlertCount();
                waitStart = TimePoint::now();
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
                // 웹은 브라우저가 되살려 주거나 새 디바이스를 주는 뒤의 tick 에
                if (std::strcmp(backendName(), "webgl") != 0 && std::strcmp(backendName(), "webgpu") != 0) { expect(lostFrame == int64_t(Context::frameSN), "the device came back in the tick of the loss"); }
                expect(Graphics::isDeviceReady(), "isDeviceReady inside onDeviceRestored");
                expect(textures[0].get() == address[0] && textures[1].get() == address[1], "asset handles keep their address");
                expect(!detail::isLostObject(textures[0]->get()) && !detail::isLostObject(assetCopy.get()), "a copied handle of an asset texture is alive");
                expect(document.get() == documentAddress && hud->type() == "box" && hud->id() == "hud" && root.find("label") == label
                    && label->type() == "text", "the document of the living ui::Root is untouched");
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
                if (rebuilt) {
                    cells->setPass(pass);
                    node2D->setPass(pass2D);
                    node3D->setPass(pass3D);
                }
            }

            void update(uint32_t frame) override {
#ifdef NDEBUG
                (void)frame;
#else
                ++waited;
                if (step != Step::DONE && TimePoint::now() - waitStart > WAIT_LIMIT) {
                    YR_LOG("[devicerecreate] step %u lost %u restored %u\n", unsigned(step), lost, restored);
                    expect(false, "the next step arrived in time");
                    step = Step::DONE;
                }
                runScenes();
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
                        hud->removeClass("hud");   // 하위까지 속성을 다시 풂(글 비교·아틀라스·글꼴 찾기)
                        root.update();
                        hud->addClass("hud");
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
                        const uint8_t* icon = before.data() + (16 * W + 11) * 4;
                        expect(icon[0] == 220 && icon[1] == 40 && icon[2] == 200, "the atlas icon was drawn");
                        uint32_t ink = 0, paper = 0;
                        for (uint32_t y = 8; y < 32; ++y) {
                            for (uint32_t x = 200; x < 248; ++x) {
                                const uint8_t* px = before.data() + (y * W + x) * 4;
                                if (px[0] > 128 && px[0] == px[1] && px[1] == px[2]) { ++ink; }
                                if (px[0] == 0 && px[1] == 0 && px[2] == 0) { ++paper; }
                            }
                        }
                        expect(ink > 20 && paper > 48 * 24 / 2, "the label was drawn");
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
                        next(Step::GAVE_UP);
                        return;
                    case Step::GAVE_UP: {
                        if (waited == 1) {
                            const float value[4] = {};
                            const uint8_t texel[4] = {};
                            Vtx q[4];
                            quadOptions(0, q);
                            expect(!updatedColor.update(value) && Graphics::lastResult() == GfxResult::DEVICE_LOST, "UniformBuffer::update on a lost device");
                            expect(!updatedColor.updateRange(value, 0, 1) && Graphics::lastResult() == GfxResult::DEVICE_LOST, "UniformBuffer::updateRange on a lost device");
                            expect(!quads[0].updateRange(q, 0, 4, nullptr, 0, 0) && Graphics::lastResult() == GfxResult::DEVICE_LOST, "Mesh::updateRange on a lost device");
                            expect(!small.updateRegion(texel, 0, 0, 0, 0, 1, 1) && Graphics::lastResult() == GfxResult::DEVICE_LOST, "Texture::updateRegion on a lost device");
                            expect(!unlit.setColor(vec4(1, 0, 0, 1)) && Graphics::lastResult() == GfxResult::DEVICE_LOST, "a material value on a lost device");
                        }
                        if (waited < 5) { return; }
                        expect(debugAlertCount() == alertsBefore, "no debug alert through the losses");
                        next(Step::DONE);
                        return;
                    }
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
                uiRenderer.record(p, uiList);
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
            enum class Step : uint8_t { BEFORE, RESTORING, AFTER, QUICK, GAVE_UP, DONE };
            struct Vtx { float clip[4]; float uv[2]; };

            void next(Step s) {
                step = s;
                waited = 0;
                waitStart = TimePoint::now();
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
                root.update();
                root.buildDrawList(&uiList);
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
                if (!copy) { return report("copy target"); }
                ro.color[0].copySource = false;
                pass2D = Graphics::createRenderPass(ro);
                ro.depth.format = TextureFormat::D32_FLOAT;
                pass3D = Graphics::createRenderPass(ro);
                return (pass2D && pass3D) || report("scene passes");
            }

            /// 매 tick 움직이는 2D·3D 장면. 그림은 보지 않습니다(잃은 동안의 올리기가 목적).
            bool buildScenes() {
                if (!shapePipe.create() || !shapeMat.create(shapePipe) || !unlitPipe.create() || !unlit.create(unlitPipe, UnlitMode::SOLID)) { return report("scene materials"); }
                static const float tri[3][5] = { { -1, -1, 5, 0, 0 }, { 0, 1, 5, 0, 1 }, { 1, -1, 5, 1, 0 } };
                MeshCreationOptions mo;
                mo.vertices = tri;
                mo.vertexCount = 3;
                mo.vertexStride = sizeof(tri[0]);
                mo.fixed = false;
                SceneGeometry g;
                g.mesh = Graphics::createMesh(mo);
                g.count = 3;
                if (!g.mesh) { return report("scene mesh"); }
                const SdfShape shape = SdfShape::rect(vec2(0, 0), vec2(8, 8), 0xFFFFFFFFu);
                const SceneMotion motions[2] = { SceneMotion::DYNAMIC, SceneMotion::SEMI };
                bool ok = true;
                for (uint32_t i = 0; i < 2; ++i) {
                    ok = ok && shapes[i].setShapes(&shape, 1) && shapes[i].item.setMotion(motions[i]) && solids[i].setMotion(motions[i])
                        && solids[i].setLocalAABB(AABB3D(vec4(-1, -1, 4, 0), vec4(1, 1, 6, 0)));
                    shapes[i].item.setMaterial(&shapeMat);
                    shapes[i].item.source.attachTo(&moves2D[i]);
                    solids[i].setGeometry(g);
                    solids[i].setMaterial(&unlit);
                    solids[i].source.attachTo(&moves3D[i]);
                    ok = ok && scene2D.add(&shapes[i].item) && scene3D.add(&solids[i]);
                }
                node2D.reset(new PassGraph(pass2D));
                node3D.reset(new PassGraph(pass3D));
                view3D.setPerspective(1.0f, 0.1f, 50.0f);
                ok = ok && view2D.addScene(&scene2D) && view2D.addTarget(node2D.get(), 0, &shapePipe.pass(), 1) && view3D.addScene(&scene3D)
                    && view3D.addTarget(node3D.get(), 0, unlitPipe.passes(), UnlitPipeline::PASS_COUNT);
                return ok || report("scenes");
            }

            void runScenes() {
                const float t = float(++sceneTicks % 32);
                for (uint32_t i = 0; i < 2; ++i) {
                    moves2D[i].setLocalPosition(vec2(16 + t, 16 + 24 * float(i)));
                    moves3D[i].setLocalPosition(vec3(t * 0.01f, float(i), 0));
                }
                node2D->run(uint64_t(Context::frameSN));
                node3D->run(uint64_t(Context::frameSN));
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

            /// 문서·스타일·아틀라스(메모리 팩)와 글꼴·아틀라스 텍스처(ui·textarea 블록의 팩)로 지은 UI. 되살린 뒤 다시 짓지 않습니다.
            bool buildUi() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    static Array<uint8_t> pack;
                    const char* names[3] = { "dr/menu", "dr/style", "dr/atlas" };   // 형식 번호 순
                    const AssetType types[3] = { AssetType::UI_DOCUMENT, AssetType::UI_STYLE, AssetType::UI_ATLAS };
                    const char* texts[3] = { UI_DOC, UI_STYLE, UI_ATLAS };
                    String chars("dr", 3);   // 묶음 이름 "dr" + NUL
                    uint32_t nameAt[3];
                    size_t raw = 0;
                    for (int i = 0; i < 3; ++i) {
                        nameAt[i] = uint32_t(chars.size());
                        chars.append(names[i]);
                        chars.pushBack('\0');
                        raw += std::strlen(texts[i]);
                    }
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 3 * sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    pack.assign(dataAt + raw, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 3, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                    PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                    size_t at = 0, off = 0;
                    std::memcpy(pack.data() + at, &h, sizeof(h)); at += sizeof(h);
                    std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                    std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                    for (int i = 0; i < 3; ++i) {
                        const size_t n = std::strlen(texts[i]);
                        const PackEntry e{ types[i], nameAt[i], uint32_t(std::strlen(names[i])), 0, off, n };
                        std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                        std::memcpy(pack.data() + dataAt + off, texts[i], n);
                        off += n;
                    }
                    std::memcpy(pack.data() + at, chars.data(), chars.size());
                    if (!attachAssetPack(yr_gputest_ui_yrpack, yr_gputest_ui_yrpack_size)
                        || !attachAssetPack(yr_gputest_textarea_yrpack, yr_gputest_textarea_yrpack_size) || !attachAssetPack(pack.data(), pack.size())) {
                        YR_LOG("[devicerecreate] attachAssetPack ui (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
                assets.addLoader<Font>();
                assets.addLoader<ui::Atlas>();
                assets.addLoader<ui::StyleSheet>();
                assets.addLoader<ui::Document>();
                AssetReceipt<ui::Document> slot;
                assets.order<ui::Document>("dr/menu", &slot);
                assets.wait(slot.order());
                document = slot.ref();
                if (!document) { YR_LOG("[devicerecreate] document: result %u detail %u\n", unsigned(slot.result()), slot.detail()); return false; }
                documentAddress = document.get();
                if (!uiRenderer.create()) { return report("ui renderer"); }
                if (root.build(document) != ui::Root::Result::OK) { return report("ui root"); }
                root.setTarget(ui::Rect{ 0, 0, float(W), float(H) });
                hud = root.find("hud");
                label = root.find("label");
                return (hud && label) || report("ui elements");
            }

            static bool report(const char* what) {
                YR_LOG("[devicerecreate] %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return false;
            }

            Step step = Step::BEFORE;
            TimePoint waitStart;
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
            AssetRef<ui::Document> document;
            const ui::Document* documentAddress = nullptr;
            ui::Renderer uiRenderer;
            ui::DrawList uiList;
            ui::Root root;
            ui::Element* hud = nullptr;
            ui::Element* label = nullptr;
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
            uint32_t sceneTicks = 0, alertsBefore = 0;
            RenderPass pass2D, pass3D;
            SpritePipeline shapePipe;
            UnlitPipeline unlitPipe;
            ShapeMaterial shapeMat;
            UnlitMaterial unlit;
            Transform2D<Affine::TRANSLATE> moves2D[2];
            Transform3D<Affine::TRANSLATE> moves3D[2];
            ShapeRenderer shapes[2];
            RenderItem3D<> solids[2];
            Scene2D<> scene2D;
            Scene3D<> scene3D;
            View2D view2D;
            View3D view3D;
            UniquePtr<PassGraph> node2D, node3D;
            UniquePtr<PassGraph> cells;
            UniquePtr<PresentGraph> screen;
        };
    }

    GpuTestBlock* createDeviceRecreateBlock() { return new DeviceRecreateBlock; }
}
