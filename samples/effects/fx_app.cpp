// 이펙트 견본 앱(spec-68 FX1e): 견본 이펙트 열셋을 골라 봅니다. 장 하나(fx/viewer.yrstage)에 노드로 놓고 고른 것만 재생합니다.
//   1~9, 0 고르기(그 뒤의 것은 화살표로) · 왼쪽/오른쪽 앞뒤 · SPACE 처음부터 · 왼쪽 단추를 누른 채 끌면 그 자리로 옮김(run 부터는 스스로 움직이므로 옮기지 않음)
//   한 번만 도는 이펙트는 끝나면 잠깐 뒤 다시 재생합니다.
//
// 바로 고치기(PC): 저장소의 samples/effects/assets/*.yreffect 를 0.25 초마다 읽어, 내용이 바뀌었으면 그 글들로 팩을 하나 써서
//   (캐시 폴더의 live.yrpack — 실행 파일에 든 팩보다 먼저 붙임) AssetManager::reattachPack·reload 로 다시 읽습니다. JSON 이 잘못이면
//   이유와 자리를 로그에 찍고 앞의 것을 그대로 보입니다.
//
// 명령줄: [--show <이름>] [--dir <폴더>/] [--hidden] [--frames N]
// 로그: "[effects] show <이름>", "[effects] reloaded <경로>", "[effects] rejected <경로> <이유 번호>", 끝에 "[effects] ok frames=<n>"
// 종료 코드: 0 성공, 1 준비 실패.
#include "core/yr_algorithm.h"
#include "core/yr_app_entry.h"
#include "core/yr_app.h"
#include "core/yr_asset_manager.h"
#include "core/yr_gfx.h"
#include "core/yr_log.h"
#include "core/yr_pack_format.h"
#include "core/yr_stage.h"
#include "core/yr_stage_record.h"
#include "core/yr_system.h"
#include "core/yr_texture_asset.h"
#include "core/yr_unique_ptr.h"
#include "core/yr_update.h"
#include "effect/yr_effect_asset.h"
#include "effect/yr_stage_effect2d.h"
#include "font/yr_font_asset.h"
#include "platform/yr_file.h"
#include "platform/yr_gui.h"
#include "platform/yr_storage.h"
#include "scene/yr_camera_rig2d.h"
#include "scene/yr_sprite_anim.h"
#include "scene/yr_sprite_sheet.h"
#include "scene/yr_stage_scene2d.h"
#include "scene/yr_timeline_asset.h"
#include "effects_app_pack_yrpack.h"
#include "effects_pack_yrpack.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifndef YR_EFFECTS_DIR
#   define YR_EFFECTS_DIR ""   // 없으면 고친 것을 보지 않음
#endif

namespace yr::fx {
    namespace {
        constexpr uint32_t COUNT = 13;
        const char* const NAMES[COUNT] = { "flame", "puff", "hit", "explosion", "aura", "burn", "run", "bolt", "slash", "wave", "laser", "lightning", "fireworks" };
        constexpr uint32_t RUN = 6, BOLT = 7, SLASH = 8, WAVE = 9, LASER = 10, LIGHTNING = 11;   // 여기부터는 앱이 움직임
        constexpr float VIEW_WIDTH = 480.0f, VIEW_HEIGHT = 270.0f;

        const char* gShow = NAMES[0];
        const char* gDir = YR_EFFECTS_DIR;
        int gFrames = 0;
        bool gHidden = false;
        int gExit = 0;

        class EffectsApp final : public Updatee {
        public:
            ~EffectsApp() override {
                stage.unload();
                if (targetAdded) { view.removeTarget(screen.get()); }
            }

            void update(Duration dt) override {
                if (!created) {
                    if (!Graphics::isDeviceReady()) { return; }
                    created = true;
                    if (!create()) {
                        gExit = 1;
                        Window::getMainWindow().close();
                        return;
                    }
                }
                seconds += float(dt.seconds());
                fitView();
                input();
                animate();
                cut.update(uint64_t(dt.nanoseconds()));
                followCut();
                const EffectPlayer& p = part(chosen)->player();
                idle = chosen < RUN && p.finished() ? idle + float(dt.seconds()) : 0.0f;
                if (idle > 0.4f) { part(chosen)->play(); }
                if (*gDir && (sincePoll += float(dt.seconds())) > 0.25f) {
                    sincePoll = 0.0f;
                    poll();
                }
                if (gFrames > 0 && ++frames >= gFrames) {
                    YR_LOG("[effects] ok frames=%d\n", frames);
                    Window::getMainWindow().close();
                }
            }

