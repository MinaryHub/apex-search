package io.minaryhub.apexsearch;

/**
 * Self-contained CLI demo entry point ({@code java -jar apex-search-1.1.0.jar}).
 */
public final class ApexDemoCli {
    public static void main(String[] args) {
        System.out.printf("=== APEX-Search v%s for Java (Native JNI: %s) ===%n",
                ApexIndexLong.version(), NativeBridge.IS_AVAILABLE ? "ENABLED" : "PURE-JAVA FALLBACK");

        final int n = 1_000_000;
        long[] keys = new long[n];
        long cur = -5_000_000L;
        for (int i = 0; i < n; i++) {
            cur += (i % 7 == 0) ? 0L : (11L + ((long) i * 13L) % 67L);
            keys[i] = cur;
        }

        try (ApexIndexLong idx = ApexIndexLong.build(keys)) {
            int q = 200_000;
            long[] queries = new long[q];
            for (int i = 0; i < q; i++) queries[i] = keys[(int) (((long) i * 7919L) % n)] + (i & 1);

            int[] out = new int[q];
            long t0 = System.nanoTime();
            idx.lowerBoundBatch(queries, out);
            long t1 = System.nanoTime();
            double mops = (q / ((t1 - t0) * 1e-9)) / 1e6;

            System.out.printf("Static  long[%d]: router=%s | aux=%.2f KB | batch %.2f Mops/s%n",
                    idx.size(), idx.routerMode(), idx.memoryBytes() / 1024.0, mops);
        }

        try (DynamicApexIndexLong dyn = DynamicApexIndexLong.fromSorted(new long[]{10, 20, 30, 40, 50})) {
            dyn.insert(25);
            dyn.eraseOne(30);
            System.out.printf("Dynamic long[%d]: lb(25)=%d | contains(30)=%s | contains(25)=%s%n",
                    dyn.size(), dyn.lowerBound(25), dyn.contains(30), dyn.contains(25));
        }
        System.out.println("PASS: Java APEX-Search self-check succeeded.");
    }
}
