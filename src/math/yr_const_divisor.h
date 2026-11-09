#ifndef YR_CONST_DIVISOR_H_
#define YR_CONST_DIVISOR_H_

#include <cstdint>
#include <type_traits>

namespace yr {

    /// 몫과 나머지 한 쌍(ConstDivisor::divmod).
    template<class T>
    struct DivMod {
        T quot;
        T rem;
    };

    /// 같은 제수로 여러 번 나눌 때 쓰는 미리 셈한 제수(spec-15 B). T 는 uint32_t·int32_t·uint64_t·int64_t.
    ///
    /// 만들 때(cpp) 경로 하나를 정합니다.
    /// - UNIT: |d| = 1. 몫은 n 그대로(d = −1 이면 부호 반전), 나머지 0.
    /// - POW2: |d| = 2^k(k ≥ 1). 시프트. 부호 있으면 음수 피제수에 |d|−1 을 더하는 보정을 분기 없이, 나머지는 마스크.
    /// - MAGIC: 그 밖. |n| ≤ limit() 이면 몫 = (|n|·m) >> s (64비트 곱 한 번, 128비트 곱 없음), 넘으면 하드웨어 나눗셈.
    ///   m = ⌈2^s/|d|⌉ 이고, s 는 만들 때 0~63 을 다 시험해 limit 이 가장 넓은 것을 고릅니다.
    ///   limit 은 정확(|n|·e < 2^s, e = m·|d| − 2^s)과 넘침(|n|·m < 2^64) 둘 다를 지키는 가장 큰 |n| 입니다.
    ///   limit 이 피제수 크기의 최대(부호 없으면 T 의 최대, 있으면 |T 의 최소|)에 못 미치면 checked() 가 true 입니다.
    ///   32비트 타입은 대부분 checked() == false(i32 는 전부, u32 는 7 같은 제수만 true), 64비트 타입은 대략 |n| < 2^32 까지.
    /// - ZERO: d = 0. 만들 때 YR_DEBUG_ALERT. 나누면 몫 0·나머지 n(나눌 때는 알림 없음).
    ///
    /// 결과는 C++ `/`·`%`(0 쪽 버림, 나머지는 피제수 부호)와 같습니다. **예외는 둘뿐입니다.**
    /// - d = 0: 몫 0, 나머지 n.
    /// - T 의 최소 / −1: 몫은 감싸기(T 의 최소), 나머지 0. 알림 없음.
    ///
    /// 부호 있는 타입은 |n|·|d| 를 부호 없이 돌린 뒤 끝에 부호를 붙입니다(몫은 부호가 다르면 음, 나머지는 피제수 부호;
    /// XOR·빼기로 분기 없이). 호출마다 경로 분기 하나 + (MAGIC 이면) 범위 검사 하나입니다.
    /// 4칸 판은 simd::div4·mod4(int32_t·uint32_t)에 있습니다.
    template<class T>
    class ConstDivisor {
        static_assert(std::is_same_v<T, uint32_t> || std::is_same_v<T, int32_t> || std::is_same_v<T, uint64_t> || std::is_same_v<T, int64_t>,
            "ConstDivisor 는 uint32_t·int32_t·uint64_t·int64_t");
    public:
        using U = std::make_unsigned_t<T>;
        enum class Path : uint8_t { UNIT, POW2, MAGIC, ZERO };

        /// 제수 1.
        ConstDivisor() : m_(0), d_(1), absD_(1), dsign_(0), limit_(U(~U(0))), s_(0), path_(Path::UNIT), checked_(false) {}
        /// 경로·m·s·limit 을 셉니다. d = 0 이면 YR_DEBUG_ALERT 뒤 ZERO.
        explicit ConstDivisor(T d);

        T divisor() const { return d_; }
        Path path() const { return path_; }
        /// MAGIC 에서 범위 검사가 실제로 걸릴 수 있는지(limit 이 피제수 크기의 최대보다 작음).
        bool checked() const { return checked_; }
        /// MAGIC 의 빠른 경로 최대 |n|(부호 없는 크기). 다른 경로에서는 의미 없음.
        U limit() const { return limit_; }
        /// MAGIC 의 m(POW2 는 0). 4칸 판이 씁니다.
        uint64_t magic() const { return m_; }
        /// MAGIC 의 s, POW2 의 k.
        uint32_t shift() const { return s_; }
        /// |d|(부호 없는 크기, T 의 최소도 그대로 표현).
        U absDivisor() const { return absD_; }
        /// d < 0 이면 모든 비트 1, 아니면 0.
        U divisorSign() const { return dsign_; }

