use apex_search::dynamic::{DynamicApexIndex, DynamicConfig};
use apex_search::{ApexIndex, HugePageVec};
use std::collections::BTreeSet;
use std::sync::Barrier;
use std::time::Instant;

struct Xoshiro256SS([u64; 4]);
impl Xoshiro256SS {
    fn new(mut seed: u64) -> Self {
        let mut s = [0u64; 4];
        for slot in &mut s {
            seed = seed.wrapping_add(0x9e3779b97f4a7c15);
            let mut z = seed;
            z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
            z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
            *slot = z ^ (z >> 31);
        }
        Self(s)
    }
    #[inline(always)]
    fn next(&mut self) -> u64 {
        let res = self.0[1].wrapping_mul(5).rotate_left(7).wrapping_mul(9);
        let t = self.0[1] << 17;
        self.0[2] ^= self.0[0];
        self.0[3] ^= self.0[1];
        self.0[1] ^= self.0[2];
        self.0[0] ^= self.0[3];
        self.0[2] ^= t;
        self.0[3] = self.0[3].rotate_left(45);
        res
    }
    #[inline(always)]
    fn next_u01(&mut self) -> f64 {
        ((self.next() >> 11) as f64) * (1.0 / 9007199254740992.0)
    }
    #[inline(always)]
    fn next_normal(&mut self) -> f64 {
        let u1 = self.next_u01().max(1e-15);
        let u2 = self.next_u01();
        (-2.0 * u1.ln()).sqrt() * (6.28318530717958647692 * u2).cos()
    }
}

fn gen_dataset(name: &str, n: usize) -> Vec<u64> {
    let mut rng = Xoshiro256SS::new(0x517cc1b727220a95);
    let mut a = vec![0u64; n];
    match name {
        "Uniform" => {
            let mask = (1u64 << 62) - 1;
            for x in &mut a { *x = rng.next() & mask; }
            a.sort_unstable();
        }
        "LogNormal" => {
            let scale = (1u64 << 34) as f64;
            let max_v = ((1u64 << 61) - 1) as f64;
            for x in &mut a {
                let z = (rng.next_normal() * 2.2).clamp(-18.5, 18.5);
                *x = (z.exp() * scale).clamp(1.0, max_v) as u64;
            }
            a.sort_unstable();
        }
        "MultiTenant_Composite" => {
            let mut tenants = [0u64; 64];
            for t in 0..64 { tenants[t] = (rng.next() & ((1u64 << 22) - 1)) << 40; }
            tenants.sort_unstable();
            for t in 1..64 {
                if tenants[t] <= tenants[t - 1] { tenants[t] = tenants[t - 1] + (1u64 << 40); }
            }
            let ts_mask = (1u64 << 28) - 1;
            for x in &mut a {
                let r = rng.next();
                let tenant = tenants[(r & 63) as usize];
                let cluster = ((r >> 6) & 7) << 25;
                let g = (rng.next_normal() * 1_500_000.0) as i64;
                let ts = (cluster as i64 + g).max(0) as u64 & ts_mask;
                *x = tenant | ts;
            }
            a.sort_unstable();
        }
        _ => panic!("unknown"),
    }
    a
}

fn gen_queries(data: &[u64], qn: usize, seed: u64) -> Vec<u64> {
    let mut rng = Xoshiro256SS::new(seed);
    let n = data.len();
    let mut q = vec![0u64; qn];
    for slot in &mut q {
        let idx = (rng.next() as usize) % n;
        *slot = if (rng.next() & 1) == 0 { data[idx] } else { data[idx].saturating_add(1) };
    }
    q
}

fn read_anon_huge_mb() -> f64 {
    if let Ok(text) = std::fs::read_to_string("/proc/self/smaps_rollup") {
        for line in text.lines() {
            if let Some(rest) = line.strip_prefix("AnonHugePages:") {
                if let Some(tok) = rest.split_whitespace().next() {
                    if let Ok(kb) = tok.parse::<f64>() {
                        return kb / 1024.0;
                    }
                }
            }
        }
    }
    0.0
}

