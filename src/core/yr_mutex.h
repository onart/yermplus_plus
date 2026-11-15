#ifndef YR_MUTEX_H_
#define YR_MUTEX_H_

// 잠금(spec-24 SD 유형 2, std::mutex·std::lock_guard 대신). 헤더는 STL 없이 불투명 저장소만 — 구현은 yr_mutex.cpp(그 안에서 std::mutex).
//
//   Mutex           재귀 아님. lock·unlock·tryLock. 복사·이동 없음.
//   LockGuard<M>    범위 동안 잠금(M 은 lock·unlock 을 가진 것 — Mutex 또는 아무것도 안 하는 대역). LockGuard g(m); 로 M 을 추론.
//
// 생성자가 constexpr 가 아니므로 다른 정적 객체의 생성자에서 쓰는 전역 Mutex 는 두지 마십시오(정적 초기화 순서).
// std::condition_variable 과 함께 써야 하는 잠금은 std::mutex 그대로(cpp 안).

namespace yr {

    class Mutex {
    public:
        Mutex() noexcept;
        ~Mutex();
        Mutex(const Mutex&) = delete;
        Mutex& operator=(const Mutex&) = delete;

        void lock() noexcept;
        void unlock() noexcept;
        /// 잡았으면 true(기다리지 않음).
        bool tryLock() noexcept;

    private:
        /// std::mutex 자리(가장 큰 플랫폼 MSVC x64 의 80 바이트, cpp 가 크기·정렬 검사).
        alignas(8) unsigned char storage_[80];
    };

    template<class M>
    class LockGuard {
    public:
        explicit LockGuard(M& m) noexcept : m_(m) { m_.lock(); }
        ~LockGuard() { m_.unlock(); }
        LockGuard(const LockGuard&) = delete;
        LockGuard& operator=(const LockGuard&) = delete;
    private:
        M& m_;
    };

}

#endif // YR_MUTEX_H_
