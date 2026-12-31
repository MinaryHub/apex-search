use apex_search::ApexIndex;
use std::alloc::{alloc, dealloc, Layout};
use std::time::Instant;

#[cfg(target_arch = "x86_64")]
use core::arch::x86_64::*;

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
        "Pareto" => {
            let inv_a = 1.0 / 1.15;
            let max_v = ((1u64 << 62) - 1) as f64;
            for x in &mut a {
                let u = rng.next_u01().max(1e-18);
                *x = (u.powf(-inv_a) * 1024.0).clamp(1.0, max_v) as u64;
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
        "StepPlateau_Duplicates" => {
            let mut cur = 100_000u64;
            let mut i = 0;
            while i < n {
                let u = rng.next_u01().max(1e-9);
                let run_len = (u.powf(-0.85) as usize).clamp(1, 32_768);
                let end = (i + run_len).min(n);
                for j in i..end { a[j] = cur; }
                i = end;
                let gap_exp = (rng.next() & 31) % 28 + 1;
                cur += 1 + (rng.next() & ((1u64 << gap_exp) - 1));
            }
        }
        _ => panic!("unknown dataset"),
    }
    a
}

fn gen_queries(data: &[u64], qn: usize) -> Vec<u64> {
    let mut rng = Xoshiro256SS::new(0xfeedfacecafebeef);
    let n = data.len();
    let min_k = data[0];
    let max_k = data[n - 1];
    let mut q = vec![0u64; qn];
    for slot in &mut q {
        let kind = (rng.next() % 100) as u32;
        let idx = (rng.next() as usize) % n;
        *slot = if kind < 50 {
            data[idx]
        } else if kind < 98 {
            let lo = data[idx];
            let hi = if idx + 1 < n { data[idx + 1] } else { max_k };
            if hi > lo + 1 { lo + 1 + (rng.next() % (hi - lo - 1)) } else { lo.saturating_sub(1) }
        } else if kind == 98 {
            min_k.saturating_sub(1)
        } else {
            max_k.saturating_add(1)
        };
    }
    q
}

// Rust Branchless Shar Binary Search
#[inline(always)]
fn shar_lower_bound(data: &[u64], key: u64) -> usize {
    let n = data.len();
    if n == 0 { return 0; }
    let mut base = 0usize;
    let mut len = n;
    unsafe {
        let dp = data.as_ptr();
        while len > 1 {
            let half = len >> 1;
            #[cfg(target_arch = "x86_64")]
            {
                _mm_prefetch(dp.add(base + half + (half >> 1)) as *const i8, _MM_HINT_NTA);
                _mm_prefetch(dp.add(base + (half >> 1)) as *const i8, _MM_HINT_NTA);
            }
            if *dp.add(base + half) < key {
                base += half;
            }
            len -= half;
        }
        base + (*dp.add(base) < key) as usize
    }
}

fn shar_batch(data: &[u64], keys: &[u64], out: &mut [usize]) {
    const P: usize = 16;
    let n = data.len();
    let dp = data.as_ptr();
    let mut i = 0;
    unsafe {
        while i + P <= keys.len() {
            let mut bases = [0usize; P];
            let mut ks = [0u64; P];
            for p in 0..P { ks[p] = *keys.get_unchecked(i + p); }
            let mut len = n;
            while len > 1 {
                let half = len >> 1;
                #[cfg(target_arch = "x86_64")]
                for p in 0..P {
                    _mm_prefetch(dp.add(bases[p] + half) as *const i8, _MM_HINT_T0);
                }
                for p in 0..P {
                    if *dp.add(bases[p] + half) < ks[p] {
                        bases[p] += half;
                    }
                }
                len -= half;
            }
            for p in 0..P {
                *out.get_unchecked_mut(i + p) = bases[p] + (*dp.add(bases[p]) < ks[p]) as usize;
            }
            i += P;
        }
    }
    while i < keys.len() {
        out[i] = shar_lower_bound(data, keys[i]);
        i += 1;
    }
}

// Rust 16-way AVX-512 S-Tree
struct RustSTree<'a> {
    data: &'a [u64],
    max_key: u64,
    levels: Vec<(*mut u64, usize, Layout)>,
}

impl<'a> Drop for RustSTree<'a> {
    fn drop(&mut self) {
        for &(ptr, _, layout) in &self.levels {
            unsafe { dealloc(ptr as *mut u8, layout); }
        }
    }
}

impl<'a> RustSTree<'a> {
    const B: usize = 16;
    fn build(data: &'a [u64]) -> Self {
        let n = data.len();
        let max_key = if n > 0 { data[n - 1] } else { 0 };
        let mut bottom_up = Vec::new();
        let mut cur_children = (n + Self::B - 1) / Self::B;
        let mut child_span = Self::B;
        while cur_children > 1 {
            let num_nodes = (cur_children + Self::B - 1) / Self::B;
            let len = num_nodes * Self::B;
            let bytes = ((len * 8) + 63) & !63;
            let layout = Layout::from_size_align(bytes, 64).unwrap();
            let ptr = unsafe { alloc(layout) as *mut u64 };
            unsafe {
                for node in 0..num_nodes {
                    for slot in 0..Self::B {
                        let start_elem = (node * Self::B + slot) * child_span;
                        let val = if start_elem >= n {
                            u64::MAX
                        } else {
                            data[(start_elem + child_span - 1).min(n - 1)]
                        };
                        ptr.add(node * Self::B + slot).write(val);
                    }
                }
            }
            bottom_up.push((ptr, len, layout));
            cur_children = num_nodes;
            child_span *= Self::B;
        }
        bottom_up.reverse();
        Self { data, max_key, levels: bottom_up }
    }

