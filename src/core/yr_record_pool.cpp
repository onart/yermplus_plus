#include "yr_record_pool.h"

namespace yr {

    RecordPool::RecordPool(uint32_t threads) {
        workers.reserve(threads);
        for(uint32_t i = 0; i < threads; ++i) workers.emplace_back([this] { workerMain(); });
    }

    RecordPool::~RecordPool() {
        wait();
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        hasTask.notify_all();
        for(std::thread& t : workers) t.join();
    }

    void RecordPool::push(void (*fn)(void*), void* user) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            tasks.push_back({ fn, user });
            ++outstanding;
        }
        hasTask.notify_one();
    }

    void RecordPool::wait() {
        std::unique_lock<std::mutex> lock(mutex);
        while(outstanding) {
            if(!tasks.empty()) {   // 남은 일을 이 스레드도 집음
                const Task t = tasks.front();
                tasks.pop_front();
                lock.unlock();
                t.fn(t.user);
                lock.lock();
                if(--outstanding == 0) allDone.notify_all();
                continue;
            }
            allDone.wait(lock);   // 남은 것은 작업 스레드가 도는 중
        }
    }

    bool RecordPool::busy() const {
        std::lock_guard<std::mutex> lock(mutex);
        return outstanding != 0;
    }

    void RecordPool::workerMain() {
        std::unique_lock<std::mutex> lock(mutex);
        for(;;) {
            hasTask.wait(lock, [this] { return stopping || !tasks.empty(); });
            if(tasks.empty()) return;   // 멈춤이고 남은 일 없음
            const Task t = tasks.front();
            tasks.pop_front();
            lock.unlock();
            t.fn(t.user);
            lock.lock();
            if(--outstanding == 0) allDone.notify_all();
        }
    }
}
