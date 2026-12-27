#include "hb_app.h"
#include "hairboard_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_debug_param.h"
#include "../../src/core/yr_debug_param_enum.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/physvis/yr_hair_groom.h"
#include "../../src/physvis/yr_hair_strand_renderer.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_debug_param.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#if defined(_MSC_VER)
#   pragma warning(push, 0)
#endif
#include <stb_image_write.h>
#if defined(_MSC_VER)
#   pragma warning(pop)
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr::hb {
    namespace {
        constexpr float DEG = 3.14159265358979f / 180.0f;
        constexpr float START_YAW = 0.5f, START_PITCH = 0.1f, START_DIST = 6.0f;
        constexpr float START_TARGET_Y = -0.45f;

        struct Args {
            int width = 1280, height = 720;
            bool hidden = false;
            uint32_t frames = 0;   // 0 = 손으로 닫을 때까지
            uint32_t view = 0;
            float yaw = START_YAW, pitch = START_PITCH, dist = START_DIST;
            String shot;
            bool panel = false;    // --panel: --shot 그림에 판도
            String error;
        };
        Args gArgs;
        int gExit = 0;

        /// 조절 판이 바꾸는 값 전부.
        struct Settings {
            HairGrowOptions grow;
            HairShape shape;
            HairView view;
            float strandDensity = float(HairScatterOptions().strandDensity);
            float clumpDensity = float(HairScatterOptions().clumpDensity);
            float seed = float(HairScatterOptions().seed);
        };
        Settings gSettings;

        /// 바뀌면 무엇을 다시 하는가.
        enum class Redo { NONE, SCATTER, GROW };

        /// 수 손잡이 하나: --set 의 키, 판의 경로, 범위, 간격(0 = 이어짐), 값.
        struct Knob {
            const char* key;
            const char* path;
            float low, high, step;
            float* value;
            Redo redo;
        };
        const Knob KNOBS[] = {
            { "clump", "뭉침/모음", 0.0f, 1.0f, 0.0f, &gSettings.shape.clump, Redo::NONE },
            { "clumpPower", "뭉침/모음 시작", 0.2f, 3.0f, 0.0f, &gSettings.shape.clumpPower, Redo::NONE },
            { "clumps", "뭉침/다발 수(온 구)", 20.0f, 800.0f, 10.0f, &gSettings.clumpDensity, Redo::SCATTER },
            { "splay", "뭉침/끝 벌어짐", 0.0f, 8.0f, 0.0f, &gSettings.shape.splay, Redo::NONE },
            { "clumpLength", "뭉침/다발 길이 차", 0.0f, 0.6f, 0.0f, &gSettings.shape.clumpLengthVary, Redo::NONE },
            { "strandLength", "뭉침/가닥 길이 차", 0.0f, 0.4f, 0.0f, &gSettings.shape.strandLengthVary, Redo::NONE },

            { "merge", "합침/세기", 0.0f, 1.0f, 0.0f, &gSettings.shape.merge, Redo::NONE },
            { "mergeLow", "합침/문턱 아래", 0.0f, 12.0f, 0.0f, &gSettings.shape.mergeLow, Redo::NONE },
            { "mergeHigh", "합침/문턱 위", 0.0f, 16.0f, 0.0f, &gSettings.shape.mergeHigh, Redo::NONE },
            { "mergeWidth", "합침/띠 굵기", 0.2f, 4.0f, 0.0f, &gSettings.shape.mergeWidth, Redo::NONE },
            { "round", "합침/입체감", 0.0f, 2.0f, 0.0f, &gSettings.view.clumpRound, Redo::NONE },

            { "strands", "가닥/가닥 수(온 구)", 500.0f, 40000.0f, 500.0f, &gSettings.strandDensity, Redo::SCATTER },
            { "width", "가닥/반폭", 0.001f, 0.03f, 0.0f, &gSettings.shape.strandWidth, Redo::NONE },
            { "seed", "가닥/씨앗", 0.0f, 50.0f, 1.0f, &gSettings.seed, Redo::SCATTER },
            { "order", "가닥/뿌리 고도 깊이", 0.0f, 0.4f, 0.0f, &gSettings.view.rootOrder, Redo::NONE },

            { "length", "머리 모양/길이", 0.3f, 5.0f, 0.0f, &gSettings.grow.length, Redo::GROW },
            { "frontLength", "머리 모양/앞머리 길이", 0.2f, 5.0f, 0.0f, &gSettings.grow.frontLength, Redo::GROW },
            { "gravity", "머리 모양/중력(음수 = 위로)", -8.0f, 12.0f, 0.0f, &gSettings.grow.gravity, Redo::GROW },
            { "lift", "머리 모양/뿌리 섬", 0.0f, 3.0f, 0.0f, &gSettings.grow.lift, Redo::GROW },
            { "volume", "머리 모양/부피", 0.0f, 0.5f, 0.0f, &gSettings.grow.volume, Redo::GROW },

            { "clumpTone", "색/다발 색 차", 0.0f, 1.0f, 0.0f, &gSettings.view.clumpTone, Redo::NONE },
            { "strandTone", "색/가닥 색 차", 0.0f, 1.0f, 0.0f, &gSettings.view.strandTone, Redo::NONE },
            { "gloss", "색/반사", 0.0f, 1.0f, 0.0f, &gSettings.view.gloss, Redo::NONE },
            { "ambient", "색/고른 빛", 0.0f, 1.0f, 0.0f, &gSettings.view.ambient, Redo::NONE },
        };

        const char* const P_VIEW = "보기/보기";
        const char* const P_HEAD = "보기/머리 바탕";
        const char* const P_STRANDS = "보기/가닥";
        const char* const P_RESET = "보기/처음 보기";
        const char* const P_INFO_COUNTS = "진단/기준·다발·가닥";
        const char* const P_INFO_FRAME = "진단/프레임";
        const char* const VALUE_LOCK = "측정 값(보기만)";

        class BoardApp final : public Updatee, public PassRecorder {
        public:
            BoardApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                Context::callOnTerminate([this] {
                    release();
                    delete this;
                });
            }

        private:
            /// --shot: 판 없이 헤어만.
            class ShotRecorder final : public PassRecorder {
            public:
                BoardApp* app = nullptr;
                void record(RenderPass& pass) override {
                    if (gArgs.panel) { app->recordAll(pass); }
                    else { app->hair->draw(pass); }
                }
            };

            UniquePtr<AssetManager> assets;
            ui::Registry uiRegistry = ui::Registry::builtin();
            AssetRef<ui::Document> document;
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            DebugParamView paramView;
            ui::Element* panel = nullptr;
            bool panelVisible = true;

            HairGroom groom;
            UniquePtr<HairStrandRenderer> hair;
            UniquePtr<PresentGraph> present;
            Redo redo = Redo::GROW;

            ShotRecorder shotRecorder;
            UniquePtr<PassGraph> shotNode;
            CopyTarget shotCopy;
            bool shotDone = false;

            float yaw = START_YAW, pitch = START_PITCH, dist = START_DIST;
            vec3 target = vec3(0.0f, START_TARGET_Y, 0.0f);
            enum class Drag { NONE, ORBIT, PAN };
            Drag drag = Drag::NONE;
            vec2 lastCursor;

            bool ready = false, failed = false;
            uint32_t frame = 0;
            uint32_t recordWidth = 0, recordHeight = 0;

            void fail(const char* what) {
                LOGERROR("[hairboard] failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                paramView.detach();
                if (present) { present->setRecorder(nullptr); }
                present.reset();
                shotNode.reset();
                hair.reset();
            }

            bool setup() {
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(hairboard_yrpack, hairboard_yrpack_size)) { fail("pack"); return false; }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                {
                    AssetReceipt<ui::Document> slot;
                    assets->order<ui::Document>("hb/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) { fail("ui document"); return false; }
                    document = slot.ref();
                    if (root.build(document, uiRegistry) != ui::Root::Result::OK) { fail("ui build"); return false; }
                    input.add(&root);
                    panel = root.find("panel");
                    ui::Element* box = root.find("debug");
                    if (!panel || !box) { fail("ui elements"); return false; }
                    if (!paramView.attach(box)) { fail("debug param view (YR_DEBUG_PARAM 0?)"); return false; }
                }
                yaw = gArgs.yaw; pitch = gArgs.pitch; dist = gArgs.dist;
                lastCursor = Window::getMainWindow().cursorPos();

                RenderPassCreationOptions po;
                po.color[0].clear[0] = 0.20f; po.color[0].clear[1] = 0.21f; po.color[0].clear[2] = 0.25f; po.color[0].clear[3] = 1.0f;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.sampleCount = 4;
                present = makeUnique<PresentGraph>(Window::getMainWindow());
                present->setDebugName("present");
                present->setPassOptions(po);
                present->setRecorder(this);
                if (!HairStrandRenderer::supported()) {
                    LOGWITH("[hairboard] backend", backendName(), "has no compute or storage buffer - hair locked");
                    if (!gArgs.shot.empty()) { fail("shot without hair"); return false; }
                    return true;
                }
                hair = makeUnique<HairStrandRenderer>();
                if (!hair->create()) { fail("hair renderer"); return false; }
                present->setPredecessor(0, hair.get());
                if (!gArgs.shot.empty()) {
                    po.width = uint32_t(gArgs.width);
                    po.height = uint32_t(gArgs.height);
                    po.color[0].format = TextureFormat::RGBA8_UNORM;
                    po.color[0].copySource = true;
                    RenderPass pass = Graphics::createRenderPass(po);
                    if (!pass) { fail("shot pass"); return false; }
                    shotCopy = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                    if (!shotCopy) { fail("shot copy target"); return false; }
                    shotRecorder.app = this;
                    shotNode = makeUnique<PassGraph>(pass, &shotRecorder);
                    shotNode->setDebugName("shot");
                    shotNode->setPredecessor(0, hair.get());
                    present->setPredecessor(1, shotNode.get());
                }
                return true;
            }

            /// 판 값을 읽음. 처음 등록의 기본값은 지금 값(--set 이 바꿔 둠).
            void readPanel() {
                gSettings.view.mode = HairViewMode(DebugParam::get<HairViewMode, UiDropdown>(P_VIEW, HairViewMode(gArgs.view), 1));
                gSettings.view.drawHead = DebugParam::get<bool, UiCheck>(P_HEAD, true, 2);
                gSettings.view.drawStrands = DebugParam::get<bool, UiCheck>(P_STRANDS, true, 3);
                int order = 10;
                for (const Knob& k : KNOBS) {
                    const float v = DebugParam::get<Ranged<float>, UiSlider>(k.path, { k.low, k.high, *k.value, k.step }, order++).val;
                    if (v == *k.value) { continue; }
                    *k.value = v;
                    if (uint32_t(k.redo) > uint32_t(redo)) { redo = k.redo; }
                }
            }

            void refresh() {
                if (!hair) { return; }
                if (redo != Redo::NONE) {
                    const TimePoint t0 = TimePoint::now();
                    HairScatterOptions so;
                    so.strandDensity = uint32_t(gSettings.strandDensity + 0.5f);
                    so.clumpDensity = uint32_t(gSettings.clumpDensity + 0.5f);
                    so.seed = uint64_t(gSettings.seed + 0.5f);
                    const bool ok = (redo != Redo::GROW || groom.grow(gSettings.grow)) && groom.scatter(so) && hair->setGroom(groom);
                    redo = Redo::NONE;
                    if (!ok) { fail("groom"); return; }
                    LOGWITH("[hairboard] groom guides", groom.guides().size(), "clumps", groom.clumps().size(), "strands", groom.strands().size(),
                            "ms", double((TimePoint::now() - t0).nanoseconds()) / 1e6);
                }
                hair->setShape(gSettings.shape);
                const float W = float(recordWidth ? recordWidth : uint32_t(gArgs.width)), H = float(recordHeight ? recordHeight : uint32_t(gArgs.height));
                HairView& v = gSettings.view;
                v.forward = vec3(-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
                v.eye = target - v.forward * dist;
                v.right = vec3(0.0f, 1.0f, 0.0f).cross(v.forward).normal();
                v.up = v.forward.cross(v.right);
                v.tanY = std::tan(0.3f);
                v.tanX = v.tanY * W / H;
                v.shiftX = (gArgs.shot.empty() || gArgs.panel) && panelVisible && panel ? panel->rect().width / W : 0.0f;
                v.light = (vec3(0.0f, 0.7f, 0.0f) - v.forward - v.right * 0.45f).normal();
                hair->setView(v);
            }

            void showValue(const char* path, const char* text, int order) {
                const Path key(path);
                const String now = DebugParam::get<String, UiText>(key, String(text), order);
                if (now.view() != StringView(text)) { DebugParam::request<String>(key, String(text)); }
                DebugParam::lock(key, VALUE_LOCK);
            }

            void handleInput(Window& w) {
                const vec2 cursor = w.cursorPos();
                bool overPanel = false;
                if (panelVisible && panel) {
                    const ui::Rect r = panel->rect();
                    overPanel = cursor.x >= r.x && cursor.x < r.x + r.width && cursor.y >= r.y && cursor.y < r.y + r.height;
                }
                const vec2 move = cursor - lastCursor;
                lastCursor = cursor;
                if (drag == Drag::NONE && !overPanel) {
                    if (w.isKeyDownNow(MouseButton::LEFT)) { drag = Drag::ORBIT; }
                    else if (w.isKeyDownNow(MouseButton::RIGHT)) { drag = Drag::PAN; }
                }
                if ((drag == Drag::ORBIT && !w.isKeyDown(MouseButton::LEFT)) || (drag == Drag::PAN && !w.isKeyDown(MouseButton::RIGHT))) { drag = Drag::NONE; }
                if (drag == Drag::ORBIT) {
                    yaw += move.x * 0.01f;
                    pitch += move.y * 0.01f;
                    if (pitch < -1.45f) { pitch = -1.45f; }
                    if (pitch > 1.45f) { pitch = 1.45f; }
                }
                if (drag == Drag::PAN) {
                    const HairView& v = gSettings.view;
                    target = target - v.right * (move.x * dist * 0.001f) + v.up * (move.y * dist * 0.001f);
                }
                const float wheel = w.scroll().y;
                if (wheel != 0.0f && !overPanel) {
                    dist *= std::pow(0.9f, wheel);
                    if (dist < 1.6f) { dist = 1.6f; }
                    if (dist > 30.0f) { dist = 30.0f; }
                }
                if (w.isKeyDownNow(Key::F) || DebugParam::popTrigger(P_RESET, 4)) {
                    yaw = START_YAW; pitch = START_PITCH; dist = START_DIST; target = vec3(0.0f, START_TARGET_Y, 0.0f);
                }
                if (w.isKeyDownNow(Key::TAB) && panel) {
                    panelVisible = !panelVisible;
                    panel->setProperty("visible", panelVisible ? "true" : "false");
                }
            }

            static void onShot(const ReadbackResult& r, void* user) {
                BoardApp* app = static_cast<BoardApp*>(user);
                app->shotDone = true;
                if (r.result != GfxResult::OK || !stbi_write_png(gArgs.shot.cStr(), int(r.width), int(r.height), 4, r.data, int(r.rowBytes))) { app->fail("shot"); return; }
                LOGWITH("[hairboard] shot", gArgs.shot, r.width, r.height);
                Window::getMainWindow().close();
            }

            void update(Duration) override {
                if (failed) { return; }
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[hairboard]", gArgs.error);
                        fail("arguments");
                        return;
                    }
                    if (!Graphics::isDeviceReady()) { return; }   // WebGPU 는 장치가 비동기로 옴
                    if (!setup()) { return; }
                    ready = true;
                }
                uint32_t pw = recordWidth, ph = recordHeight;
                if (pw == 0 || ph == 0) {
                    int iw = 0, ih = 0;
                    w.getSize(&iw, &ih);
                    pw = uint32_t(iw > 0 ? iw : 0);
                    ph = uint32_t(ih > 0 ? ih : 0);
                }
                if (pw == 0 || ph == 0) { return; }
                readPanel();
                handleInput(w);
                refresh();
                if (failed) { return; }
                {
                    char buf[96];
                    std::snprintf(buf, sizeof(buf), "%u · %u · %u", unsigned(groom.guides().size()), unsigned(groom.clumps().size()), unsigned(groom.strands().size()));
                    showValue(P_INFO_COUNTS, buf, 90);
                    const FrameStats fs = Context::frameStats();
                    std::snprintf(buf, sizeof(buf), "%.0f fps, %.2f ms", double(fs.fps), double(fs.frameTime.nanoseconds()) / 1e6);
                    showValue(P_INFO_FRAME, buf, 91);
                }
                paramView.update();
                root.setTarget(ui::Rect{ 0, 0, float(pw), float(ph) });
                root.update();
                input.feed(w);
                root.update();
                root.buildDrawList(&list);
                ++frame;
                if (shotNode && frame == 3) { shotNode->copyColorAfter(0, shotCopy); }
                if (shotNode && frame == 4) { Graphics::readback(shotCopy, &BoardApp::onShot, this); }
                if (gArgs.frames > 0 && frame >= gArgs.frames && (!shotNode || shotDone)) {
                    const FrameStats fs = Context::frameStats();
                    LOGWITH("[hairboard] frames", frame, "backend", backendName(), "alerts", debugAlertCount(), "fps", fs.fps);
                    w.close();
                }
            }

            void recordAll(RenderPass& pass) {
                if (hair) { hair->draw(pass); }
                renderer.record(pass, list);
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                if (!(shotNode && gArgs.panel)) { recordAll(pass); }
            }
        };
    }

    WindowCreationOptions HairBoard::windowOptions(int argc, char** argv) {
        WindowCreationOptions o;
        Args& a = gArgs;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") { a.hidden = true; continue; }
            if (s == "--panel") { a.panel = true; continue; }
            if (i + 1 >= argc) { a.error = "unknown argument or missing value: " + s; break; }
            const char* v = argv[++i];
            char* end = nullptr;
            if (s == "--size") {
                unsigned w = 0, h = 0;
                char tail = 0;
                if (std::sscanf(v, "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192) { a.error = String("bad --size ") + v; }
                else { a.width = int(w); a.height = int(h); }
            }
            else if (s == "--frames") {
                a.frames = uint32_t(std::strtoul(v, &end, 10));
                if (*end || a.frames == 0) { a.error = String("bad --frames ") + v; }
            }
            else if (s == "--view") {
                const char* const names[4] = { "shaded", "merge", "clumps", "roots" };
                a.view = 0;
                while (a.view < 4 && std::strcmp(v, names[a.view]) != 0) { ++a.view; }
                if (a.view == 4) { a.view = 0; a.error = String("bad --view ") + v; }
            }
            else if (s == "--yaw") { a.yaw = std::strtof(v, &end) * DEG; }
            else if (s == "--pitch") { a.pitch = std::strtof(v, &end) * DEG; }
            else if (s == "--dist") { a.dist = std::strtof(v, &end); }
            else if (s == "--shot") { a.shot = v; }
            else if (s == "--set") {
                const char* eq = std::strchr(v, '=');
                const Knob* found = nullptr;
                for (const Knob& k : KNOBS) {
                    if (eq && std::strlen(k.key) == size_t(eq - v) && std::strncmp(k.key, v, size_t(eq - v)) == 0) { found = &k; }
                }
                const float n = found ? std::strtof(eq + 1, &end) : 0.0f;
                if (!found || end == eq + 1 || *end || !(n >= found->low && n <= found->high)) { a.error = String("bad --set ") + v; }
                else { *found->value = n; }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "hairboard (%s)", backendName());
        return o;
    }

    void HairBoard::start(int, char**) {
        new BoardApp();   // 끝낼 때 스스로 지움
    }

    int HairBoard::exitCode() {
        LOGWITH("[hairboard] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
