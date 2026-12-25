// waitloop 블록(spec-49 EL4 — 이벤트 대기 루프). 대기 꼴 시험 앱 yerm_gputest_wait_<b>(YR_WAIT_LOOP)에만 등록합니다(yr_gputest_blocks.cpp).
// 찍는 그림은 검사하지 않습니다(--frames 1). 틀이 찍기를 마치고 홀드를 놓은 뒤(블록만 busy) 아래 단계를 차례로 잽니다.
//   SLEEP  주기 작업·홀드 없이 2 초. 다른 스레드(웹은 타이머)가 2 초 뒤 Context::wake. 그동안 tick 수(깨운 tick 빼고) ≤ 2,
//          깨운 tick 의 원인 WAKE·지연 ≤ 50 ms·Context::idleTime ≥ 1.8 s·FrameStats.idleTime > 0. 프로세스 CPU 시간은 기록만.
//   TIMER  100 ms 주기 Updatee 10 번. 첫 번부터 잰 벽시계 늦음(평균·최대 ≤ 50 ms), 그 tick 들의 원인 TIMER, tick 수 ≤ 12.
//   INPUT  300 ms 뒤 진짜 OS 입력(windows: 창에 WM_KEYDOWN·UP 을 PostMessage, android: Instrumentation.sendKeyDownUpSync,
//          웹: window 에 KeyboardEvent dispatchEvent). 그 tick 의 원인 INPUT·지연 ≤ 50 ms. linux 는 건너뜀(skip=OS_INPUT).
//   ENGINE injectInput(KEY_DOWN·UP) → 다음 tick 원인 ENGINE. 이어 injectClipboard + requestClipboardText → 2 tick 안에 콜백(같은 글).
//   HOLD   FrameHold 를 500 ms 쥠 → 그동안 tick 10~45(표시가 없으니 1/60 초씩 쉼 — 헛돌지 않음), 모두 원인 HOLD.
//   KEYBOARD (android 만) 소프트 키보드를 띄우고 올라온 채로 스스로 닫음 → 액티비티가 파괴된 뒤 키보드 연결이 닫힐 때 크래시가 없어야 함
//          (앱 요청 E38 — 결과 파일을 남긴 뒤의 일이라 adb logcat -b crash 로 봄). 화면이 잠겨 안 올라오면 1.5 초 뒤 넘어감(shown=0).
// 단계마다 한도 3 초(지킴이 — 다른 스레드·웹 타이머가 Context::wake). 수치는 "[waitloop] ..." 줄로 냅니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_bitflags.h"
#include "../../src/core/yr_frame_stats.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_system.h"
#include "../../src/core/yr_thread_pool.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_gui_internal.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

#include <atomic>
#include <cstring>

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#elif defined(YR_PLATFORM_ANDROID)
#   include <jni.h>
#   include <time.h>
#   include <dirent.h>
#   include <cstdio>
#   include <cstdlib>
#elif defined(YR_PLATFORM_WEB)
#   include <emscripten.h>
#else
#   include <time.h>
#endif

#if !defined(YR_WAIT_LOOP)
#   error "block_waitloop.cpp 은 대기 꼴 시험 앱(yerm_gputest_wait_<b>, YR_WAIT_LOOP)에만 들어갑니다."
#endif

namespace yr {
    namespace {
        constexpr Duration SLEEP_LEN = Duration::s(2);
        constexpr Duration PHASE_LIMIT = Duration::s(3);
        constexpr Duration LATENCY_LIMIT = Duration::ms(50);
        constexpr Duration TIMER_PERIOD = Duration::ms(100);
        constexpr uint32_t TIMER_CALLS = 10;
        constexpr Duration INPUT_DELAY = Duration::ms(300);
        constexpr Duration HOLD_LEN = Duration::ms(500);
        constexpr Duration KEYBOARD_LIMIT = Duration::ms(1500);
        constexpr uint32_t HOLD_MAX_TICKS = 45;   // 500 ms / (1/60 초) = 30 에 여유

