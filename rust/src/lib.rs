//! # APEX-Search v1.1.0 (Gen-3 Rust Native Engine)
//!
//! Adaptive Piecewise Entropy-Routed Vector Search (`ApexIndex` & `dynamic::DynamicApexIndex`):
//! - Polymorphic build-time cost-selected hardware router (`DIRECT_SIMD`, `FLAT_AFFINE`,
//!   `FLAT_LOG`, 16-way `QUANTILE_DIRECT` 25.1 KiB L1-pinned zero-indirection, and `QUANTILE_ZOOM`)
//! - Streaming single-pass Atomic-Step Shrinking-Cone Exact PLA with Q63 `u128` fixed-point `MULX`
//! - Fused 32-byte cache-line-paired `Segment` + 2-hop fast path (`count <= 1`)
//! - Adaptive `W = 16 / 32 / 64` one-shot AVX-512 / AVX2 runtime-dispatched leaf micro-kernels
//! - 2 MiB Transparent HugePage `HugePageVec` & 3-stage ring-buffered MLP batch pipeline

#![allow(clippy::needless_range_loop)]

pub const VERSION: &str = "1.1.0";

pub mod dynamic;

use std::alloc::{alloc, dealloc, handle_alloc_error, Layout};
use std::ops::{Deref, DerefMut};
use std::ptr::NonNull;

#[cfg(target_arch = "x86_64")]
use core::arch::x86_64::*;

#[cfg(target_os = "linux")]
extern "C" {
    fn madvise(addr: *mut core::ffi::c_void, length: usize, advice: i32) -> i32;
}
#[cfg(target_os = "linux")]
const MADV_HUGEPAGE: i32 = 14;
const HUGE_PAGE_SIZE: usize = 2 << 20;

#[inline]
unsafe fn advise_hugepage(ptr: *mut u8, padded_bytes: usize) {
    #[cfg(target_os = "linux")]
    {
        let _ = madvise(ptr as *mut core::ffi::c_void, padded_bytes, MADV_HUGEPAGE);
    }
    #[cfg(not(target_os = "linux"))]
    {
        let _ = (ptr, padded_bytes);
    }
}

// ============================================================================
// Public 2 MiB Transparent HugePage Vector (HugePageVec)
// ============================================================================

pub struct HugePageVec {
    ptr: NonNull<u64>,
    len: usize,
    layout: Layout,
}

impl HugePageVec {
    pub fn empty() -> Self {
        Self {
            ptr: NonNull::dangling(),
            len: 0,
            layout: Layout::from_size_align(0, 64).unwrap(),
        }
    }

    pub fn alloc_zeroed(len: usize) -> Self {
        let v = Self::alloc_uninit(len);
        if len > 0 {
            unsafe { std::ptr::write_bytes(v.ptr.as_ptr(), 0, len); }
        }
        v
    }

    pub fn alloc_uninit(len: usize) -> Self {
        if len == 0 {
            return Self::empty();
        }
        let bytes = len.checked_mul(8).expect("HugePageVec overflow");
        let (align, padded, use_thp) = if cfg!(target_os = "linux") && bytes >= (512 << 10) {
            let p = (bytes + HUGE_PAGE_SIZE - 1) & !(HUGE_PAGE_SIZE - 1);
            (HUGE_PAGE_SIZE, p, true)
        } else {
            let p = (bytes + 63) & !63;
            (64, p, false)
        };
        let layout = Layout::from_size_align(padded, align).expect("invalid HugePageVec layout");
        let raw = unsafe { alloc(layout) };
        let ptr = match NonNull::new(raw as *mut u64) {
            Some(p) => p,
            None => handle_alloc_error(layout),
        };
        if use_thp {
            unsafe { advise_hugepage(raw, padded); }
        }
        Self { ptr, len, layout }
    }

    pub fn from_slice(src: &[u64]) -> Self {
        let v = Self::alloc_uninit(src.len());
        if !src.is_empty() {
            unsafe {
                std::ptr::copy_nonoverlapping(src.as_ptr(), v.ptr.as_ptr(), src.len());
            }
        }
        v
    }

    #[inline(always)]
    pub fn len(&self) -> usize { self.len }
    #[inline(always)]
    pub fn is_empty(&self) -> bool { self.len == 0 }
    #[inline(always)]
    pub fn bytes(&self) -> usize { self.len * 8 }
    #[inline(always)]
    pub fn as_ptr(&self) -> *const u64 { self.ptr.as_ptr() }
    #[inline(always)]
    pub fn as_mut_ptr(&mut self) -> *mut u64 { self.ptr.as_ptr() }
    #[inline(always)]
    pub fn as_slice(&self) -> &[u64] {
        if self.len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(self.ptr.as_ptr(), self.len) } }
    }
    #[inline(always)]
    pub fn as_mut_slice(&mut self) -> &mut [u64] {
        if self.len == 0 { &mut [] } else { unsafe { std::slice::from_raw_parts_mut(self.ptr.as_ptr(), self.len) } }
    }
}

impl Deref for HugePageVec {
    type Target = [u64];
    #[inline(always)]
    fn deref(&self) -> &[u64] { self.as_slice() }
}

impl DerefMut for HugePageVec {
    #[inline(always)]
    fn deref_mut(&mut self) -> &mut [u64] { self.as_mut_slice() }
}

impl Drop for HugePageVec {
    fn drop(&mut self) {
        if self.len > 0 {
            unsafe { dealloc(self.ptr.as_ptr() as *mut u8, self.layout); }
        }
    }
}

unsafe impl Send for HugePageVec {}
unsafe impl Sync for HugePageVec {}

// ============================================================================
// 64-Byte Cache-Line-Aligned Buffer (with automatic 2 MiB THP for >= 2 MiB)
// ============================================================================

struct AlignedBuf<T: Copy> {
    ptr: NonNull<T>,
    len: usize,
    layout: Layout,
}

impl<T: Copy> AlignedBuf<T> {
    fn empty() -> Self {
        Self {
            ptr: NonNull::dangling(),
            len: 0,
            layout: Layout::from_size_align(0, 64).unwrap(),
        }
    }

    fn alloc_raw(len: usize) -> (NonNull<T>, Layout) {
        let size = len
            .checked_mul(std::mem::size_of::<T>())
            .expect("allocation size overflow");
        let (align, padded, use_thp) = if cfg!(target_os = "linux") && size >= HUGE_PAGE_SIZE {
            let p = (size + HUGE_PAGE_SIZE - 1) & !(HUGE_PAGE_SIZE - 1);
            (HUGE_PAGE_SIZE, p, true)
        } else {
            let p = (size + 63) & !63;
            (64, p, false)
        };
        let layout = Layout::from_size_align(padded, align).expect("invalid layout");
        let raw = unsafe { alloc(layout) };
        let ptr = match NonNull::new(raw as *mut T) {
            Some(p) => p,
            None => handle_alloc_error(layout),
        };
        if use_thp {
            unsafe { advise_hugepage(raw, padded); }
        }
        (ptr, layout)
    }

    fn alloc_with(len: usize, val: T) -> Self {
        if len == 0 {
            return Self::empty();
        }
        let (ptr, layout) = Self::alloc_raw(len);
        unsafe {
            let raw = ptr.as_ptr();
            for i in 0..len {
                raw.add(i).write(val);
            }
        }
        Self { ptr, len, layout }
    }

    fn from_slice(src: &[T]) -> Self {
        if src.is_empty() {
            return Self::empty();
        }
        let (ptr, layout) = Self::alloc_raw(src.len());
        unsafe {
            std::ptr::copy_nonoverlapping(src.as_ptr(), ptr.as_ptr(), src.len());
        }
        Self {
            ptr,
            len: src.len(),
            layout,
        }
    }

