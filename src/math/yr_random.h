#ifndef YR_RANDOM_H_
#define YR_RANDOM_H_

// 시드 결정적 표본(spec-39 X).
//
//   Rng                 카운터 기반 splitmix64. 상태 = 열쇠 64 + 카운터 64(16 바이트, POD). n 번째 값은 mix(열쇠 + (n+1)·γ) 라
//                       seek(n) 이 O(1), split(번호) 는 열쇠를 섞어 하위 스트림을 만듭니다. Rng(seed) 의 열은 표준 splitmix64(상태 = seed)와 같습니다.
//   Distribution        분포 하나(균등 [a,b)·정규·가중 이산·사용자 표(구간 선형 밀도)). 연속은 quantile(u), 이산은 pick(r).
//                       가중·표는 배열을 가지므로 이동만 됩니다(SampleStream 은 가리키기만 함 — 살아 있는 동안 두십시오).
//   SampleStream<T>     분포 + 모드 + Rng 를 묶어 끝없이 내놓는 iterable. T 는 float(연속 분포) 또는 uint32_t(이산 분포의 번호).
//                       next() 또는 범위 for(끝 없음 — break 로 나옴). 복사하면 그 지점부터 같은 열(되감기·저장).
//                       n 번째 표본(0 부터)은 Rng 의 n 번째 값을 씁니다 — 위치를 n 으로 둔 Rng 로 만들면 그 표본부터(SPREAD 도 O(칸 수)).
//   SampleMode          INDEPENDENT: 표본마다 독립.
//                       SPREAD: 뭉침·연속 반복을 줄임. u 를 칸 K 개로 나누고 한 바퀴(K 표본)에 칸마다 한 번씩, 순서는 바퀴마다 섞음
//                               (칸 안의 자리는 무작위). 주변 분포는 그대로이고, 잇단 두 표본은 같은 칸에 들지 않습니다(바퀴 경계 포함, K ≥ 2).
//                       SMOOTH: 앞 값과 이어짐(연속 분포만). 표준 정규 AR(1) z(n) = ρ·z(n−1) + √(1−ρ²)·ε(n) 을 u = Φ(z) 로 분포의 역 CDF 에
//                               넣음 — 주변 분포는 그대로, ε(n) 은 Rng 의 n 번째 값. 첫 표본은 정상 분포에서 바로(z = ε).
//                               앞 값에 기대므로 위치를 옮긴 Rng 로 만들면 그 자리에서 새로 시작합니다(같은 열을 이으려면 복사).
//
// 결정성(spec-39 축 5): 이산(번호) 출력은 플랫폼(win·android·웹)·컴파일러 사이 비트 동일 — 정수 경로와, 무게를 문턱으로 바꿀 때의
// 더하기·나누기·2의 거듭제곱 곱(IEEE 정확 반올림, 곱한 뒤 더하는 자리가 없어 FMA 수축도 없음)만 씁니다.
// float 출력은 같은 빌드·같은 기계에서만 같습니다(정규의 역 CDF 등).

#include <cstdint>
#include <type_traits>

#include "../core/yr_array.h"

namespace yr {

    /// 카운터 기반 splitmix64. 복사하면 그 지점부터 같은 열입니다.
    class Rng {
    public:
        static constexpr uint64_t GAMMA = 0x9E3779B97F4A7C15ull;

        /// 씨앗 0.
        Rng() : key_(0), counter_(0) {}
        /// 표준 splitmix64(상태 = seed)와 같은 열.
        explicit Rng(uint64_t seed) : key_(seed), counter_(0) {}

        /// 다음 64 비트.
        uint64_t next() {
            uint64_t z = key_ + (++counter_) * GAMMA;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
        /// 다음 값의 위 32 비트.
        uint32_t nextU32() { return uint32_t(next() >> 32); }
        /// [0, n) 균일 정수(n = 0 이면 0). 곱하기-시프트 + 거절(치우침 없음, 정수만이라 플랫폼 동일).
        uint32_t below(uint32_t n);
        /// [0, 1) 의 double(위 53 비트).
        double nextDouble01() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }

