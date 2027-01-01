using System.Runtime.InteropServices;

namespace MinaryHub.ApexSearch;

public static class ApexSearchInfo
{
    public static string Version => NativeInterop.GetVersion();
    public static bool IsNativeAvailable => NativeInterop.IsAvailable;
}

/// <summary>High-performance sorted <c>ulong</c> search index (100% exact lower_bound/upper_bound).</summary>
public sealed unsafe class ApexIndexUInt64 : IDisposable
{
    private IntPtr _handle;
    private readonly ManagedPlaEngine.StaticU64Index? _managed;
    private bool _disposed;

    public bool IsNativeAccelerated => _handle != IntPtr.Zero;

    public ApexIndexUInt64(ReadOnlySpan<ulong> sortedData, bool forceManaged = false)
    {
        if (!forceManaged && NativeInterop.IsAvailable)
        {
            fixed (ulong* ptr = sortedData)
            {
                _handle = NativeInterop.apex_u64_new(ptr, (nuint)sortedData.Length);
            }
            if (_handle != IntPtr.Zero) return;
        }
        _managed = new ManagedPlaEngine.StaticU64Index(sortedData.ToArray());
    }

    public ApexIndexUInt64(ulong[] sortedData, bool forceManaged = false)
        : this(sortedData.AsSpan(), forceManaged) { }

    public int Count => IsNativeAccelerated ? (int)NativeInterop.apex_u64_size(_handle) : _managed!.Count;
    public long MemoryBytes => IsNativeAccelerated ? (long)NativeInterop.apex_u64_memory_bytes(_handle) : _managed!.MemoryBytes;
    public string RouterMode => IsNativeAccelerated
        ? (Marshal.PtrToStringUTF8(NativeInterop.apex_u64_router_mode(_handle)) ?? "UNKNOWN")
        : _managed!.RouterMode;

