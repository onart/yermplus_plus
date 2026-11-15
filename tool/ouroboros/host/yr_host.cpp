#include "yr_host.h"

#include "../yr_tool_game.h"
#include "../yr_tool_project.h"
#include "../yr_tool_stage.h"
#include "../yr_tool_view.h"
#include "ouroboros_ui_yrpack.h"

#include "../../../src/core/yr_app.h"
#include "../../../src/core/yr_asset_manager.h"
#include "../../../src/core/yr_gfx.h"
#include "../../../src/core/yr_log.h"
#include "../../../src/core/yr_mesh_asset.h"
#include "../../../src/core/yr_model_asset.h"
#include "../../../src/core/yr_pipeline_descriptor.h"
#include "../../../src/core/yr_texture_asset.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_update_priority.h"
#include "../../../src/platform/yr_file.h"
#include "../../../src/scene/yr_lit_asset.h"
#include "../../../src/ui/yr_ui_draw_list.h"
#include "../../../src/ui/yr_ui_element.h"
#include "../../../src/ui/yr_ui_renderer.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_pair.h"
#include "../../../src/core/yr_string.h"

namespace yr::tool {

    namespace {
        struct Args {
            String project, stage, game, error;
            uint32_t frames = 0, width = 1280, height = 720;
            bool hidden = false;
        };
        Args gArgs;
        int gExit = 0;

        class HostApp final : public Updatee, public PassRecorder {
        public:
            HostApp() : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_RENDER - 1) {
                Context::callOnTerminate([this] { delete this; });
            }

            ~HostApp() override {
                if (present) { present->setRecorder(nullptr); }
                present.reset();
                // 장(엔티티·등록표)을 먼저, 그다음 씬·보기. 게임 DLL 은 내리지 않음(머리말)
                doc.reset();
                retired.clear();
                view.reset();
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            void update(std::chrono::nanoseconds) override {
                if (closed) { return; }
                if (!built) {
                    built = true;
                    if (!gArgs.error.empty() || !setup()) {
                        if (!gArgs.error.empty()) { LOGERROR("[host]", gArgs.error); }
                        gExit = 1;
                        close();
                        return;
                    }
                }
                ++ticks;
                for (size_t i = retired.size(); i-- > 0;) {
                    if (ticks >= retired[i].first) { retired.erase(retired.begin() + ptrdiff_t(i)); }
                }
                // 창(화면 패스) 크기를 따라 장 보기 패스를 새로(옛 노드는 몇 tick 뒤에 놓음)
                const uint32_t pw = present->passWidth() ? present->passWidth() : gArgs.width;
                const uint32_t ph = present->passHeight() ? present->passHeight() : gArgs.height;
                if (pw && ph && (pw != viewWidth || ph != viewHeight)) {
                    std::unique_ptr<PassGraph> old;
                    PassGraph* n = view->resize(pw, ph, &old);
                    if (n) {
                        viewWidth = pw;
                        viewHeight = ph;
                        present->setPredecessor(1, n);
                        viewTexture = n->getPass().colorTarget(0);
                        if (old) { retired.pushBack({ ticks + 4, std::move(old) }); }
                    }
                }
                view->frame(doc->stage(), nullptr);
                list.clear();
                ui::Quad q;
                q.rect = ui::Rect{ 0, 0, float(viewWidth), float(viewHeight) };
                q.texture = &viewTexture;
                list.add(quadOwner, q);
                if (gArgs.frames && ++frame >= gArgs.frames) {
                    LOGWITH("[host] frames", frame, "done");
                    close();
                }
            }

        private:
            bool setup() {
                GameModule::sweepTemp();
                Project p;
                String detail;
                const Project::Result r = Project::open(gArgs.project, &p, &detail);
                if (r != Project::Result::OK) {
                    LOGERROR("[host] project", gArgs.project, Project::resultName(r), detail);
                    return false;
                }
                project = std::move(p);
                LOGWITH("[host] project", project.name, project.folder, "backend", backendName());
                if (!renderer.create()) { LOGERROR("[host] ui renderer"); return false; }
                // tool/lit 기술(툴의 임베드 팩)과 장이 쓰는 애셋 로더
                if (!attachAssetPack(ouroboros_ui_yrpack, ouroboros_ui_yrpack_size)) { LOGERROR("[host] attachAssetPack"); return false; }
                assets = std::make_unique<AssetManager>(1);
                assets->addLoader<Texture>();
                assets->addLoader<MeshAsset>();
                assets->addLoader<ModelAsset>();
                assets->addLoader<PipelineDescriptor>();
                view = std::make_unique<StageView>();
                if (!view->create()) { LOGERROR("[host] stage view"); return false; }
                {
                    AssetReceipt<PipelineDescriptor> slot;
                    assets->order<PipelineDescriptor>("tool/lit", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<PipelineDescriptor>::Status::RECEIVED) { LOGERROR("[host] lit pipeline descriptor"); return false; }
                    litDescriptor = slot.ref();
                }
                if (!assets->addLoader<LitMaterial>(LitMaterialLoading{ &view->lit(), litDescriptor.get() })) { LOGERROR("[host] LitMaterial loader"); return false; }
                if (!gArgs.game.empty()) {
                    String reason;
                    if (!game.load(gArgs.game, &reason)) {
                        LOGERROR("[host] game dll", gArgs.game, reason);
                        return false;
                    }
                    LOGWITH("[host] game dll loaded", gArgs.game, "engine version", game.abi());
                }
                // 편집 표식 없이(게임이 돎)
                doc = std::make_unique<StageDoc>();
                if (!doc->create(&view->scene(), assets.get(), game.parts(), false)) { LOGERROR("[host] stage registry"); return false; }
                doc->setAssetsDir(project.assetsPath());
                String error;
                if (!doc->open(gArgs.stage, &error)) {
                    LOGERROR("[host] stage", gArgs.stage, error);
                    return false;
                }
                LOGWITH("[host] stage", gArgs.stage, "nodes", doc->stage().nodeCount(), "parts", doc->registry().partCount());
                present = std::make_unique<PresentGraph>(Window::getMainWindow());
                RenderPassCreationOptions o;
                o.color[0].clear[3] = 1.0f;
                present->setPassOptions(o);
                present->setRecorder(this);
                return true;
            }

            void close() {
                closed = true;
                Window::getMainWindow().close();
            }

            bool built = false, closed = false;
            uint32_t ticks = 0, frame = 0, viewWidth = 0, viewHeight = 0;
            Project project;
            GameModule game;
            std::unique_ptr<AssetManager> assets;
            AssetRef<PipelineDescriptor> litDescriptor;
            std::unique_ptr<StageView> view;
            std::unique_ptr<StageDoc> doc;
            std::unique_ptr<PresentGraph> present;
            Array<Pair<uint32_t, std::unique_ptr<PassGraph>>> retired;
            ui::Renderer renderer;
            ui::DrawList list;
            /// 그리기 목록 항목의 주인(변환·투명도 없음).
            ui::Element quadOwner;
            Texture viewTexture;
        };
    }

