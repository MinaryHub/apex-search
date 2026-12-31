#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace apex_bench {

// Fast, deterministic SplitMix64 & Xoshiro256** PRNG
struct SplitMix64 {
    uint64_t state;
    explicit SplitMix64(uint64_t seed) noexcept : state(seed) {}
    inline uint64_t next() noexcept {
        uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    inline double next_uniform01() noexcept {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }
};

struct Xoshiro256SS {
    uint64_t s[4];
    explicit Xoshiro256SS(uint64_t seed) noexcept {
        SplitMix64 sm(seed);
        for (int i = 0; i < 4; ++i) s[i] = sm.next();
    }
    static inline uint64_t rotl(uint64_t x, int k) noexcept {
        return (x << k) | (x >> (64 - k));
    }
    inline uint64_t next() noexcept {
        const uint64_t result = rotl(s[1] * 5ULL, 7) * 9ULL;
        const uint64_t t = s[1] << 17;
        s[2] ^= s[0];
        s[3] ^= s[1];
        s[1] ^= s[2];
        s[0] ^= s[3];
        s[2] ^= t;
        s[3] = rotl(s[3], 45);
        return result;
    }
    inline double next_uniform01() noexcept {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }
    inline double next_normal() noexcept {
        double u1 = std::max(1e-15, next_uniform01());
        double u2 = next_uniform01();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.28318530717958647692 * u2);
    }
};

// Fast 4-way parallel sort for large arrays
inline void parallel_sort_u64(std::vector<uint64_t>& data) {
    const size_t n = data.size();
    if (n < 500'000) {
        std::sort(data.begin(), data.end());
        return;
    }
    constexpr size_t kThreads = 4;
    size_t chunk = (n + kThreads - 1) / kThreads;
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (size_t t = 0; t < kThreads; ++t) {
        size_t lo = t * chunk;
        size_t hi = std::min(n, lo + chunk);
        if (lo < hi) {
            workers.emplace_back([&, lo, hi]() {
                std::sort(data.begin() + lo, data.begin() + hi);
            });
        }
    }
    for (auto& w : workers) w.join();

    // Two-stage parallel inplace merge -> final merge
    size_t m1 = std::min(n, chunk);
    size_t m2 = std::min(n, 2 * chunk);
    size_t m3 = std::min(n, 3 * chunk);
    std::thread t_left([&]() {
        if (m1 < m2) std::inplace_merge(data.begin(), data.begin() + m1, data.begin() + m2);
    });
    std::thread t_right([&]() {
        if (m2 < m3 && m3 < n) {
            std::inplace_merge(data.begin() + m2, data.begin() + m3, data.end());
        }
    });
    t_left.join();
    t_right.join();
    if (m2 < n) {
        std::inplace_merge(data.begin(), data.begin() + m2, data.end());
    }
}

enum class DatasetKind {
    Uniform = 0,
    Normal,
    LogNormal,
    Pareto,
    MultiTenant_Composite,
    Bursty_ServerLogs,
    StepPlateau_Duplicates,
    Adversarial_PiecewisePoly
};

inline const char* dataset_name(DatasetKind k) {
    switch (k) {
        case DatasetKind::Uniform:                   return "Uniform";
        case DatasetKind::Normal:                    return "Normal";
        case DatasetKind::LogNormal:                 return "LogNormal";
        case DatasetKind::Pareto:                    return "Pareto";
        case DatasetKind::MultiTenant_Composite:     return "MultiTenant_Composite";
        case DatasetKind::Bursty_ServerLogs:         return "Bursty_ServerLogs";
        case DatasetKind::StepPlateau_Duplicates:    return "StepPlateau_Duplicates";
        case DatasetKind::Adversarial_PiecewisePoly: return "Adversarial_PiecewisePoly";
    }
    return "Unknown";
}

