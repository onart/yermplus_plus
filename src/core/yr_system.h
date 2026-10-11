#ifndef YR_SYSTEM_H_
#define YR_SYSTEM_H_

#include <chrono>

namespace yr {

    /// std::this_thread::sleep_until / sleep_for 와 같지만, Windows 에서는 고해상도 타이머로 잡니다.
    /// Windows 의 기본 잠은 타이머 틱(흔히 15.6ms) 격자에서만 깨므로 짧은 대기가 크게 늘어납니다.
    /// 고해상도 타이머를 쓸 수 없으면(Windows 10 1803 이전 등) 표준 함수로 돌아갑니다.
    /// 다른 플랫폼은 표준 함수 그대로입니다.
    void sleepUntil(std::chrono::steady_clock::time_point until);
    void sleepFor(std::chrono::nanoseconds duration);
}

#endif // YR_SYSTEM_H_