    #[inline(always)]
    fn as_ptr(&self) -> *const T {
        self.ptr.as_ptr()
    }

    #[inline(always)]
    fn as_mut_ptr(&mut self) -> *mut T {
        self.ptr.as_ptr()
    }

    #[inline(always)]
    fn bytes(&self) -> usize {
        self.len * std::mem::size_of::<T>()
    }
}

impl<T: Copy> Drop for AlignedBuf<T> {
    fn drop(&mut self) {
        if self.len > 0 {
            unsafe {
                dealloc(self.ptr.as_ptr() as *mut u8, self.layout);
            }
        }
    }
}

unsafe impl<T: Copy + Send> Send for AlignedBuf<T> {}
unsafe impl<T: Copy + Sync> Sync for AlignedBuf<T> {}

// ============================================================================
// Public Types
// ============================================================================

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RouterMode {
    DirectSimd,
    FlatAffine,
    FlatLog,
    QuantileDirect,
    QuantileZoom,
    Auto,
}

#[derive(Debug, Clone, Copy)]
pub struct BuildConfig {
    pub force_router: RouterMode,
    pub force_window: u32, // 0 = auto (32 default, 64 for N>=32M & S>48k), or 16 / 32 / 64
}

impl Default for BuildConfig {
    fn default() -> Self {
        Self {
            force_router: RouterMode::Auto,
            force_window: 0,
        }
    }
}

#[repr(C, align(32))]
#[derive(Clone, Copy, Default)]
struct Segment {
    key: u64,
    next_key: u64,
    slope_q63: u64,
    exact_base: i64,
}

#[repr(C, align(16))]
#[derive(Clone, Copy, Default)]
struct CoarseCell {
    local_min: u64,
    router_base: u32,
    local_mul: u16,
    local_shift: u8,
    local_max_b: u8,
}

#[derive(Clone, Copy)]
struct RunHead {
    key: u64,
    pos: usize,
}

#[derive(Clone, Copy)]
struct BuiltSeg {
    start_key: u64,
    end_key: u64,
    weight: u64,
    slope_q63: u64,
    exact_base: i64,
}

// ============================================================================
// Hardware Primitives (AVX-512 + BMI1/BMI2 with Portable Scalar Fallback)
// ============================================================================

#[inline(always)]
fn prefetch_t0<T>(ptr: *const T) {
    #[cfg(target_arch = "x86_64")]
    unsafe {
        _mm_prefetch(ptr as *const i8, _MM_HINT_T0);
    }
    #[cfg(not(target_arch = "x86_64"))]
    {
        let _ = ptr;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_count_le_up_to_8(ptr: *const u64, count: u32, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let km: u8 = if count >= 8 { 0xFF } else { ((1u32 << count) - 1) as u8 };
    let vs = _mm512_loadu_si512(ptr as *const __m512i);
    let le = _mm512_mask_cmple_epu64_mask(km, vs, vk);
    (le as u32).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_count_le_up_to_16(ptr: *const u64, count: u32, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let m16: u32 = if count >= 16 { 0xFFFF } else { (1u32 << count) - 1 };
    let km0 = (m16 & 0xFF) as u8;
    let km1 = (m16 >> 8) as u8;
    let v0 = _mm512_loadu_si512(ptr as *const __m512i);
    let v1 = _mm512_loadu_si512(ptr.add(8) as *const __m512i);
    let le0 = _mm512_mask_cmple_epu64_mask(km0, v0, vk) as u32;
    let le1 = _mm512_mask_cmple_epu64_mask(km1, v1, vk) as u32;
    (le0 | (le1 << 8)).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_count_le_32(ptr: *const u64, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let m0 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr as *const __m512i), vk) as u32;
    let m1 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(8) as *const __m512i), vk) as u32;
    let m2 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(16) as *const __m512i), vk) as u32;
    let m3 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(24) as *const __m512i), vk) as u32;
    (m0 | (m1 << 8) | (m2 << 16) | (m3 << 24)).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_count_le_64(ptr: *const u64, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let m0 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr as *const __m512i), vk) as u64;
    let m1 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(8) as *const __m512i), vk) as u64;
    let m2 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(16) as *const __m512i), vk) as u64;
    let m3 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(24) as *const __m512i), vk) as u64;
    let m4 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(32) as *const __m512i), vk) as u64;
    let m5 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(40) as *const __m512i), vk) as u64;
    let m6 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(48) as *const __m512i), vk) as u64;
    let m7 = _mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr.add(56) as *const __m512i), vk) as u64;
    (m0 | (m1 << 8) | (m2 << 16) | (m3 << 24) | (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56)).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_leaf_lt_16(ptr: *const u64, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let m0 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr as *const __m512i), vk) as u32;
    let m1 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(8) as *const __m512i), vk) as u32;
    (m0 | (m1 << 8)).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_leaf_lt_32(ptr: *const u64, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let m0 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr as *const __m512i), vk) as u32;
    let m1 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(8) as *const __m512i), vk) as u32;
    let m2 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(16) as *const __m512i), vk) as u32;
    let m3 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(24) as *const __m512i), vk) as u32;
    (m0 | (m1 << 8) | (m2 << 16) | (m3 << 24)).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx512f,avx512vl")]
unsafe fn avx512_leaf_lt_64(ptr: *const u64, key: u64) -> u32 {
    let vk = _mm512_set1_epi64(key as i64);
    let m0 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr as *const __m512i), vk) as u64;
    let m1 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(8) as *const __m512i), vk) as u64;
    let m2 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(16) as *const __m512i), vk) as u64;
    let m3 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(24) as *const __m512i), vk) as u64;
    let m4 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(32) as *const __m512i), vk) as u64;
    let m5 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(40) as *const __m512i), vk) as u64;
    let m6 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(48) as *const __m512i), vk) as u64;
    let m7 = _mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr.add(56) as *const __m512i), vk) as u64;
    (m0 | (m1 << 8) | (m2 << 16) | (m3 << 24) | (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56)).count_ones()
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn avx2_leaf_lt<const W: usize>(ptr: *const u64, key: u64) -> u32 {
    let sign = _mm256_set1_epi64x(i64::MIN);
    let vk = _mm256_xor_si256(_mm256_set1_epi64x(key as i64), sign);
    let mut total = 0u32;
    let mut i = 0usize;
    while i < W {
        let v = _mm256_xor_si256(_mm256_loadu_si256(ptr.add(i) as *const __m256i), sign);
        let cmp = _mm256_cmpgt_epi64(vk, v);
        total += (_mm256_movemask_pd(_mm256_castsi256_pd(cmp)) as u32).count_ones();
        i += 4;
    }
    total
}

#[inline(always)]
unsafe fn count_le_u64_up_to_8(ptr: *const u64, count: u32, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_count_le_up_to_8(ptr, count, key);
        }
    }
    let mut c = 0u32;
    for i in 0..count as usize {
        c += (*ptr.add(i) <= key) as u32;
    }
    c
}

#[inline(always)]
unsafe fn count_le_u64_up_to_16(ptr: *const u64, count: u32, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_count_le_up_to_16(ptr, count, key);
        }
    }
    let mut c = 0u32;
    for i in 0..count as usize {
        c += (*ptr.add(i) <= key) as u32;
    }
    c
}

#[inline(always)]
pub(crate) unsafe fn count_lt_u64_64(ptr: *const u64, key: u64) -> u32 {
    leaf_count_lt_64(ptr, key)
}

#[inline(always)]
unsafe fn count_le_u64_32(ptr: *const u64, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_count_le_32(ptr, key);
        }
    }
    let mut c = 0u32;
    for i in 0..32 {
        c += (*ptr.add(i) <= key) as u32;
    }
    c
}

