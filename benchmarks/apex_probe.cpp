#include "apex/apex_search.hpp"
#include "baselines.hpp"
#include "datasets.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <x86intrin.h>

using namespace apex;
using namespace apex_bench;
using Clock = std::chrono::steady_clock;

static inline uint64_t rdtscp_now() noexcept {
    unsigned aux = 0;
    return __rdtscp(&aux);
}

static DatasetKind parse_dist(const std::string& s) {
    if (s == "Uniform") return DatasetKind::Uniform;
    if (s == "Normal") return DatasetKind::Normal;
    if (s == "LogNormal") return DatasetKind::LogNormal;
    if (s == "Pareto") return DatasetKind::Pareto;
    if (s == "MultiTenant_Composite") return DatasetKind::MultiTenant_Composite;
    if (s == "Bursty_ServerLogs") return DatasetKind::Bursty_ServerLogs;
    if (s == "StepPlateau_Duplicates") return DatasetKind::StepPlateau_Duplicates;
    if (s == "Adversarial_PiecewisePoly") return DatasetKind::Adversarial_PiecewisePoly;
    return DatasetKind::Uniform;
}

template <typename IdxT>
static std::pair<double, double> bench_quick(
    const IdxT& idx, const std::vector<uint64_t>& qs) {
    const size_t Q = qs.size();
    const size_t mask = Q - 1;
    volatile size_t sink = 0;
    size_t prev = 0;
    for (size_t i = 0; i < 4096; ++i) prev ^= idx.lower_bound(qs[i & mask]);
    sink ^= prev;

    uint64_t c0 = rdtscp_now();
    auto t0 = Clock::now();
    for (size_t i = 0; i < Q; ++i) {
        uint64_t q = qs[(i ^ (prev & mask)) & mask];
        prev = idx.lower_bound(q);
    }
    auto t1 = Clock::now();
    uint64_t c1 = rdtscp_now();
    sink ^= prev;
    double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
    double cyc = static_cast<double>(c1 - c0) / static_cast<double>(Q);
    return {ns, cyc};
}

