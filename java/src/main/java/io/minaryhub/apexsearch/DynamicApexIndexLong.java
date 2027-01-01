package io.minaryhub.apexsearch;

import java.util.Objects;

/**
 * 3-Tier Algebraic Rank-Decomposed Dynamic LSM Sorted Multiset Index for {@code long}.
 * Supports real-time {@code insert}, {@code eraseOne}, exact dynamic {@code lowerBound}/{@code upperBound},
 * batch lookup, and {@code compact()}.
 */
public final class DynamicApexIndexLong implements AutoCloseable {
    private long nativeHandle;
    private final PureJavaPlaEngine.DynamicLong pureDynamic;
    private final boolean nativeAccelerated;

    private DynamicApexIndexLong(long nativeHandle, PureJavaPlaEngine.DynamicLong pureDynamic) {
        this.nativeHandle = nativeHandle;
        this.pureDynamic = pureDynamic;
        this.nativeAccelerated = nativeHandle != 0L;
    }

    public DynamicApexIndexLong() {
        if (NativeBridge.IS_AVAILABLE) {
            long h = NativeBridge.dynI64New();
            if (h != 0L) {
                this.nativeHandle = h;
                this.pureDynamic = null;
                this.nativeAccelerated = true;
                return;
            }
        }
        this.nativeHandle = 0L;
        this.pureDynamic = new PureJavaPlaEngine.DynamicLong(null);
        this.nativeAccelerated = false;
    }

    public static DynamicApexIndexLong fromSorted(long[] sortedData) {
        Objects.requireNonNull(sortedData, "sortedData");
        if (NativeBridge.IS_AVAILABLE) {
            long h = NativeBridge.dynI64FromSorted(sortedData);
            if (h != 0L) return new DynamicApexIndexLong(h, null);
        }
        return fromSortedPureJava(sortedData);
    }

    public static DynamicApexIndexLong fromSortedPureJava(long[] sortedData) {
        return new DynamicApexIndexLong(0L, new PureJavaPlaEngine.DynamicLong(sortedData));
    }

    public boolean isNativeAccelerated() { return nativeAccelerated; }

    public void insert(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            NativeBridge.dynI64Insert(nativeHandle, key);
            return;
        }
        pureDynamic.insert(key);
    }

    public boolean eraseOne(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64EraseOne(nativeHandle, key);
        }
        return pureDynamic.eraseOne(key);
    }

    public void compact() {
        if (nativeAccelerated) {
            ensureOpen();
            NativeBridge.dynI64Compact(nativeHandle);
            return;
        }
        pureDynamic.compact();
    }

    public int lowerBound(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64LowerBound(nativeHandle, key);
        }
        return pureDynamic.lowerBound(key);
    }

    public int upperBound(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64UpperBound(nativeHandle, key);
        }
        return pureDynamic.upperBound(key);
    }

    public int count(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64Count(nativeHandle, key);
        }
        return pureDynamic.count(key);
    }

    public boolean contains(long key) {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64Contains(nativeHandle, key);
        }
        return pureDynamic.contains(key);
    }

    public int[] lowerBoundBatch(long[] keys) {
        int[] out = new int[keys.length];
        if (nativeAccelerated) {
            ensureOpen();
            NativeBridge.dynI64LowerBoundBatch(nativeHandle, keys, out);
        } else {
            for (int i = 0; i < keys.length; i++) out[i] = pureDynamic.lowerBound(keys[i]);
        }
        return out;
    }

    public int size() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64Size(nativeHandle);
        }
        return pureDynamic.size();
    }

    public long memoryBytes() {
        if (nativeAccelerated) {
            ensureOpen();
            return NativeBridge.dynI64MemoryBytes(nativeHandle);
        }
        return pureDynamic.memoryBytes();
    }

    private void ensureOpen() {
        if (nativeAccelerated && nativeHandle == 0L) {
            throw new IllegalStateException("DynamicApexIndexLong has already been closed");
        }
    }

    @Override
    public void close() {
        if (nativeHandle != 0L) {
            NativeBridge.dynI64Free(nativeHandle);
            nativeHandle = 0L;
        }
    }
}
