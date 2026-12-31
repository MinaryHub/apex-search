#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace apex_bench {

// Helper: 64-byte aligned vector wrapper (optional 2 MiB THP for fair A/B comparison)
template <typename T>
struct AlignedArray {
    T* ptr = nullptr;
    size_t len = 0;

    AlignedArray() = default;
    ~AlignedArray() { reset(); }
    AlignedArray(const AlignedArray&) = delete;
    AlignedArray& operator=(const AlignedArray&) = delete;
    AlignedArray(AlignedArray&& o) noexcept : ptr(o.ptr), len(o.len) {
        o.ptr = nullptr;
        o.len = 0;
    }
    AlignedArray& operator=(AlignedArray&& o) noexcept {
        if (this != &o) {
            reset();
            ptr = o.ptr;
            len = o.len;
            o.ptr = nullptr;
            o.len = 0;
        }
        return *this;
    }
    void allocate(size_t n, bool prefer_hugepage = false) {
        reset();
        if (n == 0) return;
        size_t raw_bytes = n * sizeof(T);
#if defined(__linux__) && defined(MADV_HUGEPAGE)
        constexpr size_t kHuge = 2ULL << 20;
        if (prefer_hugepage && raw_bytes >= kHuge) {
            size_t padded = (raw_bytes + kHuge - 1u) & ~(kHuge - 1u);
            void* p = std::aligned_alloc(kHuge, padded);
            if (p) {
                (void)madvise(p, padded, MADV_HUGEPAGE);
                ptr = static_cast<T*>(p);
                len = n;
                return;
            }
        }
#else
        (void)prefer_hugepage;
#endif
        size_t bytes = (raw_bytes + 63u) & ~size_t{63};
        ptr = static_cast<T*>(std::aligned_alloc(64, bytes));
        if (!ptr) throw std::bad_alloc();
        len = n;
    }
    void reset() noexcept {
        if (ptr) {
            std::free(ptr);
            ptr = nullptr;
            len = 0;
        }
    }
    size_t bytes() const noexcept { return len * sizeof(T); }
};

// ============================================================================
// Baseline 1: std::lower_bound
// ============================================================================
class StdLowerBound {
public:
    const uint64_t* data_ = nullptr;
    size_t n_ = 0;

    void build(const uint64_t* data, size_t n) {
        data_ = data;
        n_ = n;
    }
    inline size_t lower_bound(uint64_t key) const noexcept {
        return static_cast<size_t>(std::lower_bound(data_, data_ + n_, key) - data_);
    }
    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
    }
    size_t memory_bytes() const noexcept { return sizeof(*this); }
    const char* name() const noexcept { return "std::lower_bound"; }
};

// ============================================================================
// Baseline 2: Branchless Shar Binary Search + Dual Prefetch (+ MLP Batch)
// ============================================================================
class BranchlessSharPrefetch {
public:
    const uint64_t* data_ = nullptr;
    size_t n_ = 0;

    void build(const uint64_t* data, size_t n) {
        data_ = data;
        n_ = n;
    }

    inline size_t lower_bound(uint64_t key) const noexcept {
        if (n_ == 0) return 0;
        const uint64_t* base = data_;
        size_t len = n_;
        while (len > 1) {
            size_t half = len >> 1;
            __builtin_prefetch(base + half + (half >> 1), 0, 0);
            __builtin_prefetch(base + (half >> 1), 0, 0);
            base = (base[half] < key) ? (base + half) : base;
            len -= half;
        }
        return static_cast<size_t>(base - data_) + static_cast<size_t>(*base < key);
    }

    // Fair MLP-enabled batched branchless binary search (P = 16 interleaved queries)
    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        if (n_ == 0) {
            std::memset(out, 0, count * sizeof(size_t));
            return;
        }
        constexpr size_t P = 16;
        size_t i = 0;
        for (; i + P <= count; i += P) {
            const uint64_t* bases[P];
            uint64_t ks[P];
            for (size_t p = 0; p < P; ++p) {
                bases[p] = data_;
                ks[p] = keys[i + p];
            }
            size_t len = n_;
            while (len > 1) {
                size_t half = len >> 1;
                for (size_t p = 0; p < P; ++p) {
                    __builtin_prefetch(bases[p] + half, 0, 3);
                }
                for (size_t p = 0; p < P; ++p) {
                    bases[p] = (bases[p][half] < ks[p]) ? (bases[p] + half) : bases[p];
                }
                len -= half;
            }
            for (size_t p = 0; p < P; ++p) {
                out[i + p] = static_cast<size_t>(bases[p] - data_) +
                             static_cast<size_t>(*bases[p] < ks[p]);
            }
        }
        for (; i < count; ++i) out[i] = lower_bound(keys[i]);
    }

    size_t memory_bytes() const noexcept { return sizeof(*this); }
    const char* name() const noexcept { return "BranchlessShar"; }
};

