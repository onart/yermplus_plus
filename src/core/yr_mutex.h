#ifndef YR_MUTEX_H_
#define YR_MUTEX_H_

// 잠금(spec-24 SD 유형 2, spec-36 THa). 헤더는 STL 없이 불투명 저장소만 — 구현은 yr_mutex.cpp(그 안에서 std::mutex 등).
//
//   Mutex              재귀 아님. lock·unlock·tryLock. 복사·이동 없음.
//                      Debug(NDEBUG 없음)에서는 주인 스레드를 기록해, 같은 스레드가 다시 잡거나 남이 풀면 YR_DEBUG_ALERT 로 알립니다.
//                      알린 뒤에도 교착 없이 계속 돕니다: 다시 잡기는 실제로 잠그지 않고 빚만 쌓고, 짝인 unlock 이 빚을 갚습니다.
//                      남의 풀기는 풀지 않습니다. Release 에서는 기록이 없습니다(저장소도 std::mutex 만).
//   RecursiveMutex     같은 스레드가 겹쳐 잡을 수 있는 잠금(잡은 수만큼 풉니다). lock·unlock·tryLock. 복사·이동 없음.
//   ConditionVariable  Mutex 와 함께 기다리기. wait·waitFor 는 LockGuard<Mutex> 로 쥔 잠금을 기다리는 동안 놓았다가 돌아올 때 다시 쥡니다.
//                      술어는 받지 않습니다 — 부르는 쪽이 조건 고리를 돌립니다(술어 없이 깨어날 수 있음).
//   LockGuard<M>       범위 동안 잠금(M 은 lock·unlock 을 가진 것 — Mutex·RecursiveMutex 또는 아무것도 안 하는 대역). LockGuard g(m); 로 M 을 추론.
//                      LockGuard g(m, ADOPT_LOCK); 는 이미 잡은(tryLock 이 true 였던) 잠금을 넘겨받아 범위 끝에서 풀기만 합니다.
//   UnlockGuard<M>     범위 동안 LockGuard 의 잠금을 풀고 소멸자에서 다시 잡습니다(쥔 채 일을 잠금 밖에서 돌릴 때). UnlockGuard u(g);
//
// 생성자가 constexpr 가 아니므로 다른 정적 객체의 생성자에서 쓰는 전역 잠금은 두지 마십시오(정적 초기화 순서).

#include <cstdint>

namespace yr {

    class ConditionVariable;

    class Mutex {
    public:
        Mutex() noexcept;
        ~Mutex();
        Mutex(const Mutex&) = delete;
        Mutex& operator=(const Mutex&) = delete;

        void lock() noexcept;
        void unlock() noexcept;
        /// 잡았으면 true(기다리지 않음). Debug 에서 이미 쥔 스레드가 부르면 알리고 false.
        bool tryLock() noexcept;

    private:
        friend class ConditionVariable;
#ifdef NDEBUG
        /// std::mutex 자리(가장 큰 플랫폼 MSVC x64 의 80 바이트, cpp 가 크기·정렬 검사).
        alignas(8) unsigned char storage_[80];
#else
        /// std::mutex + 주인 기록(cpp 가 크기·정렬 검사).
        alignas(8) unsigned char storage_[104];
#endif
    };

    class RecursiveMutex {
    public:
        RecursiveMutex() noexcept;
        ~RecursiveMutex();
        RecursiveMutex(const RecursiveMutex&) = delete;
        RecursiveMutex& operator=(const RecursiveMutex&) = delete;

        void lock() noexcept;
        void unlock() noexcept;
        /// 잡았으면 true(기다리지 않음). 이미 쥔 스레드는 늘 true.
        bool tryLock() noexcept;

    private:
        /// std::recursive_mutex 자리(cpp 가 크기·정렬 검사).
        alignas(8) unsigned char storage_[80];
    };

    /// LockGuard 가 이미 잡은 잠금을 넘겨받는다는 꼬리표.
    struct AdoptLock {};
    inline constexpr AdoptLock ADOPT_LOCK{};

    template<class M>
    class LockGuard {
    public:
        explicit LockGuard(M& m) noexcept : m_(m) { m_.lock(); }
        /// 이미 잡은 잠금(같은 스레드가 tryLock 으로)을 넘겨받음 — 잡지 않고 범위 끝에서 풂.
        LockGuard(M& m, AdoptLock) noexcept : m_(m) {}
        ~LockGuard() { m_.unlock(); }
        LockGuard(const LockGuard&) = delete;
        LockGuard& operator=(const LockGuard&) = delete;
        /// 쥔 잠금(ConditionVariable 이 기다리는 동안 놓을 때 씀).
        M& mutex() const noexcept { return m_; }
    private:
        M& m_;
    };

    template<class M>
    class UnlockGuard {
    public:
        explicit UnlockGuard(LockGuard<M>& held) noexcept : m_(held.mutex()) { m_.unlock(); }
        ~UnlockGuard() { m_.lock(); }
        UnlockGuard(const UnlockGuard&) = delete;
        UnlockGuard& operator=(const UnlockGuard&) = delete;
    private:
        M& m_;
    };

    class ConditionVariable {
    public:
        ConditionVariable() noexcept;
        ~ConditionVariable();
        ConditionVariable(const ConditionVariable&) = delete;
        ConditionVariable& operator=(const ConditionVariable&) = delete;

        /// 쥔 잠금을 놓고 깨울 때까지 기다린 뒤 다시 쥡니다. 깨운 일 없이 돌아올 수 있습니다.
        void wait(LockGuard<Mutex>& held) noexcept;
        /// wait 와 같되 ms 밀리초까지만. 시간이 다 되어 돌아왔으면 false(그래도 잠금은 다시 쥠).
        bool waitFor(LockGuard<Mutex>& held, uint32_t ms) noexcept;
        void notifyOne() noexcept;
        void notifyAll() noexcept;

    private:
        /// std::condition_variable 자리(cpp 가 크기·정렬 검사).
        alignas(8) unsigned char storage_[80];
    };

}

#endif // YR_MUTEX_H_