        /// 프로세스 CPU 시간(사용자 + 커널). 모르면 -1.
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

        enum class Phase : uint8_t { START, SLEEP, TIMER, INPUT, ENGINE_INJECT, ENGINE_CLIPBOARD, HOLD, KEYBOARD, DONE };

        class WaitLoopBlock;

        /// 매 tick 부름(대기 꼴에서는 루프를 깨우지 않음). 틀 뒤에 돌아, 틀이 같은 tick 에 놓은 홀드를 봅니다.
        class Watch final : public Updatee {
        public:
            explicit Watch(WaitLoopBlock* b) : Updatee(Duration::zero(), PRIORITY_RENDER + 2), block(b) {}
            void update(Duration) override;
        private:
            WaitLoopBlock* block;
        };

        /// TIMER 단계의 100 ms 주기 작업.
        class Periodic final : public Updatee {
        public:
            explicit Periodic(WaitLoopBlock* b) : Updatee(TIMER_PERIOD), block(b) {}
            void update(Duration) override;
        private:
            WaitLoopBlock* block;
        };

        class WaitLoopBlock final : public GpuTestBlock {
        public:
            WaitLoopBlock()
#if !defined(YR_PLATFORM_WEB)
                : pool(2)
#endif
            {}

            ~WaitLoopBlock() override {
                stopHelpers.store(true);
                periodic.reset();
                watch.reset();
                hold.reset();
                // pool 의 소멸자가 도는 work 를 기다림(work 는 stopHelpers 를 50 ms 마다 봄)
            }

            bool setup(PassGraph& target) override {
                (void)target;
                watch = makeUnique<Watch>(this);
                return true;
            }

            bool busy() const override { return phase != Phase::DONE; }
            bool passed() const override { return phase == Phase::DONE && ok; }

