#include "yr_host.h"

#include "../yr_tool_game.h"
#include "../yr_tool_project.h"
#include "../yr_tool_stage.h"
#include "../yr_tool_view.h"
#ifdef YR_EXPORT_GAME
#include "yerm_export_lit_yrpack.h"   // 내보낸 꼴(T8): tool/lit 만 든 작은 팩
#else
#include "ouroboros_ui_yrpack.h"
#endif
#include "../../../src/core/yr_json.h"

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
#include "../../../src/scene/yr_stage_scene2d.h"
#if defined(YR_SCRIPT_RUNTIME)   // 빌드 옵션 YERM_SCRIPT_RUNTIME — 끈 판은 내보낸 꼴만(해석 단위 없음)
#include "../../../src/script/yr_script_policy.h"
#include "../../../src/script/yr_script_runtime.h"
#endif
#include "../../../src/platform/yr_storage.h"
#include "../../../src/font/yr_font_asset.h"
#include "../../../src/ui/yr_ui_draw_list.h"
#include "../../../src/ui/yr_ui_renderer.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include <stb_image_write.h>
#include "../../../src/core/yr_unique_ptr.h"
#include <utility>
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_pair.h"
#include "../../../src/core/yr_string.h"

#ifdef YR_EXPORT_GAME
namespace yr::game {
    void registerParts(StageRegistry& registry);       // 게임 소스(링크 — 내보낸 꼴)
    void registerHardParts(StageRegistry& registry);   // 굽는 스크립트 부품(spec-37 JIa, tools/yr_scripting 이 만듦)
    const char* scriptPolicy();                         // 해석 단위 권한 정책(spec-51 — cmake/YrScripting.cmake 가 프로젝트 파일에서 구움)
}
#endif

namespace yr::tool {

    namespace {
        struct Args {
            String project, stage, game, capture, error;
            /// 내보낸 꼴(T8): game.json 의 이름과 exe 옆 assets/.
            String name, assets;
            /// 내보낸 꼴: game.json "scripts"(해석 단위 이름 — Export 가 팩에 쓴 것, spec-51 JR6d).
            Array<String> scripts;
            uint32_t frames = 0, width = 1280, height = 720;
            bool hidden = false;
        };
        Args gArgs;
        int gExit = 0;

        class HostApp final : public Updatee, public PassRecorder {
        public:
            HostApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                Context::callOnTerminate([this] { delete this; });
            }

            ~HostApp() override {
                if (present) { present->setRecorder(nullptr); }
                present.reset();
                // 장(엔티티·등록표)을 먼저, 그다음 해석 단위(부품 저장소 — 등록표·장보다 오래), 씬·보기. 게임 DLL 은 내리지 않음(머리말)
                doc.reset();
#if defined(YR_SCRIPT_RUNTIME)
                scripts.reset();
#endif
                retired.clear();
                view.reset();
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            void update(Duration) override {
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
                    UniquePtr<PassGraph> old, old2d;
                    PassGraph* n = view->resize(pw, ph, &old, &old2d);
                    if (n) {
                        viewWidth = pw;
                        viewHeight = ph;
                        present->setPredecessor(1, view->last());
                        viewTexture = n->getPass().colorTarget(0);
                        if (old) { retired.pushBack({ ticks + 4, std::move(old) }); }
                        if (old2d) { retired.pushBack({ ticks + 4, std::move(old2d) }); }
                    }
                }
                view->frame(doc->stage(), nullptr);
                list.clear();
                ui::Quad q;
                q.rect = ui::Rect{ 0, 0, float(viewWidth), float(viewHeight) };
                q.texture = &viewTexture;
                list.addScreen(q);
                // 캡처(--capture): N 프레임째에 장 보기 색을 복사 → 다음 tick 에 읽기 → PNG 를 쓰고 끝냄
                if (capturePhase == 1) {
                    capturePhase = 2;
                    Graphics::readback(captureCopy, &HostApp::onCapture, this);
                }
                else if (capturePhase == 3) { close(); }
                if (gArgs.frames && capturePhase == 0 && ++frame >= gArgs.frames) {
                    LOGWITH("[host] frames", frame, "done");
                    PassGraph* n = view->last();   // 2D 까지 그린 뒤
                    if (gArgs.capture.empty()) { close(); }
                    else if (n && (captureCopy = Graphics::createColorCopyTarget(n->getPass(), 0, CopyTargetKind::BUFFER))) {
                        n->copyColorAfter(0, captureCopy);
                        capturePhase = 1;
                    }
                    else {
                        LOGERROR("[host] capture: no copy target", unsigned(Graphics::lastResult()));
                        gExit = 1;
                        close();
                    }
                }
            }

