/*
 * APEX-Search v1.1.0 — C99 FFI ABI Header
 *
 * Exposes static (HugePage-backed & zero-copy view) and 3-tier dynamic LSM
 * sorted search indices for uint64_t, int64_t, and double (IEEE-754 non-NaN).
 *
 * License: MIT (Copyright (c) 2026-2027 MinaryHub)
 */
#ifndef APEX_SEARCH_C_H
#define APEX_SEARCH_C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) || defined(__CYGWIN__)
  #if defined(APEX_SEARCH_BUILDING_SHARED)
    #define APEX_API __declspec(dllexport)
  #else
    #define APEX_API
  #endif
#elif defined(__GNUC__) || defined(__clang__)
  #define APEX_API __attribute__((visibility("default")))
#else
  #define APEX_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Library version string ("1.1.0") */
APEX_API const char* apex_version(void);

/* Opaque handle types */
typedef struct apex_u64 apex_u64_t;
typedef struct apex_i64 apex_i64_t;
typedef struct apex_f64 apex_f64_t;

typedef struct apex_dyn_u64 apex_dyn_u64_t;
typedef struct apex_dyn_i64 apex_dyn_i64_t;
typedef struct apex_dyn_f64 apex_dyn_f64_t;

/* ============================================================================
 * 1. Static Sorted Index — uint64_t
 * ============================================================================ */

/* Copies sorted_data into a 2 MiB HugePage-aligned internal buffer and builds index. */
APEX_API apex_u64_t* apex_u64_new(const uint64_t* sorted_data, size_t n);
/* Zero-copy view over caller-owned sorted_data (caller must keep buffer alive). */
APEX_API apex_u64_t* apex_u64_new_view(const uint64_t* sorted_data, size_t n);
APEX_API void        apex_u64_free(apex_u64_t* h);

APEX_API size_t      apex_u64_size(const apex_u64_t* h);
APEX_API size_t      apex_u64_memory_bytes(const apex_u64_t* h);
APEX_API const char* apex_u64_router_mode(const apex_u64_t* h);

APEX_API size_t      apex_u64_lower_bound(const apex_u64_t* h, uint64_t key);
APEX_API size_t      apex_u64_upper_bound(const apex_u64_t* h, uint64_t key);
APEX_API bool        apex_u64_contains(const apex_u64_t* h, uint64_t key);
APEX_API void        apex_u64_lower_bound_batch(const apex_u64_t* h, const uint64_t* keys, size_t count, size_t* out);
APEX_API void        apex_u64_upper_bound_batch(const apex_u64_t* h, const uint64_t* keys, size_t count, size_t* out);

/* ============================================================================
 * 2. Static Sorted Index — int64_t
 * ============================================================================ */

APEX_API apex_i64_t* apex_i64_new(const int64_t* sorted_data, size_t n);
APEX_API apex_i64_t* apex_i64_new_view(const int64_t* sorted_data, size_t n);
APEX_API void        apex_i64_free(apex_i64_t* h);

APEX_API size_t      apex_i64_size(const apex_i64_t* h);
APEX_API size_t      apex_i64_memory_bytes(const apex_i64_t* h);
APEX_API const char* apex_i64_router_mode(const apex_i64_t* h);

APEX_API size_t      apex_i64_lower_bound(const apex_i64_t* h, int64_t key);
APEX_API size_t      apex_i64_upper_bound(const apex_i64_t* h, int64_t key);
APEX_API bool        apex_i64_contains(const apex_i64_t* h, int64_t key);
APEX_API void        apex_i64_lower_bound_batch(const apex_i64_t* h, const int64_t* keys, size_t count, size_t* out);
APEX_API void        apex_i64_upper_bound_batch(const apex_i64_t* h, const int64_t* keys, size_t count, size_t* out);

/* ============================================================================
 * 3. Static Sorted Index — double (IEEE-754 non-NaN)
 * ============================================================================ */

APEX_API apex_f64_t* apex_f64_new(const double* sorted_data, size_t n);
APEX_API apex_f64_t* apex_f64_new_view(const double* sorted_data, size_t n);
APEX_API void        apex_f64_free(apex_f64_t* h);

APEX_API size_t      apex_f64_size(const apex_f64_t* h);
APEX_API size_t      apex_f64_memory_bytes(const apex_f64_t* h);
APEX_API const char* apex_f64_router_mode(const apex_f64_t* h);

APEX_API size_t      apex_f64_lower_bound(const apex_f64_t* h, double key);
APEX_API size_t      apex_f64_upper_bound(const apex_f64_t* h, double key);
APEX_API bool        apex_f64_contains(const apex_f64_t* h, double key);
APEX_API void        apex_f64_lower_bound_batch(const apex_f64_t* h, const double* keys, size_t count, size_t* out);
APEX_API void        apex_f64_upper_bound_batch(const apex_f64_t* h, const double* keys, size_t count, size_t* out);