    #[inline(always)]
    unsafe fn node_lt_16(ptr: *const u64, key: u64) -> usize {
        #[cfg(all(target_arch = "x86_64", target_feature = "avx512f", target_feature = "avx512vl"))]
        {
            let vk = _mm512_set1_epi64(key as i64);
            let v0 = _mm512_loadu_si512(ptr as *const __m512i);
            let v1 = _mm512_loadu_si512(ptr.add(8) as *const __m512i);
            let m0 = _mm512_cmplt_epu64_mask(v0, vk) as u32;
            let m1 = _mm512_cmplt_epu64_mask(v1, vk) as u32;
            (m0 | (m1 << 8)).count_ones() as usize
        }
        #[cfg(not(all(target_arch = "x86_64", target_feature = "avx512f", target_feature = "avx512vl")))]
        {
            let mut c = 0;
            for i in 0..16 { c += (*ptr.add(i) < key) as usize; }
            c
        }
    }

    #[inline(always)]
    fn lower_bound(&self, key: u64) -> usize {
        let n = self.data.len();
        if n == 0 || key > self.max_key { return n; }
        let mut idx = 0usize;
        unsafe {
            for &(lptr, _, _) in &self.levels {
                idx = idx * Self::B + Self::node_lt_16(lptr.add(idx * Self::B), key);
            }
            let start = idx * Self::B;
            if start + Self::B <= n {
                start + Self::node_lt_16(self.data.as_ptr().add(start), key)
            } else {
                let mut c = 0;
                for i in start..n { c += (self.data[i] < key) as usize; }
                start + c
            }
        }
    }

    fn lower_bound_batch(&self, keys: &[u64], out: &mut [usize]) {
        const P: usize = 16;
        let n = self.data.len();
        let dp = self.data.as_ptr();
        let mut i = 0;
        unsafe {
            while i + P <= keys.len() {
                let mut idxs = [0usize; P];
                let mut qk = [0u64; P];
                for p in 0..P { qk[p] = *keys.get_unchecked(i + p); }
                for (lvl_i, &(lptr, _, _)) in self.levels.iter().enumerate() {
                    #[cfg(target_arch = "x86_64")]
                    if lvl_i > 0 {
                        for p in 0..P {
                            let addr = lptr.add(idxs[p] * Self::B);
                            _mm_prefetch(addr as *const i8, _MM_HINT_T0);
                            _mm_prefetch(addr.add(8) as *const i8, _MM_HINT_T0);
                        }
                    }
                    for p in 0..P {
                        let ck = qk[p].min(self.max_key);
                        idxs[p] = idxs[p] * Self::B + Self::node_lt_16(lptr.add(idxs[p] * Self::B), ck);
                    }
                }
                #[cfg(target_arch = "x86_64")]
                for p in 0..P {
                    let st = idxs[p] * Self::B;
                    if st < n {
                        _mm_prefetch(dp.add(st) as *const i8, _MM_HINT_T0);
                        if st + 8 < n { _mm_prefetch(dp.add(st + 8) as *const i8, _MM_HINT_T0); }
                    }
                }
                for p in 0..P {
                    if qk[p] > self.max_key {
                        *out.get_unchecked_mut(i + p) = n;
                    } else {
                        let st = idxs[p] * Self::B;
                        *out.get_unchecked_mut(i + p) = if st + Self::B <= n {
                            st + Self::node_lt_16(dp.add(st), qk[p])
                        } else {
                            let mut c = 0;
                            for j in st..n { c += (*dp.add(j) < qk[p]) as usize; }
                            st + c
                        };
                    }
                }
                i += P;
            }
        }
        while i < keys.len() {
            out[i] = self.lower_bound(keys[i]);
            i += 1;
        }
    }

    fn memory_bytes(&self) -> usize {
        std::mem::size_of::<Self>() + self.levels.iter().map(|&(_, l, _)| l * 8).sum::<usize>()
    }
}