        private:
            bool create() {
                // 고친 JSON 의 팩이 먼저 찾아지게 앞에 붙입니다.
                if (*gDir) {
                    livePath = storageFolder(StorageKind::CACHE).clone();
                    livePath.append("live.yrpack");
                    if (!readTexts() || !writePack() || !attachAssetPack(livePath.cStr())) {
                        YR_LOG("[effects] no live editing (%s)\n", gDir);
                        gDir = "";
                    }
                }
                if (!attachAssetPack(effects_pack_yrpack, effects_pack_yrpack_size) || !attachAssetPack(effects_app_pack_yrpack, effects_app_pack_yrpack_size)) {
                    YR_LOG("[effects] pack attach failed\n");
                    return false;
                }
                screen = makeUnique<PresentGraph>(Window::getMainWindow());
                RenderPassCreationOptions so;
                const float clearColor[4] = { 0.05f, 0.06f, 0.08f, 1.0f };
                for (int i = 0; i < 4; ++i) { so.color[0].clear[i] = clearColor[i]; }
                screen->setPassOptions(so);
                if (!pipe.create()) { YR_LOG("[effects] pipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                assets = makeUnique<AssetManager>(0u);
#else
                assets = makeUnique<AssetManager>(1u);
#endif
                if (*gDir) { assets->enableReload(); }
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<SpriteSheet>();
                assets->addLoader<SpriteAnimation>();
                assets->addLoader<EffectAsset>();
                assets->addLoader<TimelineAsset>();
                context = makeUnique<StageScene2DContext>(&scene, &pipe);
                effects = makeUnique<StageEffect2DContext>(*context);
                if (!context->registerParts(registry) || !effects->registerParts(registry)) { YR_LOG("[effects] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "fx/viewer.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[effects] stage state=%u reason=%u result=%u failures=%u\n", unsigned(stage.state()), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), unsigned(stage.failures()));
                    return false;
                }
                const char* const cutPaths[2] = { "fx/slash.timeline", "fx/wave.timeline" };
                for (uint32_t i = 0; i < 2; ++i) {
                    assets->wait(assets->load<TimelineAsset>(cutPaths[i], [this, i](AssetRef<TimelineAsset> r, AssetLoadResult, uint32_t) { cuts[i] = std::move(r); }));
                    if (!cuts[i]) { YR_LOG("[effects] %s\n", cutPaths[i]); return false; }
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera2D>();
                if (!cam || !cam->rig) { YR_LOG("[effects] no camera\n"); return false; }
                rig = cam->rig;
                view.camera.attachTo(&rig->transform);
                fitView();
                if (!view.addScene(&scene) || !view.addTarget(screen.get(), 0, &pipe.pass(), 1)) { YR_LOG("[effects] view\n"); return false; }
                targetAdded = true;
                uint32_t first = 0;
                while (first < COUNT && std::strcmp(NAMES[first], gShow)) { ++first; }
                if (first == COUNT) { YR_LOG("[effects] unknown effect %s\n", gShow); return false; }
                show(first);
                return true;
            }

            const StageEffect2D* part(uint32_t i) const { return stage.find(StageKey(NAMES[i])).getComponent<StageEffect2D>().operator->(); }
            Transform2D<>& pose(uint32_t i) const { return *stage.find(StageKey(NAMES[i])).getComponent<StageTransform2D>()->transform; }
            SpriteAnimRenderer& runner() const { return *stage.find(StageKey(NAMES[RUN])).getComponent<StageSpriteAnim2D>()->renderer; }

            void show(uint32_t i) {
                part(chosen)->player().clear();
                chosen = i;
                seconds = 0.0f;
                animate();
                if (chosen >= RUN) {   // 앞에 있던 자리에서 끌려오지 않게
                    const vec2 at = pose(chosen).getLocalPosition();
                    part(chosen)->player().warp(vec3(at.x, at.y, 0));
                }
                part(chosen)->play();
                playCut();
                for (uint32_t k = 0; k < COUNT; ++k) {   // 이름표는 고른 것만 화면 안으로
                    char label[32];
                    std::snprintf(label, sizeof(label), "label.%s", NAMES[k]);
                    stage.find(StageKey(label)).getComponent<StageTransform2D>()->transform->setLocalPosition(vec2(10, k == chosen ? 30.0f : -100.0f));
                }
                runner().setColor(chosen == RUN ? 0xFFFFFFFFu : 0x00FFFFFFu);
                YR_LOG("[effects] show %s\n", NAMES[chosen]);
            }

            /// 장의 480x270 이 창에 다 들어오게 확대를 맞춥니다.
            void fitView() {
                int w = 0, h = 0;
                Window::getMainWindow().getSize(&w, &h);
                if (w <= 0 || h <= 0 || (w == width && h == height)) { return; }
                width = w;
                height = h;
                scale = yr::min(float(w) / VIEW_WIDTH, float(h) / VIEW_HEIGHT);
                rig->setViewSize(vec2(float(w), float(h)));
                rig->setZoom(scale, true);
                rig->snap();
            }

            void input() {
                Window& w = Window::getMainWindow();
                for (uint32_t i = 0; i < 10; ++i) { if (w.isKeyDownNow(i == 9 ? Key::D0 : Key(uint32_t(Key::D1) + i))) { show(i); } }
                if (w.isKeyDownNow(Key::RIGHT)) { show((chosen + 1) % COUNT); }
                if (w.isKeyDownNow(Key::LEFT)) { show((chosen + COUNT - 1) % COUNT); }
                if (w.isKeyDownNow(Key::SPACE)) {
                    part(chosen)->play();
                    playCut();
                }
                if (chosen < RUN && w.isKeyDown(MouseButton::LEFT)) {
                    const vec2 c = w.cursorPos();
                    pose(chosen).setLocalPosition(vec2(VIEW_WIDTH, VIEW_HEIGHT) * 0.5f + (c - vec2(float(width), float(height)) * 0.5f) * (1.0f / scale));
                }
            }

            void animate() {
                if (chosen == RUN) { run(); }
                else if (chosen == BOLT) { pose(BOLT).setLocalPosition(vec2(240.0f + 170.0f * std::sin(seconds * 2.4f), 140.0f + 70.0f * std::sin(seconds * 4.8f))); }
                else if (chosen == LASER) { pose(LASER).setLocalRotation(complex::rotation(0.22f * std::sin(seconds * 1.6f))); }
                else if (chosen == LIGHTNING) { part(LIGHTNING)->player().setTarget(vec3(240.0f + 130.0f * std::sin(seconds * 1.9f), 240, 0)); }
            }

            /// 칼자국과 검기는 타임라인(fx/slash.timeline: 휘두르는 클립 + 각, fx/wave.timeline: 쏘는 사건 + 자리)이 움직이고 켜고 끕니다.
            void playCut() {
                cut.setTimeline(chosen == SLASH ? &cuts[0]->timeline() : chosen == WAVE ? &cuts[1]->timeline() : nullptr);
                cut.play();
                followCut();
            }
            void followCut() {
                float v = 0.0f;
                if (!cut.value(0, &v)) { return; }
                if (chosen == SLASH) { pose(SLASH).setLocalRotation(complex::rotation(v)); }
                else { pose(WAVE).setLocalPosition(vec2(v, 140)); }
                part(chosen)->player().follow(cut, timelineId(chosen == SLASH ? "swing" : "launch"), part(chosen)->playSeed);
            }

            /// 달리는 사람을 좌우로 오가게 하고 지금 모습을 잔상에 줍니다.
            void run() {
                const float phase = seconds * 2.0f;
                pose(RUN).setLocalPosition(vec2(240.0f - 140.0f * std::cos(phase), 170));
                pose(RUN).setLocalScale(vec2(std::sin(phase) < 0.0f ? -1.0f : 1.0f, 1));
                AfterimageLook2D look;
                if (look.capture(runner())) { part(RUN)->setLook(look); }
            }

            // ---- 바로 고치기 ----

            /// 폴더의 JSON 을 읽어 바뀐 것이 있으면 true.
            bool readTexts() {
                bool changed = false;
                for (uint32_t i = 0; i < COUNT; ++i) {
                    char path[1024];
                    std::snprintf(path, sizeof(path), "%s%s.yreffect", gDir, NAMES[i]);
                    Array<uint8_t> bytes;
                    if (!readFile(path, &bytes) || bytes.empty()) { continue; }   // 편집기가 쓰는 중이면 다음에
                    if (bytes.size() == texts[i].size() && !std::memcmp(bytes.data(), texts[i].data(), bytes.size())) { continue; }
                    texts[i] = std::move(bytes);
                    changed = true;
                }
                return changed;
            }

            /// 지금 글들로 팩을 씁니다(압축하지 않은 영역 하나). 항목은 경로의 사전순이어야 합니다.
            bool writePack() const {
                uint32_t order[COUNT], n = 0;
                for (uint32_t i = 0; i < COUNT; ++i) {
                    if (texts[i].empty()) { continue; }
                    uint32_t at = n++;
                    for (; at > 0 && std::strcmp(NAMES[order[at - 1]], NAMES[i]) > 0; --at) { order[at] = order[at - 1]; }
                    order[at] = i;
                }
                String chars("fx", 3);   // 묶음 이름 + NUL
                Array<PackEntry> entries;
                uint64_t raw = 0;
                for (uint32_t k = 0; k < n; ++k) {
                    const Array<uint8_t>& text = texts[order[k]];
                    char path[64];
                    const int length = std::snprintf(path, sizeof(path), "fx/%s.yreffect", NAMES[order[k]]);
                    uint64_t hash = 14695981039346656037ull;
                    for (uint8_t c : text) { hash = (hash ^ c) * 1099511628211ull; }
                    entries.pushBack(PackEntry{ AssetType::EFFECT, uint32_t(chars.size()), uint32_t(length), 0, raw, text.size(), hash });
                    chars.append(path);
                    chars.pushBack('\0');
                    raw += text.size();
                }
                const size_t dataAt = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + n * sizeof(PackEntry) + chars.size();
                Array<uint8_t> file;
                file.assign(dataAt + size_t(raw), 0);
                const PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, file.size(), 1, 1, n, uint32_t(chars.size()), 0, 0 };
                const PackBundle bundle{ 0, 2, 0, 1 };
                const PackRegion region{ PackCodec::NONE, 0, dataAt, raw, raw };
                uint8_t* out = file.data();
                std::memcpy(out, &h, sizeof(h)); out += sizeof(h);
                std::memcpy(out, &bundle, sizeof(bundle)); out += sizeof(bundle);
                std::memcpy(out, &region, sizeof(region)); out += sizeof(region);
                std::memcpy(out, entries.data(), n * sizeof(PackEntry)); out += n * sizeof(PackEntry);
                std::memcpy(out, chars.data(), chars.size()); out += chars.size();
                for (uint32_t k = 0; k < n; ++k) {
                    std::memcpy(out, texts[order[k]].data(), texts[order[k]].size());
                    out += texts[order[k]].size();
                }
                return n > 0 && writeFileAtomic(livePath.cStr(), file.data(), file.size());
            }

            void poll() {
                if (!readTexts() || !writePack()) { return; }
                Array<PackChange> changes;
                if (!assets->reattachPack(livePath.cStr(), &changes)) { YR_LOG("[effects] reattach (%u)\n", unsigned(lastAssetReason())); return; }
                Array<AssetId> ids;
                for (const PackChange& c : changes) { if (!c.removed) { ids.pushBack(AssetId{ c.type, c.path.clone() }); } }
                if (ids.empty()) { return; }
                assets->reload(ids, [](const AssetReloadReport& r) {
                    for (const AssetId& id : r.swapped) { YR_LOG("[effects] reloaded %s\n", id.path.cStr()); }
                    for (const AssetReloadReport::Failure& f : r.failed) { YR_LOG("[effects] rejected %s %u\n", f.id.path.cStr(), f.detail & 255u); }
                });
            }

            // 소멸 순서: 장(엔티티) → 맥락 → 씬·보기
            UniquePtr<PresentGraph> screen;
            bool targetAdded = false;
            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            UniquePtr<AssetManager> assets;
            UniquePtr<StageScene2DContext> context;
            UniquePtr<StageEffect2DContext> effects;
            StageRegistry registry;
            Stage stage;
            AssetRef<TimelineAsset> cuts[2];
            TimelinePlayer cut;
            String livePath;
            Array<uint8_t> texts[COUNT];
            CameraRig2D* rig = nullptr;
            int width = 0, height = 0;
            float scale = 1.0f;
            uint32_t chosen = 0;
            float seconds = 0.0f, idle = 0.0f, sincePoll = 0.0f;
            bool created = false;
            int frames = 0;
        };
    }
}

namespace yr::app {
    WindowCreationOptions windowOptions(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--hidden")) { fx::gHidden = true; }
            else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) { fx::gFrames = std::atoi(argv[++i]); }
            else if (!std::strcmp(argv[i], "--show") && i + 1 < argc) { fx::gShow = argv[++i]; }
            else if (!std::strcmp(argv[i], "--dir") && i + 1 < argc) { fx::gDir = argv[++i]; }
        }
        WindowCreationOptions o{};
        o.width = 1280;
        o.height = 720;
        o.hidden = fx::gHidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "effects");
        return o;
    }

    void start(int, char**) {
        fx::EffectsApp* a = new fx::EffectsApp();
        Context::callOnTerminate([a] { delete a; });
    }

    int exitCode() { return fx::gExit; }
}
