#pragma once

#include "apex/apex_search.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace apex {

// ============================================================================
// 1. L1d-Resident SIMD-Accelerated Sorted Micro-Buffer (SimdSortedBuffer)
// ============================================================================
// Supports up to MaxCap (<= 4096) elements with O(1) 2-step AVX-512 search:
//   - Block summary `block_max_[64]` (512 B in L1d) -> 1x 64-lane AVX-512 compare
//   - Target 64-element block in `u64_[]` (512 B in L1d) -> 1x 64-lane AVX-512 compare
//   Total: ~8 CPU cycles (~4 ns) for exact lower_bound / upper_bound on up to 4096 keys!

template <typename T, size_t MaxCap = 4096>
class SimdSortedBuffer {
    static_assert(MaxCap >= 64 && MaxCap <= 4096 && (MaxCap % 64 == 0));

public:
    SimdSortedBuffer() {
        u64_.allocate(MaxCap + 64u, false);
        vals_.allocate(MaxCap, false);
        std::fill_n(u64_.data(), MaxCap + 64u, std::numeric_limits<uint64_t>::max());
        std::fill_n(block_max_, 64u, std::numeric_limits<uint64_t>::max());
    }

    SimdSortedBuffer(const SimdSortedBuffer&) = delete;
    SimdSortedBuffer& operator=(const SimdSortedBuffer&) = delete;
    SimdSortedBuffer(SimdSortedBuffer&&) noexcept = default;
    SimdSortedBuffer& operator=(SimdSortedBuffer&&) noexcept = default;

    [[nodiscard]] inline size_t size() const noexcept { return size_; }
    [[nodiscard]] inline bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] inline bool full() const noexcept { return size_ >= MaxCap; }
    [[nodiscard]] inline const T* vals() const noexcept { return vals_.data(); }
    [[nodiscard]] inline const uint64_t* u64s() const noexcept { return u64_.data(); }

    void clear() noexcept {
        if (size_ == 0) return;
        const size_t clear_n = ((size_ + 63u) & ~size_t{63});
        std::fill_n(u64_.data(), clear_n, std::numeric_limits<uint64_t>::max());
        const size_t num_blks = clear_n >> 6;
        std::fill_n(block_max_, num_blks, std::numeric_limits<uint64_t>::max());
        size_ = 0;
    }

    [[nodiscard]] inline size_t lower_bound_u64(uint64_t u) const noexcept {
        if (__builtin_expect(size_ == 0, 0)) return 0;
        if (size_ <= 64u) {
            return static_cast<size_t>(detail::count_lt_u64_64(u64_.data(), u));
        }
        const size_t last_blk = (size_ - 1u) >> 6;
        size_t blk = static_cast<size_t>(detail::count_lt_u64_64(block_max_, u));
        blk = (blk > last_blk) ? last_blk : blk;
        return (blk << 6) + static_cast<size_t>(detail::count_lt_u64_64(u64_.data() + (blk << 6), u));
    }

    [[nodiscard]] inline size_t upper_bound_u64(uint64_t u) const noexcept {
        if (__builtin_expect(size_ == 0, 0)) return 0;
        if (__builtin_expect(u == std::numeric_limits<uint64_t>::max(), 0)) return size_;
        return lower_bound_u64(u + 1ULL);
    }

    [[nodiscard]] inline size_t lower_bound(T key) const noexcept {
        return lower_bound_u64(KeyTraits<T>::to_u64(key));
    }

    [[nodiscard]] inline size_t upper_bound(T key) const noexcept {
        return upper_bound_u64(KeyTraits<T>::to_u64(key));
    }

    [[nodiscard]] inline bool contains_u64(uint64_t u) const noexcept {
        if (size_ == 0) return false;
        const size_t pos = lower_bound_u64(u);
        return pos < size_ && u64_[pos] == u;
    }

    [[nodiscard]] inline bool contains(T key) const noexcept {
        return contains_u64(KeyTraits<T>::to_u64(key));
    }

    [[nodiscard]] inline size_t count_u64(uint64_t u) const noexcept {
        if (size_ == 0) return 0;
        const size_t lo = lower_bound_u64(u);
        if (lo >= size_ || u64_[lo] != u) return 0;
        return upper_bound_u64(u) - lo;
    }

    inline void insert(T val) noexcept {
        assert(size_ < MaxCap);
        const uint64_t u = KeyTraits<T>::to_u64(val);
        const size_t pos = upper_bound_u64(u);
        const size_t tail = size_ - pos;
        if (tail > 0) {
            std::memmove(u64_.data() + pos + 1u, u64_.data() + pos, tail * sizeof(uint64_t));
            std::memmove(vals_.data() + pos + 1u, vals_.data() + pos, tail * sizeof(T));
        }
        u64_[pos] = u;
        vals_[pos] = val;
        ++size_;
        refresh_blocks_from(pos >> 6);
    }

    inline bool erase_one_u64(uint64_t u) noexcept {
        if (size_ == 0) return false;
        const size_t pos = lower_bound_u64(u);
        if (pos >= size_ || u64_[pos] != u) return false;
        const size_t tail = size_ - pos - 1u;
        if (tail > 0) {
            std::memmove(u64_.data() + pos, u64_.data() + pos + 1u, tail * sizeof(uint64_t));
            std::memmove(vals_.data() + pos, vals_.data() + pos + 1u, tail * sizeof(T));
        }
        --size_;
        u64_[size_] = std::numeric_limits<uint64_t>::max();
        refresh_blocks_after_erase(pos >> 6);
        return true;
    }

    inline bool erase_one(T val) noexcept {
        return erase_one_u64(KeyTraits<T>::to_u64(val));
    }

    [[nodiscard]] size_t memory_bytes() const noexcept {
        return sizeof(*this) + u64_.bytes() + vals_.bytes();
    }

