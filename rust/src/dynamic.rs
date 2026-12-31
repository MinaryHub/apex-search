//! # DynamicApexIndex (3-Tier Algebraic Rank-Decomposed LSM + L1 SIMD Delta Index)
//!
//! Supports `insert(key)`, `erase_one(key) -> bool`, exact dynamic order-statistic
//! `lower_bound(key) -> usize`, `upper_bound(key) -> usize`, `contains(key)`,
//! `lower_bound_batch`, and `compact()` into a 2 MiB Transparent HugePage L2 base.

use crate::{count_lt_u64_64, ApexIndex, HugePageVec};

// ============================================================================
// L1d-Resident SIMD-Accelerated Sorted Micro-Buffer (up to 4096 u64 keys)
// ============================================================================

#[repr(C, align(64))]
struct AlignedBlockMax([u64; 64]);

pub struct SimdSortedBuf {
    block_max: AlignedBlockMax,
    keys: Vec<u64>, // length = cap + 64, padded with u64::MAX
    len: usize,
    cap: usize,
}

impl SimdSortedBuf {
    pub fn new(cap: usize) -> Self {
        assert!(cap >= 64 && cap <= 4096 && cap % 64 == 0);
        Self {
            block_max: AlignedBlockMax([u64::MAX; 64]),
            keys: vec![u64::MAX; cap + 64],
            len: 0,
            cap,
        }
    }

    #[inline(always)]
    pub fn len(&self) -> usize { self.len }
    #[inline(always)]
    pub fn is_empty(&self) -> bool { self.len == 0 }
    #[inline(always)]
    pub fn is_full(&self) -> bool { self.len >= self.cap }
    #[inline(always)]
    pub fn as_slice(&self) -> &[u64] { &self.keys[..self.len] }

    pub fn clear(&mut self) {
        if self.len == 0 { return; }
        let clear_n = (self.len + 63) & !63;
        self.keys[..clear_n].fill(u64::MAX);
        self.block_max.0[..(clear_n >> 6)].fill(u64::MAX);
        self.len = 0;
    }

    #[inline(always)]
    pub fn lower_bound(&self, key: u64) -> usize {
        if self.len == 0 { return 0; }
        unsafe {
            if self.len <= 64 {
                return count_lt_u64_64(self.keys.as_ptr(), key) as usize;
            }
            let last_blk = (self.len - 1) >> 6;
            let blk = (count_lt_u64_64(self.block_max.0.as_ptr(), key) as usize).min(last_blk);
            (blk << 6) + count_lt_u64_64(self.keys.as_ptr().add(blk << 6), key) as usize
        }
    }

    #[inline(always)]
    pub fn upper_bound(&self, key: u64) -> usize {
        if self.len == 0 { return 0; }
        if key == u64::MAX { return self.len; }
        self.lower_bound(key + 1)
    }

    #[inline(always)]
    pub fn contains(&self, key: u64) -> bool {
        if self.len == 0 { return false; }
        let p = self.lower_bound(key);
        p < self.len && self.keys[p] == key
    }

    #[inline(always)]
    pub fn count(&self, key: u64) -> usize {
        if self.len == 0 { return 0; }
        let lo = self.lower_bound(key);
        if lo >= self.len || self.keys[lo] != key { return 0; }
        self.upper_bound(key) - lo
    }

    #[inline]
    pub fn insert(&mut self, key: u64) {
        debug_assert!(self.len < self.cap);
        let pos = self.upper_bound(key);
        if pos < self.len {
            self.keys.copy_within(pos..self.len, pos + 1);
        }
        self.keys[pos] = key;
        self.len += 1;
        let last_blk = (self.len - 1) >> 6;
        for b in (pos >> 6)..last_blk {
            self.block_max.0[b] = self.keys[(b << 6) + 63];
        }
        self.block_max.0[last_blk] = self.keys[self.len - 1];
    }

