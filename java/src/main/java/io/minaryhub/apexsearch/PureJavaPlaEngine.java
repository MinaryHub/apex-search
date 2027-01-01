package io.minaryhub.apexsearch;

import java.math.BigInteger;
import java.util.Arrays;

/**
 * 100% Pure Java 11+ implementation of APEX-Search (order-preserving 64-bit bijection,
 * Atomic-Step PLA with Q63 integer slope prediction, FLAT_AFFINE/FLAT_LOG polymorphic router,
 * bounded 32-element window scan, and 3-tier dynamic algebraic rank multiset).
 */
final class PureJavaPlaEngine {
    static final int WINDOW = 32;
    private static final int EPS = (WINDOW / 2) - 2; // 14

    private PureJavaPlaEngine() {}

    static long i64ToU64(long k) {
        return k ^ Long.MIN_VALUE;
    }

    static long f64ToU64(double k) {
        long bits = Double.doubleToRawLongBits(k);
        if (bits == Long.MIN_VALUE) bits = 0L; // normalize -0.0 to +0.0
        long signMask = -(bits >>> 63);
        long flip = signMask | Long.MIN_VALUE;
        return bits ^ flip;
    }

    static long mulHighUnsigned(long a, long b) {
        long hi = Math.multiplyHigh(a, b);
        if (a < 0) hi += b;
        if (b < 0) hi += a;
        return hi;
    }

    static long computePredDy(long x, long x0, long slopeQ63) {
        long dx = x - x0;
        long hi = mulHighUnsigned(dx, slopeQ63);
        long lo = dx * slopeQ63;
        return (hi << 1) | (lo >>> 63);
    }

    private static final class ConeState {
        long loN = 0, loD = 1;
        long hiN = 2, hiD = 1;
    }

    private static BigInteger mulU64(long signedNum, long unsignedDen) {
        BigInteger d = unsignedDen >= 0
                ? BigInteger.valueOf(unsignedDen)
                : BigInteger.valueOf(unsignedDen & Long.MAX_VALUE).setBit(63);
        return BigInteger.valueOf(signedNum).multiply(d);
    }

    private static boolean tryIntersect(long x, long y, long x0, long y0, ConeState st) {
        long dx = x - x0;
        if (dx == 0) {
            long diff = y - y0;
            return diff >= -EPS && diff <= EPS;
        }
        long dy = y - y0;
        long cLoN = dy - EPS;
        long cHiN = dy + EPS;
        if (cHiN < 0) return false;

        long nLoN = st.loN, nLoD = st.loD;
        if (cLoN > 0) {
            if (mulU64(cLoN, st.loD).compareTo(mulU64(st.loN, dx)) > 0) {
                nLoN = cLoN;
                nLoD = dx;
            }
        }
        long nHiN = st.hiN, nHiD = st.hiD;
        if (mulU64(cHiN, st.hiD).compareTo(mulU64(st.hiN, dx)) < 0) {
            nHiN = cHiN;
            nHiD = dx;
        }
        if (mulU64(nLoN, nHiD).compareTo(mulU64(nHiN, nLoD)) > 0) {
            return false;
        }
        st.loN = nLoN; st.loD = nLoD;
        st.hiN = nHiN; st.hiD = nHiD;
        return true;
    }

    private static final class SegBuilder {
        long[] keys = new long[256];
        long[] slopes = new long[256];
        int[] bases = new int[256];
        int size = 0;

        void add(long x0, long slopeQ63, int base) {
            if (size == keys.length) {
                int cap = keys.length * 2;
                keys = Arrays.copyOf(keys, cap);
                slopes = Arrays.copyOf(slopes, cap);
                bases = Arrays.copyOf(bases, cap);
            }
            keys[size] = x0;
            slopes[size] = slopeQ63;
            bases[size] = base;
            size++;
        }
    }

