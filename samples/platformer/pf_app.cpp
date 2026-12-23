#include "pf_app.h"
#include "pf_game.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_input_record.h"
#include "../../src/scene/yr_input_replay.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// 웹 인자: 명령줄이 없으므로 URL 쿼리 ?yr_args=... 하나를 공백으로 잘라 씁니다(라이팅 실험장·gputest 와 같은 꼴).
EM_JS_DEPS(yr_platformer, "$stringToNewUTF8");
EM_JS(char*, yr_platformer_query_args, (), {
    const v = new URLSearchParams(location.search).get('yr_args');
    return v === null ? 0 : stringToNewUTF8(v);
});
#endif

namespace yr::pf {
    namespace {
        enum class Mode { PLAY, RECORD, REPLAY };

        int gExit = 0;
        uint32_t gWidth = 960, gHeight = 540;
        bool gHidden = false, gScript = false;
        int64_t gFrames = 0;   // 0 = 손으로 닫을 때까지
        Mode gMode = Mode::PLAY;
        String gFile;

        constexpr char FILE_MAGIC[4] = { 'P', 'F', 'R', '1' };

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

        class PlatformerMain;

        /// 프레임마다(그리기 앞): 입력 → 게임 → 녹화·재생.
        class Frame final : public Updatee {
        public:
            explicit Frame(PlatformerMain* a) : Updatee(Duration::zero(), PRIORITY_RENDER - 1), app(a) {}
            void update(Duration dt) override;
        private:
            PlatformerMain* app;
        };

        class PlatformerMain {
        public:
            PlatformerMain() {
                Context::callOnTerminate([this] {
                    finish();
                    delete this;
                });
            }