        private:
            static void onCapture(const ReadbackResult& r, void* user) {
                HostApp* self = static_cast<HostApp*>(user);
                self->capturePhase = 3;
                if (r.result != GfxResult::OK || !r.data || r.format != TextureFormat::RGBA8_UNORM) {
                    LOGERROR("[host] capture readback", unsigned(r.result), unsigned(r.format));
                    gExit = 1;
                    return;
                }
                Array<uint8_t> pixels(size_t(r.width) * r.height * 4);
                for (uint32_t y = 0; y < r.height; ++y) {
                    std::memcpy(pixels.data() + size_t(y) * r.width * 4, static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes, size_t(r.width) * 4);
                }
                for (size_t i = 3; i < pixels.size(); i += 4) { pixels[i] = 255; }
                Array<uint8_t> png;
                auto sink = [](void* ctx, void* data, int size) {
                    auto* v = static_cast<Array<uint8_t>*>(ctx);
                    v->insert(v->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
                };
                std::ofstream o(std::filesystem::u8path(gArgs.capture.cStr()), std::ios::binary | std::ios::trunc);
                if (!stbi_write_png_to_func(sink, &png, int(r.width), int(r.height), 4, pixels.data(), int(r.width * 4))
                    || !o || !o.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()))) {
                    LOGERROR("[host] capture write", gArgs.capture);
                    gExit = 1;
                    return;
                }
                LOGWITH("[host] capture", gArgs.capture, r.width, r.height);
            }

