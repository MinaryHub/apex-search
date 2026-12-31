// APEX-Search v1.0.0 — Example 04: Drop-In Single Header Minimal Usage
// Compile: g++ -std=c++20 -O3 -march=native -Isingle_include examples/04_single_header_minimal.cpp -o 04_single_header_minimal

#include "apex_search_all.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

int main() {
    std::printf("=== APEX-Search v%s — Example 04: Drop-In Single Header ===\n", apex::kVersion);

    std::vector<uint64_t> data(50'000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = i * 3ULL + 7ULL;

    apex::ApexIndex<uint64_t> idx(data);
    const size_t pos = idx.lower_bound(30'007ULL);
    if (pos != 10'000 || !idx.contains(30'007ULL)) {
        std::fprintf(stderr, "[FAIL] single-header static lookup failed\n");
        std::abort();
    }

    apex::DynamicApexIndex<uint64_t> dyn(data);
    dyn.insert(30'008ULL);
    dyn.erase_one(30'007ULL);
    if (dyn.contains(30'007ULL) || !dyn.contains(30'008ULL) || dyn.lower_bound(30'008ULL) != 10'000) {
        std::fprintf(stderr, "[FAIL] single-header dynamic lookup failed\n");
        std::abort();
    }

    std::printf("Static  lower_bound(30007) = %zu (router=%s)\n", pos, idx.router_mode_name());
    std::printf("Dynamic lower_bound(30008) = %zu (live=%zu)\n", dyn.lower_bound(30'008ULL), dyn.size());
    std::printf("PASS: Single-header apex_search_all.hpp verified.\n");
    return 0;
}
