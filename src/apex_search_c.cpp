#define APEX_SEARCH_BUILDING_SHARED 1
#include "apex/apex_search_c.h"
#include "apex/apex_search.hpp"
#include "apex/dynamic_apex.hpp"

#include <new>
#include <span>

namespace {

template <typename T>
struct StaticHolder {
    apex::HugePageBuffer<T> owned;
    apex::ApexIndex<T> index;
};

template <typename T>
struct DynamicHolder {
    apex::DynamicApexIndex<T> index;
};

template <typename Holder, typename T>
Holder* make_static_owning(const T* data, size_t n) noexcept {
    try {
        auto* h = new Holder();
        if (n > 0 && data != nullptr) {
            h->owned = apex::HugePageBuffer<T>::from_span(std::span<const T>(data, n));
            h->index.build(h->owned.data(), h->owned.size());
        }
        return h;
    } catch (...) {
        return nullptr;
    }
}

template <typename Holder, typename T>
Holder* make_static_view(const T* data, size_t n) noexcept {
    try {
        auto* h = new Holder();
        if (n > 0 && data != nullptr) {
            h->index.build(data, n);
        }
        return h;
    } catch (...) {
        return nullptr;
    }
}

template <typename Holder, typename T>
Holder* make_dynamic_empty() noexcept {
    try {
        return new Holder();
    } catch (...) {
        return nullptr;
    }
}

template <typename Holder, typename T>
Holder* make_dynamic_sorted(const T* data, size_t n) noexcept {
    try {
        auto* h = new Holder();
        if (n > 0 && data != nullptr) {
            h->index.build_from_sorted(data, n);
        }
        return h;
    } catch (...) {
        return nullptr;
    }
}

} // namespace

struct apex_u64 : StaticHolder<uint64_t> {};
struct apex_i64 : StaticHolder<int64_t> {};
struct apex_f64 : StaticHolder<double> {};

struct apex_dyn_u64 : DynamicHolder<uint64_t> {};
struct apex_dyn_i64 : DynamicHolder<int64_t> {};
struct apex_dyn_f64 : DynamicHolder<double> {};

extern "C" {

const char* apex_version(void) {
    return apex::kVersion;
}

#define APEX_DEFINE_STATIC_C_API(TAG, T, HANDLE)                                                \
    HANDLE* apex_##TAG##_new(const T* sorted_data, size_t n) {                                  \
        return make_static_owning<HANDLE, T>(sorted_data, n);                                   \
    }                                                                                           \
    HANDLE* apex_##TAG##_new_view(const T* sorted_data, size_t n) {                             \
        return make_static_view<HANDLE, T>(sorted_data, n);                                     \
    }                                                                                           \
    void apex_##TAG##_free(HANDLE* h) {                                                         \
        delete h;                                                                               \
    }                                                                                           \
    size_t apex_##TAG##_size(const HANDLE* h) {                                                 \
        return h ? h->index.size() : 0;                                                         \
    }                                                                                           \
    size_t apex_##TAG##_memory_bytes(const HANDLE* h) {                                         \
        return h ? h->index.memory_bytes() : 0;                                                 \
    }                                                                                           \
    const char* apex_##TAG##_router_mode(const HANDLE* h) {                                     \
        return h ? h->index.router_mode_name() : "NULL";                                        \
    }                                                                                           \
    size_t apex_##TAG##_lower_bound(const HANDLE* h, T key) {                                   \
        return h ? h->index.lower_bound(key) : 0;                                               \
    }                                                                                           \
    size_t apex_##TAG##_upper_bound(const HANDLE* h, T key) {                                   \
        return h ? h->index.upper_bound(key) : 0;                                               \
    }                                                                                           \
    bool apex_##TAG##_contains(const HANDLE* h, T key) {                                        \
        return h ? h->index.contains(key) : false;                                              \
    }                                                                                           \
    void apex_##TAG##_lower_bound_batch(                                                        \
        const HANDLE* h, const T* keys, size_t count, size_t* out) {                            \
        if (h && keys && out && count > 0) {                                                    \
            h->index.lower_bound_batch(keys, count, out);                                       \
        }                                                                                       \
    }                                                                                           \
    void apex_##TAG##_upper_bound_batch(                                                        \
        const HANDLE* h, const T* keys, size_t count, size_t* out) {                            \
        if (h && keys && out && count > 0) {                                                    \
            h->index.upper_bound_batch(keys, count, out);                                       \
        }                                                                                       \
    }

APEX_DEFINE_STATIC_C_API(u64, uint64_t, apex_u64)
APEX_DEFINE_STATIC_C_API(i64, int64_t, apex_i64)
APEX_DEFINE_STATIC_C_API(f64, double, apex_f64)

#define APEX_DEFINE_DYNAMIC_C_API(TAG, T, HANDLE)                                               \
    HANDLE* apex_dyn_##TAG##_new(void) {                                                        \
        return make_dynamic_empty<HANDLE, T>();                                                 \
    }                                                                                           \
    HANDLE* apex_dyn_##TAG##_from_sorted(const T* sorted_data, size_t n) {                      \
        return make_dynamic_sorted<HANDLE, T>(sorted_data, n);                                  \
    }                                                                                           \
    void apex_dyn_##TAG##_free(HANDLE* h) {                                                     \
        delete h;                                                                               \
    }                                                                                           \
    void apex_dyn_##TAG##_insert(HANDLE* h, T key) {                                            \
        if (h) h->index.insert(key);                                                            \
    }                                                                                           \
    bool apex_dyn_##TAG##_erase_one(HANDLE* h, T key) {                                         \
        return h ? h->index.erase_one(key) : false;                                             \
    }                                                                                           \
    void apex_dyn_##TAG##_compact(HANDLE* h) {                                                  \
        if (h) h->index.compact();                                                              \
    }                                                                                           \
    size_t apex_dyn_##TAG##_lower_bound(const HANDLE* h, T key) {                               \
        return h ? h->index.lower_bound(key) : 0;                                               \
    }                                                                                           \
    size_t apex_dyn_##TAG##_upper_bound(const HANDLE* h, T key) {                               \
        return h ? h->index.upper_bound(key) : 0;                                               \
    }                                                                                           \
    size_t apex_dyn_##TAG##_count(const HANDLE* h, T key) {                                     \
        return h ? h->index.count(key) : 0;                                                     \
    }                                                                                           \
    bool apex_dyn_##TAG##_contains(const HANDLE* h, T key) {                                    \
        return h ? h->index.contains(key) : false;                                              \
    }                                                                                           \
    void apex_dyn_##TAG##_lower_bound_batch(                                                    \
        const HANDLE* h, const T* keys, size_t count, size_t* out) {                            \
        if (h && keys && out && count > 0) {                                                    \
            h->index.lower_bound_batch(keys, count, out);                                       \
        }                                                                                       \
    }                                                                                           \
    size_t apex_dyn_##TAG##_size(const HANDLE* h) {                                             \
        return h ? h->index.size() : 0;                                                         \
    }                                                                                           \
    size_t apex_dyn_##TAG##_memory_bytes(const HANDLE* h) {                                     \
        return h ? h->index.memory_bytes() : 0;                                                 \
    }

APEX_DEFINE_DYNAMIC_C_API(u64, uint64_t, apex_dyn_u64)
APEX_DEFINE_DYNAMIC_C_API(i64, int64_t, apex_dyn_i64)
APEX_DEFINE_DYNAMIC_C_API(f64, double, apex_dyn_f64)

} // extern "C"
