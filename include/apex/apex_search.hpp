#pragma once

#define APEX_SEARCH_VERSION_MAJOR 1
#define APEX_SEARCH_VERSION_MINOR 1
#define APEX_SEARCH_VERSION_PATCH 0
#define APEX_SEARCH_VERSION "1.1.0"

// Plain `inline` lets -O3 inline hot helpers naturally while avoiding GCC 13
// AVX-512 k-mask register-spill miscompilation under -fsanitize=undefined.
#define APEX_ALWAYS_INLINE inline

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
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#endif

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace apex {

inline constexpr const char* kVersion = APEX_SEARCH_VERSION;

// ============================================================================
// 1. Order-Preserving Bijections to uint64_t (KeyTraits<T>)
// ============================================================================

template <typename T>
struct KeyTraits;

template <>
struct KeyTraits<uint64_t> {
    static inline uint64_t to_u64(uint64_t k) noexcept { return k; }
    static inline bool less_than(uint64_t a, uint64_t b) noexcept { return a < b; }
};

template <>
struct KeyTraits<int64_t> {
    static inline uint64_t to_u64(int64_t k) noexcept {
        return static_cast<uint64_t>(k) ^ (uint64_t{1} << 63);
    }
    static inline bool less_than(int64_t a, int64_t b) noexcept { return a < b; }
};

template <>
struct KeyTraits<uint32_t> {
    static inline uint64_t to_u64(uint32_t k) noexcept {
        return static_cast<uint64_t>(k);
    }
    static inline bool less_than(uint32_t a, uint32_t b) noexcept { return a < b; }
};

template <>
struct KeyTraits<int32_t> {
    static inline uint64_t to_u64(int32_t k) noexcept {
        return static_cast<uint64_t>(static_cast<uint32_t>(k) ^ (uint32_t{1} << 31));
    }
    static inline bool less_than(int32_t a, int32_t b) noexcept { return a < b; }
};

template <>
struct KeyTraits<double> {
    static inline uint64_t to_u64(double k) noexcept {
        uint64_t bits = std::bit_cast<uint64_t>(k);
        // Normalize -0.0 to +0.0 so -0.0 == +0.0 matches IEEE-754 operator<
        bits = (bits == (uint64_t{1} << 63)) ? uint64_t{0} : bits;
        uint64_t sign_mask = static_cast<uint64_t>(-static_cast<int64_t>(bits >> 63));
        uint64_t flip = sign_mask | (uint64_t{1} << 63);
        return bits ^ flip;
    }
    static inline bool less_than(double a, double b) noexcept { return a < b; }
};

// ============================================================================
// 2. 64-Byte Cache-Line-Aligned RAII Buffer
// ============================================================================

template <typename T>
class AlignedBuffer {
public:
    AlignedBuffer() noexcept = default;
    ~AlignedBuffer() noexcept { reset(); }

    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;

    AlignedBuffer(AlignedBuffer&& other) noexcept
        : ptr_(other.ptr_), size_(other.size_) {
        other.ptr_ = nullptr;
        other.size_ = 0;
    }

    AlignedBuffer& operator=(AlignedBuffer&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            size_ = other.size_;
            other.ptr_ = nullptr;
            other.size_ = 0;
        }
        return *this;
    }

    void allocate(size_t count, bool prefer_hugepage = true) {
        reset();
        if (count == 0) return;
        const size_t bytes = count * sizeof(T);
#if defined(__linux__) && defined(MADV_HUGEPAGE)
        constexpr size_t kHuge = 2ULL << 20;
        if (prefer_hugepage && bytes >= kHuge) {
            const size_t padded = (bytes + kHuge - 1u) & ~(kHuge - 1u);
            void* p = std::aligned_alloc(kHuge, padded);
            if (p) {
                (void)madvise(p, padded, MADV_HUGEPAGE);
                ptr_ = static_cast<T*>(p);
                size_ = count;
                return;
            }
        }
#else
        (void)prefer_hugepage;
#endif
        const size_t padded = (bytes + 63u) & ~size_t{63};
        void* p = std::aligned_alloc(64, padded);
        if (!p) throw std::bad_alloc();
        ptr_ = static_cast<T*>(p);
        size_ = count;
    }

    void reset() noexcept {
        if (ptr_) {
            std::free(ptr_);
            ptr_ = nullptr;
            size_ = 0;
        }
    }

    T* data() noexcept { return ptr_; }
    const T* data() const noexcept { return ptr_; }
    size_t size() const noexcept { return size_; }
    size_t bytes() const noexcept { return size_ * sizeof(T); }
    bool empty() const noexcept { return size_ == 0; }

    T& operator[](size_t i) noexcept { return ptr_[i]; }
    const T& operator[](size_t i) const noexcept { return ptr_[i]; }

private:
    T* ptr_ = nullptr;
    size_t size_ = 0;
};

// Explicit 2 MiB Transparent HugePage container for large sorted data arrays.
// Advises MADV_HUGEPAGE *before* touching pages so the Linux kernel faults
// 2 MiB AnonHugePages synchronously (eliminating 4KB/EPT TLB walk overhead).
template <typename T>
class HugePageBuffer {
public:
    HugePageBuffer() noexcept = default;
    explicit HugePageBuffer(size_t count) { allocate(count); }
    ~HugePageBuffer() noexcept { reset(); }

    HugePageBuffer(const HugePageBuffer&) = delete;
    HugePageBuffer& operator=(const HugePageBuffer&) = delete;

    HugePageBuffer(HugePageBuffer&& other) noexcept
        : ptr_(other.ptr_), size_(other.size_) {
        other.ptr_ = nullptr;
        other.size_ = 0;
    }

    HugePageBuffer& operator=(HugePageBuffer&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            size_ = other.size_;
            other.ptr_ = nullptr;
            other.size_ = 0;
        }
        return *this;
    }

    void allocate(size_t count) {
        reset();
        if (count == 0) return;
        const size_t bytes = count * sizeof(T);
#if defined(__linux__) && defined(MADV_HUGEPAGE)
        constexpr size_t kHuge = 2ULL << 20;
        if (bytes >= (512ULL << 10)) {
            const size_t padded = (bytes + kHuge - 1u) & ~(kHuge - 1u);
            void* p = std::aligned_alloc(kHuge, padded);
            if (p) {
                (void)madvise(p, padded, MADV_HUGEPAGE);
                ptr_ = static_cast<T*>(p);
                size_ = count;
                return;
            }
        }
#endif
        const size_t padded = (bytes + 63u) & ~size_t{63};
        void* p = std::aligned_alloc(64, padded);
        if (!p) throw std::bad_alloc();
        ptr_ = static_cast<T*>(p);
        size_ = count;
    }

    static HugePageBuffer from_span(std::span<const T> src) {
        HugePageBuffer buf;
        if (!src.empty()) {
            buf.allocate(src.size());
            std::memcpy(buf.data(), src.data(), src.size() * sizeof(T));
        }
        return buf;
    }

    static HugePageBuffer from_vector(const std::vector<T>& src) {
        return from_span(std::span<const T>(src.data(), src.size()));
    }

    void reset() noexcept {
        if (ptr_) {
            std::free(ptr_);
            ptr_ = nullptr;
            size_ = 0;
        }
    }

    T* data() noexcept { return ptr_; }
    const T* data() const noexcept { return ptr_; }
    T* begin() noexcept { return ptr_; }
    const T* begin() const noexcept { return ptr_; }
    T* end() noexcept { return ptr_ + size_; }
    const T* end() const noexcept { return ptr_ + size_; }
    size_t size() const noexcept { return size_; }
    size_t bytes() const noexcept { return size_ * sizeof(T); }
    bool empty() const noexcept { return size_ == 0; }
    T& front() noexcept { return ptr_[0]; }
    const T& front() const noexcept { return ptr_[0]; }
    T& back() noexcept { return ptr_[size_ - 1]; }
    const T& back() const noexcept { return ptr_[size_ - 1]; }
    T& operator[](size_t i) noexcept { return ptr_[i]; }
    const T& operator[](size_t i) const noexcept { return ptr_[i]; }
    std::span<const T> span() const noexcept { return {ptr_, size_}; }

private:
    T* ptr_ = nullptr;
    size_t size_ = 0;
};

// ============================================================================
// 3. Router Mode & Build Configuration
// ============================================================================

enum class RouterMode : uint8_t {
    DIRECT_SIMD     = 0,
    FLAT_AFFINE     = 1,
    FLAT_LOG        = 2,
    QUANTILE_DIRECT = 3,
    QUANTILE_ZOOM   = 4,
    AUTO            = 255
};

struct BuildConfig {
    RouterMode force_router = RouterMode::AUTO;
    uint32_t force_window = 0; // 0 = auto (32 default, 64 for N>=32M & S>48k), or 16 / 32 / 64
};

// ============================================================================
// 4. Hardware Primitives (AVX-512 + BMI1/BMI2 with Portable Scalar Fallback)
// ============================================================================

namespace detail {

static inline uint32_t lzcnt64(uint64_t x) noexcept {
#if defined(__LZCNT__) && (defined(__x86_64__) || defined(_M_X64))
    return static_cast<uint32_t>(_lzcnt_u64(x));
#else
    return (x == 0) ? 64u : static_cast<uint32_t>(__builtin_clzll(x));
#endif
}

static inline uint32_t popcnt32(uint32_t x) noexcept {
#if defined(__POPCNT__) && (defined(__x86_64__) || defined(_M_X64))
    return static_cast<uint32_t>(_mm_popcnt_u32(x));
#else
    return static_cast<uint32_t>(__builtin_popcount(x));
#endif
}

static inline uint32_t popcnt64(uint64_t x) noexcept {
#if defined(__POPCNT__) && (defined(__x86_64__) || defined(_M_X64))
    return static_cast<uint32_t>(_mm_popcnt_u64(x));
#else
    return static_cast<uint32_t>(__builtin_popcountll(x));
#endif
}

static inline void prefetch_t0(const void* addr) noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_prefetch(static_cast<const char*>(addr), _MM_HINT_T0);
#else
    __builtin_prefetch(addr, 0, 3);
#endif
}

