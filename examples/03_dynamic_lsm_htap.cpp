// APEX-Search v1.0.0 — Example 03: 3-Tier Dynamic LSM Index (DynamicApexIndex)
// Compile: g++ -std=c++20 -O3 -march=native -Iinclude examples/03_dynamic_lsm_htap.cpp -o 03_dynamic_lsm_htap

#include "apex/dynamic_apex.hpp"

#include <algorithm>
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
    std::printf("=== APEX-Search v%s — Example 03: 3-Tier Dynamic LSM Index ===\n\n",
                apex::kVersion);

    // 1. Initialize from 100,000 sorted keys (stored in 2 MiB HugePage L2 base)
    std::vector<uint64_t> initial(100'000);
    for (size_t i = 0; i < initial.size(); ++i) {
        initial[i] = static_cast<uint64_t>(i) * 10ULL;
    }

    apex::DynamicApexIndex<uint64_t> dyn(initial);
    std::vector<uint64_t> oracle = initial; // ground truth sorted vector for verification

    auto oracle_insert = [&](uint64_t k) {
        oracle.insert(std::upper_bound(oracle.begin(), oracle.end(), k), k);
    };
    auto oracle_erase = [&](uint64_t k) -> bool {
        auto it = std::lower_bound(oracle.begin(), oracle.end(), k);
        if (it == oracle.end() || *it != k) return false;
        oracle.erase(it);
        return true;
    };

    // 2. Real-time inserts & erases (including duplicate keys & L1d in-cache cancellations)
    for (uint64_t k : {uint64_t{55}, uint64_t{55}, uint64_t{12345}, uint64_t{999'995}, uint64_t{42}}) {
        dyn.insert(k);
        oracle_insert(k);
    }

    // Cancel a recent insert directly in L0_Add (zero tombstones!)
    require(dyn.erase_one(42) == oracle_erase(42), "erase_one(42) mismatch");
    // Erase existing L2 keys -> recorded in L0_Del tombstones
    require(dyn.erase_one(1000) == oracle_erase(1000), "erase_one(1000) mismatch");
    require(dyn.erase_one(50000) == oracle_erase(50000), "erase_one(50000) mismatch");
    // Re-insert 1000 -> cancels L0_Del tombstone directly in L1d cache!
    dyn.insert(1000);
    oracle_insert(1000);
    // Erasing non-existent key returns false cleanly
    require(!dyn.erase_one(999'999'999ULL), "erase_one(missing) should return false");

    auto st = dyn.stats();
    std::printf("Before compact(): live=%zu | L2=%zu | L1_Add=%zu | L1_Del=%zu | L0_Add=%zu | L0_Del=%zu | L0_Cancels=%zu\n",
                st.live_size, st.l2_size, st.l1_add_size, st.l1_del_size,
                st.l0_add_size, st.l0_del_size, st.l0_cancels);
    require(st.live_size == oracle.size(), "live_size mismatch");
    require(st.l0_cancels == 2, "expected 2 in-cache L0 cancellations");

    // 3. Exact dynamic order-statistic rank queries (Algebraic Rank Decomposition)
    std::vector<uint64_t> probes = {0, 42, 55, 1000, 12345, 50000, 50005, 999'995, 2'000'000};
    std::vector<size_t> batch_out(probes.size());
    dyn.lower_bound_batch(probes.data(), probes.size(), batch_out.data());

    for (size_t i = 0; i < probes.size(); ++i) {
        uint64_t k = probes[i];
        size_t lb = dyn.lower_bound(k);
        size_t ub = dyn.upper_bound(k);
        size_t ref_lb = static_cast<size_t>(
            std::lower_bound(oracle.begin(), oracle.end(), k) - oracle.begin());
        size_t ref_ub = static_cast<size_t>(
            std::upper_bound(oracle.begin(), oracle.end(), k) - oracle.begin());
        require(lb == ref_lb && ub == ref_ub && batch_out[i] == ref_lb,
                "dynamic rank lower/upper/batch mismatch");
        require(dyn.contains(k) == (ref_ub > ref_lb), "dynamic contains mismatch");
    }
    std::printf("Exact dynamic rank & batch parity before compact(): 100%% verified\n");

    // 4. Streaming O(N) 5-way compaction into fresh 2 MiB HugePage L2 base
    dyn.compact();
    st = dyn.stats();
    std::printf("After  compact(): live=%zu | L2=%zu | L0_Add=%zu | L0_Del=%zu | compactions=%zu | mem=%.2f MB\n",
                st.live_size, st.l2_size, st.l0_add_size, st.l0_del_size, st.compactions,
                static_cast<double>(dyn.memory_bytes()) / (1024.0 * 1024.0));
    require(st.l2_size == oracle.size() && st.l0_add_size == 0 && st.l0_del_size == 0,
            "post-compaction tier state mismatch");

    for (uint64_t k : probes) {
        size_t ref_lb = static_cast<size_t>(
            std::lower_bound(oracle.begin(), oracle.end(), k) - oracle.begin());
        require(dyn.lower_bound(k) == ref_lb, "post-compaction lower_bound mismatch");
    }
    std::printf("Exact dynamic rank parity after  compact(): 100%% verified\n\n");
    std::printf("PASS: Example 03 completed.\n");
    return 0;
}
