#include <jni.h>
#include "apex/apex_search.hpp"
#include "apex/dynamic_apex.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

namespace {

template <typename T>
struct StaticJniHolder {
    apex::HugePageBuffer<T> owned;
    apex::ApexIndex<T> index;
};

template <typename T>
struct DynamicJniHolder {
    apex::DynamicApexIndex<T> index;
};

using StaticI64  = StaticJniHolder<int64_t>;
using StaticF64  = StaticJniHolder<double>;
using DynamicI64 = DynamicJniHolder<int64_t>;

} // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_io_minaryhub_apexsearch_NativeBridge_version(
    JNIEnv* env, jclass) {
    return env->NewStringUTF(apex::kVersion);
}

/* ============================================================================
 * Static long[] (int64_t)
 * ============================================================================ */

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64New(
    JNIEnv* env, jclass, jlongArray arr) {
    if (!arr) return 0;
    const jsize n = env->GetArrayLength(arr);
    auto* h = new StaticI64();
    if (n > 0) {
        h->owned.allocate(static_cast<size_t>(n));
        env->GetLongArrayRegion(arr, 0, n, reinterpret_cast<jlong*>(h->owned.data()));
        h->index.build(h->owned.data(), h->owned.size());
    }
    return reinterpret_cast<jlong>(h);
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64Free(
    JNIEnv*, jclass, jlong ptr) {
    delete reinterpret_cast<StaticI64*>(ptr);
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64Size(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    return h ? static_cast<jint>(h->index.size()) : 0;
}

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64MemoryBytes(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    return h ? static_cast<jlong>(h->index.memory_bytes()) : 0;
}

JNIEXPORT jstring JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64RouterMode(
    JNIEnv* env, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    return env->NewStringUTF(h ? h->index.router_mode_name() : "NULL");
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64LowerBound(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    return h ? static_cast<jint>(h->index.lower_bound(static_cast<int64_t>(key))) : 0;
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64UpperBound(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    return h ? static_cast<jint>(h->index.upper_bound(static_cast<int64_t>(key))) : 0;
}

JNIEXPORT jboolean JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64Contains(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    return (h && h->index.contains(static_cast<int64_t>(key))) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_i64LowerBoundBatch(
    JNIEnv* env, jclass, jlong ptr, jlongArray keys, jintArray out) {
    auto* h = reinterpret_cast<const StaticI64*>(ptr);
    if (!h || !keys || !out) return;
    const jsize count = env->GetArrayLength(keys);
    if (count <= 0) return;

    jlong* kptr = env->GetLongArrayElements(keys, nullptr);
    jint* optr = env->GetIntArrayElements(out, nullptr);
    if (kptr && optr) {
        constexpr size_t kChunk = 4096;
        size_t tmp[kChunk];
        for (size_t off = 0; off < static_cast<size_t>(count); off += kChunk) {
            const size_t len = std::min(kChunk, static_cast<size_t>(count) - off);
            h->index.lower_bound_batch(
                reinterpret_cast<const int64_t*>(kptr) + off, len, tmp);
            for (size_t i = 0; i < len; ++i) {
                optr[off + i] = static_cast<jint>(tmp[i]);
            }
        }
    }
    if (kptr) env->ReleaseLongArrayElements(keys, kptr, JNI_ABORT);
    if (optr) env->ReleaseIntArrayElements(out, optr, 0);
}

/* ============================================================================
 * Static double[] (IEEE-754 double)
 * ============================================================================ */

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64New(
    JNIEnv* env, jclass, jdoubleArray arr) {
    if (!arr) return 0;
    const jsize n = env->GetArrayLength(arr);
    auto* h = new StaticF64();
    if (n > 0) {
        h->owned.allocate(static_cast<size_t>(n));
        env->GetDoubleArrayRegion(arr, 0, n, reinterpret_cast<jdouble*>(h->owned.data()));
        h->index.build(h->owned.data(), h->owned.size());
    }
    return reinterpret_cast<jlong>(h);
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64Free(
    JNIEnv*, jclass, jlong ptr) {
    delete reinterpret_cast<StaticF64*>(ptr);
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64Size(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    return h ? static_cast<jint>(h->index.size()) : 0;
}

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64MemoryBytes(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    return h ? static_cast<jlong>(h->index.memory_bytes()) : 0;
}

JNIEXPORT jstring JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64RouterMode(
    JNIEnv* env, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    return env->NewStringUTF(h ? h->index.router_mode_name() : "NULL");
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64LowerBound(
    JNIEnv*, jclass, jlong ptr, jdouble key) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    return h ? static_cast<jint>(h->index.lower_bound(static_cast<double>(key))) : 0;
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64UpperBound(
    JNIEnv*, jclass, jlong ptr, jdouble key) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    return h ? static_cast<jint>(h->index.upper_bound(static_cast<double>(key))) : 0;
}

JNIEXPORT jboolean JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64Contains(
    JNIEnv*, jclass, jlong ptr, jdouble key) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    return (h && h->index.contains(static_cast<double>(key))) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_f64LowerBoundBatch(
    JNIEnv* env, jclass, jlong ptr, jdoubleArray keys, jintArray out) {
    auto* h = reinterpret_cast<const StaticF64*>(ptr);
    if (!h || !keys || !out) return;
    const jsize count = env->GetArrayLength(keys);
    if (count <= 0) return;

    jdouble* kptr = env->GetDoubleArrayElements(keys, nullptr);
    jint* optr = env->GetIntArrayElements(out, nullptr);
    if (kptr && optr) {
        constexpr size_t kChunk = 4096;
        size_t tmp[kChunk];
        for (size_t off = 0; off < static_cast<size_t>(count); off += kChunk) {
            const size_t len = std::min(kChunk, static_cast<size_t>(count) - off);
            h->index.lower_bound_batch(
                reinterpret_cast<const double*>(kptr) + off, len, tmp);
            for (size_t i = 0; i < len; ++i) {
                optr[off + i] = static_cast<jint>(tmp[i]);
            }
        }
    }
    if (kptr) env->ReleaseDoubleArrayElements(keys, kptr, JNI_ABORT);
    if (optr) env->ReleaseIntArrayElements(out, optr, 0);
}

/* ============================================================================
 * 3-Tier Dynamic LSM Index (long / int64_t)
 * ============================================================================ */

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64New(
    JNIEnv*, jclass) {
    return reinterpret_cast<jlong>(new DynamicI64());
}

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64FromSorted(
    JNIEnv* env, jclass, jlongArray arr) {
    auto* h = new DynamicI64();
    if (arr) {
        const jsize n = env->GetArrayLength(arr);
        if (n > 0) {
            std::vector<int64_t> tmp(static_cast<size_t>(n));
            env->GetLongArrayRegion(arr, 0, n, reinterpret_cast<jlong*>(tmp.data()));
            h->index.build_from_sorted(tmp.data(), tmp.size());
        }
    }
    return reinterpret_cast<jlong>(h);
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64Free(
    JNIEnv*, jclass, jlong ptr) {
    delete reinterpret_cast<DynamicI64*>(ptr);
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64Insert(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<DynamicI64*>(ptr);
    if (h) h->index.insert(static_cast<int64_t>(key));
}

JNIEXPORT jboolean JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64EraseOne(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<DynamicI64*>(ptr);
    return (h && h->index.erase_one(static_cast<int64_t>(key))) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64Compact(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<DynamicI64*>(ptr);
    if (h) h->index.compact();
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64LowerBound(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    return h ? static_cast<jint>(h->index.lower_bound(static_cast<int64_t>(key))) : 0;
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64UpperBound(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    return h ? static_cast<jint>(h->index.upper_bound(static_cast<int64_t>(key))) : 0;
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64Count(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    return h ? static_cast<jint>(h->index.count(static_cast<int64_t>(key))) : 0;
}

JNIEXPORT jboolean JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64Contains(
    JNIEnv*, jclass, jlong ptr, jlong key) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    return (h && h->index.contains(static_cast<int64_t>(key))) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64LowerBoundBatch(
    JNIEnv* env, jclass, jlong ptr, jlongArray keys, jintArray out) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    if (!h || !keys || !out) return;
    const jsize count = env->GetArrayLength(keys);
    if (count <= 0) return;

    jlong* kptr = env->GetLongArrayElements(keys, nullptr);
    jint* optr = env->GetIntArrayElements(out, nullptr);
    if (kptr && optr) {
        constexpr size_t kChunk = 4096;
        size_t tmp[kChunk];
        for (size_t off = 0; off < static_cast<size_t>(count); off += kChunk) {
            const size_t len = std::min(kChunk, static_cast<size_t>(count) - off);
            h->index.lower_bound_batch(
                reinterpret_cast<const int64_t*>(kptr) + off, len, tmp);
            for (size_t i = 0; i < len; ++i) {
                optr[off + i] = static_cast<jint>(tmp[i]);
            }
        }
    }
    if (kptr) env->ReleaseLongArrayElements(keys, kptr, JNI_ABORT);
    if (optr) env->ReleaseIntArrayElements(out, optr, 0);
}

JNIEXPORT jint JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64Size(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    return h ? static_cast<jint>(h->index.size()) : 0;
}

JNIEXPORT jlong JNICALL Java_io_minaryhub_apexsearch_NativeBridge_dynI64MemoryBytes(
    JNIEnv*, jclass, jlong ptr) {
    auto* h = reinterpret_cast<const DynamicI64*>(ptr);
    return h ? static_cast<jlong>(h->index.memory_bytes()) : 0;
}

} // extern "C"