            void onTick() {
                const TimePoint now = TimePoint::now();
                const BitFlags<WakeReason> reasons = Context::wakeReasons();
                if(phase == Phase::DONE) return;
                if(phase == Phase::START) {
                    // 틀·읽기 펌프가 아직 쥠. 펌프는 자기 update 에서 놓으므로 이 tick 뒤에 0 이 될 수 있어 한 번 더 돌게 깨웁니다.
                    if(detail::frameHoldCount() != 0) { Context::wake(); return; }
                    beginSleep(now);
                    return;
                }
                if(now - phaseStart > PHASE_LIMIT) {
                    YR_LOG("[waitloop] FAIL phase %u timed out (%lld ms)\n", unsigned(phase), (long long)(now - phaseStart).milliseconds());
                    ok = false;
                    finish();
                    return;
                }
                ++phaseTicks;
                switch(phase) {
                    case Phase::SLEEP: {
                        if(!reasons.has(WakeReason::WAKE)) {
                            // 창·입력 사건(INPUT·WINDOW)은 OS 가 보낸 것이라 따로 셉니다(android 는 막 뜬 뒤 초점·insets 가 늦게 옴).
                            // 그 밖의 원인(TIMER·ENGINE·HOLD)이나 원인 없는 tick 이 루프가 잘못 깬 것입니다.
                            const bool os = reasons.has(WakeReason::INPUT) || reasons.has(WakeReason::WINDOW);
                            if(os) ++osTicks;
                            else ++strayTicks;
                            if(osTicks + strayTicks <= 16) {
                                uint32_t bits = 0;
                                for(uint32_t b = 0; b < 6; ++b) { if(reasons.has(WakeReason(1u << b))) bits |= 1u << b; }
                                YR_LOG("[waitloop] sleep %s tick at %.1f ms reasons 0x%x\n", os ? "os" : "stray", ms(now - phaseStart), bits);
                            }
                            return;
                        }
                        const Duration lat = now - TimePoint::sinceEpoch(Duration::ns(wakeAt.load()));
                        const Duration idle = Context::idleTime();
                        const FrameStats fs = Context::frameStats();
                        const int64_t cpu1 = processCpuNs();
#if defined(YR_PLATFORM_ANDROID) || defined(YR_PLATFORM_LINUX)
                        logThreadCpu();
#endif
                        const int64_t cpu = (cpu0 >= 0 && cpu1 >= 0) ? cpu1 - cpu0 : -1;
                        YR_LOG("[waitloop] sleep: os_ticks=%u stray_ticks=%u wake_latency_ms=%.3f idle_ms=%.1f stats_idle_ms=%.1f cpu_ms=%.3f\n", osTicks, strayTicks,
                               ms(lat), ms(idle), ms(fs.idleTime), cpu >= 0 ? double(cpu) / 1e6 : -1.0);
                        check(strayTicks == 0, "sleep: stray ticks (not OS events) > 0");
                        check(lat <= LATENCY_LIMIT, "sleep: wake latency > 50 ms");
                        check(idle >= Duration::ms(1800), "sleep: idleTime < 1.8 s");
                        check(fs.idleTime > Duration::zero(), "sleep: FrameStats.idleTime == 0");
                        phase = Phase::TIMER;
                        phaseStart = now;
                        phaseTicks = 0;
                        timerCalls = 0;
                        timerLateSum = Duration::zero();
                        timerLateMax = Duration::zero();
                        timerEarlyMax = Duration::zero();
                        timerNoReason = 0;
                        periodic = makeUnique<Periodic>(this);
                        guard(now);
                        return;
                    }
                    case Phase::TIMER: {
                        if(!reasons.has(WakeReason::TIMER)) ++timerNoReason;
                        if(timerCalls < TIMER_CALLS) return;
                        periodic.reset();
                        YR_LOG("[waitloop] timer: calls=%u ticks=%u ticks_without_timer=%u late_avg_ms=%.3f late_max_ms=%.3f early_max_ms=%.3f\n", timerCalls, phaseTicks,
                               timerNoReason, ms(timerLateSum) / double(timerCalls - 1), ms(timerLateMax), ms(timerEarlyMax));
                        check(phaseTicks <= TIMER_CALLS + 2, "timer: ticks > calls + 2");
                        check(timerNoReason <= 1, "timer: ticks without TIMER > 1");
                        check(timerLateMax <= LATENCY_LIMIT, "timer: lateness > 50 ms");
                        check(timerEarlyMax <= LATENCY_LIMIT, "timer: earliness > 50 ms");
                        beginInput(now);
                        return;
                    }
                    case Phase::INPUT: {
#if defined(YR_PLATFORM_LINUX)
                        (void)reasons;
#else
                        if(!reasons.has(WakeReason::INPUT)) {
                            if(reasons.has(WakeReason::WAKE) && inputFailed.load()) {
                                YR_LOG("[waitloop] FAIL input: could not post OS input\n");
                                ok = false;
                                beginEngine(now);
                            }
                            else ++strayTicks;
                            return;
                        }
#   if defined(YR_PLATFORM_WEB)
                        const double latMs = EM_ASM_DOUBLE({ return performance.now() - (Module.yrWlInputAt || 0); });
#   else
                        const double latMs = ms(now - TimePoint::sinceEpoch(Duration::ns(inputAt.load())));
#   endif
                        YR_LOG("[waitloop] input: stray_ticks=%u latency_ms=%.3f\n", strayTicks, latMs);
                        check(strayTicks <= 2, "input: stray ticks > 2");
                        check(latMs <= double(LATENCY_LIMIT.milliseconds()), "input: latency > 50 ms");
#endif
                        beginEngine(now);
                        return;
                    }
                    case Phase::ENGINE_INJECT: {
                        const Duration lat = now - engineAt;
                        YR_LOG("[waitloop] engine inject: engine=%d latency_ms=%.3f\n", reasons.has(WakeReason::ENGINE) ? 1 : 0, ms(lat));
                        check(reasons.has(WakeReason::ENGINE), "engine: injectInput tick without ENGINE");
                        check(lat <= LATENCY_LIMIT, "engine: injectInput latency > 50 ms");
                        Window& w = Window::getMainWindow();
                        static const char TEXT[] = "waitloop clip";
                        w.injectClipboard(TEXT, sizeof(TEXT) - 1);
                        clipboardTicks = 0;
                        w.requestClipboardText([this](const char* t, size_t n) {
                            clipboardGot = n == sizeof(TEXT) - 1 && std::memcmp(t, TEXT, n) == 0;
                            clipboardDone = true;
                        });
                        phase = Phase::ENGINE_CLIPBOARD;
                        phaseStart = now;
                        phaseTicks = 0;
                        return;
                    }
                    case Phase::ENGINE_CLIPBOARD: {
                        ++clipboardTicks;
                        if(!reasons.has(WakeReason::ENGINE)) clipboardNoReason = true;
                        if(!clipboardDone) {
                            if(clipboardTicks >= 2) {
                                YR_LOG("[waitloop] FAIL engine: clipboard callback not within 2 ticks\n");
                                ok = false;
                                beginHold(now);
                            }
                            return;
                        }
                        YR_LOG("[waitloop] engine clipboard: ticks=%u text_ok=%d engine=%d\n", clipboardTicks, clipboardGot ? 1 : 0, clipboardNoReason ? 0 : 1);
                        check(clipboardGot, "engine: clipboard text differs");
                        check(!clipboardNoReason, "engine: clipboard tick without ENGINE");
                        beginHold(now);
                        return;
                    }
                    case Phase::HOLD: {
                        if(!reasons.has(WakeReason::HOLD)) ++holdNoReason;
                        if(now - phaseStart < HOLD_LEN) return;
                        hold.reset();
                        YR_LOG("[waitloop] hold: ticks=%u ticks_without_hold=%u\n", phaseTicks, holdNoReason);
                        check(phaseTicks >= 10, "hold: ticks < 10 in 500 ms");
                        // 이 블록은 화면에 표시하지 않음 → 홀드 중에도 1/60 초씩 쉬어야 함(웹은 rAF). 넘으면 헛돎.
                        check(phaseTicks <= HOLD_MAX_TICKS, "hold: ticks > 45 in 500 ms (busy spin without present)");
                        check(holdNoReason == 0, "hold: tick without HOLD");
#if defined(YR_PLATFORM_ANDROID)
                        phase = Phase::KEYBOARD;
                        phaseStart = now;
                        phaseTicks = 0;
                        hold = makeUnique<FrameHold>();
                        guard(now);
                        Window::getMainWindow().showSoftKeyboard();
#else
                        YR_LOG("[waitloop] %s\n", ok ? "PASS" : "FAIL");
                        finish();
#endif
                        return;
                    }
                    case Phase::KEYBOARD: {
                        const int height = Window::getMainWindow().getSoftKeyboardHeight();
                        if(height <= 0 && now - phaseStart < KEYBOARD_LIMIT) return;
                        YR_LOG("[waitloop] keyboard: shown=%d height=%d ms=%.1f\n", height > 0 ? 1 : 0, height, ms(now - phaseStart));
                        YR_LOG("[waitloop] %s\n", ok ? "PASS" : "FAIL");
                        finish();
                        return;
                    }
                    case Phase::START:
                    case Phase::DONE:
                        return;
                }
                YR_DEBUG_ALERT("waitloop: unknown phase");
            }