private:
    inline void refresh_blocks_from(size_t start_blk) noexcept {
        const size_t last_blk = (size_ - 1u) >> 6;
        for (size_t b = start_blk; b < last_blk; ++b) {
            block_max_[b] = u64_[(b << 6) + 63u];
        }
        block_max_[last_blk] = u64_[size_ - 1u];
    }

    inline void refresh_blocks_after_erase(size_t start_blk) noexcept {
        if (size_ == 0) {
            block_max_[0] = std::numeric_limits<uint64_t>::max();
            return;
        }
        const size_t last_blk = (size_ - 1u) >> 6;
        for (size_t b = start_blk; b < last_blk; ++b) {
            block_max_[b] = u64_[(b << 6) + 63u];
        }
        block_max_[last_blk] = u64_[size_ - 1u];
        if (last_blk + 1u < 64u) {
            block_max_[last_blk + 1u] = std::numeric_limits<uint64_t>::max();
        }
    }

    alignas(64) uint64_t block_max_[64]{};
    AlignedBuffer<uint64_t> u64_;
    AlignedBuffer<T> vals_;
    size_t size_ = 0;
};

// ============================================================================
// 2. 3-Tier Algebraic Rank-Decomposed Dynamic APEX-Search Index
// ============================================================================
// Maintains a dynamic sorted multiset M = (L2 ⊎ L1_Add ⊎ L0_Add) \ (L1_Del ⊎ L0_Del)
// with the strict sub-multiset invariant E = (L1_Del ⊎ L0_Del) ⊆ A = (L2 ⊎ L1_Add ⊎ L0_Add).
//
// Algebraic Rank Decomposition Theorem:
//   For every key k,
//     lower_bound(M, k) = (lb(L2, k) + lb(L1_Add, k) + lb(L0_Add, k))
//                       - (lb(L1_Del, k) + lb(L0_Del, k))
//   giving O(1)-tier exact dynamic order-statistic rank, O(1) L1d tombstone
//   cancellation, and full 2 MiB HugePage + AVX-512 MLP batch throughput!

