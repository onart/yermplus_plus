#include "yr_tool.h"
#include "yr_tool_log.h"
#include "yr_tool_project.h"
#include "yr_tool_settings.h"
#include "yr_tool_titlebar.h"
#include "ouroboros_ui_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"
#include "../../src/ui/yr_ui_values.h"
#include "../../tests/gpu/yr_gputest_image.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace yr::tool {

    namespace {
        /// 뷰포트의 지우기 색(T1 은 이것만 그림).
        constexpr float VIEW_CLEAR[4] = { 0.16f, 0.18f, 0.22f, 1.0f };
        constexpr int CHECK_TOLERANCE = 2;
        /// 가장자리를 끌어 크기를 바꾸는 띠(창 픽셀). 커서 모양은 엔진에 없어 바꾸지 않습니다.
        constexpr int EDGE_BAND = 6;

        struct Args {
            std::string project, settings, capture;
            uint32_t width = 0, height = 0, frames = 3;
            std::string error;
        };
        Args gArgs;
        int gExit = 0;
        std::unique_ptr<Settings> gSettings;
        std::vector<std::string> gSettingsIssues;

        class ToolApp final : public Updatee, public PassRecorder {
        public:
            ToolApp() : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_RENDER - 1) {
                logs.install();
                settings = std::move(*gSettings);
                gSettings.reset();
                capture = !gArgs.capture.empty();
                width = capture ? (gArgs.width ? gArgs.width : 1280) : (gArgs.width ? gArgs.width : uint32_t(settings.width));
                height = capture ? (gArgs.height ? gArgs.height : 720) : (gArgs.height ? gArgs.height : uint32_t(settings.height));
                // 끝낼 때(창을 닫은 다음 tick, Graphics::free 전) 설정을 쓰고 GPU 자원을 놓습니다.
                Context::callOnTerminate([this] {
                    if (!capture && built) { saveSettings(); }
                    delete this;
                });
            }

            ~ToolApp() override {
                if (present) { present->setRecorder(nullptr); }
                present.reset();
                uiNode.reset();
                viewNode.reset();
                logs.uninstall();
            }

            void record(RenderPass& pass) override {
                if (!capture && (pass.width() != width || pass.height() != height) && pass.width() && pass.height()) {
                    width = pass.width();
                    height = pass.height();
                }
                renderer.record(pass, list);
            }

        private:
            // ---- 상태 ----
            bool capture = false, built = false, closed = false;
            uint32_t width = 0, height = 0, frame = 0;
            Settings settings;
            Project project;
            bool hasProject = false;
            LogBuffer logs;
            std::vector<LogBuffer::Line> drained;
            /// 패널에 넣은 로그 줄(테마를 바꿔 UI 를 다시 만들 때 되살림).
            std::deque<LogBuffer::Line> history;
            /// 테마가 바뀌어 다음 tick 에 UI 를 다시 만듦.
            bool rebuildWanted = false;
            std::unique_ptr<AssetManager> assets;
            AssetRef<ui::Document> document;
            ui::Registry registry = ui::Registry::builtin();
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            std::unique_ptr<PresentGraph> present;
            std::unique_ptr<PassGraph> uiNode, viewNode;
            CopyTarget captureTarget;
            uint32_t pendingReadback = 0;
            bool harnessFailed = false, checkFailed = false;
            // ---- 성분 ----
            ui::Element* dock = nullptr;
            ui::Element* holder = nullptr;
            ui::TextField* pathField = nullptr;
            ui::Dropdown* recentList = nullptr;
            ui::Dropdown* themeList = nullptr;
            ui::Text* projectName = nullptr;
            ui::Viewport* viewport = nullptr;
            LogList* logList = nullptr;
            ui::Check* logChecks[3] = {};
            TitleBar* titleBar = nullptr;
            // ---- 창 꼴(spec-18 Y): 테두리 없는 창을 툴이 끌어 옮기고 크기를 바꿈 ----
            WindowDrag drag;
            WindowDrag::Rect applied{};
            /// 최대화된 창의 제목 표시줄을 누름(움직이면 되돌리고 끌기로 — 커서가 잡은 자리를 비율로 둠).
            bool restoreDragArmed = false;
            int armX = 0, armY = 0;
            float armRatio = 0.5f;
            int armGrabY = 0;

            void fail(const char* what) {
                LOGERROR("[tool] FAIL", what);
                harnessFailed = true;
            }

            void close() {
                gExit = harnessFailed ? 1 : checkFailed ? 2 : 0;
                if (capture) { YR_LOG("[tool] capture backend=%s size=%ux%u exit=%d\n", backendName(), width, height, gExit); }
                closed = true;
                Window::getMainWindow().close();
            }

            void update(std::chrono::nanoseconds) override {
                if (closed) { return; }
                if (!built) {
                    built = true;
                    if (!gArgs.error.empty()) { fail(gArgs.error.c_str()); close(); return; }
                    if (!setup()) { close(); return; }
                }
                // 로그 줄을 패널로
                drained.clear();
                logs.drain(&drained);
                if (rebuildWanted) {
                    rebuildWanted = false;
                    saveSettings();   // 지금 배치를 읽어 두고(새 UI 가 씀) 테마를 씀
                    if (!buildUi()) { close(); return; }
                }
                if (!capture) {
                    for (LogBuffer::Line& l : drained) {
                        logList->append(l.level, l.text);
                        history.push_back(std::move(l));
                        if (history.size() > LogList::MAX_LINES) { history.pop_front(); }
                    }
                }

                root.setTarget(ui::Rect{ 0, 0, float(width), float(height) });
                root.update();
                if (!capture) {
                    // 창 끌기를 먼저 봄: 끄는 동안(과 시작한 프레임)은 UI 에 입력을 주지 않음
                    if (!windowFrame()) { input.feed(Window::getMainWindow()); }
                    root.update();
                }
                root.buildDrawList(&list);
                if (!capture) { return; }

                // ---- 캡처: 화면 밖 패스에 그리고 N 번째 프레임을 읽음 ----
                ++frame;
                if (frame < gArgs.frames) {
                    uiNode->run(uint64_t(Context::frameSN));
                    return;
                }
                if (frame == gArgs.frames) {
                    uiNode->copyColorAfter(0, captureTarget);
                    uiNode->run(uint64_t(Context::frameSN));
                    ++pendingReadback;
                    Graphics::readback(captureTarget, &ToolApp::onReadback, this);
                    return;
                }
                if (pendingReadback == 0) { close(); }
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                ToolApp* self = static_cast<ToolApp*>(user);
                --self->pendingReadback;
                if (r.result != GfxResult::OK || !r.data || r.format != TextureFormat::RGBA8_UNORM) {
                    self->fail("readback");
                    return;
                }
                self->writeCapture(r);
                self->checkCapture(r);
            }

            void writeCapture(const ReadbackResult& r) {
                GpuTestImageHeader h;
                h.width = r.width;
                h.height = r.height;
                h.channels = 4;
                h.engineFormat = uint32_t(r.format);
                std::snprintf(h.label, sizeof(h.label), "ouroboros %s", backendName());
                std::vector<uint8_t> pixels(size_t(r.width) * r.height * 4);
                for (uint32_t y = 0; y < r.height; ++y) {
                    std::memcpy(pixels.data() + size_t(y) * r.width * 4, static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes, size_t(r.width) * 4);
                }
                std::vector<uint8_t> file(sizeof(h));
                std::memcpy(file.data(), &h, sizeof(h));
                file.insert(file.end(), pixels.begin(), pixels.end());
                std::vector<uint8_t> png;
                auto sink = [](void* ctx, void* data, int size) {
                    auto* v = static_cast<std::vector<uint8_t>*>(ctx);
                    v->insert(v->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
                };
                const bool encoded = stbi_write_png_to_func(sink, &png, int(r.width), int(r.height), 4, pixels.data(), int(r.width * 4)) != 0;
                const std::string paths[2] = { gArgs.capture + ".yrimg", gArgs.capture + ".png" };
                const std::vector<uint8_t>* bytes[2] = { &file, &png };
                for (int i = 0; i < 2; ++i) {
                    std::ofstream o(std::filesystem::u8path(paths[i]), std::ios::binary | std::ios::trunc);
                    if (!o || !o.write(reinterpret_cast<const char*>(bytes[i]->data()), std::streamsize(bytes[i]->size())) || (i == 1 && !encoded)) {
                        fail(("write " + paths[i]).c_str());
                    }
                }
            }

            /// 자기 검사: 뷰포트 가운데 = 지우기 색, 분할선마다 손잡이 가운데 = handle-color, 윗줄·제목 표시줄 왼쪽 위 = 바탕색.
            void checkCapture(const ReadbackResult& r) {
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t checked = 0, failed = 0;
                auto expect = [&](float fx, float fy, const float* rgba, const char* what) {
                    const int x = int(fx), y = int(fy);
                    if (x < 0 || y < 0 || uint32_t(x) >= r.width || uint32_t(y) >= r.height) {
                        LOGERROR("[tool] check outside", what, x, y);
                        ++failed;
                        return;
                    }
                    const uint8_t* p = px + size_t(y) * r.rowBytes + size_t(x) * 4;
                    ++checked;
                    for (int k = 0; k < 3; ++k) {
                        const int want = int(std::lround(rgba[k] * 255.0f));
                        if (std::abs(int(p[k]) - want) > CHECK_TOLERANCE) {
                            LOGERROR("[tool] check", what, "at", x, y, "got", int(p[0]), int(p[1]), int(p[2]), "want", int(std::lround(rgba[0] * 255.0f)),
                                     int(std::lround(rgba[1] * 255.0f)), int(std::lround(rgba[2] * 255.0f)));
                            ++failed;
                            return;
                        }
                    }
                };
                if (viewport && viewport->layout().visible && viewport->rect().width > 0) {
                    const ui::Rect& v = viewport->rect();
                    expect(v.x + v.width * 0.5f, v.y + v.height * 0.5f, VIEW_CLEAR, "viewport");
                }
                bool found = false;
                std::vector<ui::Element*> stack{ dock };
                while (!stack.empty()) {
                    ui::Element* e = stack.back();
                    stack.pop_back();
                    for (size_t i = 0; i < e->childCount(); ++i) { stack.push_back(e->child(i)); }
                    auto* s = dynamic_cast<ui::Split*>(e);
                    if (!s || !s->layout().visible || s->childCount() < 2) { continue; }
                    float c[4];
                    if (!ui::Values::parseColor(s->property("handle-color", &found), c) || !found) { continue; }
                    const ui::Rect& a = s->child(0)->rect();
                    const ui::Rect& b = s->child(1)->rect();
                    const bool column = s->property("direction", &found) == "column";
                    if (column) { expect(s->rect().x + s->rect().width * 0.5f, (a.y + a.height + b.y) * 0.5f, c, "split handle"); }
                    else { expect((a.x + a.width + b.x) * 0.5f, s->rect().y + s->rect().height * 0.5f, c, "split handle"); }
                }
                if (ui::Element* bar = root.find("topbar")) {
                    float c[4];
                    if (ui::Values::parseColor(bar->property("background", &found), c) && found) { expect(bar->rect().x + 1, bar->rect().y + 1, c, "topbar"); }
                }
                if (titleBar) {
                    float c[4];
                    if (ui::Values::parseColor(titleBar->property("background", &found), c) && found) {
                        expect(titleBar->rect().x + 1, titleBar->rect().y + 1, c, "titlebar");
                    }
                }
                YR_LOG("[tool] capture checks %u, failed %u\n", checked, failed);
                if (failed || checked < 2) { checkFailed = true; }
            }

            bool setup() {
                for (const std::string& issue : gSettingsIssues) { LOGWARN("[tool] settings: ignored", issue, "in", gArgs.settings); }
                if (!renderer.create()) { fail("ui renderer"); return false; }
                // ---- 애셋(임베드 팩: 글꼴·테마별 스타일·마크업) ----
                if (!attachAssetPack(ouroboros_ui_yrpack, ouroboros_ui_yrpack_size)) { fail("attachAssetPack"); return false; }
                assets = std::make_unique<AssetManager>(1);
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                registry.add("log-list", [] { return std::unique_ptr<ui::Element>(new LogList()); });
                registry.add("title-bar", [] { return std::unique_ptr<ui::Element>(new TitleBar()); });

                // ---- 그릴 자리 ----
                if (capture) {
                    RenderPassCreationOptions o;
                    o.width = width;
                    o.height = height;
                    o.color[0].format = TextureFormat::RGBA8_UNORM;
                    o.color[0].copySource = true;
                    RenderPass pass = Graphics::createRenderPass(o);
                    if (!pass) { fail("capture pass"); return false; }
                    uiNode = std::make_unique<PassGraph>(pass, this);
                    captureTarget = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                    if (!captureTarget) { fail("capture copy target"); return false; }
                }
                else {
                    present = std::make_unique<PresentGraph>(Window::getMainWindow());
                    RenderPassCreationOptions o;
                    o.color[0].clear[3] = 1.0f;
                    present->setPassOptions(o);
                    present->setRecorder(this);
                    input.add(&root);
                    restoreWindow();
                }
                if (!buildUi()) { return false; }
                if (!gArgs.project.empty() && !capture) { openProject(gArgs.project, false); }
                LOGWITH("[tool] ouroboros", backendName(), "settings", gArgs.settings.empty() ? std::string("(none)") : gArgs.settings);
                return true;
            }

            /// 테마의 문서로 UI 를 (다시) 만듭니다: 설정의 배치·로그 거르기·열린 프로젝트·지금까지의 로그 줄을 그대로 둡니다.
            bool buildUi() {
                const char* docPath = settings.theme == Settings::Theme::DARK ? "tool/main_dark" : "tool/main_light";
                AssetReceipt<ui::Document> slot;
                assets->order<ui::Document>(docPath, &slot);
                assets->wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    LOGERROR("[tool] document", docPath, "result", unsigned(slot.result()), "detail", slot.detail());
                    fail("document");
                    return false;
                }
                AssetRef<ui::Document> doc = slot.ref();
                if (root.build(doc, registry) != ui::Root::Result::OK) { fail("build"); return false; }
                document = doc;   // 옛 문서는 옛 트리를 버린 뒤에 놓음
                dock = root.find("dock");
                holder = root.find("holder");
                pathField = dynamic_cast<ui::TextField*>(root.find("path"));
                recentList = dynamic_cast<ui::Dropdown*>(root.find("recent"));
                themeList = dynamic_cast<ui::Dropdown*>(root.find("theme"));
                projectName = dynamic_cast<ui::Text*>(root.find("project-name"));
                viewport = dynamic_cast<ui::Viewport*>(root.find("viewport"));
                logList = dynamic_cast<LogList*>(root.find("log"));
                titleBar = dynamic_cast<TitleBar*>(root.find("titlebar"));
                const char* checkIds[3] = { "log-info", "log-warning", "log-failure" };
                for (int i = 0; i < 3; ++i) { logChecks[i] = dynamic_cast<ui::Check*>(root.find(checkIds[i])); }
                if (!dock || !holder || !pathField || !recentList || !themeList || !projectName || !viewport || !logList || !logChecks[0] || !logChecks[1]
                    || !logChecks[2] || !titleBar) {
                    fail("document elements");
                    return false;
                }

                // ---- 도킹 자리: 설정의 배치대로 split·tabs 를 만들고 패널을 옮겨 넣음 ----
                std::vector<std::pair<const DockNode*, ui::Element*>> stack{ { settings.layout.get(), dock } };
                while (!stack.empty()) {
                    const DockNode* n = stack.back().first;
                    ui::Element* parent = stack.back().second;
                    stack.pop_back();
                    if (n->kind == DockNode::Kind::SPLIT) {
                        ui::Element* s = parent->addChild("split");
                        char buf[32];
                        std::snprintf(buf, sizeof(buf), "%g", double(n->ratio));
                        s->setProperty("direction", n->column ? "column" : "row");
                        s->setProperty("ratio", buf);
                        s->setProperty("width", "fill");
                        s->setProperty("height", "fill");
                        stack.push_back({ n->second.get(), s });
                        stack.push_back({ n->first.get(), s });
                    }
                    else {
                        auto* t = dynamic_cast<ui::TabGroup*>(parent->addChild("tabs"));
                        if (!t) { fail("tabs"); return false; }
                        t->setProperty("width", "fill");
                        t->setProperty("height", "fill");
                        for (const std::string& p : n->panels) {
                            ui::Element* panel = root.find("p-" + p);
                            if (!panel || !panel->moveTo(t, t->childCount())) { fail(("panel " + p).c_str()); return false; }
                        }
                        t->setSelected(n->selected);
                    }
                }
                // 배치가 바뀌면 설정에 씀(끄는 동안의 분할선 CHANGE 는 손잡이를 놓을 때까지 모아 쓰지 않음 — 놓는 뗌은 이벤트가 없어 tick 에서)
                dock->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    const bool layoutEvent = ev.type == ui::EventType::DOCK
                        || (ev.type == ui::EventType::CHANGE && (dynamic_cast<ui::Split*>(ev.target) || dynamic_cast<ui::TabGroup*>(ev.target)));
                    if (layoutEvent && !capture) { layoutDirty = true; }
                    return false;
                });

                // ---- 제목 표시줄: 단추(최소화·최대화/되돌리기·닫기). 끌기는 windowFrame ----
                titleBar->setMaximized(capture ? (settings.maximized || settings.fullscreen) : false);
                titleBar->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK || capture) { return false; }
                    Window& w = Window::getMainWindow();
                    const TitleBar::Part p = TitleBar::Part(uint8_t(ev.value));
                    if (p == TitleBar::Part::MINIMIZE) { w.minimize(); }
                    else if (p == TitleBar::Part::MAXIMIZE) {
                        if (w.isFullscreenWindow()) { w.exitFullscreenWindow(); }
                        else if (w.isMaximized()) { w.restore(); }
                        else { w.maximize(); }
                    }
                    else if (p == TitleBar::Part::CLOSE) { w.close(); }
                    return true;
                });

                // ---- 윗줄 ----
                recentList->setOptions(settings.recent);
                if (hasProject) {
                    pathField->setProperty("text", project.folder);
                    const std::string label = project.name + (project.build == Project::Build::DYNAMIC ? "  (dynamic)" : "  (static)");
                    projectName->setText(label.size() && label[0] == '@' ? "@" + label : label);
                }
                if (ui::Element* b = root.find("open")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK) { openProject(std::string(pathField->text()), false); }
                        return false;
                    });
                }
                if (ui::Element* b = root.find("create")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK) { openProject(std::string(pathField->text()), true); }
                        return false;
                    });
                }
                pathField->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::SUBMIT) { openProject(std::string(pathField->text()), false); }
                    return false;
                });
                recentList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE && size_t(ev.value) < settings.recent.size()) {
                        const std::string path = settings.recent[size_t(ev.value)];
                        openProject(path, false);
                    }
                    return false;
                });
                // 테마: 바꾸면 다음 tick 에 UI 를 다시 만들고 설정에 씀
                themeList->setOptions({ "Light", "Dark" });
                themeList->setSelected(settings.theme == Settings::Theme::DARK ? 1 : 0);
                themeList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CHANGE) { return false; }
                    settings.theme = ev.value != 0 ? Settings::Theme::DARK : Settings::Theme::LIGHT;
                    rebuildWanted = true;
                    return false;
                });

                // ---- 로그: 거르기와 지금까지의 줄 ----
                const bool shows[3] = { settings.showInfo, settings.showWarning, settings.showFailure };
                const LogLevel levels[3] = { LogLevel::INFO, LogLevel::WARNING, LogLevel::FAILURE };
                for (int i = 0; i < 3; ++i) {
                    logChecks[i]->setChecked(shows[i]);
                    logList->setShown(levels[i], shows[i]);
                    logChecks[i]->setEventHandler([this, i](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        const bool on = ev.value != 0;
                        const LogLevel lv[3] = { LogLevel::INFO, LogLevel::WARNING, LogLevel::FAILURE };
                        logList->setShown(lv[i], on);
                        (i == 0 ? settings.showInfo : i == 1 ? settings.showWarning : settings.showFailure) = on;
                        if (!capture) { layoutDirty = true; }
                        return false;
                    });
                }
                if (capture) {
                    // 캡처는 백엔드마다 같은 그림이어야 하므로 엔진 로그(백엔드 이름·레이어 경고 등) 대신 수준마다 견본 한 줄(콘솔에는 그대로 나감)
                    logList->append(LogLevel::INFO, "info: 정보 줄 C:\\Users\\demo\\project.yrproject");
                    logList->append(LogLevel::WARNING, "warning: 경고 줄 [tool] settings");
                    logList->append(LogLevel::FAILURE, "failure: 실패 줄 (BAD_JSON)");
                }
                else {
                    for (const LogBuffer::Line& l : history) { logList->append(l.level, l.text); }
                }

                // ---- 뷰포트: 크기가 바뀌면 화면 밖 패스를 다시 만듦 ----
                viewport->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::RESIZE || !(ev.size.x >= 1) || !(ev.size.y >= 1)) { return false; }
                    RenderPassCreationOptions o;
                    o.width = uint32_t(ev.size.x);
                    o.height = uint32_t(ev.size.y);
                    o.color[0].format = TextureFormat::RGBA8_UNORM;
                    for (int k = 0; k < 4; ++k) { o.color[0].clear[k] = VIEW_CLEAR[k]; }
                    o.color[0].sampledAfter = true;
                    RenderPass pass = Graphics::createRenderPass(o);
                    if (!pass) {
                        LOGERROR("[tool] viewport pass", o.width, o.height);
                        return false;
                    }
                    if (!viewNode) {
                        viewNode = std::make_unique<PassGraph>(pass);
                        if (present) { present->setPredecessor(1, viewNode.get()); }
                        if (uiNode) { uiNode->setPredecessor(1, viewNode.get()); }
                    }
                    else { viewNode->setPass(pass); }
                    viewport->setTexture(pass.colorTarget(0));
                    return false;
                });
                return true;
            }

            /// 시작할 때 설정의 창 상태를 되살림: 보통 사각형이 어느 모니터에도 걸치지 않으면 주 모니터 작업 영역 가운데로,
            /// 그다음 전체 화면 창(보통 사각형이 가장 많이 겹치는 모니터) 또는 최대화.
            void restoreWindow() {
                Window& w = Window::getMainWindow();
                const std::vector<MonitorInfo> monitors = Window::monitors();
                int px = 0, py = 0, sw = 0, sh = 0;
                const bool known = w.getPosition(&px, &py);
                w.getSize(&sw, &sh);
                int index = Window::pickMonitor(monitors.data(), monitors.size(), px, py, sw, sh);
                if (known && index < 0 && !monitors.empty()) {
                    size_t primary = 0;
                    for (size_t i = 0; i < monitors.size(); ++i) {
                        if (monitors[i].primary) { primary = i; }
                    }
                    const MonitorInfo& m = monitors[primary];
                    w.setPosition(m.workX + (m.workWidth - sw) / 2, m.workY + (m.workHeight - sh) / 2);
                    index = int(primary);
                }
                if (settings.fullscreen && index >= 0) { w.enterFullscreenWindow(monitors[size_t(index)]); }
                else if (settings.maximized) { w.maximize(); }
            }

            /// 매 프레임 창 꼴: 전체 화면 창 단축키(F11), 제목 표시줄·가장자리 끌기, 설정의 창 상태. UI 에 입력을 주지 말아야 하면 true.
            bool windowFrame() {
                Window& w = Window::getMainWindow();
                const bool fullscreen = w.isFullscreenWindow(), maximized = w.isMaximized();
                titleBar->setMaximized(maximized || fullscreen);
                // 설정: 보통 사각형은 최소화·최대화·전체 화면 창이 아닐 때만 기록
                int px = 0, py = 0, sw = 0, sh = 0;
                const bool known = w.getPosition(&px, &py);
                w.getSize(&sw, &sh);
                if (!w.isHidden()) {
                    if (!fullscreen && !maximized && sw >= 200 && sh >= 150) {
                        settings.width = sw;
                        settings.height = sh;
                        settings.positioned = known;
                        settings.x = known ? px : 0;
                        settings.y = known ? py : 0;
                    }
                    settings.maximized = maximized;
                    settings.fullscreen = fullscreen;
                }
                if (w.isKeyDownNow(Key::F11)) {
                    // 들어갈 모니터: 창이 가장 많이 겹치는 것, 없으면 주 모니터, 없으면 첫 것
                    if (fullscreen) { w.exitFullscreenWindow(); }
                    else {
                        const std::vector<MonitorInfo> monitors = Window::monitors();
                        int m = w.monitorIndex();
                        for (size_t i = 0; m < 0 && i < monitors.size(); ++i) {
                            if (monitors[i].primary) { m = int(i); }
                        }
                        if (m < 0 && !monitors.empty()) { m = 0; }
                        if (m >= 0) { w.enterFullscreenWindow(monitors[size_t(m)]); }
                    }
                    drag.end();
                    restoreDragArmed = false;
                    return false;
                }
                const vec2 c = w.cursorPos();
                const int cx = px + int(std::floor(c.x)), cy = py + int(std::floor(c.y));
                const bool down = w.isKeyDown(MouseButton::LEFT);
                if (drag.active()) {
                    if (!down) {
                        drag.end();
                        return true;
                    }
                    const WindowDrag::Rect r = drag.update(cx, cy);
                    if (r.x != applied.x || r.y != applied.y || r.width != applied.width || r.height != applied.height) {
                        if (drag.mode() == WindowDrag::MOVE) { w.setPosition(r.x, r.y); }
                        else { w.setRect(r.x, r.y, r.width, r.height); }
                        applied = r;
                    }
                    return true;
                }
                if (restoreDragArmed) {
                    if (!down) {
                        restoreDragArmed = false;
                        return false;
                    }
                    if (std::abs(cx - armX) < 4 && std::abs(cy - armY) < 4) { return true; }
                    // 최대화를 되돌리고, 보통 크기의 창을 커서가 잡은 자리(가로 비율·세로 거리)가 그대로 오게 놓은 뒤 끌기
                    restoreDragArmed = false;
                    w.restore();
                    const WindowDrag::Rect r{ cx - int(armRatio * float(settings.width)), cy - armGrabY, settings.width, settings.height };
                    w.setRect(r.x, r.y, r.width, r.height);
                    drag.begin(WindowDrag::MOVE, cx, cy, r);
                    applied = r;
                    return true;
                }
                if (!w.isKeyDownNow(MouseButton::LEFT) || !known || fullscreen) { return false; }
                const uint8_t edge = maximized ? WindowDrag::NONE : WindowDrag::edgeAt(int(std::floor(c.x)), int(std::floor(c.y)), sw, sh, EDGE_BAND);
                if (edge != WindowDrag::NONE) {
                    applied = WindowDrag::Rect{ px, py, sw, sh };
                    drag.begin(edge, cx, cy, applied);
                    return true;
                }
                if (titleBar->partAt(c) != TitleBar::Part::CAPTION) { return false; }
                if (maximized) {
                    restoreDragArmed = true;
                    armX = cx;
                    armY = cy;
                    armRatio = sw > 0 ? c.x / float(sw) : 0.5f;
                    armGrabY = int(std::floor(c.y));
                    return true;
                }
                applied = WindowDrag::Rect{ px, py, sw, sh };
                drag.begin(WindowDrag::MOVE, cx, cy, applied);
                return true;
            }

            void openProject(const std::string& path, bool create) {
                if (path.empty()) {
                    LOGWARN("[tool] project: no path");
                    return;
                }
                Project p;
                std::string detail;
                const Project::Result r = create ? Project::create(path, &p, &detail) : Project::open(path, &p, &detail);
                if (r != Project::Result::OK) {
                    LOGERROR("[tool] project:", create ? "create" : "open", path, "failed", Project::resultName(r), detail);
                    return;
                }
                project = std::move(p);
                hasProject = true;
                settings.addRecent(project.folder);
                recentList->setOptions(settings.recent);
                recentList->setSelected(0);
                pathField->setProperty("text", project.folder);
                const std::string label = project.name + (project.build == Project::Build::DYNAMIC ? "  (dynamic)" : "  (static)");
                projectName->setText(label.size() && label[0] == '@' ? "@" + label : label);
                LOGWITH("[tool] project opened", project.name, project.folder, "assets", project.assetsPath());
                if (!capture) { layoutDirty = true; }
            }

            bool layoutDirty = false;

            void saveSettings() {
                // 배치를 UI 에서 읽어 둠(split·tabs 의 나무 그대로)
                if (dock->childCount() > 0) {
                    auto top = std::make_unique<DockNode>();
                    std::vector<std::pair<ui::Element*, DockNode*>> stack{ { dock->child(0), top.get() } };
                    bool ok = true;
                    while (ok && !stack.empty()) {
                        ui::Element* e = stack.back().first;
                        DockNode* n = stack.back().second;
                        stack.pop_back();
                        bool found = false;
                        if (auto* s = dynamic_cast<ui::Split*>(e)) {
                            ui::Element* panes[2] = {};
                            uint32_t k = 0;
                            for (size_t i = 0; i < s->childCount() && k < 2; ++i) {
                                if (!s->child(i)->layered()) { panes[k++] = s->child(i); }
                            }
                            ok = k == 2;
                            if (!ok) { break; }
                            n->kind = DockNode::Kind::SPLIT;
                            n->column = s->property("direction", &found) == "column";
                            n->ratio = s->ratio();
                            n->first = std::make_unique<DockNode>();
                            n->second = std::make_unique<DockNode>();
                            stack.push_back({ panes[1], n->second.get() });
                            stack.push_back({ panes[0], n->first.get() });
                        }
                        else if (auto* t = dynamic_cast<ui::TabGroup*>(e)) {
                            n->kind = DockNode::Kind::TABS;
                            for (size_t i = 0; i < t->pageCount(); ++i) {
                                const std::string_view id = t->page(i)->id();
                                if (id.size() > 2 && id.substr(0, 2) == "p-") { n->panels.emplace_back(id.substr(2)); }
                            }
                            n->selected = t->selected();
                            ok = !n->panels.empty();
                        }
                        else { ok = false; }
                    }
                    if (ok) { settings.layout = std::move(top); }
                }
                if (gArgs.settings.empty()) { return; }
                if (!settings.save(gArgs.settings)) { LOGERROR("[tool] settings: cannot write", gArgs.settings); }
            }

        public:
            /// tick 끝에 설정을 씀(배치·거르기·최근 프로젝트가 바뀐 프레임에 한 번, 분할선을 끄는 동안은 놓을 때까지 미룸).
            void flushSettings() {
                if (!layoutDirty || capture) { return; }
                if (Window::getMainWindow().isKeyDown(MouseButton::LEFT)) { return; }
                layoutDirty = false;
                saveSettings();
            }
        };

        /// 설정 쓰기를 tick 의 끝(렌더 뒤)에 하는 작은 Updatee.
        class SettingsFlush final : public Updatee {
        public:
            explicit SettingsFlush(ToolApp* a) : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_RENDER + 1), app(a) {}
            ToolApp* app;
        private:
            void update(std::chrono::nanoseconds) override { if (app) { app->flushSettings(); } }
        };
    }

    WindowCreationOptions Tool::windowOptions(int argc, char** argv) {
        Args& a = gArgs;
        bool settingsGiven = false;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const std::string s = argv[i];
            const bool hasValue = i + 1 < argc;
            if (s == "--settings" || s == "--size" || s == "--capture" || s == "--frames") {
                if (!hasValue) {
                    a.error = s + " needs a value";
                    break;
                }
                const std::string v = argv[++i];
                if (s == "--settings") {
                    a.settings = v;
                    settingsGiven = true;
                }
                else if (s == "--capture") { a.capture = v; }
                else if (s == "--size") {
                    unsigned w = 0, h = 0;
                    char tail = 0;
                    if (std::sscanf(v.c_str(), "%ux%u%c", &w, &h, &tail) != 2 || w < 200 || h < 150 || w > 8192 || h > 8192) { a.error = "bad --size " + v; }
                    else {
                        a.width = w;
                        a.height = h;
                    }
                }
                else {
                    char* end = nullptr;
                    const long n = std::strtol(v.c_str(), &end, 10);
                    if (end == v.c_str() || *end || n < 1 || n > 1000) { a.error = "bad --frames " + v; }
                    else { a.frames = uint32_t(n); }
                }
            }
            else if (s.size() > 2 && s[0] == '-' && s[1] == '-') { a.error = "unknown option " + s; }
            else if (a.project.empty()) { a.project = s; }
            else { a.error = "two project paths: " + a.project + ", " + s; }
        }
        if (!settingsGiven) { a.settings = Settings::defaultPath(); }
        gSettings = std::make_unique<Settings>();
        gSettingsIssues.clear();
        if (!a.settings.empty()) { gSettings->load(a.settings, &gSettingsIssues); }   // 틀린 칸은 기본값(이유는 start 뒤 로그로)

        WindowCreationOptions o;
        const bool capture = !a.capture.empty();
        o.hidden = capture;
        o.width = int(a.width ? a.width : capture ? 1280u : uint32_t(gSettings->width));
        o.height = int(a.height ? a.height : capture ? 720u : uint32_t(gSettings->height));
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "Ouroboros");
        // 자체 제목 표시줄(spec-18 Y): 테두리 없이 만들고 설정의 자리에 둠(어느 모니터에도 걸치지 않으면 첫 tick 에 옮김)
        o.decorated = false;
        o.positioned = !capture && gSettings->positioned;
        o.x = gSettings->x;
        o.y = gSettings->y;
        return o;
    }

    void Tool::start(int, char**) {
        if (!gSettings) { gSettings = std::make_unique<Settings>(); }
        ToolApp* app = new ToolApp();   // 끝낼 때 스스로 지움
        // 설정 쓰기는 렌더 뒤에(배치가 이번 프레임의 입력을 다 받은 뒤). ToolApp 이 먼저 지워지므로 끝낼 때 함께 지웁니다.
        SettingsFlush* flush = new SettingsFlush(app);
        Context::callOnTerminate([flush] { delete flush; }, 0);
    }

    int Tool::exitCode() { return gExit; }
}
