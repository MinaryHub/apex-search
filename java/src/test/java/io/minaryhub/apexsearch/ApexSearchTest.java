package io.minaryhub.apexsearch;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Random;

/** Exhaustive parity test verifying BOTH Native JNI mode AND Pure Java fallback mode. */
public final class ApexSearchTest {
    private static void check(boolean cond, String msg) {
        if (!cond) throw new AssertionError("FAIL: " + msg);
    }

    private static int refLb(long[] a, long k) {
        int lo = 0, hi = a.length;
        while (lo < hi) {
            int m = (lo + hi) >>> 1;
            if (a[m] < k) lo = m + 1; else hi = m;
        }
        return lo;
    }

    private static int refUb(long[] a, long k) {
        int lo = 0, hi = a.length;
        while (lo < hi) {
            int m = (lo + hi) >>> 1;
            if (a[m] <= k) lo = m + 1; else hi = m;
        }
        return lo;
    }

    private static int refLbD(double[] a, double k) {
        int lo = 0, hi = a.length;
        while (lo < hi) {
            int m = (lo + hi) >>> 1;
            if (a[m] < k) lo = m + 1; else hi = m;
        }
        return lo;
    }

    private static void verifyStaticLong(long[] data, boolean pure) {
        try (ApexIndexLong idx = pure ? ApexIndexLong.buildPureJava(data) : ApexIndexLong.build(data)) {
            if (!pure && NativeBridge.IS_AVAILABLE) {
                check(idx.isNativeAccelerated(), "Expected native JNI acceleration on Linux x86_64");
            }
            check(idx.size() == data.length, "size mismatch");
            Random rng = new Random(0xC0FFEE1234L);
            int qn = 4000;
            long[] qs = new long[qn];
            for (int i = 0; i < qn; i++) {
                long k = (i == 0) ? Long.MIN_VALUE
                        : (i == 1) ? Long.MAX_VALUE
                        : (i % 4 == 0 && data.length > 0) ? data[rng.nextInt(data.length)]
                        : (i % 4 == 1 && data.length > 0) ? data[rng.nextInt(data.length)] + 1
                        : (i % 4 == 2 && data.length > 0) ? data[rng.nextInt(data.length)] - 1
                        : rng.nextLong();
                qs[i] = k;
                int lb = idx.lowerBound(k);
                int ub = idx.upperBound(k);
                int rlb = refLb(data, k);
                int rub = refUb(data, k);
                check(lb == rlb, "lb mismatch pure=" + pure + " k=" + k + " got=" + lb + " ref=" + rlb);
                check(ub == rub, "ub mismatch pure=" + pure + " k=" + k + " got=" + ub + " ref=" + rub);
                check(idx.contains(k) == (rub > rlb), "contains mismatch");
            }
            int[] batch = idx.lowerBoundBatch(qs);
            for (int i = 0; i < qn; i++) {
                check(batch[i] == refLb(data, qs[i]), "batch mismatch at " + i);
            }
        }
    }

    private static void verifyStaticDouble(boolean pure) {
        double[] d = new double[50_000];
        for (int i = 0; i < d.length; i++) d[i] = -250.0 + (i / 3) * 0.03125;
        try (ApexIndexDouble idx = pure ? ApexIndexDouble.buildPureJava(d) : ApexIndexDouble.build(d)) {
            double[] qs = {-999.0, -250.0, -0.0, 0.0, 42.125, 42.13, 1000.0};
            int[] batch = idx.lowerBoundBatch(qs);
            for (int i = 0; i < qs.length; i++) {
                int ref = refLbD(d, qs[i]);
                check(idx.lowerBound(qs[i]) == ref && batch[i] == ref, "double lb mismatch");
            }
        }
    }

    private static void verifyDynamic(boolean pure) {
        long[] init = new long[1000];
        List<Long> oracle = new ArrayList<>(6000);
        for (int i = 0; i < init.length; i++) {
            init[i] = (i * 5L) - 2500L;
            oracle.add(init[i]);
        }
        try (DynamicApexIndexLong dyn = pure
                ? DynamicApexIndexLong.fromSortedPureJava(init)
                : DynamicApexIndexLong.fromSorted(init)) {
            Random rng = new Random(0xBEEF42L);
            for (int step = 0; step < 5000; step++) {
                int op = rng.nextInt(10);
                if (op < 5) {
                    long k = rng.nextInt(8000) - 4000L;
                    dyn.insert(k);
                    int p = Collections.binarySearch(oracle, k);
                    if (p < 0) p = -(p + 1);
                    oracle.add(p, k);
                } else if (op < 8) {
                    long k = oracle.isEmpty() ? 0L : (rng.nextBoolean() ? oracle.get(rng.nextInt(oracle.size())) : rng.nextInt(9000) - 4500L);
                    boolean got = dyn.eraseOne(k);
                    int p = Collections.binarySearch(oracle, k);
                    boolean ref = p >= 0;
                    if (ref) oracle.remove(p);
                    check(got == ref, "dyn erase mismatch pure=" + pure + " step=" + step);
                } else {
                    if (step % 700 == 0) dyn.compact();
                    long k = rng.nextInt(9000) - 4500L;
                    int lo = 0, hi = oracle.size();
                    while (lo < hi) { int m = (lo + hi) >>> 1; if (oracle.get(m) < k) lo = m + 1; else hi = m; }
                    int uLo = 0, uHi = oracle.size();
                    while (uLo < uHi) { int m = (uLo + uHi) >>> 1; if (oracle.get(m) <= k) uLo = m + 1; else uHi = m; }
                    check(dyn.lowerBound(k) == lo, "dyn lb mismatch pure=" + pure);
                    check(dyn.upperBound(k) == uLo, "dyn ub mismatch pure=" + pure);
                    check(dyn.count(k) == (uLo - lo), "dyn count mismatch");
                    check(dyn.contains(k) == (uLo > lo), "dyn contains mismatch");
                }
                check(dyn.size() == oracle.size(), "dyn size mismatch");
            }
            dyn.compact();
            check(dyn.size() == oracle.size(), "post-compact size mismatch");
        }
    }

    public static void main(String[] args) {
        System.out.println("Testing APEX-Search Java v" + ApexIndexLong.version()
                + " (Native JNI available: " + NativeBridge.IS_AVAILABLE + ")");

        // Skewed + negative + duplicate dataset (50k)
        long[] skewed = new long[50_000];
        Random rng = new Random(42L);
        for (int i = 0; i < skewed.length; i++) {
            double u = Math.max(1e-9, rng.nextDouble());
            skewed[i] = (i % 5 == 0 && i > 0) ? skewed[i - 1]
                    : ((long) (Math.pow(u, -0.9) * 100.0) - 10_000_000L);
        }
        Arrays.sort(skewed);

        for (boolean pure : new boolean[]{false, true}) {
            verifyStaticLong(new long[0], pure);
            verifyStaticLong(new long[]{-5, -5, 0, 10}, pure);
            verifyStaticLong(skewed, pure);
            verifyStaticDouble(pure);
            verifyDynamic(pure);
            System.out.println("  [PASS] Java mode=" + (pure ? "PURE_JAVA" : "AUTO_JNI") + " 100% parity verified");
        }
        System.out.println("ALL JAVA TESTS PASSED!");
    }
}
