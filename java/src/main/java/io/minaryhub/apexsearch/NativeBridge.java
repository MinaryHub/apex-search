package io.minaryhub.apexsearch;

import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Locale;

/**
 * Low-level JNI bridge to the bundled native C++20 AVX-512/AVX2 APEX-Search library.
 * Automatically falls back to pure Java 11+ PLA engine on platforms without a bundled binary.
 */
final class NativeBridge {
    static final String VERSION = "1.1.0";
    static final boolean IS_AVAILABLE;

    static {
        boolean loaded = false;
        if (!Boolean.getBoolean("apex.search.disableNative")) {
            loaded = tryLoadBundled() || tryLoadSystem();
        }
        IS_AVAILABLE = loaded;
    }

    private NativeBridge() {}

    private static boolean tryLoadBundled() {
        String os = System.getProperty("os.name", "").toLowerCase(Locale.ROOT);
        String arch = System.getProperty("os.arch", "").toLowerCase(Locale.ROOT);
        String resource = null;
        String suffix = ".so";
        if (os.contains("linux") && (arch.equals("amd64") || arch.equals("x86_64"))) {
            resource = "/META-INF/native/linux-x86_64/libapex_search_jni.so";
        } else if (os.contains("mac") && (arch.equals("aarch64") || arch.equals("arm64"))) {
            resource = "/META-INF/native/macos-aarch64/libapex_search_jni.dylib";
            suffix = ".dylib";
        } else if (os.contains("win") && (arch.equals("amd64") || arch.equals("x86_64"))) {
            resource = "/META-INF/native/windows-x86_64/apex_search_jni.dll";
            suffix = ".dll";
        }
        if (resource == null) return false;
        try (InputStream in = NativeBridge.class.getResourceAsStream(resource)) {
            if (in == null) return false;
            Path tmp = Files.createTempFile("libapex_search_jni-", suffix);
            tmp.toFile().deleteOnExit();
            Files.copy(in, tmp, StandardCopyOption.REPLACE_EXISTING);
            System.load(tmp.toAbsolutePath().toString());
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static boolean tryLoadSystem() {
        try {
            System.loadLibrary("apex_search_jni");
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    static native String version();

    static native long i64New(long[] sortedData);
    static native void i64Free(long ptr);
    static native int i64Size(long ptr);
    static native long i64MemoryBytes(long ptr);
    static native String i64RouterMode(long ptr);
    static native int i64LowerBound(long ptr, long key);
    static native int i64UpperBound(long ptr, long key);
    static native boolean i64Contains(long ptr, long key);
    static native void i64LowerBoundBatch(long ptr, long[] keys, int[] out);

    static native long f64New(double[] sortedData);
    static native void f64Free(long ptr);
    static native int f64Size(long ptr);
    static native long f64MemoryBytes(long ptr);
    static native String f64RouterMode(long ptr);
    static native int f64LowerBound(long ptr, double key);
    static native int f64UpperBound(long ptr, double key);
    static native boolean f64Contains(long ptr, double key);
    static native void f64LowerBoundBatch(long ptr, double[] keys, int[] out);

    static native long dynI64New();
    static native long dynI64FromSorted(long[] sortedData);
    static native void dynI64Free(long ptr);
    static native void dynI64Insert(long ptr, long key);
    static native boolean dynI64EraseOne(long ptr, long key);
    static native void dynI64Compact(long ptr);
    static native int dynI64LowerBound(long ptr, long key);
    static native int dynI64UpperBound(long ptr, long key);
    static native int dynI64Count(long ptr, long key);
    static native boolean dynI64Contains(long ptr, long key);
    static native void dynI64LowerBoundBatch(long ptr, long[] keys, int[] out);
    static native int dynI64Size(long ptr);
    static native long dynI64MemoryBytes(long ptr);
}