// Count how many elements in arr[0..count-1] (0 <= count <= 8) are <= key.
static inline uint32_t count_le_u64_up_to_8(
    const uint64_t* arr, uint32_t count, uint64_t key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
    __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
#if defined(__BMI2__)
    __mmask8 km = static_cast<__mmask8>(_bzhi_u32(0xFFu, count));
#else
    __mmask8 km = static_cast<__mmask8>((count >= 8u) ? 0xFFu : ((1u << count) - 1u));
#endif
    __m512i vs = _mm512_loadu_si512(static_cast<const void*>(arr));
    __mmask8 le = _mm512_mask_cmple_epu64_mask(km, vs, vk);
    return popcnt32(static_cast<uint32_t>(le));
#else
    uint32_t c = 0;
    for (uint32_t i = 0; i < count; ++i) c += static_cast<uint32_t>(arr[i] <= key);
    return c;
#endif
}

// Count how many elements in arr[0..count-1] (0 <= count <= 16) are <= key.
// Caller guarantees at least 16 readable uint64_t slots starting at arr.
static inline uint32_t count_le_u64_up_to_16(
    const uint64_t* arr, uint32_t count, uint64_t key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
    __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
#if defined(__BMI2__)
    uint32_t m16 = _bzhi_u32(0xFFFFu, count);
#else
    uint32_t m16 = (count >= 16u) ? 0xFFFFu : ((1u << count) - 1u);
#endif
    __mmask8 km0 = static_cast<__mmask8>(m16 & 0xFFu);
    __mmask8 km1 = static_cast<__mmask8>(m16 >> 8);
    __m512i v0 = _mm512_loadu_si512(static_cast<const void*>(arr));
    __m512i v1 = _mm512_loadu_si512(static_cast<const void*>(arr + 8));
    uint32_t le0 = static_cast<uint32_t>(_mm512_mask_cmple_epu64_mask(km0, v0, vk));
    uint32_t le1 = static_cast<uint32_t>(_mm512_mask_cmple_epu64_mask(km1, v1, vk));
    return popcnt32(le0 | (le1 << 8));
#else
    uint32_t c = 0;
    for (uint32_t i = 0; i < count; ++i) c += static_cast<uint32_t>(arr[i] <= key);
    return c;
#endif
}

// Count how many elements in a 64-element aligned uint64_t array are strictly < key.
static inline uint32_t count_lt_u64_64(const uint64_t* arr, uint64_t key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
    __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
    uint64_t m0 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr), vk));
    uint64_t m1 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 8), vk));
    uint64_t m2 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 16), vk));
    uint64_t m3 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 24), vk));
    uint64_t m4 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 32), vk));
    uint64_t m5 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 40), vk));
    uint64_t m6 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 48), vk));
    uint64_t m7 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(arr + 56), vk));
    uint64_t mask = m0 | (m1 << 8) | (m2 << 16) | (m3 << 24) |
                    (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
    return popcnt64(mask);
#else
    uint32_t c = 0;
    for (uint32_t i = 0; i < 64; ++i) c += static_cast<uint32_t>(arr[i] < key);
    return c;
#endif
}

// Count how many elements in a 32-element aligned uint64_t array are <= key.
static inline uint32_t count_le_u64_32(const uint64_t* arr, uint64_t key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
    __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
    __m512i v0 = _mm512_loadu_si512(static_cast<const void*>(arr));
    __m512i v1 = _mm512_loadu_si512(static_cast<const void*>(arr + 8));
    __m512i v2 = _mm512_loadu_si512(static_cast<const void*>(arr + 16));
    __m512i v3 = _mm512_loadu_si512(static_cast<const void*>(arr + 24));
    uint32_t m0 = static_cast<uint32_t>(_mm512_cmple_epu64_mask(v0, vk));
    uint32_t m1 = static_cast<uint32_t>(_mm512_cmple_epu64_mask(v1, vk));
    uint32_t m2 = static_cast<uint32_t>(_mm512_cmple_epu64_mask(v2, vk));
    uint32_t m3 = static_cast<uint32_t>(_mm512_cmple_epu64_mask(v3, vk));
    return popcnt32(m0 | (m1 << 8) | (m2 << 16) | (m3 << 24));
#else
    uint32_t c = 0;
    for (uint32_t i = 0; i < 32; ++i) c += static_cast<uint32_t>(arr[i] <= key);
    return c;
#endif
}

// Count how many elements in a 64-element aligned uint64_t array are <= key.
static inline uint32_t count_le_u64_64(const uint64_t* arr, uint64_t key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
    __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
    uint64_t m0 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr), vk));
    uint64_t m1 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 8), vk));
    uint64_t m2 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 16), vk));
    uint64_t m3 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 24), vk));
    uint64_t m4 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 32), vk));
    uint64_t m5 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 40), vk));
    uint64_t m6 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 48), vk));
    uint64_t m7 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(arr + 56), vk));
    uint64_t mask = m0 | (m1 << 8) | (m2 << 16) | (m3 << 24) |
                    (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
    return popcnt64(mask);
#else
    uint32_t c = 0;
    for (uint32_t i = 0; i < 64; ++i) c += static_cast<uint32_t>(arr[i] <= key);
    return c;
#endif
}

// One-shot leaf vector compare: count elements in ptr[0..W-1] strictly < key.
// Supports W = 16, 32, or 64 with AVX-512, AVX2, ARM64 NEON, and portable fallback.
template <typename T, uint32_t W>
static APEX_ALWAYS_INLINE uint32_t leaf_count_lt(const T* ptr, T key) noexcept {
    static_assert(W == 16 || W == 32 || W == 64);
#if defined(__AVX512F__) && defined(__AVX512VL__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        uint64_t m0 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr), vk));
        uint64_t m1 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 8), vk));
        uint64_t mask = m0 | (m1 << 8);
        if constexpr (W >= 32) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 16), vk));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 24), vk));
            mask |= (m2 << 16) | (m3 << 24);
        }
        if constexpr (W == 64) {
            uint64_t m4 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 32), vk));
            uint64_t m5 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 40), vk));
            uint64_t m6 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 48), vk));
            uint64_t m7 = static_cast<uint64_t>(_mm512_cmplt_epu64_mask(_mm512_loadu_si512(ptr + 56), vk));
            mask |= (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else if constexpr (std::is_same_v<T, int64_t>) {
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        uint64_t m0 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr), vk));
        uint64_t m1 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 8), vk));
        uint64_t mask = m0 | (m1 << 8);
        if constexpr (W >= 32) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 16), vk));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 24), vk));
            mask |= (m2 << 16) | (m3 << 24);
        }
        if constexpr (W == 64) {
            uint64_t m4 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 32), vk));
            uint64_t m5 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 40), vk));
            uint64_t m6 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 48), vk));
            uint64_t m7 = static_cast<uint64_t>(_mm512_cmplt_epi64_mask(_mm512_loadu_si512(ptr + 56), vk));
            mask |= (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else if constexpr (std::is_same_v<T, uint32_t>) {
        __m512i vk = _mm512_set1_epi32(static_cast<int>(key));
        uint64_t mask = static_cast<uint64_t>(_mm512_cmplt_epu32_mask(_mm512_loadu_si512(ptr), vk));
        if constexpr (W >= 32) {
            uint64_t m1 = static_cast<uint64_t>(_mm512_cmplt_epu32_mask(_mm512_loadu_si512(ptr + 16), vk));
            mask |= (m1 << 16);
        }
        if constexpr (W == 64) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmplt_epu32_mask(_mm512_loadu_si512(ptr + 32), vk));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmplt_epu32_mask(_mm512_loadu_si512(ptr + 48), vk));
            mask |= (m2 << 32) | (m3 << 48);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else if constexpr (std::is_same_v<T, int32_t>) {
        __m512i vk = _mm512_set1_epi32(static_cast<int>(key));
        uint64_t mask = static_cast<uint64_t>(_mm512_cmplt_epi32_mask(_mm512_loadu_si512(ptr), vk));
        if constexpr (W >= 32) {
            uint64_t m1 = static_cast<uint64_t>(_mm512_cmplt_epi32_mask(_mm512_loadu_si512(ptr + 16), vk));
            mask |= (m1 << 16);
        }
        if constexpr (W == 64) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmplt_epi32_mask(_mm512_loadu_si512(ptr + 32), vk));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmplt_epi32_mask(_mm512_loadu_si512(ptr + 48), vk));
            mask |= (m2 << 32) | (m3 << 48);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else if constexpr (std::is_same_v<T, double>) {
        __m512d vk = _mm512_set1_pd(key);
        uint64_t m0 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr), vk, _CMP_LT_OQ));
        uint64_t m1 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 8), vk, _CMP_LT_OQ));
        uint64_t mask = m0 | (m1 << 8);
        if constexpr (W >= 32) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 16), vk, _CMP_LT_OQ));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 24), vk, _CMP_LT_OQ));
            mask |= (m2 << 16) | (m3 << 24);
        }
        if constexpr (W == 64) {
            uint64_t m4 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 32), vk, _CMP_LT_OQ));
            uint64_t m5 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 40), vk, _CMP_LT_OQ));
            uint64_t m6 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 48), vk, _CMP_LT_OQ));
            uint64_t m7 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 56), vk, _CMP_LT_OQ));
            mask |= (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else
#elif defined(__AVX2__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        const __m256i sign = _mm256_set1_epi64x(static_cast<long long>(uint64_t{1} << 63));
        const __m256i vk = _mm256_xor_si256(_mm256_set1_epi64x(static_cast<long long>(key)), sign);
        uint32_t total = 0;
        for (uint32_t i = 0; i < W; i += 4) {
            __m256i v = _mm256_xor_si256(
                _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i)), sign);
            __m256i cmp = _mm256_cmpgt_epi64(vk, v);
            total += popcnt32(static_cast<uint32_t>(_mm256_movemask_pd(_mm256_castsi256_pd(cmp))));
        }
        return total;
    } else if constexpr (std::is_same_v<T, int64_t>) {
        const __m256i vk = _mm256_set1_epi64x(static_cast<long long>(key));
        uint32_t total = 0;
        for (uint32_t i = 0; i < W; i += 4) {
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i cmp = _mm256_cmpgt_epi64(vk, v);
            total += popcnt32(static_cast<uint32_t>(_mm256_movemask_pd(_mm256_castsi256_pd(cmp))));
        }
        return total;
    } else if constexpr (std::is_same_v<T, double>) {
        const __m256d vk = _mm256_set1_pd(key);
        uint32_t total = 0;
        for (uint32_t i = 0; i < W; i += 4) {
            __m256d cmp = _mm256_cmp_pd(_mm256_loadu_pd(ptr + i), vk, _CMP_LT_OQ);
            total += popcnt32(static_cast<uint32_t>(_mm256_movemask_pd(cmp)));
        }
        return total;
    } else