        T div(T n) const {
            if constexpr (std::is_signed_v<T>) {
                const U sn = U(n >> (sizeof(T) * 8 - 1));
                const U un = (U(n) ^ sn) - sn;
                switch (path_) {
                case Path::MAGIC:
                    if (un <= limit_) {
                        const U q = U((uint64_t(un) * m_) >> s_);
                        const U qs = sn ^ dsign_;
                        return T((q ^ qs) - qs);
                    }
                    return T(n / d_);
                case Path::POW2: {
                    const U q = U(T(U(n) + (sn & (absD_ - 1))) >> s_);
                    return T((q ^ dsign_) - dsign_);
                }
                case Path::UNIT: return T((U(n) ^ dsign_) - dsign_);
                default: return T(0);
                }
            }
            else {
                switch (path_) {
                case Path::MAGIC:
                    if (n <= limit_) { return T((uint64_t(n) * m_) >> s_); }
                    return n / d_;
                case Path::POW2: return n >> s_;
                case Path::UNIT: return n;
                default: return T(0);
                }
            }
        }

        T mod(T n) const {
            if constexpr (std::is_signed_v<T>) {
                const U sn = U(n >> (sizeof(T) * 8 - 1));
                const U un = (U(n) ^ sn) - sn;
                switch (path_) {
                case Path::MAGIC:
                    if (un <= limit_) {
                        const U r = un - U((uint64_t(un) * m_) >> s_) * absD_;
                        return T((r ^ sn) - sn);
                    }
                    return T(n % d_);
                case Path::POW2: return T(U(n) - ((U(n) + (sn & (absD_ - 1))) & ~(absD_ - 1)));
                case Path::UNIT: return T(0);
                default: return n;
                }
            }
            else {
                switch (path_) {
                case Path::MAGIC:
                    if (n <= limit_) { return n - T((uint64_t(n) * m_) >> s_) * d_; }
                    return n % d_;
                case Path::POW2: return n & (absD_ - 1);
                case Path::UNIT: return T(0);
                default: return n;
                }
            }
        }

        DivMod<T> divmod(T n) const {
            if constexpr (std::is_signed_v<T>) {
                const U sn = U(n >> (sizeof(T) * 8 - 1));
                const U un = (U(n) ^ sn) - sn;
                switch (path_) {
                case Path::MAGIC:
                    if (un <= limit_) {
                        const U q = U((uint64_t(un) * m_) >> s_);
                        const U r = un - q * absD_;
                        const U qs = sn ^ dsign_;
                        return { T((q ^ qs) - qs), T((r ^ sn) - sn) };
                    }
                    return { T(n / d_), T(n % d_) };
                case Path::POW2: {
                    const U t = U(n) + (sn & (absD_ - 1));
                    const U q = U(T(t) >> s_);
                    return { T((q ^ dsign_) - dsign_), T(U(n) - (t & ~(absD_ - 1))) };
                }
                case Path::UNIT: return { T((U(n) ^ dsign_) - dsign_), T(0) };
                default: return { T(0), n };
                }
            }
            else {
                switch (path_) {
                case Path::MAGIC:
                    if (n <= limit_) {
                        const T q = T((uint64_t(n) * m_) >> s_);
                        return { q, T(n - q * d_) };
                    }
                    return { T(n / d_), T(n % d_) };
                case Path::POW2: return { T(n >> s_), T(n & (absD_ - 1)) };
                case Path::UNIT: return { n, T(0) };
                default: return { T(0), n };
                }
            }
        }

    private:
        uint64_t m_;
        T d_;
        U absD_;
        U dsign_;
        U limit_;
        uint8_t s_;
        Path path_;
        bool checked_;
    };

    extern template class ConstDivisor<uint32_t>;
    extern template class ConstDivisor<int32_t>;
    extern template class ConstDivisor<uint64_t>;
    extern template class ConstDivisor<int64_t>;
}

#endif