    WindowCreationOptions Host::windowOptions(int argc, char** argv) {
        Args& a = gArgs;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") {
                a.hidden = true;
                continue;
            }
            if (s == "--stage" || s == "--game" || s == "--frames" || s == "--size") {
                if (i + 1 >= argc) {
                    a.error = s + " needs a value";
                    break;
                }
                String v = argv[++i];
                if (s == "--stage") { a.stage = std::move(v); }
                else if (s == "--game") { a.game = std::move(v); }
                else if (s == "--frames") {
                    char* end = nullptr;
                    const unsigned long n = std::strtoul(v.cStr(), &end, 10);
                    if (v.empty() || *end || n == 0 || n > 1000000) { a.error = "bad --frames " + v; }
                    else { a.frames = uint32_t(n); }
                }
                else {
                    unsigned w = 0, h = 0;
                    char tail = 0;
                    if (std::sscanf(v.cStr(), "%ux%u%c", &w, &h, &tail) != 2 || w < 64 || h < 64 || w > 8192 || h > 8192) { a.error = "bad --size " + v; }
                    else {
                        a.width = w;
                        a.height = h;
                    }
                }
                continue;
            }
            if (!s.empty() && s[0] == '-') {
                a.error = "unknown argument " + s;
                break;
            }
            if (!a.project.empty()) {
                a.error = "two project paths: " + a.project + ", " + s;
                break;
            }
            a.project = s.clone();
        }
        if (a.error.empty() && (a.project.empty() || a.stage.empty())) {
            a.error = "usage: yerm_host_<backend> <project> --stage <path> [--game <dll>] [--frames N] [--size WxH] [--hidden]";
        }
        WindowCreationOptions o;
        o.width = int(a.width);
        o.height = int(a.height);
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "YERM host");
        return o;
    }

    void Host::start(int, char**) {
        new HostApp();   // 끝낼 때 스스로 지움
    }

    int Host::exitCode() { return gExit; }
}