#elif defined(__ARM_NEON) || defined(__aarch64__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        const uint64x2_t vk = vdupq_n_u64(key);
        uint64x2_t acc = vdupq_n_u64(0);
        for (uint32_t i = 0; i < W; i += 2) {
            acc = vsubq_u64(acc, vcltq_u64(vld1q_u64(ptr + i), vk));
        }
        return static_cast<uint32_t>(vgetq_lane_u64(acc, 0) + vgetq_lane_u64(acc, 1));
    } else if constexpr (std::is_same_v<T, int64_t>) {
        const int64x2_t vk = vdupq_n_s64(key);
        uint64x2_t acc = vdupq_n_u64(0);
        for (uint32_t i = 0; i < W; i += 2) {
            acc = vsubq_u64(acc, vcltq_s64(vld1q_s64(ptr + i), vk));
        }
        return static_cast<uint32_t>(vgetq_lane_u64(acc, 0) + vgetq_lane_u64(acc, 1));
    } else if constexpr (std::is_same_v<T, double>) {
        const float64x2_t vk = vdupq_n_f64(key);
        uint64x2_t acc = vdupq_n_u64(0);
        for (uint32_t i = 0; i < W; i += 2) {
            acc = vsubq_u64(acc, vcltq_f64(vld1q_f64(ptr + i), vk));
        }
        return static_cast<uint32_t>(vgetq_lane_u64(acc, 0) + vgetq_lane_u64(acc, 1));
    } else
#endif
    {
        uint32_t c = 0;
        for (uint32_t i = 0; i < W; ++i) c += static_cast<uint32_t>(ptr[i] < key);
        return c;
    }
}

// One-shot leaf vector compare: count elements in ptr[0..W-1] <= key (for upper_bound).
template <typename T, uint32_t W>
static APEX_ALWAYS_INLINE uint32_t leaf_count_le(const T* ptr, T key) noexcept {
    static_assert(W == 16 || W == 32 || W == 64);
#if defined(__AVX512F__) && defined(__AVX512VL__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        uint64_t m0 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr), vk));
        uint64_t m1 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 8), vk));
        uint64_t mask = m0 | (m1 << 8);
        if constexpr (W >= 32) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 16), vk));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 24), vk));
            mask |= (m2 << 16) | (m3 << 24);
        }
        if constexpr (W == 64) {
            uint64_t m4 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 32), vk));
            uint64_t m5 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 40), vk));
            uint64_t m6 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 48), vk));
            uint64_t m7 = static_cast<uint64_t>(_mm512_cmple_epu64_mask(_mm512_loadu_si512(ptr + 56), vk));
            mask |= (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else if constexpr (std::is_same_v<T, int64_t>) {
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        uint64_t m0 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr), vk));
        uint64_t m1 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 8), vk));
        uint64_t mask = m0 | (m1 << 8);
        if constexpr (W >= 32) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 16), vk));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 24), vk));
            mask |= (m2 << 16) | (m3 << 24);
        }
        if constexpr (W == 64) {
            uint64_t m4 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 32), vk));
            uint64_t m5 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 40), vk));
            uint64_t m6 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 48), vk));
            uint64_t m7 = static_cast<uint64_t>(_mm512_cmple_epi64_mask(_mm512_loadu_si512(ptr + 56), vk));
            mask |= (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else if constexpr (std::is_same_v<T, double>) {
        __m512d vk = _mm512_set1_pd(key);
        uint64_t m0 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr), vk, _CMP_LE_OQ));
        uint64_t m1 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 8), vk, _CMP_LE_OQ));
        uint64_t mask = m0 | (m1 << 8);
        if constexpr (W >= 32) {
            uint64_t m2 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 16), vk, _CMP_LE_OQ));
            uint64_t m3 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 24), vk, _CMP_LE_OQ));
            mask |= (m2 << 16) | (m3 << 24);
        }
        if constexpr (W == 64) {
            uint64_t m4 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 32), vk, _CMP_LE_OQ));
            uint64_t m5 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 40), vk, _CMP_LE_OQ));
            uint64_t m6 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 48), vk, _CMP_LE_OQ));
            uint64_t m7 = static_cast<uint64_t>(_mm512_cmp_pd_mask(_mm512_loadu_pd(ptr + 56), vk, _CMP_LE_OQ));
            mask |= (m4 << 32) | (m5 << 40) | (m6 << 48) | (m7 << 56);
            return popcnt64(mask);
        } else {
            return popcnt32(static_cast<uint32_t>(mask));
        }
    } else
#elif defined(__AVX2__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        const __m256i sign = _mm256_set1_epi64x(static_cast<long long>(uint64_t{1} << 63));
        const __m256i vk = _mm256_xor_si256(_mm256_set1_epi64x(static_cast<long long>(key)), sign);
        uint32_t gt_count = 0;
        for (uint32_t i = 0; i < W; i += 4) {
            __m256i v = _mm256_xor_si256(
                _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i)), sign);
            __m256i cmp = _mm256_cmpgt_epi64(v, vk);
            gt_count += popcnt32(static_cast<uint32_t>(_mm256_movemask_pd(_mm256_castsi256_pd(cmp))));
        }
        return W - gt_count;
    } else if constexpr (std::is_same_v<T, int64_t>) {
        const __m256i vk = _mm256_set1_epi64x(static_cast<long long>(key));
        uint32_t gt_count = 0;
        for (uint32_t i = 0; i < W; i += 4) {
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i cmp = _mm256_cmpgt_epi64(v, vk);
            gt_count += popcnt32(static_cast<uint32_t>(_mm256_movemask_pd(_mm256_castsi256_pd(cmp))));
        }
        return W - gt_count;
    } else if constexpr (std::is_same_v<T, double>) {
        const __m256d vk = _mm256_set1_pd(key);
        uint32_t total = 0;
        for (uint32_t i = 0; i < W; i += 4) {
            __m256d cmp = _mm256_cmp_pd(_mm256_loadu_pd(ptr + i), vk, _CMP_LE_OQ);
            total += popcnt32(static_cast<uint32_t>(_mm256_movemask_pd(cmp)));
        }
        return total;
    } else
#elif defined(__ARM_NEON) || defined(__aarch64__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        const uint64x2_t vk = vdupq_n_u64(key);
        uint64x2_t acc = vdupq_n_u64(0);
        for (uint32_t i = 0; i < W; i += 2) {
            acc = vsubq_u64(acc, vcleq_u64(vld1q_u64(ptr + i), vk));
        }
        return static_cast<uint32_t>(vgetq_lane_u64(acc, 0) + vgetq_lane_u64(acc, 1));
    } else if constexpr (std::is_same_v<T, int64_t>) {
        const int64x2_t vk = vdupq_n_s64(key);
        uint64x2_t acc = vdupq_n_u64(0);
        for (uint32_t i = 0; i < W; i += 2) {
            acc = vsubq_u64(acc, vcleq_s64(vld1q_s64(ptr + i), vk));
        }
        return static_cast<uint32_t>(vgetq_lane_u64(acc, 0) + vgetq_lane_u64(acc, 1));
    } else if constexpr (std::is_same_v<T, double>) {
        const float64x2_t vk = vdupq_n_f64(key);
        uint64x2_t acc = vdupq_n_u64(0);
        for (uint32_t i = 0; i < W; i += 2) {
            acc = vsubq_u64(acc, vcleq_f64(vld1q_f64(ptr + i), vk));
        }
        return static_cast<uint32_t>(vgetq_lane_u64(acc, 0) + vgetq_lane_u64(acc, 1));
    } else
#endif
    {
        uint32_t c = 0;
        for (uint32_t i = 0; i < W; ++i) c += static_cast<uint32_t>(ptr[i] <= key);
        return c;
    }
}

// Safe masked small-array scan for N <= 64 (zero OOB reads, ASan-clean).
template <typename T>
static inline size_t small_count_lt(const T* ptr, size_t n, T key) noexcept {
#if defined(__AVX512F__) && defined(__AVX512VL__)
    if constexpr (std::is_same_v<T, uint64_t>) {
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        uint32_t total = 0;
        size_t i = 0;
        while (i < n) {
            uint32_t rem = static_cast<uint32_t>(n - i);
            uint32_t cnt = (rem > 8u) ? 8u : rem;
            __mmask8 km = static_cast<__mmask8>((cnt == 8u) ? 0xFFu : ((1u << cnt) - 1u));
            __m512i v = _mm512_maskz_loadu_epi64(km, static_cast<const void*>(ptr + i));
            __mmask8 lt = _mm512_mask_cmplt_epu64_mask(km, v, vk);
            total += popcnt32(static_cast<uint32_t>(lt));
            i += 8;
        }
        return total;
    } else if constexpr (std::is_same_v<T, int64_t>) {
        __m512i vk = _mm512_set1_epi64(static_cast<long long>(key));
        uint32_t total = 0;
        size_t i = 0;
        while (i < n) {
            uint32_t rem = static_cast<uint32_t>(n - i);
            uint32_t cnt = (rem > 8u) ? 8u : rem;
            __mmask8 km = static_cast<__mmask8>((cnt == 8u) ? 0xFFu : ((1u << cnt) - 1u));
            __m512i v = _mm512_maskz_loadu_epi64(km, static_cast<const void*>(ptr + i));
            __mmask8 lt = _mm512_mask_cmplt_epi64_mask(km, v, vk);
            total += popcnt32(static_cast<uint32_t>(lt));
            i += 8;
        }
        return total;
    } else
#endif
    {
        size_t c = 0;
        for (size_t i = 0; i < n; ++i) c += static_cast<size_t>(ptr[i] < key);
        return c;
    }
}

static inline size_t next_pow2(size_t v) noexcept {
    if (v <= 1) return 1;
    --v;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    v |= v >> 32;
    return v + 1;
}

} // namespace detail

// ============================================================================
// 5. APEX-Search v2 Main Index Class (ApexIndex<T>)
// ============================================================================

template <typename T = uint64_t>
class ApexIndex {
public:
    // Fused 32-byte cache-line-paired Segment (2 segments per 64B cache line!)
    // Allows count <= 1 resolution + leaf prediction from a SINGLE L1/L2 cache line.
    struct alignas(32) Segment {
        uint64_t key;        // start key K_s
        uint64_t next_key;   // K_{s+1} (UINT64_MAX for last segment)
        uint64_t slope_q63;  // Q63 fixed-point slope in [0, 2.0)
        int64_t  exact_base; // calibrated post-quantization window start offset
    };
    static_assert(sizeof(Segment) == 32);