            void onPeriodic() {
                const TimePoint now = TimePoint::now();
                if(timerCalls == 0) timerFirst = now;
                else {
                    // 첫 번에서 잰 벽시계 어긋남. 늦음(+)은 평균·최대, 이름(−)은 최대만 따로(첫 번이 늦으면 뒤가 이르게 보임).
                    const Duration late = now - (timerFirst + TIMER_PERIOD * int64_t(timerCalls));
                    if(late < Duration::zero()) { if(Duration::zero() - late > timerEarlyMax) timerEarlyMax = Duration::zero() - late; }
                    else {
                        timerLateSum += late;
                        if(late > timerLateMax) timerLateMax = late;
                    }
                }
                ++timerCalls;
            }

        private:
            static double ms(Duration d) { return double(d.nanoseconds()) / 1e6; }

#if defined(YR_PLATFORM_ANDROID) || defined(YR_PLATFORM_LINUX)
            /// 진단: 스레드마다 쓴 CPU(utime + stime, 틱)를 /proc/self/task 에서 읽어 많은 것부터 다섯 줄(잠 단계 끝에).
            static void logThreadCpu() {
                DIR* d = opendir("/proc/self/task");
                if(!d) return;
                struct T { long tid; long ticks; char name[32]; };
                Array<T> ts;
                while(dirent* e = readdir(d)) {
                    if(e->d_name[0] == '.') continue;
                    char path[96];
                    std::snprintf(path, sizeof(path), "/proc/self/task/%s/stat", e->d_name);
                    FILE* f = std::fopen(path, "r");
                    if(!f) continue;
                    char buf[512] = {};
                    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
                    std::fclose(f);
                    buf[n] = 0;
                    const char* l = std::strchr(buf, '(');
                    const char* r = std::strrchr(buf, ')');
                    if(!l || !r || r < l) continue;
                    T t{};
                    t.tid = std::strtol(e->d_name, nullptr, 10);
                    const size_t nl = size_t(r - l - 1) < sizeof(t.name) - 1 ? size_t(r - l - 1) : sizeof(t.name) - 1;
                    std::memcpy(t.name, l + 1, nl);
                    // ) 뒤: state(3) ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime(14) stime(15)
                    const char* p = r + 2;
                    long fields[13] = {};
                    for(int i = 0; i < 13 && *p; ++i) {
                        while(*p == ' ') ++p;
                        if(i == 0) { while(*p && *p != ' ') ++p; continue; }
                        fields[i] = std::strtol(p, const_cast<char**>(&p), 10);
                    }
                    t.ticks = fields[11] + fields[12];
                    ts.pushBack(t);
                }
                closedir(d);
                for(int k = 0; k < 5; ++k) {
                    size_t best = ts.size();
                    for(size_t i = 0; i < ts.size(); ++i) { if(ts[i].ticks >= 0 && (best == ts.size() || ts[i].ticks > ts[best].ticks)) best = i; }
                    if(best == ts.size()) break;
                    YR_LOG("[waitloop] thread %ld %s cpu_ticks=%ld\n", ts[best].tid, ts[best].name, ts[best].ticks);
                    ts[best].ticks = -1;
                }
            }
#endif