#[inline(always)]
unsafe fn count_le_u64_64(ptr: *const u64, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_count_le_64(ptr, key);
        }
    }
    let mut c = 0u32;
    for i in 0..64 {
        c += (*ptr.add(i) <= key) as u32;
    }
    c
}

#[inline(always)]
unsafe fn leaf_count_lt_16(ptr: *const u64, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_leaf_lt_16(ptr, key);
        }
        if std::arch::is_x86_feature_detected!("avx2") {
            return avx2_leaf_lt::<16>(ptr, key);
        }
    }
    let mut c = 0u32;
    for i in 0..16 {
        c += (*ptr.add(i) < key) as u32;
    }
    c
}

#[inline(always)]
unsafe fn leaf_count_lt_32(ptr: *const u64, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_leaf_lt_32(ptr, key);
        }
        if std::arch::is_x86_feature_detected!("avx2") {
            return avx2_leaf_lt::<32>(ptr, key);
        }
    }
    let mut c = 0u32;
    for i in 0..32 {
        c += (*ptr.add(i) < key) as u32;
    }
    c
}

#[inline(always)]
unsafe fn leaf_count_lt_64(ptr: *const u64, key: u64) -> u32 {
    #[cfg(target_arch = "x86_64")]
    {
        if std::arch::is_x86_feature_detected!("avx512f") && std::arch::is_x86_feature_detected!("avx512vl") {
            return avx512_leaf_lt_64(ptr, key);
        }
        if std::arch::is_x86_feature_detected!("avx2") {
            return avx2_leaf_lt::<64>(ptr, key);
        }
    }
    let mut c = 0u32;
    for i in 0..64 {
        c += (*ptr.add(i) < key) as u32;
    }
    c
}

// ============================================================================
// ApexIndex<'a> (v2)
// ============================================================================

pub struct ApexIndex<'a> {
    data: &'a [u64],
    n: usize,
    max_leaf_start: usize,
    min_key: u64,
    max_key: u64,

    affine_lo: u64,
    affine_span: u64,
    affine_mul: u64,

    num_segments: u32,
    window_size: u32,
    log_m_bits: i32,
    router_mode: RouterMode,

    segs: AlignedBuf<Segment>,
    seg_keys: AlignedBuf<u64>,
    router: AlignedBuf<u32>,
    q_root: AlignedBuf<u64>,
    q_l1: AlignedBuf<u64>,
    q_cell_start: AlignedBuf<u32>,
    q_cells: AlignedBuf<CoarseCell>,
}

impl<'a> ApexIndex<'a> {
    pub const QUANTILE_ROOT_FANOUT: u32 = 33;
    pub const QUANTILE_L1_FANOUT: u32 = 65;
    pub const QUANTILE_CELLS: u32 = 33 * 65; // 2145

    pub fn build(data: &'a [u64]) -> Self {
        Self::build_with_config(data, BuildConfig::default())
    }

    pub fn build_with_config(data: &'a [u64], cfg: BuildConfig) -> Self {
        let n = data.len();
        let mut idx = Self {
            data,
            n,
            max_leaf_start: 0,
            min_key: 0,
            max_key: 0,
            affine_lo: 0,
            affine_span: 0,
            affine_mul: 0,
            num_segments: 0,
            window_size: 32,
            log_m_bits: 8,
            router_mode: RouterMode::DirectSimd,
            segs: AlignedBuf::empty(),
            seg_keys: AlignedBuf::empty(),
            router: AlignedBuf::empty(),
            q_root: AlignedBuf::empty(),
            q_l1: AlignedBuf::empty(),
            q_cell_start: AlignedBuf::empty(),
            q_cells: AlignedBuf::empty(),
        };

        if n == 0 {
            return idx;
        }
        idx.min_key = data[0];
        idx.max_key = data[n - 1];

        if n <= 64 {
            return idx;
        }

        // 1. Streaming single-pass Atomic-Step Exact PLA
        let mut target_w = if cfg.force_window == 16 || cfg.force_window == 32 || cfg.force_window == 64 {
            cfg.force_window
        } else {
            32
        };

        let mut built = Vec::with_capacity(4096);
        Self::build_pla_streaming(data, target_w, &mut built);

        if cfg.force_window == 0 && n >= 32_000_000 && built.len() > 48_000 {
            target_w = 64;
            built.clear();
            Self::build_pla_streaming(data, target_w, &mut built);
        }

        idx.window_size = target_w;
        idx.max_leaf_start = n - target_w as usize;
        idx.num_segments = built.len() as u32;

        // 2. Populate fused 32B Segment buffer + SoA seg_keys (+16 tail padding)
        let s_len = built.len();
        let last_seg = Segment {
            key: built[s_len - 1].start_key,
            next_key: u64::MAX,
            slope_q63: built[s_len - 1].slope_q63,
            exact_base: built[s_len - 1].exact_base,
        };
        idx.segs = AlignedBuf::alloc_with(s_len + 4, last_seg);
        idx.seg_keys = AlignedBuf::alloc_with(s_len + 16, u64::MAX);
        unsafe {
            let sp = idx.segs.as_mut_ptr();
            let skp = idx.seg_keys.as_mut_ptr();
            for s in 0..s_len {
                let nxt = if s + 1 < s_len { built[s + 1].start_key } else { u64::MAX };
                sp.add(s).write(Segment {
                    key: built[s].start_key,
                    next_key: nxt,
                    slope_q63: built[s].slope_q63,
                    exact_base: built[s].exact_base,
                });
                skp.add(s).write(built[s].start_key);
            }
        }

        // 3. Build optimal polymorphic hardware router
        idx.build_router(&built, cfg.force_router);
        idx
    }

    #[inline(always)]
    fn compute_pred_dy(x: u64, x0: u64, slope_q63: u64) -> u64 {
        (((x - x0) as u128 * slope_q63 as u128) >> 63) as u64
    }

    #[inline(always)]
    #[allow(clippy::too_many_arguments)]
    fn try_intersect_cone(
        x: u64,
        y: i64,
        x0: u64,
        y0: i64,
        eps: i64,
        cur_lo_n: &mut i64,
        cur_lo_d: &mut u64,
        cur_hi_n: &mut i64,
        cur_hi_d: &mut u64,
    ) -> bool {
        let dx = x - x0;
        if dx == 0 {
            let diff = y - y0;
            return diff >= -eps && diff <= eps;
        }
        let dy = y - y0;
        let c_lo_n = dy - eps;
        let c_hi_n = dy + eps;
        if c_hi_n < 0 {
            return false;
        }

        let mut n_lo_n = *cur_lo_n;
        let mut n_lo_d = *cur_lo_d;
        if c_lo_n > 0 {
            let lhs = (c_lo_n as i128) * ((*cur_lo_d as u128) as i128);
            let rhs = (*cur_lo_n as i128) * ((dx as u128) as i128);
            if lhs > rhs {
                n_lo_n = c_lo_n;
                n_lo_d = dx;
            }
        }

        let mut n_hi_n = *cur_hi_n;
        let mut n_hi_d = *cur_hi_d;
        {
            let lhs = (c_hi_n as i128) * ((*cur_hi_d as u128) as i128);
            let rhs = (*cur_hi_n as i128) * ((dx as u128) as i128);
            if lhs < rhs {
                n_hi_n = c_hi_n;
                n_hi_d = dx;
            }
        }

        let lo_cross = (n_lo_n as i128) * ((n_hi_d as u128) as i128);
        let hi_cross = (n_hi_n as i128) * ((n_lo_d as u128) as i128);
        if lo_cross > hi_cross {
            return false;
        }

        *cur_lo_n = n_lo_n;
        *cur_lo_d = n_lo_d;
        *cur_hi_n = n_hi_n;
        *cur_hi_d = n_hi_d;
        true
    }

