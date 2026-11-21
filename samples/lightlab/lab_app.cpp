#include "lab_app.h"
#include "lab_camera.h"
#include "lab_material.h"
#include "lightlab_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_debug_param.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_mesh_asset.h"
#include "../../src/core/yr_model_asset.h"
#include "../../src/core/yr_pipeline_descriptor.h"
#include "../../src/core/yr_stage.h"
#include "../../src/core/yr_stage_record.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_string.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/math/yr_projection.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_debug_param.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr::lab {

    namespace {
        struct Args {
            int width = 1280, height = 720;
            bool hidden = false;
            uint32_t frames = 0;   // 0 = 손으로 닫을 때까지
            String error;
        };
        Args gArgs;
        int gExit = 0;

        constexpr float DEG = 0.0174532925f;
        constexpr float Z_NEAR = 0.1f;
        constexpr uint32_t ATLAS = 2048, CELL = 1024;   // 그림자 아틀라스: 1024 칸 셋(방향광 CSM 3)
        constexpr uint32_t CASCADES = 3;
        constexpr float SHADOW_FAR = 40.0f;
        constexpr float NORMAL_OFFSET = 0.02f;
        constexpr uint32_t RETIRE_TICKS = 4;   // 갈아 끼운 노드를 지우기 전까지 기다리는 tick(앞 프레임이 아직 쓸 수 있음)

        /// 실험장 본체. 렌더 트리거(PRIORITY_RENDER) 앞에 돌며 입력·카메라·그림자 칸·UI 를 맞추고, 화면 노드의 기록(톤 매핑 뒤 UI)을 맡습니다.
        class LabApp final : public Updatee, public PassRecorder {
        public:
            LabApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                // 끝낼 때(창을 닫은 다음 tick, Graphics::free 전) GPU 자원을 놓고 스스로 지웁니다.
                Context::callOnTerminate([this] {
                    release();
                    delete this;
                });
            }

        private:
            enum class Drag { NONE, FLY, ORBIT, PAN };

            // ---- 애셋·장면 ----
            UniquePtr<AssetManager> assets;
            AssetRef<PipelineDescriptor> litDescriptor;
            LitPipeline lit;
            LabMaterialContext materialContext;
            Scene3D<> scene;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            SceneLight<>* sun = nullptr;
            Transform3D<>* sunT = nullptr;
            // ---- 보기·노드 ----
            View3D view;
            Transform3D<> cameraT;
            LabCamera camera;
            float fovY = 1.0f;
            UniquePtr<PresentGraph> present;
            ToneMapper tone;
            UniquePtr<PassGraph> hdrNode;
            Texture hdrTex;
            uint32_t hdrWidth = 0, hdrHeight = 0;
            struct Retired { UniquePtr<PassGraph> node; uint32_t ticks; };
            Array<Retired> retired;
            // ---- 그림자(방향광 CSM) ----
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            Texture atlasTex;
            View3D cascadeView[CASCADES];
            Transform3D<> cascadeT[CASCADES];
            float splits[CASCADES] = {};
            // ---- UI ----
            ui::Registry uiRegistry = ui::Registry::builtin();
            AssetRef<ui::Document> document;
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            DebugParamView paramView;
            ui::Element* panel = nullptr;
            ui::Text* overlay = nullptr;
            String overlayText;
            bool panelVisible = true;
            bool vsync = true;   // 엔진 기본(setVSync 의 처음 값, yr_gfx.h)
            // ---- 입력 ----
            Drag drag = Drag::NONE;
            vec2 lastCursor{ 0, 0 };
            TimePoint lastTick;
            // ---- 흐름 ----
            bool ready = false;
            bool failed = false;
            uint32_t frame = 0;
            uint32_t recordWidth = 0, recordHeight = 0;   // 화면 패스 크기(record 가 봄)

            void fail(const char* what) {
                LOGERROR("[lightlab] setup failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                paramView.detach();
                if (present) { present->setRecorder(nullptr); }
                tone.clearTarget();
                if (hdrNode) { view.removeTarget(hdrNode.get()); }
                atlas.clearTarget();
                present.reset();
                hdrNode.reset();
                retired.clear();
                stage.unload();
            }

            bool setup() {
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(lightlab_yrpack, lightlab_yrpack_size)) {
                    LOGERROR("[lightlab] attachAssetPack reason", unsigned(lastAssetReason()));
                    fail("pack");
                    return false;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                assets->addLoader<MeshAsset>();
                assets->addLoader<ModelAsset>();
                assets->addLoader<PipelineDescriptor>();
                assets->addLoader<StageRecord>();
                {
                    AssetReceipt<PipelineDescriptor> slot;
                    assets->order<PipelineDescriptor>("lab/lit", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<PipelineDescriptor>::Status::RECEIVED) { fail("lit descriptor"); return false; }
                    litDescriptor = slot.ref();
                }
                // ① 의 길: forward·HDR·그림자 맵(CSM) → 톤 매핑. 길 스위치는 ② 에서.
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT)) { fail("LitPipeline"); return false; }
                materialContext.lit = &lit;
                materialContext.descriptor = litDescriptor.get();
                if (!assets->addLoader<LabMaterial>(&materialContext) || !stageContext.registerParts<LabMaterial>(registry)) { fail("stage loaders"); return false; }
                if (!stage.loadSync(*assets, "lab/lab.yrstage", registry) || stage.failures() != 0) {
                    LOGERROR("[lightlab] stage state", unsigned(stage.state()), "failures", stage.failures(), "reason", unsigned(stage.lastReason()),
                             "result", unsigned(stage.loadResult()), "detail", stage.loadDetail());
                    fail("stage");
                    return false;
                }
                {
                    const auto c = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                    const auto st = stage.find(StageKey("sun")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                    const auto sl = stage.find(StageKey("sun")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                    if (!c || !c->transform || !st || !st->transform || !sl || !sl->light) { fail("stage camera or sun"); return false; }
                    camera.setHome(c->transform->getLocalPosition(), c->transform->getLocalRotation(), 6.0f);
                    fovY = c->fovY;
                    sunT = st->transform;
                    sun = sl->light;
                    const StageSceneContext::Stats ss = stageContext.stats();
                    LOGWITH("[lightlab] stage items", ss.itemsRegistered, "lights", ss.lightsRegistered);
                }
                scene.setAmbient(vec3(0.10f, 0.11f, 0.13f), vec3(0.04f, 0.035f, 0.03f));
                view.addScene(&scene);
                view.camera.attachTo(&cameraT);
                view.setPerspective(fovY, Z_NEAR, INFINITY);
                camera.apply(&cameraT);
                // 그림자 아틀라스: 깊이만, 셰이더가 읽음
                {
                    RenderPassCreationOptions ao;
                    ao.width = ATLAS; ao.height = ATLAS;
                    ao.depth.format = TextureFormat::D32_FLOAT;
                    ao.depth.sampledAfter = true;
                    ao.depth.store = StoreOp::STORE;
                    RenderPass ap = Graphics::createRenderPass(ao);
                    if (!ap) { fail("atlas pass"); return false; }
                    atlasNode.setPass(ap);
                    atlasTex = atlasNode.getPass().depthTarget();
                    const ScenePass sk = lit.shadow();
                    bool ok = atlas.setTarget(&atlasNode, 1, &sk, 1);
                    for (uint32_t i = 0; i < CASCADES; ++i) {
                        cascadeView[i].addScene(&scene);
                        cascadeView[i].setLightsEnabled(false);
                        cascadeView[i].camera.attachTo(&cascadeT[i]);
                        ok = ok && atlas.addView(&cascadeView[i], 10 + int(i), float((i % 2) * CELL), float((i / 2) * CELL), float(CELL), float(CELL));
                    }
                    ok = ok && csmSplits(Z_NEAR, SHADOW_FAR, 0.7f, CASCADES, splits);
                    if (!ok) { fail("shadow atlas"); return false; }
                    view.setShadowAtlas(&atlasTex);
                }
                // 화면: 톤 매핑을 화면 노드에 걸고(파이프라인 캐시를 tone 이 채움) 기록은 이것이 맡아 톤 매핑 뒤 UI 를 그립니다.
                present = makeUnique<PresentGraph>(Window::getMainWindow());
                {
                    RenderPassCreationOptions o;
                    o.color[0].clear[3] = 1.0f;
                    present->setPassOptions(o);
                }
                if (!tone.create() || !tone.setTarget(present.get(), 0)) { fail("tone mapper"); return false; }
                present->setRecorder(this);
                // UI
                {
                    AssetReceipt<ui::Document> slot;
                    assets->order<ui::Document>("lab/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                        LOGERROR("[lightlab] ui document result", unsigned(slot.result()), "detail", slot.detail());
                        fail("ui document");
                        return false;
                    }
                    document = slot.ref();
                    if (root.build(document, uiRegistry) != ui::Root::Result::OK) { fail("ui build"); return false; }
                    input.add(&root);
                    panel = root.find("panel");
                    overlay = dynamic_cast<ui::Text*>(root.find("overlay"));
                    ui::Element* box = root.find("debug");
                    if (!panel || !overlay || !box) { fail("ui elements"); return false; }
                    if (!paramView.attach(box)) { fail("debug param view (YR_DEBUG_PARAM 0?)"); return false; }
                }
                lastCursor = Window::getMainWindow().cursorPos();
                lastTick = TimePoint::now();
                LOGWITH("[lightlab] ready backend", backendName());
                return true;
            }

            /// 화면 크기에 맞춰 HDR 노드를 (다시) 만듭니다. 옛 노드는 몇 tick 묵혀 지웁니다.
            bool resize(uint32_t w, uint32_t h) {
                RenderPassCreationOptions o;
                o.width = w;
                o.height = h;
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                o.color[0].clear[0] = 0.02f; o.color[0].clear[1] = 0.025f; o.color[0].clear[2] = 0.035f; o.color[0].clear[3] = 1.0f;
                o.color[0].sampledAfter = true;
                o.depth.format = TextureFormat::D32_FLOAT;
                RenderPass pass = Graphics::createRenderPass(o);
                if (!pass) {
                    LOGERROR("[lightlab] hdr pass", w, h, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                UniquePtr<PassGraph> fresh = makeUnique<PassGraph>(pass);
                if (hdrNode) { view.removeTarget(hdrNode.get()); }
                if (!view.addTarget(fresh.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) {
                    LOGERROR("[lightlab] hdr addTarget");
                    if (hdrNode) { view.addTarget(hdrNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT); }
                    return false;
                }
                fresh->setPredecessor(-5, &atlasNode);   // 아틀라스를 그린 뒤 읽음
                present->setPredecessor(1, fresh.get());
                hdrTex = fresh->getPass().colorTarget(0);
                tone.setSource(&hdrTex);
                if (hdrNode) { retired.pushBack({ std::move(hdrNode), RETIRE_TICKS }); }
                hdrNode = std::move(fresh);
                hdrWidth = w;
                hdrHeight = h;
                return true;
            }

            /// 방향광 캐스케이드: 카메라를 따라 칸마다 그림자 보기·빛의 칸을 다시 셉니다.
            void cascades() {
                const cmat4 cam = cameraT.getGlobalTransform();
                const vec3 dir = sunT->getLocalRotation().rotate(vec3(0, 0, 1));
                ShadowSlot slots[CASCADES];
                float near = Z_NEAR;
                for (uint32_t i = 0; i < CASCADES; ++i) {
                    CsmCascade c;
                    if (!csmCascade(cam, fovY, float(hdrWidth) / float(hdrHeight), dir, near, splits[i], CELL, &c)) { return; }
                    cascadeT[i].setLocalPosition(c.position);
                    cascadeT[i].setLocalRotation(c.rotation);
                    cascadeView[i].setProjectionMatrix(c.projection);
                    slots[i].viewProj = c.viewProj;
                    slots[i].rect = vec4(float((i % 2) * CELL) / ATLAS, float((i / 2) * CELL) / ATLAS, float(CELL) / ATLAS, float(CELL) / ATLAS);
                    slots[i].splitFar = splits[i];
                    near = splits[i];
                }
                sun->setShadow(slots, CASCADES, NORMAL_OFFSET, 1.0f);
            }

            /// 카메라 입력(축 4, PC·web). 조절 판 위에서 시작한 누름과 입력칸 글쓰기는 카메라로 가지 않습니다.
            void cameraInput(Window& w, float seconds) {
                const vec2 cursor = w.cursorPos();
                const vec2 d = cursor - lastCursor;
                lastCursor = cursor;
                const ui::Rect pr = panel->rect();
                const bool overPanel = panelVisible && cursor.x >= pr.x && cursor.x < pr.x + pr.width && cursor.y >= pr.y && cursor.y < pr.y + pr.height;
                const bool typing = dynamic_cast<ui::TextField*>(root.focus()) != nullptr;
                const bool alt = w.isKeyDown(Key::LEFT_ALT) || w.isKeyDown(Key::RIGHT_ALT);
                // 끌기 시작·끝
                if (drag == Drag::NONE && !overPanel) {
                    // 가운데 = 둘러보기(날기), 오른쪽 = 화면 이동(사용자 2026-11-21 — 처음 꼴에서 둘을 맞바꿈)
                    if (w.isKeyDownNow(MouseButton::MIDDLE)) { drag = Drag::FLY; }
                    else if (w.isKeyDownNow(MouseButton::LEFT) && alt) { drag = Drag::ORBIT; }
                    else if (w.isKeyDownNow(MouseButton::RIGHT)) { drag = Drag::PAN; }
                }
                if ((drag == Drag::FLY && !w.isKeyDown(MouseButton::MIDDLE)) || (drag == Drag::ORBIT && !w.isKeyDown(MouseButton::LEFT)) ||
                    (drag == Drag::PAN && !w.isKeyDown(MouseButton::RIGHT))) {
                    drag = Drag::NONE;
                }
                if (drag == Drag::FLY) {
                    camera.look(d.x, d.y);
                    vec3 move(0, 0, 0);
                    if (w.isKeyDown(Key::W)) { move.z += 1; }
                    if (w.isKeyDown(Key::S)) { move.z -= 1; }
                    if (w.isKeyDown(Key::D)) { move.x += 1; }
                    if (w.isKeyDown(Key::A)) { move.x -= 1; }
                    if (w.isKeyDown(Key::E)) { move.y += 1; }
                    if (w.isKeyDown(Key::Q)) { move.y -= 1; }
                    const bool fast = w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT);
                    camera.fly(move, seconds * (fast ? 4.0f : 1.0f));
                }
                else if (drag == Drag::ORBIT) { camera.orbit(d.x, d.y); }
                else if (drag == Drag::PAN) { camera.pan(d.x, d.y, camera.worldPerPixel(fovY, float(hdrHeight))); }
                const vec2 wheel = w.scroll();
                if (wheel.y != 0.0f && (!overPanel || drag != Drag::NONE)) {
                    if (drag == Drag::FLY) {
                        camera.changeFlySpeed(wheel.y);
                        const float s = camera.state().flySpeed;
                        DebugParam::request<Ranged<float>>("config/fly_speed", { LabCamera::MIN_FLY_SPEED, LabCamera::MAX_FLY_SPEED, s, 0.0f });
                    }
                    else { camera.dolly(wheel.y); }
                }
                if (!typing && w.isKeyDownNow(Key::R)) { camera.reset(); }
                if (!typing && w.isKeyDownNow(Key::V)) {   // vsync 켬/끔(사용자 2026-11-21)
                    vsync = !vsync;
                    setVSync(w, vsync);
                }
                if (!typing && w.isKeyDownNow(Key::TAB)) {
                    panelVisible = !panelVisible;
                    panel->setProperty("visible", panelVisible ? "true" : "false");
                }
            }

            /// 손잡이(축 4 — 속도·FOV·되돌리기). 경로는 config/<이름>(사용자 2026-11-21).
            void params() {
                const float fovDeg = DebugParam::get<Ranged<float>, UiSlider>("config/fov", { 30.0f, 110.0f, fovY / DEG, 1.0f }, 10).val;
                const float f = fovDeg * DEG;
                if (f != fovY && std::isfinite(f)) {
                    fovY = f;
                    view.setPerspective(fovY, Z_NEAR, INFINITY);
                }
                const float speed = DebugParam::get<Ranged<float>, UiSlider>("config/fly_speed",
                    { LabCamera::MIN_FLY_SPEED, LabCamera::MAX_FLY_SPEED, camera.state().flySpeed, 0.0f }, 11).val;
                camera.setFlySpeed(speed);
                if (DebugParam::popTrigger("config/camera_reset", 12)) { camera.reset(); }
            }

            void updateOverlay() {
                // 한 줄: 백엔드·해상도·vsync | fps·평균 프레임 시간(대기 뺌)·대기·최대·백분위 90·99(최근 1 초 창)·펜스(잰 백엔드만) | 길
                const FrameStats fs = Context::frameStats();
                char fence[48] = "";
                if (fs.fenceWaitTime.nanoseconds() >= 0) { std::snprintf(fence, sizeof(fence), ", fence %.2f", fs.fenceWaitTime.nanoseconds() / 1e6); }
                char line[320];
                std::snprintf(line, sizeof(line), "%s %ux%u vsync %s | %.1f fps %.2f ms (wait %.2f, max %.2f, p90 %.2f, p99 %.2f%s) | forward HDR shadow_map",
                    backendName(), hdrWidth, hdrHeight, vsync ? "on" : "off", fs.fps, fs.frameTime.nanoseconds() / 1e6, fs.waitTime.nanoseconds() / 1e6,
                    fs.maxFrameTime.nanoseconds() / 1e6, fs.p90FrameTime.nanoseconds() / 1e6, fs.p99FrameTime.nanoseconds() / 1e6, fence);
                if (overlayText.view() != StringView(line)) {
                    overlayText = line;
                    overlay->setText(overlayText.view());
                }
            }

            void update(Duration) override {
                if (failed) { return; }
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[lightlab]", gArgs.error);
                        gExit = 1;
                        failed = true;
                        w.close();
                        return;
                    }
                    // WebGPU 는 디바이스가 비동기로 옴 — 화면 패스 꼴이 보일 때까지 기다림
                    if (!setup()) { return; }
                    ready = true;
                }
                for (size_t i = 0; i < retired.size();) {
                    if (--retired[i].ticks == 0) { retired.erase(retired.begin() + i); }
                    else { ++i; }
                }
                // 크기: 화면 패스를 한 번 그린 뒤엔 그 크기, 그 전엔 창 크기
                uint32_t pw = recordWidth, ph = recordHeight;
                if (pw == 0 || ph == 0) {
                    int iw = 0, ih = 0;
                    w.getSize(&iw, &ih);
                    pw = uint32_t(iw > 0 ? iw : 0);
                    ph = uint32_t(ih > 0 ? ih : 0);
                }
                if (pw > 0 && ph > 0 && (pw != hdrWidth || ph != hdrHeight)) { resize(pw, ph); }
                if (!hdrNode) { return; }
                const TimePoint now = TimePoint::now();
                float seconds = float((now - lastTick).nanoseconds() / 1e9);
                lastTick = now;
                if (seconds > 0.1f) { seconds = 0.1f; }
                params();
                cameraInput(w, seconds);
                camera.apply(&cameraT);
                cascades();
                updateOverlay();
                paramView.update();
                root.setTarget(ui::Rect{ 0, 0, float(hdrWidth), float(hdrHeight) });
                root.update();
                input.feed(w);
                root.update();
                root.buildDrawList(&list);
                ++frame;
                if (gArgs.frames > 0 && frame >= gArgs.frames) {
                    LOGWITH("[lightlab] frames", frame, "backend", backendName(), "alerts", debugAlertCount());
                    w.close();
                }
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                tone.record(pass);
                renderer.record(pass, list);
            }
        };
    }

    WindowCreationOptions LightLab::windowOptions(int argc, char** argv) {
        WindowCreationOptions o;
        Args& a = gArgs;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") { a.hidden = true; }
            else if (s == "--size" && i + 1 < argc) {
                unsigned w = 0, h = 0;
                char tail = 0;
                if (std::sscanf(argv[++i], "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192) { a.error = String("bad --size ") + argv[i]; }
                else { a.width = int(w); a.height = int(h); }
            }
            else if (s == "--frames" && i + 1 < argc) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(argv[++i], &end, 10);
                if (end == argv[i] || *end || n == 0 || n > 1000000) { a.error = String("bad --frames ") + argv[i]; }
                else { a.frames = uint32_t(n); }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "lightlab (%s)", backendName());
        return o;
    }

    void LightLab::start(int, char**) {
        new LabApp();   // 끝낼 때 스스로 지움
    }

    int LightLab::exitCode() {
        LOGWITH("[lightlab] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
