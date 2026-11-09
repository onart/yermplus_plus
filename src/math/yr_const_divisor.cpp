#include "yr_const_divisor.h"
#include "../core/yr_log.h"

namespace yr {

    template<class T>
    ConstDivisor<T>::ConstDivisor(T d) : m_(0), d_(d), absD_(0), dsign_(0), limit_(0), s_(0), path_(Path::ZERO), checked_(false) {
        if constexpr (std::is_signed_v<T>) { dsign_ = U(d >> (sizeof(T) * 8 - 1)); }
        absD_ = (U(d) ^ dsign_) - dsign_;
        if (d == 0) {
            YR_DEBUG_ALERT("ConstDivisor: 0 제수");
            return;
        }
        if (absD_ == 1) {
            path_ = Path::UNIT;
            limit_ = U(~U(0));
            return;
        }
        if ((absD_ & (absD_ - 1)) == 0) {
            path_ = Path::POW2;
            uint8_t k = 0;
            while ((U(1) << k) != absD_) { ++k; }
            s_ = k;
            limit_ = U(~U(0));
            return;
        }
        // MAGIC: s 를 0~63 다 시험해 limit 이 가장 넓은 것(같으면 작은 s). 모두 64비트 안에서 셈(2^s ≤ 2^63).
        // m = ⌈2^s/D⌉ = q + (r ≠ 0), e = m·D − 2^s = (r ? D − r : 0).
        // 정확: |n|·e ≤ 2^s − 1 이면 ⌊|n|·m / 2^s⌋ = ⌊|n|/D⌋ (나머지가 D−1 인 가장 나쁜 경우에도).
        // 넘침: |n|·m ≤ 2^64 − 1.
        const uint64_t D = uint64_t(absD_);
        const uint64_t maxN = std::is_signed_v<T> ? (uint64_t(1) << (sizeof(T) * 8 - 1)) : uint64_t(U(~U(0)));
        uint64_t bestLimit = 0;
        uint64_t bestM = 0;
        uint8_t bestS = 0;
        for (uint8_t s = 0; s < 64; ++s) {
            const uint64_t p = uint64_t(1) << s;
            const uint64_t q = p / D;
            const uint64_t r = p % D;
            const uint64_t m = q + (r != 0 ? 1 : 0);
            const uint64_t e = r != 0 ? D - r : 0;
            uint64_t lim = e != 0 ? (p - 1) / e : ~uint64_t(0);
            const uint64_t over = ~uint64_t(0) / m;
            if (over < lim) { lim = over; }
            if (maxN < lim) { lim = maxN; }
            if (lim > bestLimit) {
                bestLimit = lim;
                bestM = m;
                bestS = s;
            }
        }
        path_ = Path::MAGIC;
        m_ = bestM;
        s_ = bestS;
        limit_ = U(bestLimit);
        checked_ = bestLimit < maxN;
    }

    template class ConstDivisor<uint32_t>;
    template class ConstDivisor<int32_t>;
    template class ConstDivisor<uint64_t>;
    template class ConstDivisor<int64_t>;
}