    struct alignas(16) CoarseCell {
        uint64_t local_min;   // segs_[cell_start[c]].key
        uint32_t router_base; // start index in router_[] for this cell
        uint16_t local_mul;   // Q15 local affine zoom multiplier
        uint8_t  local_shift; // right shift bringing local span into <= 16 bits
        uint8_t  local_max_b; // M_c - 1 (max local bucket index in [0, 255])
    };
    static_assert(sizeof(CoarseCell) == 16);

    static constexpr uint32_t kQuantileRootFanout = 33; // 32 root splitters (256 B)
    static constexpr uint32_t kQuantileL1Fanout   = 65; // 64 L1 splitters per group (16.5 KiB)
    static constexpr uint32_t kQuantileCells      = kQuantileRootFanout * kQuantileL1Fanout; // 2145

    ApexIndex() = default;

    ApexIndex(const T* data, size_t n, BuildConfig cfg = {}) {
        build(data, n, cfg);
    }

    explicit ApexIndex(std::span<const T> data, BuildConfig cfg = {}) {
        build(data.data(), data.size(), cfg);
    }

    void build(std::span<const T> data, BuildConfig cfg = {}) {
        build(data.data(), data.size(), cfg);
    }

    void build(const T* data, size_t n, BuildConfig cfg = {}) {
        reset();
        data_ = data;
        n_ = n;
        if (n_ == 0) return;

        min_orig_key_ = data[0];
        max_orig_key_ = data[n - 1];
        min_key_u64_ = KeyTraits<T>::to_u64(min_orig_key_);
        max_key_u64_ = KeyTraits<T>::to_u64(max_orig_key_);

        // For N <= 64, handle directly via masked AVX-512 leaf scan with 0 index overhead
        if (n_ <= 64) {
            window_size_ = 32;
            router_mode_ = RouterMode::DIRECT_SIMD;
            num_segments_ = 0;
            return;
        }

        // 1. Streaming single-pass Atomic-Step Shrinking-Cone Exact PLA (zero global RunHead alloc!)
        uint32_t target_w =
            (cfg.force_window == 16 || cfg.force_window == 32 || cfg.force_window == 64)
                ? cfg.force_window
                : 32u;

        std::vector<BuiltSeg> built;
        built.reserve(4096);
        build_pla_streaming(data, n_, target_w, built);

        // Adaptive step to W = 64 on large DRAM datasets (N >= 32M) if S > 48,000
        // Keeps the entire index < 1.5 MB (100% L2- & STLB-resident even on 512 MB+ arrays!)
        if (cfg.force_window == 0 && n_ >= 32'000'000 && built.size() > 48'000) {
            target_w = 64u;
            built.clear();
            build_pla_streaming(data, n_, target_w, built);
        }

        window_size_ = target_w;
        max_leaf_start_ = n_ - window_size_;
        num_segments_ = static_cast<uint32_t>(built.size());

        // 2. Populate fused 32B Segment array + SoA seg_keys_ (padded +16 with UINT64_MAX)
        segs_.allocate(static_cast<size_t>(num_segments_) + 4u);
        seg_keys_.allocate(static_cast<size_t>(num_segments_) + 16u);
        for (uint32_t s = 0; s < num_segments_; ++s) {
            uint64_t nxt = (s + 1u < num_segments_)
                               ? built[s + 1u].start_key
                               : std::numeric_limits<uint64_t>::max();
            segs_[s] = Segment{
                built[s].start_key, nxt, built[s].slope_q63, built[s].exact_base
            };
            seg_keys_[s] = built[s].start_key;
        }
        for (size_t p = 0; p < 4u; ++p) {
            segs_[static_cast<size_t>(num_segments_) + p] = segs_[num_segments_ - 1u];
        }
        for (size_t p = 0; p < 16u; ++p) {
            seg_keys_[static_cast<size_t>(num_segments_) + p] =
                std::numeric_limits<uint64_t>::max();
        }

        // 3. Select & construct optimal polymorphic hardware router
        build_router(built, cfg.force_router);
    }

    // ------------------------------------------------------------------------
    // Single-Query Branchless lower_bound
    // ------------------------------------------------------------------------
    [[nodiscard]] inline size_t lower_bound(T key) const noexcept {
        if (__builtin_expect(n_ <= 64, 0)) {
            return detail::small_count_lt(data_, n_, key);
        }

        const uint64_t orig_u64 = KeyTraits<T>::to_u64(key);
        uint64_t ck = (orig_u64 < min_key_u64_) ? min_key_u64_ : orig_u64;
        ck = (ck > max_key_u64_) ? max_key_u64_ : ck;

        const size_t L = route_and_predict_single(ck);

        uint32_t off;
        if (__builtin_expect(window_size_ == 32u, 1)) {
            off = detail::leaf_count_lt<T, 32>(data_ + L, key);
        } else if (window_size_ == 64u) {
            off = detail::leaf_count_lt<T, 64>(data_ + L, key);
        } else {
            off = detail::leaf_count_lt<T, 16>(data_ + L, key);
        }
        const size_t ans = L + static_cast<size_t>(off);
        return (orig_u64 > max_key_u64_) ? n_ : ans;
    }

    // ------------------------------------------------------------------------
    // Single-Query Vectorized upper_bound
    // ------------------------------------------------------------------------
    [[nodiscard]] inline size_t upper_bound(T key) const noexcept {
        if (__builtin_expect(n_ == 0, 0)) return 0;
        const uint64_t u = KeyTraits<T>::to_u64(key);
        if (u >= max_key_u64_) return n_;
        if (n_ <= 64) {
            size_t c = 0;
            for (size_t i = 0; i < n_; ++i) {
                c += static_cast<size_t>(KeyTraits<T>::to_u64(data_[i]) <= u);
            }
            return c;
        }
        const uint64_t target_u = u + 1ULL;
        uint64_t ck = (target_u < min_key_u64_) ? min_key_u64_ : target_u;
        ck = (ck > max_key_u64_) ? max_key_u64_ : ck;

        const size_t L = route_and_predict_single(ck);
        uint32_t off;
        if (__builtin_expect(window_size_ == 32u, 1)) {
            off = detail::leaf_count_le<T, 32>(data_ + L, key);
        } else if (window_size_ == 64u) {
            off = detail::leaf_count_le<T, 64>(data_ + L, key);
        } else {
            off = detail::leaf_count_le<T, 16>(data_ + L, key);
        }
        return L + static_cast<size_t>(off);
    }

    [[nodiscard]] inline bool contains(T key) const noexcept {
        const size_t idx = lower_bound(key);
        return idx < n_ && KeyTraits<T>::to_u64(data_[idx]) == KeyTraits<T>::to_u64(key);
    }

    // ------------------------------------------------------------------------
    // 3-Stage Ring-Buffered Memory-Level Parallelism (MLP) Batch Pipeline
    // ------------------------------------------------------------------------
    void lower_bound_batch(const T* keys, size_t count, size_t* out) const noexcept {
        if (count == 0) return;
        if (n_ <= 64 || count < 48) {
            for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
            return;
        }

        if (window_size_ == 32u) {
            dispatch_batch<32>(keys, count, out);
        } else if (window_size_ == 64u) {
            dispatch_batch<64>(keys, count, out);
        } else {
            dispatch_batch<16>(keys, count, out);
        }
    }

    void upper_bound_batch(const T* keys, size_t count, size_t* out) const noexcept {
        for (size_t i = 0; i < count; ++i) out[i] = upper_bound(keys[i]);
    }

    // ------------------------------------------------------------------------
    // Introspection, Live Execution Trace & Diagnostics
    // ------------------------------------------------------------------------
    struct TraceResult {
        const char* router_mode = "DIRECT_SIMD";
        uint32_t num_segments   = 0;
        uint32_t window_size    = 32;
        uint32_t s_lo           = 0;
        uint32_t s_hi           = 0;
        uint32_t winning_seg    = 0;
        uint64_t seg_key        = 0;
        uint64_t seg_slope_q63  = 0;
        size_t   predicted_L    = 0;
        uint32_t avx512_offset  = 0;
        size_t   exact_index    = 0;
        uint32_t memory_hops    = 0;
    };

    [[nodiscard]] TraceResult trace_lower_bound(T key) const noexcept {
        TraceResult tr{};
        tr.router_mode = router_mode_name();
        tr.num_segments = num_segments_;
        tr.window_size = window_size_;
        if (n_ <= 64) {
            tr.exact_index = detail::small_count_lt(data_, n_, key);
            tr.avx512_offset = static_cast<uint32_t>(tr.exact_index);
            tr.memory_hops = 1;
            return tr;
        }
        const uint64_t orig_u64 = KeyTraits<T>::to_u64(key);
        uint64_t ck = (orig_u64 < min_key_u64_) ? min_key_u64_ : orig_u64;
        ck = (ck > max_key_u64_) ? max_key_u64_ : ck;

        uint32_t s_lo = 0, s_hi = num_segments_ - 1u, win_s = 0;
        uint32_t hops = 0;
        if (router_mode_ == RouterMode::FLAT_AFFINE) {
            route_bracket_affine(ck, s_lo, s_hi);
            hops = (s_hi - s_lo <= 1u) ? 3u : 4u;
        } else if (router_mode_ == RouterMode::FLAT_LOG) {
            route_bracket_log(ck, s_lo, s_hi);
            hops = (s_hi - s_lo <= 1u) ? 3u : 4u;
        } else if (router_mode_ == RouterMode::QUANTILE_DIRECT) {
            route_bracket_quantile_direct(ck, s_lo, s_hi);
            hops = 3u; // L1 quantile + seg_keys/segs + leaf
        } else if (router_mode_ == RouterMode::QUANTILE_ZOOM) {
            route_bracket_quantile_zoom(ck, s_lo, s_hi);
            hops = 4u;
        } else {
            s_lo = 0;
            s_hi = num_segments_ - 1u;
            hops = 2u;
        }

        if (router_mode_ == RouterMode::DIRECT_SIMD) {
            win_s = resolve_direct_simd(ck);
        } else {
            uint32_t count = s_hi - s_lo;
            if (count <= 1u) {
                const Segment* s0 = segs_.data() + s_lo;
                win_s = s_lo + static_cast<uint32_t>((count != 0u) & (ck >= s0->next_key));
            } else {
                win_s = refine_segment_multi(ck, s_lo, count);
            }
        }
        const Segment* sp = segs_.data() + win_s;
        const size_t L = predict_from_segment(sp, ck);
        uint32_t off = (window_size_ == 32u)
                           ? detail::leaf_count_lt<T, 32>(data_ + L, key)
                           : ((window_size_ == 64u)
                                  ? detail::leaf_count_lt<T, 64>(data_ + L, key)
                                  : detail::leaf_count_lt<T, 16>(data_ + L, key));
        tr.s_lo = s_lo;
        tr.s_hi = s_hi;
        tr.winning_seg = win_s;
        tr.seg_key = sp->key;
        tr.seg_slope_q63 = sp->slope_q63;
        tr.predicted_L = L;
        tr.avx512_offset = off;
        tr.exact_index = (orig_u64 > max_key_u64_) ? n_ : (L + static_cast<size_t>(off));
        tr.memory_hops = hops;
        return tr;
    }