    #[allow(clippy::too_many_arguments)]
    fn emit_verified_local(
        local_runs: &[RunHead],
        r_start: usize,
        r_end: usize,
        first_x0: u64,
        end_pos_exclusive: usize,
        lo_num: i64,
        lo_den: u64,
        hi_num: i64,
        hi_den: u64,
        w: u32,
        out: &mut Vec<BuiltSeg>,
    ) {
        let x0 = first_x0;
        let x_end = local_runs[r_end].key;

        let slope_q63 = if r_start < r_end {
            let mut q_lo: u128 = if lo_num <= 0 {
                0
            } else {
                ((lo_num as u64 as u128) << 63) / (lo_den as u128)
            };
            let mut q_hi: u128 = if hi_num <= 0 {
                0
            } else {
                ((hi_num as u64 as u128) << 63) / (hi_den as u128)
            };
            let u64_max = u64::MAX as u128;
            if q_lo > u64_max { q_lo = u64_max; }
            if q_hi > u64_max { q_hi = u64_max; }
            if q_lo > q_hi { q_lo = q_hi; }
            ((q_lo + q_hi) >> 1) as u64
        } else {
            0
        };

        let mut min_err = i64::MAX;
        let mut max_err = i64::MIN;
        for j in r_start..=r_end {
            let p = local_runs[j].pos as i64;
            let xr = local_runs[j].key;
            let xl = if j == r_start { x0 } else { local_runs[j - 1].key + 1 };

            let dyl = Self::compute_pred_dy(xl, x0, slope_q63) as i64;
            let el = p - dyl;
            if el < min_err { min_err = el; }
            if el > max_err { max_err = el; }

            if xr > xl {
                let dyr = Self::compute_pred_dy(xr, x0, slope_q63) as i64;
                let er = p - dyr;
                if er < min_err { min_err = er; }
                if er > max_err { max_err = er; }
            }
        }

        if max_err - min_err <= w as i64 {
            let weight = if end_pos_exclusive > local_runs[r_start].pos {
                (end_pos_exclusive - local_runs[r_start].pos) as u64
            } else {
                1
            };
            out.push(BuiltSeg {
                start_key: x0,
                end_key: x_end,
                weight,
                slope_q63,
                exact_base: min_err,
            });
            return;
        }

        debug_assert!(r_start < r_end);
        let mid = r_start + (r_end - r_start) / 2;
        Self::rebuild_local_slice(local_runs, r_start, mid, x0, local_runs[mid + 1].pos, w, out);
        Self::rebuild_local_slice(
            local_runs,
            mid + 1,
            r_end,
            local_runs[mid].key + 1,
            end_pos_exclusive,
            w,
            out,
        );
    }

    fn rebuild_local_slice(
        local_runs: &[RunHead],
        range_begin: usize,
        range_end: usize,
        first_x0: u64,
        end_pos_exclusive: usize,
        w: u32,
        out: &mut Vec<BuiltSeg>,
    ) {
        let eps = (w / 2) as i64 - 2;
        let mut r_start = range_begin;
        let mut cur_x0 = first_x0;

        while r_start <= range_end {
            let y0 = local_runs[r_start].pos as i64;
            let mut lo_n: i64 = 0;
            let mut lo_d: u64 = 1;
            let mut hi_n: i64 = 2;
            let mut hi_d: u64 = 1;

            if local_runs[r_start].key > cur_x0 {
                let ok = Self::try_intersect_cone(
                    local_runs[r_start].key, y0, cur_x0, y0, eps,
                    &mut lo_n, &mut lo_d, &mut hi_n, &mut hi_d,
                );
                debug_assert!(ok);
            }

            let mut r_end = r_start;
            for j in (r_start + 1)..=range_end {
                let mut t_lo_n = lo_n;
                let mut t_lo_d = lo_d;
                let mut t_hi_n = hi_n;
                let mut t_hi_d = hi_d;
                let xl = local_runs[j - 1].key + 1;
                let xr = local_runs[j].key;
                let yj = local_runs[j].pos as i64;

                let mut ok = Self::try_intersect_cone(
                    xl, yj, cur_x0, y0, eps,
                    &mut t_lo_n, &mut t_lo_d, &mut t_hi_n, &mut t_hi_d,
                );
                if ok && xr > xl {
                    ok = Self::try_intersect_cone(
                        xr, yj, cur_x0, y0, eps,
                        &mut t_lo_n, &mut t_lo_d, &mut t_hi_n, &mut t_hi_d,
                    );
                }
                if !ok { break; }
                lo_n = t_lo_n; lo_d = t_lo_d;
                hi_n = t_hi_n; hi_d = t_hi_d;
                r_end = j;
            }

            let seg_end_pos = if r_end < range_end { local_runs[r_end + 1].pos } else { end_pos_exclusive };
            Self::emit_verified_local(
                local_runs, r_start, r_end, cur_x0, seg_end_pos,
                lo_n, lo_d, hi_n, hi_d, w, out,
            );
            cur_x0 = local_runs[r_end].key + 1;
            r_start = r_end + 1;
        }
    }

    fn build_pla_streaming(data: &[u64], w: u32, out: &mut Vec<BuiltSeg>) {
        let n = data.len();
        if n == 0 { return; }
        let eps = (w / 2) as i64 - 2;

        let mut seg_runs = Vec::with_capacity(4096);
        let mut prev_v = data[0];
        let mut prev_pos = 0usize;

        let mut x0 = prev_v;
        let mut y0 = 0i64;
        let mut lo_n: i64 = 0;
        let mut lo_d: u64 = 1;
        let mut hi_n: i64 = 2;
        let mut hi_d: u64 = 1;
        seg_runs.push(RunHead { key: prev_v, pos: 0 });

        for i in 1..n {
            let cur_v = data[i];
            if cur_v == prev_v { continue; }

            let mut t_lo_n = lo_n;
            let mut t_lo_d = lo_d;
            let mut t_hi_n = hi_n;
            let mut t_hi_d = hi_d;
            let yj = i as i64;
            let xl = prev_v + 1;

            let mut ok = true;
            if i > prev_pos + 1 && cur_v > xl {
                ok = Self::try_intersect_cone(
                    xl, yj, x0, y0, eps,
                    &mut t_lo_n, &mut t_lo_d, &mut t_hi_n, &mut t_hi_d,
                );
            }
            if ok {
                ok = Self::try_intersect_cone(
                    cur_v, yj, x0, y0, eps,
                    &mut t_lo_n, &mut t_lo_d, &mut t_hi_n, &mut t_hi_d,
                );
            }

            if ok {
                lo_n = t_lo_n; lo_d = t_lo_d;
                hi_n = t_hi_n; hi_d = t_hi_d;
                seg_runs.push(RunHead { key: cur_v, pos: i });
            } else {
                Self::emit_verified_local(
                    &seg_runs, 0, seg_runs.len() - 1, x0, i,
                    lo_n, lo_d, hi_n, hi_d, w, out,
                );
                seg_runs.clear();
                seg_runs.push(RunHead { key: cur_v, pos: i });
                x0 = xl;
                y0 = yj;
                lo_n = 0; lo_d = 1;
                hi_n = 2; hi_d = 1;
                if cur_v > x0 {
                    let ok0 = Self::try_intersect_cone(
                        cur_v, y0, x0, y0, eps,
                        &mut lo_n, &mut lo_d, &mut hi_n, &mut hi_d,
                    );
                    debug_assert!(ok0);
                }
            }
            prev_v = cur_v;
            prev_pos = i;
        }

        Self::emit_verified_local(
            &seg_runs, 0, seg_runs.len() - 1, x0, n,
            lo_n, lo_d, hi_n, hi_d, w, out,
        );
    }

