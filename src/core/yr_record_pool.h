#ifndef YR_RECORD_POOL_H_
#define YR_RECORD_POOL_H_

// 그래픽스 기록 전용 스레드풀(spec-04j §1-5). 한 프레임 안에서 갈라졌다 모이는(fork-join) 일에 씁니다.
// 일 하나가 병렬 기록 노드 하나이고, 기다리는 쪽(tick)도 같은 큐에서 일을 집어 돕니다.
// 그래픽스 백엔드 안에서만 씁니다(엔진 내부). 크기는 GraphicsConfig::recordThreads 이고 0 이면 만들지 않습니다.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace yr {

    class RecordPool {
    public:
        /// 작업 스레드 threads 개를 띄웁니다(0 이면 일을 wait 에서 부른 스레드가 다 함).
        explicit RecordPool(uint32_t threads);
        /// 남은 일을 다 끝내고 스레드를 거둡니다.
        ~RecordPool();
        RecordPool(const RecordPool&) = delete;
        RecordPool& operator=(const RecordPool&) = delete;

        uint32_t threads() const noexcept { return static_cast<uint32_t>(workers.size()); }
        /// 일을 넣습니다. fn(user) 는 작업 스레드나 wait 를 부른 스레드에서 한 번 불립니다.
        void push(void (*fn)(void*), void* user);
        /// 넣은 일이 다 끝날 때까지 기다립니다. 기다리는 동안 큐에 남은 일을 이 스레드도 집어 합니다.
        void wait();
        /// 끝나지 않은 일이 있는가(넣은 뒤 아직 끝나지 않음).
        bool busy() const;

    private:
        struct Task {
            void (*fn)(void*);
            void* user;
        };
        void workerMain();

        std::vector<std::thread> workers;
        std::deque<Task> tasks;
        mutable std::mutex mutex;
        std::condition_variable hasTask;   // 일이 들어옴 또는 멈춤
        std::condition_variable allDone;   // 남은 일이 0 이 됨
        uint32_t outstanding = 0;          // 넣었지만 끝나지 않은 일(큐에 있는 것 + 도는 것)
        bool stopping = false;
    };
}

#endif
