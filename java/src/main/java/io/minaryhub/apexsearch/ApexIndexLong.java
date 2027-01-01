package io.minaryhub.apexsearch;

import java.util.Objects;

/**
 * High-performance sorted {@code long[]} search index (100% exact parity with {@code lower_bound}).
 * Automatically uses the bundled C++20 AVX-512/AVX2 JNI engine on supported platforms and falls
 * back seamlessly to the 100% Pure Java 11+ PLA engine everywhere else.
 */
public final class ApexIndexLong implements AutoCloseable {
    private long nativeHandle;
    private final PureJavaPlaEngine.StaticIndex pureIndex;
    private final boolean nativeAccelerated;

    private ApexIndexLong(long nativeHandle, PureJavaPlaEngine.StaticIndex pureIndex) {
        this.nativeHandle = nativeHandle;
        this.pureIndex = pureIndex;
        this.nativeAccelerated = nativeHandle != 0L;
    }

    /** Builds an index over an ascending-sorted {@code long[]} array (auto-detects JNI acceleration). */
    public static ApexIndexLong build(long[] sortedData) {
        Objects.requireNonNull(sortedData, "sortedData");
        if (NativeBridge.IS_AVAILABLE) {
            long h = NativeBridge.i64New(sortedData);
            if (h != 0L) return new ApexIndexLong(h, null);
        }
        return buildPureJava(sortedData);
    }

    /** Forces the 100% Pure Java 11+ PLA engine (zero native code). */
    public static ApexIndexLong buildPureJava(long[] sortedData) {
        Objects.requireNonNull(sortedData, "sortedData");
        long[] u = new long[sortedData.length];
        for (int i = 0; i < sortedData.length; i++) u[i] = PureJavaPlaEngine.i64ToU64(sortedData[i]);
        return new ApexIndexLong(0L, new PureJavaPlaEngine.StaticIndex(u));
    }

    public static String version() {
        return NativeBridge.IS_AVAILABLE ? NativeBridge.version() : NativeBridge.VERSION;
    }

    public boolean isNativeAccelerated() { return nativeAccelerated; }

    public int size() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.i64Size(nativeHandle);
        }
        return pureIndex.n;
    }

    public long memoryBytes() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.i64MemoryBytes(nativeHandle);
        }
        return pureIndex.memoryBytes();
    }

    public String routerMode() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.i64RouterMode(nativeHandle);
        }
        return pureIndex.routerModeName();
    }

    /** Returns the first index {@code i} such that {@code data[i] >= key}, or {@code size()}. */
    public int lowerBound(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.i64LowerBound(nativeHandle, key);
        }
        return pureIndex.lowerBoundU64(PureJavaPlaEngine.i64ToU64(key));
    }

    /** Returns the first index {@code i} such that {@code data[i] > key}, or {@code size()}. */
    public int upperBound(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.i64UpperBound(nativeHandle, key);
        }
        return pureIndex.upperBoundU64(PureJavaPlaEngine.i64ToU64(key));
    }

    public boolean contains(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.i64Contains(nativeHandle, key);
        }
        return pureIndex.containsU64(PureJavaPlaEngine.i64ToU64(key));
    }

    public int[] lowerBoundBatch(long[] keys) {
        int[] out = new int[keys.length];
        lowerBoundBatch(keys, out);
        return out;
    }

    public void lowerBoundBatch(long[] keys, int[] out) {
        Objects.requireNonNull(keys, "keys");
        Objects.requireNonNull(out, "out");
        if (out.length < keys.length) {
            throw new IllegalArgumentException("out.length < keys.length");
        }
        if (nativeAccelerated) {
            ensureOpen();
            NativeBridge.i64LowerBoundBatch(nativeHandle, keys, out);
            return;
        }
        for (int i = 0; i < keys.length; i++) {
            out[i] = pureIndex.lowerBoundU64(PureJavaPlaEngine.i64ToU64(keys[i]));
        }
    }

    private void ensureOpen() {
        if (nativeAccelerated && nativeHandle == 0L) {
            throw new IllegalStateException("ApexIndexLong has already been closed");
        }
    }

    @Override
    public void close() {
        if (nativeHandle != 0L) {
            NativeBridge.i64Free(nativeHandle);
            nativeHandle = 0L;
        }
    }
}
