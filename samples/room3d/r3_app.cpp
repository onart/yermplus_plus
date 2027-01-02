#include "r3_app.h"
#include "r3_game.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_input_record.h"
#include "../../src/scene/yr_input_replay.h"
#include "../../src/scene/yr_render_plan.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// 웹 인자: 명령줄이 없으므로 URL 쿼리 ?yr_args=... 하나를 공백으로 잘라 씁니다(라이팅 실험장·gputest 와 같은 꼴).
EM_JS_DEPS(yr_room3d, "$stringToNewUTF8");
EM_JS(char*, yr_room3d_query_args, (), {
    const v = new URLSearchParams(location.search).get('yr_args');
    return v === null ? 0 : stringToNewUTF8(v);
});
#endif

namespace yr::r3 {
    namespace {
        // 화면 패스 깊이: GLES·WebGL 은 샘플링하지 않는 D24_UNORM_S8_UINT(라이팅 실험장과 같은 까닭), 나머지는 D32_FLOAT.
#if defined(YR_USE_GLES3) || defined(YR_USE_WEBGL)
        constexpr TextureFormat SCREEN_DEPTH = TextureFormat::D24_UNORM_S8_UINT;
#else
        constexpr TextureFormat SCREEN_DEPTH = TextureFormat::D32_FLOAT;
#endif

        enum class Mode { PLAY, RECORD, REPLAY };

        int gExit = 0;
        uint32_t gWidth = 960, gHeight = 540;
        bool gHidden = false, gScript = false, gPlan = false;
        int64_t gFrames = 0;   // 0 = 손으로 닫을 때까지
        Mode gMode = Mode::PLAY;
        String gFile;

        constexpr char FILE_MAGIC[4] = { 'R', '3', 'R', '1' };

        bool readFile(const char* path, Array<uint8_t>* out) {
            FILE* f = std::fopen(path, "rb");
            if (!f) { return false; }
            uint8_t buf[4096];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
                for (size_t i = 0; i < n; ++i) { out->pushBack(buf[i]); }
            }
            std::fclose(f);
            return true;
        }

        class RoomMain;

        /// 프레임마다(그리기 앞): 입력 → 게임 → 녹화·재생.
        class Frame final : public Updatee {
        public:
            explicit Frame(RoomMain* a) : Updatee(Duration::zero(), PRIORITY_RENDER - 1), app(a) {}
            void update(Duration dt) override;
        private:
            RoomMain* app;
        };

        class RoomMain {
        public:
            RoomMain() {
                Context::callOnTerminate([this] {
                    finish();
                    delete this;
                });
            }

            ~RoomMain() {
                frameJob.reset();
                Window& w = Window::getMainWindow();
                if (w.isValid()) {
                    w.stopInputRecording();
                    w.blockRealInput(false);
                }
                game.reset();
                if (targetAdded) { view.removeTarget(screen.get()); }
            }