struct DynamicConfig {
    size_t l1_compaction_min = 65'536; // minimum total L1 delta entries before compact()
    size_t l1_ratio_denom    = 16;     // compact when |L1_Add| + |L1_Del| >= max(min, |L2|/denom)
};

struct DynamicStats {
    size_t live_size      = 0;
    size_t l2_size        = 0;
    size_t l1_add_size    = 0;
    size_t l1_del_size    = 0;
    size_t l0_add_size    = 0;
    size_t l0_del_size    = 0;
    size_t l0_flushes     = 0;
    size_t compactions    = 0;
    size_t l0_cancels     = 0;
};

template <typename T = uint64_t, size_t L0Cap = 4096>
class DynamicApexIndex {
public:
    explicit DynamicApexIndex(DynamicConfig cfg = {}) : cfg_(cfg) {}

    DynamicApexIndex(const T* sorted_data, size_t n, DynamicConfig cfg = {})
        : cfg_(cfg) {
        build_from_sorted(sorted_data, n);
    }

    explicit DynamicApexIndex(std::span<const T> sorted_data, DynamicConfig cfg = {})
        : cfg_(cfg) {
        build_from_sorted(sorted_data.data(), sorted_data.size());
    }

    DynamicApexIndex(const DynamicApexIndex&) = delete;
    DynamicApexIndex& operator=(const DynamicApexIndex&) = delete;

    void build_from_sorted(const T* sorted_data, size_t n) {
        l0_add_.clear();
        l0_del_.clear();
        l1_add_idx_ = ApexIndex<T>();
        l1_del_idx_ = ApexIndex<T>();
        l1_add_data_.reset();
        l1_del_data_.reset();

        l2_data_ = HugePageBuffer<T>::from_span(std::span<const T>(sorted_data, n));
        l2_idx_.build(l2_data_.data(), l2_data_.size());
        live_size_ = n;
        l0_flushes_ = 0;
        compactions_ = 0;
        l0_cancels_ = 0;
    }

    void build_from_sorted(std::span<const T> sorted_data) {
        build_from_sorted(sorted_data.data(), sorted_data.size());
    }

    // ------------------------------------------------------------------------
    // Exact Dynamic Order-Statistic Queries
    // ------------------------------------------------------------------------
    [[nodiscard]] inline size_t lower_bound(T key) const noexcept {
        size_t pos = l2_idx_.lower_bound(key) + l0_add_.lower_bound(key);
        if (__builtin_expect(!l1_add_data_.empty(), 0)) {
            pos += l1_add_idx_.lower_bound(key);
        }
        size_t neg = l0_del_.lower_bound(key);
        if (__builtin_expect(!l1_del_data_.empty(), 0)) {
            neg += l1_del_idx_.lower_bound(key);
        }
        return pos - neg;
    }

    [[nodiscard]] inline size_t upper_bound(T key) const noexcept {
        size_t pos = l2_idx_.upper_bound(key) + l0_add_.upper_bound(key);
        if (__builtin_expect(!l1_add_data_.empty(), 0)) {
            pos += l1_add_idx_.upper_bound(key);
        }
        size_t neg = l0_del_.upper_bound(key);
        if (__builtin_expect(!l1_del_data_.empty(), 0)) {
            neg += l1_del_idx_.upper_bound(key);
        }
        return pos - neg;
    }

    [[nodiscard]] inline size_t count(T key) const noexcept {
        return upper_bound(key) - lower_bound(key);
    }

    [[nodiscard]] inline bool contains(T key) const noexcept {
        const uint64_t u = KeyTraits<T>::to_u64(key);
        const bool in_add = l0_add_.contains_u64(u) ||
                            l2_idx_.contains(key) ||
                            (!l1_add_data_.empty() && l1_add_idx_.contains(key));
        if (!in_add) return false;
        if (l0_del_.empty() && l1_del_data_.empty()) return true;
        const bool in_del = l0_del_.contains_u64(u) ||
                            (!l1_del_data_.empty() && l1_del_idx_.contains(key));
        if (!in_del) return true;
        return count(key) > 0;
    }

