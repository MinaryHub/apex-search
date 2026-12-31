// APEX-Search v1.0.0 — Rust 3-Tier Dynamic LSM Index Example
// Run: RUSTFLAGS="-C target-cpu=native" cargo run --release --example dynamic_htap

use apex_search::dynamic::{DynamicApexIndex, DynamicConfig};
use apex_search::VERSION;

fn main() {
    println!("=== APEX-Search v{} (Rust) — 3-Tier DynamicApexIndex ===\n", VERSION);

    let initial: Vec<u64> = (0..100_000u64).map(|i| i * 10).collect();
    let mut oracle = initial.clone();
    let mut dyn_idx = DynamicApexIndex::from_sorted(&initial, DynamicConfig::default());

    // Insert & erase with exact multiset semantics + L0 in-cache cancellation
    for &k in &[55u64, 55, 12_345, 999_995, 42] {
        dyn_idx.insert(k);
        let p = oracle.partition_point(|&x| x <= k);
        oracle.insert(p, k);
    }

    assert!(dyn_idx.erase_one(42));
    let p42 = oracle.partition_point(|&x| x < 42);
    oracle.remove(p42);

    assert!(dyn_idx.erase_one(1_000));
    let p1k = oracle.partition_point(|&x| x < 1_000);
    oracle.remove(p1k);

    // Re-inserting 1_000 cancels the tombstone directly in L1d cache
    dyn_idx.insert(1_000);
    let p1k_ins = oracle.partition_point(|&x| x <= 1_000);
    oracle.insert(p1k_ins, 1_000);

    assert!(!dyn_idx.erase_one(999_999_999));

    let st = dyn_idx.stats();
    println!(
        "Before compact(): live={} | L2={} | L0_Add={} | L0_Del={} | L0_Cancels={}",
        st.live_size, st.l2_size, st.l0_add_size, st.l0_del_size, st.l0_cancels
    );
    assert_eq!(st.live_size, oracle.len());
    assert_eq!(st.l0_cancels, 2);

    let probes = [0u64, 42, 55, 1_000, 12_345, 50_000, 999_995, 2_000_000];
    let mut batch_out = vec![0usize; probes.len()];
    dyn_idx.lower_bound_batch(&probes, &mut batch_out);

    for (i, &k) in probes.iter().enumerate() {
        let ref_lb = oracle.partition_point(|&x| x < k);
        let ref_ub = oracle.partition_point(|&x| x <= k);
        assert_eq!(dyn_idx.lower_bound(k), ref_lb);
        assert_eq!(dyn_idx.upper_bound(k), ref_ub);
        assert_eq!(batch_out[i], ref_lb);
        assert_eq!(dyn_idx.contains(k), ref_ub > ref_lb);
    }

    dyn_idx.compact();
    let st2 = dyn_idx.stats();
    println!(
        "After  compact(): live={} | L2={} | L0_Add={} | L0_Del={} | compactions={} | mem={:.2} MB",
        st2.live_size,
        st2.l2_size,
        st2.l0_add_size,
        st2.l0_del_size,
        st2.compactions,
        dyn_idx.memory_bytes() as f64 / (1024.0 * 1024.0)
    );
    assert_eq!(st2.l2_size, oracle.len());
    for &k in &probes {
        assert_eq!(dyn_idx.lower_bound(k), oracle.partition_point(|&x| x < k));
    }

    println!("\nPASS: Rust DynamicApexIndex example completed with 100% parity.");
}
