#ifndef YR_LOG_H_
#define YR_LOG_H_

// 플랫폼별 최소 출력 경로. 안드로이드는 stdout이 어디에도 닿지 않으므로 logcat을 씁니다.
#if defined(YR_PLATFORM_ANDROID)
#   include <android/log.h>
#   define YR_LOG(...) __android_log_print(ANDROID_LOG_INFO, "yerm", __VA_ARGS__)
#else
#   include <cstdio>
#   define YR_LOG(...) std::printf(__VA_ARGS__)
#endif

#endif