        /// 다음 next() 가 0 부터 센 n 번째 값이 되게 합니다.
        void seek(uint64_t n) { counter_ = n; }
        /// 지금까지 꺼낸 수(= 다음 값의 번호).
        uint64_t position() const { return counter_; }
        /// 열쇠(씨앗에서 정해짐).
        uint64_t key() const { return key_; }
        /// 하위 스트림: 열쇠를 stream 과 섞은 새 Rng(위치 0). 같은 (열쇠, stream) 은 같은 열, 이 Rng 의 위치와는 무관합니다.
        Rng split(uint64_t stream) const;

        bool operator==(const Rng& o) const { return key_ == o.key_ && counter_ == o.counter_; }
        bool operator!=(const Rng& o) const { return !(*this == o); }

    private:
        uint64_t key_;
        uint64_t counter_;
    };

    enum class DistributionKind : uint8_t { UNIFORM, NORMAL, WEIGHTED, TABLE };

    /// 분포 하나. 정적 만들기로 만들고, 잘못된 인자는 YR_DEBUG_ALERT 뒤 무해한 분포(연속은 늘 0, 이산은 늘 번호 0)가 되며 valid() 가 false 입니다.
    class Distribution {
    public:
        /// [a, b) 균등. a == b 면 늘 a. a > b·유한 아님은 잘못.
        static Distribution uniform(float a, float b);
        /// 정규(평균·표준편차). sd = 0 이면 늘 mean. sd < 0·유한 아님은 잘못.
        static Distribution normal(float mean, float sd);
        /// 번호 0 .. n−1 을 무게에 비례해. 무게는 0 이상 유한, 합이 양수여야 합니다(아니면 잘못). 0 인 무게는 나오지 않습니다.
        /// 무게는 2^32 칸 정수 문턱으로 바뀌어 아주 작은 무게(합의 2^−32 미만)는 나오지 않을 수 있습니다.
        static Distribution weighted(const float* weights, uint32_t n);
        /// 구간 선형 밀도: 점 (x[i], density[i]) 사이를 직선으로 이은 밀도(정규화는 알아서). n ≥ 2, x 는 엄격히 증가,
        /// 밀도는 0 이상 유한, 넓이가 양수여야 합니다(아니면 잘못).
        static Distribution table(const float* x, const float* density, uint32_t n);

        Distribution() = default;   // 균등 [0, 0](늘 0), valid() true

        DistributionKind kind() const { return kind_; }
        bool valid() const { return valid_; }
        /// 번호를 내는 분포인지(WEIGHTED).
        bool discrete() const { return kind_ == DistributionKind::WEIGHTED; }
        /// 이산이면 번호 수, 아니면 0(연속은 문턱 배열이 비어 있음).
        uint32_t count() const { return uint32_t(thresholds_.size()); }

        /// 연속 분포의 u ∈ [0, 1] 에 해당하는 값(역 CDF). u = 1 은 위 끝(균등은 b 바로 아래, 정규는 1 − 2^−53 으로 막음). 이산이면 YR_DEBUG_ALERT 뒤 0.
        float quantile(double u) const;
        /// 이산 분포의 r ∈ [0, 2^32) 에 해당하는 번호. 연속이면 YR_DEBUG_ALERT 뒤 0.
        uint32_t pick(uint32_t r) const;

    private:
        DistributionKind kind_ = DistributionKind::UNIFORM;
        bool valid_ = true;
        float p0_ = 0.0f;   // UNIFORM a, NORMAL mean
        float p1_ = 0.0f;   // UNIFORM b, NORMAL sd
        Array<uint64_t> thresholds_;   // WEIGHTED: 번호 i 는 r < thresholds_[i] 인 첫 i(마지막은 2^32)
        Array<float> xs_;              // TABLE 점
        Array<float> densities_;       // TABLE 밀도(정규화 전)
        Array<double> cumulative_;     // TABLE: 구간 i 앞까지의 넓이(n 개, 마지막 = 전체)
    };