    [[nodiscard]] size_t size() const noexcept { return n_; }
    [[nodiscard]] uint32_t num_segments() const noexcept { return num_segments_; }
    [[nodiscard]] uint32_t window_size() const noexcept { return window_size_; }
    [[nodiscard]] RouterMode router_mode() const noexcept { return router_mode_; }

    [[nodiscard]] const char* router_mode_name() const noexcept {
        switch (router_mode_) {
            case RouterMode::DIRECT_SIMD:     return "DIRECT_SIMD";
            case RouterMode::FLAT_AFFINE:     return "FLAT_AFFINE";
            case RouterMode::FLAT_LOG:        return "FLAT_LOG";
            case RouterMode::QUANTILE_DIRECT: return "QUANTILE_DIRECT";
            case RouterMode::QUANTILE_ZOOM:   return "QUANTILE_ZOOM";
            default:                          return "UNKNOWN";
        }
    }

    [[nodiscard]] size_t memory_bytes() const noexcept {
        size_t total = sizeof(*this);
        total += segs_.bytes();
        total += seg_keys_.bytes();
        total += router_.bytes();
        total += q_root_.bytes();
        total += q_l1_.bytes();
        total += q_cell_start_.bytes();
        total += q_cells_.bytes();
        return total;
    }

private:
    struct RunHead {
        uint64_t key;
        size_t   pos;
    };

    struct BuiltSeg {
        uint64_t start_key;
        uint64_t end_key;
        uint64_t weight;
        uint64_t slope_q63;
        int64_t  exact_base;
    };

    void reset() noexcept {
        data_ = nullptr;
        n_ = 0;
        max_leaf_start_ = 0;
        min_key_u64_ = 0;
        max_key_u64_ = 0;
        affine_lo_ = 0;
        affine_span_ = 0;
        affine_mul_ = 0;
        num_segments_ = 0;
        window_size_ = 32;
        log_m_bits_ = 8;
        router_mode_ = RouterMode::DIRECT_SIMD;
        segs_.reset();
        seg_keys_.reset();
        router_.reset();
        q_root_.reset();
        q_l1_.reset();
        q_cell_start_.reset();
        q_cells_.reset();
    }

    // ------------------------------------------------------------------------
    // Streaming Single-Pass Atomic-Step Shrinking-Cone Exact PLA Builder
    // ------------------------------------------------------------------------
    static inline uint64_t compute_pred_dy(
        uint64_t x, uint64_t x0, uint64_t slope_q63) noexcept {
        return static_cast<uint64_t>(
            (static_cast<unsigned __int128>(x - x0) *
             static_cast<unsigned __int128>(slope_q63)) >> 63);
    }

    static inline bool try_intersect_cone(
        uint64_t x, int64_t y,
        uint64_t x0, int64_t y0, int64_t eps,
        int64_t& cur_lo_n, uint64_t& cur_lo_d,
        int64_t& cur_hi_n, uint64_t& cur_hi_d) noexcept {
        const uint64_t dx = x - x0;
        if (dx == 0) {
            int64_t diff = y - y0;
            return (diff >= -eps && diff <= eps);
        }
        const int64_t dy = y - y0;
        const int64_t c_lo_n = dy - eps;
        const int64_t c_hi_n = dy + eps;
        if (c_hi_n < 0) return false;

        int64_t n_lo_n = cur_lo_n;
        uint64_t n_lo_d = cur_lo_d;
        if (c_lo_n > 0) {
            __int128 lhs = static_cast<__int128>(c_lo_n) *
                           static_cast<__int128>(static_cast<unsigned __int128>(cur_lo_d));
            __int128 rhs = static_cast<__int128>(cur_lo_n) *
                           static_cast<__int128>(static_cast<unsigned __int128>(dx));
            if (lhs > rhs) {
                n_lo_n = c_lo_n;
                n_lo_d = dx;
            }
        }

        int64_t n_hi_n = cur_hi_n;
        uint64_t n_hi_d = cur_hi_d;
        {
            __int128 lhs = static_cast<__int128>(c_hi_n) *
                           static_cast<__int128>(static_cast<unsigned __int128>(cur_hi_d));
            __int128 rhs = static_cast<__int128>(cur_hi_n) *
                           static_cast<__int128>(static_cast<unsigned __int128>(dx));
            if (lhs < rhs) {
                n_hi_n = c_hi_n;
                n_hi_d = dx;
            }
        }

        __int128 lo_cross = static_cast<__int128>(n_lo_n) *
                            static_cast<__int128>(static_cast<unsigned __int128>(n_hi_d));
        __int128 hi_cross = static_cast<__int128>(n_hi_n) *
                            static_cast<__int128>(static_cast<unsigned __int128>(n_lo_d));
        if (lo_cross > hi_cross) return false;

        cur_lo_n = n_lo_n;
        cur_lo_d = n_lo_d;
        cur_hi_n = n_hi_n;
        cur_hi_d = n_hi_d;
        return true;
    }

    // Emit verified segment(s) covering local runs[r_start .. r_end] with domain starting at first_x0.
    // Guarantees exact max_err - min_err <= W across EVERY step corner (including unseen gap keys).
    static void emit_verified_local(
        const std::vector<RunHead>& local_runs,
        size_t r_start, size_t r_end,
        uint64_t first_x0,
        size_t end_pos_exclusive,
        int64_t lo_num, uint64_t lo_den,
        int64_t hi_num, uint64_t hi_den,
        uint32_t W,
        std::vector<BuiltSeg>& out) {
        const uint64_t x0 = first_x0;
        const uint64_t x_end = local_runs[r_end].key;

        uint64_t slope_q63 = 0;
        if (r_start < r_end) {
            using u128 = unsigned __int128;
            u128 q_lo = (lo_num <= 0)
                            ? u128{0}
                            : ((static_cast<u128>(static_cast<uint64_t>(lo_num)) << 63) /
                               static_cast<u128>(lo_den));
            u128 q_hi = (hi_num <= 0)
                            ? u128{0}
                            : ((static_cast<u128>(static_cast<uint64_t>(hi_num)) << 63) /
                               static_cast<u128>(hi_den));
            const u128 u64_max = static_cast<u128>(std::numeric_limits<uint64_t>::max());
            if (q_lo > u64_max) q_lo = u64_max;
            if (q_hi > u64_max) q_hi = u64_max;
            if (q_lo > q_hi) q_lo = q_hi;
            slope_q63 = static_cast<uint64_t>((q_lo + q_hi) >> 1);
        }

        int64_t min_err = std::numeric_limits<int64_t>::max();
        int64_t max_err = std::numeric_limits<int64_t>::min();

        auto check_pt = [&](uint64_t x, size_t p) {
            uint64_t dy = compute_pred_dy(x, x0, slope_q63);
            int64_t err = static_cast<int64_t>(p) - static_cast<int64_t>(dy);
            if (err < min_err) min_err = err;
            if (err > max_err) max_err = err;
        };

        for (size_t j = r_start; j <= r_end; ++j) {
            const size_t p = local_runs[j].pos;
            const uint64_t xr = local_runs[j].key;
            const uint64_t xl = (j == r_start) ? x0 : (local_runs[j - 1].key + 1ULL);
            check_pt(xl, p);
            if (xr > xl) check_pt(xr, p);
        }

        if (max_err - min_err <= static_cast<int64_t>(W)) {
            uint64_t weight = (end_pos_exclusive > local_runs[r_start].pos)
                                  ? static_cast<uint64_t>(end_pos_exclusive - local_runs[r_start].pos)
                                  : 1ULL;
            out.push_back(BuiltSeg{x0, x_end, weight, slope_q63, min_err});
            return;
        }

        // Exact fallback split when quantization or non-duplicate optimization exceeded W
        assert(r_start < r_end);
        const size_t mid = r_start + (r_end - r_start) / 2;
        rebuild_local_slice(local_runs, r_start, mid, x0, local_runs[mid + 1].pos, W, out);
        rebuild_local_slice(
            local_runs, mid + 1, r_end, local_runs[mid].key + 1ULL, end_pos_exclusive, W, out);
    }

    static void rebuild_local_slice(
        const std::vector<RunHead>& local_runs,
        size_t range_begin, size_t range_end,
        uint64_t first_x0,
        size_t end_pos_exclusive,
        uint32_t W,
        std::vector<BuiltSeg>& out) {
        const int64_t eps = static_cast<int64_t>(W / 2u) - 2;
        size_t r_start = range_begin;
        uint64_t cur_x0 = first_x0;

        while (r_start <= range_end) {
            const int64_t y0 = static_cast<int64_t>(local_runs[r_start].pos);
            int64_t lo_n = 0, hi_n = 2;
            uint64_t lo_d = 1, hi_d = 1;

            if (local_runs[r_start].key > cur_x0) {
                bool ok = try_intersect_cone(
                    local_runs[r_start].key, y0, cur_x0, y0, eps, lo_n, lo_d, hi_n, hi_d);
                assert(ok);
                (void)ok;
            }

            size_t r_end = r_start;
            for (size_t j = r_start + 1; j <= range_end; ++j) {
                int64_t t_lo_n = lo_n, t_hi_n = hi_n;
                uint64_t t_lo_d = lo_d, t_hi_d = hi_d;
                uint64_t xl = local_runs[j - 1].key + 1ULL;
                uint64_t xr = local_runs[j].key;
                int64_t yj = static_cast<int64_t>(local_runs[j].pos);

                bool ok = try_intersect_cone(xl, yj, cur_x0, y0, eps, t_lo_n, t_lo_d, t_hi_n, t_hi_d);
                if (ok && xr > xl) {
                    ok = try_intersect_cone(xr, yj, cur_x0, y0, eps, t_lo_n, t_lo_d, t_hi_n, t_hi_d);
                }
                if (!ok) break;
                lo_n = t_lo_n; lo_d = t_lo_d;
                hi_n = t_hi_n; hi_d = t_hi_d;
                r_end = j;
            }

            size_t seg_end_pos = (r_end < range_end) ? local_runs[r_end + 1].pos : end_pos_exclusive;
            emit_verified_local(
                local_runs, r_start, r_end, cur_x0, seg_end_pos,
                lo_n, lo_d, hi_n, hi_d, W, out);
            cur_x0 = local_runs[r_end].key + 1ULL;
            r_start = r_end + 1;
        }
    }

