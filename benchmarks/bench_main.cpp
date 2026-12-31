#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "apex/apex_search.hpp"
#include "baselines.hpp"
#include "datasets.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sched.h>
#include <string>
#include <vector>
#include <x86intrin.h>

using namespace apex;
using namespace apex_bench;

struct BenchRecord {
    std::string scale;
    std::string dataset;
    size_t n;
    std::string algo;
    std::string extra; // router mode, S, W for APEX
    double serial_ns;
    double serial_cycles;
    double stream_ns;
    double batch_ns;
    double batch_mops;
    double build_ms;
    double mem_mb;
    double mem_pct;
};

static inline uint64_t rdtscp_now() noexcept {
    unsigned aux = 0;
    return __rdtscp(&aux);
}

static void pin_to_cpu0() {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(0, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        std::fprintf(stderr, "[WARN] sched_setaffinity(CPU 0) failed; continuing unpinned.\n");
    }
}

template <typename IndexT>
static BenchRecord run_one_algo(
    const std::string& scale_name,
    const std::string& dist_name,
    const std::vector<uint64_t>& data,
    const std::vector<uint64_t>& queries,
    const std::vector<size_t>& truth,
    std::vector<size_t>& batch_out,
    int reps = 3,
    const std::string& algo_name_override = "") {
    using Clock = std::chrono::steady_clock;

    IndexT idx;
    auto t_b0 = Clock::now();
    idx.build(data.data(), data.size());
    auto t_b1 = Clock::now();
    double build_ms = std::chrono::duration<double, std::milli>(t_b1 - t_b0).count();

    std::string name;
    std::string extra;
    if constexpr (std::is_same_v<IndexT, ApexIndex<uint64_t>>) {
        name = algo_name_override.empty() ? "APEX-Search" : algo_name_override;
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s|S=%u|W=%u",
                      idx.router_mode_name(), idx.num_segments(), idx.window_size());
        extra = buf;
    } else {
        name = algo_name_override.empty() ? std::string(idx.name()) : algo_name_override;
    }

    const size_t Q = queries.size();
    const size_t q_mask = Q - 1; // Q is a power of 2

    // 1. Exact verification on ALL Q queries (batch + strided single)
    idx.lower_bound_batch(queries.data(), Q, batch_out.data());
    for (size_t i = 0; i < Q; ++i) {
        if (batch_out[i] != truth[i]) {
            std::fprintf(stderr,
                "[FATAL VERIFY] %s on %s/%s: batch mismatch at i=%zu (q=%llu): got=%zu exp=%zu\n",
                name.c_str(), scale_name.c_str(), dist_name.c_str(), i,
                static_cast<unsigned long long>(queries[i]), batch_out[i], truth[i]);
            std::abort();
        }
    }
    for (size_t i = 0; i < Q; i += 17) {
        size_t got = idx.lower_bound(queries[i]);
        if (got != truth[i]) {
            std::fprintf(stderr,
                "[FATAL VERIFY] %s on %s/%s: single mismatch at i=%zu (q=%llu): got=%zu exp=%zu\n",
                name.c_str(), scale_name.c_str(), dist_name.c_str(), i,
                static_cast<unsigned long long>(queries[i]), got, truth[i]);
            std::abort();
        }
    }

    // Warmup
    volatile uint64_t sink = 0;
    {
        size_t acc = 0;
        const size_t warm = std::min<size_t>(Q, 65'536);
        for (size_t i = 0; i < warm; ++i) acc ^= idx.lower_bound(queries[i]);
        sink ^= acc;
    }

    // 2. True Serial Dependent Latency (prevents OoO cross-query overlap)
    double best_serial_ns = 1e18;
    double best_serial_cyc = 1e18;
    for (int rep = 0; rep < reps; ++rep) {
        size_t prev = static_cast<size_t>(rep);
        uint64_t c0 = rdtscp_now();
        auto t0 = Clock::now();
        for (size_t i = 0; i < Q; ++i) {
            uint64_t q = queries[(i ^ (prev & q_mask)) & q_mask];
            prev = idx.lower_bound(q);
        }
        auto t1 = Clock::now();
        uint64_t c1 = rdtscp_now();
        sink ^= prev;
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
        double cyc = static_cast<double>(c1 - c0) / static_cast<double>(Q);
        if (ns < best_serial_ns) {
            best_serial_ns = ns;
            best_serial_cyc = cyc;
        }
    }

    // 3. Independent Stream Latency (tight single-query loop)
    double best_stream_ns = 1e18;
    for (int rep = 0; rep < reps; ++rep) {
        size_t acc = 0;
        auto t0 = Clock::now();
        for (size_t i = 0; i < Q; ++i) {
            acc ^= idx.lower_bound(queries[i]);
        }
        auto t1 = Clock::now();
        sink ^= acc;
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
        if (ns < best_stream_ns) best_stream_ns = ns;
    }

    // 4. MLP Batch Throughput
    double best_batch_ns = 1e18;
    for (int rep = 0; rep < reps; ++rep) {
        auto t0 = Clock::now();
        idx.lower_bound_batch(queries.data(), Q, batch_out.data());
        auto t1 = Clock::now();
        sink ^= batch_out[rep & 1023];
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(Q);
        if (ns < best_batch_ns) best_batch_ns = ns;
    }

    double raw_bytes = static_cast<double>(data.size()) * sizeof(uint64_t);
    double mem_bytes = static_cast<double>(idx.memory_bytes());
    double mem_mb = mem_bytes / (1024.0 * 1024.0);
    double mem_pct = (mem_bytes / raw_bytes) * 100.0;
    double batch_mops = 1000.0 / best_batch_ns;

    BenchRecord rec{
        scale_name, dist_name, data.size(), name, extra,
        best_serial_ns, best_serial_cyc, best_stream_ns,
        best_batch_ns, batch_mops, build_ms, mem_mb, mem_pct
    };

    std::printf("  %-16s | Serial: %6.2f ns (%5.1f cyc) | Stream: %6.2f ns | Batch: %6.2f ns (%6.2f Mops/s) | Build: %7.1f ms | Mem: %6.2f MB (%5.2f%%) %s\n",
                rec.algo.c_str(), rec.serial_ns, rec.serial_cycles, rec.stream_ns,
                rec.batch_ns, rec.batch_mops, rec.build_ms, rec.mem_mb, rec.mem_pct,
                rec.extra.c_str());
    std::fflush(stdout);
    return rec;
}