            bool create() {
                Window& w = Window::getMainWindow();
                screen = makeUnique<PresentGraph>(w);
                if (!lit.create(LitOutput::TONEMAPPED)) { YR_LOG("[room3d] LitPipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!draw.create() || !draw.addTo(&scene)) { YR_LOG("[room3d] DebugDraw3D (%u)\n", unsigned(Graphics::lastResult())); return false; }
                scene.setAmbient(vec3(0.35f, 0.4f, 0.5f), vec3(0.15f, 0.13f, 0.1f));
                if (!RoomGame::attachPack()) { return false; }
                RoomGame::addLoaders(assets, &lit);
                game = makeUnique<RoomGame>();
                if (!game->create(assets, &scene, &draw)) { return false; }
                if (!game->applyCamera(view)) { YR_LOG("[room3d] camera\n"); return false; }
                view.setExposure(0.9f);
                if (!view.addScene(&scene)) { YR_LOG("[room3d] view\n"); return false; }
                if (gPlan) {
                    // 구성 파일로: 종류에 이름을 붙이고, 파일을 읽어 겁니다
                    if (!lit.registerNames() || !draw.pass().registerName("debug.draw")) { YR_LOG("[room3d] pass names\n"); return false; }
                    assets.addLoader<RenderPlanAsset>();
                    AssetReceipt<RenderPlanAsset> slot;
                    assets.order<RenderPlanAsset>("r3/room.yrplan", &slot);
                    assets.wait(slot.order());
                    if (slot.status() != AssetReceipt<RenderPlanAsset>::Status::RECEIVED) { YR_LOG("[room3d] room.yrplan (%u)\n", slot.detail()); return false; }
                    const RenderPlan::Result r = plan.build(*slot.ref(), &view, screen.get(), 0, &lit);
                    if (r != RenderPlan::Result::OK) { YR_LOG("[room3d] plan %s %s\n", RenderPlan::resultName(r), plan.failedName().cStr()); return false; }
                }
                else {
                    RenderPassCreationOptions so;
                    so.color[0].clear[0] = 0.36f;
                    so.color[0].clear[1] = 0.56f;
                    so.color[0].clear[2] = 0.78f;
                    so.color[0].clear[3] = 1.0f;
                    so.depth.format = SCREEN_DEPTH;   // forward Lit 은 깊이 타깃이 있어야 함(역 Z)
                    screen->setPassOptions(so);
                    ScenePass passes[LitPipeline::PASS_COUNT + 1];
                    for (uint32_t i = 0; i < LitPipeline::PASS_COUNT; ++i) { passes[i] = lit.passes()[i]; }
                    passes[LitPipeline::PASS_COUNT] = draw.pass();
                    if (!view.addTarget(screen.get(), 0, passes, LitPipeline::PASS_COUNT + 1)) { YR_LOG("[room3d] view\n"); return false; }
                    targetAdded = true;
                }

                if (gScript) {
                    buildDemoScript(&script);
                    if (feeder.load(script, &w) != InputReplay::Result::OK) { YR_LOG("[room3d] script\n"); return false; }
                }
                if (gMode == Mode::REPLAY && !loadReplay(w)) { return false; }
                if (gScript || gMode == Mode::REPLAY) { w.blockRealInput(true); }
                // 녹화를 시작하고 재생을 play 하는 자리는 첫 pollEvents 앞(여기)
                if (gMode == Mode::RECORD) { w.startInputRecording(&recording); }
                if (gScript) { feeder.play(); }
                if (gMode == Mode::REPLAY) { replay.play(); }
                ready = true;
                return true;
            }

            /// 만들기. WebGPU 는 장치가 비동기로 와 아직이면 프레임마다 다시 봄(onFrame).
            void begin() {
                if (!frameJob) { frameJob = makeUnique<Frame>(this); }
                if (!Graphics::isDeviceReady()) { return; }
                if (!create()) {
                    failed = true;
                    gExit = 1;
                    Window::getMainWindow().close();
                }
            }

            void onFrame(Duration realDt) {
                if (failed || finished) { return; }
                if (!ready) { begin(); return; }
                Window& w = Window::getMainWindow();
                uint64_t dt = uint64_t(realDt.nanoseconds());
                // 각본은 제 프레임 시간(1/60 초)으로: 실제 시간이면 끊긴 프레임에서 스텝이 잘려 입력과 어긋남(실행마다 길이 달라짐)
                if (gScript && frames < script.frameDts.size()) { dt = script.frameDts[frames]; }
                if (gMode == Mode::REPLAY) {
                    if (frames >= recorded.frameDts.size()) { return; }
                    dt = recorded.frameDts[frames];
                }
                if (w.isKeyDownNow(Key::G)) { game->setDebugDraw(!game->debugDraw()); }
                game->frame(readInput(w), dt);
                const uint64_t h = game->poseHash();
                if (gMode == Mode::RECORD) {
                    hashes.pushBack(h);
                    w.endInputFrame(dt);
                }
                else if (gMode == Mode::REPLAY) {
                    if (frames < expected.size() && expected[frames] == h) { ++matched; }
                    else if (firstDiff < 0) { firstDiff = int64_t(frames); }
                    replay.update(dt);
                }
                if (gScript) { feeder.update(dt); }
                ++frames;
                const bool scriptDone = gScript && feeder.finished();
                const bool replayDone = gMode == Mode::REPLAY && frames >= recorded.frameDts.size();
                if (scriptDone || replayDone || (gFrames > 0 && int64_t(frames) >= gFrames)) {
                    finish();
                    w.close();
                }
            }

        private:
            bool loadReplay(Window& w) {
                Array<uint8_t> bytes;
                if (!readFile(gFile.cStr(), &bytes)) { YR_LOG("[room3d] cannot read %s\n", gFile.cStr()); return false; }
                uint32_t n = 0;
                if (bytes.size() < 8 || std::memcmp(bytes.data(), FILE_MAGIC, 4) != 0) { YR_LOG("[room3d] not a recording: %s\n", gFile.cStr()); return false; }
                std::memcpy(&n, bytes.data() + 4, 4);
                const size_t head = 8 + size_t(n) * 8;
                if (bytes.size() < head) { YR_LOG("[room3d] truncated recording\n"); return false; }
                expected.resize(n);
                if (n) { std::memcpy(expected.data(), bytes.data() + 8, size_t(n) * 8); }
                if (recorded.load(bytes.data() + head, bytes.size() - head) != InputRecording::LoadResult::OK || recorded.frameDts.size() != n) {
                    YR_LOG("[room3d] bad input recording\n");
                    return false;
                }
                if (replay.load(recorded, &w) != InputReplay::Result::OK) { YR_LOG("[room3d] replay load\n"); return false; }
                return true;
            }

            void finish() {
                if (finished || !game) { return; }
                finished = true;
                const RoomGame::Stats& st = game->stats();
                const char* mode = gMode == Mode::RECORD ? "record" : gMode == Mode::REPLAY ? "replay" : "play";
                char tail[96] = "";
                if (gMode == Mode::REPLAY) {
                    std::snprintf(tail, sizeof tail, " matched=%u/%u first_diff=%lld", matched, uint32_t(expected.size()), (long long)firstDiff);
                    if (matched != expected.size() || frames != expected.size()) { gExit = 2; }
                }
                YR_LOG("[room3d] mode=%s frames=%u steps=%llu jumps=%u drops=%u sensors=%u max_y=%.2f crate=%.2f hash=%016llx%s\n", mode, frames,
                       (unsigned long long)st.steps, st.jumps, st.drops, st.sensors, st.maxY, st.crateMoved, (unsigned long long)game->poseHash(), tail);
                if (gMode == Mode::RECORD) {
                    Window& w = Window::getMainWindow();
                    if (w.isValid()) { w.stopInputRecording(); }
                    Array<uint8_t> rec;
                    recording.save(&rec);
                    FILE* f = std::fopen(gFile.cStr(), "wb");
                    const uint32_t n = uint32_t(hashes.size());
                    const bool ok = f && std::fwrite(FILE_MAGIC, 1, 4, f) == 4 && std::fwrite(&n, 4, 1, f) == 1 &&
                                    (n == 0 || std::fwrite(hashes.data(), 8, n, f) == n) && (rec.empty() || std::fwrite(rec.data(), 1, rec.size(), f) == rec.size());
                    if (f) { std::fclose(f); }
                    if (!ok) {
                        YR_LOG("[room3d] cannot write %s\n", gFile.cStr());
                        gExit = 1;
                    }
                    else { YR_LOG("[room3d] wrote %s (%u frames, %u records)\n", gFile.cStr(), n, uint32_t(recording.records.size())); }
                }
                std::fflush(stdout);
            }

            UniquePtr<PresentGraph> screen;
            bool targetAdded = false;
            // 소멸 순서(아래에서 위): 게임(장·월드) → 디버그 그리기(씬에서 뺌) → 보기 → 씬 → 파이프라인
            LitPipeline lit;
            Scene3D<> scene;
            View3D view;
            RenderPlan plan;   // --plan
            DebugDraw3D draw;
            AssetManager assets{ 1 };
            UniquePtr<RoomGame> game;
            UniquePtr<Frame> frameJob;
            uint32_t frames = 0;
            bool finished = false;
            // --script
            InputRecording script;
            InputReplay feeder;
            // --record
            InputRecording recording;
            Array<uint64_t> hashes;
            // --replay
            InputRecording recorded;
            InputReplay replay;
            Array<uint64_t> expected;
            uint32_t matched = 0;
            int64_t firstDiff = -1;
            bool ready = false;    // create 가 끝남
            bool failed = false;
        };

        void Frame::update(Duration dt) { app->onFrame(dt); }

        bool parseSize(const char* s, uint32_t* w, uint32_t* h) {
            char* end = nullptr;
            const unsigned long a = std::strtoul(s, &end, 10);
            if (!end || *end != 'x') { return false; }
            const unsigned long b = std::strtoul(end + 1, &end, 10);
            if (!end || *end != 0 || a == 0 || b == 0 || a > 8192 || b > 8192) { return false; }
            *w = uint32_t(a);
            *h = uint32_t(b);
            return true;
        }
    }

