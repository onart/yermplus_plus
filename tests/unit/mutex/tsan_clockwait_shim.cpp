// TSan 빌드 전용(build.sh) — 시험 도구 한계 우회(엔진 코드 아님).
// GCC 11 의 libtsan.so.0 은 pthread_cond_clockwait 를 가로채지 않습니다. libstdc++ 의 condition_variable::wait_for 는 그것을 부르므로
// TSan 이 기다리는 동안 mutex 가 풀린 것을 모르고 "double lock of a mutex" 를 냅니다(거짓 경보).
// 실행 파일에 같은 이름을 두어 가로채는 pthread_cond_timedwait(CLOCK_REALTIME)로 돌립니다. 시각 바꿈은 기다림 길이만 근사합니다.
#include <pthread.h>
#include <time.h>

extern "C" int pthread_cond_clockwait(pthread_cond_t* cond, pthread_mutex_t* mutex, clockid_t clock, const struct timespec* abstime) {
    struct timespec now, real;
    clock_gettime(clock, &now);
    clock_gettime(CLOCK_REALTIME, &real);
    long long ns = (long long)(abstime->tv_sec - now.tv_sec) * 1000000000LL + (abstime->tv_nsec - now.tv_nsec);
    if (ns < 0) { ns = 0; }
    long long r = (long long)real.tv_nsec + ns % 1000000000LL;
    struct timespec until;
    until.tv_sec = real.tv_sec + (time_t)(ns / 1000000000LL) + (time_t)(r / 1000000000LL);
    until.tv_nsec = (long)(r % 1000000000LL);
    return pthread_cond_timedwait(cond, mutex, &until);
}
