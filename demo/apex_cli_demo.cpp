// APEX-Search v1.0.0 — Interactive / Self-Running Native C++20 CLI Demo
//
// Usage:
//   ./build/apex_cli_demo                                  # Full 3-part guided tour
//   ./build/apex_cli_demo --dist Pareto --n 2000000        # Single-distribution trace + race
//   ./build/apex_cli_demo --dist Uniform --n 1000000 --key 123456789

#include "apex/apex_search.hpp"
#include "apex/dynamic_apex.hpp"
#include "datasets.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

apex_bench::DatasetKind parse_dist(const std::string& name) {
    if (name == "Uniform") return apex_bench::DatasetKind::Uniform;
    if (name == "Normal") return apex_bench::DatasetKind::Normal;
    if (name == "LogNormal") return apex_bench::DatasetKind::LogNormal;
    if (name == "Pareto") return apex_bench::DatasetKind::Pareto;
    if (name == "MultiTenant" || name == "MultiTenant_Composite")
        return apex_bench::DatasetKind::MultiTenant_Composite;
    if (name == "Bursty" || name == "Bursty_ServerLogs")
        return apex_bench::DatasetKind::Bursty_ServerLogs;
    if (name == "StepPlateau" || name == "StepPlateau_Duplicates")
        return apex_bench::DatasetKind::StepPlateau_Duplicates;
    if (name == "Adversarial" || name == "Adversarial_PiecewisePoly")
        return apex_bench::DatasetKind::Adversarial_PiecewisePoly;
    return apex_bench::DatasetKind::Pareto;
}

void print_help() {
    std::printf(
        "APEX-Search v%s — Native C++20 CLI Demo\n"
        "Usage:\n"
        "  apex_cli_demo [--dist <Uniform|Pareto|MultiTenant|LogNormal|StepPlateau>] [--n <N>] [--key <K>]\n"
        "\n"
        "Without arguments, runs the complete 3-part tour:\n"
        "  1. Polymorphic router & 3-hop trace across Uniform / Pareto / MultiTenant (N=2,000,000)\n"
        "  2. Live hardware speed race (APEX-Search vs std::lower_bound) with 100%% parity check\n"
        "  3. 3-Tier DynamicApexIndex live insert/erase/cancellation & compaction showcase\n",
        apex::kVersion);
}

void run_trace_and_race(apex_bench::DatasetKind kind, size_t n, bool has_custom_key, uint64_t custom_key) {
    auto raw = apex_bench::generate_dataset(kind, n);
    auto keys = apex::HugePageBuffer<uint64_t>::from_vector(raw);

    auto t0 = Clock::now();
    apex::ApexIndex<uint64_t> idx(keys.span());
    auto t1 = Clock::now();
    double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    uint64_t probe_key = has_custom_key ? custom_key : keys[(n * 97ULL) / 100ULL];
    auto tr = idx.trace_lower_bound(probe_key);
    size_t ref = static_cast<size_t>(
        std::lower_bound(keys.begin(), keys.end(), probe_key) - keys.begin());
    bool parity_ok = (tr.exact_index == ref);

    std::printf("  [%-22s] N=%zu (%.1f MB THP) | Build %.2f ms | Aux %.2f KB (%.3f%%)\n",
                apex_bench::dataset_name(kind), n,
                static_cast<double>(keys.bytes()) / (1024.0 * 1024.0),
                build_ms,
                static_cast<double>(idx.memory_bytes()) / 1024.0,
                100.0 * static_cast<double>(idx.memory_bytes()) / static_cast<double>(keys.bytes()));
    std::printf("    Router: %-15s | Segments: %6u | Window: W=%u | Hops: %u\n",
                tr.router_mode, tr.num_segments, tr.window_size, tr.memory_hops);
    std::printf("    Trace : key=%llu -> bracket [%u..%u] -> seg #%u -> L=%zu + off=%u = idx %zu (%s)\n",
                static_cast<unsigned long long>(probe_key),
                tr.s_lo, tr.s_hi, tr.winning_seg,
                tr.predicted_L, tr.avx512_offset, tr.exact_index,
                parity_ok ? "100% EXACT" : "MISMATCH!");

    if (!parity_ok) {
        std::fprintf(stderr, "FATAL: parity mismatch!\n");
        std::abort();
    }

    // Live micro-race: 500,000 random queries
    constexpr size_t Q = 500'000;
    std::vector<uint64_t> queries(Q);
    apex_bench::SplitMix64 rng(0x1337C0DEULL ^ static_cast<uint64_t>(kind));
    for (size_t i = 0; i < Q; ++i) {
        queries[i] = keys[rng.next() % n] + (i & 1ULL);
    }
    std::vector<size_t> out_apex(Q), out_std(Q);

    // Warmup
    idx.lower_bound_batch(queries.data(), 4096, out_apex.data());

    auto a0 = Clock::now();
    idx.lower_bound_batch(queries.data(), Q, out_apex.data());
    auto a1 = Clock::now();
    double apex_sec = std::chrono::duration<double>(a1 - a0).count();

    auto s0 = Clock::now();
    for (size_t i = 0; i < Q; ++i) {
        out_std[i] = static_cast<size_t>(
            std::lower_bound(keys.begin(), keys.end(), queries[i]) - keys.begin());
    }
    auto s1 = Clock::now();
    double std_sec = std::chrono::duration<double>(s1 - s0).count();

    size_t mismatches = 0;
    for (size_t i = 0; i < Q; ++i) {
        if (out_apex[i] != out_std[i]) ++mismatches;
    }
    if (mismatches != 0) {
        std::fprintf(stderr, "FATAL: %zu batch mismatches!\n", mismatches);
        std::abort();
    }

    double apex_mops = (static_cast<double>(Q) / apex_sec) / 1e6;
    double std_mops  = (static_cast<double>(Q) / std_sec) / 1e6;
    std::printf("    Race  : APEX-Search Batch %6.2f Mops/s (%5.1f ns/op) vs std::lower_bound %5.2f Mops/s (%5.1f ns/op) -> %.2fx faster (500K queries, 0 errors)\n\n",
                apex_mops, 1e3 / apex_mops, std_mops, 1e3 / std_mops, apex_mops / std_mops);
}