/* ============================================================================
 * 4. 3-Tier Dynamic LSM Index — uint64_t / int64_t / double
 * ============================================================================ */

APEX_API apex_dyn_u64_t* apex_dyn_u64_new(void);
APEX_API apex_dyn_u64_t* apex_dyn_u64_from_sorted(const uint64_t* sorted_data, size_t n);
APEX_API void            apex_dyn_u64_free(apex_dyn_u64_t* h);
APEX_API void            apex_dyn_u64_insert(apex_dyn_u64_t* h, uint64_t key);
APEX_API bool            apex_dyn_u64_erase_one(apex_dyn_u64_t* h, uint64_t key);
APEX_API void            apex_dyn_u64_compact(apex_dyn_u64_t* h);
APEX_API size_t          apex_dyn_u64_lower_bound(const apex_dyn_u64_t* h, uint64_t key);
APEX_API size_t          apex_dyn_u64_upper_bound(const apex_dyn_u64_t* h, uint64_t key);
APEX_API size_t          apex_dyn_u64_count(const apex_dyn_u64_t* h, uint64_t key);
APEX_API bool            apex_dyn_u64_contains(const apex_dyn_u64_t* h, uint64_t key);
APEX_API void            apex_dyn_u64_lower_bound_batch(const apex_dyn_u64_t* h, const uint64_t* keys, size_t count, size_t* out);
APEX_API size_t          apex_dyn_u64_size(const apex_dyn_u64_t* h);
APEX_API size_t          apex_dyn_u64_memory_bytes(const apex_dyn_u64_t* h);

APEX_API apex_dyn_i64_t* apex_dyn_i64_new(void);
APEX_API apex_dyn_i64_t* apex_dyn_i64_from_sorted(const int64_t* sorted_data, size_t n);
APEX_API void            apex_dyn_i64_free(apex_dyn_i64_t* h);
APEX_API void            apex_dyn_i64_insert(apex_dyn_i64_t* h, int64_t key);
APEX_API bool            apex_dyn_i64_erase_one(apex_dyn_i64_t* h, int64_t key);
APEX_API void            apex_dyn_i64_compact(apex_dyn_i64_t* h);
APEX_API size_t          apex_dyn_i64_lower_bound(const apex_dyn_i64_t* h, int64_t key);
APEX_API size_t          apex_dyn_i64_upper_bound(const apex_dyn_i64_t* h, int64_t key);
APEX_API size_t          apex_dyn_i64_count(const apex_dyn_i64_t* h, int64_t key);
APEX_API bool            apex_dyn_i64_contains(const apex_dyn_i64_t* h, int64_t key);
APEX_API void            apex_dyn_i64_lower_bound_batch(const apex_dyn_i64_t* h, const int64_t* keys, size_t count, size_t* out);
APEX_API size_t          apex_dyn_i64_size(const apex_dyn_i64_t* h);
APEX_API size_t          apex_dyn_i64_memory_bytes(const apex_dyn_i64_t* h);

APEX_API apex_dyn_f64_t* apex_dyn_f64_new(void);
APEX_API apex_dyn_f64_t* apex_dyn_f64_from_sorted(const double* sorted_data, size_t n);
APEX_API void            apex_dyn_f64_free(apex_dyn_f64_t* h);
APEX_API void            apex_dyn_f64_insert(apex_dyn_f64_t* h, double key);
APEX_API bool            apex_dyn_f64_erase_one(apex_dyn_f64_t* h, double key);
APEX_API void            apex_dyn_f64_compact(apex_dyn_f64_t* h);
APEX_API size_t          apex_dyn_f64_lower_bound(const apex_dyn_f64_t* h, double key);
APEX_API size_t          apex_dyn_f64_upper_bound(const apex_dyn_f64_t* h, double key);
APEX_API size_t          apex_dyn_f64_count(const apex_dyn_f64_t* h, double key);
APEX_API bool            apex_dyn_f64_contains(const apex_dyn_f64_t* h, double key);
APEX_API void            apex_dyn_f64_lower_bound_batch(const apex_dyn_f64_t* h, const double* keys, size_t count, size_t* out);
APEX_API size_t          apex_dyn_f64_size(const apex_dyn_f64_t* h);
APEX_API size_t          apex_dyn_f64_memory_bytes(const apex_dyn_f64_t* h);

#ifdef __cplusplus
}
#endif

#endif /* APEX_SEARCH_C_H */