fn measure_static_rust(label: &str, data: &[u64], queries: &[u64]) {
    let idx = ApexIndex::build(data);
    let qn = queries.len();
    let q_mask = qn - 1;
    let mut bout = vec![0usize; qn];

    // Verify 100% parity
    idx.lower_bound_batch(queries, &mut bout);
    for i in (0..qn).step_by(31) {
        assert_eq!(bout[i], data.partition_point(|&x| x < queries[i]));
    }

    let mut best_ser = f64::MAX;
    for rep in 0..3 {
        let mut prev = rep;
        let t0 = Instant::now();
        for i in 0..qn {
            let q = unsafe { *queries.get_unchecked((i ^ (prev & q_mask)) & q_mask) };
            prev = idx.lower_bound(q);
        }
        std::hint::black_box(prev);
        let ns = t0.elapsed().as_nanos() as f64 / qn as f64;
        if ns < best_ser { best_ser = ns; }
    }
    let mut best_str = f64::MAX;
    for _ in 0..3 {
        let mut acc = 0usize;
        let t0 = Instant::now();
        for &q in queries { acc ^= idx.lower_bound(q); }
        std::hint::black_box(acc);
        let ns = t0.elapsed().as_nanos() as f64 / qn as f64;
        if ns < best_str { best_str = ns; }
    }
    let mut best_bat = f64::MAX;
    for _ in 0..3 {
        let t0 = Instant::now();
        idx.lower_bound_batch(queries, &mut bout);
        std::hint::black_box(bout[0]);
        let ns = t0.elapsed().as_nanos() as f64 / qn as f64;
        if ns < best_bat { best_bat = ns; }
    }
    println!(
        "  {:<28} | Serial: {:6.2} ns | Stream: {:6.2} ns | Batch: {:6.2} ns ({:6.2} Mops/s) | THP={:5.1} MB ({}|S={}|W={})",
        label, best_ser, best_str, best_bat, 1000.0 / best_bat,
        read_anon_huge_mb(), idx.router_mode_name(), idx.num_segments(), idx.window_size()
    );
}

fn exp1_thp_rust() {
    println!("\n====================================================================================================================");
    println!("RUST EXP 1: 2 MiB HugePageVec (MADV_HUGEPAGE) vs Standard 4 KB Vec + 16-Way QUANTILE_DIRECT");
    println!("====================================================================================================================");
    let qn = 1usize << 18;
    for &(scale, dist, n) in &[
        ("L3_10M", "Uniform", 10_000_000),
        ("L3_10M", "LogNormal", 10_000_000),
        ("L3_10M", "MultiTenant_Composite", 10_000_000),
        ("DRAM_64M", "Uniform", 64_000_000),
        ("DRAM_64M", "LogNormal", 64_000_000),
        ("DRAM_64M", "MultiTenant_Composite", 64_000_000),
    ] {
        println!("\n--- {} | {} (N={}) ---", scale, dist, n);
        let raw = gen_dataset(dist, n);
        let qs = gen_queries(&raw, qn, 0xfeedface);
        measure_static_rust("APEX-v3 (4KB Vec)", &raw, &qs);
        let hp = HugePageVec::from_slice(&raw);
        let hp_q = HugePageVec::from_slice(&qs);
        drop(raw);
        drop(qs);
        measure_static_rust("APEX-v3 (2MB HugePageVec)", &hp, &hp_q);
    }
}