    static void build_pla_streaming(
        const T* data, size_t n, uint32_t W, std::vector<BuiltSeg>& out) {
        if (n == 0) return;
        const int64_t eps = static_cast<int64_t>(W / 2u) - 2;

        std::vector<RunHead> seg_runs;
        seg_runs.reserve(4096);

        uint64_t prev_v = KeyTraits<T>::to_u64(data[0]);
        size_t   prev_pos = 0;

        uint64_t x0 = prev_v;
        int64_t  y0 = 0;
        int64_t  lo_n = 0, hi_n = 2;
        uint64_t lo_d = 1, hi_d = 1;
        seg_runs.push_back(RunHead{prev_v, 0});

        for (size_t i = 1; i < n; ++i) {
            const uint64_t cur_v = KeyTraits<T>::to_u64(data[i]);
            if (cur_v == prev_v) continue;

            // Distinct run head (cur_v, i)
            int64_t t_lo_n = lo_n, t_hi_n = hi_n;
            uint64_t t_lo_d = lo_d, t_hi_d = hi_d;
            const int64_t yj = static_cast<int64_t>(i);
            const uint64_t xl = prev_v + 1ULL;

            bool ok = true;
            // Non-duplicate interior step fast path: only test left gap corner when prev_v had duplicates
            if (i > prev_pos + 1 && cur_v > xl) {
                ok = try_intersect_cone(xl, yj, x0, y0, eps, t_lo_n, t_lo_d, t_hi_n, t_hi_d);
            }
            if (ok) {
                ok = try_intersect_cone(cur_v, yj, x0, y0, eps, t_lo_n, t_lo_d, t_hi_n, t_hi_d);
            }

            if (ok) {
                lo_n = t_lo_n; lo_d = t_lo_d;
                hi_n = t_hi_n; hi_d = t_hi_d;
                seg_runs.push_back(RunHead{cur_v, i});
            } else {
                // Close current segment and start a new one at x0 = prev_v + 1
                emit_verified_local(
                    seg_runs, 0, seg_runs.size() - 1, x0, i,
                    lo_n, lo_d, hi_n, hi_d, W, out);

                seg_runs.clear();
                seg_runs.push_back(RunHead{cur_v, i});
                x0 = xl;
                y0 = yj;
                lo_n = 0; lo_d = 1;
                hi_n = 2; hi_d = 1;
                if (cur_v > x0) {
                    bool ok0 = try_intersect_cone(cur_v, y0, x0, y0, eps, lo_n, lo_d, hi_n, hi_d);
                    assert(ok0);
                    (void)ok0;
                }
            }

            prev_v = cur_v;
            prev_pos = i;
        }

        // Flush final segment
        emit_verified_local(
            seg_runs, 0, seg_runs.size() - 1, x0, n,
            lo_n, lo_d, hi_n, hi_d, W, out);
    }

    // ------------------------------------------------------------------------
    // Polymorphic Build-Time Cost-Selected Hardware Router Construction
    // ------------------------------------------------------------------------
    static inline uint32_t map_affine(
        uint64_t ck, uint64_t lo, uint64_t span, uint64_t mul) noexcept {
        uint64_t u = (ck <= lo) ? 0ULL : (ck - lo);
        u = (u > span) ? span : u;
        return static_cast<uint32_t>(
            (static_cast<unsigned __int128>(u) * static_cast<unsigned __int128>(mul)) >> 64);
    }

    static inline uint32_t map_log(
        uint64_t ck, uint64_t min_k, int32_t m_bits) noexcept {
        const uint64_t u = ck - min_k;
        const int32_t lz = static_cast<int32_t>(detail::lzcnt64(u));
        int32_t s = (63 - m_bits) - lz;
        s = (s < 0) ? 0 : s;
        return (static_cast<uint32_t>(s) << m_bits) + static_cast<uint32_t>(u >> s);
    }

    static inline uint32_t map_local_zoom(uint64_t ck, const CoarseCell& cell) noexcept {
        const uint64_t d = ck - cell.local_min;
        const uint64_t u_sh = d >> cell.local_shift;
        const uint32_t u_cap = (u_sh > 65535ULL) ? 65535u : static_cast<uint32_t>(u_sh);
        uint32_t b = (u_cap * static_cast<uint32_t>(cell.local_mul)) >> 15;
        return (b > cell.local_max_b) ? static_cast<uint32_t>(cell.local_max_b) : b;
    }

    template <typename BucketFn>
    static double evaluate_flat_router(
        const std::vector<BuiltSeg>& segs,
        uint64_t total_weight,
        uint32_t num_buckets,
        double base_cost,
        BucketFn&& bucket_fn,
        std::vector<uint32_t>& table_out) {
        const uint32_t S = static_cast<uint32_t>(segs.size());
        table_out.assign(static_cast<size_t>(num_buckets) + 1u, S - 1u);

        uint32_t s_idx = 0;
        for (uint32_t b = 0; b < num_buckets; ++b) {
            while (s_idx < S && bucket_fn(segs[s_idx].start_key) < b) {
                ++s_idx;
            }
            table_out[b] = (s_idx == 0) ? 0u : (s_idx - 1u);
        }
        table_out[num_buckets] = S - 1u;

        auto pen = [](uint32_t c) -> double {
            if (c <= 1) return 0.05 * static_cast<double>(c); // 2-hop fast path (no seg_keys touch!)
            if (c <= 8) return 0.55 + 0.06 * static_cast<double>(c);
            return 2.4 + 1.5 * std::log2(static_cast<double>(c));
        };

        double weighted_penalty = 0.0;
        for (uint32_t s = 0; s < S; ++s) {
            uint32_t b0 = bucket_fn(segs[s].start_key);
            uint32_t b1 = bucket_fn(segs[s].end_key);
            uint32_t c0 = table_out[b0 + 1] - table_out[b0];
            uint32_t c1 = table_out[b1 + 1] - table_out[b1];
            weighted_penalty += static_cast<double>(segs[s].weight) * 0.5 * (pen(c0) + pen(c1));
        }
        return base_cost + weighted_penalty / static_cast<double>(total_weight);
    }

    void build_quantile_tables(const std::vector<BuiltSeg>& segs, uint32_t* cell_start_out) {
        const uint32_t S = static_cast<uint32_t>(segs.size());
        assert(S >= kQuantileCells);

        for (uint32_t c = 0; c <= kQuantileCells; ++c) {
            cell_start_out[c] = static_cast<uint32_t>(
                (static_cast<uint64_t>(c) * static_cast<uint64_t>(S)) / kQuantileCells);
        }

        q_root_.allocate(32);
        for (uint32_t i = 0; i < 32; ++i) {
            q_root_[i] = segs[cell_start_out[(i + 1u) * kQuantileL1Fanout]].start_key;
        }

        q_l1_.allocate(kQuantileRootFanout * 64u);
        for (uint32_t g = 0; g < kQuantileRootFanout; ++g) {
            for (uint32_t j = 0; j < 64u; ++j) {
                q_l1_[g * 64u + j] =
                    segs[cell_start_out[g * kQuantileL1Fanout + j + 1u]].start_key;
            }
        }
    }

    void build_quantile_direct(const std::vector<BuiltSeg>& segs) {
        uint32_t cell_start[kQuantileCells + 1];
        build_quantile_tables(segs, cell_start);
        q_cell_start_.allocate(kQuantileCells + 1u);
        std::memcpy(q_cell_start_.data(), cell_start, (kQuantileCells + 1u) * sizeof(uint32_t));
        router_mode_ = RouterMode::QUANTILE_DIRECT;
    }

    void build_quantile_zoom(const std::vector<BuiltSeg>& segs) {
        const uint32_t S = static_cast<uint32_t>(segs.size());
        uint32_t cell_start[kQuantileCells + 1];
        build_quantile_tables(segs, cell_start);

        q_cells_.allocate(kQuantileCells);
        std::vector<uint32_t> packed_router;
        packed_router.reserve(static_cast<size_t>(S) * 2u + kQuantileCells * 2u);

        for (uint32_t c = 0; c < kQuantileCells; ++c) {
            const uint32_t cs = cell_start[c];
            const uint32_t ce = cell_start[c + 1] - 1u;
            const uint32_t n_segs = ce - cs + 1u;

            CoarseCell cell{};
            cell.local_min = segs[cs].start_key;
            cell.router_base = static_cast<uint32_t>(packed_router.size());

            if (n_segs <= 1u) {
                q_cells_[c] = cell;
                packed_router.push_back(cs);
                packed_router.push_back(ce);
                continue;
            }

            const uint64_t local_span = segs[ce].start_key - cell.local_min;
            if (local_span == 0) {
                q_cells_[c] = cell;
                packed_router.push_back(cs);
                packed_router.push_back(ce);
                continue;
            }

            uint32_t M_c = static_cast<uint32_t>(
                std::min<size_t>(256u, std::max<size_t>(2u, detail::next_pow2(2u * n_segs))));
            uint8_t max_b = static_cast<uint8_t>(M_c - 1u);

            const uint32_t bits = 64u - detail::lzcnt64(local_span);
            const uint8_t shift = (bits > 16u) ? static_cast<uint8_t>(bits - 16u) : uint8_t{0};
            const uint32_t s_span = static_cast<uint32_t>(local_span >> shift);
            if (s_span < max_b) {
                max_b = static_cast<uint8_t>(s_span);
                M_c = static_cast<uint32_t>(max_b) + 1u;
            }
            const uint16_t mul = static_cast<uint16_t>(
                (static_cast<uint32_t>(max_b) << 15) / s_span);

            cell.local_shift = shift;
            cell.local_mul = mul;
            cell.local_max_b = max_b;
            q_cells_[c] = cell;

            uint32_t s_idx = cs;
            for (uint32_t b = 0; b < M_c; ++b) {
                while (s_idx <= ce && map_local_zoom(segs[s_idx].start_key, cell) < b) {
                    ++s_idx;
                }
                packed_router.push_back((s_idx == cs) ? cs : (s_idx - 1u));
            }
            packed_router.push_back(ce);
        }

        router_.allocate(packed_router.size());
        std::memcpy(router_.data(), packed_router.data(), packed_router.size() * sizeof(uint32_t));
        router_mode_ = RouterMode::QUANTILE_ZOOM;
    }