            void check(bool cond, const char* what) {
                if(cond) return;
                YR_LOG("[waitloop] FAIL %s\n", what);
                ok = false;
            }

            void finish() {
                phase = Phase::DONE;
                periodic.reset();
                hold.reset();
                stopHelpers.store(true);
                Context::wake();   // 틀이 다음 tick 에 끝을 보게(홀드가 없으면 루프가 잠듦)
            }

            /// 지킴이: 단계 한도에 루프를 깨워 onTick 이 시간 넘김을 보게 합니다(그 전에 단계가 바뀌면 다음 것이 덮음).
            void guard(TimePoint now) {
                const uint64_t gen = ++guardGen;
                const TimePoint at = now + PHASE_LIMIT + Duration::ms(100);
#if defined(YR_PLATFORM_WEB)
                (void)gen;
                EM_ASM({ setTimeout(function() { if (Module.yrWake) Module.yrWake(); }, $0); }, double((at - TimePoint::now()).milliseconds()));
#else
                pool.post([this, gen, at]() -> variant8 {
                    while(!stopHelpers.load() && guardGen.load() == gen && TimePoint::now() < at) sleepFor(Duration::ms(50));
                    if(!stopHelpers.load() && guardGen.load() == gen) Context::wake();
                    return {};
                });
#endif
            }