    #[inline(always)]
    fn map_affine(ck: u64, lo: u64, span: u64, mul: u64) -> u32 {
        let u = ck.saturating_sub(lo).min(span);
        (((u as u128) * (mul as u128)) >> 64) as u32
    }

    #[inline(always)]
    fn map_log(ck: u64, min_k: u64, m_bits: i32) -> u32 {
        let u = ck - min_k;
        let lz = u.leading_zeros() as i32;
        let mut s = (63 - m_bits) - lz;
        if s < 0 { s = 0; }
        ((s as u32) << m_bits) + ((u >> (s as u32)) as u32)
    }

    #[inline(always)]
    fn map_local_zoom(ck: u64, cell: &CoarseCell) -> u32 {
        let d = ck - cell.local_min;
        let u_sh = d >> (cell.local_shift as u32);
        let u_cap = if u_sh > 65535 { 65535u32 } else { u_sh as u32 };
        let b = (u_cap * (cell.local_mul as u32)) >> 15;
        b.min(cell.local_max_b as u32)
    }

    fn evaluate_flat_router<F: Fn(u64) -> u32>(
        segs: &[BuiltSeg],
        total_weight: usize,
        num_buckets: u32,
        base_cost: f64,
        bucket_fn: F,
    ) -> (f64, Vec<u32>) {
        let s_len = segs.len() as u32;
        let mut tbl = vec![s_len - 1; (num_buckets as usize) + 1];
        let mut s_idx = 0u32;
        for b in 0..num_buckets {
            while s_idx < s_len && bucket_fn(segs[s_idx as usize].start_key) < b {
                s_idx += 1;
            }
            tbl[b as usize] = if s_idx == 0 { 0 } else { s_idx - 1 };
        }
        tbl[num_buckets as usize] = s_len - 1;

        let pen = |c: u32| -> f64 {
            if c <= 1 {
                0.05 * (c as f64)
            } else if c <= 8 {
                0.55 + 0.06 * (c as f64)
            } else {
                2.4 + 1.5 * (c as f64).log2()
            }
        };

        let mut weighted_pen = 0.0f64;
        for seg in segs {
            let b0 = bucket_fn(seg.start_key) as usize;
            let b1 = bucket_fn(seg.end_key) as usize;
            let c0 = tbl[b0 + 1] - tbl[b0];
            let c1 = tbl[b1 + 1] - tbl[b1];
            weighted_pen += (seg.weight as f64) * 0.5 * (pen(c0) + pen(c1));
        }
        (base_cost + weighted_pen / (total_weight as f64), tbl)
    }

    fn build_quantile_tables(&mut self, segs: &[BuiltSeg]) -> Vec<u32> {
        let s_len = segs.len() as u32;
        assert!(s_len >= Self::QUANTILE_CELLS);

        let mut cell_start = vec![0u32; (Self::QUANTILE_CELLS as usize) + 1];
        for c in 0..=Self::QUANTILE_CELLS {
            cell_start[c as usize] =
                ((c as u64 * s_len as u64) / Self::QUANTILE_CELLS as u64) as u32;
        }

        let mut root_vec = vec![0u64; 32];
        for i in 0..32u32 {
            root_vec[i as usize] =
                segs[cell_start[((i + 1) * Self::QUANTILE_L1_FANOUT) as usize] as usize].start_key;
        }
        self.q_root = AlignedBuf::from_slice(&root_vec);

        let mut l1_vec = vec![0u64; (Self::QUANTILE_ROOT_FANOUT * 64) as usize];
        for g in 0..Self::QUANTILE_ROOT_FANOUT {
            for j in 0..64u32 {
                l1_vec[(g * 64 + j) as usize] =
                    segs[cell_start[(g * Self::QUANTILE_L1_FANOUT + j + 1) as usize] as usize]
                        .start_key;
            }
        }
        self.q_l1 = AlignedBuf::from_slice(&l1_vec);
        cell_start
    }

    fn build_quantile_direct(&mut self, segs: &[BuiltSeg]) {
        let cell_start = self.build_quantile_tables(segs);
        self.q_cell_start = AlignedBuf::from_slice(&cell_start);
        self.router_mode = RouterMode::QuantileDirect;
    }

    fn build_quantile_zoom(&mut self, segs: &[BuiltSeg]) {
        let cell_start = self.build_quantile_tables(segs);
        let mut cells_vec = vec![CoarseCell::default(); Self::QUANTILE_CELLS as usize];
        let mut packed_router = Vec::with_capacity(segs.len() * 2 + 4096);

        for c in 0..Self::QUANTILE_CELLS as usize {
            let cs = cell_start[c];
            let ce = cell_start[c + 1] - 1;
            let n_segs = ce - cs + 1;

            let mut cell = CoarseCell {
                local_min: segs[cs as usize].start_key,
                router_base: packed_router.len() as u32,
                local_mul: 0,
                local_shift: 0,
                local_max_b: 0,
            };

            if n_segs <= 1 {
                cells_vec[c] = cell;
                packed_router.push(cs);
                packed_router.push(ce);
                continue;
            }

            let local_span = segs[ce as usize].start_key - cell.local_min;
            if local_span == 0 {
                cells_vec[c] = cell;
                packed_router.push(cs);
                packed_router.push(ce);
                continue;
            }

            let mut m_c = ((n_segs as usize) * 2).next_power_of_two().clamp(2, 256) as u32;
            let mut max_b = (m_c - 1) as u8;
            let bits = 64 - local_span.leading_zeros();
            let shift = if bits > 16 { (bits - 16) as u8 } else { 0 };
            let s_span = (local_span >> shift) as u32;
            if s_span < max_b as u32 {
                max_b = s_span as u8;
                m_c = (max_b as u32) + 1;
            }
            let mul = (((max_b as u32) << 15) / s_span) as u16;
            cell.local_shift = shift;
            cell.local_mul = mul;
            cell.local_max_b = max_b;
            cells_vec[c] = cell;

            let mut s_idx = cs;
            for b in 0..m_c {
                while s_idx <= ce && Self::map_local_zoom(segs[s_idx as usize].start_key, &cell) < b {
                    s_idx += 1;
                }
                packed_router.push(if s_idx == cs { cs } else { s_idx - 1 });
            }
            packed_router.push(ce);
        }

        self.q_cells = AlignedBuf::from_slice(&cells_vec);
        self.router = AlignedBuf::from_slice(&packed_router);
        self.router_mode = RouterMode::QuantileZoom;
    }

