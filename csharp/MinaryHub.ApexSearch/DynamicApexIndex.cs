namespace MinaryHub.ApexSearch;

/// <summary>3-Tier Dynamic LSM Sorted Multiset Index for <c>ulong</c>.</summary>
public sealed unsafe class DynamicApexIndexUInt64 : IDisposable
{
    private IntPtr _handle;
    private readonly ManagedPlaEngine.DynamicU64Index? _managed;
    private bool _disposed;

    public bool IsNativeAccelerated => _handle != IntPtr.Zero;

    public DynamicApexIndexUInt64(bool forceManaged = false)
        : this(ReadOnlySpan<ulong>.Empty, forceManaged) { }

    public DynamicApexIndexUInt64(ReadOnlySpan<ulong> sortedInitial, bool forceManaged = false)
    {
        if (!forceManaged && NativeInterop.IsAvailable)
        {
            if (sortedInitial.IsEmpty)
            {
                _handle = NativeInterop.apex_dyn_u64_new();
            }
            else
            {
                fixed (ulong* ptr = sortedInitial)
                {
                    _handle = NativeInterop.apex_dyn_u64_from_sorted(ptr, (nuint)sortedInitial.Length);
                }
            }
            if (_handle != IntPtr.Zero) return;
        }
        _managed = new ManagedPlaEngine.DynamicU64Index(sortedInitial.ToArray());
    }

    public int Count => IsNativeAccelerated ? (int)NativeInterop.apex_dyn_u64_size(_handle) : _managed!.Count;
    public long MemoryBytes => IsNativeAccelerated ? (long)NativeInterop.apex_dyn_u64_memory_bytes(_handle) : _managed!.MemoryBytes;

    public void Insert(ulong key)
    {
        if (IsNativeAccelerated) NativeInterop.apex_dyn_u64_insert(_handle, key);
        else _managed!.Insert(key);
    }

    public bool EraseOne(ulong key) => IsNativeAccelerated
        ? NativeInterop.apex_dyn_u64_erase_one(_handle, key)
        : _managed!.EraseOne(key);

    public void Compact()
    {
        if (IsNativeAccelerated) NativeInterop.apex_dyn_u64_compact(_handle);
        else _managed!.Compact();
    }