int main(int argc, char** argv) {
    std::string dist_str = "Uniform";
    std::string preset = "mid";
    size_t n = 2'000'000;
    bool has_key = false;
    uint64_t query_key = 0;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--dist" && i + 1 < argc) dist_str = argv[++i];
        else if (a == "--n" && i + 1 < argc) n = std::clamp<size_t>(std::strtoull(argv[++i], nullptr, 10), 1024, 5'000'000);
        else if (a == "--preset" && i + 1 < argc) preset = argv[++i];
        else if (a == "--key" && i + 1 < argc) {
            query_key = std::strtoull(argv[++i], nullptr, 10);
            has_key = true;
        }
    }

    DatasetKind kind = parse_dist(dist_str);
    auto vec = generate_dataset(kind, n, 0x517cc1b727220a95ULL + static_cast<uint64_t>(kind) * 31ULL);
    auto hp = HugePageBuffer<uint64_t>::from_vector(vec);

    if (!has_key) {
        if (preset == "dense") query_key = hp[n / 8];
        else if (preset == "tail") query_key = hp[(n * 97) / 100];
        else if (preset == "gap") {
            size_t idx = (n * 63) / 100;
            uint64_t lo = hp[idx];
            uint64_t hi = (idx + 1 < n) ? hp[idx + 1] : lo + 1000;
            query_key = (hi > lo + 1) ? (lo + (hi - lo) / 2) : (lo + 1);
        } else {
            query_key = hp[n / 2];
        }
    }

    auto t_b0 = Clock::now();
    ApexIndex<uint64_t> apex_idx(hp.data(), hp.size());
    auto t_b1 = Clock::now();
    double build_ms = std::chrono::duration<double, std::milli>(t_b1 - t_b0).count();

    auto tr = apex_idx.trace_lower_bound(query_key);
    size_t std_idx = static_cast<size_t>(std::lower_bound(hp.begin(), hp.end(), query_key) - hp.begin());
    uint64_t matched_val = (tr.exact_index < n) ? hp[tr.exact_index] : 0ULL;
    bool exact_match = (tr.exact_index < n && matched_val == query_key);

    // Live micro-benchmark on 32,768 dependent queries across APEX vs baselines
    constexpr size_t Q = 1u << 15;
    auto qs = generate_queries(vec, Q, 0xfeedfacecafebeefULL + static_cast<uint64_t>(kind));
    std::vector<size_t> bout(Q);

    auto [apex_ns, apex_cyc] = bench_quick(apex_idx, qs);
    auto tb0 = Clock::now();
    apex_idx.lower_bound_batch(qs.data(), Q, bout.data());
    auto tb1 = Clock::now();
    double apex_batch_mops = static_cast<double>(Q) / (std::chrono::duration<double>(tb1 - tb0).count() * 1e6);

    StdLowerBound std_algo; std_algo.build(hp.data(), n);
    auto [std_ns, std_cyc] = bench_quick(std_algo, qs);

    STreeAVX512 stree; stree.build(hp.data(), n, true);
    auto [stree_ns, stree_cyc] = bench_quick(stree, qs);

    PGMIndex pgm; pgm.build(hp.data(), n);
    auto [pgm_ns, pgm_cyc] = bench_quick(pgm, qs);

    RadixSplineIndex rs; rs.build(hp.data(), n);
    auto [rs_ns, rs_cyc] = bench_quick(rs, qs);

    // Print clean JSON
    std::printf("{\n");
    std::printf("  \"cpu\": \"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)\",\n");
    std::printf("  \"dist\": \"%s\",\n", dataset_name(kind));
    std::printf("  \"n\": %zu,\n", n);
    std::printf("  \"query_key\": \"%llu\",\n", static_cast<unsigned long long>(query_key));
    std::printf("  \"matched_val\": \"%llu\",\n", static_cast<unsigned long long>(matched_val));
    std::printf("  \"exact_match\": %s,\n", exact_match ? "true" : "false");
    std::printf("  \"parity_ok\": %s,\n", (tr.exact_index == std_idx) ? "true" : "false");
    std::printf("  \"build_ms\": %.2f,\n", build_ms);
    std::printf("  \"mem_kb\": %.1f,\n", static_cast<double>(apex_idx.memory_bytes()) / 1024.0);
    std::printf("  \"trace\": {\n");
    std::printf("    \"router_mode\": \"%s\",\n", tr.router_mode);
    std::printf("    \"num_segments\": %u,\n", tr.num_segments);
    std::printf("    \"window_size\": %u,\n", tr.window_size);
    std::printf("    \"s_lo\": %u,\n", tr.s_lo);
    std::printf("    \"s_hi\": %u,\n", tr.s_hi);
    std::printf("    \"winning_seg\": %u,\n", tr.winning_seg);
    std::printf("    \"seg_key\": \"%llu\",\n", static_cast<unsigned long long>(tr.seg_key));
    std::printf("    \"predicted_L\": %zu,\n", tr.predicted_L);
    std::printf("    \"avx512_offset\": %u,\n", tr.avx512_offset);
    std::printf("    \"exact_index\": %zu,\n", tr.exact_index);
    std::printf("    \"memory_hops\": %u\n", tr.memory_hops);
    std::printf("  },\n");
    std::printf("  \"live_bench\": [\n");
    std::printf("    {\"algo\": \"APEX-Search v3\", \"serial_ns\": %.2f, \"cycles\": %.1f, \"batch_mops\": %.2f},\n", apex_ns, apex_cyc, apex_batch_mops);
    std::printf("    {\"algo\": \"STreeAVX512\", \"serial_ns\": %.2f, \"cycles\": %.1f},\n", stree_ns, stree_cyc);
    std::printf("    {\"algo\": \"PGMIndex\", \"serial_ns\": %.2f, \"cycles\": %.1f},\n", pgm_ns, pgm_cyc);
    std::printf("    {\"algo\": \"RadixSpline\", \"serial_ns\": %.2f, \"cycles\": %.1f},\n", rs_ns, rs_cyc);
    std::printf("    {\"algo\": \"std::lower_bound\", \"serial_ns\": %.2f, \"cycles\": %.1f}\n", std_ns, std_cyc);
    std::printf("  ]\n");
    std::printf("}\n");
    return 0;
}