    fn build_router(&mut self, segs: &[BuiltSeg], force_mode: RouterMode) {
        let s_len = segs.len() as u32;
        if s_len <= 32 {
            self.router_mode = RouterMode::DirectSimd;
            return;
        }
        if force_mode == RouterMode::QuantileDirect && s_len >= Self::QUANTILE_CELLS {
            self.build_quantile_direct(segs);
            return;
        }
        if force_mode == RouterMode::QuantileZoom && s_len >= Self::QUANTILE_CELLS {
            self.build_quantile_zoom(segs);
            return;
        }

        let affine_b = ((s_len as usize) * 4)
            .next_power_of_two()
            .clamp(256, 262_144) as u32;

        let build_aff = |lo: u64, hi: u64| -> (f64, Vec<u32>, u64, u64) {
            let span = if hi > lo { hi - lo } else { 1 };
            let raw_mul = (((affine_b - 1) as u128) << 64) / (span as u128);
            let mul = raw_mul.min(u64::MAX as u128) as u64;
            let (cost, tbl) = Self::evaluate_flat_router(segs, self.n, affine_b, 0.0, |k| {
                Self::map_affine(k, lo, span, mul)
            });
            (cost, tbl, span, mul)
        };

        let mut best_aff_lo = segs[0].start_key;
        let (mut affine_cost, mut affine_tbl, mut best_aff_span, mut best_aff_mul) =
            build_aff(segs[0].start_key, segs[segs.len() - 1].start_key);

        if s_len >= 256 {
            let t_lo = segs[(s_len / 128) as usize].start_key;
            let t_hi = segs[(s_len - 1 - s_len / 128) as usize].start_key;
            if t_hi > t_lo {
                let (tc, tt, ts, tm) = build_aff(t_lo, t_hi);
                if tc + 0.12 < affine_cost {
                    affine_cost = tc;
                    affine_tbl = tt;
                    best_aff_lo = t_lo;
                    best_aff_span = ts;
                    best_aff_mul = tm;
                }
            }
        }

        if force_mode == RouterMode::FlatAffine {
            self.affine_lo = best_aff_lo;
            self.affine_span = best_aff_span;
            self.affine_mul = best_aff_mul;
            self.router = AlignedBuf::from_slice(&affine_tbl);
            self.router_mode = RouterMode::FlatAffine;
            return;
        }

        let m_bits: i32 = if s_len <= 2048 {
            7
        } else if s_len <= 12288 {
            9
        } else {
            11
        };
        let log_b = ((65 - m_bits) as u32) << (m_bits as u32);
        let seg_min_k = segs[0].start_key;
        let (log_cost, log_tbl) =
            Self::evaluate_flat_router(segs, self.n, log_b, 0.12, |k| {
                Self::map_log(k, seg_min_k, m_bits)
            });

        if force_mode == RouterMode::FlatLog {
            self.log_m_bits = m_bits;
            self.router = AlignedBuf::from_slice(&log_tbl);
            self.router_mode = RouterMode::FlatLog;
            return;
        }

        let best_flat = affine_cost.min(log_cost);
        if best_flat <= 1.35 || s_len < Self::QUANTILE_CELLS {
            if affine_cost <= log_cost {
                self.affine_lo = best_aff_lo;
                self.affine_span = best_aff_span;
                self.affine_mul = best_aff_mul;
                self.router = AlignedBuf::from_slice(&affine_tbl);
                self.router_mode = RouterMode::FlatAffine;
            } else {
                self.log_m_bits = m_bits;
                self.router = AlignedBuf::from_slice(&log_tbl);
                self.router_mode = RouterMode::FlatLog;
            }
            return;
        }

        if s_len <= Self::QUANTILE_CELLS * 16 {
            self.build_quantile_direct(segs);
        } else {
            self.build_quantile_zoom(segs);
        }
    }

    // ========================================================================
    // Runtime Query Kernels (v3 Fused 2-Hop Fast Path + 16-Way QUANTILE_DIRECT)
    // ========================================================================

    #[inline(always)]
    unsafe fn resolve_direct_simd(&self, ck: u64) -> u32 {
        let sk = self.seg_keys.as_ptr();
        let rem = self.num_segments - 1;
        if rem <= 8 {
            return count_le_u64_up_to_8(sk.add(1), rem, ck);
        }
        let mut total = count_le_u64_up_to_8(sk.add(1), 8, ck);
        let r1 = (rem - 8).min(8);
        total += count_le_u64_up_to_8(sk.add(9), r1, ck);
        if rem > 16 {
            let r2 = (rem - 16).min(8);
            total += count_le_u64_up_to_8(sk.add(17), r2, ck);
        }
        if rem > 24 {
            total += count_le_u64_up_to_8(sk.add(25), rem - 24, ck);
        }
        total
    }

    #[inline(always)]
    unsafe fn route_bracket_affine(&self, ck: u64) -> (u32, u32) {
        let b = Self::map_affine(ck, self.affine_lo, self.affine_span, self.affine_mul) as usize;
        let rt = self.router.as_ptr();
        (*rt.add(b), *rt.add(b + 1))
    }

    #[inline(always)]
    unsafe fn route_bracket_log(&self, ck: u64) -> (u32, u32) {
        let b = Self::map_log(ck, self.min_key, self.log_m_bits) as usize;
        let rt = self.router.as_ptr();
        (*rt.add(b), *rt.add(b + 1))
    }

    #[inline(always)]
    unsafe fn route_bracket_quantile_direct(&self, ck: u64) -> (u32, u32) {
        let g = count_le_u64_32(self.q_root.as_ptr(), ck) as usize;
        let sub = count_le_u64_64(self.q_l1.as_ptr().add(g * 64), ck) as usize;
        let c = g * (Self::QUANTILE_L1_FANOUT as usize) + sub;
        let cs = self.q_cell_start.as_ptr();
        (*cs.add(c), *cs.add(c + 1) - 1)
    }

    #[inline(always)]
    unsafe fn route_bracket_quantile_zoom(&self, ck: u64) -> (u32, u32) {
        let g = count_le_u64_32(self.q_root.as_ptr(), ck) as usize;
        let sub = count_le_u64_64(self.q_l1.as_ptr().add(g * 64), ck) as usize;
        let cell = &*self.q_cells.as_ptr().add(g * (Self::QUANTILE_L1_FANOUT as usize) + sub);
        let lb = Self::map_local_zoom(ck, cell) as usize;
        let rt = self.router.as_ptr().add(cell.router_base as usize);
        (*rt.add(lb), *rt.add(lb + 1))
    }

    #[inline(always)]
    unsafe fn refine_segment_multi(&self, ck: u64, s_lo: u32, count: u32) -> u32 {
        let sk = self.seg_keys.as_ptr();
        if count <= 8 {
            return s_lo + count_le_u64_up_to_8(sk.add(s_lo as usize + 1), count, ck);
        }
        if count <= 16 {
            return s_lo + count_le_u64_up_to_16(sk.add(s_lo as usize + 1), count, ck);
        }
        let mut lo = s_lo;
        let mut len = count;
        while len > 16 {
            let half = len >> 1;
            let mid = lo + half;
            if *sk.add(mid as usize) <= ck {
                lo = mid;
            }
            len -= half;
        }
        lo + count_le_u64_up_to_16(sk.add(lo as usize + 1), len, ck)
    }

    #[inline(always)]
    unsafe fn predict_from_segment(&self, sp: *const Segment, ck: u64) -> usize {
        let seg = &*sp;
        let dx = ck - seg.key;
        let dy = (((dx as u128) * (seg.slope_q63 as u128)) >> 63) as i64;
        let mut raw = seg.exact_base + dy;
        if raw < 0 { raw = 0; }
        (raw as usize).min(self.max_leaf_start)
    }

    #[inline(always)]
    unsafe fn resolve_and_predict(&self, ck: u64, s_lo: u32, s_hi: u32) -> usize {
        let count = s_hi - s_lo;
        let sp = if count <= 1 {
            let s0 = self.segs.as_ptr().add(s_lo as usize);
            let step = ((count != 0) & (ck >= (*s0).next_key)) as usize;
            s0.add(step)
        } else {
            let s = self.refine_segment_multi(ck, s_lo, count);
            self.segs.as_ptr().add(s as usize)
        };
        self.predict_from_segment(sp, ck)
    }