// ============================================================================
// Baseline 3: Eytzinger Cache-Friendly BFS Layout (64B-Aligned + 4-Level Prefetch)
// ============================================================================
class EytzingerLayout {
public:
    AlignedArray<uint64_t> tree_;
    size_t n_ = 0;
    uint32_t h_ = 0;
    size_t bottom_ = 0;

    void build(const uint64_t* data, size_t n) {
        n_ = n;
        if (n == 0) return;
        tree_.allocate(n + 1);
        tree_.ptr[0] = 0;
        size_t pos = 0;
        fill_inorder(data, 1, pos);
        h_ = 63u - static_cast<uint32_t>(__builtin_clzll(n));
        bottom_ = n - ((size_t{1} << h_) - 1);
    }

    inline size_t bfs_to_inorder(size_t k) const noexcept {
        if (k == 0) return n_;
        uint32_t d = 63u - static_cast<uint32_t>(__builtin_clzll(k));
        size_t p = k - (size_t{1} << d);
        size_t full_rank = ((2 * p + 1) << (h_ - d)) - 1;
        size_t leaves_before = (full_rank + 1) >> 1;
        size_t deleted_before = (leaves_before > bottom_) ? (leaves_before - bottom_) : 0;
        return full_rank - deleted_before;
    }

    inline size_t lower_bound(uint64_t key) const noexcept {
        if (n_ == 0) return 0;
        const uint64_t* t = tree_.ptr;
        size_t k = 1;
        while (k <= n_) {
            __builtin_prefetch(t + (k << 4), 0, 0);
            k = (k << 1) + static_cast<size_t>(t[k] < key);
        }
        k >>= static_cast<uint32_t>(__builtin_ffsll(static_cast<long long>(~k)));
        return bfs_to_inorder(k);
    }

    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        if (n_ == 0) {
            std::memset(out, 0, count * sizeof(size_t));
            return;
        }
        constexpr size_t P = 16;
        const uint64_t* t = tree_.ptr;
        size_t i = 0;
        for (; i + P <= count; i += P) {
            size_t ks_idx[P];
            uint64_t qk[P];
            for (size_t p = 0; p < P; ++p) {
                ks_idx[p] = 1;
                qk[p] = keys[i + p];
            }
            for (uint32_t lvl = 0; lvl < h_; ++lvl) {
                for (size_t p = 0; p < P; ++p) {
                    __builtin_prefetch(t + ks_idx[p], 0, 3);
                }
                for (size_t p = 0; p < P; ++p) {
                    ks_idx[p] = (ks_idx[p] << 1) + static_cast<size_t>(t[ks_idx[p]] < qk[p]);
                }
            }
            // Final deepest level (may exceed n_)
            for (size_t p = 0; p < P; ++p) {
                size_t k = ks_idx[p];
                if (k <= n_) {
                    k = (k << 1) + static_cast<size_t>(t[k] < qk[p]);
                }
                k >>= static_cast<uint32_t>(__builtin_ffsll(static_cast<long long>(~k)));
                out[i + p] = bfs_to_inorder(k);
            }
        }
        for (; i < count; ++i) out[i] = lower_bound(keys[i]);
    }

    size_t memory_bytes() const noexcept { return sizeof(*this) + tree_.bytes(); }
    const char* name() const noexcept { return "EytzingerLayout"; }

private:
    void fill_inorder(const uint64_t* data, size_t k, size_t& pos) {
        if (k <= n_) {
            fill_inorder(data, k << 1, pos);
            tree_.ptr[k] = data[pos++];
            fill_inorder(data, (k << 1) + 1, pos);
        }
    }
};