    #[inline]
    pub fn erase_one(&mut self, key: u64) -> bool {
        if self.len == 0 { return false; }
        let pos = self.lower_bound(key);
        if pos >= self.len || self.keys[pos] != key { return false; }
        if pos + 1 < self.len {
            self.keys.copy_within((pos + 1)..self.len, pos);
        }
        self.len -= 1;
        self.keys[self.len] = u64::MAX;
        if self.len == 0 {
            self.block_max.0[0] = u64::MAX;
        } else {
            let last_blk = (self.len - 1) >> 6;
            for b in (pos >> 6)..last_blk {
                self.block_max.0[b] = self.keys[(b << 6) + 63];
            }
            self.block_max.0[last_blk] = self.keys[self.len - 1];
            if last_blk + 1 < 64 {
                self.block_max.0[last_blk + 1] = u64::MAX;
            }
        }
        true
    }

    pub fn memory_bytes(&self) -> usize {
        std::mem::size_of::<Self>() + self.keys.capacity() * 8
    }
}

// ============================================================================
// 3-Tier DynamicApexIndex
// ============================================================================

#[derive(Debug, Clone, Copy)]
pub struct DynamicConfig {
    pub l0_cap: usize,
    pub l1_compaction_min: usize,
    pub l1_ratio_denom: usize,
}

impl Default for DynamicConfig {
    fn default() -> Self {
        Self {
            l0_cap: 4096,
            l1_compaction_min: 65_536,
            l1_ratio_denom: 16,
        }
    }
}

#[derive(Debug, Clone, Copy, Default)]
pub struct DynamicStats {
    pub live_size: usize,
    pub l2_size: usize,
    pub l1_add_size: usize,
    pub l1_del_size: usize,
    pub l0_add_size: usize,
    pub l0_del_size: usize,
    pub l0_flushes: usize,
    pub compactions: usize,
    pub l0_cancels: usize,
}

pub struct DynamicApexIndex {
    cfg: DynamicConfig,
    // IMPORTANT: Indices declared BEFORE their owned backing buffers so Rust drops indices first!
    l2_idx: ApexIndex<'static>,
    l1_add_idx: ApexIndex<'static>,
    l1_del_idx: ApexIndex<'static>,

    l2_data: HugePageVec,
    l1_add_data: Box<[u64]>,
    l1_del_data: Box<[u64]>,

    l0_add: SimdSortedBuf,
    l0_del: SimdSortedBuf,

    live_size: usize,
    l0_flushes: usize,
    compactions: usize,
    l0_cancels: usize,
}

impl DynamicApexIndex {
    pub fn new(cfg: DynamicConfig) -> Self {
        Self {
            cfg,
            l2_idx: ApexIndex::build(&[]),
            l1_add_idx: ApexIndex::build(&[]),
            l1_del_idx: ApexIndex::build(&[]),
            l2_data: HugePageVec::empty(),
            l1_add_data: Box::new([]),
            l1_del_data: Box::new([]),
            l0_add: SimdSortedBuf::new(cfg.l0_cap),
            l0_del: SimdSortedBuf::new(cfg.l0_cap),
            live_size: 0,
            l0_flushes: 0,
            compactions: 0,
            l0_cancels: 0,
        }
    }

