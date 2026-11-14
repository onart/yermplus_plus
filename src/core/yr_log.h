#ifndef YR_LOG_H_
#define YR_LOG_H_

// 로거. 기존 YERM 의 logger.hpp 를 가져와 정리한 것입니다.
//
// 매크로 세 가지:
//   LOGHERE       파일:줄 함수      위치만
//   LOGWITH(...)  파일:줄 함수: a b c    스트림(<<)으로 이어붙임
//   LOGRAW(...)   a b c              위치 없이 값만
//   YR_LOG(fmt, ...)                 printf 형식이 편할 때
//   LOGWARN(...)·LOGERROR(...)       LOGWITH 와 같은 꼴, 수준만 WARNING·FAILURE(나머지 매크로는 INFO, YR_DEBUG_ALERT 는 FAILURE)
//   YR_DEBUG_ALERT(...)              있을 수 없는 상태 알림(디버그만, 아래 매크로 자리의 설명)
//
// 받는 쪽(spec-17 T1): setLogSink 로 함수 하나를 걸면 플랫폼 출력에 더해 완성된 줄마다(줄바꿈 포함) 수준과 함께 부릅니다.
//   어느 스레드에서나 불릴 수 있으니 받는 쪽이 잠급니다. 걸기·떼기는 다른 스레드가 로그를 쓰지 않을 때 하십시오(함수와 user 는 따로 읽음).
//
// 이 헤더에는 인자 접기(템플릿)만 있고 구현은 yr_log.cpp 에 있습니다(spec-22 — 거의 모든 번역 단위가 넣는 헤더라 <sstream>·플랫폼 헤더를
// 끌어오지 않게). 값은 OStringStream(<< 를 받는 타입은 아래 선언)으로 이어 붙이고, 그 안은 yr_log.cpp 가 std::ostringstream 으로 채웁니다.
// 플랫폼 분기는 yr_log.cpp 의 logLine() 한 곳에만 있습니다.
// 끄려면 YR_NO_LOG 를 정의하십시오 (CMake 의 YERM_LOG=OFF).

