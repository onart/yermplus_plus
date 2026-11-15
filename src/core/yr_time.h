#ifndef YR_TIME_H_
#define YR_TIME_H_

// 시간 길이·시각(spec-24 SD 유형 2, std::chrono 대신). 헤더는 <cstdint> 만 — 시계를 읽는 것은 yr_time.cpp(그 안에서만 std::chrono).
//
//   Duration   시간 길이. int64 나노초 하나(약 ±292 년). Duration::ns·ms·s·fromSeconds 로 만들고, nanoseconds·milliseconds·seconds 로 읽음.
//   TimePoint  단조 시계(steady_clock) 위 시각. TimePoint::now(). 시각 − 시각 = Duration, 시각 ± Duration = 시각.
//
// 기본값은 0(길이 0·시계의 기원). 산술은 넘침을 검사하지 않습니다.

#include <cstdint>

namespace yr {

    class Duration {
    public:
        constexpr Duration() noexcept = default;

        static constexpr Duration ns(int64_t n) noexcept { return Duration(n); }
        static constexpr Duration us(int64_t n) noexcept { return Duration(n * 1000); }
        static constexpr Duration ms(int64_t n) noexcept { return Duration(n * 1000000); }
        static constexpr Duration s(int64_t n) noexcept { return Duration(n * 1000000000); }
        /// 실수 초(0 쪽으로 잘라 나노초).
        static constexpr Duration fromSeconds(double sec) noexcept { return Duration(int64_t(sec * 1e9)); }
        static constexpr Duration zero() noexcept { return Duration(); }

        constexpr int64_t nanoseconds() const noexcept { return n_; }
        /// 0 쪽으로 자름(std::chrono::duration_cast 와 같음).
        constexpr int64_t microseconds() const noexcept { return n_ / 1000; }
        constexpr int64_t milliseconds() const noexcept { return n_ / 1000000; }
        /// 실수 초.
        constexpr double seconds() const noexcept { return double(n_) * 1e-9; }

        constexpr Duration operator+(Duration o) const noexcept { return Duration(n_ + o.n_); }
        constexpr Duration operator-(Duration o) const noexcept { return Duration(n_ - o.n_); }
        constexpr Duration operator-() const noexcept { return Duration(-n_); }
        constexpr Duration operator*(int64_t k) const noexcept { return Duration(n_ * k); }
        constexpr Duration operator/(int64_t k) const noexcept { return Duration(n_ / k); }
        /// 길이 ÷ 길이 = 몇 배(0 쪽으로 자름).
        constexpr int64_t operator/(Duration o) const noexcept { return n_ / o.n_; }
        constexpr Duration operator%(Duration o) const noexcept { return Duration(n_ % o.n_); }
        Duration& operator+=(Duration o) noexcept {
            n_ += o.n_;
            return *this;
        }
        Duration& operator-=(Duration o) noexcept {
            n_ -= o.n_;
            return *this;
        }

        constexpr bool operator==(Duration o) const noexcept { return n_ == o.n_; }
        constexpr bool operator!=(Duration o) const noexcept { return n_ != o.n_; }
        constexpr bool operator<(Duration o) const noexcept { return n_ < o.n_; }
        constexpr bool operator<=(Duration o) const noexcept { return n_ <= o.n_; }
        constexpr bool operator>(Duration o) const noexcept { return n_ > o.n_; }
        constexpr bool operator>=(Duration o) const noexcept { return n_ >= o.n_; }

    private:
        constexpr explicit Duration(int64_t n) noexcept : n_(n) {}
        int64_t n_ = 0;
    };

    constexpr Duration operator*(int64_t k, Duration d) noexcept { return d * k; }

    class TimePoint {
    public:
        constexpr TimePoint() noexcept = default;

        /// 지금(단조 시계). cpp.
        static TimePoint now() noexcept;
        /// 시계의 기원에서 잰 길이(같은 실행 안에서만 뜻이 있음).
        static constexpr TimePoint sinceEpoch(Duration d) noexcept { return TimePoint(d); }
        constexpr Duration sinceEpoch() const noexcept { return d_; }

        constexpr Duration operator-(TimePoint o) const noexcept { return d_ - o.d_; }
        constexpr TimePoint operator+(Duration d) const noexcept { return TimePoint(d_ + d); }
        constexpr TimePoint operator-(Duration d) const noexcept { return TimePoint(d_ - d); }
        TimePoint& operator+=(Duration d) noexcept {
            d_ += d;
            return *this;
        }
        TimePoint& operator-=(Duration d) noexcept {
            d_ -= d;
            return *this;
        }

        constexpr bool operator==(TimePoint o) const noexcept { return d_ == o.d_; }
        constexpr bool operator!=(TimePoint o) const noexcept { return d_ != o.d_; }
        constexpr bool operator<(TimePoint o) const noexcept { return d_ < o.d_; }
        constexpr bool operator<=(TimePoint o) const noexcept { return d_ <= o.d_; }
        constexpr bool operator>(TimePoint o) const noexcept { return d_ > o.d_; }
        constexpr bool operator>=(TimePoint o) const noexcept { return d_ >= o.d_; }

    private:
        constexpr explicit TimePoint(Duration d) noexcept : d_(d) {}
        Duration d_;
    };

}

#endif // YR_TIME_H_
