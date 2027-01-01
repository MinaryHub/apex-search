using System.Numerics;
using System.Runtime.CompilerServices;

namespace MinaryHub.ApexSearch;

/// <summary>
/// 100% Pure Managed .NET 8 implementation of APEX-Search (UInt128/Int128 Exact Atomic-Step PLA,
/// Q63 Math.BigMul slope prediction, FLAT_AFFINE / FLAT_LOG polymorphic router, and 3-tier dynamic index).
/// Works with zero native binaries on Windows, macOS, Linux, ARM64, and Unity.
/// </summary>
internal static class ManagedPlaEngine
{
    public const int Window = 32;
    private const int Eps = (Window / 2) - 2; // 14

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static ulong I64ToU64(long k) => unchecked((ulong)k ^ (1UL << 63));

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static ulong F64ToU64(double k)
    {
        ulong bits = BitConverter.DoubleToUInt64Bits(k);
        if (bits == (1UL << 63)) bits = 0UL; // normalize -0.0 to +0.0
        ulong signMask = unchecked((ulong)-(long)(bits >> 63));
        return bits ^ (signMask | (1UL << 63));
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static ulong ComputePredDy(ulong x, ulong x0, ulong slopeQ63)
    {
        ulong dx = x - x0;
        ulong hi = Math.BigMul(dx, slopeQ63, out ulong lo);
        return (hi << 1) | (lo >> 63);
    }

    private struct Cone
    {
        public long LoN, HiN;
        public ulong LoD, HiD;
        public static Cone Init() => new() { LoN = 0, LoD = 1, HiN = 2, HiD = 1 };
    }

    private static bool TryIntersect(ulong x, long y, ulong x0, long y0, ref Cone c)
    {
        ulong dx = x - x0;
        if (dx == 0)
        {
            long diff = y - y0;
            return diff >= -Eps && diff <= Eps;
        }
        long dy = y - y0;
        long cLoN = dy - Eps;
        long cHiN = dy + Eps;
        if (cHiN < 0) return false;

        long nLoN = c.LoN;
        ulong nLoD = c.LoD;
        if (cLoN > 0)
        {
            Int128 lhs = (Int128)cLoN * (Int128)(UInt128)c.LoD;
            Int128 rhs = (Int128)c.LoN * (Int128)(UInt128)dx;
            if (lhs > rhs) { nLoN = cLoN; nLoD = dx; }
        }

        long nHiN = c.HiN;
        ulong nHiD = c.HiD;
        {
            Int128 lhs = (Int128)cHiN * (Int128)(UInt128)c.HiD;
            Int128 rhs = (Int128)c.HiN * (Int128)(UInt128)dx;
            if (lhs < rhs) { nHiN = cHiN; nHiD = dx; }
        }

        if ((Int128)nLoN * (Int128)(UInt128)nHiD > (Int128)nHiN * (Int128)(UInt128)nLoD)
            return false;

        c.LoN = nLoN; c.LoD = nLoD;
        c.HiN = nHiN; c.HiD = nHiD;
        return true;
    }

    private struct Seg
    {
        public ulong Key;
        public ulong SlopeQ63;
        public int Base;
    }

    private static void EmitVerified(
        List<(ulong Key, int Pos)> runs, int rStart, int rEnd, ulong x0, Cone cone, List<Seg> outSegs)
    {
        ulong slopeQ63 = 0;
        if (rStart < rEnd)
        {
            UInt128 qLo = cone.LoN <= 0 ? UInt128.Zero : (((UInt128)(ulong)cone.LoN << 63) / (UInt128)cone.LoD);
            UInt128 qHi = cone.HiN <= 0 ? UInt128.Zero : (((UInt128)(ulong)cone.HiN << 63) / (UInt128)cone.HiD);
            UInt128 maxU = ulong.MaxValue;
            if (qLo > maxU) qLo = maxU;
            if (qHi > maxU) qHi = maxU;
            if (qLo > qHi) qLo = qHi;
            slopeQ63 = (ulong)((qLo + qHi) >> 1);
        }

        long minErr = long.MaxValue;
        long maxErr = long.MinValue;
        for (int j = rStart; j <= rEnd; j++)
        {
            int p = runs[j].Pos;
            ulong xr = runs[j].Key;
            ulong xl = j == rStart ? x0 : runs[j - 1].Key + 1UL;
            long e1 = p - (long)ComputePredDy(xl, x0, slopeQ63);
            if (e1 < minErr) minErr = e1;
            if (e1 > maxErr) maxErr = e1;
            if (xr != xl)
            {
                long e2 = p - (long)ComputePredDy(xr, x0, slopeQ63);
                if (e2 < minErr) minErr = e2;
                if (e2 > maxErr) maxErr = e2;
            }
        }
        if (maxErr - minErr <= Window)
        {
            outSegs.Add(new Seg { Key = x0, SlopeQ63 = slopeQ63, Base = (int)minErr });
            return;
        }
        int mid = rStart + (rEnd - rStart) / 2;
        RebuildSlice(runs, rStart, mid, x0, outSegs);
        RebuildSlice(runs, mid + 1, rEnd, runs[mid].Key + 1UL, outSegs);
    }

    private static void RebuildSlice(List<(ulong Key, int Pos)> runs, int begin, int end, ulong firstX0, List<Seg> outSegs)
    {
        int rStart = begin;
        ulong curX0 = firstX0;
        while (rStart <= end)
        {
            long y0 = runs[rStart].Pos;
            Cone cone = Cone.Init();
            if (runs[rStart].Key > curX0) TryIntersect(runs[rStart].Key, y0, curX0, y0, ref cone);
            int rEnd = rStart;
            for (int j = rStart + 1; j <= end; j++)
            {
                Cone trial = cone;
                ulong xl = runs[j - 1].Key + 1UL;
                ulong xr = runs[j].Key;
                long yj = runs[j].Pos;
                bool ok = TryIntersect(xl, yj, curX0, y0, ref trial);
                if (ok && xr != xl) ok = TryIntersect(xr, yj, curX0, y0, ref trial);
                if (!ok) break;
                cone = trial;
                rEnd = j;
            }
            EmitVerified(runs, rStart, rEnd, curX0, cone, outSegs);
            curX0 = runs[rEnd].Key + 1UL;
            rStart = rEnd + 1;
        }
    }

    public sealed class StaticU64Index
    {
        private readonly ulong[] _keys;
        private readonly int _n;
        private readonly int _maxLeafStart;
        private readonly ulong _minKey, _maxKey;
        private readonly Seg[] _segs;
        private readonly int _routerMode; // 0 = DIRECT, 1 = FLAT_AFFINE, 2 = FLAT_LOG
        private readonly ulong _affineLo, _affineSpan, _affineMul;
        private readonly int _logMBits;
        private readonly int[] _router;

        public StaticU64Index(ulong[] unsignedKeys)
        {
            _keys = unsignedKeys;
            _n = unsignedKeys.Length;
            if (_n == 0)
            {
                _segs = Array.Empty<Seg>();
                _router = Array.Empty<int>();
                return;
            }
            _minKey = unsignedKeys[0];
            _maxKey = unsignedKeys[_n - 1];
            if (_n <= 64)
            {
                _segs = Array.Empty<Seg>();
                _router = Array.Empty<int>();
                return;
            }
            _maxLeafStart = _n - Window;

            var outSegs = new List<Seg>(256);
            var runs = new List<(ulong Key, int Pos)>(1024);
            ulong prevV = unsignedKeys[0];
            int prevPos = 0;
            runs.Add((prevV, 0));
            ulong x0 = prevV;
            long y0 = 0;
            Cone cone = Cone.Init();

            for (int i = 1; i < _n; i++)
            {
                ulong curV = unsignedKeys[i];
                if (curV == prevV) continue;
                Cone trial = cone;
                ulong xl = prevV + 1UL;
                bool ok = true;
                if (i > prevPos + 1 && curV != xl) ok = TryIntersect(xl, i, x0, y0, ref trial);
                if (ok) ok = TryIntersect(curV, i, x0, y0, ref trial);

                if (ok)
                {
                    cone = trial;
                    runs.Add((curV, i));
                }
                else
                {
                    EmitVerified(runs, 0, runs.Count - 1, x0, cone, outSegs);
                    runs.Clear();
                    runs.Add((curV, i));
                    x0 = xl;
                    y0 = i;
                    cone = Cone.Init();
                    if (curV != x0) TryIntersect(curV, y0, x0, y0, ref cone);
                }
                prevV = curV;
                prevPos = i;
            }
            EmitVerified(runs, 0, runs.Count - 1, x0, cone, outSegs);
            _segs = outSegs.ToArray();
            int S = _segs.Length;

            if (S <= 32)
            {
                _routerMode = 0;
                _router = Array.Empty<int>();
                return;
            }

            int affB = (int)BitOperations.RoundUpToPowerOf2((uint)Math.Clamp(S * 4, 256, 131072));
            ulong lo = _segs[0].Key;
            ulong hi = _segs[S - 1].Key;
            ulong span = hi > lo ? (hi - lo) : 1UL;
            UInt128 rawMul = ((UInt128)(uint)(affB - 1) << 64) / (UInt128)span;
            ulong mul = rawMul > ulong.MaxValue ? ulong.MaxValue : (ulong)rawMul;

            var affTbl = new int[affB + 1];
            int si = 0;
            for (int b = 0; b < affB; b++)
            {
                while (si < S && MapAffine(_segs[si].Key, lo, span, mul) < b) si++;
                affTbl[b] = si == 0 ? 0 : si - 1;
            }
            affTbl[affB] = S - 1;
            double affCost = EvalTable(affTbl, affB, S);

            int mb = S <= 2048 ? 7 : (S <= 12288 ? 9 : 11);
            int logB = (65 - mb) << mb;
            var logTbl = new int[logB + 1];
            si = 0;
            for (int b = 0; b < logB; b++)
            {
                while (si < S && MapLog(_segs[si].Key, lo, mb) < b) si++;
                logTbl[b] = si == 0 ? 0 : si - 1;
            }
            logTbl[logB] = S - 1;
            double logCost = EvalTable(logTbl, logB, S) + 0.15;

            if (affCost <= logCost)
            {
                _routerMode = 1;
                _affineLo = lo; _affineSpan = span; _affineMul = mul;
                _router = affTbl;
            }
            else
            {
                _routerMode = 2;
                _logMBits = mb;
                _router = logTbl;
            }
        }

        private static double EvalTable(int[] tbl, int B, int S)
        {
            long sumSq = 0;
            for (int b = 0; b < B; b++) { long c = tbl[b + 1] - tbl[b]; sumSq += c * c; }
            return (double)sumSq / Math.Max(1, S);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int MapAffine(ulong ck, ulong lo, ulong span, ulong mul)
        {
            ulong u = ck <= lo ? 0UL : (ck - lo);
            if (u > span) u = span;
            return (int)Math.BigMul(u, mul, out _);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int MapLog(ulong ck, ulong minK, int mBits)
        {
            ulong u = ck - minK;
            int lz = BitOperations.LeadingZeroCount(u);
            int s = (63 - mBits) - lz;
            if (s < 0) s = 0;
            return (s << mBits) + (int)(u >> s);
        }

        public int Count => _n;
        public long MemoryBytes => 128L + _segs.Length * 24L + _router.Length * 4L;
        public string RouterMode => _routerMode switch
        {
            1 => "MANAGED_FLAT_AFFINE",
            2 => "MANAGED_FLAT_LOG",
            _ => "MANAGED_DIRECT",
        };

        public int LowerBound(ulong u)
        {
            if (_n == 0) return 0;
            if (u > _maxKey) return _n;
            if (_n <= 64)
            {
                int cnt = 0;
                for (int i = 0; i < _n; i++) if (_keys[i] < u) cnt++;
                return cnt;
            }
            ulong ck = u < _minKey ? _minKey : u;
            int L = PredictLeaf(ck);
            int off = 0;
            for (int i = 0; i < Window; i++) if (_keys[L + i] < u) off++;
            return L + off;
        }

        public int UpperBound(ulong u) => (_n == 0 || u >= _maxKey) ? _n : LowerBound(u + 1UL);

        public bool Contains(ulong u)
        {
            int p = LowerBound(u);
            return p < _n && _keys[p] == u;
        }

        private int PredictLeaf(ulong ck)
        {
            int sLo, sHi;
            if (_routerMode == 1)
            {
                int b = MapAffine(ck, _affineLo, _affineSpan, _affineMul);
                sLo = _router[b];
                sHi = _router[b + 1];
            }
            else if (_routerMode == 2)
            {
                int b = MapLog(ck, _minKey, _logMBits);
                sLo = _router[b];
                sHi = _router[b + 1];
            }
            else
            {
                sLo = 0;
                sHi = _segs.Length - 1;
            }
            int s = sLo;
            if (sHi > sLo)
            {
                int lo = sLo, hi = sHi;
                while (lo < hi)
                {
                    int mid = (lo + hi + 1) >> 1;
                    if (_segs[mid].Key <= ck) lo = mid; else hi = mid - 1;
                }
                s = lo;
            }
            ref readonly Seg seg = ref _segs[s];
            ulong dy = ComputePredDy(ck, seg.Key, seg.SlopeQ63);
            long raw = seg.Base + (long)dy;
            if (raw < 0) return 0;
            if (raw > _maxLeafStart) return _maxLeafStart;
            return (int)raw;
        }
    }

    public sealed class DynamicU64Index
    {
        private const int L0Cap = 2048;
        private ulong[] _l2Keys;
        private StaticU64Index _l2Idx;
        private readonly ulong[] _add = new ulong[L0Cap];
        private int _addLen;
        private readonly ulong[] _del = new ulong[L0Cap];
        private int _delLen;
        private int _liveSize;

        public DynamicU64Index(ulong[] sortedUKeys)
        {
            _l2Keys = sortedUKeys.Length == 0 ? Array.Empty<ulong>() : (ulong[])sortedUKeys.Clone();
            _l2Idx = new StaticU64Index(_l2Keys);
            _liveSize = _l2Keys.Length;
        }

        private static int Lb(ulong[] a, int len, ulong k)
        {
            int lo = 0, hi = len;
            while (lo < hi) { int m = (lo + hi) >> 1; if (a[m] < k) lo = m + 1; else hi = m; }
            return lo;
        }

        private static int Ub(ulong[] a, int len, ulong k)
        {
            int lo = 0, hi = len;
            while (lo < hi) { int m = (lo + hi) >> 1; if (a[m] <= k) lo = m + 1; else hi = m; }
            return lo;
        }

        private static void InsertSorted(ulong[] a, int len, ulong k)
        {
            int p = Ub(a, len, k);
            if (p < len) Array.Copy(a, p, a, p + 1, len - p);
            a[p] = k;
        }

        private static bool EraseSorted(ulong[] a, int len, ulong k)
        {
            int p = Lb(a, len, k);
            if (p >= len || a[p] != k) return false;
            if (p + 1 < len) Array.Copy(a, p + 1, a, p, len - p - 1);
            return true;
        }

        public void Insert(ulong u)
        {
            if (_delLen > 0 && EraseSorted(_del, _delLen, u)) { _delLen--; _liveSize++; return; }
            if (_addLen >= L0Cap) Compact();
            InsertSorted(_add, _addLen, u);
            _addLen++;
            _liveSize++;
            if (_addLen >= L0Cap) Compact();
        }

        public bool EraseOne(ulong u)
        {
            if (_liveSize == 0) return false;
            if (_addLen > 0 && EraseSorted(_add, _addLen, u)) { _addLen--; _liveSize--; return true; }
            int avail = _l2Idx.UpperBound(u) - _l2Idx.LowerBound(u);
            if (avail == 0) return false;
            int delCnt = Ub(_del, _delLen, u) - Lb(_del, _delLen, u);
            if (delCnt >= avail) return false;
            if (_delLen >= L0Cap) Compact();
            InsertSorted(_del, _delLen, u);
            _delLen++;
            _liveSize--;
            if (_delLen >= L0Cap) Compact();
            return true;
        }

        public int LowerBound(ulong u) => _l2Idx.LowerBound(u) + Lb(_add, _addLen, u) - Lb(_del, _delLen, u);
        public int UpperBound(ulong u) => _l2Idx.UpperBound(u) + Ub(_add, _addLen, u) - Ub(_del, _delLen, u);
        public int CountKey(ulong u) => UpperBound(u) - LowerBound(u);
        public bool Contains(ulong u) => CountKey(u) > 0;
        public int Count => _liveSize;
        public long MemoryBytes => _l2Idx.MemoryBytes + _l2Keys.Length * 8L + (_add.Length + _del.Length) * 8L;

        public void Compact()
        {
            if (_addLen == 0 && _delLen == 0) return;
            var next = new ulong[_liveSize];
            int i2 = 0, ia = 0, id = 0, o = 0;
            while (i2 < _l2Keys.Length || ia < _addLen)
            {
                ulong v = (ia >= _addLen || (i2 < _l2Keys.Length && _l2Keys[i2] <= _add[ia]))
                    ? _l2Keys[i2++] : _add[ia++];
                if (id < _delLen && _del[id] == v) id++;
                else next[o++] = v;
            }
            _l2Keys = next;
            _l2Idx = new StaticU64Index(next);
            _addLen = 0;
            _delLen = 0;
        }
    }
}
