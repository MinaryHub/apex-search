package io.minaryhub.apexsearch;

import java.util.Objects;

/**
 * High-performance sorted {@code double[]} (IEEE-754 non-NaN) search index.
 */
public final class ApexIndexDouble implements AutoCloseable {
    private long nativeHandle;
    private final PureJavaPlaEngine.StaticIndex pureIndex;
    private final boolean nativeAccelerated;

    private ApexIndexDouble(long nativeHandle, PureJavaPlaEngine.StaticIndex pureIndex) {
        this.nativeHandle = nativeHandle;
        this.pureIndex = pureIndex;
        this.nativeAccelerated = nativeHandle != 0L;
    }

    public static ApexIndexDouble build(double[] sortedData) {
        Objects.requireNonNull(sortedData, "sortedData");
        if (NativeBridge.IS_AVAILABLE) {
            long h = NativeBridge.f64New(sortedData);
            if (h != 0L) return new ApexIndexDouble(h, null);
        }
        return buildPureJava(sortedData);
    }

    public static ApexIndexDouble buildPureJava(double[] sortedData) {
        Objects.requireNonNull(sortedData, "sortedData");
        long[] u = new long[sortedData.length];
        for (int i = 0; i < sortedData.length; i++) u[i] = PureJavaPlaEngine.f64ToU64(sortedData[i]);
        return new ApexIndexDouble(0L, new PureJavaPlaEngine.StaticIndex(u));
    }

    public boolean isNativeAccelerated() { return nativeAccelerated; }

    public int size() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.f64Size(nativeHandle);
        }
        return pureIndex.n;
    }

    public long memoryBytes() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.f64MemoryBytes(nativeHandle);
        }
        return pureIndex.memoryBytes();
    }

    public String routerMode() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.f64RouterMode(nativeHandle);
        }
        return pureIndex.routerModeName();
    }

    public int lowerBound(double key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.f64LowerBound(nativeHandle, key);
        }
        return pureIndex.lowerBoundU64(PureJavaPlaEngine.f64ToU64(key));
    }

    public int upperBound(double key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.f64UpperBound(nativeHandle, key);
        }
        return pureIndex.upperBoundU64(PureJavaPlaEngine.f64ToU64(key));
    }

    public boolean contains(double key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.f64Contains(nativeHandle, key);
        }
        return pureIndex.containsU64(PureJavaPlaEngine.f64ToU64(key));
    }

    public int[] lowerBoundBatch(double[] keys) {
        int[] out = new int[keys.length];
        lowerBoundBatch(keys, out);
        return out;
    }

    public void lowerBoundBatch(double[] keys, int[] out) {
        Objects.requireNonNull(keys, "keys");
        Objects.requireNonNull(out, "out");
        if (out.length < keys.length) throw new IllegalArgumentException("out.length < keys.length");
        if (nativeAccelerated) {
            ensureOpen();
            NativeBridge.f64LowerBoundBatch(nativeHandle, keys, out);
            return;
        }
        for (int i = 0; i < keys.length; i++) {
            out[i] = pureIndex.lowerBoundU64(PureJavaPlaEngine.f64ToU64(keys[i]));
        }
    }

    private void ensureOpen() {
        if (nativeAccelerated && nativeHandle == 0L) {
            throw new IllegalStateException("ApexIndexDouble has already been closed");
        }
    }

    @Override
    public void close() {
        if (nativeHandle != 0L) {
            NativeBridge.f64Free(nativeHandle);
            nativeHandle = 0L;
        }
    }
}