            void beginSleep(TimePoint now) {
                phase = Phase::SLEEP;
                phaseStart = now;
                phaseTicks = 0;
                strayTicks = 0;
                osTicks = 0;
                cpu0 = processCpuNs();
#if defined(YR_PLATFORM_WEB)
                // 웹은 스레드가 없어 타이머로(메인 스레드의 Context::wake 와 같은 길)
                wakeAt.store((now + SLEEP_LEN).sinceEpoch().nanoseconds());
                emscripten_async_call([](void* p) {
                    static_cast<WaitLoopBlock*>(p)->wakeAt.store(TimePoint::now().sinceEpoch().nanoseconds());
                    Context::wake();
                }, this, int(SLEEP_LEN.milliseconds()));
#else
                pool.post([this, now]() -> variant8 {
                    const TimePoint at = now + SLEEP_LEN;
                    while(!stopHelpers.load() && TimePoint::now() < at) sleepFor(Duration::ms(10));
                    if(stopHelpers.load()) return {};
                    wakeAt.store(TimePoint::now().sinceEpoch().nanoseconds());
                    Context::wake();
                    return {};
                });
#endif
                guard(now);
            }

            void beginInput(TimePoint now) {
                phase = Phase::INPUT;
                phaseStart = now;
                phaseTicks = 0;
                strayTicks = 0;
#if defined(YR_PLATFORM_LINUX)
                GpuTest::skipped("OS_INPUT");
                YR_LOG("[waitloop] input: skipped on linux\n");
                beginEngine(now);
                return;
#elif defined(YR_PLATFORM_WEB)
                EM_ASM({
                    setTimeout(function() {
                        Module.yrWlInputAt = performance.now();
                        window.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyA', key: 'a', bubbles: true }));
                        window.dispatchEvent(new KeyboardEvent('keyup', { code: 'KeyA', key: 'a', bubbles: true }));
                    }, $0);
                }, double(INPUT_DELAY.milliseconds()));
#elif defined(YR_PLATFORM_WINDOWS)
                HWND hwnd = static_cast<HWND>(detail::nativeHandle(Window::getMainWindow()).hwnd);
                pool.post([this, now, hwnd]() -> variant8 {
                    const TimePoint at = now + INPUT_DELAY;
                    while(!stopHelpers.load() && TimePoint::now() < at) sleepFor(Duration::ms(5));
                    if(stopHelpers.load()) return {};
                    inputAt.store(TimePoint::now().sinceEpoch().nanoseconds());
                    const UINT sc = MapVirtualKeyW('A', MAPVK_VK_TO_VSC);
                    const bool posted = PostMessageW(hwnd, WM_KEYDOWN, 'A', LPARAM(1 | (sc << 16)))
                                     && PostMessageW(hwnd, WM_KEYUP, 'A', LPARAM(1 | (sc << 16) | (1u << 30) | (1u << 31)));
                    if(!posted) { inputFailed.store(true); Context::wake(); }
                    return {};
                });
#elif defined(YR_PLATFORM_ANDROID)
                // 앱용 공개 다리(yr_gui.h yr::android — E1)로: 작업 스레드에서 JniScope 가 붙이고 뗌.
                pool.post([this, now]() -> variant8 {
                    const TimePoint at = now + INPUT_DELAY;
                    while(!stopHelpers.load() && TimePoint::now() < at) sleepFor(Duration::ms(5));
                    if(stopHelpers.load()) return {};
                    bool posted = false;
                    android::JniScope j;
                    JNIEnv* env = j.env;
                    if(env && android::activity()) {
                        // Instrumentation 주입은 INJECT_EVENTS 권한이 있어야 합니다(2026-12-09 S23 SecurityException). 그래서 MainActivity.yrTestKey 가
                        // UI 스레드에서 액티비티에 KeyEvent 를 보냅니다 — 실제 키와 같은 Java(dispatchKeyEvent) → GameActivity → 글루(루퍼 깨움) 길이고,
                        // 커널·InputDispatcher 만 건너뜁니다. 지연에는 UI 스레드로 넘기는 몫이 들어갑니다.
                        jobject act = android::activity();
                        jclass cls = env->GetObjectClass(act);
                        jmethodID send = cls ? env->GetMethodID(cls, "yrTestKey", "(I)V") : nullptr;
                        if(send) {
                            inputAt.store(TimePoint::now().sinceEpoch().nanoseconds());
                            env->CallVoidMethod(act, send, jint(29));   // KEYCODE_A
                            posted = !env->ExceptionCheck();
                        }
                        if(env->ExceptionCheck()) {
                            jthrowable ex = env->ExceptionOccurred();
                            env->ExceptionClear();
                            jclass oc = env->FindClass("java/lang/Object");
                            jmethodID ts = oc ? env->GetMethodID(oc, "toString", "()Ljava/lang/String;") : nullptr;
                            jstring msg = (ex && ts) ? static_cast<jstring>(env->CallObjectMethod(ex, ts)) : nullptr;
                            const char* u = msg ? env->GetStringUTFChars(msg, nullptr) : nullptr;
                            YR_LOG("[waitloop] input: java exception %s\n", u ? u : "?");
                            if(u) env->ReleaseStringUTFChars(msg, u);
                            if(env->ExceptionCheck()) env->ExceptionClear();
                        }
                    }
                    if(!posted) { inputFailed.store(true); Context::wake(); }
                    return {};
                });
#endif
                guard(now);
            }

