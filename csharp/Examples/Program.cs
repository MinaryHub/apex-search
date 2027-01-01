using System.Diagnostics;
using MinaryHub.ApexSearch;

static void Check(bool cond, string msg)
{
    if (!cond) throw new Exception($"FAIL: {msg}");
}

static int RefLbU64(ulong[] a, ulong k)
{
    int lo = 0, hi = a.Length;
    while (lo < hi) { int m = (lo + hi) >> 1; if (a[m] < k) lo = m + 1; else hi = m; }
    return lo;
}

static int RefUbU64(ulong[] a, ulong k)
{
    int lo = 0, hi = a.Length;
    while (lo < hi) { int m = (lo + hi) >> 1; if (a[m] <= k) lo = m + 1; else hi = m; }
    return lo;
}

static int RefLbI64(long[] a, long k)
{
    int lo = 0, hi = a.Length;
    while (lo < hi) { int m = (lo + hi) >> 1; if (a[m] < k) lo = m + 1; else hi = m; }
    return lo;
}

static int RefLbF64(double[] a, double k)
{
    int lo = 0, hi = a.Length;
    while (lo < hi) { int m = (lo + hi) >> 1; if (a[m] < k) lo = m + 1; else hi = m; }
    return lo;
}

Console.WriteLine($"=== APEX-Search v{ApexSearchInfo.Version} for C# (.NET 8+) | Native P/Invoke: {ApexSearchInfo.IsNativeAvailable} ===");

// Build skewed + duplicate ulong[50_000]
var rng = new Random(42);
var uData = new ulong[50_000];
for (int i = 0; i < uData.Length; i++)
{
    double u = Math.Max(1e-9, rng.NextDouble());
    uData[i] = (i % 6 == 0 && i > 0) ? uData[i - 1] : (ulong)(Math.Pow(u, -0.9) * 1024.0);
}
Array.Sort(uData);

var iData = new long[30_000];
for (int i = 0; i < iData.Length; i++) iData[i] = (long)i * 7L - 105_000L;

var dData = new double[30_000];
for (int i = 0; i < dData.Length; i++) dData[i] = -150.0 + (i / 3) * 0.03125;

foreach (bool forceManaged in new[] { false, true })
{
    string mode = forceManaged ? "PURE_MANAGED" : "AUTO_NATIVE";

    using (var idx = new ApexIndexUInt64(uData, forceManaged))
    {
        if (!forceManaged && ApexSearchInfo.IsNativeAvailable)
            Check(idx.IsNativeAccelerated, "Expected native acceleration");
        var qs = new ulong[4000];
        var qrng = new Random(1337);
        for (int i = 0; i < qs.Length; i++)
        {
            qs[i] = i == 0 ? 0UL : i == 1 ? ulong.MaxValue : uData[qrng.Next(uData.Length)] + (ulong)(i % 3 == 1 ? 1 : 0);
            int lb = idx.LowerBound(qs[i]);
            int ub = idx.UpperBound(qs[i]);
            int rlb = RefLbU64(uData, qs[i]);
            int rub = RefUbU64(uData, qs[i]);
            Check(lb == rlb && ub == rub && idx.Contains(qs[i]) == (rub > rlb), $"u64 mismatch ({mode})");
        }
        var batch = idx.LowerBoundBatch(qs);
        for (int i = 0; i < qs.Length; i++) Check(batch[i] == RefLbU64(uData, qs[i]), $"u64 batch mismatch ({mode})");
    }

    using (var idx = new ApexIndexInt64(iData, forceManaged))
    {
        foreach (long q in new[] { long.MinValue, -200_000L, -105_000L, -7L, 0L, 42_000L, long.MaxValue })
            Check(idx.LowerBound(q) == RefLbI64(iData, q), $"i64 mismatch ({mode})");
    }

    using (var idx = new ApexIndexDouble(dData, forceManaged))
    {
        foreach (double q in new[] { -999.0, -150.0, -0.0, 0.0, 12.5, 999.0 })
            Check(idx.LowerBound(q) == RefLbF64(dData, q), $"f64 mismatch ({mode})");
    }

    // 5,000-step randomized DynamicApexIndexInt64 fuzz test
    var init = Enumerable.Range(0, 1000).Select(i => (long)i * 5L - 2500L).ToArray();
    var oracle = new List<long>(init);
    using (var dyn = new DynamicApexIndexInt64(init, forceManaged))
    {
        var frng = new Random(0xBEEF);
        for (int step = 0; step < 5000; step++)
        {
            int op = frng.Next(10);
            if (op < 5)
            {
                long k = frng.Next(8000) - 4000L;
                dyn.Insert(k);
                int p = oracle.BinarySearch(k);
                if (p < 0) p = ~p;
                oracle.Insert(p, k);
            }
            else if (op < 8)
            {
                long k = oracle.Count == 0 ? 0L : (frng.Next(2) == 0 ? oracle[frng.Next(oracle.Count)] : frng.Next(9000) - 4500L);
                bool got = dyn.EraseOne(k);
                int p = oracle.BinarySearch(k);
                bool expected = p >= 0;
                if (expected) oracle.RemoveAt(p);
                Check(got == expected, $"dyn erase mismatch ({mode}) step={step}");
            }
            else
            {
                if (step % 700 == 0) dyn.Compact();
                long k = frng.Next(9000) - 4500L;
                int lo = 0, hi = oracle.Count;
                while (lo < hi) { int m = (lo + hi) >> 1; if (oracle[m] < k) lo = m + 1; else hi = m; }
                int ulo = 0, uhi = oracle.Count;
                while (ulo < uhi) { int m = (ulo + uhi) >> 1; if (oracle[m] <= k) ulo = m + 1; else uhi = m; }
                Check(dyn.LowerBound(k) == lo && dyn.UpperBound(k) == ulo && dyn.CountKey(k) == (ulo - lo) && dyn.Contains(k) == (ulo > lo),
                    $"dyn query mismatch ({mode}) step={step}");
            }
            Check(dyn.Count == oracle.Count, $"dyn count mismatch ({mode})");
        }
        dyn.Compact();
        Check(dyn.Count == oracle.Count, $"dyn post-compact mismatch ({mode})");
    }

    Console.WriteLine($"  [PASS] C# mode={mode} (u64, i64, f64, dynamic 5K fuzz) 100% parity verified");
}

// Mini throughput demo
var benchKeys = new ulong[1_000_000];
ulong acc = 1000;
for (int i = 0; i < benchKeys.Length; i++) { acc += (ulong)(13 + (i * 17) % 89); benchKeys[i] = acc; }
using (var bIdx = new ApexIndexUInt64(benchKeys))
{
    var bq = new ulong[200_000];
    for (int i = 0; i < bq.Length; i++) bq[i] = benchKeys[(i * 7919L) % benchKeys.Length];
    var bout = new int[bq.Length];
    var sw = Stopwatch.StartNew();
    bIdx.LowerBoundBatch(bq, bout);
    sw.Stop();
    double mops = (bq.Length / sw.Elapsed.TotalSeconds) / 1e6;
    Console.WriteLine($"  Demo: 1M keys | router={bIdx.RouterMode} | native={bIdx.IsNativeAccelerated} | batch {mops:F2} Mops/s");
}

Console.WriteLine("ALL C# TESTS PASSED!");