    void build_router(const std::vector<BuiltSeg>& segs, RouterMode force_mode) {
        const uint32_t S = static_cast<uint32_t>(segs.size());

        // Mode D: DIRECT_SIMD for tiny segment counts
        if (S <= 32u) {
            router_mode_ = RouterMode::DIRECT_SIMD;
            return;
        }

        if (force_mode == RouterMode::QUANTILE_DIRECT && S >= kQuantileCells) {
            build_quantile_direct(segs);
            return;
        }
        if (force_mode == RouterMode::QUANTILE_ZOOM && S >= kQuantileCells) {
            build_quantile_zoom(segs);
            return;
        }

        // Candidate A: FLAT_AFFINE (4x oversampling -> >98% queries hit count <= 1 fast path!)
        const uint32_t affine_B = static_cast<uint32_t>(
            std::clamp<size_t>(detail::next_pow2(static_cast<size_t>(S) * 4u), 256u, 262'144u));

        auto build_affine_candidate = [&](uint64_t lo, uint64_t hi,
                                          std::vector<uint32_t>& tbl,
                                          uint64_t& out_span,
                                          uint64_t& out_mul) -> double {
            uint64_t span = (hi > lo) ? (hi - lo) : 1ULL;
            unsigned __int128 raw_mul =
                (static_cast<unsigned __int128>(affine_B - 1u) << 64) /
                static_cast<unsigned __int128>(span);
            const unsigned __int128 u64_max =
                static_cast<unsigned __int128>(std::numeric_limits<uint64_t>::max());
            uint64_t mul = static_cast<uint64_t>((raw_mul > u64_max) ? u64_max : raw_mul);
            out_span = span;
            out_mul = mul;
            return evaluate_flat_router(
                segs, n_, affine_B, 0.0,
                [lo, span, mul](uint64_t k) { return map_affine(k, lo, span, mul); },
                tbl);
        };

        std::vector<uint32_t> affine_tbl;
        uint64_t best_aff_lo = segs.front().start_key;
        uint64_t best_aff_span = 1, best_aff_mul = 0;
        double affine_cost = build_affine_candidate(
            segs.front().start_key, segs.back().start_key,
            affine_tbl, best_aff_span, best_aff_mul);

        if (S >= 256u) {
            std::vector<uint32_t> trim_tbl;
            uint64_t t_lo = segs[S / 128u].start_key;
            uint64_t t_hi = segs[S - 1u - (S / 128u)].start_key;
            if (t_hi > t_lo) {
                uint64_t t_span = 1, t_mul = 0;
                double trim_cost = build_affine_candidate(t_lo, t_hi, trim_tbl, t_span, t_mul);
                if (trim_cost + 0.12 < affine_cost) {
                    affine_cost = trim_cost;
                    affine_tbl.swap(trim_tbl);
                    best_aff_lo = t_lo;
                    best_aff_span = t_span;
                    best_aff_mul = t_mul;
                }
            }
        }

        if (force_mode == RouterMode::FLAT_AFFINE) {
            affine_lo_ = best_aff_lo;
            affine_span_ = best_aff_span;
            affine_mul_ = best_aff_mul;
            router_.allocate(affine_tbl.size(), false);
            std::copy_n(affine_tbl.data(), affine_tbl.size(), router_.data());
            router_mode_ = RouterMode::FLAT_AFFINE;
            return;
        }

        // Candidate B: FLAT_LOG (Subnormal-Continuous Log-Mantissa Transform)
        int32_t m_bits = (S <= 2048u) ? 7 : ((S <= 12288u) ? 9 : 11);
        const uint32_t log_B = static_cast<uint32_t>(65 - m_bits) << m_bits;
        std::vector<uint32_t> log_tbl;
        const uint64_t seg_min_k = segs.front().start_key;
        double log_cost = evaluate_flat_router(
            segs, n_, log_B, 0.12,
            [seg_min_k, m_bits](uint64_t k) { return map_log(k, seg_min_k, m_bits); },
            log_tbl);

        if (force_mode == RouterMode::FLAT_LOG) {
            log_m_bits_ = m_bits;
            router_.allocate(log_tbl.size(), false);
            std::copy_n(log_tbl.data(), log_tbl.size(), router_.data());
            router_mode_ = RouterMode::FLAT_LOG;
            return;
        }

        // Cost-selected polymorphic dispatch: pick flat if fast (cost <= 1.35) or S < 2145
        double best_flat_cost = std::min(affine_cost, log_cost);
        if (best_flat_cost <= 1.35 || S < kQuantileCells) {
            if (affine_cost <= log_cost) {
                affine_lo_ = best_aff_lo;
                affine_span_ = best_aff_span;
                affine_mul_ = best_aff_mul;
                router_.allocate(affine_tbl.size(), false);
                std::copy_n(affine_tbl.data(), affine_tbl.size(), router_.data());
                router_mode_ = RouterMode::FLAT_AFFINE;
            } else {
                log_m_bits_ = m_bits;
                router_.allocate(log_tbl.size(), false);
                std::copy_n(log_tbl.data(), log_tbl.size(), router_.data());
                router_mode_ = RouterMode::FLAT_LOG;
            }
            return;
        }

        // Candidate C: L1-Pinned 2,145-Cell Quantile Router
        // Zero-indirection QUANTILE_DIRECT when <= 16 segments per cell (up to 34,320 segments);
        // else QUANTILE_ZOOM with per-cell Q15 local affine zoom.
        if (S <= kQuantileCells * 16u) {
            build_quantile_direct(segs);
        } else {
            build_quantile_zoom(segs);
        }
    }

    // ------------------------------------------------------------------------
    // Runtime Routing, Fused Segment Resolution & Leaf Prediction
    // ------------------------------------------------------------------------
    [[nodiscard]] APEX_ALWAYS_INLINE uint32_t resolve_direct_simd(uint64_t ck) const noexcept {
        const uint64_t* sk = seg_keys_.data();
        const uint32_t rem = num_segments_ - 1u;
        if (rem <= 8u) {
            return detail::count_le_u64_up_to_8(sk + 1, rem, ck);
        }
        uint32_t total = detail::count_le_u64_up_to_8(sk + 1, 8u, ck);
        uint32_t r1 = (rem > 16u) ? 8u : (rem - 8u);
        total += detail::count_le_u64_up_to_8(sk + 9, r1, ck);
        if (rem > 16u) {
            uint32_t r2 = (rem > 24u) ? 8u : (rem - 16u);
            total += detail::count_le_u64_up_to_8(sk + 17, r2, ck);
        }
        if (rem > 24u) {
            total += detail::count_le_u64_up_to_8(sk + 25, rem - 24u, ck);
        }
        return total;
    }

    APEX_ALWAYS_INLINE void route_bracket_affine(
        uint64_t ck, uint32_t& s_lo, uint32_t& s_hi) const noexcept {
        const uint32_t b = map_affine(ck, affine_lo_, affine_span_, affine_mul_);
        const uint32_t* rt = router_.data();
        s_lo = rt[b];
        s_hi = rt[b + 1u];
    }

    APEX_ALWAYS_INLINE void route_bracket_log(
        uint64_t ck, uint32_t& s_lo, uint32_t& s_hi) const noexcept {
        const uint32_t b = map_log(ck, min_key_u64_, log_m_bits_);
        const uint32_t* rt = router_.data();
        s_lo = rt[b];
        s_hi = rt[b + 1u];
    }

    APEX_ALWAYS_INLINE void route_bracket_quantile_direct(
        uint64_t ck, uint32_t& s_lo, uint32_t& s_hi) const noexcept {
        const uint32_t g = detail::count_le_u64_32(q_root_.data(), ck);
        const uint32_t sub = detail::count_le_u64_64(q_l1_.data() + g * 64u, ck);
        const uint32_t c = g * kQuantileL1Fanout + sub;
        const uint32_t* cs = q_cell_start_.data();
        s_lo = cs[c];
        s_hi = cs[c + 1u] - 1u;
    }

    APEX_ALWAYS_INLINE void route_bracket_quantile_zoom(
        uint64_t ck, uint32_t& s_lo, uint32_t& s_hi) const noexcept {
        const uint32_t g = detail::count_le_u64_32(q_root_.data(), ck);
        const uint32_t sub = detail::count_le_u64_64(q_l1_.data() + g * 64u, ck);
        const CoarseCell& cell = q_cells_[g * kQuantileL1Fanout + sub];
        const uint32_t lb = map_local_zoom(ck, cell);
        const uint32_t* rt = router_.data() + cell.router_base;
        s_lo = rt[lb];
        s_hi = rt[lb + 1u];
    }

    [[nodiscard]] APEX_ALWAYS_INLINE uint32_t refine_segment_multi(
        uint64_t ck, uint32_t s_lo, uint32_t count) const noexcept {
        const uint64_t* sk = seg_keys_.data();
        if (__builtin_expect(count <= 8u, 1)) {
            return s_lo + detail::count_le_u64_up_to_8(sk + s_lo + 1u, count, ck);
        }
        if (__builtin_expect(count <= 16u, 1)) {
            return s_lo + detail::count_le_u64_up_to_16(sk + s_lo + 1u, count, ck);
        }
        uint32_t lo = s_lo;
        uint32_t len = count;
        while (len > 16u) {
            uint32_t half = len >> 1;
            uint32_t mid = lo + half;
            lo = (sk[mid] <= ck) ? mid : lo;
            len -= half;
        }
        return lo + detail::count_le_u64_up_to_16(sk + lo + 1u, len, ck);
    }

    [[nodiscard]] APEX_ALWAYS_INLINE size_t predict_from_segment(
        const Segment* sp, uint64_t ck) const noexcept {
        const uint64_t dx = ck - sp->key;
        const uint64_t dy = static_cast<uint64_t>(
            (static_cast<unsigned __int128>(dx) *
             static_cast<unsigned __int128>(sp->slope_q63)) >> 63);
        int64_t raw = sp->exact_base + static_cast<int64_t>(dy);
        raw = (raw < 0) ? 0 : raw;
        const size_t L = static_cast<size_t>(raw);
        return (L > max_leaf_start_) ? max_leaf_start_ : L;
    }

    // Fused 2-hop resolution: count <= 1 resolves directly on segs_[s_lo] without touching seg_keys_!
    [[nodiscard]] APEX_ALWAYS_INLINE size_t resolve_and_predict(
        uint64_t ck, uint32_t s_lo, uint32_t s_hi) const noexcept {
        const uint32_t count = s_hi - s_lo;
        const Segment* sp;
        if (__builtin_expect(count <= 1u, 1)) {
            const Segment* s0 = segs_.data() + s_lo;
            size_t step = static_cast<size_t>((count != 0u) & (ck >= s0->next_key));
            sp = s0 + step;
        } else {
            uint32_t s = refine_segment_multi(ck, s_lo, count);
            sp = segs_.data() + s;
        }
        return predict_from_segment(sp, ck);
    }

    [[nodiscard]] APEX_ALWAYS_INLINE size_t route_and_predict_single(uint64_t ck) const noexcept {
        uint32_t s_lo, s_hi;
        if (__builtin_expect(router_mode_ == RouterMode::FLAT_AFFINE, 1)) {
            route_bracket_affine(ck, s_lo, s_hi);
            return resolve_and_predict(ck, s_lo, s_hi);
        }
        if (router_mode_ == RouterMode::FLAT_LOG) {
            route_bracket_log(ck, s_lo, s_hi);
            return resolve_and_predict(ck, s_lo, s_hi);
        }
        if (router_mode_ == RouterMode::QUANTILE_DIRECT) {
            route_bracket_quantile_direct(ck, s_lo, s_hi);
            return resolve_and_predict(ck, s_lo, s_hi);
        }
        if (router_mode_ == RouterMode::QUANTILE_ZOOM) {
            route_bracket_quantile_zoom(ck, s_lo, s_hi);
            return resolve_and_predict(ck, s_lo, s_hi);
        }
        const uint32_t s = resolve_direct_simd(ck);
        return predict_from_segment(segs_.data() + s, ck);
    }

    [[nodiscard]] inline uint32_t leaf_count_le_u64(size_t L, uint64_t u) const noexcept {
        uint32_t c = 0;
        const T* ptr = data_ + L;
        const uint32_t w = window_size_;
        for (uint32_t i = 0; i < w; ++i) {
            c += static_cast<uint32_t>(KeyTraits<T>::to_u64(ptr[i]) <= u);
        }
        return c;
    }

    // ------------------------------------------------------------------------
    // 3-Stage Ring-Buffered MLP Batch Pipeline
    // ------------------------------------------------------------------------
    template <uint32_t W>
    inline void prefetch_leaf(size_t L) const noexcept {
        const T* base = data_ + L;
        detail::prefetch_t0(base);
        if constexpr (sizeof(T) == 8) {
            detail::prefetch_t0(base + 8);
            if constexpr (W >= 32) {
                detail::prefetch_t0(base + 16);
                detail::prefetch_t0(base + 24);
            }
            if constexpr (W == 64) {
                detail::prefetch_t0(base + 32);
                detail::prefetch_t0(base + 40);
                detail::prefetch_t0(base + 48);
                detail::prefetch_t0(base + 56);
            }
        } else {
            if constexpr (W >= 32) {
                detail::prefetch_t0(base + 16);
            }
            if constexpr (W == 64) {
                detail::prefetch_t0(base + 32);
                detail::prefetch_t0(base + 48);
            }
        }
    }

    template <uint32_t W>
    void batch_direct_simd(const T* keys, size_t count, size_t* out) const noexcept {
        constexpr size_t P = 16;
        constexpr size_t kMask = P - 1;
        struct Slot {
            T orig_key;
            uint64_t orig_u64;
            size_t L;
        };
        Slot ring[P];

        auto stage_a = [&](size_t idx) {
            const T ok = keys[idx];
            const uint64_t u = KeyTraits<T>::to_u64(ok);
            uint64_t ck = (u < min_key_u64_) ? min_key_u64_ : u;
            ck = (ck > max_key_u64_) ? max_key_u64_ : ck;
            const uint32_t s = resolve_direct_simd(ck);
            const size_t L = predict_from_segment(segs_.data() + s, ck);
            prefetch_leaf<W>(L);
            ring[idx & kMask] = Slot{ok, u, L};
        };

        auto stage_b = [&](size_t idx) {
            const Slot& sl = ring[idx & kMask];
            const uint32_t off = detail::leaf_count_lt<T, W>(data_ + sl.L, sl.orig_key);
            const size_t ans = sl.L + static_cast<size_t>(off);
            out[idx] = (sl.orig_u64 > max_key_u64_) ? n_ : ans;
        };

        for (size_t i = 0; i < P; ++i) stage_a(i);
        for (size_t i = 0; i + P < count; ++i) {
            stage_b(i);
            stage_a(i + P);
        }
        for (size_t i = count - P; i < count; ++i) stage_b(i);
    }

    template <uint32_t W, RouterMode Mode>
    void batch_3stage(const T* keys, size_t count, size_t* out) const noexcept {
        constexpr size_t P = 16;
        constexpr size_t kMask = P - 1;

        struct S1 {
            T orig_key;
            uint64_t orig_u64;
            uint64_t ck;
            uint32_t s_lo;
            uint32_t s_hi;
        };
        struct S2 {
            T orig_key;
            uint64_t orig_u64;
            size_t L;
        };

        S1 ring1[P];
        S2 ring2[P];

        auto stage1 = [&](size_t idx) {
            const T ok = keys[idx];
            const uint64_t u = KeyTraits<T>::to_u64(ok);
            uint64_t ck = (u < min_key_u64_) ? min_key_u64_ : u;
            ck = (ck > max_key_u64_) ? max_key_u64_ : ck;
            uint32_t s_lo = 0, s_hi = 0;
            if constexpr (Mode == RouterMode::FLAT_AFFINE) {
                route_bracket_affine(ck, s_lo, s_hi);
            } else if constexpr (Mode == RouterMode::FLAT_LOG) {
                route_bracket_log(ck, s_lo, s_hi);
            } else if constexpr (Mode == RouterMode::QUANTILE_DIRECT) {
                route_bracket_quantile_direct(ck, s_lo, s_hi);
            } else {
                route_bracket_quantile_zoom(ck, s_lo, s_hi);
            }
            detail::prefetch_t0(segs_.data() + s_lo);
            if (__builtin_expect(s_hi - s_lo > 1u, 0)) {
                detail::prefetch_t0(seg_keys_.data() + s_lo + 1u);
            }
            ring1[idx & kMask] = S1{ok, u, ck, s_lo, s_hi};
        };

        auto stage2 = [&](size_t idx) {
            const S1& r = ring1[idx & kMask];
            const size_t L = resolve_and_predict(r.ck, r.s_lo, r.s_hi);
            prefetch_leaf<W>(L);
            ring2[idx & kMask] = S2{r.orig_key, r.orig_u64, L};
        };

        auto stage3 = [&](size_t idx) {
            const S2& r = ring2[idx & kMask];
            const uint32_t off = detail::leaf_count_lt<T, W>(data_ + r.L, r.orig_key);
            const size_t ans = r.L + static_cast<size_t>(off);
            out[idx] = (r.orig_u64 > max_key_u64_) ? n_ : ans;
        };

        for (size_t i = 0; i < P; ++i) stage1(i);
        for (size_t i = 0; i < P; ++i) {
            stage2(i);
            stage1(i + P);
        }

        const size_t steady_end = count - 2 * P;
        for (size_t i = 0; i < steady_end; ++i) {
            stage3(i);
            stage2(i + P);
            stage1(i + 2 * P);
        }

        for (size_t i = steady_end; i < count - P; ++i) {
            stage3(i);
            stage2(i + P);
        }
        for (size_t i = count - P; i < count; ++i) {
            stage3(i);
        }
    }

    template <uint32_t W>
    void dispatch_batch(const T* keys, size_t count, size_t* out) const noexcept {
        switch (router_mode_) {
            case RouterMode::DIRECT_SIMD:
                batch_direct_simd<W>(keys, count, out);
                break;
            case RouterMode::FLAT_AFFINE:
                batch_3stage<W, RouterMode::FLAT_AFFINE>(keys, count, out);
                break;
            case RouterMode::FLAT_LOG:
                batch_3stage<W, RouterMode::FLAT_LOG>(keys, count, out);
                break;
            case RouterMode::QUANTILE_DIRECT:
                batch_3stage<W, RouterMode::QUANTILE_DIRECT>(keys, count, out);
                break;
            case RouterMode::QUANTILE_ZOOM:
                batch_3stage<W, RouterMode::QUANTILE_ZOOM>(keys, count, out);
                break;
            default:
                for (size_t i = 0; i < count; ++i) out[i] = lower_bound(keys[i]);
                break;
        }
    }

    // ------------------------------------------------------------------------
    // Hot-Path Compact Member Layout
    // ------------------------------------------------------------------------
    const T* data_ = nullptr;
    size_t   n_ = 0;
    size_t   max_leaf_start_ = 0;

    uint64_t min_key_u64_ = 0;
    uint64_t max_key_u64_ = 0;
    T        min_orig_key_{};
    T        max_orig_key_{};

    uint64_t affine_lo_ = 0;
    uint64_t affine_span_ = 0;
    uint64_t affine_mul_ = 0;

    uint32_t   num_segments_ = 0;
    uint32_t   window_size_ = 32;
    int32_t    log_m_bits_ = 8;
    RouterMode router_mode_ = RouterMode::DIRECT_SIMD;

    AlignedBuffer<Segment>    segs_;
    AlignedBuffer<uint64_t>   seg_keys_;
    AlignedBuffer<uint32_t>   router_;
    AlignedBuffer<uint64_t>   q_root_;
    AlignedBuffer<uint64_t>   q_l1_;
    AlignedBuffer<uint32_t>   q_cell_start_;
    AlignedBuffer<CoarseCell> q_cells_;
};

} // namespace apex