            bool setup() {
#ifdef YR_EXPORT_GAME
                LOGWITH("[host] export", gArgs.name, gArgs.assets, "backend", backendName());
#else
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
#endif
                if (!renderer.create()) { LOGERROR("[host] ui renderer"); return false; }
                // tool/lit 기술(임베드 팩)과 장이 쓰는 애셋 로더
#ifdef YR_EXPORT_GAME
                if (!attachAssetPack(yerm_export_lit_yrpack, yerm_export_lit_yrpack_size)) { LOGERROR("[host] attachAssetPack"); return false; }
#else
                if (!attachAssetPack(ouroboros_ui_yrpack, ouroboros_ui_yrpack_size)) { LOGERROR("[host] attachAssetPack"); return false; }
#endif
                assets = makeUnique<AssetManager>(1);
                assets->addLoader<Texture>();
                assets->addLoader<MeshAsset>();
                assets->addLoader<ModelAsset>();
                assets->addLoader<PipelineDescriptor>();
                // 2D 장 부품(spec-53 J2D-3)
                assets->addLoader<Font>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<SpriteSheet>();
                assets->addLoader<SpriteAnimation>();
                assets->addLoader<TileSet>();
                assets->addLoader<TileMap>();
                view = makeUnique<StageView>();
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
                doc = makeUnique<StageDoc>();
#ifdef YR_EXPORT_GAME
                if (!doc->create(&view->scene(), &view->scene2d(), &view->sprite(), assets.get(), +[](StageRegistry& r) { yr::game::registerParts(r); yr::game::registerHardParts(r); }, false)) {
                    LOGERROR("[host] stage registry");
                    return false;
                }
                doc->setAssetsDir(gArgs.assets);
#else
                if (!doc->create(&view->scene(), &view->scene2d(), &view->sprite(), assets.get(), game.parts(), false)) { LOGERROR("[host] stage registry"); return false; }
                doc->setAssetsDir(project.assetsPath());
#endif
                // 해석 단위(spec-51 JR6d) — 장을 열기 전에 부품을 등록. 내보낸 꼴은 game.json "scripts" 의 이름으로 붙은 팩(setAssetsDir 가
                // 붙인 assets/scripts.yrpack)에서(캐시는 앱 쓰기 폴더 CACHE), 툴의 실행은 프로젝트의 해석 단위 폴더 원본에서(Export 와 같은 차례).
                // 권한(spec-51 「JR 남은 것」): 프로젝트 파일 units.<이름>.permissions·scriptSigners(ScriptPolicy — 없으면 「모드」 표). 내보낸 꼴은
                // 빌드가 exe 에 구운 판(yr::game::scriptPolicy — game.json 으로는 못 바꿈)이고 signed 단위는 서명 맞는 묶음만, 툴의 실행은 프로젝트
                // 파일(열 때 읽음)이고 로컬 원본이라 signers 를 비움. 못 실은 단위는 진단을 로그에 남기고 장은 그대로 엶.
#if !defined(YR_SCRIPT_RUNTIME)
                // 내보내기 구성이 해석 단위가 있는 프로젝트를 거절하므로(cmake/YrScripting.cmake) game.json 을 손으로 고친 때만
                if (!gArgs.scripts.empty()) { LOGERROR("[host] script units are not built into this game (YERM_SCRIPT_RUNTIME is OFF)", gArgs.scripts.size()); }
#else
                {
                    uint32_t moduleCount = 0;
                    const ScriptApiModule* const* modules = scriptApiModules(&moduleCount);
                    scripts = makeUnique<ScriptRuntime>(doc->registry(), modules, moduleCount);
#ifdef YR_EXPORT_GAME
                    ScriptPolicy policy;
                    String why;
                    if (!ScriptPolicy::parse(yr::game::scriptPolicy(), &policy, &why)) {
                        // 빌드가 쓴 글이라 틀릴 일이 없음 — 틀리면 정책 없이(모두 「모드」 표) 가지 않고 해석 단위를 싣지 않음
                        LOGERROR("[host] script policy", why);
                        gArgs.scripts.clear();
                    }
                    Array<ScriptPermissions> perms;
                    perms.reserve(gArgs.scripts.size());
                    for (const String& n : gArgs.scripts) { perms.pushBack(policy.permissionsFor(n.view())); }
                    Array<ScriptPackUnit> units;
                    for (size_t i = 0; i < gArgs.scripts.size(); i++) { units.pushBack(ScriptPackUnit{ gArgs.scripts[i].view(), &perms[i] }); }
                    const uint32_t loaded = scripts->loadPackUnits(units.data(), uint32_t(units.size()), storageFolder(StorageKind::CACHE).view());
                    if (!units.empty()) { LOGWITH("[host] script units", loaded, "of", units.size()); }
#else
                    uint32_t loaded = 0, total = 0;
                    for (const Project::Unit& pu : project.units) {
                        if (!pu.interpreted) { continue; }
                        ++total;
                        namespace fs = std::filesystem;
                        std::error_code ec;
                        const fs::path folder = fs::u8path(project.folder.cStr()) / fs::u8path(pu.folder.cStr());
                        Array<String> rels;
                        for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                            if (it->is_regular_file(ec) && it->path().extension() == ".yrs") {
                                rels.pushBack(String(it->path().lexically_relative(folder).generic_u8string().c_str()));
                            }
                        }
                        // 글자 차례(바이트 — Export 의 묶음과 같은 원본 해시)
                        for (size_t i = 1; i < rels.size(); i++) {
                            for (size_t k = i; k > 0 && std::strcmp(rels[k].cStr(), rels[k - 1].cStr()) < 0; k--) { String t = std::move(rels[k]); rels[k] = std::move(rels[k - 1]); rels[k - 1] = std::move(t); }
                        }
                        ScriptPermissions perm = project.scriptPolicy.permissionsFor(pu.name.view());
                        perm.signers.clear();
                        ScriptUnit* u = scripts->addUnit(pu.name.view(), perm);
                        for (const String& rel : rels) {
                            std::ifstream in(folder / fs::u8path(rel.cStr()), std::ios::binary);
                            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                            u->addSource(rel.view(), StringView(text.data(), text.size()));
                        }
                        if (scripts->load(u)) { ++loaded; }
                        else { for (const String& d : u->diagnostics()) { LOGERROR("[host] script unit", pu.name, d); } }
                    }
                    if (total) { LOGWITH("[host] script units", loaded, "of", total); }
#endif
                }
#endif
                String error;
                if (!doc->open(gArgs.stage, &error)) {
                    LOGERROR("[host] stage", gArgs.stage, error);
                    return false;
                }
                LOGWITH("[host] stage", gArgs.stage, "nodes", doc->stage().nodeCount(), "parts", doc->registry().partCount());
                present = makeUnique<PresentGraph>(Window::getMainWindow());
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
            /// 캡처: 0 없음, 1 복사 걸림, 2 읽기 기다림, 3 끝(닫음).
            uint32_t capturePhase = 0;
            CopyTarget captureCopy;
            Project project;
            GameModule game;
            UniquePtr<AssetManager> assets;
            AssetRef<PipelineDescriptor> litDescriptor;
            UniquePtr<StageView> view;
            /// 해석 단위(doc 의 등록표에 부품을 올림 — 장보다 오래 삶, 소멸자가 doc 다음에 지움).
#if defined(YR_SCRIPT_RUNTIME)
            UniquePtr<ScriptRuntime> scripts;
#endif
            UniquePtr<StageDoc> doc;
            UniquePtr<PresentGraph> present;
            Array<Pair<uint32_t, UniquePtr<PassGraph>>> retired;
            ui::Renderer renderer;
            ui::DrawList list;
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
#ifdef YR_EXPORT_GAME
            if (s == "--stage" || s == "--game") {
                a.error = s + ": not in an exported game";
                break;
            }
#endif
            if (s == "--stage" || s == "--game" || s == "--frames" || s == "--size" || s == "--capture") {
                if (i + 1 >= argc) {
                    a.error = s + " needs a value";
                    break;
                }
                String v = argv[++i];
                if (s == "--stage") { a.stage = std::move(v); }
                else if (s == "--game") { a.game = std::move(v); }
                else if (s == "--capture") { a.capture = std::move(v); }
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
#ifdef YR_EXPORT_GAME
        // 내보낸 꼴(T8): exe 옆 game.json·assets/
        if (a.error.empty() && !a.project.empty()) { a.error = "unknown argument " + a.project; }
        if (a.error.empty()) {
            const std::filesystem::path folder = std::filesystem::u8path(GameBuild::exeFolder().cStr());
            std::ifstream in(folder / "game.json", std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const Json j = Json::parse(text.data(), text.size());
            if (!in.is_open() || !j.isObject() || !j.contains("name") || !j["name"].isString() || !j.contains("stage") || !j["stage"].isString()
                || String(j["stage"].asString()).empty()) {
                a.error = "game.json next to the exe is missing or wrong (needs name, stage)";
            }
            else {
                a.name = j["name"].asString();
                a.stage = j["stage"].asString();
                if (j.contains("scripts") && j["scripts"].isArray()) {
                    const Json& names = j["scripts"];
                    for (size_t k = 0; k < names.size(); k++) { if (names.at(k).isString()) { a.scripts.pushBack(String(names.at(k).asString())); } }
                }
                a.assets = String((folder / "assets").u8string().c_str());
            }
        }
#else
        if (a.error.empty() && (a.project.empty() || a.stage.empty())) {
            a.error = "usage: yerm_host_<backend> <project> --stage <path> [--game <dll>] [--frames N] [--size WxH] [--hidden] [--capture <png>]";
        }
#endif
        if (a.error.empty() && !a.capture.empty() && a.frames == 0) { a.frames = 3; }
        WindowCreationOptions o;
        o.width = int(a.width);
        o.height = int(a.height);
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", a.name.empty() ? "YERM host" : a.name.cStr());
        return o;
    }

    void Host::start(int, char**) {
        new HostApp();   // 끝낼 때 스스로 지움
    }

    int Host::exitCode() { return gExit; }
}