            ~PlatformerMain() {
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
                RenderPassCreationOptions so;
                so.color[0].clear[0] = 0.36f;
                so.color[0].clear[1] = 0.56f;
                so.color[0].clear[2] = 0.78f;
                so.color[0].clear[3] = 1.0f;
                screen->setPassOptions(so);
                if (!pipe.create()) { YR_LOG("[platformer] pipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!PlatformerGame::attachPack()) { return false; }
                PlatformerGame::addLoaders(assets);
                game = makeUnique<PlatformerGame>();
                if (!game->create(assets, &scene, &pipe)) { return false; }
                CameraRig2D* rig = game->camera();
                if (!rig) { YR_LOG("[platformer] no camera\n"); return false; }
                view.camera.attachTo(&rig->transform);
                if (!view.addScene(&scene) || !view.addTarget(screen.get(), 0, &pipe.pass(), 1)) { YR_LOG("[platformer] view\n"); return false; }
                targetAdded = true;
                fitView();

                if (gScript) {
                    buildDemoScript(&script);
                    if (feeder.load(script, &w) != InputReplay::Result::OK) { YR_LOG("[platformer] script\n"); return false; }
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
                fitView();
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
            /// 창 크기를 카메라 화면 크기로(논리 픽셀 = 창 픽셀, 확대는 장의 zoom).
            void fitView() {
                int width = 0, height = 0;
                Window::getMainWindow().getSize(&width, &height);
                if (width <= 0 || height <= 0 || (width == lastW && height == lastH)) { return; }
                lastW = width;
                lastH = height;
                game->camera()->setViewSize(vec2(float(width), float(height)));
            }

            bool loadReplay(Window& w) {
                Array<uint8_t> bytes;
                if (!readFile(gFile.cStr(), &bytes)) { YR_LOG("[platformer] cannot read %s\n", gFile.cStr()); return false; }
                uint32_t n = 0;
                if (bytes.size() < 8 || std::memcmp(bytes.data(), FILE_MAGIC, 4) != 0) { YR_LOG("[platformer] not a recording: %s\n", gFile.cStr()); return false; }
                std::memcpy(&n, bytes.data() + 4, 4);
                const size_t head = 8 + size_t(n) * 8;
                if (bytes.size() < head) { YR_LOG("[platformer] truncated recording\n"); return false; }
                expected.resize(n);
                if (n) { std::memcpy(expected.data(), bytes.data() + 8, size_t(n) * 8); }
                if (recorded.load(bytes.data() + head, bytes.size() - head) != InputRecording::LoadResult::OK || recorded.frameDts.size() != n) {
                    YR_LOG("[platformer] bad input recording\n");
                    return false;
                }
                if (replay.load(recorded, &w) != InputReplay::Result::OK) { YR_LOG("[platformer] replay load\n"); return false; }
                return true;
            }

            void finish() {
                if (finished || !game) { return; }
                finished = true;
                const PlatformerGame::Stats& st = game->stats();
                const char* mode = gMode == Mode::RECORD ? "record" : gMode == Mode::REPLAY ? "replay" : "play";
                char tail[96] = "";
                if (gMode == Mode::REPLAY) {
                    std::snprintf(tail, sizeof tail, " matched=%u/%u first_diff=%lld", matched, uint32_t(expected.size()), (long long)firstDiff);
                    if (matched != expected.size() || frames != expected.size()) { gExit = 2; }
                }
                YR_LOG("[platformer] mode=%s frames=%u steps=%llu jumps=%u drops=%u hash=%016llx%s\n", mode, frames, (unsigned long long)st.steps, st.jumps,
                       st.drops, (unsigned long long)game->poseHash(), tail);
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
                        YR_LOG("[platformer] cannot write %s\n", gFile.cStr());
                        gExit = 1;
                    }
                    else { YR_LOG("[platformer] wrote %s (%u frames, %u records)\n", gFile.cStr(), n, uint32_t(recording.records.size())); }
                }
                std::fflush(stdout);
            }

            UniquePtr<PresentGraph> screen;
            bool targetAdded = false;
            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            AssetManager assets{ 1 };
            UniquePtr<PlatformerGame> game;
            UniquePtr<Frame> frameJob;
            int lastW = 0, lastH = 0;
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

    WindowCreationOptions PlatformerApp::windowOptions(int argc, char** argv) {
#ifdef __EMSCRIPTEN__
        Array<String> words{ "yerm_platformer" };
        if (char* query = yr_platformer_query_args()) {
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
                if (!parseSize(argv[++i], &gWidth, &gHeight)) { YR_LOG("[platformer] bad --size\n"); gExit = 1; }
            }
            else if (!std::strcmp(argv[i], "--hidden")) { gHidden = true; }
            else if (!std::strcmp(argv[i], "--script")) { gScript = true; }
            else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) {
                gFrames = std::strtoll(argv[++i], nullptr, 10);
                if (gFrames <= 0) { YR_LOG("[platformer] bad --frames\n"); gExit = 1; }
            }
            else if ((!std::strcmp(argv[i], "--record") || !std::strcmp(argv[i], "--replay")) && i + 1 < argc) {
                if (gMode != Mode::PLAY) { YR_LOG("[platformer] --record and --replay are exclusive\n"); gExit = 1; }
                gMode = !std::strcmp(argv[i], "--record") ? Mode::RECORD : Mode::REPLAY;
                gFile = argv[++i];
            }
            else { YR_LOG("[platformer] unknown argument %s\n", argv[i]); gExit = 1; }
        }
        if (gScript && gMode == Mode::REPLAY) { YR_LOG("[platformer] --script and --replay are exclusive\n"); gExit = 1; }
        WindowCreationOptions o{};
        o.width = int(gWidth);
        o.height = int(gHeight);
        o.hidden = gHidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "platformer");
        return o;
    }

    void PlatformerApp::start(int argc, char** argv) {
        (void)argc; (void)argv;
        if (gExit != 0) { Window::getMainWindow().close(); return; }
        (new PlatformerMain())->begin();   // 종료 콜백에서 스스로 지움
    }

    int PlatformerApp::exitCode() { return gExit; }
}