    private static void emitVerified(
            long[] runKeys, int[] runPos, int rStart, int rEnd, long x0,
            long loN, long loD, long hiN, long hiD, SegBuilder out) {
        long slopeQ63 = 0L;
        if (rStart < rEnd) {
            BigInteger qLo = loN <= 0 ? BigInteger.ZERO : BigInteger.valueOf(loN).shiftLeft(63).divide(toUnsignedBig(loD));
            BigInteger qHi = hiN <= 0 ? BigInteger.ZERO : BigInteger.valueOf(hiN).shiftLeft(63).divide(toUnsignedBig(hiD));
            BigInteger maxU64 = BigInteger.ONE.shiftLeft(64).subtract(BigInteger.ONE);
            if (qLo.compareTo(maxU64) > 0) qLo = maxU64;
            if (qHi.compareTo(maxU64) > 0) qHi = maxU64;
            if (qLo.compareTo(qHi) > 0) qLo = qHi;
            slopeQ63 = qLo.add(qHi).shiftRight(1).longValue();
        }

        long minErr = Long.MAX_VALUE;
        long maxErr = Long.MIN_VALUE;
        for (int j = rStart; j <= rEnd; j++) {
            int p = runPos[j];
            long xr = runKeys[j];
            long xl = (j == rStart) ? x0 : (runKeys[j - 1] + 1L);
            long e1 = p - computePredDy(xl, x0, slopeQ63);
            if (e1 < minErr) minErr = e1;
            if (e1 > maxErr) maxErr = e1;
            if (xr != xl) {
                long e2 = p - computePredDy(xr, x0, slopeQ63);
                if (e2 < minErr) minErr = e2;
                if (e2 > maxErr) maxErr = e2;
            }
        }
        if (maxErr - minErr <= WINDOW) {
            out.add(x0, slopeQ63, (int) minErr);
            return;
        }
        int mid = rStart + (rEnd - rStart) / 2;
        rebuildSlice(runKeys, runPos, rStart, mid, x0, out);
        rebuildSlice(runKeys, runPos, mid + 1, rEnd, runKeys[mid] + 1L, out);
    }

    private static void rebuildSlice(
            long[] runKeys, int[] runPos, int begin, int end, long firstX0, SegBuilder out) {
        int rStart = begin;
        long curX0 = firstX0;
        while (rStart <= end) {
            long y0 = runPos[rStart];
            ConeState st = new ConeState();
            if (Long.compareUnsigned(runKeys[rStart], curX0) > 0) {
                tryIntersect(runKeys[rStart], y0, curX0, y0, st);
            }
            int rEnd = rStart;
            for (int j = rStart + 1; j <= end; j++) {
                ConeState trial = new ConeState();
                trial.loN = st.loN; trial.loD = st.loD;
                trial.hiN = st.hiN; trial.hiD = st.hiD;
                long xl = runKeys[j - 1] + 1L;
                long xr = runKeys[j];
                long yj = runPos[j];
                boolean ok = tryIntersect(xl, yj, curX0, y0, trial);
                if (ok && xr != xl) ok = tryIntersect(xr, yj, curX0, y0, trial);
                if (!ok) break;
                st = trial;
                rEnd = j;
            }
            emitVerified(runKeys, runPos, rStart, rEnd, curX0, st.loN, st.loD, st.hiN, st.hiD, out);
            curX0 = runKeys[rEnd] + 1L;
            rStart = rEnd + 1;
        }
    }

    private static BigInteger toUnsignedBig(long v) {
        return v >= 0 ? BigInteger.valueOf(v) : BigInteger.valueOf(v & Long.MAX_VALUE).setBit(63);
    }

    static final class StaticIndex {
        final long[] ukeys;
        final int n;
        final int maxLeafStart;
        final long minKey;
        final long maxKey;
        final long[] segKeys;
        final long[] segSlopes;
        final int[] segBases;
        final int numSegs;
        final int routerMode; // 0 = DIRECT, 1 = FLAT_AFFINE, 2 = FLAT_LOG
        final long affineLo;
        final long affineSpan;
        final long affineMul;
        final int logMBits;
        final int[] router;

