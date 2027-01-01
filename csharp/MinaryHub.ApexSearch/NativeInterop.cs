using System.Reflection;
using System.Runtime.InteropServices;

namespace MinaryHub.ApexSearch;

internal static unsafe class NativeInterop
{
    public const string FallbackVersion = "1.1.0";
    private const string LibName = "apex_search";
    public static readonly bool IsAvailable;

    static NativeInterop()
    {
        NativeLibrary.SetDllImportResolver(typeof(NativeInterop).Assembly, ResolveLibrary);
        try
        {
            if (Environment.GetEnvironmentVariable("APEX_SEARCH_DISABLE_NATIVE") == "1")
            {
                IsAvailable = false;
                return;
            }
            IntPtr ptr = apex_version();
            IsAvailable = ptr != IntPtr.Zero;
        }
        catch
        {
            IsAvailable = false;
        }
    }

    private static IntPtr ResolveLibrary(string libraryName, Assembly assembly, DllImportSearchPath? searchPath)
    {
        if (libraryName != LibName) return IntPtr.Zero;

        string? baseDir = Path.GetDirectoryName(assembly.Location);
        var candidates = new List<string>();
        string? envPath = Environment.GetEnvironmentVariable("APEX_SEARCH_LIB");
        if (!string.IsNullOrWhiteSpace(envPath)) candidates.Add(envPath);

        if (!string.IsNullOrEmpty(baseDir))
        {
            if (OperatingSystem.IsLinux())
            {
                candidates.Add(Path.Combine(baseDir, "runtimes", "linux-x64", "native", "libapex_search.so"));
                candidates.Add(Path.Combine(baseDir, "libapex_search.so"));
            }
            else if (OperatingSystem.IsWindows())
            {
                candidates.Add(Path.Combine(baseDir, "runtimes", "win-x64", "native", "apex_search.dll"));
                candidates.Add(Path.Combine(baseDir, "apex_search.dll"));
            }
            else if (OperatingSystem.IsMacOS())
            {
                candidates.Add(Path.Combine(baseDir, "runtimes", "osx-arm64", "native", "libapex_search.dylib"));
                candidates.Add(Path.Combine(baseDir, "libapex_search.dylib"));
            }
        }

        foreach (string p in candidates)
        {
            if (File.Exists(p) && NativeLibrary.TryLoad(p, out IntPtr handle))
                return handle;
        }

        if (NativeLibrary.TryLoad(LibName, assembly, searchPath, out IntPtr defHandle))
            return defHandle;

        return IntPtr.Zero;
    }

    public static string GetVersion() =>
        IsAvailable ? (Marshal.PtrToStringUTF8(apex_version()) ?? FallbackVersion) : FallbackVersion;

    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)]
    internal static extern IntPtr apex_version();

    // --- Static uint64_t ---
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_u64_new(ulong* data, nuint n);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_u64_free(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_u64_size(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_u64_memory_bytes(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_u64_router_mode(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_u64_lower_bound(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_u64_upper_bound(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_u64_contains(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_u64_lower_bound_batch(IntPtr h, ulong* keys, nuint count, nuint* output);

    // --- Static int64_t ---
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_i64_new(long* data, nuint n);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_i64_free(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_i64_size(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_i64_memory_bytes(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_i64_router_mode(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_i64_lower_bound(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_i64_upper_bound(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_i64_contains(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_i64_lower_bound_batch(IntPtr h, long* keys, nuint count, nuint* output);

    // --- Static double ---
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_f64_new(double* data, nuint n);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_f64_free(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_f64_size(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_f64_memory_bytes(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_f64_router_mode(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_f64_lower_bound(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_f64_upper_bound(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_f64_contains(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_f64_lower_bound_batch(IntPtr h, double* keys, nuint count, nuint* output);

    // --- Dynamic uint64_t ---
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_dyn_u64_new();
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_dyn_u64_from_sorted(ulong* data, nuint n);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_u64_free(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_u64_insert(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_dyn_u64_erase_one(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_u64_compact(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_u64_lower_bound(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_u64_upper_bound(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_u64_count(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_dyn_u64_contains(IntPtr h, ulong key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_u64_lower_bound_batch(IntPtr h, ulong* keys, nuint count, nuint* output);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_u64_size(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_u64_memory_bytes(IntPtr h);

    // --- Dynamic int64_t ---
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_dyn_i64_new();
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_dyn_i64_from_sorted(long* data, nuint n);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_i64_free(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_i64_insert(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_dyn_i64_erase_one(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_i64_compact(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_i64_lower_bound(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_i64_upper_bound(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_i64_count(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_dyn_i64_contains(IntPtr h, long key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_i64_lower_bound_batch(IntPtr h, long* keys, nuint count, nuint* output);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_i64_size(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_i64_memory_bytes(IntPtr h);

    // --- Dynamic double ---
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_dyn_f64_new();
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern IntPtr apex_dyn_f64_from_sorted(double* data, nuint n);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_f64_free(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_f64_insert(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_dyn_f64_erase_one(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_f64_compact(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_f64_lower_bound(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_f64_upper_bound(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_f64_count(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] [return: MarshalAs(UnmanagedType.I1)] internal static extern bool apex_dyn_f64_contains(IntPtr h, double key);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern void apex_dyn_f64_lower_bound_batch(IntPtr h, double* keys, nuint count, nuint* output);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_f64_size(IntPtr h);
    [DllImport(LibName, CallingConvention = CallingConvention.Cdecl)] internal static extern nuint apex_dyn_f64_memory_bytes(IntPtr h);
}