// ============================================================================
// Baseline 4: Static AVX-512 16-Way B-Tree (S-Tree, 128B Nodes, Zero-Copy Leaf)
// ============================================================================
class STreeAVX512 {
public:
    static constexpr size_t B = 16;

    const uint64_t* data_ = nullptr;
    size_t n_ = 0;
    uint64_t max_key_ = 0;
    std::vector<AlignedArray<uint64_t>> levels_; // levels_[0] = root (1 node), ..., levels_.back() = above leaves

    void build(const uint64_t* data, size_t n, bool use_hugepage = false) {
        levels_.clear();
        data_ = data;
        n_ = n;
        if (n == 0) return;
        max_key_ = data[n - 1];
        if (n <= B) return;

        // Build bottom-up: each entry i in node j stores the MAX key of child block (j*16 + i)
        std::vector<AlignedArray<uint64_t>> bottom_up;
        size_t num_leaf_blocks = (n + B - 1) / B;
        size_t cur_children = num_leaf_blocks;
        size_t child_span = B;

        while (cur_children > 1) {
            size_t num_nodes = (cur_children + B - 1) / B;
            AlignedArray<uint64_t> lvl;
            lvl.allocate(num_nodes * B, use_hugepage);
            for (size_t node = 0; node < num_nodes; ++node) {
                for (size_t slot = 0; slot < B; ++slot) {
                    size_t child_idx = node * B + slot;
                    size_t start_elem = child_idx * child_span;
                    if (start_elem >= n) {
                        lvl.ptr[node * B + slot] = std::numeric_limits<uint64_t>::max();
                    } else {
                        size_t end_elem = std::min(start_elem + child_span - 1, n - 1);
                        lvl.ptr[node * B + slot] = data[end_elem];
                    }
                }
            }
            bottom_up.push_back(std::move(lvl));
            cur_children = num_nodes;
            child_span *= B;
        }

        // Reverse so levels_[0] is root
        levels_.reserve(bottom_up.size());
        for (size_t i = bottom_up.size(); i > 0; --i) {
            levels_.push_back(std::move(bottom_up[i - 1]));
        }
    }

    static inline uint32_t node_count_lt_16(const uint64_t* ptr, uint64_t key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        __m512i v0 = _mm512_loadu_si512(static_cast<const void*>(ptr));
        __m512i v1 = _mm512_loadu_si512(static_cast<const void*>(ptr + 8));
        uint32_t m0 = static_cast<uint32_t>(_mm512_cmplt_epu64_mask(v0, vk));
        uint32_t m1 = static_cast<uint32_t>(_mm512_cmplt_epu64_mask(v1, vk));
        return static_cast<uint32_t>(_mm_popcnt_u32(m0 | (m1 << 8)));
#else
        uint32_t c = 0;
        for (size_t i = 0; i < 16; ++i) c += static_cast<uint32_t>(ptr[i] < key);
        return c;
#endif
    }

    inline size_t leaf_scan(size_t block_idx, uint64_t key) const noexcept {
        size_t start = block_idx * B;
        if (__builtin_expect(start + B <= n_, 1)) {
            return start + node_count_lt_16(data_ + start, key);
        }
        size_t c = 0;
        for (size_t i = start; i < n_; ++i) c += static_cast<size_t>(data_[i] < key);
        return start + c;
    }

    inline size_t lower_bound(uint64_t key) const noexcept {
        if (__builtin_expect(n_ == 0 || key > max_key_, 0)) return n_;
        size_t idx = 0;
        const size_t depth = levels_.size();
        for (size_t lvl = 0; lvl < depth; ++lvl) {
            uint32_t off = node_count_lt_16(levels_[lvl].ptr + idx * B, key);
            idx = idx * B + off;
        }
        return leaf_scan(idx, key);
    }