#include "yr_engine_dll.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace yr {

    /// 로그 수준(받는 쪽이 거를 때 씀). 플랫폼 출력은 수준을 보지 않습니다.
    enum class LogLevel : uint8_t { INFO, WARNING, FAILURE };
    /// 받는 쪽. line 은 완성된 한 줄(줄바꿈 포함, 널 종료), length 는 그 바이트 수. 부르는 동안만 유효합니다.
    using LogSink = void (*)(LogLevel level, const char* line, size_t length, void* user);
    /// 디버그 알림 창(YR_DEBUG_ALERT, 디버거가 없을 때). text 는 알림 글(줄바꿈으로 끝남, 로그를 끈 빌드는 빈 글).
    /// true 를 돌려주면 호출 자리에서 중단(트랩)합니다. 어느 스레드에서나 불리니 창 쪽이 잠급니다.
    using DebugAlertDialog = bool (*)(const char* file, int line, const char* func, const char* text);

    /// 글을 이어 붙이는 쓰기 스트림(로그 한 줄·toString). 안은 std::ostringstream 이고 yr_log.cpp 만 그것을 압니다.
    /// << 는 아래 선언한 타입만 받습니다(쓰는 꼴은 std::ostream 과 같음). 그 밖의 타입은 `void _repr(OStringStream&) const` 를 두면
    /// 로그 매크로·toString 이 그것으로 씁니다(수학 타입 등).
    class OStringStream {
    public:
        OStringStream();
        ~OStringStream();
        OStringStream& operator<<(bool v);
        OStringStream& operator<<(char v);
        OStringStream& operator<<(signed char v);
        OStringStream& operator<<(unsigned char v);
        OStringStream& operator<<(short v);
        OStringStream& operator<<(unsigned short v);
        OStringStream& operator<<(int v);
        OStringStream& operator<<(unsigned int v);
        OStringStream& operator<<(long v);
        OStringStream& operator<<(unsigned long v);
        OStringStream& operator<<(long long v);
        OStringStream& operator<<(unsigned long long v);
        OStringStream& operator<<(float v);
        OStringStream& operator<<(double v);
        OStringStream& operator<<(long double v);
        OStringStream& operator<<(const char* v);
        OStringStream& operator<<(const std::string& v);
        OStringStream& operator<<(std::string_view v);
        OStringStream& operator<<(const void* v);
        /// 지금까지 쓴 글.
        std::string str() const;
    private:
        void operator=(const OStringStream&) = delete;
        OStringStream(const OStringStream&) = delete;
        /// std::ostringstream 자리(yr_log.cpp 가 그 안에 만듦, 크기는 거기서 static_assert).
        alignas(alignof(std::max_align_t)) unsigned char storage_[512];
    };

    namespace detail {
        // 받는 쪽·알림 창·알림 셈은 yr_log.cpp 안에 한 벌입니다(동적 꼴도 엔진 DLL 에 한 벌 — 아래 함수로만 닿음).

        /// 완성된 한 줄을 플랫폼 출력으로 보내고, 받는 쪽이 있으면 넘깁니다. 여기가 유일한 플랫폼 분기입니다.
        void logLine(const char* line, LogLevel level = LogLevel::INFO) noexcept;
        /// 디버거가 붙어 있는가. Windows 는 IsDebuggerPresent, Linux PC 는 /proc/self/status 의 TracerPid. android·웹은 늘 아님(로그만 남기고 계속).
        bool debuggerPresent() noexcept;
        /// YR_DEBUG_ALERT 의 몸통: 로그(FAILURE)·비우기·셈 뒤, 디버거가 있으면 true(중단), 없으면 걸린 창에 묻고(중단이면 true), 창이 없으면 false(계속).
        bool debugAlert(const char* file, int line, const char* func, const char* text) noexcept;
        /// printf 형식 한 줄(1024 바이트에서 자름).
        void logPrintf(const char* fmt, ...) noexcept;

        // YR_DECLARE_MEM_SIG_CHECKER(_repr) 는 이름이 has__repr(밑줄 둘, 예약 식별자)가 되므로 직접 씁니다.
        template<class T, class = void>
        struct HasRepr : std::false_type {};
        template<class T>
        struct HasRepr<T, std::void_t<decltype(std::declval<const T&>()._repr(std::declval<OStringStream&>()))>> : std::true_type {};

        /// 값 하나를 씁니다. `void _repr(OStringStream&) const` 가 있는 타입(수학 타입 등)은 그것으로, 아니면 << 로.
        template<class T>
        inline void writeOne(OStringStream& os, const T& v) {
            if constexpr (HasRepr<T>::value) { v._repr(os); }
            else { os << v; }
        }

        /// 인자들을 공백으로 이어 붙이고 줄바꿈을 답니다.
        template<class... T>
        inline void writeAll(OStringStream& os, const T&... v) {
            bool first = true;
            ((os << (first ? (first = false, "") : " "), writeOne(os, v)), ...);
            os << '\n';
        }

        /// "파일:줄 함수: a b c" 한 줄을 만듭니다.
        template<class... T>
        inline std::string compose(const char* file, int line, const char* func, const T&... v) {
            OStringStream os;
            os << file << ':' << line << ' ' << func;
            if constexpr (sizeof...(T) > 0) { os << ": "; }
            writeAll(os, v...);
            return os.str();
        }

    } // namespace detail

    /// 받는 쪽을 겁니다(하나만, nullptr 이면 뗌). 앞에 걸려 있던 함수를 돌려주고, previousUser 가 있으면 그 함수의 user 를 씁니다
    /// (앞의 받는 쪽으로 넘겨 주거나 되돌려 걸 때).
    LogSink setLogSink(LogSink sink, void* user, void** previousUser = nullptr) noexcept;

    /// 디버그 알림 창을 겁니다(nullptr 이면 뗌 — 로그만 남기고 계속). 앞에 걸려 있던 함수를 돌려줍니다. 앱 들머리가 고릅니다(엔진은 스스로 걸지 않음).
    DebugAlertDialog setDebugAlertDialog(DebugAlertDialog dialog) noexcept;

    /// 지금까지 난 YR_DEBUG_ALERT 수(릴리스는 늘 0). 시험이 알림을 세는 데 씁니다.
    uint32_t debugAlertCount() noexcept;

    /// 콘솔이 아닌 곳(창 제목, 파일 등)에 남기고 싶을 때.
    template<class... T>
    inline std::string toString(const T&... v) {
        OStringStream os;
        detail::writeAll(os, v...);
        return os.str();
    }

} // namespace yr