    // MLP-Accelerated Dynamic Batch Lower-Bound
    void lower_bound_batch(const T* keys, size_t count, size_t* out) const noexcept {
        if (count == 0) return;

        // Stage A: Full 3-stage MLP batch on huge L2 base
        if (!l2_data_.empty()) {
            l2_idx_.lower_bound_batch(keys, count, out);
        } else {
            std::memset(out, 0, count * sizeof(size_t));
        }

        // Fast path: compacted (no active deltas)
        if (l0_add_.empty() && l0_del_.empty() && l1_add_data_.empty() && l1_del_data_.empty()) {
            return;
        }

        // Stage B: Apply L1_Add and L1_Del via MLP batch (amortized scratch buffer in stack chunks)
        constexpr size_t kChunk = 1024;
        size_t tmp[kChunk];

        if (!l1_add_data_.empty()) {
            for (size_t off = 0; off < count; off += kChunk) {
                size_t len = std::min(kChunk, count - off);
                l1_add_idx_.lower_bound_batch(keys + off, len, tmp);
                for (size_t i = 0; i < len; ++i) out[off + i] += tmp[i];
            }
        }
        if (!l1_del_data_.empty()) {
            for (size_t off = 0; off < count; off += kChunk) {
                size_t len = std::min(kChunk, count - off);
                l1_del_idx_.lower_bound_batch(keys + off, len, tmp);
                for (size_t i = 0; i < len; ++i) out[off + i] -= tmp[i];
            }
        }

        // Stage C: Apply L1d-resident L0_Add and L0_Del (2x AVX-512 ops each)
        const bool has_a0 = !l0_add_.empty();
        const bool has_d0 = !l0_del_.empty();
        if (has_a0 && has_d0) {
            for (size_t i = 0; i < count; ++i) {
                uint64_t u = KeyTraits<T>::to_u64(keys[i]);
                out[i] += l0_add_.lower_bound_u64(u);
                out[i] -= l0_del_.lower_bound_u64(u);
            }
        } else if (has_a0) {
            for (size_t i = 0; i < count; ++i) {
                out[i] += l0_add_.lower_bound(keys[i]);
            }
        } else if (has_d0) {
            for (size_t i = 0; i < count; ++i) {
                out[i] -= l0_del_.lower_bound(keys[i]);
            }
        }
    }

    // ------------------------------------------------------------------------
    // Dynamic Mutations (Insert, Erase-One with L0 Cancellation, Compaction)
    // ------------------------------------------------------------------------
    void insert(T key) {
        // Cancel a matching tombstone directly in L1d L0_Del if present!
        if (!l0_del_.empty() && l0_del_.erase_one(key)) {
            ++live_size_;
            ++l0_cancels_;
            return;
        }
        l0_add_.insert(key);
        ++live_size_;
        if (__builtin_expect(l0_add_.full(), 0)) {
            flush_l0_add_to_l1();
            maybe_compact();
        }
    }

    bool erase_one(T key) {
        if (live_size_ == 0) return false;
        // Fast path: cancel a recent insert directly in L1d L0_Add!
        if (!l0_add_.empty() && l0_add_.erase_one(key)) {
            --live_size_;
            ++l0_cancels_;
            return true;
        }
        // Verify key exists in (L2 ⊎ L1_Add) \ (L1_Del ⊎ L0_Del) before recording tombstone
        size_t avail = count_in_tier(l2_data_.data(), l2_idx_, key);
        if (!l1_add_data_.empty()) avail += count_in_tier(l1_add_data_.data(), l1_add_idx_, key);
        if (avail == 0) return false;

        size_t deleted = l0_del_.count_u64(KeyTraits<T>::to_u64(key));
        if (!l1_del_data_.empty()) deleted += count_in_tier(l1_del_data_.data(), l1_del_idx_, key);
        if (deleted >= avail) return false;

        l0_del_.insert(key);
        --live_size_;
        if (__builtin_expect(l0_del_.full(), 0)) {
            flush_l0_del_to_l1();
            maybe_compact();
        }
        return true;
    }

