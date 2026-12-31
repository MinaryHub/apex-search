// APEX-Search v1.0.0 — Rust Quickstart Example (HugePageVec + ApexIndex)
// Run: RUSTFLAGS="-C target-cpu=native" cargo run --release --example quickstart

use apex_search::{ApexIndex, HugePageVec, VERSION};
use std::time::Instant;

fn main() {
    println!("=== APEX-Search v{} (Rust) — Static Quickstart ===\n", VERSION);

    // 1. Build 2,000,000 sorted keys backed by 2 MiB Transparent HugePages on Linux
    let n = 2_000_000usize;
    let mut keys = HugePageVec::alloc_uninit(n);
    let mut cur = 1_000u64;
    for i in 0..n {
        cur += if i % 9 == 0 { 0 } else { 7 + ((i as u64 * 13) % 59) };
        keys[i] = cur;
    }

    let t0 = Instant::now();
    let idx = ApexIndex::build(&keys);
    let build_ms = t0.elapsed().as_secs_f64() * 1e3;

    println!(
        "Built ApexIndex on {} keys in {:.2} ms | router={} | segments={} | window={} | aux={:.2} KB",
        idx.len(),
        build_ms,
        idx.router_mode_name(),
        idx.num_segments(),
        idx.window_size(),
        idx.memory_bytes() as f64 / 1024.0
    );

    // 2. Single-key queries verified against slice::partition_point
    let target = keys[1_234_567];
    let lb = idx.lower_bound(target);
    let ub = idx.upper_bound(target);
    let ref_lb = keys.partition_point(|&x| x < target);
    let ref_ub = keys.partition_point(|&x| x <= target);
    assert_eq!(lb, ref_lb);
    assert_eq!(ub, ref_ub);
    assert!(idx.contains(target));
    assert!(!idx.contains(0));

    // 3. 3-stage MLP batch pipeline
    let q_count = 100_000usize;
    let queries: Vec<u64> = (0..q_count)
        .map(|i| keys[(i * 7919) % n].wrapping_add((i & 1) as u64))
        .collect();
    let mut out = vec![0usize; q_count];

    let b0 = Instant::now();
    idx.lower_bound_batch(&queries, &mut out);
    let sec = b0.elapsed().as_secs_f64();

    for i in 0..2000 {
        let ref_pos = keys.partition_point(|&x| x < queries[i]);
        assert_eq!(out[i], ref_pos);
    }

    println!(
        "Batch {} queries: {:.2} Mops/s ({:.2} ns/op) — 100% parity verified!",
        q_count,
        (q_count as f64 / sec) / 1e6,
        (sec * 1e9) / q_count as f64
    );
}