    // Software-pipelined MLP batch search (P = 16 queries descending level-by-level)
    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        if (n_ == 0 || levels_.empty()) {
            for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
            return;
        }
        constexpr size_t P = 16;
        const size_t depth = levels_.size();
        size_t i = 0;
        for (; i + P <= count; i += P) {
            size_t idx[P];
            uint64_t qk[P];
            for (size_t p = 0; p < P; ++p) {
                idx[p] = 0;
                qk[p] = keys[i + p];
            }
            for (size_t lvl = 0; lvl < depth; ++lvl) {
                const uint64_t* lptr = levels_[lvl].ptr;
                if (lvl > 0) {
                    for (size_t p = 0; p < P; ++p) {
                        const uint64_t* addr = lptr + idx[p] * B;
                        _mm_prefetch(reinterpret_cast<const char*>(addr), _MM_HINT_T0);
                        _mm_prefetch(reinterpret_cast<const char*>(addr + 8), _MM_HINT_T0);
                    }
                }
                for (size_t p = 0; p < P; ++p) {
                    uint64_t ck = (qk[p] > max_key_) ? max_key_ : qk[p];
                    idx[p] = idx[p] * B + node_count_lt_16(lptr + idx[p] * B, ck);
                }
            }
            // Prefetch all 16 leaf blocks
            for (size_t p = 0; p < P; ++p) {
                size_t start = idx[p] * B;
                if (start < n_) {
                    _mm_prefetch(reinterpret_cast<const char*>(data_ + start), _MM_HINT_T0);
                    if (start + 8 < n_) {
                        _mm_prefetch(reinterpret_cast<const char*>(data_ + start + 8), _MM_HINT_T0);
                    }
                }
            }
            for (size_t p = 0; p < P; ++p) {
                out[i + p] = (qk[p] > max_key_) ? n_ : leaf_scan(idx[p], qk[p]);
            }
        }
        for (; i < count; ++i) out[i] = lower_bound(keys[i]);
    }

    size_t memory_bytes() const noexcept {
        size_t total = sizeof(*this);
        for (const auto& l : levels_) total += l.bytes();
        return total;
    }
    const char* name() const noexcept { return "STreeAVX512"; }
};

// ============================================================================
// Baseline 5: Guarded Adaptive Interpolation Search (Secant + Gallop + Shar)
// ============================================================================
class GuardedInterpolation {
public:
    const uint64_t* data_ = nullptr;
    size_t n_ = 0;

    void build(const uint64_t* data, size_t n) {
        data_ = data;
        n_ = n;
    }

    inline size_t lower_bound(uint64_t key) const noexcept {
        if (n_ == 0) return 0;
        if (key <= data_[0]) return 0;
        if (key > data_[n_ - 1]) return n_;

        size_t lo = 0;
        size_t hi = n_ - 1;

        // Up to 4 guarded interpolation probes (prevents O(N) blowup on skewed data)
        for (int iter = 0; iter < 4 && (hi - lo) > 32; ++iter) {
            uint64_t vlo = data_[lo];
            uint64_t vhi = data_[hi];
            if (key <= vlo) {
                hi = lo;
                break;
            }
            if (vhi <= vlo) break; // duplicate plateau

            using u128 = unsigned __int128;
            size_t span = hi - lo;
            size_t offset = static_cast<size_t>(
                (static_cast<u128>(key - vlo) * static_cast<u128>(span)) /
                static_cast<u128>(vhi - vlo));
            size_t mid = lo + offset;
            if (mid <= lo) mid = lo + 1;
            if (mid >= hi) mid = hi - 1;

            if (data_[mid] < key) {
                // Exponential galloping forward if close
                size_t step = 8;
                size_t probe = mid;
                while (probe + step < hi && data_[probe + step] < key) {
                    probe += step;
                    step <<= 1;
                    if (step > (hi - probe) / 2) break;
                }
                lo = probe + 1;
                if (probe + step < hi && data_[probe + step] >= key) {
                    hi = probe + step;
                }
            } else {
                // Exponential galloping backward
                size_t step = 8;
                size_t probe = mid;
                while (probe > lo + step && data_[probe - step] >= key) {
                    probe -= step;
                    step <<= 1;
                    if (step > (probe - lo) / 2) break;
                }
                hi = probe;
                if (probe > lo + step && data_[probe - step] < key) {
                    lo = probe - step + 1;
                }
            }
        }

        // Branchless Shar finish on [lo, hi]
        const uint64_t* base = data_ + lo;
        size_t len = hi - lo + 1;
        while (len > 1) {
            size_t half = len >> 1;
            base = (base[half] < key) ? (base + half) : base;
            len -= half;
        }
        return static_cast<size_t>(base - data_) + static_cast<size_t>(*base < key);
    }

    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
    }

    size_t memory_bytes() const noexcept { return sizeof(*this); }
    const char* name() const noexcept { return "GuardedInterp"; }
};

