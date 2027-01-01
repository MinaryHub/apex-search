/*
 * APEX-Search v1.1.0 — Example 05: Pure C99 ABI Usage
 * Compile: gcc -std=c99 -O3 -Iinclude examples/05_c_abi_example.c -Lbuild -lapex_search -Wl,-rpath,build -o build/05_c_abi_example
 */
#include "apex/apex_search_c.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void require_c(int cond, const char* msg) {
    if (!cond) {
        fprintf(stderr, "[FAIL] %s\n", msg);
        exit(1);
    }
}

int main(void) {
    printf("=== APEX-Search v%s — Example 05: Pure C99 ABI ===\n", apex_version());

    const size_t n = 100000;
    uint64_t* keys = (uint64_t*)malloc(n * sizeof(uint64_t));
    require_c(keys != NULL, "malloc failed");
    for (size_t i = 0; i < n; ++i) keys[i] = (uint64_t)i * 7ULL + 10ULL;

    apex_u64_t* idx = apex_u64_new(keys, n);
    require_c(idx != NULL, "apex_u64_new failed");
    require_c(apex_u64_size(idx) == n, "size mismatch");

    uint64_t target = 70010ULL; /* index 10000 */
    size_t lb = apex_u64_lower_bound(idx, target);
    size_t ub = apex_u64_upper_bound(idx, target);
    require_c(lb == 10000 && ub == 10001 && apex_u64_contains(idx, target), "u64 query mismatch");

    uint64_t batch_q[4] = {0ULL, 10ULL, 70010ULL, 9999999ULL};
    size_t batch_lb[4] = {0}, batch_ub[4] = {0};
    apex_u64_lower_bound_batch(idx, batch_q, 4, batch_lb);
    apex_u64_upper_bound_batch(idx, batch_q, 4, batch_ub);
    require_c(batch_lb[0] == 0 && batch_lb[1] == 0 && batch_lb[2] == 10000 && batch_lb[3] == n, "batch lb mismatch");
    require_c(batch_ub[0] == 0 && batch_ub[1] == 1 && batch_ub[2] == 10001 && batch_ub[3] == n, "batch ub mismatch");

    printf("Static u64 : N=%zu | router=%s | lb(%llu)=%zu | ub=%zu\n",
           apex_u64_size(idx), apex_u64_router_mode(idx),
           (unsigned long long)target, lb, ub);
    apex_u64_free(idx);

    /* Dynamic C99 API */
    apex_dyn_u64_t* dyn = apex_dyn_u64_from_sorted(keys, n);
    require_c(dyn != NULL, "apex_dyn_u64_from_sorted failed");
    apex_dyn_u64_insert(dyn, 70011ULL);
    require_c(apex_dyn_u64_erase_one(dyn, 70010ULL), "erase_one existing failed");
    require_c(!apex_dyn_u64_contains(dyn, 70010ULL), "erased key still present");
    require_c(apex_dyn_u64_contains(dyn, 70011ULL), "inserted key missing");
    require_c(apex_dyn_u64_lower_bound(dyn, 70011ULL) == 10000, "dynamic rank mismatch");
    apex_dyn_u64_compact(dyn);
    require_c(apex_dyn_u64_lower_bound(dyn, 70011ULL) == 10000, "post-compact rank mismatch");
    printf("Dynamic u64: live=%zu | lb(70011)=%zu | compacted OK\n",
           apex_dyn_u64_size(dyn), apex_dyn_u64_lower_bound(dyn, 70011ULL));
    apex_dyn_u64_free(dyn);

    /* Signed int64 & IEEE-754 double smoke tests */
    int64_t negs[5] = {-100, -50, 0, 50, 100};
    apex_i64_t* iidx = apex_i64_new(negs, 5);
    require_c(apex_i64_lower_bound(iidx, -50) == 1 && apex_i64_upper_bound(iidx, 0) == 3, "i64 mismatch");
    apex_i64_free(iidx);

    double dvals[5] = {-2.5, -0.0, 1.25, 3.5, 9.0};
    apex_f64_t* fidx = apex_f64_new(dvals, 5);
    require_c(apex_f64_lower_bound(fidx, 0.0) == 1 && apex_f64_contains(fidx, 1.25), "f64 mismatch");
    apex_f64_free(fidx);

    free(keys);
    printf("PASS: Pure C99 ABI verified 100%%.\n");
    return 0;
}
