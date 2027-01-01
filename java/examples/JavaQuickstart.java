import io.minaryhub.apexsearch.ApexIndexDouble;
import io.minaryhub.apexsearch.ApexIndexLong;
import io.minaryhub.apexsearch.DynamicApexIndexLong;

/**
 * Compile & run with the released JAR:
 *   javac -cp apex-search-1.1.0.jar JavaQuickstart.java
 *   java  -cp .:apex-search-1.1.0.jar JavaQuickstart
 */
public class JavaQuickstart {
    public static void main(String[] args) {
        long[] timestamps = new long[100_000];
        for (int i = 0; i < timestamps.length; i++) {
            timestamps[i] = 1_700_000_000L + (long) i * 10L;
        }

        try (ApexIndexLong idx = ApexIndexLong.build(timestamps)) {
            long target = timestamps[42_000];
            System.out.printf("[Java] native=%s router=%s lb=%d ub=%d contains=%s%n",
                    idx.isNativeAccelerated(), idx.routerMode(),
                    idx.lowerBound(target), idx.upperBound(target), idx.contains(target));
        }

        try (ApexIndexDouble fidx = ApexIndexDouble.build(new double[]{-10.5, -0.0, 1.25, 3.5, 9.0})) {
            System.out.printf("[Java double] lb(0.0)=%d contains(1.25)=%s%n",
                    fidx.lowerBound(0.0), fidx.contains(1.25));
        }

        try (DynamicApexIndexLong dyn = DynamicApexIndexLong.fromSorted(timestamps)) {
            dyn.insert(timestamps[42_000] + 5L);
            dyn.eraseOne(timestamps[42_000]);
            dyn.compact();
            System.out.printf("[Java dynamic] live=%d lb=%d%n",
                    dyn.size(), dyn.lowerBound(timestamps[42_000] + 5L));
        }
    }
}