void run_dynamic_showcase() {
    std::printf("[Part 3] 3-Tier DynamicApexIndex — Algebraic Rank Decomposition & Live Compaction\n");
    std::printf("---------------------------------------------------------------------------------\n");
    std::vector<uint64_t> base(500'000);
    for (size_t i = 0; i < base.size(); ++i) base[i] = static_cast<uint64_t>(i) * 100ULL;

    apex::DynamicApexIndex<uint64_t> dyn(base);

    // 5,000 real-time inserts + 1,000 erases (including immediate L0 cancellations)
    apex_bench::SplitMix64 rng(0xDEADBEEFULL);
    size_t inserted = 0, erased = 0;
    auto t0 = Clock::now();
    for (size_t i = 0; i < 5'000; ++i) {
        uint64_t k = (rng.next() % 50'000'000ULL);
        dyn.insert(k);
        ++inserted;
        if ((i % 5) == 0) {
            // Alternate between cancelling a recent insert and erasing an existing L2 key
            uint64_t ek = (i % 10 == 0) ? k : (static_cast<uint64_t>((i * 73) % 500'000) * 100ULL);
            if (dyn.erase_one(ek)) ++erased;
        }
    }
    auto t1 = Clock::now();
    double mut_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    auto st1 = dyn.stats();
    std::printf("  Applied %zu inserts & %zu erases in %.2f ms\n", inserted, erased, mut_ms);
    std::printf("  Tier State (Pre-Compact): live=%zu | L2=%zu | L1_Add=%zu | L1_Del=%zu | L0_Add=%zu | L0_Del=%zu | L0_Cancels=%zu\n",
                st1.live_size, st1.l2_size, st1.l1_add_size, st1.l1_del_size,
                st1.l0_add_size, st1.l0_del_size, st1.l0_cancels);

    // Verify dynamic rank query before & after compaction
    const uint64_t qk = 25'000'050ULL;
    const size_t rank_before = dyn.lower_bound(qk);
    auto c0 = Clock::now();
    dyn.compact();
    auto c1 = Clock::now();
    double compact_ms = std::chrono::duration<double, std::milli>(c1 - c0).count();
    const size_t rank_after = dyn.lower_bound(qk);

    if (rank_before != rank_after) {
        std::fprintf(stderr, "FATAL: dynamic rank changed across compaction!\n");
        std::abort();
    }
    auto st2 = dyn.stats();
    std::printf("  5-Way HugePage Compact  : %.2f ms -> live=%zu (L2=%zu, deltas=0) | total RAM=%.2f MB\n",
                compact_ms, st2.live_size, st2.l2_size,
                static_cast<double>(dyn.memory_bytes()) / (1024.0 * 1024.0));
    std::printf("  Dynamic lower_bound(%llu) = %zu (identical before & after compaction — 100%% exact)\n\n",
                static_cast<unsigned long long>(qk), rank_after);
}

} // namespace

int main(int argc, char** argv) {
    bool single_mode = false;
    std::string dist_arg = "Pareto";
    size_t n_arg = 2'000'000;
    bool has_key = false;
    uint64_t key_arg = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            print_help();
            return 0;
        } else if (std::strcmp(argv[i], "--dist") == 0 && i + 1 < argc) {
            dist_arg = argv[++i];
            single_mode = true;
        } else if (std::strcmp(argv[i], "--n") == 0 && i + 1 < argc) {
            n_arg = std::stoull(argv[++i]);
            single_mode = true;
        } else if (std::strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
            key_arg = std::stoull(argv[++i]);
            has_key = true;
            single_mode = true;
        }
    }

    std::printf("=================================================================================\n");
    std::printf("  APEX-Search v%s (Gen-3) — Polymorphic Entropy-Routed AVX-512 Search Engine\n",
                apex::kVersion);
    std::printf("=================================================================================\n\n");

    if (single_mode) {
        run_trace_and_race(parse_dist(dist_arg), n_arg, has_key, key_arg);
        return 0;
    }

    std::printf("[Part 1 & 2] Polymorphic Hardware Router, 3-Hop Trace & Live CPU Speed Race (N=2,000,000)\n");
    std::printf("---------------------------------------------------------------------------------\n");
    run_trace_and_race(apex_bench::DatasetKind::Uniform, 2'000'000, false, 0);
    run_trace_and_race(apex_bench::DatasetKind::Pareto, 2'000'000, false, 0);
    run_trace_and_race(apex_bench::DatasetKind::MultiTenant_Composite, 2'000'000, false, 0);

    run_dynamic_showcase();

    std::printf("All CLI demo checks passed with 100%% parity against std::lower_bound!\n");
    return 0;
}