#ifdef YR_NO_LOG
#   define LOGHERE      ((void)0)
#   define LOGWITH(...) ((void)0)
#   define LOGRAW(...)  ((void)0)
#   define YR_LOG(...)  ((void)0)
#   define LOGWARN(...)  ((void)0)
#   define LOGERROR(...) ((void)0)
#else
#   define LOGHERE      ::yr::detail::logLine(::yr::detail::compose(__FILE__, __LINE__, __func__).c_str())
#   define LOGWITH(...) ::yr::detail::logLine(::yr::detail::compose(__FILE__, __LINE__, __func__, __VA_ARGS__).c_str())
#   define LOGRAW(...)  ::yr::detail::logLine(::yr::toString(__VA_ARGS__).c_str())
#   define YR_LOG(...)  ::yr::detail::logPrintf(__VA_ARGS__)
#   define LOGWARN(...)  ::yr::detail::logLine(::yr::detail::compose(__FILE__, __LINE__, __func__, __VA_ARGS__).c_str(), ::yr::LogLevel::WARNING)
#   define LOGERROR(...) ::yr::detail::logLine(::yr::detail::compose(__FILE__, __LINE__, __func__, __VA_ARGS__).c_str(), ::yr::LogLevel::FAILURE)
#endif

// YR_DEBUG_ALERT(...): 있을 수 없는 상태를 디버그에서 크게 알립니다. LOGERROR 처럼 남기고(로그를 꺼도 셈·창은 그대로) 셉니다(debugAlertCount).
//   디버거가 붙어 있으면  그 자리에서 중단(시험 실행도)
//   아니면              걸린 창(setDebugAlertDialog — Windows 일반 실행은 오류창: 중단/계속·다시 보지 않기)에 묻고, 창이 없으면 계속
//                       (시험 — gputest·YR_TEST=1·툴 --capture/--batch/--mcp, unit 시험, Linux PC, android·웹은 로그만 남기고 계속)
// 계속해도 되게 호출부는 그 뒤에 예외성 리턴(무해한 값)을 둡니다. 릴리스(NDEBUG)에서는 아무것도 하지 않습니다. 이 프로그램은 예외를 쓰지 않습니다.
#ifdef NDEBUG
#   define YR_DEBUG_ALERT(...) ((void)0)
#else
#   if defined(_MSC_VER)
#       define YR_DETAIL_DEBUG_BREAK() __debugbreak()
#   else
#       define YR_DETAIL_DEBUG_BREAK() __builtin_trap()
#   endif
#   ifdef YR_NO_LOG
#       define YR_DETAIL_ALERT_TEXT(...) ""
#   else
#       define YR_DETAIL_ALERT_TEXT(...) ::yr::toString(__VA_ARGS__).c_str()
#   endif
#   define YR_DEBUG_ALERT(...) do { if (::yr::detail::debugAlert(__FILE__, __LINE__, __func__, YR_DETAIL_ALERT_TEXT(__VA_ARGS__))) { YR_DETAIL_DEBUG_BREAK(); } } while (0)
#endif

#endif