// ============================================================================
// Baseline 6: RadixSpline (Kipf et al., SIGMOD/aiDM 2020 — 18-bit Radix, eps=16)
// ============================================================================
class RadixSplineIndex {
public:
    static constexpr uint32_t kRadixBits = 18;
    static constexpr size_t   kMaxError  = 16;

    struct Coord {
        uint64_t x;
        double   y;
    };

    const uint64_t* data_ = nullptr;
    size_t n_ = 0;
    uint64_t min_key_ = 0;
    uint64_t max_key_ = 0;
    uint32_t num_shift_bits_ = 0;
    std::vector<uint32_t> radix_table_;
    std::vector<Coord> spline_points_;

    void build(const uint64_t* data, size_t n) {
        data_ = data;
        n_ = n;
        radix_table_.clear();
        spline_points_.clear();
        if (n == 0) return;

        min_key_ = data[0];
        max_key_ = data[n - 1];
        uint64_t diff = max_key_ - min_key_;
        uint32_t active_bits = (diff == 0) ? 0u : (64u - static_cast<uint32_t>(__builtin_clzll(diff)));
        num_shift_bits_ = (active_bits > kRadixBits) ? (active_bits - kRadixBits) : 0u;

        // Deduplicate to first-occurrence run heads so RadixSpline is 100% duplicate-safe!
        // Build greedy corridor spline over (v_r, p_r) with error bound kMaxError
        struct Pt { uint64_t x; size_t y; };
        std::vector<Pt> pts;
        pts.reserve(std::min<size_t>(n, 1u << 20));
        pts.push_back({data[0], 0});
        for (size_t i = 1; i < n; ++i) {
            if (data[i] != data[i - 1]) {
                pts.push_back({data[i], i});
            }
        }

        // Standard RadixSpline greedy corridor builder on distinct run heads
        spline_points_.push_back({pts[0].x, static_cast<double>(pts[0].y)});
        if (pts.size() > 1) {
            Coord upper_limit{0, 0};
            Coord lower_limit{0, 0};
            bool has_limits = false;
            Coord prev_pt = spline_points_.back();

            auto cross = [](const Coord& a, const Coord& b, const Coord& c) -> long double {
                long double dx1 = static_cast<long double>(b.x - a.x);
                long double dy1 = static_cast<long double>(b.y - a.y);
                long double dx2 = static_cast<long double>(c.x - a.x);
                long double dy2 = static_cast<long double>(c.y - a.y);
                return dx1 * dy2 - dy1 * dx2;
            };

            for (size_t i = 1; i < pts.size(); ++i) {
                Coord cur{pts[i].x, static_cast<double>(pts[i].y)};
                const Coord& base = spline_points_.back();

                // Also guard the step corner (pts[i-1].x + 1, pts[i].y) if gap > 1
                Coord left_corner{pts[i - 1].x + 1ULL, static_cast<double>(pts[i].y)};
                auto fits = [&](const Coord& p) -> bool {
                    if (!has_limits) return true;
                    // p must be clockwise or on upper_limit, and counter-clockwise or on lower_limit
                    return cross(base, upper_limit, p) <= 0.0L &&
                           cross(base, lower_limit, p) >= 0.0L;
                };

                bool ok = fits(cur) && (cur.x == left_corner.x || fits(left_corner));
                if (!ok) {
                    spline_points_.push_back(prev_pt);
                    has_limits = false;
                }

                const Coord& nb = spline_points_.back();
                auto update_limits = [&](const Coord& p) {
                    if (p.x <= nb.x) return;
                    Coord up{p.x, p.y + static_cast<double>(kMaxError)};
                    Coord lo{p.x, std::max(0.0, p.y - static_cast<double>(kMaxError))};
                    if (!has_limits) {
                        upper_limit = up;
                        lower_limit = lo;
                        has_limits = true;
                    } else {
                        if (cross(nb, upper_limit, up) < 0.0L) upper_limit = up;
                        if (cross(nb, lower_limit, lo) > 0.0L) lower_limit = lo;
                    }
                };

                if (cur.x > left_corner.x) update_limits(left_corner);
                update_limits(cur);
                prev_pt = cur;
            }
            if (spline_points_.back().x != pts.back().x) {
                spline_points_.push_back({pts.back().x, static_cast<double>(pts.back().y)});
            }
        }

        // Build 18-bit prefix radix table
        const size_t max_prefix = static_cast<size_t>((max_key_ - min_key_) >> num_shift_bits_);
        radix_table_.assign(max_prefix + 2, static_cast<uint32_t>(spline_points_.size()));
        uint32_t prev_p = 0;
        radix_table_[0] = 0;
        for (size_t i = 0; i < spline_points_.size(); ++i) {
            uint32_t cur_p = static_cast<uint32_t>((spline_points_[i].x - min_key_) >> num_shift_bits_);
            if (cur_p > prev_p) {
                for (uint32_t p = prev_p + 1; p <= cur_p; ++p) {
                    radix_table_[p] = static_cast<uint32_t>(i);
                }
                prev_p = cur_p;
            }
        }
        for (size_t p = prev_p + 1; p < radix_table_.size(); ++p) {
            radix_table_[p] = static_cast<uint32_t>(spline_points_.size());
        }
    }

