#include "yr_mutex.h"

#include <mutex>
#include <new>

namespace yr {

    Mutex::Mutex() noexcept {
        static_assert(sizeof(std::mutex) <= sizeof(storage_), "Mutex: 저장소가 std::mutex 보다 작습니다");
        static_assert(alignof(std::mutex) <= 8, "Mutex: std::mutex 정렬이 8 보다 큽니다");
        new (storage_) std::mutex();
    }

    Mutex::~Mutex() { std::launder(reinterpret_cast<std::mutex*>(storage_))->~mutex(); }

    void Mutex::lock() noexcept { std::launder(reinterpret_cast<std::mutex*>(storage_))->lock(); }
    void Mutex::unlock() noexcept { std::launder(reinterpret_cast<std::mutex*>(storage_))->unlock(); }
    bool Mutex::tryLock() noexcept { return std::launder(reinterpret_cast<std::mutex*>(storage_))->try_lock(); }

}
