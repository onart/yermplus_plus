#ifndef YR_LOG_H_
#define YR_LOG_H_

// 로거. 기존 YERM 의 logger.hpp 를 가져와 정리한 것입니다.
//
// 매크로 세 가지:
//   LOGHERE       파일:줄 함수      위치만
//   LOGWITH(...)  파일:줄 함수: a b c    스트림(<<)으로 이어붙임
//   LOGRAW(...)   a b c              위치 없이 값만
//   YR_LOG(fmt, ...)                 printf 형식이 편할 때
//
// 플랫폼 분기는 logLine() 한 곳에만 있습니다. 매크로마다 분기하던 구조를 접었습니다.
// 끄려면 YR_NO_LOG 를 정의하십시오 (CMake 의 YERM_LOG=OFF).

#include <cstdarg>
#include <cstdio>
#include <ostream>
#include <sstream>
#include <string>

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

namespace yr {

    namespace detail {

        /// 완성된 한 줄을 플랫폼 출력으로 보냅니다. 여기가 유일한 플랫폼 분기입니다.
        inline void logLine(const char* line) noexcept {
#if defined(YR_PLATFORM_ANDROID)
            __android_log_write(ANDROID_LOG_DEBUG, "yerm", line);
#elif defined(YR_PLATFORM_WINDOWS) && defined(YR_NO_CONSOLE)
            OutputDebugStringA(line);
#else
            // 웹(emscripten)도 stdout 이 브라우저 콘솔로 갑니다.
            std::fputs(line, stdout);
#endif
        }

        /// 인자들을 공백으로 이어 붙이고 줄바꿈을 답니다.
        template<class... T>
        inline void writeAll(std::ostream& os, const T&... v) {
            bool first = true;
            ((os << (first ? (first = false, "") : " ") << v), ...);
            os << '\n';
        }

        /// "파일:줄 함수: a b c" 한 줄을 만듭니다.
        template<class... T>
        inline std::string compose(const char* file, int line, const char* func, const T&... v) {
            std::ostringstream os;
            os << file << ':' << line << ' ' << func;
            if constexpr (sizeof...(T) > 0) { os << ": "; }
            writeAll(os, v...);
            return os.str();
        }

        inline void logPrintf(const char* fmt, ...) noexcept {
            char buf[1024];
            std::va_list ap;
            va_start(ap, fmt);
            const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
            va_end(ap);
            if (n < 0) { return; }
            logLine(buf);   // 잘려도 널 종료는 보장됩니다
        }

    } // namespace detail

    /// 콘솔이 아닌 곳(창 제목, 파일 등)에 남기고 싶을 때.
    template<class... T>
    inline std::string toString(const T&... v) {
        std::ostringstream os;
        detail::writeAll(os, v...);
        return os.str();
    }

} // namespace yr

#ifdef YR_NO_LOG
#   define LOGHERE      ((void)0)
#   define LOGWITH(...) ((void)0)
#   define LOGRAW(...)  ((void)0)
#   define YR_LOG(...)  ((void)0)
#else
#   define LOGHERE      ::yr::detail::logLine(::yr::detail::compose(__FILE__, __LINE__, __func__).c_str())
#   define LOGWITH(...) ::yr::detail::logLine(::yr::detail::compose(__FILE__, __LINE__, __func__, __VA_ARGS__).c_str())
#   define LOGRAW(...)  ::yr::detail::logLine(::yr::toString(__VA_ARGS__).c_str())
#   define YR_LOG(...)  ::yr::detail::logPrintf(__VA_ARGS__)
#endif

#endif
