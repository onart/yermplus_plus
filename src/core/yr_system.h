#ifndef YR_SYSTEM_H_
#define YR_SYSTEM_H_

#include <chrono>
#include <cstdint>

#if __has_include(<version>)
#   include <version>
#endif
#if defined(__cpp_lib_bitops)
#   include <bit>
#elif defined(_MSC_VER)
#   include <intrin.h>
#endif

namespace yr {

    namespace detail {
        /// 하드웨어 명령을 못 쓸 때의 대체. de Bruijn 곱셈으로 분기 없이 O(1). x 는 0 이 아니어야 합니다.
        inline int countTrailingZerosPortable(uint64_t x) {
            static constexpr uint8_t INDEX[64] = {
                 0, 47,  1, 56, 48, 27,  2, 60, 57, 49, 41, 37, 28, 16,  3, 61,
                54, 58, 35, 52, 50, 42, 21, 44, 38, 32, 29, 23, 17, 11,  4, 62,
                46, 55, 26, 59, 40, 36, 15, 53, 34, 51, 20, 43, 31, 22, 10, 45,
                25, 39, 14, 33, 19, 30,  9, 24, 13, 18,  8, 12,  7,  6,  5, 63,
            };
            return INDEX[((x ^ (x - 1)) * 0x03f79d71b4cb0a89ull) >> 58];
        }
    }

    /// 가장 낮은 1비트 아래의 0 개수(std::countr_zero). x 가 0 이면 64.
    /// 비트 배열 순회의 안쪽 루프에서 원소마다 불리므로 인라인입니다.
    /// x64 는 tzcnt/bsf, arm64 는 rbit+clz, wasm 은 i64.ctz 한두 개로 끝납니다.
    inline int countTrailingZeros(uint64_t x) {
#if defined(__cpp_lib_bitops)
        return std::countr_zero(x);
#else
        if (x == 0) { return 64; }
#   if defined(_MSC_VER)
        unsigned long i;
        _BitScanForward64(&i, x);
        return static_cast<int>(i);
#   elif defined(__GNUC__) || defined(__clang__)
        return __builtin_ctzll(x);
#   else
        return detail::countTrailingZerosPortable(x);
#   endif
#endif
    }

    /// std::this_thread::sleep_until / sleep_for 와 같지만, Windows 에서는 고해상도 타이머로 잡니다.
    /// Windows 의 기본 잠은 타이머 틱(흔히 15.6ms) 격자에서만 깨므로 짧은 대기가 크게 늘어납니다.
    /// 고해상도 타이머를 쓸 수 없으면(Windows 10 1803 이전 등) 표준 함수로 돌아갑니다.
    /// 다른 플랫폼은 표준 함수 그대로입니다.
    void sleepUntil(std::chrono::steady_clock::time_point until);
    void sleepFor(std::chrono::nanoseconds duration);
}

#endif // YR_SYSTEM_H_