inline std::vector<uint64_t> generate_dataset(DatasetKind kind, size_t n, uint64_t seed = 0x517cc1b727220a95ULL) {
    std::vector<uint64_t> a(n);
    if (n == 0) return a;

    constexpr size_t kThreads = 4;
    auto parallel_fill = [&](auto&& fn) {
        if (n < 200'000) {
            fn(0, n, seed);
            return;
        }
        size_t chunk = (n + kThreads - 1) / kThreads;
        std::vector<std::thread> workers;
        for (size_t t = 0; t < kThreads; ++t) {
            size_t lo = t * chunk;
            size_t hi = std::min(n, lo + chunk);
            if (lo < hi) {
                workers.emplace_back([&, lo, hi, t]() {
                    fn(lo, hi, seed ^ (0x9e3779b97f4a7c15ULL * (t + 1)));
                });
            }
        }
        for (auto& w : workers) w.join();
    };

    switch (kind) {
        case DatasetKind::Uniform: {
            constexpr uint64_t mask = (uint64_t{1} << 62) - 1ULL;
            parallel_fill([&](size_t lo, size_t hi, uint64_t s) {
                Xoshiro256SS rng(s);
                for (size_t i = lo; i < hi; ++i) a[i] = rng.next() & mask;
            });
            parallel_sort_u64(a);
            break;
        }

        case DatasetKind::Normal: {
            const double mean = static_cast<double>(uint64_t{1} << 59);
            const double stddev = static_cast<double>(uint64_t{1} << 55);
            const double hi_cap = static_cast<double>((uint64_t{1} << 60) - 1ULL);
            parallel_fill([&](size_t lo, size_t hi, uint64_t s) {
                Xoshiro256SS rng(s);
                for (size_t i = lo; i < hi; ++i) {
                    double v = mean + stddev * rng.next_normal();
                    if (v < 0.0) v = 0.0;
                    if (v > hi_cap) v = hi_cap;
                    a[i] = static_cast<uint64_t>(v);
                }
            });
            parallel_sort_u64(a);
            break;
        }

        case DatasetKind::LogNormal: {
            // exp(Normal(0, 2.2^2)) scaled across [1, 2^61) -> heavy multi-scale skew
            const double scale = static_cast<double>(uint64_t{1} << 34);
            const double max_v = static_cast<double>((uint64_t{1} << 61) - 1ULL);
            parallel_fill([&](size_t lo, size_t hi, uint64_t s) {
                Xoshiro256SS rng(s);
                for (size_t i = lo; i < hi; ++i) {
                    double z = rng.next_normal() * 2.2;
                    // Clamp exponent so exp(z)*scale fits comfortably in [1, 2^61)
                    if (z > 18.5) z = 18.5;
                    if (z < -18.5) z = -18.5;
                    double v = std::exp(z) * scale;
                    if (v < 1.0) v = 1.0;
                    if (v > max_v) v = max_v;
                    a[i] = static_cast<uint64_t>(v);
                }
            });
            parallel_sort_u64(a);
            break;
        }

        case DatasetKind::Pareto: {
            // Power-law u^(-1/1.15) spanning [1, 2^62) — extreme 60-octave tail
            const double inv_alpha = 1.0 / 1.15;
            const double max_v = static_cast<double>((uint64_t{1} << 62) - 1ULL);
            parallel_fill([&](size_t lo, size_t hi, uint64_t s) {
                Xoshiro256SS rng(s);
                for (size_t i = lo; i < hi; ++i) {
                    double u = std::max(1e-18, rng.next_uniform01());
                    double v = std::pow(u, -inv_alpha) * 1024.0;
                    if (v < 1.0) v = 1.0;
                    if (v > max_v) v = max_v;
                    a[i] = static_cast<uint64_t>(v);
                }
            });
            parallel_sort_u64(a);
            break;
        }

        case DatasetKind::MultiTenant_Composite: {
            // 64 random 22-bit tenant prefixes << 40 ORed with local bursty 28-bit timestamps
            // Leaves 12 dead zero bits in bits [28..39] — destroys linear & log global radixes!
            Xoshiro256SS trng(seed ^ 0xabcdef1234567890ULL);
            uint64_t tenants[64];
            for (int t = 0; t < 64; ++t) {
                tenants[t] = (trng.next() & ((uint64_t{1} << 22) - 1ULL)) << 40;
            }
            std::sort(tenants, tenants + 64);
            // Ensure distinct tenant prefixes
            for (int t = 1; t < 64; ++t) {
                if (tenants[t] <= tenants[t - 1]) {
                    tenants[t] = tenants[t - 1] + (uint64_t{1} << 40);
                }
            }
            constexpr uint64_t ts_mask = (uint64_t{1} << 28) - 1ULL;
            parallel_fill([&](size_t lo, size_t hi, uint64_t s) {
                Xoshiro256SS rng(s);
                for (size_t i = lo; i < hi; ++i) {
                    uint64_t r = rng.next();
                    uint64_t tenant = tenants[r & 63u];
                    // Non-uniform bursty local timestamp in 28 bits (multi-modal clusters)
                    uint64_t cluster = ((r >> 6) & 7u) * (uint64_t{1} << 25);
                    double g = rng.next_normal() * 1'500'000.0;
                    int64_t ts = static_cast<int64_t>(cluster) + static_cast<int64_t>(g);
                    if (ts < 0) ts = 0;
                    uint64_t local_ts = static_cast<uint64_t>(ts) & ts_mask;
                    a[i] = tenant | local_ts;
                }
            });
            parallel_sort_u64(a);
            break;
        }

        case DatasetKind::Bursty_ServerLogs: {
            // Sequential non-stationary event stream: sinusoidal waves + micro-bursts + outage gaps
            Xoshiro256SS rng(seed);
            uint64_t cur = 1'700'000'000'000'000ULL; // epoch microseconds
            for (size_t i = 0; i < n; ++i) {
                double phase = static_cast<double>(i) * (62.83185307 / static_cast<double>(n));
                double wave = std::max(0.1, 1.0 + 0.85 * std::sin(phase) + 0.5 * std::cos(phase * 7.3));
                uint64_t r = rng.next();
                uint64_t delta;
                if ((r & 0xFFFFu) == 0) {
                    // Maintenance outage gap
                    delta = 5'000'000ULL + (r >> 40);
                } else if ((r & 31u) < 6u) {
                    // Micro-burst (tight spacing)
                    delta = (r >> 60) & 3ULL;
                } else {
                    delta = static_cast<uint64_t>(wave * static_cast<double>((r >> 48) & 1023u));
                }
                cur += delta;
                a[i] = cur;
            }
            break;
        }

        case DatasetKind::StepPlateau_Duplicates: {
            // Heavy duplicate runs (1 to 32,768 Zipf-like) separated by variable gaps
            Xoshiro256SS rng(seed);
            uint64_t cur = 100'000ULL;
            size_t i = 0;
            while (i < n) {
                double u = std::max(1e-9, rng.next_uniform01());
                size_t run_len = static_cast<size_t>(std::pow(u, -0.85));
                if (run_len < 1) run_len = 1;
                if (run_len > 32'768) run_len = 32'768;
                size_t end = std::min(n, i + run_len);
                for (; i < end; ++i) a[i] = cur;
                uint64_t gap_exp = rng.next() & 31u; // variable gap from ~1 to 2^31
                uint64_t gap = 1ULL + (rng.next() & ((uint64_t{1} << (gap_exp % 28 + 1)) - 1ULL));
                cur += gap;
            }
            break;
        }

        case DatasetKind::Adversarial_PiecewisePoly: {
            // Concatenated cubic, quadratic, exponential, and prime-gap-like regimes
            Xoshiro256SS rng(seed);
            size_t q1 = n / 4;
            size_t q2 = n / 2;
            size_t q3 = (3 * n) / 4;
            uint64_t base = 10'000ULL;

            // Regime 1: Cubic growth + jitter
            for (size_t i = 0; i < q1; ++i) {
                double t = static_cast<double>(i) / static_cast<double>(std::max<size_t>(1, q1));
                uint64_t v = base + static_cast<uint64_t>(t * t * t * 1e14) + (rng.next() & 0xFFFFu);
                a[i] = v;
            }
            std::sort(a.begin(), a.begin() + q1);
            base = (q1 > 0 ? a[q1 - 1] : base) + 1'000'000'000ULL;

            // Regime 2: Piecewise quadratic teeth
            for (size_t i = q1; i < q2; ++i) {
                double t = static_cast<double>(i - q1) / static_cast<double>(std::max<size_t>(1, q2 - q1));
                uint64_t v = base + static_cast<uint64_t>(t * t * 5e14) + (rng.next() & 0xFFFFFu);
                a[i] = v;
            }
            std::sort(a.begin() + q1, a.begin() + q2);
            base = (q2 > q1 ? a[q2 - 1] : base) + 1'000'000'000ULL;

            // Regime 3: Exponential growth
            for (size_t i = q2; i < q3; ++i) {
                double t = static_cast<double>(i - q2) / static_cast<double>(std::max<size_t>(1, q3 - q2));
                uint64_t v = base + static_cast<uint64_t>(std::exp(t * 26.0) * 1e4);
                a[i] = v;
            }
            std::sort(a.begin() + q2, a.begin() + q3);
            base = (q3 > q2 ? a[q3 - 1] : base) + 1'000'000'000ULL;

            // Regime 4: Irregular chaotic prime-like gaps
            uint64_t cur = base;
            for (size_t i = q3; i < n; ++i) {
                uint64_t r = rng.next();
                uint64_t step = 2ULL + ((r % 97ULL) * (r % 131ULL));
                if ((r & 1023u) == 0) step *= 100'000ULL;
                cur += step;
                a[i] = cur;
            }
            break;
        }
    }
    return a;
}

// Generate realistic mixed query workload:
// 50% existing keys at uniform random ranks + 48% unseen gap/perturbed keys + 2% boundary/OOB probes
inline std::vector<uint64_t> generate_queries(
    const std::vector<uint64_t>& data, size_t num_queries, uint64_t seed = 0xfeedfacecafebeefULL) {
    std::vector<uint64_t> q(num_queries);
    const size_t n = data.size();
    if (n == 0 || num_queries == 0) return q;

    Xoshiro256SS rng(seed);
    const uint64_t min_k = data.front();
    const uint64_t max_k = data.back();

    for (size_t i = 0; i < num_queries; ++i) {
        uint64_t r = rng.next();
        uint32_t kind = static_cast<uint32_t>(r % 100u);
        size_t idx = static_cast<size_t>((rng.next()) % n);
        if (kind < 50u) {
            // Existing key
            q[i] = data[idx];
        } else if (kind < 98u) {
            // Unseen gap or perturbed key between data[idx] and data[idx+1]
            uint64_t lo = data[idx];
            uint64_t hi = (idx + 1 < n) ? data[idx + 1] : max_k;
            if (hi > lo + 1) {
                uint64_t span = hi - lo;
                q[i] = lo + 1 + (rng.next() % (span - 1));
            } else {
                q[i] = (lo > 0) ? (lo - 1) : 0;
            }
        } else if (kind == 98u) {
            q[i] = (min_k > 0) ? (min_k - 1) : 0;
        } else {
            q[i] = (max_k < std::numeric_limits<uint64_t>::max()) ? (max_k + 1) : max_k;
        }
    }
    return q;
}

} // namespace apex_bench