    public int LowerBound(ulong key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_u64_lower_bound(_handle, key)
        : _managed!.LowerBound(key);

    public int UpperBound(ulong key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_u64_upper_bound(_handle, key)
        : _managed!.UpperBound(key);

    public bool Contains(ulong key) => IsNativeAccelerated
        ? NativeInterop.apex_u64_contains(_handle, key)
        : _managed!.Contains(key);

    public int[] LowerBoundBatch(ReadOnlySpan<ulong> keys)
    {
        var result = new int[keys.Length];
        LowerBoundBatch(keys, result);
        return result;
    }

    public void LowerBoundBatch(ReadOnlySpan<ulong> keys, Span<int> output)
    {
        if (output.Length < keys.Length) throw new ArgumentException("output.Length < keys.Length");
        if (keys.IsEmpty) return;
        if (IsNativeAccelerated)
        {
            var tmp = new nuint[keys.Length];
            fixed (ulong* kp = keys)
            fixed (nuint* tp = tmp)
            {
                NativeInterop.apex_u64_lower_bound_batch(_handle, kp, (nuint)keys.Length, tp);
            }
            for (int i = 0; i < keys.Length; i++) output[i] = (int)tmp[i];
            return;
        }
        for (int i = 0; i < keys.Length; i++) output[i] = _managed!.LowerBound(keys[i]);
    }

    private void ReleaseUnmanaged()
    {
        if (_handle != IntPtr.Zero)
        {
            NativeInterop.apex_u64_free(_handle);
            _handle = IntPtr.Zero;
        }
    }

    public void Dispose()
    {
        if (!_disposed) { ReleaseUnmanaged(); _disposed = true; GC.SuppressFinalize(this); }
    }

    ~ApexIndexUInt64() => ReleaseUnmanaged();
}

/// <summary>High-performance sorted <c>long</c> search index (100% exact lower_bound/upper_bound).</summary>
public sealed unsafe class ApexIndexInt64 : IDisposable
{
    private IntPtr _handle;
    private readonly ManagedPlaEngine.StaticU64Index? _managed;
    private bool _disposed;

    public bool IsNativeAccelerated => _handle != IntPtr.Zero;

    public ApexIndexInt64(ReadOnlySpan<long> sortedData, bool forceManaged = false)
    {
        if (!forceManaged && NativeInterop.IsAvailable)
        {
            fixed (long* ptr = sortedData)
            {
                _handle = NativeInterop.apex_i64_new(ptr, (nuint)sortedData.Length);
            }
            if (_handle != IntPtr.Zero) return;
        }
        var u = new ulong[sortedData.Length];
        for (int i = 0; i < sortedData.Length; i++) u[i] = ManagedPlaEngine.I64ToU64(sortedData[i]);
        _managed = new ManagedPlaEngine.StaticU64Index(u);
    }

    public ApexIndexInt64(long[] sortedData, bool forceManaged = false)
        : this(sortedData.AsSpan(), forceManaged) { }

    public int Count => IsNativeAccelerated ? (int)NativeInterop.apex_i64_size(_handle) : _managed!.Count;
    public long MemoryBytes => IsNativeAccelerated ? (long)NativeInterop.apex_i64_memory_bytes(_handle) : _managed!.MemoryBytes;
    public string RouterMode => IsNativeAccelerated
        ? (Marshal.PtrToStringUTF8(NativeInterop.apex_i64_router_mode(_handle)) ?? "UNKNOWN")
        : _managed!.RouterMode;

    public int LowerBound(long key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_i64_lower_bound(_handle, key)
        : _managed!.LowerBound(ManagedPlaEngine.I64ToU64(key));

    public int UpperBound(long key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_i64_upper_bound(_handle, key)
        : _managed!.UpperBound(ManagedPlaEngine.I64ToU64(key));

    public bool Contains(long key) => IsNativeAccelerated
        ? NativeInterop.apex_i64_contains(_handle, key)
        : _managed!.Contains(ManagedPlaEngine.I64ToU64(key));

    public int[] LowerBoundBatch(ReadOnlySpan<long> keys)
    {
        var result = new int[keys.Length];
        LowerBoundBatch(keys, result);
        return result;
    }

    public void LowerBoundBatch(ReadOnlySpan<long> keys, Span<int> output)
    {
        if (output.Length < keys.Length) throw new ArgumentException("output.Length < keys.Length");
        if (keys.IsEmpty) return;
        if (IsNativeAccelerated)
        {
            var tmp = new nuint[keys.Length];
            fixed (long* kp = keys)
            fixed (nuint* tp = tmp)
            {
                NativeInterop.apex_i64_lower_bound_batch(_handle, kp, (nuint)keys.Length, tp);
            }
            for (int i = 0; i < keys.Length; i++) output[i] = (int)tmp[i];
            return;
        }
        for (int i = 0; i < keys.Length; i++) output[i] = _managed!.LowerBound(ManagedPlaEngine.I64ToU64(keys[i]));
    }

    private void ReleaseUnmanaged()
    {
        if (_handle != IntPtr.Zero) { NativeInterop.apex_i64_free(_handle); _handle = IntPtr.Zero; }
    }

    public void Dispose()
    {
        if (!_disposed) { ReleaseUnmanaged(); _disposed = true; GC.SuppressFinalize(this); }
    }

    ~ApexIndexInt64() => ReleaseUnmanaged();
}

/// <summary>High-performance sorted <c>double</c> (IEEE-754 non-NaN) search index.</summary>
public sealed unsafe class ApexIndexDouble : IDisposable
{
    private IntPtr _handle;
    private readonly ManagedPlaEngine.StaticU64Index? _managed;
    private bool _disposed;

    public bool IsNativeAccelerated => _handle != IntPtr.Zero;

    public ApexIndexDouble(ReadOnlySpan<double> sortedData, bool forceManaged = false)
    {
        if (!forceManaged && NativeInterop.IsAvailable)
        {
            fixed (double* ptr = sortedData)
            {
                _handle = NativeInterop.apex_f64_new(ptr, (nuint)sortedData.Length);
            }
            if (_handle != IntPtr.Zero) return;
        }
        var u = new ulong[sortedData.Length];
        for (int i = 0; i < sortedData.Length; i++) u[i] = ManagedPlaEngine.F64ToU64(sortedData[i]);
        _managed = new ManagedPlaEngine.StaticU64Index(u);
    }

    public ApexIndexDouble(double[] sortedData, bool forceManaged = false)
        : this(sortedData.AsSpan(), forceManaged) { }

    public int Count => IsNativeAccelerated ? (int)NativeInterop.apex_f64_size(_handle) : _managed!.Count;
    public long MemoryBytes => IsNativeAccelerated ? (long)NativeInterop.apex_f64_memory_bytes(_handle) : _managed!.MemoryBytes;
    public string RouterMode => IsNativeAccelerated
        ? (Marshal.PtrToStringUTF8(NativeInterop.apex_f64_router_mode(_handle)) ?? "UNKNOWN")
        : _managed!.RouterMode;

    public int LowerBound(double key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_f64_lower_bound(_handle, key)
        : _managed!.LowerBound(ManagedPlaEngine.F64ToU64(key));

    public int UpperBound(double key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_f64_upper_bound(_handle, key)
        : _managed!.UpperBound(ManagedPlaEngine.F64ToU64(key));

    public bool Contains(double key) => IsNativeAccelerated
        ? NativeInterop.apex_f64_contains(_handle, key)
        : _managed!.Contains(ManagedPlaEngine.F64ToU64(key));

    public int[] LowerBoundBatch(ReadOnlySpan<double> keys)
    {
        var result = new int[keys.Length];
        LowerBoundBatch(keys, result);
        return result;
    }

    public void LowerBoundBatch(ReadOnlySpan<double> keys, Span<int> output)
    {
        if (output.Length < keys.Length) throw new ArgumentException("output.Length < keys.Length");
        if (keys.IsEmpty) return;
        if (IsNativeAccelerated)
        {
            var tmp = new nuint[keys.Length];
            fixed (double* kp = keys)
            fixed (nuint* tp = tmp)
            {
                NativeInterop.apex_f64_lower_bound_batch(_handle, kp, (nuint)keys.Length, tp);
            }
            for (int i = 0; i < keys.Length; i++) output[i] = (int)tmp[i];
            return;
        }
        for (int i = 0; i < keys.Length; i++) output[i] = _managed!.LowerBound(ManagedPlaEngine.F64ToU64(keys[i]));
    }

    private void ReleaseUnmanaged()
    {
        if (_handle != IntPtr.Zero) { NativeInterop.apex_f64_free(_handle); _handle = IntPtr.Zero; }
    }

    public void Dispose()
    {
        if (!_disposed) { ReleaseUnmanaged(); _disposed = true; GC.SuppressFinalize(this); }
    }

    ~ApexIndexDouble() => ReleaseUnmanaged();
}
