#include "yr_record_pool.h"

namespace yr {

    RecordPool::RecordPool(uint32_t threads) {
        workers.reserve(threads);
        for(uint32_t i = 0; i < threads; ++i) workers.emplaceBack([this] { workerMain(); });
    }

    RecordPool::~RecordPool() {
        wait();
        {
            LockGuard g(mutex);
            stopping = true;
        }
        hasTask.notifyAll();
        for(std::thread& t : workers) t.join();
    }

    void RecordPool::push(void (*fn)(void*), void* user) {
        {
            LockGuard g(mutex);
            tasks.pushBack({ fn, user });
            ++outstanding;
        }
        hasTask.notifyOne();
    }

    void RecordPool::wait() {
        LockGuard g(mutex);
        while(outstanding) {
            if(!tasks.empty()) {   // 남은 일을 이 스레드도 집음
                const Task t = tasks.front();
                tasks.popFront();
                {
                    UnlockGuard u(g);   // 일은 잠금 밖에서
                    t.fn(t.user);
                }
                if(--outstanding == 0) allDone.notifyAll();
                continue;
            }
            allDone.wait(g);   // 남은 것은 작업 스레드가 도는 중
        }
    }

    bool RecordPool::busy() const {
        LockGuard g(mutex);
        return outstanding != 0;
    }

    void RecordPool::workerMain() {
        LockGuard g(mutex);
        for(;;) {
            while(!stopping && tasks.empty()) hasTask.wait(g);
            if(tasks.empty()) return;   // 멈춤이고 남은 일 없음
            const Task t = tasks.front();
            tasks.popFront();
            {
                UnlockGuard u(g);   // 일은 잠금 밖에서
                t.fn(t.user);
            }
            if(--outstanding == 0) allDone.notifyAll();
        }
    }
}
