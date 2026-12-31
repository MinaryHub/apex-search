// APEX-Search v1.0.0 — Example 01: Quickstart Static Search (u64, i64, double)
// Compile: g++ -std=c++20 -O3 -march=native -Iinclude examples/01_quickstart_static.cpp -o 01_quickstart_static

#include "apex/apex_search.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static void require(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        std::abort();
    }
}

int main() {
    std::printf("=== APEX-Search v%s — Example 01: Static Multi-Type Quickstart ===\n\n",
                apex::kVersion);

    // ------------------------------------------------------------------------
    // 1. uint64_t: 1,000,000 sorted timestamps with duplicates
    // ------------------------------------------------------------------------
    constexpr size_t N = 1'000'000;
    std::vector<uint64_t> timestamps(N);
    uint64_t cur = 1'700'000'000'000ULL;
    for (size_t i = 0; i < N; ++i) {
        // Occasional plateaus (duplicate timestamps) + varying increments
        cur += (i % 7 == 0) ? 0ULL : (13ULL + (i * 17ULL) % 97ULL);
        timestamps[i] = cur;
    }

    apex::ApexIndex<uint64_t> ts_idx(timestamps);
    std::printf("[uint64_t] N=%zu | router=%s | segments=%u | window=%u | aux=%.2f KB (%.3f%%)\n",
                ts_idx.size(),
                ts_idx.router_mode_name(),
                ts_idx.num_segments(),
                ts_idx.window_size(),
                static_cast<double>(ts_idx.memory_bytes()) / 1024.0,
                100.0 * static_cast<double>(ts_idx.memory_bytes()) /
                    static_cast<double>(N * sizeof(uint64_t)));

    // Single queries: lower_bound, upper_bound, contains
    const uint64_t probe = timestamps[654'321];
    const size_t lb = ts_idx.lower_bound(probe);
    const size_t ub = ts_idx.upper_bound(probe);
    const size_t std_lb = static_cast<size_t>(
        std::lower_bound(timestamps.begin(), timestamps.end(), probe) - timestamps.begin());
    const size_t std_ub = static_cast<size_t>(
        std::upper_bound(timestamps.begin(), timestamps.end(), probe) - timestamps.begin());
    require(lb == std_lb && ub == std_ub, "uint64_t lower/upper_bound mismatch");
    require(ts_idx.contains(probe), "uint64_t contains(existing) mismatch");
    require(!ts_idx.contains(0ULL), "uint64_t contains(missing) mismatch");

    // Introspection trace
    const auto tr = ts_idx.trace_lower_bound(probe);
    std::printf("  trace_lower_bound(%llu) -> seg #%u (bracket [%u..%u]), L=%zu + avx_off=%u = idx %zu (%u hops)\n",
                static_cast<unsigned long long>(probe),
                tr.winning_seg, tr.s_lo, tr.s_hi, tr.predicted_L, tr.avx512_offset,
                tr.exact_index, tr.memory_hops);
    require(tr.exact_index == lb, "trace_lower_bound mismatch");

    // Batch MLP query pipeline
    constexpr size_t Q = 10'000;
    std::vector<uint64_t> queries(Q);
    std::vector<size_t> out(Q);
    for (size_t i = 0; i < Q; ++i) {
        queries[i] = timestamps[(i * 97ULL) % N] + (i & 1ULL);
    }
    ts_idx.lower_bound_batch(queries.data(), Q, out.data());
    for (size_t i = 0; i < Q; ++i) {
        size_t ref = static_cast<size_t>(
            std::lower_bound(timestamps.begin(), timestamps.end(), queries[i]) - timestamps.begin());
        require(out[i] == ref, "batch lower_bound parity mismatch");
    }
    std::printf("  lower_bound_batch(%zu queries): 100%% exact parity with std::lower_bound\n\n", Q);

    // ------------------------------------------------------------------------
    // 2. int64_t: Signed negative-to-positive range
    // ------------------------------------------------------------------------
    std::vector<int64_t> signed_ids(200'000);
    for (size_t i = 0; i < signed_ids.size(); ++i) {
        signed_ids[i] = static_cast<int64_t>(i) * 5 - 500'000;
    }
    apex::ApexIndex<int64_t> i64_idx(signed_ids);
    for (int64_t q : {int64_t{-600'000}, int64_t{-250'000}, int64_t{-3}, int64_t{0}, int64_t{499'995}, int64_t{999'999}}) {
        size_t got = i64_idx.lower_bound(q);
        size_t ref = static_cast<size_t>(
            std::lower_bound(signed_ids.begin(), signed_ids.end(), q) - signed_ids.begin());
        require(got == ref, "int64_t lower_bound mismatch");
    }
    std::printf("[int64_t]  N=%zu | router=%s | negative & positive probes: 100%% exact\n",
                i64_idx.size(), i64_idx.router_mode_name());

    // ------------------------------------------------------------------------
    // 3. double: IEEE-754 floating-point sensor measurements (including -0.0 / +0.0)
    // ------------------------------------------------------------------------
    std::vector<double> temps(200'000);
    for (size_t i = 0; i < temps.size(); ++i) {
        temps[i] = -100.0 + static_cast<double>(i) * 0.00125;
    }
    apex::ApexIndex<double> dbl_idx(temps);
    for (double q : {-150.0, -50.0, -0.0, +0.0, 42.125, 300.0}) {
        size_t got = dbl_idx.lower_bound(q);
        size_t ref = static_cast<size_t>(
            std::lower_bound(temps.begin(), temps.end(), q) - temps.begin());
        require(got == ref, "double lower_bound mismatch");
    }
    std::printf("[double]   N=%zu | router=%s | IEEE-754 signed & +/-0.0 probes: 100%% exact\n\n",
                dbl_idx.size(), dbl_idx.router_mode_name());

    std::printf("PASS: Example 01 completed with 100%% exact parity.\n");
    return 0;
}