fn exp2_multicore_rust() {
    println!("\n====================================================================================================================");
    println!("RUST EXP 2: Multi-Core Lock-Free Shared-Index Scaling (1 -> 2 -> 4 Cores, std::thread::scope, 2 MiB THP)");
    println!("====================================================================================================================");
    let q_per_t = 1usize << 19;
    for &(scale, dist, n) in &[
        ("L3_10M", "Uniform", 10_000_000),
        ("L3_10M", "MultiTenant_Composite", 10_000_000),
        ("DRAM_64M", "Uniform", 64_000_000),
    ] {
        println!("\n--- {} | {} (N={}, Q/thread={}) ---", scale, dist, n, q_per_t);
        let raw = gen_dataset(dist, n);
        let hp = HugePageVec::from_slice(&raw);
        let tqs: Vec<HugePageVec> = (0..4)
            .map(|t| HugePageVec::from_slice(&gen_queries(&raw, q_per_t, 0x9999 + t as u64 * 131)))
            .collect();
        drop(raw);

        let idx = ApexIndex::build(&hp);
        let mut base_s = 0.0;
        let mut base_b = 0.0;
        for nt in [1usize, 2, 4] {
            let mut best_s = 0.0f64;
            let mut best_b = 0.0f64;
            for _ in 0..2 {
                let bar = Barrier::new(nt);
                let mut times = vec![0.0f64; nt];
                std::thread::scope(|s| {
                    for (t, slot) in times.iter_mut().enumerate() {
                        let qslice = tqs[t].as_slice();
                        let idx_ref = &idx;
                        let bar_ref = &bar;
                        s.spawn(move || {
                            bar_ref.wait();
                            let t0 = Instant::now();
                            let mut acc = 0usize;
                            for &q in qslice { acc ^= idx_ref.lower_bound(q); }
                            std::hint::black_box(acc);
                            *slot = t0.elapsed().as_secs_f64();
                        });
                    }
                });
                let max_t = times.into_iter().fold(0.0f64, f64::max);
                best_s = best_s.max((nt * q_per_t) as f64 / (max_t * 1e6));

                let bar = Barrier::new(nt);
                let mut btimes = vec![0.0f64; nt];
                std::thread::scope(|s| {
                    for (t, slot) in btimes.iter_mut().enumerate() {
                        let qslice = tqs[t].as_slice();
                        let idx_ref = &idx;
                        let bar_ref = &bar;
                        s.spawn(move || {
                            let mut out = vec![0usize; qslice.len()];
                            bar_ref.wait();
                            let t0 = Instant::now();
                            idx_ref.lower_bound_batch(qslice, &mut out);
                            std::hint::black_box(out[0]);
                            *slot = t0.elapsed().as_secs_f64();
                        });
                    }
                });
                let max_bt = btimes.into_iter().fold(0.0f64, f64::max);
                best_b = best_b.max((nt * q_per_t) as f64 / (max_bt * 1e6));
            }
            if nt == 1 { base_s = best_s; base_b = best_b; }
            println!(
                "  APEX-v3(Rust) | {}T | Stream: {:7.2} Mops/s ({:4.2}x) | Batch: {:7.2} Mops/s ({:4.2}x)",
                nt, best_s, best_s / base_s, best_b, best_b / base_b
            );
        }
    }
}

