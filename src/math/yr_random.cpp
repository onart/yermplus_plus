// 시드 결정적 표본(yr_random.h, spec-39 X).
#include "yr_random.h"
#include "../core/yr_log.h"

#include <cmath>

namespace yr {
    namespace {
        /// splitmix64 끝섞기.
        uint64_t finalMix(uint64_t z) {
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        /// 표준 정규 역 CDF(Acklam 유리 근사, 상대 오차 1.15e−9 — float 출력에 충분). p 는 (0, 1).
        double normalQuantile(double p) {
            static const double a[6] = { -3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02,
                                         1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00 };
            static const double b[5] = { -5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02,
                                         6.680131188771972e+01, -1.328068155288572e+01 };
            static const double c[6] = { -7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                                         -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00 };
            static const double d[4] = { 7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00 };
            const double low = 0.02425;
            if (p < low) {
                const double q = std::sqrt(-2.0 * std::log(p));
                return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
                       ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
            }
            if (p > 1.0 - low) {
                const double q = std::sqrt(-2.0 * std::log(1.0 - p));
                return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
                       ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
            }
            const double q = p - 0.5;
            const double r = q * q;
            return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
                   (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
        }
    }

    // ---------------------------------------------------------------- Rng

    uint32_t Rng::below(uint32_t n) {
        uint64_t m = uint64_t(nextU32()) * n;
        uint32_t low = uint32_t(m);
        if (low < n) {
            const uint32_t threshold = uint32_t(0u - n) % n;   // 2^32 mod n
            while (low < threshold) {
                m = uint64_t(nextU32()) * n;
                low = uint32_t(m);
            }
        }
        return uint32_t(m >> 32);
    }

    Rng Rng::split(uint64_t stream) const {
        return Rng(finalMix(finalMix(key_ + GAMMA) ^ finalMix(stream ^ 0x6A09E667F3BCC909ull)));
    }

    // ---------------------------------------------------------------- Distribution

    Distribution Distribution::uniform(float a, float b) {
        Distribution d;
        if (!std::isfinite(a) || !std::isfinite(b) || a > b) {
            YR_DEBUG_ALERT("Distribution::uniform: a ≤ b 인 유한 수가 아님", a, b);
            d.valid_ = false;
            return d;
        }
        d.kind_ = DistributionKind::UNIFORM;
        d.p0_ = a;
        d.p1_ = b;
        return d;
    }

    Distribution Distribution::normal(float mean, float sd) {
        Distribution d;
        if (!std::isfinite(mean) || !std::isfinite(sd) || sd < 0.0f) {
            YR_DEBUG_ALERT("Distribution::normal: 평균·표준편차(≥ 0)가 유한 수가 아님", mean, sd);
            d.valid_ = false;
            return d;
        }
        d.kind_ = DistributionKind::NORMAL;
        d.p0_ = mean;
        d.p1_ = sd;
        return d;
    }

    Distribution Distribution::weighted(const float* weights, uint32_t n) {
        Distribution d;
        double total = 0.0;
        bool ok = weights != nullptr && n > 0;
        for (uint32_t i = 0; ok && i < n; ++i) {
            if (!std::isfinite(weights[i]) || weights[i] < 0.0f) { ok = false; }
            else { total += double(weights[i]); }
        }
        if (!ok || !(total > 0.0) || !std::isfinite(total)) {
            YR_DEBUG_ALERT("Distribution::weighted: 무게가 없거나, 음수·유한 아님이 있거나, 합이 양수가 아님", n, total);
            d.kind_ = DistributionKind::WEIGHTED;
            d.valid_ = false;
            d.thresholds_.pushBack(uint64_t(1) << 32);   // 늘 번호 0
            return d;
        }
        d.kind_ = DistributionKind::WEIGHTED;
        d.thresholds_.reserve(n);
        // 문턱 = ⌊누적/합 · 2^32⌋. 더하기·나누기·2^32 곱(정확)만이라 플랫폼 사이 비트 동일. 마지막 양수 무게부터는 누적 = 합이라 정확히 2^32.
        double cumulative = 0.0;
        for (uint32_t i = 0; i < n; ++i) {
            cumulative += double(weights[i]);
            d.thresholds_.pushBack(uint64_t(cumulative / total * 4294967296.0));
        }
        return d;
    }

    Distribution Distribution::table(const float* x, const float* density, uint32_t n) {
        Distribution d;
        bool ok = x != nullptr && density != nullptr && n >= 2;
        double total = 0.0;
        for (uint32_t i = 0; ok && i < n; ++i) {
            if (!std::isfinite(x[i]) || !std::isfinite(density[i]) || density[i] < 0.0f) { ok = false; }
            else if (i > 0) {
                if (!(x[i] > x[i - 1])) { ok = false; }
                else { total += (double(density[i - 1]) + double(density[i])) * 0.5 * (double(x[i]) - double(x[i - 1])); }
            }
        }
        if (!ok || !(total > 0.0) || !std::isfinite(total)) {
            YR_DEBUG_ALERT("Distribution::table: 점이 둘 미만이거나, x 가 엄격히 늘지 않거나, 밀도가 음수·유한 아니거나, 넓이가 양수가 아님", n, total);
            d.valid_ = false;   // 균등 [0, 0](늘 0)
            return d;
        }
        d.kind_ = DistributionKind::TABLE;
        d.xs_.reserve(n);
        d.densities_.reserve(n);
        d.cumulative_.reserve(n);
        double cumulative = 0.0;
        for (uint32_t i = 0; i < n; ++i) {
            if (i > 0) { cumulative += (double(density[i - 1]) + double(density[i])) * 0.5 * (double(x[i]) - double(x[i - 1])); }
            d.xs_.pushBack(x[i]);
            d.densities_.pushBack(density[i]);
            d.cumulative_.pushBack(cumulative);
        }
        return d;
    }

    float Distribution::quantile(double u) const {
        if (kind_ == DistributionKind::UNIFORM) {
            const float v = float(double(p0_) + (double(p1_) - double(p0_)) * u);
            return v < p1_ ? v : (p0_ < p1_ ? std::nextafter(p1_, p0_) : p0_);
        }
        else if (kind_ == DistributionKind::NORMAL) {
            const double p = u > 0x1p-53 ? (u < 1.0 - 0x1p-53 ? u : 1.0 - 0x1p-53) : 0x1p-53;
            return float(double(p0_) + double(p1_) * normalQuantile(p));
        }
        else if (kind_ == DistributionKind::TABLE) {
            const uint32_t n = uint32_t(xs_.size());
            const double t = u * cumulative_[n - 1];
            // t 가 든 구간: cumulative_[i] ≤ t 인 가장 큰 i(0 .. n−2)
            uint32_t lo = 0, hi = n - 2;
            while (lo < hi) {
                const uint32_t mid = (lo + hi + 1u) >> 1;
                if (cumulative_[mid] <= t) { lo = mid; }
                else { hi = mid - 1u; }
            }
            const double x0 = xs_[lo], h = double(xs_[lo + 1]) - x0;
            const double d0 = densities_[lo], d1 = densities_[lo + 1];
            const double local = t - cumulative_[lo];
            // 구간 안 넓이 d0·s + (d1−d0)/(2h)·s² = local 의 근. 뺄셈 상쇄가 없는 꼴 s = 2·local / (d0 + √(d0² + 2·m·local)).
            const double m = (d1 - d0) / h;
            double disc = d0 * d0 + 2.0 * m * local;
            if (disc < 0.0) { disc = 0.0; }
            const double den = d0 + std::sqrt(disc);
            double s = den > 0.0 ? 2.0 * local / den : 0.0;
            if (s > h) { s = h; }
            if (s < 0.0) { s = 0.0; }
            return float(x0 + s);
        }
        else if (kind_ == DistributionKind::WEIGHTED) {
            YR_DEBUG_ALERT("Distribution::quantile: 이산 분포 — pick 을 쓰십시오");
            return 0.0f;
        }
        YR_DEBUG_ALERT("Distribution::quantile: 모르는 종류", int(kind_));
        return 0.0f;
    }

    uint32_t Distribution::pick(uint32_t r) const {
        if (kind_ != DistributionKind::WEIGHTED) {
            YR_DEBUG_ALERT("Distribution::pick: 연속 분포 — quantile 을 쓰십시오", int(kind_));
            return 0u;
        }
        // r < thresholds_[i] 인 첫 i(마지막 문턱이 2^32 라 늘 있음)
        uint32_t lo = 0, hi = uint32_t(thresholds_.size()) - 1u;
        while (lo < hi) {
            const uint32_t mid = (lo + hi) >> 1;
            if (uint64_t(r) < thresholds_[mid]) { hi = mid; }
            else { lo = mid + 1u; }
        }
        return lo;
    }

    // ---------------------------------------------------------------- SampleStream 몸통

    namespace {
        /// SPREAD 바퀴 round 의 섞기 전 칸 순서(열쇠·바퀴 번호로만 정해짐 — Rng::split 과 다른 섞기라 사용자 하위 스트림과 겹치지 않음).
        void rawOrder(uint64_t key, uint64_t round, uint32_t strata, uint8_t* out) {
            Rng r(finalMix(key ^ finalMix(round + 0x5350524541440001ull)));
            for (uint32_t i = 0; i < strata; ++i) { out[i] = uint8_t(i); }
            for (uint32_t i = strata - 1u; i > 0; --i) {
                const uint32_t j = r.below(i + 1u);
                const uint8_t t = out[i]; out[i] = out[j]; out[j] = t;
            }
        }

        /// SPREAD 에서 n 번째 표본의 칸. 바퀴 r 의 순서 = 섞은 순서, 단 첫 칸이 앞 바퀴의 끝 칸과 같으면 첫 둘을 맞바꿈.
        /// K ≥ 3 이면 맞바꿈이 끝 칸(K−1 자리)을 건드리지 않아 앞 바퀴의 끝 칸 = 앞 바퀴의 섞은 순서 끝 — 되풀이 없이 O(K).
        /// K = 2 면 바퀴 0 의 순서를 늘 씀(앞 끝과 다른 칸으로 시작하려면 같은 순서뿐). K = 1 은 칸 0.
        uint32_t spreadStratum(detail::SampleCore* core, uint64_t n) {
            const uint32_t k = core->strata;
            if (k == 1u) { return 0u; }
            const uint64_t round = k == 2u ? 0u : n / k;
            if (round != core->round) {
                rawOrder(core->rng.key(), round, k, core->order);
                if (round > 0) {
                    uint8_t previous[SampleOptions::STRATA_MAX];
                    rawOrder(core->rng.key(), round - 1u, k, previous);
                    if (core->order[0] == previous[k - 1u]) { const uint8_t t = core->order[0]; core->order[0] = core->order[1]; core->order[1] = t; }
                }
                core->round = round;
            }
            return core->order[n % k];
        }
    }

    namespace detail {
        void sampleInit(SampleCore* core, const Distribution* distribution, SampleMode mode, const Rng& rng, const SampleOptions& options, bool wantDiscrete) {
            core->distribution = nullptr;
            core->rng = rng;
            core->mode = SampleMode::INDEPENDENT;
            core->strata = 1u;
            core->round = UINT64_MAX;
            core->started = false;
            core->correlation = 0.0;
            core->innovation = 1.0;
            core->z = 0.0;
            if (!distribution) {
                YR_DEBUG_ALERT("SampleStream: 분포가 없음 — 값은 늘 0");
                return;
            }
            if (distribution->discrete() != wantDiscrete) {
                YR_DEBUG_ALERT("SampleStream: 분포 종류와 T 가 맞지 않음(연속은 float, 이산은 uint32_t) — 값은 늘 0", int(distribution->kind()), wantDiscrete);
                return;
            }
            if (mode != SampleMode::INDEPENDENT && mode != SampleMode::SPREAD && mode != SampleMode::SMOOTH) {
                YR_DEBUG_ALERT("SampleStream: 모르는 모드 — 값은 늘 0", int(mode));
                return;
            }
            if (mode == SampleMode::SPREAD && (options.strata < 1u || options.strata > SampleOptions::STRATA_MAX)) {
                YR_DEBUG_ALERT("SampleStream: SPREAD 칸 수가 1 ~ STRATA_MAX 밖 — 값은 늘 0", options.strata);
                return;
            }
            if (mode == SampleMode::SMOOTH && wantDiscrete) {
                YR_DEBUG_ALERT("SampleStream: SMOOTH 는 연속 분포만(spec-39 축 2) — 값은 늘 0");
                return;
            }
            if (mode == SampleMode::SMOOTH && !(options.correlation >= 0.0f && options.correlation < 1.0f)) {
                YR_DEBUG_ALERT("SampleStream: SMOOTH 상관이 [0, 1) 밖 — 값은 늘 0", options.correlation);
                return;
            }
            core->distribution = distribution;
            core->mode = mode;
            if (mode == SampleMode::SPREAD) { core->strata = uint8_t(options.strata); }
            if (mode == SampleMode::SMOOTH) {
                core->correlation = double(options.correlation);
                core->innovation = std::sqrt(1.0 - core->correlation * core->correlation);
            }
        }

        float sampleFloat(SampleCore* core) {
            if (!core->distribution) { return 0.0f; }   // 만들 때 알림
            if (core->mode == SampleMode::INDEPENDENT) { return core->distribution->quantile(core->rng.nextDouble01()); }
            if (core->mode == SampleMode::SPREAD) {
                const uint32_t s = spreadStratum(core, core->rng.position());
                return core->distribution->quantile((double(s) + core->rng.nextDouble01()) / double(core->strata));
            }
            if (core->mode == SampleMode::SMOOTH) {
                const double e = core->rng.nextDouble01();
                const double eps = normalQuantile(e > 0x1p-53 ? e : 0x1p-53);
                core->z = core->started ? core->correlation * core->z + core->innovation * eps : eps;
                core->started = true;
                const double u = 0.5 * std::erfc(-core->z * 0.70710678118654752440);   // Φ(z)
                return core->distribution->quantile(u);   // z 가 아주 크면 u = 1 — quantile 이 받음
            }
            return 0.0f;   // sampleInit 이 걸러 오지 않음
        }

        uint32_t sampleIndex(SampleCore* core) {
            if (!core->distribution) { return 0u; }   // 만들 때 알림
            if (core->mode == SampleMode::INDEPENDENT) { return core->distribution->pick(core->rng.nextU32()); }
            if (core->mode == SampleMode::SPREAD) {
                // 칸 s 안의 r = ⌊(s·2^32 + x) / K⌋ ∈ [s·2^32/K, (s+1)·2^32/K) — 정수만(플랫폼 동일)
                const uint32_t s = spreadStratum(core, core->rng.position());
                return core->distribution->pick(uint32_t(((uint64_t(s) << 32) | core->rng.nextU32()) / core->strata));
            }
            return 0u;   // sampleInit 이 걸러 오지 않음
        }
    }

} // namespace yr
