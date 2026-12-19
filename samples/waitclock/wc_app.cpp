#include "wc_app.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_settings.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#elif !defined(YR_PLATFORM_WEB)
#   include <time.h>
#endif

namespace yr::wc {
    namespace {
        int gExit = 0;
        uint32_t gWidth = 320, gHeight = 96;
        bool gHidden = false;
        int64_t gSeconds = 0;   // 0 = 손으로 닫을 때까지

        /// 프로세스 CPU 시간(사용자 + 커널, ns). 모르면 -1.
        int64_t processCpuNs() {
#if defined(YR_PLATFORM_WINDOWS)
            FILETIME c, e, k, u;
            if(!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return -1;
            const uint64_t kk = (uint64_t(k.dwHighDateTime) << 32) | k.dwLowDateTime;
            const uint64_t uu = (uint64_t(u.dwHighDateTime) << 32) | u.dwLowDateTime;
            return int64_t((kk + uu) * 100);
#elif defined(YR_PLATFORM_WEB)
            return -1;
#else
            timespec ts{};
            if(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0) return -1;
            return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
#endif
        }

        // 7 획 숫자의 획(a 위, b 오른쪽 위, c 오른쪽 아래, d 아래, e 왼쪽 아래, f 왼쪽 위, g 가운데)이 켜지는 비트.
        constexpr uint8_t DIGIT_SEGMENTS[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
        constexpr uint32_t COLORS[3] = { 0xFF40E0FFu, 0xFF60FF60u, 0xFFFFA040u };   // 0xAABBGGRR

        class ClockApp;

        /// 1 초 주기: 시각을 다시 그리고 --seconds 가 지났으면 닫습니다.
        class Second final : public Updatee {
        public:
            explicit Second(ClockApp* a) : Updatee(Duration::s(1)), app(a) {}
            void update(Duration) override;
        private:
            ClockApp* app;
        };

        /// 매 tick(대기 꼴에서는 루프를 깨우지 않음): tick 을 세고 누르기를 봅니다.
        class EveryTick final : public Updatee {
        public:
            explicit EveryTick(ClockApp* a) : Updatee(Duration::zero(), PRIORITY_RENDER - 1), app(a) {}
            void update(Duration) override;
        private:
            ClockApp* app;
        };

        class ClockApp {
        public:
            ClockApp() : measureStart(TimePoint::now()), cpu0(processCpuNs()) {
                Context::callOnTerminate([this] {
                    summary();
                    delete this;
                });
            }

            bool create() {
                // 고른 색을 기억(spec-55 ST3 견본): 앱 설정 저장소에서 읽고, 바꿀 때 set 만 — 파일 쓰기는 엔진이 수명 이벤트(android onPause·
                // web 탭 숨김·창 닫기)에 자동으로.
                const int64_t saved = prefs.getInt("clock.color", 0);
                color = saved >= 0 && saved < 3 ? uint32_t(saved) : 0;
                Window& w = Window::getMainWindow();
                screen = makeUnique<PresentGraph>(w);
                RenderPassCreationOptions so;
                so.color[0].clear[0] = 0.06f;
                so.color[0].clear[1] = 0.06f;
                so.color[0].clear[2] = 0.08f;
                so.color[0].clear[3] = 1.0f;
                screen->setPassOptions(so);
                if(!pipe.create() || !mat.create(pipe)) { YR_LOG("[waitclock] pipeline\n"); return false; }
                clock.item.setMaterial(&mat);
                redraw();   // 모양이 있어야 지역 AABB 가 생겨 장면에 넣을 수 있음
                if(!scene.add(&clock.item)) { YR_LOG("[waitclock] scene\n"); return false; }
                if(!view.addScene(&scene) || !view.addTarget(screen.get(), 0, &pipe.pass(), 1)) { YR_LOG("[waitclock] view\n"); return false; }
                targetAdded = true;
                second = makeUnique<Second>(this);
                tick = makeUnique<EveryTick>(this);
                return true;
            }

            ~ClockApp() {
                tick.reset();
                second.reset();
                if(targetAdded) { view.removeTarget(screen.get()); }
            }

            void onSecond() {
                redraw();
                if(!warm) {
                    // 첫 1 초(창·장치·파이프라인 준비)는 빼고 잽니다 — 대기 꼴은 그 몫이 나머지보다 큼.
                    warm = true;
                    measureStart = TimePoint::now();
                    cpu0 = processCpuNs();
                    ticks = 0;
                    idle = Duration{};
                    for(uint64_t& n : byReason) n = 0;
                }
                if(gSeconds > 0 && TimePoint::now() - measureStart >= Duration::s(gSeconds)) {
                    Window::getMainWindow().close();
                }
            }

            void onTick() {
                ++ticks;
                const BitFlags<WakeReason> r = Context::wakeReasons();
                for(uint32_t b = 0; b < 6; ++b) { if(r.has(WakeReason(1u << b))) ++byReason[b]; }
                if(!r.any()) ++byReason[6];
                idle += Context::idleTime();
                Window& w = Window::getMainWindow();
                if(w.isKeyDownNow(MouseButton::LEFT) || !w.touches().empty()) {
                    color = (color + 1) % 3;
                    prefs.setInt("clock.color", color);
                    redraw();
                }
            }

        private:
            /// 지금 시각(지역 시간)을 7 획 숫자로 펼칩니다. 창 크기에 맞춰 늘입니다(6 자리 + 콜론 둘).
            void redraw() {
                const std::time_t t = std::time(nullptr);
                std::tm lt{};
#if defined(_MSC_VER)
                localtime_s(&lt, &t);
#else
                localtime_r(&t, &lt);
#endif
                const int digits[6] = { lt.tm_hour / 10, lt.tm_hour % 10, lt.tm_min / 10, lt.tm_min % 10, lt.tm_sec / 10, lt.tm_sec % 10 };
                const float unit = float(gWidth) / 34.0f;          // 숫자 넓이 4 + 사이 1, 콜론 2 → 6·5 + 2·2 = 34 칸
                const float dw = unit * 4.0f, dh = (float(gHeight) * 0.8f < dw * 2.0f) ? float(gHeight) * 0.8f : dw * 2.0f, th = unit * 0.7f;
                const float top = (float(gHeight) - dh) * 0.5f;
                const uint32_t c = COLORS[color];
                shapes.clear();
                float x = unit * 0.5f;
                for(int i = 0; i < 6; ++i) {
                    const uint8_t seg = DIGIT_SEGMENTS[digits[i]];
                    const float l = x, r = x + dw, m = top + dh * 0.5f, b = top + dh;
                    const vec2 hh(dw * 0.5f - th * 0.5f, th * 0.5f), vh(th * 0.5f, dh * 0.25f - th * 0.5f);
                    if(seg & 0x01) shapes.pushBack(SdfShape::roundRect(vec2((l + r) * 0.5f, top + th * 0.5f), hh, th * 0.5f, c));
                    if(seg & 0x02) shapes.pushBack(SdfShape::roundRect(vec2(r - th * 0.5f, top + dh * 0.25f), vh, th * 0.5f, c));
                    if(seg & 0x04) shapes.pushBack(SdfShape::roundRect(vec2(r - th * 0.5f, top + dh * 0.75f), vh, th * 0.5f, c));
                    if(seg & 0x08) shapes.pushBack(SdfShape::roundRect(vec2((l + r) * 0.5f, b - th * 0.5f), hh, th * 0.5f, c));
                    if(seg & 0x10) shapes.pushBack(SdfShape::roundRect(vec2(l + th * 0.5f, top + dh * 0.75f), vh, th * 0.5f, c));
                    if(seg & 0x20) shapes.pushBack(SdfShape::roundRect(vec2(l + th * 0.5f, top + dh * 0.25f), vh, th * 0.5f, c));
                    if(seg & 0x40) shapes.pushBack(SdfShape::roundRect(vec2((l + r) * 0.5f, m), hh, th * 0.5f, c));
                    x += dw + unit;
                    if(i == 1 || i == 3) {
                        shapes.pushBack(SdfShape::circle(vec2(x + unit * 0.5f, top + dh * 0.3f), th * 0.6f, c));
                        shapes.pushBack(SdfShape::circle(vec2(x + unit * 0.5f, top + dh * 0.7f), th * 0.6f, c));
                        x += unit * 2.0f;
                    }
                }
                clock.setShapes(shapes.data(), uint32_t(shapes.size()));
            }

            void summary() {
                const Duration run = TimePoint::now() - measureStart;
                const int64_t cpu1 = processCpuNs();
                const double secs = double(run.nanoseconds()) / 1e9;
#if defined(YR_WAIT_LOOP)
                const char* mode = "wait";
#else
                const char* mode = "busy";
#endif
                YR_LOG("[waitclock] mode=%s backend=%s seconds=%.2f ticks=%llu ticks_per_s=%.2f idle_ms=%.1f cpu_ms=%.1f\n", mode, backendName(), secs,
                       (unsigned long long)ticks, secs > 0 ? double(ticks) / secs : 0.0, double(idle.nanoseconds()) / 1e6,
                       (cpu0 >= 0 && cpu1 >= 0) ? double(cpu1 - cpu0) / 1e6 : -1.0);
                YR_LOG("[waitclock] reasons input=%llu window=%llu timer=%llu wake=%llu engine=%llu hold=%llu none=%llu\n",
                       (unsigned long long)byReason[0], (unsigned long long)byReason[1], (unsigned long long)byReason[2], (unsigned long long)byReason[3],
                       (unsigned long long)byReason[4], (unsigned long long)byReason[5], (unsigned long long)byReason[6]);
                std::fflush(stdout);
            }

            TimePoint measureStart;   // 잰 구간의 시작(첫 1 초 주기에서 다시 잡음)
            bool warm = false;
            int64_t cpu0;
            uint64_t ticks = 0;
            uint64_t byReason[7] = {};   // INPUT WINDOW TIMER WAKE ENGINE HOLD, 마지막은 원인 없음(늘 도는 꼴)
            Duration idle{};
            uint32_t color = 0;
            Settings prefs{ "waitclock" };   // storageFolder(SETTINGS)/waitclock.json
            UniquePtr<PresentGraph> screen;
            bool targetAdded = false;
            SpritePipeline pipe;
            ShapeMaterial mat;
            ShapeRenderer clock;
            Array<SdfShape> shapes;
            Scene2D<> scene;
            View2D view;
            UniquePtr<Second> second;
            UniquePtr<EveryTick> tick;
        };

        void Second::update(Duration) { app->onSecond(); }
        void EveryTick::update(Duration) { app->onTick(); }

        bool parseSize(const char* s, uint32_t* w, uint32_t* h) {
            char* end = nullptr;
            const unsigned long a = std::strtoul(s, &end, 10);
            if(!end || *end != 'x') return false;
            const unsigned long b = std::strtoul(end + 1, &end, 10);
            if(!end || *end != 0 || a == 0 || b == 0 || a > 8192 || b > 8192) return false;
            *w = uint32_t(a);
            *h = uint32_t(b);
            return true;
        }
    }

    WindowCreationOptions WaitClockApp::windowOptions(int argc, char** argv) {
        for(int i = 1; i < argc; ++i) {
            if(!std::strcmp(argv[i], "--size") && i + 1 < argc) {
                if(!parseSize(argv[++i], &gWidth, &gHeight)) { YR_LOG("[waitclock] bad --size\n"); gExit = 1; }
            }
            else if(!std::strcmp(argv[i], "--hidden")) gHidden = true;
            else if(!std::strcmp(argv[i], "--seconds") && i + 1 < argc) {
                gSeconds = std::strtoll(argv[++i], nullptr, 10);
                if(gSeconds <= 0) { YR_LOG("[waitclock] bad --seconds\n"); gExit = 1; }
            }
            else { YR_LOG("[waitclock] unknown argument %s\n", argv[i]); gExit = 1; }
        }
        WindowCreationOptions o{};
        o.width = int(gWidth);
        o.height = int(gHeight);
        o.hidden = gHidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "waitclock");
        return o;
    }

    void WaitClockApp::start(int argc, char** argv) {
        (void)argc; (void)argv;
        if(gExit != 0) { Window::getMainWindow().close(); return; }
        ClockApp* app = new ClockApp();
        if(!app->create()) {
            gExit = 1;
            Window::getMainWindow().close();
        }
    }

    int WaitClockApp::exitCode() { return gExit; }
}