    public int LowerBound(ulong key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_u64_lower_bound(_handle, key)
        : _managed!.LowerBound(key);

    public int UpperBound(ulong key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_u64_upper_bound(_handle, key)
        : _managed!.UpperBound(key);

    public int CountKey(ulong key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_u64_count(_handle, key)
        : _managed!.CountKey(key);

    public bool Contains(ulong key) => IsNativeAccelerated
        ? NativeInterop.apex_dyn_u64_contains(_handle, key)
        : _managed!.Contains(key);

    public int[] LowerBoundBatch(ReadOnlySpan<ulong> keys)
    {
        var outArr = new int[keys.Length];
        if (keys.IsEmpty) return outArr;
        if (IsNativeAccelerated)
        {
            var tmp = new nuint[keys.Length];
            fixed (ulong* kp = keys)
            fixed (nuint* tp = tmp)
            {
                NativeInterop.apex_dyn_u64_lower_bound_batch(_handle, kp, (nuint)keys.Length, tp);
            }
            for (int i = 0; i < keys.Length; i++) outArr[i] = (int)tmp[i];
        }
        else
        {
            for (int i = 0; i < keys.Length; i++) outArr[i] = _managed!.LowerBound(keys[i]);
        }
        return outArr;
    }

    private void ReleaseUnmanaged()
    {
        if (_handle != IntPtr.Zero) { NativeInterop.apex_dyn_u64_free(_handle); _handle = IntPtr.Zero; }
    }

    public void Dispose()
    {
        if (!_disposed) { ReleaseUnmanaged(); _disposed = true; GC.SuppressFinalize(this); }
    }

    ~DynamicApexIndexUInt64() => ReleaseUnmanaged();
}

/// <summary>3-Tier Dynamic LSM Sorted Multiset Index for <c>long</c>.</summary>
public sealed unsafe class DynamicApexIndexInt64 : IDisposable
{
    private IntPtr _handle;
    private readonly ManagedPlaEngine.DynamicU64Index? _managed;
    private bool _disposed;

    public bool IsNativeAccelerated => _handle != IntPtr.Zero;

    public DynamicApexIndexInt64(bool forceManaged = false)
        : this(ReadOnlySpan<long>.Empty, forceManaged) { }

    public DynamicApexIndexInt64(ReadOnlySpan<long> sortedInitial, bool forceManaged = false)
    {
        if (!forceManaged && NativeInterop.IsAvailable)
        {
            if (sortedInitial.IsEmpty)
            {
                _handle = NativeInterop.apex_dyn_i64_new();
            }
            else
            {
                fixed (long* ptr = sortedInitial)
                {
                    _handle = NativeInterop.apex_dyn_i64_from_sorted(ptr, (nuint)sortedInitial.Length);
                }
            }
            if (_handle != IntPtr.Zero) return;
        }
        var u = new ulong[sortedInitial.Length];
        for (int i = 0; i < sortedInitial.Length; i++) u[i] = ManagedPlaEngine.I64ToU64(sortedInitial[i]);
        _managed = new ManagedPlaEngine.DynamicU64Index(u);
    }

    public int Count => IsNativeAccelerated ? (int)NativeInterop.apex_dyn_i64_size(_handle) : _managed!.Count;
    public long MemoryBytes => IsNativeAccelerated ? (long)NativeInterop.apex_dyn_i64_memory_bytes(_handle) : _managed!.MemoryBytes;

    public void Insert(long key)
    {
        if (IsNativeAccelerated) NativeInterop.apex_dyn_i64_insert(_handle, key);
        else _managed!.Insert(ManagedPlaEngine.I64ToU64(key));
    }

    public bool EraseOne(long key) => IsNativeAccelerated
        ? NativeInterop.apex_dyn_i64_erase_one(_handle, key)
        : _managed!.EraseOne(ManagedPlaEngine.I64ToU64(key));

    public void Compact()
    {
        if (IsNativeAccelerated) NativeInterop.apex_dyn_i64_compact(_handle);
        else _managed!.Compact();
    }

    public int LowerBound(long key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_i64_lower_bound(_handle, key)
        : _managed!.LowerBound(ManagedPlaEngine.I64ToU64(key));

    public int UpperBound(long key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_i64_upper_bound(_handle, key)
        : _managed!.UpperBound(ManagedPlaEngine.I64ToU64(key));

    public int CountKey(long key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_i64_count(_handle, key)
        : _managed!.CountKey(ManagedPlaEngine.I64ToU64(key));

    public bool Contains(long key) => IsNativeAccelerated
        ? NativeInterop.apex_dyn_i64_contains(_handle, key)
        : _managed!.Contains(ManagedPlaEngine.I64ToU64(key));

    public int[] LowerBoundBatch(ReadOnlySpan<long> keys)
    {
        var outArr = new int[keys.Length];
        if (keys.IsEmpty) return outArr;
        if (IsNativeAccelerated)
        {
            var tmp = new nuint[keys.Length];
            fixed (long* kp = keys)
            fixed (nuint* tp = tmp)
            {
                NativeInterop.apex_dyn_i64_lower_bound_batch(_handle, kp, (nuint)keys.Length, tp);
            }
            for (int i = 0; i < keys.Length; i++) outArr[i] = (int)tmp[i];
        }
        else
        {
            for (int i = 0; i < keys.Length; i++) outArr[i] = _managed!.LowerBound(ManagedPlaEngine.I64ToU64(keys[i]));
        }
        return outArr;
    }

    private void ReleaseUnmanaged()
    {
        if (_handle != IntPtr.Zero) { NativeInterop.apex_dyn_i64_free(_handle); _handle = IntPtr.Zero; }
    }

    public void Dispose()
    {
        if (!_disposed) { ReleaseUnmanaged(); _disposed = true; GC.SuppressFinalize(this); }
    }

    ~DynamicApexIndexInt64() => ReleaseUnmanaged();
}

/// <summary>3-Tier Dynamic LSM Sorted Multiset Index for <c>double</c>.</summary>
public sealed unsafe class DynamicApexIndexDouble : IDisposable
{
    private IntPtr _handle;
    private readonly ManagedPlaEngine.DynamicU64Index? _managed;
    private bool _disposed;

    public bool IsNativeAccelerated => _handle != IntPtr.Zero;

    public DynamicApexIndexDouble(bool forceManaged = false)
        : this(ReadOnlySpan<double>.Empty, forceManaged) { }

    public DynamicApexIndexDouble(ReadOnlySpan<double> sortedInitial, bool forceManaged = false)
    {
        if (!forceManaged && NativeInterop.IsAvailable)
        {
            if (sortedInitial.IsEmpty)
            {
                _handle = NativeInterop.apex_dyn_f64_new();
            }
            else
            {
                fixed (double* ptr = sortedInitial)
                {
                    _handle = NativeInterop.apex_dyn_f64_from_sorted(ptr, (nuint)sortedInitial.Length);
                }
            }
            if (_handle != IntPtr.Zero) return;
        }
        var u = new ulong[sortedInitial.Length];
        for (int i = 0; i < sortedInitial.Length; i++) u[i] = ManagedPlaEngine.F64ToU64(sortedInitial[i]);
        _managed = new ManagedPlaEngine.DynamicU64Index(u);
    }

    public int Count => IsNativeAccelerated ? (int)NativeInterop.apex_dyn_f64_size(_handle) : _managed!.Count;
    public long MemoryBytes => IsNativeAccelerated ? (long)NativeInterop.apex_dyn_f64_memory_bytes(_handle) : _managed!.MemoryBytes;

    public void Insert(double key)
    {
        if (IsNativeAccelerated) NativeInterop.apex_dyn_f64_insert(_handle, key);
        else _managed!.Insert(ManagedPlaEngine.F64ToU64(key));
    }

    public bool EraseOne(double key) => IsNativeAccelerated
        ? NativeInterop.apex_dyn_f64_erase_one(_handle, key)
        : _managed!.EraseOne(ManagedPlaEngine.F64ToU64(key));

    public void Compact()
    {
        if (IsNativeAccelerated) NativeInterop.apex_dyn_f64_compact(_handle);
        else _managed!.Compact();
    }

    public int LowerBound(double key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_f64_lower_bound(_handle, key)
        : _managed!.LowerBound(ManagedPlaEngine.F64ToU64(key));

    public int UpperBound(double key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_f64_upper_bound(_handle, key)
        : _managed!.UpperBound(ManagedPlaEngine.F64ToU64(key));

    public int CountKey(double key) => IsNativeAccelerated
        ? (int)NativeInterop.apex_dyn_f64_count(_handle, key)
        : _managed!.CountKey(ManagedPlaEngine.F64ToU64(key));

    public bool Contains(double key) => IsNativeAccelerated
        ? NativeInterop.apex_dyn_f64_contains(_handle, key)
        : _managed!.Contains(ManagedPlaEngine.F64ToU64(key));

    private void ReleaseUnmanaged()
    {
        if (_handle != IntPtr.Zero) { NativeInterop.apex_dyn_f64_free(_handle); _handle = IntPtr.Zero; }
    }

    public void Dispose()
    {
        if (!_disposed) { ReleaseUnmanaged(); _disposed = true; GC.SuppressFinalize(this); }
    }

    ~DynamicApexIndexDouble() => ReleaseUnmanaged();
}