    inline size_t lower_bound(uint64_t key) const noexcept {
        if (n_ == 0 || key <= min_key_) return 0;
        if (key > max_key_) return n_;

        const size_t S = spline_points_.size();
        if (S <= 1) return 0;

        uint32_t p = static_cast<uint32_t>((key - min_key_) >> num_shift_bits_);
        uint32_t lo = radix_table_[p];
        uint32_t hi = radix_table_[p + 1];

        // Find smallest index s in [lo, hi] such that spline_points_[s].x >= key
        uint32_t s;
        if (hi - lo <= 16) {
            s = lo;
            while (s < hi && spline_points_[s].x < key) ++s;
        } else {
            uint32_t l = lo, r = hi;
            while (l < r) {
                uint32_t m = l + ((r - l) >> 1);
                if (spline_points_[m].x < key) l = m + 1;
                else r = m;
            }
            s = l;
        }

        size_t est;
        if (s == 0) {
            est = static_cast<size_t>(spline_points_[0].y);
        } else if (s >= S) {
            est = static_cast<size_t>(spline_points_[S - 1].y);
        } else {
            const Coord& down = spline_points_[s - 1];
            const Coord& up = spline_points_[s];
            double dx = static_cast<double>(up.x - down.x);
            double dy = up.y - down.y;
            double slope = (dx > 0.0) ? (dy / dx) : 0.0;
            double pred = down.y + static_cast<double>(key - down.x) * slope;
            est = (pred < 0.0) ? 0 : static_cast<size_t>(pred);
            if (est >= n_) est = n_ - 1;
        }

        // Bounded search around est (±kMaxError + 2 safety margin for FP53 rounding)
        constexpr size_t kMargin = kMaxError + 4;
        size_t bl = (est > kMargin) ? (est - kMargin) : 0;
        size_t br = std::min(n_, est + kMargin + 1);
        // Guard against extreme FP53 drift on 64-bit keys by expanding if needed
        while (bl > 0 && data_[bl] >= key) bl = (bl > kMargin) ? (bl - kMargin) : 0;
        while (br < n_ && data_[br - 1] < key) br = std::min(n_, br + kMargin);

        const uint64_t* base = data_ + bl;
        size_t len = br - bl;
        while (len > 1) {
            size_t half = len >> 1;
            base = (base[half] < key) ? (base + half) : base;
            len -= half;
        }
        return static_cast<size_t>(base - data_) + static_cast<size_t>(*base < key);
    }

    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
    }

    size_t memory_bytes() const noexcept {
        return sizeof(*this) + radix_table_.size() * sizeof(uint32_t) +
               spline_points_.size() * sizeof(Coord);
    }
    const char* name() const noexcept { return "RadixSpline"; }
};

// ============================================================================
// Baseline 7: Recursive PGM-Index (Ferragina & Vinciguerra, PVLDB 2020)
// ============================================================================
class PGMIndex {
public:
    static constexpr int64_t kEpsLeaf = 16;
    static constexpr int64_t kEpsRec  = 4;

    struct Segment {
        uint64_t key;
        double   slope;
        int64_t  intercept;
    };