    /// 자연스러움 모드(spec-39 축 1).
    enum class SampleMode : uint8_t { INDEPENDENT, SPREAD, SMOOTH };

    /// SampleStream 의 모드 매개변수.
    struct SampleOptions {
        static constexpr uint32_t STRATA_MAX = 64;
        /// SPREAD 의 칸 수(한 바퀴 표본 수), 1 ~ STRATA_MAX. 1 이면 INDEPENDENT 와 같은 열.
        uint32_t strata = 8;
        /// SMOOTH 의 한 걸음 상관 ρ, [0, 1). 0 이면 표본마다 독립(INDEPENDENT 와 같은 분포).
        float correlation = 0.9f;
    };

    namespace detail {
        /// SampleStream 의 비템플릿 몸통(POD — 복사가 곧 되감기 지점).
        struct SampleCore {
            const Distribution* distribution;
            Rng rng;
            SampleMode mode;
            uint8_t strata;                                // SPREAD 칸 수
            bool started;                                  // SMOOTH: z 가 있음
            double correlation;                            // SMOOTH ρ
            double innovation;                             // SMOOTH √(1−ρ²)
            double z;                                      // SMOOTH 지난 정규 값
            uint64_t round;                                // order 가 든 바퀴 번호(UINT64_MAX 면 없음)
            uint8_t order[SampleOptions::STRATA_MAX];      // SPREAD: 그 바퀴의 칸 순서
        };
        void sampleInit(SampleCore* core, const Distribution* distribution, SampleMode mode, const Rng& rng, const SampleOptions& options, bool wantDiscrete);
        float sampleFloat(SampleCore* core);
        uint32_t sampleIndex(SampleCore* core);
    }

    /// 분포의 표본을 끝없이 내놓는 iterable. T 는 float(연속) 또는 uint32_t(이산 번호). 종류가 맞지 않으면 만들 때 YR_DEBUG_ALERT, 값은 늘 0.
    template<class T>
    class SampleStream {
        static_assert(std::is_same_v<T, float> || std::is_same_v<T, uint32_t>, "SampleStream<T>: T 는 float 또는 uint32_t");
    public:
        struct End {};
        /// 범위 for 반복자. begin() 이 첫 값을 꺼내고 ++ 가 다음 값을 꺼냅니다(스트림 자신이 나아감). 끝이 없습니다.
        class Iterator {
        public:
            const T& operator*() const { return value_; }
            Iterator& operator++() { value_ = stream_->next(); return *this; }
            bool operator!=(End) const { return true; }
        private:
            friend class SampleStream;
            explicit Iterator(SampleStream* s) : stream_(s), value_(s->next()) {}
            SampleStream* stream_;
            T value_;
        };

        /// 잘못된 모드·칸 수는 YR_DEBUG_ALERT 뒤 값이 늘 0.
        SampleStream(const Distribution* distribution, SampleMode mode, const Rng& rng, const SampleOptions& options = SampleOptions()) {
            detail::sampleInit(&core_, distribution, mode, rng, options, std::is_same_v<T, uint32_t>);
        }
        SampleStream(const Distribution* distribution, SampleMode mode, uint64_t seed, const SampleOptions& options = SampleOptions())
            : SampleStream(distribution, mode, Rng(seed), options) {}

        T next() {
            if constexpr (std::is_same_v<T, float>) { return detail::sampleFloat(&core_); }
            else { return detail::sampleIndex(&core_); }
        }
        Iterator begin() { return Iterator(this); }
        End end() const { return End{}; }

        const Rng& rng() const { return core_.rng; }
        SampleMode mode() const { return core_.mode; }
        uint32_t strata() const { return core_.strata; }
        float correlation() const { return float(core_.correlation); }
        const Distribution* distribution() const { return core_.distribution; }

    private:
        detail::SampleCore core_;
    };

} // namespace yr

#endif // YR_RANDOM_H_
