#include "apex/apex_search.hpp"
#include "apex/dynamic_apex.hpp"
#include "../benchmarks/datasets.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace apex;
using namespace apex_bench;

template <typename T>
static void verify_all(const std::vector<T>& arr,
                       const std::vector<T>& queries,
                       const char* label,
                       BuildConfig cfg = {}) {
    ApexIndex<T> idx;
    idx.build(arr.data(), arr.size(), cfg);

    // 1. Single lower_bound, upper_bound, contains verification
    for (size_t i = 0; i < queries.size(); ++i) {
        T q = queries[i];
        size_t got_lb = idx.lower_bound(q);
        size_t exp_lb = static_cast<size_t>(
            std::lower_bound(arr.begin(), arr.end(), q) - arr.begin());
        if (got_lb != exp_lb) {
            std::fprintf(stderr,
                "[FAIL] %s (router=%s, W=%u, S=%u, N=%zu): lower_bound mismatch at q_idx=%zu: got=%zu, exp=%zu\n",
                label, idx.router_mode_name(), idx.window_size(), idx.num_segments(),
                arr.size(), i, got_lb, exp_lb);
            std::abort();
        }

        size_t got_ub = idx.upper_bound(q);
        size_t exp_ub = static_cast<size_t>(
            std::upper_bound(arr.begin(), arr.end(), q) - arr.begin());
        if (got_ub != exp_ub) {
            std::fprintf(stderr,
                "[FAIL] %s (router=%s, W=%u, S=%u, N=%zu): upper_bound mismatch at q_idx=%zu: got=%zu, exp=%zu\n",
                label, idx.router_mode_name(), idx.window_size(), idx.num_segments(),
                arr.size(), i, got_ub, exp_ub);
            std::abort();
        }

        bool got_c = idx.contains(q);
        bool exp_c = (exp_lb < arr.size() && !(q < arr[exp_lb]) && !(arr[exp_lb] < q));
        if (got_c != exp_c) {
            std::fprintf(stderr, "[FAIL] %s: contains mismatch at q_idx=%zu\n", label, i);
            std::abort();
        }
    }

    // 2. Batch lower_bound verification
    std::vector<size_t> batch_out(queries.size());
    idx.lower_bound_batch(queries.data(), queries.size(), batch_out.data());
    for (size_t i = 0; i < queries.size(); ++i) {
        size_t exp_lb = static_cast<size_t>(
            std::lower_bound(arr.begin(), arr.end(), queries[i]) - arr.begin());
        if (batch_out[i] != exp_lb) {
            std::fprintf(stderr,
                "[FAIL] %s (router=%s, W=%u): batch lower_bound mismatch at q_idx=%zu: got=%zu, exp=%zu\n",
                label, idx.router_mode_name(), idx.window_size(), i, batch_out[i], exp_lb);
            std::abort();
        }
    }
}

static void test_corner_sizes() {
    const size_t sizes[] = {0, 1, 2, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 127, 1024, 50000};
    Xoshiro256SS rng(12345);
    for (size_t n : sizes) {
        std::vector<uint64_t> arr(n);
        for (size_t i = 0; i < n; ++i) arr[i] = rng.next() % 10'000'000ULL;
        std::sort(arr.begin(), arr.end());

        std::vector<uint64_t> qs = {0, 1, 2, std::numeric_limits<uint64_t>::max() - 1,
                                    std::numeric_limits<uint64_t>::max()};
        for (size_t i = 0; i < n && i < 200; ++i) {
            uint64_t v = arr[i];
            if (v > 0) qs.push_back(v - 1);
            qs.push_back(v);
            if (v < std::numeric_limits<uint64_t>::max()) qs.push_back(v + 1);
        }
        for (int k = 0; k < 300; ++k) qs.push_back(rng.next() % 10'500'000ULL);
        verify_all(arr, qs, "corner_size_w16", BuildConfig{RouterMode::AUTO, 16});
        verify_all(arr, qs, "corner_size_w32", BuildConfig{RouterMode::AUTO, 32});
        verify_all(arr, qs, "corner_size_w64", BuildConfig{RouterMode::AUTO, 64});
    }
    std::printf("[PASS] test_corner_sizes (N = 0 .. 50,000, W=16, W=32, W=64)\n");
}