        StaticIndex(long[] unsignedKeys) {
            this.ukeys = unsignedKeys;
            this.n = unsignedKeys.length;
            if (n == 0) {
                this.maxLeafStart = 0; this.minKey = 0; this.maxKey = 0;
                this.segKeys = new long[0]; this.segSlopes = new long[0]; this.segBases = new int[0];
                this.numSegs = 0; this.routerMode = 0;
                this.affineLo = 0; this.affineSpan = 1; this.affineMul = 0; this.logMBits = 7;
                this.router = new int[0];
                return;
            }
            this.minKey = unsignedKeys[0];
            this.maxKey = unsignedKeys[n - 1];
            if (n <= 64) {
                this.maxLeafStart = 0;
                this.segKeys = new long[0]; this.segSlopes = new long[0]; this.segBases = new int[0];
                this.numSegs = 0; this.routerMode = 0;
                this.affineLo = 0; this.affineSpan = 1; this.affineMul = 0; this.logMBits = 7;
                this.router = new int[0];
                return;
            }
            this.maxLeafStart = n - WINDOW;

            SegBuilder sb = new SegBuilder();
            long[] runKeys = new long[4096];
            int[] runPos = new int[4096];
            int rLen = 1;
            long prevV = unsignedKeys[0];
            int prevPos = 0;
            runKeys[0] = prevV;
            runPos[0] = 0;
            long x0 = prevV;
            long y0 = 0;
            ConeState st = new ConeState();

            for (int i = 1; i < n; i++) {
                long curV = unsignedKeys[i];
                if (curV == prevV) continue;
                ConeState trial = new ConeState();
                trial.loN = st.loN; trial.loD = st.loD;
                trial.hiN = st.hiN; trial.hiD = st.hiD;
                long xl = prevV + 1L;
                boolean ok = true;
                if (i > prevPos + 1 && curV != xl) {
                    ok = tryIntersect(xl, i, x0, y0, trial);
                }
                if (ok) {
                    ok = tryIntersect(curV, i, x0, y0, trial);
                }
                if (ok) {
                    st = trial;
                    if (rLen == runKeys.length) {
                        runKeys = Arrays.copyOf(runKeys, rLen * 2);
                        runPos = Arrays.copyOf(runPos, rLen * 2);
                    }
                    runKeys[rLen] = curV;
                    runPos[rLen] = i;
                    rLen++;
                } else {
                    emitVerified(runKeys, runPos, 0, rLen - 1, x0, st.loN, st.loD, st.hiN, st.hiD, sb);
                    runKeys[0] = curV;
                    runPos[0] = i;
                    rLen = 1;
                    x0 = xl;
                    y0 = i;
                    st = new ConeState();
                    if (curV != x0) {
                        tryIntersect(curV, y0, x0, y0, st);
                    }
                }
                prevV = curV;
                prevPos = i;
            }
            emitVerified(runKeys, runPos, 0, rLen - 1, x0, st.loN, st.loD, st.hiN, st.hiD, sb);

            this.numSegs = sb.size;
            this.segKeys = Arrays.copyOf(sb.keys, numSegs);
            this.segSlopes = Arrays.copyOf(sb.slopes, numSegs);
            this.segBases = Arrays.copyOf(sb.bases, numSegs);

            if (numSegs <= 32) {
                this.routerMode = 0;
                this.affineLo = 0; this.affineSpan = 1; this.affineMul = 0; this.logMBits = 7;
                this.router = new int[0];
                return;
            }

            // Build FLAT_AFFINE and FLAT_LOG and pick lowest max/avg bucket cost
            int affB = Integer.highestOneBit(Math.max(256, Math.min(131072, numSegs * 4)));
            if (affB < numSegs * 4 && affB < 131072) affB <<= 1;
            long lo = segKeys[0];
            long hi = segKeys[numSegs - 1];
            long span = Long.compareUnsigned(hi, lo) > 0 ? (hi - lo) : 1L;
            BigInteger rawMul = BigInteger.valueOf(affB - 1L).shiftLeft(64).divide(toUnsignedBig(span));
            BigInteger maxU64 = BigInteger.ONE.shiftLeft(64).subtract(BigInteger.ONE);
            long mul = rawMul.compareTo(maxU64) > 0 ? -1L : rawMul.longValue();

            int[] affTbl = new int[affB + 1];
            int si = 0;
            for (int b = 0; b < affB; b++) {
                while (si < numSegs && mapAffine(segKeys[si], lo, span, mul) < b) si++;
                affTbl[b] = (si == 0) ? 0 : (si - 1);
            }
            affTbl[affB] = numSegs - 1;
            double affCost = evalTable(affTbl, affB);

            int mb = (numSegs <= 2048) ? 7 : ((numSegs <= 12288) ? 9 : 11);
            int logB = (65 - mb) << mb;
            int[] logTbl = new int[logB + 1];
            si = 0;
            for (int b = 0; b < logB; b++) {
                while (si < numSegs && mapLog(segKeys[si], lo, mb) < b) si++;
                logTbl[b] = (si == 0) ? 0 : (si - 1);
            }
            logTbl[logB] = numSegs - 1;
            double logCost = evalTable(logTbl, logB) + 0.15;

            if (affCost <= logCost) {
                this.routerMode = 1;
                this.affineLo = lo; this.affineSpan = span; this.affineMul = mul;
                this.logMBits = mb;
                this.router = affTbl;
            } else {
                this.routerMode = 2;
                this.affineLo = lo; this.affineSpan = span; this.affineMul = mul;
                this.logMBits = mb;
                this.router = logTbl;
            }
        }