    const uint64_t* data_ = nullptr;
    size_t n_ = 0;
    uint64_t min_key_ = 0;
    uint64_t max_key_ = 0;
    std::vector<std::vector<Segment>> levels_; // levels_[0] = leaf PLA, levels_.back() = top

    static std::vector<Segment> build_pla_level(
        const std::vector<std::pair<uint64_t, size_t>>& pts, int64_t eps) {
        std::vector<Segment> segs;
        if (pts.empty()) return segs;

        size_t i = 0;
        const size_t m = pts.size();
        while (i < m) {
            const uint64_t x0 = (i == 0) ? pts[0].first : (pts[i - 1].first + 1ULL);
            const int64_t y0 = static_cast<int64_t>(pts[i].second);

            int64_t lo_n = 0;
            uint64_t lo_d = 1;
            int64_t hi_n = 1;
            uint64_t hi_d = 0; // +infinity

            auto try_pt = [&](uint64_t x, int64_t y,
                              int64_t& cn_lo, uint64_t& cd_lo,
                              int64_t& cn_hi, uint64_t& cd_hi) -> bool {
                uint64_t dx = x - x0;
                if (dx == 0) {
                    int64_t d = y - y0;
                    return d >= -eps && d <= eps;
                }
                int64_t dy = y - y0;
                int64_t clo = dy - eps;
                int64_t chi = dy + eps;
                if (chi < 0) return false;

                int64_t nln = cn_lo;
                uint64_t nld = cd_lo;
                if (clo > 0) {
                    __int128 lhs = static_cast<__int128>(clo) *
                                   static_cast<__int128>(static_cast<unsigned __int128>(cd_lo));
                    __int128 rhs = static_cast<__int128>(cn_lo) *
                                   static_cast<__int128>(static_cast<unsigned __int128>(dx));
                    if (lhs > rhs) {
                        nln = clo;
                        nld = dx;
                    }
                }

                int64_t nhn = cn_hi;
                uint64_t nhd = cd_hi;
                if (cd_hi == 0) {
                    nhn = chi;
                    nhd = dx;
                } else {
                    __int128 lhs = static_cast<__int128>(chi) *
                                   static_cast<__int128>(static_cast<unsigned __int128>(cd_hi));
                    __int128 rhs = static_cast<__int128>(cn_hi) *
                                   static_cast<__int128>(static_cast<unsigned __int128>(dx));
                    if (lhs < rhs) {
                        nhn = chi;
                        nhd = dx;
                    }
                }

                if (nhd != 0) {
                    __int128 lc = static_cast<__int128>(nln) *
                                  static_cast<__int128>(static_cast<unsigned __int128>(nhd));
                    __int128 hc = static_cast<__int128>(nhn) *
                                  static_cast<__int128>(static_cast<unsigned __int128>(nld));
                    if (lc > hc) return false;
                }
                cn_lo = nln; cd_lo = nld;
                cn_hi = nhn; cd_hi = nhd;
                return true;
            };

            if (pts[i].first > x0) {
                try_pt(pts[i].first, y0, lo_n, lo_d, hi_n, hi_d);
            }

            size_t j = i + 1;
            for (; j < m; ++j) {
                int64_t tln = lo_n, thn = hi_n;
                uint64_t tld = lo_d, thd = hi_d;
                uint64_t xl = pts[j - 1].first + 1ULL;
                uint64_t xr = pts[j].first;
                int64_t yj = static_cast<int64_t>(pts[j].second);
                bool ok = try_pt(xl, yj, tln, tld, thn, thd);
                if (ok && xr > xl) ok = try_pt(xr, yj, tln, tld, thn, thd);
                if (!ok) break;
                lo_n = tln; lo_d = tld;
                hi_n = thn; hi_d = thd;
            }

            double slope = 0.0;
            if (hi_d != 0) {
                double s_lo = static_cast<double>(lo_n) / static_cast<double>(lo_d);
                double s_hi = static_cast<double>(hi_n) / static_cast<double>(hi_d);
                slope = 0.5 * (s_lo + s_hi);
            }
            segs.push_back(Segment{x0, slope, y0});
            i = j;
        }
        return segs;
    }