    #[inline(always)]
    pub fn lower_bound(&self, key: u64) -> usize {
        if self.n <= 64 {
            let mut c = 0usize;
            for &v in self.data {
                c += (v < key) as usize;
            }
            return c;
        }

        let ck = key.clamp(self.min_key, self.max_key);
        unsafe {
            let l = match self.router_mode {
                RouterMode::FlatAffine => {
                    let (s_lo, s_hi) = self.route_bracket_affine(ck);
                    self.resolve_and_predict(ck, s_lo, s_hi)
                }
                RouterMode::FlatLog => {
                    let (s_lo, s_hi) = self.route_bracket_log(ck);
                    self.resolve_and_predict(ck, s_lo, s_hi)
                }
                RouterMode::QuantileDirect => {
                    let (s_lo, s_hi) = self.route_bracket_quantile_direct(ck);
                    self.resolve_and_predict(ck, s_lo, s_hi)
                }
                RouterMode::QuantileZoom => {
                    let (s_lo, s_hi) = self.route_bracket_quantile_zoom(ck);
                    self.resolve_and_predict(ck, s_lo, s_hi)
                }
                _ => {
                    let s = self.resolve_direct_simd(ck);
                    self.predict_from_segment(self.segs.as_ptr().add(s as usize), ck)
                }
            };

            let off = match self.window_size {
                32 => leaf_count_lt_32(self.data.as_ptr().add(l), key),
                64 => leaf_count_lt_64(self.data.as_ptr().add(l), key),
                _ => leaf_count_lt_16(self.data.as_ptr().add(l), key),
            };
            let ans = l + off as usize;
            if key > self.max_key { self.n } else { ans }
        }
    }

    #[inline(always)]
    pub fn upper_bound(&self, key: u64) -> usize {
        if self.n == 0 || key >= self.max_key {
            return self.n;
        }
        self.lower_bound(key + 1)
    }

    #[inline(always)]
    pub fn contains(&self, key: u64) -> bool {
        let idx = self.lower_bound(key);
        idx < self.n && self.data[idx] == key
    }

    // 3-Stage Ring-Buffered MLP Batch Pipeline
    pub fn lower_bound_batch(&self, keys: &[u64], out: &mut [usize]) {
        assert_eq!(keys.len(), out.len());
        let count = keys.len();
        if count == 0 { return; }
        if self.n <= 64 || count < 48 {
            for i in 0..count {
                out[i] = self.lower_bound(keys[i]);
            }
            return;
        }

        match (self.router_mode, self.window_size) {
            (RouterMode::FlatAffine, 32) => self.batch_3stage::<32, 1>(keys, out),
            (RouterMode::FlatAffine, 64) => self.batch_3stage::<64, 1>(keys, out),
            (RouterMode::FlatAffine, _)  => self.batch_3stage::<16, 1>(keys, out),
            (RouterMode::FlatLog, 32)    => self.batch_3stage::<32, 2>(keys, out),
            (RouterMode::FlatLog, 64)    => self.batch_3stage::<64, 2>(keys, out),
            (RouterMode::FlatLog, _)     => self.batch_3stage::<16, 2>(keys, out),
            (RouterMode::QuantileDirect, 32) => self.batch_3stage::<32, 3>(keys, out),
            (RouterMode::QuantileDirect, 64) => self.batch_3stage::<64, 3>(keys, out),
            (RouterMode::QuantileDirect, _)  => self.batch_3stage::<16, 3>(keys, out),
            (RouterMode::QuantileZoom, 32)   => self.batch_3stage::<32, 4>(keys, out),
            (RouterMode::QuantileZoom, 64)   => self.batch_3stage::<64, 4>(keys, out),
            (RouterMode::QuantileZoom, _)    => self.batch_3stage::<16, 4>(keys, out),
            (_, 32) => self.batch_direct::<32>(keys, out),
            (_, 64) => self.batch_direct::<64>(keys, out),
            (_, _)  => self.batch_direct::<16>(keys, out),
        }
    }

    pub fn upper_bound_batch(&self, keys: &[u64], out: &mut [usize]) {
        assert_eq!(keys.len(), out.len());
        for i in 0..keys.len() {
            out[i] = self.upper_bound(keys[i]);
        }
    }

    #[inline(always)]
    unsafe fn prefetch_leaf<const W: u32>(dp: *const u64, l: usize) {
        prefetch_t0(dp.add(l));
        prefetch_t0(dp.add(l + 8));
        if W >= 32 {
            prefetch_t0(dp.add(l + 16));
            prefetch_t0(dp.add(l + 24));
        }
        if W == 64 {
            prefetch_t0(dp.add(l + 32));
            prefetch_t0(dp.add(l + 40));
            prefetch_t0(dp.add(l + 48));
            prefetch_t0(dp.add(l + 56));
        }
    }

    #[inline(always)]
    unsafe fn leaf_scan<const W: u32>(dp: *const u64, l: usize, key: u64) -> u32 {
        match W {
            32 => leaf_count_lt_32(dp.add(l), key),
            64 => leaf_count_lt_64(dp.add(l), key),
            _ => leaf_count_lt_16(dp.add(l), key),
        }
    }

    fn batch_direct<const W: u32>(&self, keys: &[u64], out: &mut [usize]) {
        const P: usize = 16;
        const MASK: usize = P - 1;
        let mut ring = [(0u64, 0usize); P];
        let count = keys.len();
        let dp = self.data.as_ptr();

        unsafe {
            let stage_a = |idx: usize, ring: &mut [(u64, usize); P]| {
                let k = *keys.get_unchecked(idx);
                let ck = k.clamp(self.min_key, self.max_key);
                let s = self.resolve_direct_simd(ck);
                let l = self.predict_from_segment(self.segs.as_ptr().add(s as usize), ck);
                Self::prefetch_leaf::<W>(dp, l);
                ring[idx & MASK] = (k, l);
            };
            let stage_b = |idx: usize, ring: &[(u64, usize); P], out: &mut [usize]| {
                let (k, l) = ring[idx & MASK];
                let off = Self::leaf_scan::<W>(dp, l, k);
                *out.get_unchecked_mut(idx) = if k > self.max_key { self.n } else { l + off as usize };
            };

            for i in 0..P { stage_a(i, &mut ring); }
            for i in 0..(count - P) {
                stage_b(i, &ring, out);
                stage_a(i + P, &mut ring);
            }
            for i in (count - P)..count { stage_b(i, &ring, out); }
        }
    }

    fn batch_3stage<const W: u32, const MODE: u8>(&self, keys: &[u64], out: &mut [usize]) {
        const P: usize = 16;
        const MASK: usize = P - 1;

        #[derive(Clone, Copy, Default)]
        struct S1 {
            orig: u64,
            ck: u64,
            s_lo: u32,
            s_hi: u32,
        }
        #[derive(Clone, Copy, Default)]
        struct S2 {
            orig: u64,
            l: usize,
        }

        let mut r1 = [S1::default(); P];
        let mut r2 = [S2::default(); P];
        let count = keys.len();
        let dp = self.data.as_ptr();
        let sp = self.segs.as_ptr();
        let skp = self.seg_keys.as_ptr();

        unsafe {
            let stage1 = |idx: usize, r1: &mut [S1; P]| {
                let k = *keys.get_unchecked(idx);
                let ck = k.clamp(self.min_key, self.max_key);
                let (s_lo, s_hi) = match MODE {
                    1 => self.route_bracket_affine(ck),
                    2 => self.route_bracket_log(ck),
                    3 => self.route_bracket_quantile_direct(ck),
                    _ => self.route_bracket_quantile_zoom(ck),
                };
                prefetch_t0(sp.add(s_lo as usize));
                if s_hi - s_lo > 1 {
                    prefetch_t0(skp.add(s_lo as usize + 1));
                }
                r1[idx & MASK] = S1 { orig: k, ck, s_lo, s_hi };
            };

            let stage2 = |idx: usize, r1: &[S1; P], r2: &mut [S2; P]| {
                let s1 = r1[idx & MASK];
                let l = self.resolve_and_predict(s1.ck, s1.s_lo, s1.s_hi);
                Self::prefetch_leaf::<W>(dp, l);
                r2[idx & MASK] = S2 { orig: s1.orig, l };
            };

            let stage3 = |idx: usize, r2: &[S2; P], out: &mut [usize]| {
                let s2 = r2[idx & MASK];
                let off = Self::leaf_scan::<W>(dp, s2.l, s2.orig);
                *out.get_unchecked_mut(idx) = if s2.orig > self.max_key {
                    self.n
                } else {
                    s2.l + off as usize
                };
            };

            for i in 0..P { stage1(i, &mut r1); }
            for i in 0..P {
                stage2(i, &r1, &mut r2);
                stage1(i + P, &mut r1);
            }
            let steady_end = count - 2 * P;
            for i in 0..steady_end {
                stage3(i, &r2, out);
                stage2(i + P, &r1, &mut r2);
                stage1(i + 2 * P, &mut r1);
            }
            for i in steady_end..(count - P) {
                stage3(i, &r2, out);
                stage2(i + P, &r1, &mut r2);
            }
            for i in (count - P)..count { stage3(i, &r2, out); }
        }
    }