        private double evalTable(int[] tbl, int B) {
            long sumSq = 0;
            for (int b = 0; b < B; b++) {
                long c = tbl[b + 1] - tbl[b];
                sumSq += c * c;
            }
            return (double) sumSq / Math.max(1, numSegs);
        }

        private static int mapAffine(long ck, long lo, long span, long mul) {
            long u = Long.compareUnsigned(ck, lo) <= 0 ? 0L : (ck - lo);
            if (Long.compareUnsigned(u, span) > 0) u = span;
            return (int) mulHighUnsigned(u, mul);
        }

        private static int mapLog(long ck, long minK, int mBits) {
            long u = ck - minK;
            int lz = Long.numberOfLeadingZeros(u);
            int s = (63 - mBits) - lz;
            if (s < 0) s = 0;
            return (s << mBits) + (int) (u >>> s);
        }

        String routerModeName() {
            if (routerMode == 1) return "PURE_JAVA_FLAT_AFFINE";
            if (routerMode == 2) return "PURE_JAVA_FLAT_LOG";
            return "PURE_JAVA_DIRECT";
        }

        long memoryBytes() {
            return 128L + (long) numSegs * 20L + (long) router.length * 4L;
        }

        int lowerBoundU64(long u) {
            if (n == 0) return 0;
            if (Long.compareUnsigned(u, maxKey) > 0) return n;
            if (n <= 64) {
                int c = 0;
                for (int i = 0; i < n; i++) {
                    if (Long.compareUnsigned(ukeys[i], u) < 0) c++;
                }
                return c;
            }
            long ck = Long.compareUnsigned(u, minKey) < 0 ? minKey : u;
            int L = predictLeaf(ck);
            int c = 0;
            for (int i = 0; i < WINDOW; i++) {
                if (Long.compareUnsigned(ukeys[L + i], u) < 0) c++;
            }
            return L + c;
        }

        int upperBoundU64(long u) {
            if (n == 0 || Long.compareUnsigned(u, maxKey) >= 0) return n;
            return lowerBoundU64(u + 1L);
        }

        boolean containsU64(long u) {
            int p = lowerBoundU64(u);
            return p < n && ukeys[p] == u;
        }

        private int predictLeaf(long ck) {
            int sLo, sHi;
            if (routerMode == 1) {
                int b = mapAffine(ck, affineLo, affineSpan, affineMul);
                sLo = router[b];
                sHi = router[b + 1];
            } else if (routerMode == 2) {
                int b = mapLog(ck, minKey, logMBits);
                sLo = router[b];
                sHi = router[b + 1];
            } else {
                sLo = 0;
                sHi = numSegs - 1;
            }
            int s = sLo;
            if (sHi > sLo) {
                int lo = sLo, hi = sHi;
                while (lo < hi) {
                    int mid = (lo + hi + 1) >>> 1;
                    if (Long.compareUnsigned(segKeys[mid], ck) <= 0) lo = mid;
                    else hi = mid - 1;
                }
                s = lo;
            }
            long dy = computePredDy(ck, segKeys[s], segSlopes[s]);
            long raw = (long) segBases[s] + dy;
            if (raw < 0) return 0;
            if (raw > maxLeafStart) return maxLeafStart;
            return (int) raw;
        }
    }

    static final class DynamicLong {
        private static final int L0_CAP = 2048;
        private long[] l2Keys;
        private StaticIndex l2Idx;
        private long[] addBuf = new long[L0_CAP];
        private int addLen = 0;
        private long[] delBuf = new long[L0_CAP];
        private int delLen = 0;
        private int liveSize = 0;