    // O(N) Streaming 5-Way Multiset Compaction into 2 MiB HugePage L2 Base
    void compact() {
        if (l0_add_.empty() && l0_del_.empty() && l1_add_data_.empty() && l1_del_data_.empty()) {
            return;
        }

        HugePageBuffer<T> new_l2(live_size_);
        T* dst = new_l2.data();
        size_t out_pos = 0;

        // 3 sorted add cursors: L2, L1_Add, L0_Add
        const T* a_ptr[3] = {l2_data_.data(), l1_add_data_.data(), l0_add_.vals()};
        size_t   a_end[3] = {l2_data_.size(), l1_add_data_.size(), l0_add_.size()};
        size_t   a_idx[3] = {0, 0, 0};

        // 2 sorted delete cursors: L1_Del, L0_Del
        const T* d_ptr[2] = {l1_del_data_.data(), l0_del_.vals()};
        size_t   d_end[2] = {l1_del_data_.size(), l0_del_.size()};
        size_t   d_idx[2] = {0, 0};

        auto peek_next_del = [&]() -> std::pair<bool, uint64_t> {
            bool h0 = d_idx[0] < d_end[0];
            bool h1 = d_idx[1] < d_end[1];
            if (!h0 && !h1) return {false, 0};
            if (h0 && !h1) return {true, KeyTraits<T>::to_u64(d_ptr[0][d_idx[0]])};
            if (!h0 && h1) return {true, KeyTraits<T>::to_u64(d_ptr[1][d_idx[1]])};
            uint64_t u0 = KeyTraits<T>::to_u64(d_ptr[0][d_idx[0]]);
            uint64_t u1 = KeyTraits<T>::to_u64(d_ptr[1][d_idx[1]]);
            return {true, (u0 <= u1) ? u0 : u1};
        };

        auto pop_next_del = [&]() {
            bool h0 = d_idx[0] < d_end[0];
            bool h1 = d_idx[1] < d_end[1];
            if (h0 && (!h1 || KeyTraits<T>::to_u64(d_ptr[0][d_idx[0]]) <=
                                  KeyTraits<T>::to_u64(d_ptr[1][d_idx[1]]))) {
                ++d_idx[0];
            } else {
                ++d_idx[1];
            }
        };

        while (true) {
            int best = -1;
            uint64_t best_u = 0;
            for (int k = 0; k < 3; ++k) {
                if (a_idx[k] < a_end[k]) {
                    uint64_t u = KeyTraits<T>::to_u64(a_ptr[k][a_idx[k]]);
                    if (best < 0 || u < best_u) {
                        best = k;
                        best_u = u;
                    }
                }
            }
            if (best < 0) break;

            T val = a_ptr[best][a_idx[best]++];
            auto [has_del, del_u] = peek_next_del();
            if (has_del && del_u == best_u) {
                pop_next_del(); // exact 1-to-1 multiset tombstone cancellation
            } else {
                assert(!has_del || best_u < del_u);
                dst[out_pos++] = val;
            }
        }

        assert(d_idx[0] == d_end[0] && d_idx[1] == d_end[1]);
        assert(out_pos == live_size_);

        l0_add_.clear();
        l0_del_.clear();
        l1_add_idx_ = ApexIndex<T>();
        l1_del_idx_ = ApexIndex<T>();
        l1_add_data_.reset();
        l1_del_data_.reset();

        l2_data_ = std::move(new_l2);
        l2_idx_.build(l2_data_.data(), l2_data_.size());
        ++compactions_;
    }

    // ------------------------------------------------------------------------
    // Introspection
    // ------------------------------------------------------------------------
    [[nodiscard]] size_t size() const noexcept { return live_size_; }
    [[nodiscard]] bool empty() const noexcept { return live_size_ == 0; }

