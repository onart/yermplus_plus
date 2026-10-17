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
#include <type_traits>
#include <utility>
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

        // YR_DECLARE_MEM_SIG_CHECKER(_repr) 는 이름이 has__repr(밑줄 둘, 예약 식별자)가 되므로 직접 씁니다.
        template<class T, class = void>
        struct HasRepr : std::false_type {};
        template<class T>
        struct HasRepr<T, std::void_t<decltype(std::declval<const T&>()._repr(std::declval<std::ostream&>()))>> : std::true_type {};

        /// 값 하나를 씁니다. `void _repr(std::ostream&) const` 가 있는 타입(수학 타입 등)은 그것으로, 아니면 << 로.
        /// _repr 를 쓰면 그 타입의 헤더가 <ostream> 을 끌어오지 않아도 됩니다.
        template<class T>
        inline void writeOne(std::ostream& os, const T& v) {
            if constexpr (HasRepr<T>::value) { v._repr(os); }
            else { os << v; }
        }

        /// 인자들을 공백으로 이어 붙이고 줄바꿈을 답니다.
        template<class... T>
        inline void writeAll(std::ostream& os, const T&... v) {
            bool first = true;
            ((os << (first ? (first = false, "") : " "), writeOne(os, v)), ...);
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

// YR_DEBUG_ALERT(...): 있을 수 없는 상태를 디버그에서 크게 알립니다. LOGWITH 처럼 남긴 뒤 멈춥니다
// (디버거가 붙어 있으면 그 자리에서 서고, 아니면 프로그램이 죽습니다). 릴리스(NDEBUG)에서는 아무것도 하지 않으므로
// 호출부는 그 뒤에 예외성 리턴(무해한 값)을 따로 둡니다. 이 프로그램은 예외를 쓰지 않습니다.
#ifdef NDEBUG
#   define YR_DEBUG_ALERT(...) ((void)0)
#else
#   if defined(_MSC_VER)
#       define YR_DETAIL_DEBUG_BREAK() __debugbreak()
#   else
#       define YR_DETAIL_DEBUG_BREAK() __builtin_trap()
#   endif
    // stdout 은 버퍼가 있어 비우지 않고 죽으면 알림이 사라집니다.
#   define YR_DEBUG_ALERT(...) do { LOGWITH("!!! DEBUG ALERT !!!", __VA_ARGS__); std::fflush(nullptr); YR_DETAIL_DEBUG_BREAK(); } while (0)
#endif

#endif