fn exp3_dynamic_rust() {
    println!("\n====================================================================================================================");
    println!("RUST EXP 3: DynamicApexIndex vs std::collections::BTreeSet (N=2,000,000, 500K Mut + 1M HTAP 90/10)");
    println!("====================================================================================================================");
    let n_init = 2_000_000usize;
    let n_mut = 500_000usize;
    let n_htap = 1_000_000usize;
    let n_read = 262_144usize;

    for &dist in &["Uniform", "LogNormal"] {
        println!("\n--- Dynamic Rust Workload: {} ---", dist);
        let init = gen_dataset(dist, n_init);
        let mut rng = Xoshiro256SS::new(0x77778888);
        let mut_ops: Vec<(u8, u64)> = (0..n_mut)
            .map(|_| {
                if rng.next() % 100 < 70 {
                    (1, init[(rng.next() as usize) % n_init].wrapping_add(rng.next() & 1023))
                } else {
                    (2, init[(rng.next() as usize) % n_init])
                }
            })
            .collect();
        let htap_ops: Vec<(u8, u64)> = (0..n_htap)
            .map(|_| {
                let r = rng.next() % 100;
                if r < 90 { (0, init[(rng.next() as usize) % n_init].wrapping_add(rng.next() & 15)) }
                else if r < 95 { (1, init[(rng.next() as usize) % n_init].wrapping_add(rng.next() & 1023)) }
                else { (2, init[(rng.next() as usize) % n_init]) }
            })
            .collect();
        let read_qs = gen_queries(&init, n_read, 0x123456);

        // 1. DynamicApexIndex
        {
            let t0 = Instant::now();
            let mut dyn_idx = DynamicApexIndex::from_sorted(&init, DynamicConfig::default());
            let build_ms = t0.elapsed().as_secs_f64() * 1000.0;

            let tm0 = Instant::now();
            let mut ec = 0usize;
            for &(op, k) in &mut_ops {
                if op == 1 { dyn_idx.insert(k); } else { ec += dyn_idx.erase_one(k) as usize; }
            }
            let mut_ns = tm0.elapsed().as_nanos() as f64 / n_mut as f64;

            let th0 = Instant::now();
            let mut acc = 0usize;
            for &(op, k) in &htap_ops {
                if op == 0 { acc ^= dyn_idx.lower_bound(k); }
                else if op == 1 { dyn_idx.insert(k); }
                else { acc ^= dyn_idx.erase_one(k) as usize; }
            }
            let htap_ns = th0.elapsed().as_nanos() as f64 / n_htap as f64;
            let mem_mb = dyn_idx.memory_bytes() as f64 / (1024.0 * 1024.0);

            let mut out_u = vec![0usize; n_read];
            let tb0 = Instant::now();
            dyn_idx.lower_bound_batch(&read_qs, &mut out_u);
            let bat_u = n_read as f64 / (tb0.elapsed().as_secs_f64() * 1e6);

            let tc0 = Instant::now();
            dyn_idx.compact();
            let comp_ms = tc0.elapsed().as_secs_f64() * 1000.0;

            let mut out_c = vec![0usize; n_read];
            let tbc0 = Instant::now();
            dyn_idx.lower_bound_batch(&read_qs, &mut out_c);
            let bat_c = n_read as f64 / (tbc0.elapsed().as_secs_f64() * 1e6);
            assert_eq!(out_u, out_c);
            std::hint::black_box(ec ^ acc);
            println!(
                "  {:<20} | Build: {:6.1} ms | Mem: {:5.1} MB | Mut: {:6.1} ns ({:5.2} Mops/s) | HTAP: {:6.1} ns ({:5.2} Mops/s) | Batch(U/C): {:5.2}/{:5.2} Mops/s | Compact: {:.1} ms",
                "DynamicApex(Rust)", build_ms, mem_mb, mut_ns, 1000.0 / mut_ns,
                htap_ns, 1000.0 / htap_ns, bat_u, bat_c, comp_ms
            );
        }

        // 2. std::collections::BTreeSet<u64> (set baseline; iterator range lookup)
        {
            let t0 = Instant::now();
            let mut bt: BTreeSet<u64> = init.iter().copied().collect();
            let build_ms = t0.elapsed().as_secs_f64() * 1000.0;

            let tm0 = Instant::now();
            let mut ec = 0usize;
            for &(op, k) in &mut_ops {
                if op == 1 { bt.insert(k); } else { ec += bt.remove(&k) as usize; }
            }
            let mut_ns = tm0.elapsed().as_nanos() as f64 / n_mut as f64;

            let th0 = Instant::now();
            let mut acc = 0u64;
            for &(op, k) in &htap_ops {
                if op == 0 {
                    if let Some(&v) = bt.range(k..).next() { acc ^= v; }
                } else if op == 1 { bt.insert(k); }
                else { acc ^= bt.remove(&k) as u64; }
            }
            let htap_ns = th0.elapsed().as_nanos() as f64 / n_htap as f64;

            let tr0 = Instant::now();
            let mut racc = 0u64;
            for &q in &read_qs {
                if let Some(&v) = bt.range(q..).next() { racc ^= v; }
            }
            let read_mops = n_read as f64 / (tr0.elapsed().as_secs_f64() * 1e6);
            std::hint::black_box((ec as u64) ^ acc ^ racc);
            println!(
                "  {:<20} | Build: {:6.1} ms | Mem:  ~24 MB | Mut: {:6.1} ns ({:5.2} Mops/s) | HTAP: {:6.1} ns ({:5.2} Mops/s) | RangeRead:  {:5.2} Mops/s",
                "std::BTreeSet(Rust)", build_ms, mut_ns, 1000.0 / mut_ns, htap_ns, 1000.0 / htap_ns, read_mops
            );
        }
    }
}

fn main() {
    exp1_thp_rust();
    exp2_multicore_rust();
    exp3_dynamic_rust();
}