        DynamicLong(long[] sortedData) {
            if (sortedData == null || sortedData.length == 0) {
                l2Keys = new long[0];
                l2Idx = new StaticIndex(new long[0]);
                liveSize = 0;
            } else {
                l2Keys = Arrays.copyOf(sortedData, sortedData.length);
                long[] u = new long[sortedData.length];
                for (int i = 0; i < sortedData.length; i++) u[i] = i64ToU64(sortedData[i]);
                l2Idx = new StaticIndex(u);
                liveSize = sortedData.length;
            }
        }

        private static int lbSorted(long[] a, int len, long k) {
            int lo = 0, hi = len;
            while (lo < hi) {
                int m = (lo + hi) >>> 1;
                if (a[m] < k) lo = m + 1; else hi = m;
            }
            return lo;
        }

        private static int ubSorted(long[] a, int len, long k) {
            int lo = 0, hi = len;
            while (lo < hi) {
                int m = (lo + hi) >>> 1;
                if (a[m] <= k) lo = m + 1; else hi = m;
            }
            return lo;
        }

        private static void insertBuf(long[] a, int len, long k) {
            int p = ubSorted(a, len, k);
            if (p < len) System.arraycopy(a, p, a, p + 1, len - p);
            a[p] = k;
        }

        private static boolean eraseBuf(long[] a, int len, long k) {
            int p = lbSorted(a, len, k);
            if (p >= len || a[p] != k) return false;
            if (p + 1 < len) System.arraycopy(a, p + 1, a, p, len - p - 1);
            return true;
        }

        void insert(long key) {
            if (delLen > 0 && eraseBuf(delBuf, delLen, key)) {
                delLen--;
                liveSize++;
                return;
            }
            if (addLen >= addBuf.length) compact();
            insertBuf(addBuf, addLen, key);
            addLen++;
            liveSize++;
            if (addLen >= L0_CAP) compact();
        }

        boolean eraseOne(long key) {
            if (liveSize == 0) return false;
            if (addLen > 0 && eraseBuf(addBuf, addLen, key)) {
                addLen--;
                liveSize--;
                return true;
            }
            long u = i64ToU64(key);
            int avail = l2Idx.upperBoundU64(u) - l2Idx.lowerBoundU64(u);
            if (avail == 0) return false;
            int delCnt = ubSorted(delBuf, delLen, key) - lbSorted(delBuf, delLen, key);
            if (delCnt >= avail) return false;
            if (delLen >= delBuf.length) compact();
            insertBuf(delBuf, delLen, key);
            delLen++;
            liveSize--;
            if (delLen >= L0_CAP) compact();
            return true;
        }

        int lowerBound(long key) {
            long u = i64ToU64(key);
            return l2Idx.lowerBoundU64(u) + lbSorted(addBuf, addLen, key) - lbSorted(delBuf, delLen, key);
        }

        int upperBound(long key) {
            long u = i64ToU64(key);
            return l2Idx.upperBoundU64(u) + ubSorted(addBuf, addLen, key) - ubSorted(delBuf, delLen, key);
        }

        int count(long key) {
            return upperBound(key) - lowerBound(key);
        }

        boolean contains(long key) {
            return count(key) > 0;
        }

        void compact() {
            if (addLen == 0 && delLen == 0) return;
            long[] next = new long[liveSize];
            int i2 = 0, ia = 0, id = 0, out = 0;
            while (i2 < l2Keys.length || ia < addLen) {
                long v;
                if (ia >= addLen || (i2 < l2Keys.length && l2Keys[i2] <= addBuf[ia])) {
                    v = l2Keys[i2++];
                } else {
                    v = addBuf[ia++];
                }
                if (id < delLen && delBuf[id] == v) {
                    id++;
                } else {
                    next[out++] = v;
                }
            }
            l2Keys = next;
            long[] u = new long[next.length];
            for (int i = 0; i < next.length; i++) u[i] = i64ToU64(next[i]);
            l2Idx = new StaticIndex(u);
            addLen = 0;
            delLen = 0;
        }

        int size() { return liveSize; }

        long memoryBytes() {
            return l2Idx.memoryBytes() + (long) l2Keys.length * 8L + (long) (addBuf.length + delBuf.length) * 8L;
        }
    }
}