fn bench_algo<FS, FB>(
    name: &str,
    extra: &str,
    build_ms: f64,
    mem_bytes: usize,
    raw_bytes: usize,
    queries: &[u64],
    truth: &[usize],
    batch_out: &mut [usize],
    single_fn: FS,
    batch_fn: FB,
) where
    FS: Fn(u64) -> usize,
    FB: Fn(&[u64], &mut [usize]),
{
    let qn = queries.len();
    let q_mask = qn - 1;

    // 100% Verification
    batch_fn(queries, batch_out);
    for i in 0..qn {
        assert_eq!(batch_out[i], truth[i], "Rust verify fail for {name} at {i}");
    }
    for i in (0..qn).step_by(19) {
        assert_eq!(single_fn(queries[i]), truth[i], "Rust single verify fail for {name} at {i}");
    }

    // Serial Dependent Latency
    let mut best_serial = f64::MAX;
    for rep in 0..3 {
        let mut prev = rep;
        let t0 = Instant::now();
        for i in 0..qn {
            let q = unsafe { *queries.get_unchecked((i ^ (prev & q_mask)) & q_mask) };
            prev = single_fn(q);
        }
        std::hint::black_box(prev);
        let ns = t0.elapsed().as_nanos() as f64 / qn as f64;
        if ns < best_serial { best_serial = ns; }
    }

    // Independent Stream Latency
    let mut best_stream = f64::MAX;
    for _ in 0..3 {
        let mut acc = 0usize;
        let t0 = Instant::now();
        for &q in queries {
            acc ^= single_fn(q);
        }
        std::hint::black_box(acc);
        let ns = t0.elapsed().as_nanos() as f64 / qn as f64;
        if ns < best_stream { best_stream = ns; }
    }

    // MLP Batch Throughput
    let mut best_batch = f64::MAX;
    for _ in 0..3 {
        let t0 = Instant::now();
        batch_fn(queries, batch_out);
        std::hint::black_box(batch_out[0]);
        let ns = t0.elapsed().as_nanos() as f64 / qn as f64;
        if ns < best_batch { best_batch = ns; }
    }

    let mops = 1000.0 / best_batch;
    let mem_mb = mem_bytes as f64 / (1024.0 * 1024.0);
    let mem_pct = (mem_bytes as f64 / raw_bytes as f64) * 100.0;
    println!(
        "  {:<18} | Serial: {:6.2} ns | Stream: {:6.2} ns | Batch: {:6.2} ns ({:6.2} Mops/s) | Build: {:7.1} ms | Mem: {:6.2} MB ({:5.2}%) {}",
        name, best_serial, best_stream, best_batch, mops, build_ms, mem_mb, mem_pct, extra
    );
}

fn run_case(scale: &str, dist: &str, n: usize, qn: usize) {
    println!("\n====================================================================================================================");
    println!("Rust Benchmark | Scale: {:<8} | Dataset: {:<24} | N = {} ({:.1} MB) | Q = {}",
             scale, dist, n, (n * 8) as f64 / (1024.0 * 1024.0), qn);
    println!("--------------------------------------------------------------------------------------------------------------------");
    let data = gen_dataset(dist, n);
    let queries = gen_queries(&data, qn);
    let truth: Vec<usize> = queries.iter().map(|&q| data.partition_point(|&x| x < q)).collect();
    let mut batch_out = vec![0usize; qn];
    let raw_bytes = n * 8;

    // 1. APEX-Search (Rust)
    {
        let t0 = Instant::now();
        let idx = ApexIndex::build(&data);
        let build_ms = t0.elapsed().as_secs_f64() * 1000.0;
        let extra = format!("{}|S={}|W={}", idx.router_mode_name(), idx.num_segments(), idx.window_size());
        bench_algo(
            "APEX-Search(Rust)", &extra, build_ms, idx.memory_bytes(), raw_bytes,
            &queries, &truth, &mut batch_out,
            |k| idx.lower_bound(k),
            |ks, o| idx.lower_bound_batch(ks, o),
        );
    }

    // 2. slice::partition_point
    bench_algo(
        "partition_point", "", 0.0, 0, raw_bytes,
        &queries, &truth, &mut batch_out,
        |k| data.partition_point(|&x| x < k),
        |ks, o| for (i, &k) in ks.iter().enumerate() { o[i] = data.partition_point(|&x| x < k); },
    );

    // 3. BranchlessShar (Rust)
    bench_algo(
        "BranchlessShar", "", 0.0, 0, raw_bytes,
        &queries, &truth, &mut batch_out,
        |k| shar_lower_bound(&data, k),
        |ks, o| shar_batch(&data, ks, o),
    );

    // 4. STreeAVX512 (Rust)
    {
        let t0 = Instant::now();
        let stree = RustSTree::build(&data);
        let build_ms = t0.elapsed().as_secs_f64() * 1000.0;
        bench_algo(
            "STreeAVX512(Rust)", "", build_ms, stree.memory_bytes(), raw_bytes,
            &queries, &truth, &mut batch_out,
            |k| stree.lower_bound(k),
            |ks, o| stree.lower_bound_batch(ks, o),
        );
    }
}

fn main() {
    let q_l3 = 1usize << 19;   // 524,288 queries
    let q_dram = 1usize << 18; // 262,144 queries
    for &dist in &["Uniform", "LogNormal", "Pareto", "MultiTenant_Composite", "StepPlateau_Duplicates"] {
        run_case("L3_10M", dist, 10_000_000, q_l3);
    }
    for &dist in &["Uniform", "Pareto", "MultiTenant_Composite"] {
        run_case("DRAM_64M", dist, 64_000_000, q_dram);
    }
}