static void run_suite_for_dataset(
    const std::string& scale_name,
    DatasetKind kind,
    size_t n,
    size_t num_queries,
    int reps,
    std::vector<BenchRecord>& all_records) {
    const std::string dist_name = dataset_name(kind);
    std::printf("\n===============================================================================================================================\n");
    std::printf("Scale: %-10s | Dataset: %-26s | N = %zu (%.1f MB) | Q = %zu\n",
                scale_name.c_str(), dist_name.c_str(), n,
                static_cast<double>(n * sizeof(uint64_t)) / (1024.0 * 1024.0), num_queries);
    std::printf("-------------------------------------------------------------------------------------------------------------------------------\n");
    std::fflush(stdout);

    auto data = generate_dataset(kind, n, 0x517cc1b727220a95ULL + static_cast<uint64_t>(kind) * 31ULL);
    auto queries = generate_queries(data, num_queries, 0xfeedfacecafebeefULL + static_cast<uint64_t>(kind) * 17ULL);

    // Precompute ground truth with std::lower_bound
    std::vector<size_t> truth(num_queries);
    for (size_t i = 0; i < num_queries; ++i) {
        truth[i] = static_cast<size_t>(std::lower_bound(data.begin(), data.end(), queries[i]) - data.begin());
    }
    std::vector<size_t> batch_out(num_queries);

    // Sequential build -> verify -> time -> free per competitor (keeps peak RAM < 2.5 GB!)
    all_records.push_back(run_one_algo<ApexIndex<uint64_t>>(scale_name, dist_name, data, queries, truth, batch_out, reps, "APEX-Search"));
    all_records.push_back(run_one_algo<StdLowerBound>(scale_name, dist_name, data, queries, truth, batch_out, reps));
    all_records.push_back(run_one_algo<BranchlessSharPrefetch>(scale_name, dist_name, data, queries, truth, batch_out, reps));
    all_records.push_back(run_one_algo<EytzingerLayout>(scale_name, dist_name, data, queries, truth, batch_out, reps));
    all_records.push_back(run_one_algo<STreeAVX512>(scale_name, dist_name, data, queries, truth, batch_out, reps));
    all_records.push_back(run_one_algo<GuardedInterpolation>(scale_name, dist_name, data, queries, truth, batch_out, reps));
    all_records.push_back(run_one_algo<RadixSplineIndex>(scale_name, dist_name, data, queries, truth, batch_out, reps));
    all_records.push_back(run_one_algo<PGMIndex>(scale_name, dist_name, data, queries, truth, batch_out, reps));
}

