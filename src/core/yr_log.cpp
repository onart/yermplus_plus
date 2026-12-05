#include "yr_log.h"
#include "yr_published.h"
#include "yr_unique_ptr.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <ostream>
#include <sstream>

#if defined(YR_PLATFORM_ANDROID)
#   include <android/log.h>
#elif defined(YR_PLATFORM_WINDOWS) && defined(YR_NO_CONSOLE)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <Windows.h>
#endif

#if defined(_WIN32)
// 디버거 판정만을 위해 Windows.h 없이 선언합니다(kernel32, Windows.h 의 선언과 같은 꼴).
extern "C" __declspec(dllimport) int __stdcall IsDebuggerPresent(void);
#endif

namespace yr {

    // ---------------------------------------------------------------- OStringStream

    static_assert(sizeof(std::ostringstream) <= sizeof(OStringStream), "OStringStream::storage_ 를 키우십시오");
    static_assert(alignof(std::ostringstream) <= alignof(std::max_align_t), "OStringStream::storage_ 정렬이 모자랍니다");

    OStringStream::OStringStream() { new (storage_) std::ostringstream(); }
    OStringStream::~OStringStream() { std::launder(reinterpret_cast<std::ostringstream*>(storage_))->~basic_ostringstream(); }

    OStringStream& OStringStream::operator<<(bool v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(char v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(signed char v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(unsigned char v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(short v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(unsigned short v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(int v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(unsigned int v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(long v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(unsigned long v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(long long v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(unsigned long long v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(float v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(double v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(long double v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(const char* v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    OStringStream& OStringStream::operator<<(StringView v) { std::launder(reinterpret_cast<std::ostringstream*>(storage_))->write(v.data(), std::streamsize(v.size())); return *this; }
    OStringStream& OStringStream::operator<<(const void* v) { *std::launder(reinterpret_cast<std::ostringstream*>(storage_)) << v; return *this; }
    String OStringStream::str() const {
        const std::string s = std::launder(reinterpret_cast<const std::ostringstream*>(storage_))->str();
        return String(s.data(), s.size());
    }

    namespace detail {

        // ---------------------------------------------------------------- 받는 쪽·알림 상태
        // 동적 꼴(spec-17 T5)도 이 파일이 엔진 DLL 에 들어가 한 벌입니다. 다른 모듈은 아래 함수(DLL 이 내보냄)로만 닿습니다.
        namespace {
            /// 받는 쪽 한 쌍(함수와 그 user 를 한 판으로 — 따로 바꾸면 새 함수에 옛 user 가 섞여 읽힐 수 있음).
            struct SinkPair {
                LogSink sink;
                void* user;
            };
            /// 받는 쪽 판들. 첫 쓰임에 만들고 놓지 않습니다(정적 소멸 중에도 다른 스레드가 로그를 쓸 수 있어 판을 끝까지 둠 —
            /// 판 수는 setLogSink 를 부른 횟수). engine_dll 의 table() 과 같은 꼴.
            Published<SinkPair>& sinkVersions() {
                static Published<SinkPair>* const p = new Published<SinkPair>;
                return *p;
            }
            /// setLogSink 끼리의 차례(Published 의 게시는 부르는 쪽 잠금). yr::Mutex 는 Debug 에서 이 로그를 부르므로 std::mutex.
            std::mutex sinkWrite;
            /// 걸린 알림 창(기본 없음 = 로그만 남기고 계속). 앱 들머리가 시험이 아닐 때 겁니다(yr_app_main.cpp).
            std::atomic<DebugAlertDialog> debugAlertDialog{ nullptr };
            /// 지금까지 난 알림 수(시험이 셈).
            std::atomic<uint32_t> debugAlertCounter{ 0 };
        }

        void logLine(const char* line, LogLevel level) noexcept {
#if defined(YR_PLATFORM_ANDROID)
            __android_log_write(ANDROID_LOG_DEBUG, "yerm", line);
#elif defined(YR_PLATFORM_WINDOWS) && defined(YR_NO_CONSOLE)
            OutputDebugStringA(line);
#else
            // 웹(emscripten)도 stdout 이 브라우저 콘솔로 갑니다.
            std::fputs(line, stdout);
#endif
            const SinkPair* s = sinkVersions().load();
            if (s && s->sink) { s->sink(level, line, std::strlen(line), s->user); }
        }

        bool debuggerPresent() noexcept {
#if defined(_WIN32)
            return IsDebuggerPresent() != 0;
#elif defined(__linux__) && !defined(__ANDROID__)
            std::FILE* f = std::fopen("/proc/self/status", "r");
            if (!f) { return false; }
            bool traced = false;
            char buf[256];
            while (std::fgets(buf, sizeof(buf), f)) {
                if (std::strncmp(buf, "TracerPid:", 10) == 0) { traced = std::strtol(buf + 10, nullptr, 10) != 0; break; }
            }
            std::fclose(f);
            return traced;
#else
            return false;
#endif
        }

        bool debugAlert(const char* file, int line, const char* func, const char* text) noexcept {
#ifndef YR_NO_LOG
            {
                std::ostringstream os;
                os << file << ':' << line << ' ' << func << ": !!! DEBUG ALERT !!!" << (text[0] == '\n' ? "" : " ") << text;
                logLine(os.str().c_str(), LogLevel::FAILURE);
            }
#endif
            std::fflush(nullptr);   // stdout 은 버퍼가 있어 비우지 않고 죽으면 알림이 사라집니다
            debugAlertCounter.fetch_add(1, std::memory_order_relaxed);
            if (debuggerPresent()) { return true; }
            if (const DebugAlertDialog dialog = debugAlertDialog.load(std::memory_order_acquire)) { return dialog(file, line, func, text); }
            return false;
        }

        void logPrintf(const char* fmt, ...) noexcept {
            char buf[1024];
            std::va_list ap;
            va_start(ap, fmt);
            const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
            va_end(ap);
            if (n < 0) { return; }
            logLine(buf);   // 잘려도 널 종료는 보장됩니다
        }

    } // namespace detail

    LogSink setLogSink(LogSink sink, void* user, void** previousUser) noexcept {
        std::lock_guard<std::mutex> lock(detail::sinkWrite);
        Published<detail::SinkPair>& versions = detail::sinkVersions();
        const detail::SinkPair* old = versions.load();
        if (previousUser) { *previousUser = old ? old->user : nullptr; }
        const LogSink oldSink = old ? old->sink : nullptr;
        versions.publish(makeUnique<detail::SinkPair>(detail::SinkPair{ sink, user }));
        return oldSink;
    }

    DebugAlertDialog setDebugAlertDialog(DebugAlertDialog dialog) noexcept {
        return detail::debugAlertDialog.exchange(dialog, std::memory_order_acq_rel);
    }

    uint32_t debugAlertCount() noexcept { return detail::debugAlertCounter.load(std::memory_order_relaxed); }

} // namespace yr
