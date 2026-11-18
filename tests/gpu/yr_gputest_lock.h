#ifndef YR_GPUTEST_LOCK_H_
#define YR_GPUTEST_LOCK_H_

// GPU 시험 실행 상호 배제(spec-04p G8f, 개편 spec-23 TR 2026-11-18). 엔진 헤더를 넣지 않습니다(호스트 도구 tools/yr_gpulock 도 이 파일을 씀).
//
// 잠금 파일을 프로세스끼리 나눕니다. 범위는 사용자 세션 안입니다(같은 임시 폴더).
//   Windows       GetTempPath 의 <이름>.lock 에 LockFileEx(0 바이트째 1 바이트, 공유/배타).
//   linux 데스크톱 $XDG_RUNTIME_DIR/<이름>.lock(없으면 /tmp)에 flock(LOCK_SH/LOCK_EX).
//   두 곳 다 핸들·fd 가 닫히면(프로세스가 죽어도) 풀립니다.
//   그 밖(android·웹) 잠금이 없습니다(SUPPORTED 가 0). 호스트 쪽(yr_gpulock·testrec)이 대신 잡습니다.
//
// 꼴: 공유(SHARED) = 동작 시험. 동작끼리는 막지 않고 성능만 막습니다. 배타(EXCLUSIVE) = 성능 측정·기기 하나(android 시리얼마다).
//   배타가 굶지 않게 문 잠금 <이름>_gate.lock 을 둡니다. 배타는 문을 쥔 채 본 잠금을 기다리고 잡으면 문을 놓습니다.
//   공유는 문을 잠깐 쥐고 본 잠금을 공유로 잡아 보고 문을 놓습니다 — 배타가 기다리는 동안 새 공유는 문에서 줄 섭니다.
//   scripts/testrec.py 의 GpuLock 이 같은 규약(같은 파일·같은 바이트)을 Python 으로 씁니다. 바꾸면 둘 다 바꿉니다.
// 잠금을 잡은 채 자식을 돌리는 쪽(yr_gpulock)은 자식 환경에 HELD_ENV=1 을 둡니다. 시험 앱·yr_gpulock 은 그 값을 보면 잡지 않습니다
//   (배타를 쥔 부모 아래에서 자식이 같은 잠금을 기다리며 서로 막히지 않게). 손으로 켜는 값이 아닙니다.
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
            ACQUIRED,     // 잡음
            TIMEOUT,      // 상한까지 기다렸으나 못 잡음
            BUSY,         // 기다리지 않기인데 다른 프로세스가 쥐고 있음
            FAILED,       // OS 호출 실패(reason 에 적음)
            UNSUPPORTED,  // 이 플랫폼은 잠금이 없음
        };
        enum class Mode {
            SHARED,       // 동작 시험: 동작끼리 함께, 배타만 막음
            EXCLUSIVE,    // 성능 측정·기기: 혼자
        };
        /// PC GPU 잠금 이름(잠금 파일 <이름>.lock, 문 <이름>_gate.lock).
        static const char* const NAME;
        /// 잠금을 쥔 부모가 자식에게 두는 환경 변수 이름. 값 "1" 이면 자식은 잡지 않습니다.
        static const char* const HELD_ENV;
        /// 기본 상한(초).
        static constexpr int DEFAULT_TIMEOUT_SECONDS = 600;

        GpuTestLock() = default;
        /// 쥐고 있으면 놓습니다.
        ~GpuTestLock();
        GpuTestLock(const GpuTestLock&) = delete;
        GpuTestLock& operator=(const GpuTestLock&) = delete;

        /// 잠금 name 을 mode 로 잡습니다. wait 가 false 면 쥔 프로세스가 있을 때 바로 BUSY 입니다.
        /// 기다려야 하면 tag 를 앞에 붙여 "기다림" 을 한 번 출력하고 timeoutSeconds 까지 기다립니다(0 이면 바로 TIMEOUT).
        /// 이미 쥐고 있으면 그대로 ACQUIRED 입니다.
        Result acquire(Mode mode, bool wait, int timeoutSeconds, const char* tag, const char* name = NAME);
        /// 쥐고 있으면 놓습니다(여러 번 불러도 됨).
        void release();
        /// 마지막 acquire 가 기다린 시간(ms).
        int64_t waitedMs() const { return waited; }
        /// 실패 이유(TIMEOUT·BUSY·FAILED·UNSUPPORTED 때).
        const std::string& reason() const { return why; }
        /// "shared"·"exclusive".
        static const char* modeName(Mode mode) { return mode == Mode::SHARED ? "shared" : "exclusive"; }

    private:
#ifdef _WIN32
        void* file = nullptr;     // HANDLE(본 잠금 파일), 쥐고 있을 때만 열려 있음
#elif YR_GPUTEST_LOCK_SUPPORTED
        int fd = -1;              // 쥐고 있을 때만 열려 있음
#endif
        int64_t waited = 0;
        std::string why;
    };
}

#endif
