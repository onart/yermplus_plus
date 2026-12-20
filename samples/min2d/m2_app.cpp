// 최소 2D 견본(spec-61 Z0): 스프라이트 하나·글 한 줄을 장 하나(m2/min2d.yrstage)로 놓는 가장 작은 2D 앱.
// 빌드 모듈 고르기(Z)의 「최소 2D 앱」 측정 대상입니다. 앱 리포와 같은 길(yr_add_app, 들머리 yr::app)로 짓습니다.
// 측정 표지(바깥 측정 도구가 이 줄을 보고 프로세스 메모리를 읽음):
//   "[min2d] mark pre"    windowOptions 끝 — 창·그래픽스를 만들기 전(올라온 실행 파일·정적 자료·CRT·정적 초기화만)
//   "[min2d] mark init"   start 첫머리 — 엔진 초기화(창·그래픽스) 끝, 앱 객체 없음
//   "[min2d] mark stage"  장을 놓고 두 프레임 그린 뒤
//   웹·android 는 표지 줄 뒤에 "[min2d] mem <표지> ..." 로 스스로 읽은 값을 찍습니다(웹: wasm 힙 크기·malloc 사용량,
//   android: malloc 사용량·/proc/self/status 의 VmSize·VmRSS). Windows 는 바깥 도구가 읽습니다.
//   표지마다 --hold-ms 만큼 주 스레드를 재워 읽는 동안 상태가 그대로이게 합니다.
// 명령줄: [--hidden] [--frames N] [--hold-ms M]   N 프레임 뒤 "[min2d] ok frames=<n>" 을 찍고 닫음(0·없음이면 손으로 닫을 때까지)
// 종료 코드: 0 성공, 1 준비 실패.
#include "core/yr_app_entry.h"
#include "core/yr_app.h"
#include "core/yr_asset_manager.h"
#include "core/yr_gfx.h"
#include "core/yr_log.h"
#include "core/yr_stage.h"
#include "core/yr_stage_record.h"
#include "core/yr_system.h"
#include "core/yr_texture_asset.h"
#include "core/yr_unique_ptr.h"
#include "core/yr_update.h"
#include "font/yr_font_asset.h"
#include "platform/yr_file.h"
#include "platform/yr_gui.h"
#include "scene/yr_stage_scene2d.h"
#include "min2d_pack_yrpack.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
#   include <malloc.h>
#endif
#if defined(__EMSCRIPTEN__)
#   include <emscripten/heap.h>
#endif

namespace yr::min2d {
    namespace {
        int gFrames = 0;
        int gHoldMs = 0;
        bool gHidden = false;
        int gExit = 0;

        void mark(const char* what) {
            YR_LOG("[min2d] mark %s\n", what);
#if defined(__EMSCRIPTEN__)
            const struct mallinfo mi = mallinfo();
            YR_LOG("[min2d] mem %s heap=%zu arena=%zu used=%zu\n", what, size_t(emscripten_get_heap_size()), size_t(mi.arena), size_t(mi.uordblks));
#elif defined(__ANDROID__)
            const struct mallinfo mi = mallinfo();
            char vm[160] = "";
            if (FILE* f = std::fopen("/proc/self/status", "r")) {
                char line[128];
                size_t n = 0;
                while (std::fgets(line, sizeof line, f)) {
                    if (!std::strncmp(line, "VmSize:", 7) || !std::strncmp(line, "VmRSS:", 6)) {
                        line[std::strcspn(line, "\n")] = 0;
                        n += size_t(std::snprintf(vm + n, sizeof vm - n, " %s", line));
                        if (n >= sizeof vm) { break; }
                    }
                }
                std::fclose(f);
            }
            YR_LOG("[min2d] mem %s arena=%zu used=%zu%s\n", what, size_t(mi.arena), size_t(mi.uordblks), vm);
#endif
            std::fflush(stdout);
            if (gHoldMs > 0) { sleepFor(Duration::ms(gHoldMs)); }
        }

        class Min2DApp final : public Updatee {
        public:
            ~Min2DApp() override {
                stage.unload();
                if (targetAdded) { view.removeTarget(screen.get()); }
            }

            bool create() {
                if (!attachAssetPack(min2d_pack_yrpack, min2d_pack_yrpack_size)) { YR_LOG("[min2d] pack attach failed\n"); return false; }
                Window& w = Window::getMainWindow();
                screen = makeUnique<PresentGraph>(w);
                RenderPassCreationOptions so;
                so.color[0].clear[0] = 0.12f;
                so.color[0].clear[1] = 0.14f;
                so.color[0].clear[2] = 0.18f;
                so.color[0].clear[3] = 1.0f;
                screen->setPassOptions(so);
                if (!pipe.create()) { YR_LOG("[min2d] pipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                assets = makeUnique<AssetManager>(0u);
#else
                assets = makeUnique<AssetManager>(1u);
#endif
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                context = makeUnique<StageScene2DContext>(&scene, &pipe);
                if (!context->registerParts(registry)) { YR_LOG("[min2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, "m2/min2d.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[min2d] stage state=%u reason=%u result=%u failures=%u\n", unsigned(stage.state()), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), unsigned(stage.failures()));
                    return false;
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera2D>();
                if (!cam || !cam->rig) { YR_LOG("[min2d] no camera\n"); return false; }
                view.camera.attachTo(&cam->rig->transform);
                if (!view.addScene(&scene) || !view.addTarget(screen.get(), 0, &pipe.pass(), 1)) { YR_LOG("[min2d] view\n"); return false; }
                targetAdded = true;
                return true;
            }

            void update(Duration) override {
                if (!created) {
                    if (!Graphics::isDeviceReady()) { return; }
                    created = true;
                    if (!create()) {
                        gExit = 1;
                        Window::getMainWindow().close();
                        return;
                    }
                }
                ++frames;
                if (frames == 3) { mark("stage"); }
                if (gFrames > 0 && frames >= gFrames) {
                    YR_LOG("[min2d] ok frames=%d\n", frames);
                    Window::getMainWindow().close();
                }
            }

        private:
            // 소멸 순서: 장(엔티티) → 맥락 → 씬·보기
            UniquePtr<PresentGraph> screen;
            bool targetAdded = false;
            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            UniquePtr<AssetManager> assets;
            UniquePtr<StageScene2DContext> context;
            StageRegistry registry;
            Stage stage;
            bool created = false;
            int frames = 0;
        };
    }
}

namespace yr::app {
    WindowCreationOptions windowOptions(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--hidden")) { min2d::gHidden = true; }
            else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) { min2d::gFrames = std::atoi(argv[++i]); }
            else if (!std::strcmp(argv[i], "--hold-ms") && i + 1 < argc) { min2d::gHoldMs = std::atoi(argv[++i]); }
        }
        WindowCreationOptions o{};
        o.width = 640;
        o.height = 480;
        o.hidden = min2d::gHidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "min2d");
        min2d::mark("pre");
        return o;
    }

    void start(int, char**) {
        min2d::mark("init");
        min2d::Min2DApp* a = new min2d::Min2DApp();
        Context::callOnTerminate([a] { delete a; });
    }

    int exitCode() { return min2d::gExit; }
}