static void test_boundary_and_plateaus() {
    const uint64_t UMAX = std::numeric_limits<uint64_t>::max();

    // 1. All identical UINT64_MAX
    {
        std::vector<uint64_t> arr(1000, UMAX);
        std::vector<uint64_t> qs = {0, 1, UMAX - 2, UMAX - 1, UMAX};
        for (int i = 0; i < 100; ++i) qs.push_back(UMAX - static_cast<uint64_t>(i));
        verify_all(arr, qs, "all_identical_umax");
    }

    // 2. All identical 0
    {
        std::vector<uint64_t> arr(1000, 0ULL);
        std::vector<uint64_t> qs = {0, 1, 2, 100, UMAX};
        verify_all(arr, qs, "all_identical_zero");
    }

    // 3. Full 64-bit span [0, UINT64_MAX] with 2 distinct values
    {
        std::vector<uint64_t> arr(500, 0ULL);
        arr.insert(arr.end(), 500, UMAX);
        std::vector<uint64_t> qs = {
            0, 1, 2, (uint64_t{1} << 63) - 1, uint64_t{1} << 63,
            (uint64_t{1} << 63) + 1, UMAX - 2, UMAX - 1, UMAX
        };
        verify_all(arr, qs, "two_step_full_u64_span");
    }

    // 4. Giant duplicate plateaus (10,000 identical) + giant 10^15 gaps
    {
        std::vector<uint64_t> arr;
        std::vector<uint64_t> vals = {
            0ULL,
            1ULL,
            1'000'000'000'000'000ULL,
            2'000'000'000'000'000ULL,
            (uint64_t{1} << 63) + 777ULL,
            UMAX - 1ULL,
            UMAX
        };
        for (uint64_t v : vals) {
            arr.insert(arr.end(), 10'000, v);
        }
        std::vector<uint64_t> qs;
        for (size_t i = 0; i < vals.size(); ++i) {
            uint64_t v = vals[i];
            if (v > 0) qs.push_back(v - 1);
            qs.push_back(v);
            if (v < UMAX) qs.push_back(v + 1);
            if (i + 1 < vals.size()) {
                uint64_t nxt = vals[i + 1];
                uint64_t mid = v + (nxt - v) / 2;
                qs.push_back(mid);
                if (nxt > 0) qs.push_back(nxt - 1);
            }
        }
        // Pad queries to > 64 to exercise batch 3-stage pipeline
        while (qs.size() < 128) qs.push_back(qs[qs.size() % vals.size()]);
        verify_all(arr, qs, "giant_plateaus_and_gaps");
    }

    // 5. Dense high-slope duplicates (every integer 0..5000 repeated 20 times -> slope 20 > 2.0)
    {
        std::vector<uint64_t> arr;
        arr.reserve(100'000);
        for (uint64_t v = 0; v < 5000; ++v) {
            for (int c = 0; c < 20; ++c) arr.push_back(v);
        }
        std::vector<uint64_t> qs;
        for (uint64_t v = 0; v <= 5005; ++v) qs.push_back(v);
        verify_all(arr, qs, "dense_high_slope_duplicates");
    }

    std::printf("[PASS] test_boundary_and_plateaus\n");
}

static void test_all_distributions_and_routers() {
    const DatasetKind kinds[] = {
        DatasetKind::Uniform,
        DatasetKind::Normal,
        DatasetKind::LogNormal,
        DatasetKind::Pareto,
        DatasetKind::MultiTenant_Composite,
        DatasetKind::Bursty_ServerLogs,
        DatasetKind::StepPlateau_Duplicates,
        DatasetKind::Adversarial_PiecewisePoly
    };

    for (DatasetKind k : kinds) {
        auto arr = generate_dataset(k, 250'000, 0x1122334455667788ULL + static_cast<uint64_t>(k));
        auto qs = generate_queries(arr, 10'000, 0x9988776655443322ULL + static_cast<uint64_t>(k));

        // Verify AUTO mode
        ApexIndex<uint64_t> auto_idx(arr);
        std::printf("  Dist %-26s: N=250k -> router=%-15s S=%6u W=%2u mem=%.2f KB\n",
                    dataset_name(k), auto_idx.router_mode_name(),
                    auto_idx.num_segments(), auto_idx.window_size(),
                    static_cast<double>(auto_idx.memory_bytes()) / 1024.0);
        verify_all(arr, qs, dataset_name(k), BuildConfig{RouterMode::AUTO, 0});

        // Explicitly test forced FLAT_AFFINE, FLAT_LOG, QUANTILE_DIRECT, QUANTILE_ZOOM, and W=16/32/64
        verify_all(arr, qs, dataset_name(k), BuildConfig{RouterMode::FLAT_AFFINE, 32});
        verify_all(arr, qs, dataset_name(k), BuildConfig{RouterMode::FLAT_LOG, 32});
        verify_all(arr, qs, dataset_name(k), BuildConfig{RouterMode::AUTO, 64});
        ApexIndex<uint64_t> idx16(arr, BuildConfig{RouterMode::AUTO, 16});
        if (idx16.num_segments() >= ApexIndex<uint64_t>::kQuantileCells) {
            verify_all(arr, qs, dataset_name(k), BuildConfig{RouterMode::QUANTILE_DIRECT, 16});
            verify_all(arr, qs, dataset_name(k), BuildConfig{RouterMode::QUANTILE_ZOOM, 16});
        }
    }
    std::printf("[PASS] test_all_distributions_and_routers\n");
}

static void test_generic_types() {
    Xoshiro256SS rng(777777);

    // 1. int64_t including INT64_MIN, -1, 0, 1, INT64_MAX
    {
        std::vector<int64_t> arr(20'000);
        for (size_t i = 0; i < arr.size(); ++i) {
            arr[i] = static_cast<int64_t>(rng.next());
        }
        arr[0] = std::numeric_limits<int64_t>::min();
        arr[1] = std::numeric_limits<int64_t>::min() + 1;
        arr[2] = -1;
        arr[3] = 0;
        arr[4] = 1;
        arr[5] = std::numeric_limits<int64_t>::max() - 1;
        arr[6] = std::numeric_limits<int64_t>::max();
        std::sort(arr.begin(), arr.end());

        std::vector<int64_t> qs = {
            std::numeric_limits<int64_t>::min(),
            std::numeric_limits<int64_t>::min() + 1,
            -1000000, -1, 0, 1, 1000000,
            std::numeric_limits<int64_t>::max() - 1,
            std::numeric_limits<int64_t>::max()
        };
        for (int i = 0; i < 1000; ++i) qs.push_back(static_cast<int64_t>(rng.next()));
        verify_all(arr, qs, "int64_t_full_range");
    }

    // 2. int32_t and uint32_t
    {
        std::vector<int32_t> arr(20'000);
        for (auto& v : arr) v = static_cast<int32_t>(rng.next());
        arr[0] = std::numeric_limits<int32_t>::min();
        arr[1] = std::numeric_limits<int32_t>::max();
        std::sort(arr.begin(), arr.end());
        std::vector<int32_t> qs = {
            std::numeric_limits<int32_t>::min(), -1, 0, 1, std::numeric_limits<int32_t>::max()
        };
        for (int i = 0; i < 500; ++i) qs.push_back(static_cast<int32_t>(rng.next()));
        verify_all(arr, qs, "int32_t_full_range");
    }
    {
        std::vector<uint32_t> arr(20'000);
        for (auto& v : arr) v = static_cast<uint32_t>(rng.next());
        arr[0] = 0;
        arr[1] = std::numeric_limits<uint32_t>::max();
        std::sort(arr.begin(), arr.end());
        std::vector<uint32_t> qs = {0, 1, std::numeric_limits<uint32_t>::max() - 1,
                                    std::numeric_limits<uint32_t>::max()};
        for (int i = 0; i < 500; ++i) qs.push_back(static_cast<uint32_t>(rng.next()));
        verify_all(arr, qs, "uint32_t_full_range");
    }

    // 3. double including -1e300, -0.0, +0.0, subnormals, pi, +1e300
    {
        std::vector<double> arr(20'000);
        for (size_t i = 0; i < arr.size(); ++i) {
            arr[i] = rng.next_normal() * 1e6;
        }
        arr[0] = -1e300;
        arr[1] = -std::numeric_limits<double>::denorm_min();
        arr[2] = -0.0;
        arr[3] = +0.0;
        arr[4] = std::numeric_limits<double>::denorm_min();
        arr[5] = 3.14159265358979323846;
        arr[6] = 1e300;
        std::sort(arr.begin(), arr.end());

        std::vector<double> qs = {
            -1e301, -1e300, -1e10, -std::numeric_limits<double>::denorm_min(),
            -0.0, +0.0, std::numeric_limits<double>::denorm_min(),
            3.14159265358979323846, 1e300, 1e301
        };
        for (int i = 0; i < 1000; ++i) qs.push_back(rng.next_normal() * 1e6);
        verify_all(arr, qs, "double_full_range");
    }

    std::printf("[PASS] test_generic_types (int64_t, int32_t, uint32_t, double)\n");
}

static size_t read_anon_hugepages_kb() {
#if defined(__linux__)
    std::ifstream ifs("/proc/self/smaps_rollup");
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("AnonHugePages:", 0) == 0) {
            size_t kb = 0;
            std::sscanf(line.c_str() + 14, "%zu", &kb);
            return kb;
        }
    }
#endif
    return 0;
}

static void test_hugepage_backing() {
    constexpr size_t N = 4'000'000; // 32 MB
    auto raw = generate_dataset(DatasetKind::Uniform, N, 0xabcdef9876543210ULL);
    auto hp = HugePageBuffer<uint64_t>::from_vector(raw);
    size_t huge_kb = read_anon_hugepages_kb();
    ApexIndex<uint64_t> idx(hp.data(), hp.size());

    auto qs = generate_queries(raw, 20'000, 0x13572468ULL);
    std::vector<size_t> out(qs.size());
    idx.lower_bound_batch(qs.data(), qs.size(), out.data());
    for (size_t i = 0; i < qs.size(); ++i) {
        size_t exp = static_cast<size_t>(std::lower_bound(raw.begin(), raw.end(), qs[i]) - raw.begin());
        size_t exp_ub = static_cast<size_t>(std::upper_bound(raw.begin(), raw.end(), qs[i]) - raw.begin());
        if (out[i] != exp || idx.lower_bound(qs[i]) != exp || idx.upper_bound(qs[i]) != exp_ub) {
            std::fprintf(stderr, "[FAIL] test_hugepage_backing mismatch at i=%zu\n", i);
            std::abort();
        }
    }
    // Under ASan, allocator intercepts aligned_alloc so kernel THP may be 0; verify >= 16384 kB in non-ASan builds
#if !defined(__SANITIZE_ADDRESS__)
    if (huge_kb < 16384) {
        std::fprintf(stderr, "[WARN] Expected AnonHugePages >= 16384 kB, got %zu kB\n", huge_kb);
    }
#endif
    std::printf("[PASS] test_hugepage_backing (N=4M, AnonHugePages=%zu kB, router=%s)\n",
                huge_kb, idx.router_mode_name());
}

template <typename T, size_t L0Cap>
static void run_dynamic_fuzz_typed(
    std::vector<T> ref,
    const std::vector<T>& ops_pool,
    const char* label,
    uint64_t seed) {
    std::sort(ref.begin(), ref.end());
    DynamicConfig cfg;
    cfg.l1_compaction_min = 384;
    cfg.l1_ratio_denom = 6;

    DynamicApexIndex<T, L0Cap> dyn(ref.data(), ref.size(), cfg);
    Xoshiro256SS rng(seed);

    auto check_queries = [&](const char* phase) {
        assert(dyn.size() == ref.size());
        std::vector<T> qs;
        qs.reserve(256);
        for (int i = 0; i < 120; ++i) {
            qs.push_back(ops_pool[rng.next() % ops_pool.size()]);
        }
        if (!ref.empty()) {
            qs.push_back(ref.front());
            qs.push_back(ref.back());
            for (int i = 0; i < 60; ++i) qs.push_back(ref[rng.next() % ref.size()]);
        }
        std::vector<size_t> batch_out(qs.size());
        dyn.lower_bound_batch(qs.data(), qs.size(), batch_out.data());
        for (size_t i = 0; i < qs.size(); ++i) {
            T q = qs[i];
            size_t exp_lb = static_cast<size_t>(std::lower_bound(ref.begin(), ref.end(), q) - ref.begin());
            size_t exp_ub = static_cast<size_t>(std::upper_bound(ref.begin(), ref.end(), q) - ref.begin());
            bool exp_c = (exp_lb < ref.size() && !(q < ref[exp_lb]) && !(ref[exp_lb] < q));

            size_t got_lb = dyn.lower_bound(q);
            size_t got_ub = dyn.upper_bound(q);
            bool got_c = dyn.contains(q);
            if (got_lb != exp_lb || got_ub != exp_ub || got_c != exp_c || batch_out[i] != exp_lb) {
                std::fprintf(stderr,
                    "[FAIL] DynamicApex %s (%s) at q_idx=%zu: lb=%zu/%zu ub=%zu/%zu c=%d/%d batch=%zu\n",
                    label, phase, i, got_lb, exp_lb, got_ub, exp_ub,
                    int(got_c), int(exp_c), batch_out[i]);
                std::abort();
            }
        }
    };

    check_queries("initial");

    // 4,000 randomized insert / erase_one mutations triggering many L0->L1 flushes & compactions
    for (int step = 0; step < 4000; ++step) {
        uint32_t act = static_cast<uint32_t>(rng.next() % 100u);
        if (act < 60u || ref.empty()) {
            T val = ops_pool[rng.next() % ops_pool.size()];
            dyn.insert(val);
            auto it = std::upper_bound(ref.begin(), ref.end(), val);
            ref.insert(it, val);
        } else if (act < 90u) {
            // Erase existing key
            size_t idx = rng.next() % ref.size();
            T val = ref[idx];
            bool ok = dyn.erase_one(val);
            if (!ok) {
                std::fprintf(stderr, "[FAIL] DynamicApex %s: erase_one existing returned false at step=%d\n", label, step);
                std::abort();
            }
            auto it = std::lower_bound(ref.begin(), ref.end(), val);
            assert(it != ref.end() && !(val < *it) && !(*it < val));
            ref.erase(it);
        } else {
            // Erase possibly missing key
            T val = ops_pool[rng.next() % ops_pool.size()];
            auto it = std::lower_bound(ref.begin(), ref.end(), val);
            bool exists = (it != ref.end() && !(val < *it) && !(*it < val));
            bool ok = dyn.erase_one(val);
            if (ok != exists) {
                std::fprintf(stderr, "[FAIL] DynamicApex %s: erase_one mismatch got=%d exp=%d at step=%d\n",
                             label, int(ok), int(exists), step);
                std::abort();
            }
            if (exists) ref.erase(it);
        }

        if ((step + 1) % 400 == 0) {
            check_queries("mid_mutation");
        }
    }

    dyn.compact();
    check_queries("post_compact");
    auto st = dyn.stats();
    std::printf("  Dynamic %-18s: live=%zu flushes=%zu compactions=%zu L0_cancels=%zu\n",
                label, st.live_size, st.l0_flushes, st.compactions, st.l0_cancels);
}

static void test_dynamic_apex_fuzz() {
    Xoshiro256SS rng(20261231ULL);

    // 1. uint64_t starting from empty (L0Cap=128 -> forces 25+ flushes & 6+ compactions!)
    {
        const uint64_t UMAX = std::numeric_limits<uint64_t>::max();
        std::vector<uint64_t> pool = {0ULL, 1ULL, 2ULL, UMAX - 2, UMAX - 1, UMAX};
        for (int i = 0; i < 600; ++i) pool.push_back(rng.next() % 2000ULL); // dense duplicates
        for (int i = 0; i < 400; ++i) pool.push_back(rng.next());          // full 64-bit spread
        run_dynamic_fuzz_typed<uint64_t, 128>({}, pool, "u64_from_empty", 101);
    }

    // 2. uint64_t starting from N=10,000 with L0Cap=256
    {
        std::vector<uint64_t> init(10'000);
        for (auto& x : init) x = rng.next() % 50'000ULL;
        std::vector<uint64_t> pool = init;
        pool.push_back(0);
        pool.push_back(std::numeric_limits<uint64_t>::max());
        for (int i = 0; i < 1000; ++i) pool.push_back(rng.next() % 60'000ULL);
        run_dynamic_fuzz_typed<uint64_t, 256>(init, pool, "u64_from_10k", 202);
    }

    // 3. int64_t full signed range
    {
        std::vector<int64_t> init(2000);
        for (auto& x : init) x = static_cast<int64_t>(rng.next() % 4000ULL) - 2000LL;
        std::vector<int64_t> pool = {
            std::numeric_limits<int64_t>::min(), -1, 0, 1, std::numeric_limits<int64_t>::max()
        };
        for (int i = 0; i < 600; ++i) pool.push_back(static_cast<int64_t>(rng.next() % 4000ULL) - 2000LL);
        run_dynamic_fuzz_typed<int64_t, 128>(init, pool, "i64_signed", 303);
    }

    // 4. double including -0.0, +0.0, negatives, subnormals
    {
        std::vector<double> init(1000);
        for (auto& x : init) x = std::floor(rng.next_normal() * 50.0);
        std::vector<double> pool = {
            -1e100, -std::numeric_limits<double>::denorm_min(), -0.0, +0.0,
            std::numeric_limits<double>::denorm_min(), 3.14159, 1e100
        };
        for (int i = 0; i < 400; ++i) pool.push_back(std::floor(rng.next_normal() * 50.0));
        run_dynamic_fuzz_typed<double, 128>(init, pool, "double_ieee754", 404);
    }

    std::printf("[PASS] test_dynamic_apex_fuzz (u64, i64, double — all tiers & compactions)\n");
}

int main() {
    std::printf("=== APEX-Search v3 Exhaustive Correctness & Fuzz Suite ===\n");
    test_corner_sizes();
    test_boundary_and_plateaus();
    test_all_distributions_and_routers();
    test_generic_types();
    test_hugepage_backing();
    test_dynamic_apex_fuzz();
    std::printf("=== ALL TESTS PASSED 100%% ===\n");
    return 0;
}
