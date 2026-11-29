#include "yr_mutex.h"
#include "yr_log.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#ifndef NDEBUG
#   include <atomic>
#   include <thread>
#endif

namespace yr {

    // ---------------------------------------------------------------- Mutex

    namespace {
#ifdef NDEBUG
        using MutexBox = std::mutex;
#else
        /// Debug: std::mutex + 주인 스레드 + 같은 스레드가 다시 잡은 빚(주인만 읽고 씀).
        struct MutexBox {
            std::mutex m;
            std::atomic<std::thread::id> owner{};
            uint32_t debt = 0;
        };
#endif
    }

    Mutex::Mutex() noexcept {
        static_assert(sizeof(MutexBox) <= sizeof(storage_), "Mutex: 저장소가 std::mutex(+Debug 기록) 보다 작습니다");
        static_assert(alignof(MutexBox) <= 8, "Mutex: 정렬이 8 보다 큽니다");
        new (storage_) MutexBox();
    }

    Mutex::~Mutex() { std::launder(reinterpret_cast<MutexBox*>(storage_))->~MutexBox(); }

#ifdef NDEBUG
    void Mutex::lock() noexcept { std::launder(reinterpret_cast<MutexBox*>(storage_))->lock(); }
    void Mutex::unlock() noexcept { std::launder(reinterpret_cast<MutexBox*>(storage_))->unlock(); }
    bool Mutex::tryLock() noexcept { return std::launder(reinterpret_cast<MutexBox*>(storage_))->try_lock(); }
#else
    void Mutex::lock() noexcept {
        MutexBox& b = *std::launder(reinterpret_cast<MutexBox*>(storage_));
        const std::thread::id self = std::this_thread::get_id();
        if (b.owner.load(std::memory_order_relaxed) == self) {
            YR_DEBUG_ALERT("Mutex: 같은 스레드가 다시 잡음(재진입 — RecursiveMutex 를 쓰십시오)");
            ++b.debt;   // 잠그지 않고 빚만 — 짝인 unlock 이 갚음
            return;
        }
        b.m.lock();
        b.owner.store(self, std::memory_order_relaxed);
    }

    void Mutex::unlock() noexcept {
        MutexBox& b = *std::launder(reinterpret_cast<MutexBox*>(storage_));
        if (b.owner.load(std::memory_order_relaxed) != std::this_thread::get_id()) {
            YR_DEBUG_ALERT("Mutex: 쥐지 않은 스레드가 풂");
            return;
        }
        if (b.debt) { --b.debt; return; }
        b.owner.store(std::thread::id(), std::memory_order_relaxed);
        b.m.unlock();
    }

    bool Mutex::tryLock() noexcept {
        MutexBox& b = *std::launder(reinterpret_cast<MutexBox*>(storage_));
        const std::thread::id self = std::this_thread::get_id();
        if (b.owner.load(std::memory_order_relaxed) == self) {
            YR_DEBUG_ALERT("Mutex: 같은 스레드가 다시 tryLock(재진입)");
            return false;
        }
        if (!b.m.try_lock()) { return false; }
        b.owner.store(self, std::memory_order_relaxed);
        return true;
    }
#endif

    // ---------------------------------------------------------------- RecursiveMutex

    RecursiveMutex::RecursiveMutex() noexcept {
        static_assert(sizeof(std::recursive_mutex) <= sizeof(storage_), "RecursiveMutex: 저장소가 std::recursive_mutex 보다 작습니다");
        static_assert(alignof(std::recursive_mutex) <= 8, "RecursiveMutex: 정렬이 8 보다 큽니다");
        new (storage_) std::recursive_mutex();
    }

    RecursiveMutex::~RecursiveMutex() { std::launder(reinterpret_cast<std::recursive_mutex*>(storage_))->~recursive_mutex(); }

    void RecursiveMutex::lock() noexcept { std::launder(reinterpret_cast<std::recursive_mutex*>(storage_))->lock(); }
    void RecursiveMutex::unlock() noexcept { std::launder(reinterpret_cast<std::recursive_mutex*>(storage_))->unlock(); }
    bool RecursiveMutex::tryLock() noexcept { return std::launder(reinterpret_cast<std::recursive_mutex*>(storage_))->try_lock(); }

    // ---------------------------------------------------------------- ConditionVariable

    ConditionVariable::ConditionVariable() noexcept {
        static_assert(sizeof(std::condition_variable) <= sizeof(storage_), "ConditionVariable: 저장소가 std::condition_variable 보다 작습니다");
        static_assert(alignof(std::condition_variable) <= 8, "ConditionVariable: 정렬이 8 보다 큽니다");
        new (storage_) std::condition_variable();
    }

    ConditionVariable::~ConditionVariable() { std::launder(reinterpret_cast<std::condition_variable*>(storage_))->~condition_variable(); }

    // 기다리기: LockGuard 가 쥔 Mutex 안의 std::mutex 를 unique_lock 으로 넘겨받아(adopt) std::condition_variable 로 기다리고,
    // 돌아오면 unique_lock 이 다시 쥔 채로 놓아 줍니다(release — LockGuard 가 범위 끝에서 풂). Debug 는 기다리는 동안 주인 기록을 비움.
    void ConditionVariable::wait(LockGuard<Mutex>& held) noexcept {
        MutexBox& b = *std::launder(reinterpret_cast<MutexBox*>(held.mutex().storage_));
#ifndef NDEBUG
        if (b.debt) { YR_DEBUG_ALERT("ConditionVariable: 재진입한 Mutex 로 기다림(바깥 잠금까지 놓게 됨)"); }
        b.owner.store(std::thread::id(), std::memory_order_relaxed);
#endif
#ifdef NDEBUG
        std::unique_lock<std::mutex> ul(b, std::adopt_lock);
#else
        std::unique_lock<std::mutex> ul(b.m, std::adopt_lock);
#endif
        std::launder(reinterpret_cast<std::condition_variable*>(storage_))->wait(ul);
        ul.release();
#ifndef NDEBUG
        b.owner.store(std::this_thread::get_id(), std::memory_order_relaxed);
#endif
    }

    bool ConditionVariable::waitFor(LockGuard<Mutex>& held, uint32_t ms) noexcept {
        MutexBox& b = *std::launder(reinterpret_cast<MutexBox*>(held.mutex().storage_));
#ifndef NDEBUG
        if (b.debt) { YR_DEBUG_ALERT("ConditionVariable: 재진입한 Mutex 로 기다림(바깥 잠금까지 놓게 됨)"); }
        b.owner.store(std::thread::id(), std::memory_order_relaxed);
#endif
#ifdef NDEBUG
        std::unique_lock<std::mutex> ul(b, std::adopt_lock);
#else
        std::unique_lock<std::mutex> ul(b.m, std::adopt_lock);
#endif
        const std::cv_status st = std::launder(reinterpret_cast<std::condition_variable*>(storage_))->wait_for(ul, std::chrono::milliseconds(ms));
        ul.release();
#ifndef NDEBUG
        b.owner.store(std::this_thread::get_id(), std::memory_order_relaxed);
#endif
        return st == std::cv_status::no_timeout;
    }

    void ConditionVariable::notifyOne() noexcept { std::launder(reinterpret_cast<std::condition_variable*>(storage_))->notify_one(); }
    void ConditionVariable::notifyAll() noexcept { std::launder(reinterpret_cast<std::condition_variable*>(storage_))->notify_all(); }

}