static void write_json(const std::string& path, const std::vector<BenchRecord>& recs) {
    std::ofstream ofs(path);
    ofs << "[\n";
    for (size_t i = 0; i < recs.size(); ++i) {
        const auto& r = recs[i];
        ofs << "  {"
            << "\"scale\":\"" << r.scale << "\","
            << "\"dataset\":\"" << r.dataset << "\","
            << "\"n\":" << r.n << ","
            << "\"algo\":\"" << r.algo << "\","
            << "\"extra\":\"" << r.extra << "\","
            << std::fixed << std::setprecision(3)
            << "\"serial_ns\":" << r.serial_ns << ","
            << "\"serial_cycles\":" << r.serial_cycles << ","
            << "\"stream_ns\":" << r.stream_ns << ","
            << "\"batch_ns\":" << r.batch_ns << ","
            << "\"batch_mops\":" << r.batch_mops << ","
            << "\"build_ms\":" << r.build_ms << ","
            << "\"mem_mb\":" << r.mem_mb << ","
            << "\"mem_pct\":" << r.mem_pct
            << "}" << (i + 1 < recs.size() ? "," : "") << "\n";
    }
    ofs << "]\n";
}

int main(int argc, char** argv) {
    pin_to_cpu0();
    const bool quick_mode = (argc > 1 && std::string(argv[1]) == "--quick");

    constexpr size_t Q_L2_L3 = 1u << 19; // 524,288 queries
    constexpr size_t Q_DRAM  = 1u << 18; // 262,144 queries

    std::vector<BenchRecord> all_records;

    if (quick_mode) {
        const DatasetKind quick_dists[] = {
            DatasetKind::Uniform,
            DatasetKind::LogNormal,
            DatasetKind::MultiTenant_Composite
        };
        for (DatasetKind k : quick_dists) {
            run_suite_for_dataset("L3_10M", k, 10'000'000, 1u << 18, 2, all_records);
        }
        return 0;
    }

    // Scale 1: L2 Cache Regime (N = 200,000, 1.5 MB)
    const DatasetKind l2_dists[] = {
        DatasetKind::Uniform,
        DatasetKind::Pareto,
        DatasetKind::MultiTenant_Composite
    };
    for (DatasetKind k : l2_dists) {
        run_suite_for_dataset("L2_200K", k, 200'000, Q_L2_L3, 3, all_records);
    }

    // Scale 2: L3 Cache Regime (N = 10,000,000, 76.3 MB) — ALL 8 distributions
    const DatasetKind l3_dists[] = {
        DatasetKind::Uniform,
        DatasetKind::Normal,
        DatasetKind::LogNormal,
        DatasetKind::Pareto,
        DatasetKind::MultiTenant_Composite,
        DatasetKind::Bursty_ServerLogs,
        DatasetKind::StepPlateau_Duplicates,
        DatasetKind::Adversarial_PiecewisePoly
    };
    for (DatasetKind k : l3_dists) {
        run_suite_for_dataset("L3_10M", k, 10'000'000, Q_L2_L3, 3, all_records);
    }

    // Scale 3: True DDR5 DRAM Regime (N = 64,000,000, 488.3 MB > 260 MB L3!)
    const DatasetKind dram_dists[] = {
        DatasetKind::Uniform,
        DatasetKind::LogNormal,
        DatasetKind::Pareto,
        DatasetKind::MultiTenant_Composite,
        DatasetKind::StepPlateau_Duplicates
    };
    for (DatasetKind k : dram_dists) {
        run_suite_for_dataset("DRAM_64M", k, 64'000'000, Q_DRAM, 2, all_records);
    }

    write_json("results/benchmark_results.json", all_records);
    std::printf("\n[DONE] Saved %zu benchmark records to results/benchmark_results.json\n", all_records.size());
    return 0;
}