    void build(const uint64_t* data, size_t n) {
        levels_.clear();
        data_ = data;
        n_ = n;
        if (n == 0) return;
        min_key_ = data[0];
        max_key_ = data[n - 1];

        std::vector<std::pair<uint64_t, size_t>> pts;
        pts.reserve(std::min<size_t>(n, 1u << 20));
        pts.emplace_back(data[0], 0);
        for (size_t i = 1; i < n; ++i) {
            if (data[i] != data[i - 1]) pts.emplace_back(data[i], i);
        }

        auto lvl = build_pla_level(pts, kEpsLeaf);
        levels_.push_back(std::move(lvl));

        // Recursively index upper levels until top level has <= 16 segments
        while (levels_.back().size() > 16) {
            const auto& prev = levels_.back();
            std::vector<std::pair<uint64_t, size_t>> upper_pts;
            upper_pts.reserve(prev.size());
            for (size_t i = 0; i < prev.size(); ++i) {
                upper_pts.emplace_back(prev[i].key, i);
            }
            auto next_lvl = build_pla_level(upper_pts, kEpsRec);
            if (next_lvl.size() >= prev.size()) break;
            levels_.push_back(std::move(next_lvl));
        }
    }

    static inline size_t pred_pos(const Segment& seg, uint64_t key, size_t limit) noexcept {
        double p = static_cast<double>(seg.intercept) +
                   static_cast<double>(key - seg.key) * seg.slope;
        if (p <= 0.0) return 0;
        size_t res = static_cast<size_t>(p);
        return (res >= limit) ? (limit - 1) : res;
    }

    inline size_t lower_bound(uint64_t key) const noexcept {
        if (n_ == 0 || key <= min_key_) return 0;
        if (key > max_key_) return n_;

        // Top level search (<= 16 segments)
        const auto& top = levels_.back();
        size_t seg_idx = 0;
        while (seg_idx + 1 < top.size() && top[seg_idx + 1].key <= key) ++seg_idx;

        // Descend recursive levels
        for (size_t l = levels_.size() - 1; l > 0; --l) {
            const Segment& seg = levels_[l][seg_idx];
            const auto& child = levels_[l - 1];
            const size_t cn = child.size();
            size_t est = pred_pos(seg, key, cn);

            constexpr size_t kM = static_cast<size_t>(kEpsRec) + 3;
            size_t lo = (est > kM) ? (est - kM) : 0;
            size_t hi = std::min(cn - 1, est + kM);
            while (lo > 0 && child[lo].key > key) lo = (lo > kM) ? (lo - kM) : 0;
            while (hi + 1 < cn && child[hi + 1].key <= key) hi = std::min(cn - 1, hi + kM);

            // Largest index in [lo, hi] with child[idx].key <= key
            size_t len = hi - lo;
            while (len > 0) {
                size_t half = (len + 1) >> 1;
                size_t mid = lo + half;
                lo = (child[mid].key <= key) ? mid : lo;
                len = (child[mid].key <= key) ? (len - half) : (half - 1);
            }
            seg_idx = lo;
        }

        // Leaf prediction on data_
        const Segment& leaf_seg = levels_[0][seg_idx];
        size_t est = pred_pos(leaf_seg, key, n_);
        constexpr size_t kM = static_cast<size_t>(kEpsLeaf) + 3;
        size_t bl = (est > kM) ? (est - kM) : 0;
        size_t br = std::min(n_, est + kM + 1);
        while (bl > 0 && data_[bl] >= key) bl = (bl > kM) ? (bl - kM) : 0;
        while (br < n_ && data_[br - 1] < key) br = std::min(n_, br + kM);

        const uint64_t* base = data_ + bl;
        size_t len = br - bl;
        while (len > 1) {
            size_t half = len >> 1;
            base = (base[half] < key) ? (base + half) : base;
            len -= half;
        }
        return static_cast<size_t>(base - data_) + static_cast<size_t>(*base < key);
    }

    void lower_bound_batch(const uint64_t* keys, size_t count, size_t* out) const noexcept {
        for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
    }

    size_t memory_bytes() const noexcept {
        size_t total = sizeof(*this);
        for (const auto& l : levels_) total += l.size() * sizeof(Segment);
        return total;
    }
    const char* name() const noexcept { return "PGMIndex"; }
};

} // namespace apex_bench