    [[nodiscard]] size_t memory_bytes() const noexcept {
        return sizeof(*this) +
               l2_data_.bytes() + l2_idx_.memory_bytes() +
               l1_add_data_.bytes() + l1_add_idx_.memory_bytes() +
               l1_del_data_.bytes() + l1_del_idx_.memory_bytes() +
               l0_add_.memory_bytes() + l0_del_.memory_bytes();
    }

    [[nodiscard]] size_t index_overhead_bytes() const noexcept {
        return l2_idx_.memory_bytes() +
               l1_add_idx_.memory_bytes() + l1_del_idx_.memory_bytes() +
               l0_add_.memory_bytes() + l0_del_.memory_bytes();
    }

    [[nodiscard]] DynamicStats stats() const noexcept {
        return DynamicStats{
            live_size_, l2_data_.size(),
            l1_add_data_.size(), l1_del_data_.size(),
            l0_add_.size(), l0_del_.size(),
            l0_flushes_, compactions_, l0_cancels_
        };
    }

    [[nodiscard]] const ApexIndex<T>& base_index() const noexcept { return l2_idx_; }

private:
    static inline size_t count_in_tier(
        const T* data, const ApexIndex<T>& idx, T key) noexcept {
        const size_t n = idx.size();
        if (n == 0) return 0;
        const size_t lo = idx.lower_bound(key);
        const uint64_t u = KeyTraits<T>::to_u64(key);
        if (lo >= n || KeyTraits<T>::to_u64(data[lo]) != u) return 0;
        if (lo + 1u >= n || KeyTraits<T>::to_u64(data[lo + 1u]) != u) return 1;
        return idx.upper_bound(key) - lo;
    }

    static void merge_two_sorted(
        const T* a, size_t na, const T* b, size_t nb, AlignedBuffer<T>& out) {
        out.allocate(na + nb, false);
        T* dst = out.data();
        size_t i = 0, j = 0, k = 0;
        while (i < na && j < nb) {
            if (KeyTraits<T>::to_u64(a[i]) <= KeyTraits<T>::to_u64(b[j])) {
                dst[k++] = a[i++];
            } else {
                dst[k++] = b[j++];
            }
        }
        while (i < na) dst[k++] = a[i++];
        while (j < nb) dst[k++] = b[j++];
    }

    void flush_l0_add_to_l1() {
        AlignedBuffer<T> merged;
        merge_two_sorted(
            l1_add_data_.data(), l1_add_data_.size(),
            l0_add_.vals(), l0_add_.size(),
            merged);
        l1_add_data_ = std::move(merged);
        l1_add_idx_.build(l1_add_data_.data(), l1_add_data_.size());
        l0_add_.clear();
        ++l0_flushes_;
    }

    void flush_l0_del_to_l1() {
        AlignedBuffer<T> merged;
        merge_two_sorted(
            l1_del_data_.data(), l1_del_data_.size(),
            l0_del_.vals(), l0_del_.size(),
            merged);
        l1_del_data_ = std::move(merged);
        l1_del_idx_.build(l1_del_data_.data(), l1_del_data_.size());
        l0_del_.clear();
        ++l0_flushes_;
    }

    void maybe_compact() {
        const size_t threshold = std::max(
            cfg_.l1_compaction_min,
            (cfg_.l1_ratio_denom > 0) ? (l2_data_.size() / cfg_.l1_ratio_denom) : 0);
        if (l1_add_data_.size() + l1_del_data_.size() >= threshold) {
            compact();
        }
    }

    DynamicConfig cfg_{};
    HugePageBuffer<T> l2_data_;
    ApexIndex<T> l2_idx_;

    AlignedBuffer<T> l1_add_data_;
    ApexIndex<T> l1_add_idx_;

    AlignedBuffer<T> l1_del_data_;
    ApexIndex<T> l1_del_idx_;

    SimdSortedBuffer<T, L0Cap> l0_add_;
    SimdSortedBuffer<T, L0Cap> l0_del_;

    size_t live_size_ = 0;
    size_t l0_flushes_ = 0;
    size_t compactions_ = 0;
    size_t l0_cancels_ = 0;
};

} // namespace apex
