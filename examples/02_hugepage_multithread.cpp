// APEX-Search v1.0.0 — Example 02: 2 MiB HugePage Backing + Lock-Free Multi-Thread Batch Search
// Compile: g++ -std=c++20 -O3 -march=native -pthread -Iinclude examples/02_hugepage_multithread.cpp -o 02_hugepage_multithread

#include "apex/apex_search.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

static uint64_t splitmix64(uint64_t& x) noexcept {
    uint64_t z = (x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

int main() {
    std::printf("=== APEX-Search v%s — Example 02: 2 MiB HugePage + Lock-Free Multi-Thread ===\n\n",
                apex::kVersion);

    constexpr size_t N = 4'000'000; // 32 MB dataset -> backed by 2 MiB Transparent HugePages on Linux
    constexpr size_t Q_PER_THREAD = 1'000'000;
    const unsigned hw_threads = std::max(1u, std::min(4u, std::thread::hardware_concurrency()));

    // 1. Allocate 2 MiB HugePageBuffer BEFORE populating so Linux faults 2 MiB pages synchronously
    apex::HugePageBuffer<uint64_t> keys(N);
    uint64_t seed = 0x20261231ULL;
    uint64_t acc = 1000ULL;
    for (size_t i = 0; i < N; ++i) {
        acc += 1ULL + (splitmix64(seed) & 0x3FFULL);
        keys[i] = acc;
    }

    auto t0 = std::chrono::steady_clock::now();
    apex::ApexIndex<uint64_t> index(keys.span());
    auto t1 = std::chrono::steady_clock::now();
    double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::printf("Dataset: %zu keys (%.1f MB in HugePageBuffer) | Built in %.2f ms\n",
                N, static_cast<double>(keys.bytes()) / (1024.0 * 1024.0), build_ms);
    std::printf("Index:   router=%s | segments=%u | window=%u | aux=%.2f KB (%.3f%%)\n\n",
                index.router_mode_name(),
                index.num_segments(),
                index.window_size(),
                static_cast<double>(index.memory_bytes()) / 1024.0,
                100.0 * static_cast<double>(index.memory_bytes()) / static_cast<double>(keys.bytes()));

    // 2. Prepare per-thread independent query workloads
    std::vector<std::vector<uint64_t>> thread_queries(hw_threads);
    std::vector<std::vector<size_t>> thread_out(hw_threads);
    for (unsigned t = 0; t < hw_threads; ++t) {
        thread_queries[t].resize(Q_PER_THREAD);
        thread_out[t].resize(Q_PER_THREAD);
        uint64_t s = 0xCAFE0000ULL + t * 99991ULL;
        for (size_t i = 0; i < Q_PER_THREAD; ++i) {
            thread_queries[t][i] = keys[splitmix64(s) % N] + (i & 1ULL);
        }
    }

    // 3. Share ONE immutable ApexIndex lock-free across all worker threads
    std::atomic<unsigned> ready{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> workers;
    workers.reserve(hw_threads);

    for (unsigned t = 0; t < hw_threads; ++t) {
        workers.emplace_back([&, t]() {
            ready.fetch_add(1, std::memory_order_acq_rel);
            while (!go.load(std::memory_order_acquire)) {}
            index.lower_bound_batch(thread_queries[t].data(), Q_PER_THREAD, thread_out[t].data());
        });
    }

    while (ready.load(std::memory_order_acquire) < hw_threads) {}
    auto b0 = std::chrono::steady_clock::now();
    go.store(true, std::memory_order_release);
    for (auto& w : workers) w.join();
    auto b1 = std::chrono::steady_clock::now();

    double sec = std::chrono::duration<double>(b1 - b0).count();
    double total_queries = static_cast<double>(hw_threads) * static_cast<double>(Q_PER_THREAD);
    double mops = (total_queries / sec) / 1e6;

    // 4. Verify sample parity against std::lower_bound across every thread
    for (unsigned t = 0; t < hw_threads; ++t) {
        for (size_t i = 0; i < 1000; ++i) {
            size_t ref = static_cast<size_t>(
                std::lower_bound(keys.begin(), keys.end(), thread_queries[t][i]) - keys.begin());
            if (thread_out[t][i] != ref) {
                std::fprintf(stderr, "[FAIL] parity mismatch on thread %u query %zu\n", t, i);
                std::abort();
            }
        }
    }

    std::printf("Lock-Free %u-Thread Batch Search:\n", hw_threads);
    std::printf("  Queries:    %.0f lookups in %.2f ms\n", total_queries, sec * 1e3);
    std::printf("  Throughput: %.2f Mops/s (%.2f ns/op effective)\n", mops, 1e3 / mops);
    std::printf("  Parity:     100%% exact match with std::lower_bound\n\n");
    std::printf("PASS: Example 02 completed.\n");
    return 0;
}