    pub fn len(&self) -> usize { self.n }
    pub fn is_empty(&self) -> bool { self.n == 0 }
    pub fn num_segments(&self) -> u32 { self.num_segments }
    pub fn window_size(&self) -> u32 { self.window_size }
    pub fn router_mode(&self) -> RouterMode { self.router_mode }

    pub fn router_mode_name(&self) -> &'static str {
        match self.router_mode {
            RouterMode::DirectSimd => "DIRECT_SIMD",
            RouterMode::FlatAffine => "FLAT_AFFINE",
            RouterMode::FlatLog => "FLAT_LOG",
            RouterMode::QuantileDirect => "QUANTILE_DIRECT",
            RouterMode::QuantileZoom => "QUANTILE_ZOOM",
            RouterMode::Auto => "AUTO",
        }
    }

    pub fn memory_bytes(&self) -> usize {
        std::mem::size_of::<Self>()
            + self.segs.bytes()
            + self.seg_keys.bytes()
            + self.router.bytes()
            + self.q_root.bytes()
            + self.q_l1.bytes()
            + self.q_cell_start.bytes()
            + self.q_cells.bytes()
    }
}

// ============================================================================
// Unit Tests
// ============================================================================

#[cfg(test)]
mod tests {
    use super::*;

    struct SplitMix64(u64);
    impl SplitMix64 {
        fn next(&mut self) -> u64 {
            self.0 = self.0.wrapping_add(0x9e3779b97f4a7c15);
            let mut z = self.0;
            z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
            z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
            z ^ (z >> 31)
        }
    }

    fn verify_parity(arr: &[u64], qs: &[u64], cfg: BuildConfig) {
        let idx = ApexIndex::build_with_config(arr, cfg);
        for &q in qs {
            let exp_lb = arr.partition_point(|&x| x < q);
            let got_lb = idx.lower_bound(q);
            assert_eq!(got_lb, exp_lb, "lower_bound mismatch for q={q}, mode={:?}", idx.router_mode());
            let exp_ub = arr.partition_point(|&x| x <= q);
            let got_ub = idx.upper_bound(q);
            assert_eq!(got_ub, exp_ub, "upper_bound mismatch for q={q}");
        }
        let mut out = vec![0usize; qs.len()];
        idx.lower_bound_batch(qs, &mut out);
        for (i, &q) in qs.iter().enumerate() {
            let exp_lb = arr.partition_point(|&x| x < q);
            assert_eq!(out[i], exp_lb, "batch mismatch at i={i}, q={q}");
        }
    }

    #[test]
    fn test_corner_sizes_and_boundaries() {
        let mut rng = SplitMix64(42);
        for &n in &[0usize, 1, 2, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65, 1024, 50_000] {
            let mut arr: Vec<u64> = (0..n).map(|_| rng.next() % 5_000_000).collect();
            arr.sort_unstable();
            let mut qs = vec![0, 1, u64::MAX - 1, u64::MAX];
            for i in 0..n.min(200) {
                if arr[i] > 0 { qs.push(arr[i] - 1); }
                qs.push(arr[i]);
                if arr[i] < u64::MAX { qs.push(arr[i] + 1); }
            }
            for _ in 0..200 { qs.push(rng.next() % 6_000_000); }
            verify_parity(&arr, &qs, BuildConfig { force_router: RouterMode::Auto, force_window: 16 });
            verify_parity(&arr, &qs, BuildConfig { force_router: RouterMode::Auto, force_window: 32 });
            verify_parity(&arr, &qs, BuildConfig { force_router: RouterMode::Auto, force_window: 64 });
        }
    }

    #[test]
    fn test_plateaus_and_extreme_span() {
        let vals = [0u64, 1, 1_000_000_000_000_000, 1u64 << 63, u64::MAX - 1, u64::MAX];
        let mut arr = Vec::new();
        for &v in &vals {
            arr.extend(std::iter::repeat(v).take(5000));
        }
        let mut qs = Vec::new();
        for i in 0..vals.len() {
            let v = vals[i];
            if v > 0 { qs.push(v - 1); }
            qs.push(v);
            if v < u64::MAX { qs.push(v + 1); }
            if i + 1 < vals.len() { qs.push(v + (vals[i + 1] - v) / 2); }
        }
        while qs.len() < 128 { qs.push(vals[qs.len() % vals.len()]); }
        verify_parity(&arr, &qs, BuildConfig::default());
    }

    #[test]
    fn test_all_routers_pareto_and_multitenant() {
        let mut rng = SplitMix64(0xdeadbeef);
        let mut pareto: Vec<u64> = (0..150_000)
            .map(|_| {
                let u = ((rng.next() >> 11) as f64 / 9007199254740992.0).max(1e-18);
                (u.powf(-1.0 / 1.15) * 1024.0).min(((1u64 << 62) - 1) as f64) as u64
            })
            .collect();
        pareto.sort_unstable();
        let qs_p: Vec<u64> = (0..2000).map(|i| pareto[(i * 73) % pareto.len()].wrapping_add(i as u64 & 1)).collect();
        let idx_p = ApexIndex::build(&pareto);
        assert_eq!(idx_p.router_mode(), RouterMode::FlatLog);
        verify_parity(&pareto, &qs_p, BuildConfig::default());

        let mut tenants = [0u64; 64];
        for t in 0..64 { tenants[t] = (rng.next() & ((1u64 << 22) - 1)) << 40; }
        tenants.sort_unstable();
        for t in 1..64 {
            if tenants[t] <= tenants[t - 1] { tenants[t] = tenants[t - 1] + (1u64 << 40); }
        }
        let mut mt: Vec<u64> = (0..300_000)
            .map(|_| {
                let r = rng.next();
                let tenant = tenants[(r & 63) as usize];
                let cluster = ((r >> 6) & 7) << 25;
                let jitter = (rng.next() & 0xFFFFF) + (rng.next() & 0xFFFFF);
                tenant | ((cluster + jitter) & ((1u64 << 28) - 1))
            })
            .collect();
        mt.sort_unstable();
        let qs_m: Vec<u64> = (0..2000).map(|i| mt[(i * 97) % mt.len()].wrapping_add(i as u64 & 3)).collect();
        verify_parity(&mt, &qs_m, BuildConfig::default());
        verify_parity(&mt, &qs_m, BuildConfig { force_router: RouterMode::FlatAffine, force_window: 32 });
        verify_parity(&mt, &qs_m, BuildConfig { force_router: RouterMode::FlatLog, force_window: 32 });
        verify_parity(&mt, &qs_m, BuildConfig { force_router: RouterMode::QuantileDirect, force_window: 16 });
        verify_parity(&mt, &qs_m, BuildConfig { force_router: RouterMode::QuantileZoom, force_window: 16 });
    }
}