            void beginEngine(TimePoint now) {
                phase = Phase::ENGINE_INJECT;
                phaseStart = now;
                phaseTicks = 0;
                Window& w = Window::getMainWindow();
                InputEvent e;
                e.kind = InputEvent::Kind::KEY_DOWN;
                e.key = Key::B;
                w.injectInput(e);
                e.kind = InputEvent::Kind::KEY_UP;
                w.injectInput(e);
                engineAt = TimePoint::now();
                guard(now);
            }

            void beginHold(TimePoint now) {
                phase = Phase::HOLD;
                phaseStart = now;
                phaseTicks = 0;
                holdNoReason = 0;
                hold = makeUnique<FrameHold>();
                guard(now);
            }

            friend class Watch;
            friend class Periodic;

            Phase phase = Phase::START;
            bool ok = true;
            TimePoint phaseStart;
            uint32_t phaseTicks = 0;
            uint32_t strayTicks = 0;
            uint32_t osTicks = 0;
            int64_t cpu0 = -1;
            std::atomic<int64_t> wakeAt{ 0 };
            std::atomic<int64_t> inputAt{ 0 };
            std::atomic<bool> inputFailed{ false };
            std::atomic<bool> stopHelpers{ false };
            std::atomic<uint64_t> guardGen{ 0 };
            uint32_t timerCalls = 0;
            uint32_t timerNoReason = 0;
            TimePoint timerFirst;
            Duration timerLateSum{};
            Duration timerLateMax{};
            Duration timerEarlyMax{};
            TimePoint engineAt;
            uint32_t clipboardTicks = 0;
            bool clipboardDone = false;
            bool clipboardGot = false;
            bool clipboardNoReason = false;
            uint32_t holdNoReason = 0;
            UniquePtr<Watch> watch;
            UniquePtr<Periodic> periodic;
            UniquePtr<FrameHold> hold;
#if !defined(YR_PLATFORM_WEB)
            ThreadPool pool;   // 맨 끝 — 소멸이 먼저(도는 work 를 기다림, 위 멤버가 아직 살아 있게)
#endif
        };

        void Watch::update(Duration) { block->onTick(); }
        void Periodic::update(Duration) { block->onPeriodic(); }
    }

    GpuTestBlock* createWaitLoopBlock() { return new WaitLoopBlock(); }
}