    WindowCreationOptions Room3DApp::windowOptions(int argc, char** argv) {
#ifdef __EMSCRIPTEN__
        Array<String> words{ "yerm_room3d" };
        if (char* query = yr_room3d_query_args()) {
            const String q = query;
            std::free(query);
            size_t i = 0;
            while (i < q.size()) {
                while (i < q.size() && q[i] == ' ') { ++i; }
                size_t j = i;
                while (j < q.size() && q[j] != ' ') { ++j; }
                if (j > i) { words.pushBack(q.substr(i, j - i)); }
                i = j;
            }
        }
        Array<char*> av;
        for (String& w : words) { av.pushBack(&w[0]); }
        argc = int(av.size());
        argv = av.data();
#endif
        for (int i = 1; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--size") && i + 1 < argc) {
                if (!parseSize(argv[++i], &gWidth, &gHeight)) { YR_LOG("[room3d] bad --size\n"); gExit = 1; }
            }
            else if (!std::strcmp(argv[i], "--hidden")) { gHidden = true; }
            else if (!std::strcmp(argv[i], "--plan")) { gPlan = true; }
            else if (!std::strcmp(argv[i], "--script")) { gScript = true; }
            else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) {
                gFrames = std::strtoll(argv[++i], nullptr, 10);
                if (gFrames <= 0) { YR_LOG("[room3d] bad --frames\n"); gExit = 1; }
            }
            else if ((!std::strcmp(argv[i], "--record") || !std::strcmp(argv[i], "--replay")) && i + 1 < argc) {
                if (gMode != Mode::PLAY) { YR_LOG("[room3d] --record and --replay are exclusive\n"); gExit = 1; }
                gMode = !std::strcmp(argv[i], "--record") ? Mode::RECORD : Mode::REPLAY;
                gFile = argv[++i];
            }
            else { YR_LOG("[room3d] unknown argument %s\n", argv[i]); gExit = 1; }
        }
        if (gScript && gMode == Mode::REPLAY) { YR_LOG("[room3d] --script and --replay are exclusive\n"); gExit = 1; }
        WindowCreationOptions o{};
        o.width = int(gWidth);
        o.height = int(gHeight);
        o.hidden = gHidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "room3d");
        return o;
    }

    void Room3DApp::start(int argc, char** argv) {
        (void)argc; (void)argv;
        if (gExit != 0) { Window::getMainWindow().close(); return; }
        (new RoomMain())->begin();   // 종료 콜백에서 스스로 지움
    }

    int Room3DApp::exitCode() { return gExit; }
}