    pub fn from_sorted(sorted: &[u64], cfg: DynamicConfig) -> Self {
        let mut s = Self::new(cfg);
        s.l2_data = HugePageVec::from_slice(sorted);
        let static_slice: &'static [u64] = unsafe {
            std::slice::from_raw_parts(s.l2_data.as_ptr(), s.l2_data.len())
        };
        s.l2_idx = ApexIndex::build(static_slice);
        s.live_size = sorted.len();
        s
    }

    #[inline(always)]
    pub fn lower_bound(&self, key: u64) -> usize {
        let mut pos = self.l2_idx.lower_bound(key) + self.l0_add.lower_bound(key);
        if !self.l1_add_data.is_empty() {
            pos += self.l1_add_idx.lower_bound(key);
        }
        let mut neg = self.l0_del.lower_bound(key);
        if !self.l1_del_data.is_empty() {
            neg += self.l1_del_idx.lower_bound(key);
        }
        pos - neg
    }

    #[inline(always)]
    pub fn upper_bound(&self, key: u64) -> usize {
        let mut pos = self.l2_idx.upper_bound(key) + self.l0_add.upper_bound(key);
        if !self.l1_add_data.is_empty() {
            pos += self.l1_add_idx.upper_bound(key);
        }
        let mut neg = self.l0_del.upper_bound(key);
        if !self.l1_del_data.is_empty() {
            neg += self.l1_del_idx.upper_bound(key);
        }
        pos - neg
    }

    #[inline(always)]
    pub fn count(&self, key: u64) -> usize {
        self.upper_bound(key) - self.lower_bound(key)
    }

    #[inline(always)]
    pub fn contains(&self, key: u64) -> bool {
        let in_add = self.l0_add.contains(key)
            || self.l2_idx.contains(key)
            || (!self.l1_add_data.is_empty() && self.l1_add_idx.contains(key));
        if !in_add { return false; }
        if self.l0_del.is_empty() && self.l1_del_data.is_empty() { return true; }
        let in_del = self.l0_del.contains(key)
            || (!self.l1_del_data.is_empty() && self.l1_del_idx.contains(key));
        if !in_del { return true; }
        self.count(key) > 0
    }

    pub fn lower_bound_batch(&self, keys: &[u64], out: &mut [usize]) {
        assert_eq!(keys.len(), out.len());
        if keys.is_empty() { return; }

        if !self.l2_data.is_empty() {
            self.l2_idx.lower_bound_batch(keys, out);
        } else {
            out.fill(0);
        }

        if self.l0_add.is_empty() && self.l0_del.is_empty()
            && self.l1_add_data.is_empty() && self.l1_del_data.is_empty() {
            return;
        }

        const CHUNK: usize = 1024;
        let mut tmp = [0usize; CHUNK];
        if !self.l1_add_data.is_empty() {
            for (ck, co) in keys.chunks(CHUNK).zip(out.chunks_mut(CHUNK)) {
                self.l1_add_idx.lower_bound_batch(ck, &mut tmp[..ck.len()]);
                for i in 0..ck.len() { co[i] += tmp[i]; }
            }
        }
        if !self.l1_del_data.is_empty() {
            for (ck, co) in keys.chunks(CHUNK).zip(out.chunks_mut(CHUNK)) {
                self.l1_del_idx.lower_bound_batch(ck, &mut tmp[..ck.len()]);
                for i in 0..ck.len() { co[i] -= tmp[i]; }
            }
        }
        let ha = !self.l0_add.is_empty();
        let hd = !self.l0_del.is_empty();
        if ha && hd {
            for i in 0..keys.len() {
                out[i] += self.l0_add.lower_bound(keys[i]);
                out[i] -= self.l0_del.lower_bound(keys[i]);
            }
        } else if ha {
            for i in 0..keys.len() { out[i] += self.l0_add.lower_bound(keys[i]); }
        } else if hd {
            for i in 0..keys.len() { out[i] -= self.l0_del.lower_bound(keys[i]); }
        }
    }

    pub fn insert(&mut self, key: u64) {
        if !self.l0_del.is_empty() && self.l0_del.erase_one(key) {
            self.live_size += 1;
            self.l0_cancels += 1;
            return;
        }
        self.l0_add.insert(key);
        self.live_size += 1;
        if self.l0_add.is_full() {
            self.flush_l0_add();
            self.maybe_compact();
        }
    }

    #[inline(always)]
    fn count_in_tier(data: &[u64], idx: &ApexIndex<'_>, key: u64) -> usize {
        let n = data.len();
        if n == 0 { return 0; }
        let lo = idx.lower_bound(key);
        if lo >= n || data[lo] != key { return 0; }
        if lo + 1 >= n || data[lo + 1] != key { return 1; }
        idx.upper_bound(key) - lo
    }

    pub fn erase_one(&mut self, key: u64) -> bool {
        if self.live_size == 0 { return false; }
        if !self.l0_add.is_empty() && self.l0_add.erase_one(key) {
            self.live_size -= 1;
            self.l0_cancels += 1;
            return true;
        }
        let mut avail = Self::count_in_tier(&self.l2_data, &self.l2_idx, key);
        if !self.l1_add_data.is_empty() {
            avail += Self::count_in_tier(&self.l1_add_data, &self.l1_add_idx, key);
        }
        if avail == 0 { return false; }

        let mut deleted = self.l0_del.count(key);
        if !self.l1_del_data.is_empty() {
            deleted += Self::count_in_tier(&self.l1_del_data, &self.l1_del_idx, key);
        }
        if deleted >= avail { return false; }

        self.l0_del.insert(key);
        self.live_size -= 1;
        if self.l0_del.is_full() {
            self.flush_l0_del();
            self.maybe_compact();
        }
        true
    }

    fn merge_sorted(a: &[u64], b: &[u64]) -> Box<[u64]> {
        let mut out = Vec::with_capacity(a.len() + b.len());
        let (mut i, mut j) = (0, 0);
        while i < a.len() && j < b.len() {
            if a[i] <= b[j] { out.push(a[i]); i += 1; }
            else { out.push(b[j]); j += 1; }
        }
        out.extend_from_slice(&a[i..]);
        out.extend_from_slice(&b[j..]);
        out.into_boxed_slice()
    }

    fn flush_l0_add(&mut self) {
        let merged = Self::merge_sorted(&self.l1_add_data, self.l0_add.as_slice());
        self.l1_add_idx = ApexIndex::build(&[]);
        self.l1_add_data = merged;
        let s: &'static [u64] = unsafe {
            std::slice::from_raw_parts(self.l1_add_data.as_ptr(), self.l1_add_data.len())
        };
        self.l1_add_idx = ApexIndex::build(s);
        self.l0_add.clear();
        self.l0_flushes += 1;
    }

    fn flush_l0_del(&mut self) {
        let merged = Self::merge_sorted(&self.l1_del_data, self.l0_del.as_slice());
        self.l1_del_idx = ApexIndex::build(&[]);
        self.l1_del_data = merged;
        let s: &'static [u64] = unsafe {
            std::slice::from_raw_parts(self.l1_del_data.as_ptr(), self.l1_del_data.len())
        };
        self.l1_del_idx = ApexIndex::build(s);
        self.l0_del.clear();
        self.l0_flushes += 1;
    }

    fn maybe_compact(&mut self) {
        let threshold = self.cfg.l1_compaction_min.max(
            if self.cfg.l1_ratio_denom > 0 { self.l2_data.len() / self.cfg.l1_ratio_denom } else { 0 }
        );
        if self.l1_add_data.len() + self.l1_del_data.len() >= threshold {
            self.compact();
        }
    }

    pub fn compact(&mut self) {
        if self.l0_add.is_empty() && self.l0_del.is_empty()
            && self.l1_add_data.is_empty() && self.l1_del_data.is_empty() {
            return;
        }

        let mut new_l2 = HugePageVec::alloc_uninit(self.live_size);
        let dst = new_l2.as_mut_slice();
        let mut out_pos = 0usize;

        let a_slices: [&[u64]; 3] = [
            self.l2_data.as_slice(),
            &self.l1_add_data,
            self.l0_add.as_slice(),
        ];
        let mut ai = [0usize; 3];
        let d_slices: [&[u64]; 2] = [&self.l1_del_data, self.l0_del.as_slice()];
        let mut di = [0usize; 2];

        loop {
            let mut best: Option<(usize, u64)> = None;
            for k in 0..3 {
                if ai[k] < a_slices[k].len() {
                    let v = a_slices[k][ai[k]];
                    if best.map_or(true, |(_, bv)| v < bv) {
                        best = Some((k, v));
                    }
                }
            }
            let (bk, val) = match best {
                Some(x) => x,
                None => break,
            };
            ai[bk] += 1;

            let next_del = match (di[0] < d_slices[0].len(), di[1] < d_slices[1].len()) {
                (false, false) => None,
                (true, false) => Some((0usize, d_slices[0][di[0]])),
                (false, true) => Some((1usize, d_slices[1][di[1]])),
                (true, true) => {
                    let v0 = d_slices[0][di[0]];
                    let v1 = d_slices[1][di[1]];
                    if v0 <= v1 { Some((0, v0)) } else { Some((1, v1)) }
                }
            };

            if let Some((dk, dv)) = next_del {
                if dv == val {
                    di[dk] += 1;
                    continue;
                }
                debug_assert!(val < dv);
            }
            dst[out_pos] = val;
            out_pos += 1;
        }

        assert_eq!(di[0], d_slices[0].len());
        assert_eq!(di[1], d_slices[1].len());
        assert_eq!(out_pos, self.live_size);

        self.l0_add.clear();
        self.l0_del.clear();
        self.l1_add_idx = ApexIndex::build(&[]);
        self.l1_del_idx = ApexIndex::build(&[]);
        self.l1_add_data = Box::new([]);
        self.l1_del_data = Box::new([]);

        self.l2_idx = ApexIndex::build(&[]);
        self.l2_data = new_l2;
        let s: &'static [u64] = unsafe {
            std::slice::from_raw_parts(self.l2_data.as_ptr(), self.l2_data.len())
        };
        self.l2_idx = ApexIndex::build(s);
        self.compactions += 1;
    }

    pub fn len(&self) -> usize { self.live_size }
    pub fn is_empty(&self) -> bool { self.live_size == 0 }

    pub fn memory_bytes(&self) -> usize {
        std::mem::size_of::<Self>()
            + self.l2_data.bytes() + self.l2_idx.memory_bytes()
            + self.l1_add_data.len() * 8 + self.l1_add_idx.memory_bytes()
            + self.l1_del_data.len() * 8 + self.l1_del_idx.memory_bytes()
            + self.l0_add.memory_bytes() + self.l0_del.memory_bytes()
    }

    pub fn stats(&self) -> DynamicStats {
        DynamicStats {
            live_size: self.live_size,
            l2_size: self.l2_data.len(),
            l1_add_size: self.l1_add_data.len(),
            l1_del_size: self.l1_del_data.len(),
            l0_add_size: self.l0_add.len(),
            l0_del_size: self.l0_del.len(),
            l0_flushes: self.l0_flushes,
            compactions: self.compactions,
            l0_cancels: self.l0_cancels,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Sm64(u64);
    impl Sm64 {
        fn next(&mut self) -> u64 {
            self.0 = self.0.wrapping_add(0x9e3779b97f4a7c15);
            let mut z = self.0;
            z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
            z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
            z ^ (z >> 31)
        }
    }

    #[test]
    fn test_dynamic_apex_fuzz_rust() {
        let mut rng = Sm64(0x20261231);
        let cfg = DynamicConfig {
            l0_cap: 128,
            l1_compaction_min: 384,
            l1_ratio_denom: 6,
        };
        let mut ref_v: Vec<u64> = (0..3000).map(|_| rng.next() % 4000).collect();
        ref_v.sort_unstable();
        let mut dyn_idx = DynamicApexIndex::from_sorted(&ref_v, cfg);

        let mut pool = vec![0u64, 1, 2, u64::MAX - 1, u64::MAX];
        for _ in 0..800 { pool.push(rng.next() % 5000); }

        for step in 0..4000 {
            let act = rng.next() % 100;
            if act < 60 || ref_v.is_empty() {
                let v = pool[(rng.next() as usize) % pool.len()];
                dyn_idx.insert(v);
                let p = ref_v.partition_point(|&x| x <= v);
                ref_v.insert(p, v);
            } else if act < 90 {
                let v = ref_v[(rng.next() as usize) % ref_v.len()];
                assert!(dyn_idx.erase_one(v));
                let p = ref_v.partition_point(|&x| x < v);
                ref_v.remove(p);
            } else {
                let v = pool[(rng.next() as usize) % pool.len()];
                let p = ref_v.partition_point(|&x| x < v);
                let exists = p < ref_v.len() && ref_v[p] == v;
                assert_eq!(dyn_idx.erase_one(v), exists);
                if exists { ref_v.remove(p); }
            }

            if (step + 1) % 500 == 0 {
                assert_eq!(dyn_idx.len(), ref_v.len());
                let qs: Vec<u64> = (0..200).map(|_| pool[(rng.next() as usize) % pool.len()]).collect();
                let mut bout = vec![0usize; qs.len()];
                dyn_idx.lower_bound_batch(&qs, &mut bout);
                for (i, &q) in qs.iter().enumerate() {
                    let elb = ref_v.partition_point(|&x| x < q);
                    let eub = ref_v.partition_point(|&x| x <= q);
                    assert_eq!(dyn_idx.lower_bound(q), elb);
                    assert_eq!(dyn_idx.upper_bound(q), eub);
                    assert_eq!(bout[i], elb);
                    assert_eq!(dyn_idx.contains(q), elb < ref_v.len() && ref_v[elb] == q);
                }
            }
        }
        dyn_idx.compact();
        assert_eq!(dyn_idx.len(), ref_v.len());
        let st = dyn_idx.stats();
        assert!(st.l0_flushes >= 10 && st.compactions >= 2);
    }
}
