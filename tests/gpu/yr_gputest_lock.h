#ifndef YR_GPUTEST_LOCK_H_
#define YR_GPUTEST_LOCK_H_

// GPU 시험 실행 상호 배제(spec-04p G8f). 엔진 헤더를 넣지 않습니다(호스트 도구 tools/yr_gpulock 도 이 파일을 씀).
//
// 이름 붙은 잠금 하나(NAME)를 프로세스끼리 나눕니다. 범위는 사용자 세션 안입니다.
//   Windows       이름 붙은 뮤텍스 Local\yerm_gpu_test. 앞 프로세스가 죽어 버려진 뮤텍스(WAIT_ABANDONED)도 잡은 것으로 봅니다.
//   linux 데스크톱 잠금 파일 $XDG_RUNTIME_DIR/yerm_gpu_test.lock(없으면 /tmp)의 flock. fd 가 닫히면(프로세스 끝 포함) 풀립니다.
//   그 밖(android·웹) 잠금이 없습니다(SUPPORTED 가 0). 호스트 스크립트가 yr_gpulock 으로 대신 잡습니다.
// 잠금을 잡은 채 자식을 돌리는 쪽(yr_gpulock)은 자식 환경에 HELD_ENV=1 을 둡니다. 시험 앱·yr_gpulock 은 그 값을 보면 잡지 않습니다
//   (같은 잠금을 다시 기다리며 서로 막히지 않게).
//
// 쓰는 꼴: 시험 앱은 창을 만들기 전(GpuTest::windowOptions)에 acquire 하고 프로세스 끝(정적 객체 소멸)에 놓습니다.
//   yr_gpulock 은 acquire → 명령 실행 → release 입니다.

#include <cstdint>
#include <string>

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__))
#define YR_GPUTEST_LOCK_SUPPORTED 1
#else
#define YR_GPUTEST_LOCK_SUPPORTED 0
#endif

namespace yr {

    class GpuTestLock {
    public:
        enum class Result {
            ACQUIRED,     // 잡음(버려진 뮤텍스 포함)
            TIMEOUT,      // 상한까지 기다렸으나 못 잡음
            BUSY,         // 기다리지 않기인데 다른 프로세스가 쥐고 있음
            FAILED,       // OS 호출 실패(reason 에 적음)
            UNSUPPORTED,  // 이 플랫폼은 잠금이 없음
        };
        /// 잠금 이름. Windows 는 Local\ 뒤에, linux 는 잠금 파일 이름(.lock 을 붙임)에 씁니다.
        static const char* const NAME;
        /// 잠금을 쥔 부모가 자식에게 두는 환경 변수 이름. 값 "1" 이면 자식은 잡지 않습니다.
        static const char* const HELD_ENV;
        /// 기본 상한(초).
        static constexpr int DEFAULT_TIMEOUT_SECONDS = 600;

        GpuTestLock() = default;
        /// 쥐고 있으면 놓습니다. Windows 는 잡은 스레드에서 소멸해야 합니다(정적 객체면 main 이 끝난 스레드).
        ~GpuTestLock();
        GpuTestLock(const GpuTestLock&) = delete;
        GpuTestLock& operator=(const GpuTestLock&) = delete;

        /// 잠금을 잡습니다. wait 가 false 면 쥔 프로세스가 있을 때 바로 BUSY 입니다.
        /// 기다려야 하면 tag 를 앞에 붙여 "기다림" 을 한 번 출력하고 timeoutSeconds 까지 기다립니다(0 이면 바로 TIMEOUT).
        Result acquire(bool wait, int timeoutSeconds, const char* tag);
        /// 쥐고 있으면 놓습니다(여러 번 불러도 됨).
        void release();
        /// 마지막 acquire 가 기다린 시간(ms).
        int64_t waitedMs() const { return waited; }
        /// 마지막 acquire 가 버려진 뮤텍스를 받았는지(Windows 만).
        bool wasAbandoned() const { return abandoned; }
        /// 실패 이유(TIMEOUT·BUSY·FAILED·UNSUPPORTED 때).
        const std::string& reason() const { return why; }

    private:
#ifdef _WIN32
        void* handle = nullptr;   // HANDLE(뮤텍스)
        bool owned = false;
#elif YR_GPUTEST_LOCK_SUPPORTED
        int fd = -1;              // 쥐고 있을 때만 열려 있음
#endif
        int64_t waited = 0;
        bool abandoned = false;
        std::string why;
    };
}

#endif
