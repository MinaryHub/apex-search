# Changelog

All notable changes to **APEX-Search** will be documented in this file.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and [Semantic Versioning](https://semver.org/).

## [1.1.0] - 2027-01-01

### Added — Multi-Language Drop-In Libraries (C++/C99, Rust, Java, C#, Python) & Multi-SIMD Core

- **C++20 Core & Stable C99 FFI Shared/Static Library (`libapex_search.so` / `libapex_search.a`)**:
  - Added **AVX2** (`_mm256_cmpgt_epi64` / `_mm256_movemask_pd`) and **ARM64 NEON** (`vcleq_u64` / `vcltq_u64`) SIMD leaf kernels alongside AVX-512 in `leaf_count_lt` and `leaf_count_le`.
  - Vectorized `upper_bound` with dedicated `leaf_count_le` and added `upper_bound_batch` across C++, C99, Rust, Java, C#, and Python APIs.
  - Added `APEX_ALWAYS_INLINE` on hot routing/prediction helpers and eliminated GCC 13 `-Warray-bounds` warnings (`-Wall -Wextra -Werror` clean).
  - Created stable C99 FFI ABI (`include/apex/apex_search_c.h`, `src/apex_search_c.cpp`, `examples/05_c_abi_example.c`) exposing static `u64`/`i64`/`f64` and dynamic `u64`/`i64` indexes with CMake targets and `pkg-config` (`apex_search.pc`).
  - Regenerated single-header drop-in `single_include/apex_search_all.hpp` (`v1.1.0`).
- **Rust 2021 Crate (`apex_search-1.1.0.crate`)**:
  - Added automatic x86_64 runtime SIMD auto-dispatch (`is_x86_feature_detected!` for `avx512f+avx512vl` and `avx2`) so plain `cargo build --release` gets SIMD acceleration without custom `RUSTFLAGS`.
  - Added `upper_bound_batch` and official `.crate` packaging.
- **Java 11+ Self-Contained JAR (`apex-search-1.1.0.jar` & `apex-search-1.1.0-java-sdk.zip`)**:
  - Added `io.minaryhub.apexsearch.{ApexIndexLong, ApexIndexDouble, DynamicApexIndexLong, ApexDemoCli}` with bundled `META-INF/native/linux-x86_64/libapex_search_jni.so` JNI acceleration (`28.54 Mops/s` batch) and zero-dependency Pure Java 11+ cross-OS fallback.
- **C# / .NET 8+ NuGet & DLL (`MinaryHub.ApexSearch.1.1.0.nupkg` & `apex-search-1.1.0-csharp-dotnet.zip`)**:
  - Added `MinaryHub.ApexSearch` (`ApexIndexUInt64`, `ApexIndexInt64`, `ApexIndexDouble`, `DynamicApexIndexUInt64`, `DynamicApexIndexInt64`) with bundled `runtimes/linux-x64/native/libapex_search.so` P/Invoke (`25.50 Mops/s` batch), XML docs, and Pure Managed .NET fallback.
- **Python 3.9+ PEP 427 Wheel & sdist (`apex_search-1.1.0-py3-none-any.whl` & `apex-search-1.1.0-python-sdist.tar.gz`)**:
  - Added zero-dependency `apex_search` package (`ApexIndex`, `DynamicApexIndex`, `is_native_available`, `python -m apex_search`) with bundled `apex_search/_lib/libapex_search.so` `ctypes` acceleration (`5.91 Mops/s` batch) and Pure Python fallback.
- **Documentation & Automation**:
  - Added [`docs/MULTI_LANGUAGE_GUIDE_KO.md`](./docs/MULTI_LANGUAGE_GUIDE_KO.md) with 5-language download table, quickstart snippets, and cross-language API matrix.
  - Upgraded `scripts/build_release_assets.py`, `.github/workflows/ci.yml`, and `.github/workflows/release.yml` to verify and publish all 11 release assets automatically.

---

## [1.0.0] - 2026-12-31

### Added — Initial Production Release (Gen-3 Architecture)

- **C++20 Header-Only Engine (`include/apex/apex_search.hpp`, `include/apex/dynamic_apex.hpp`) & Drop-In Single Header (`single_include/apex_search_all.hpp`)**:
  - **5-Mode Polymorphic Cost-Selected Hardware Router**: `DIRECT_SIMD`, `FLAT_AFFINE` (outlier-trimmed 128-bit `MULX`), `FLAT_LOG` (branchless Subnormal-Continuous `_lzcnt_u64` Log-Mantissa transform), **16-Way `QUANTILE_DIRECT`** (25.1 KiB L1-pinned `33 × 65 = 2,145`-cell AVX-512 splitter up to `S ≤ 34,320`), and `QUANTILE_ZOOM` (per-cell Q15 local affine zoom).
  - **Streaming Single-Pass Atomic-Step Exact PLA + Q63 `MULX` Predictor**: 100% exact `lower_bound` / `upper_bound` / `contains` parity against `std::lower_bound` across `uint64_t`, `int64_t`, `uint32_t`, `int32_t`, and non-NaN `double`, including massive duplicate plateaus.
  - **Fused 32-Byte `Segment` & Adaptive AVX-512 Leaf Micro-Kernel (`W = 16 / 32 / 64`)**: 2 segments per 64B cache line for 2-hop fast-path resolution and branchless one-shot SIMD leaf scans.
  - **2 MiB Transparent HugePages (`apex::HugePageBuffer<T>`)**: Synchronous 2 MiB `AnonHugePages` faulting via `aligned_alloc(2 MiB)` + `madvise(MADV_HUGEPAGE)` (+58.7% to +67.7% L3/DRAM throughput gain).
  - **3-Stage Ring-Buffered MLP Batch Pipeline (`lower_bound_batch`)**: Lock-free multi-core scaling up to **119.21 Mops/s** on 4 Xeon cores (`4.00×` stream / `3.69×` batch).
  - **3-Tier Algebraic Rank-Decomposed Dynamic LSM Index (`apex::DynamicApexIndex<T>`)**: Real-time `insert`, `erase_one` (with L1d in-cache tombstone cancellation), exact dynamic order-statistic rank `lower_bound` / `upper_bound`, MLP `lower_bound_batch`, and `O(N)` 5-way HugePage `compact()`.
  - **Live Introspection (`trace_lower_bound`)**: Exposes selected router mode, segment bracket, Q63 predicted leaf `L`, AVX-512 offset, and memory hop count.
- **Native Zero-Dependency Rust 2021 Crate (`rust/`)**:
  - `apex_search::ApexIndex`, `apex_search::HugePageVec`, and `apex_search::dynamic::DynamicApexIndex` with full AVX-512 & Linux `MADV_HUGEPAGE` FFI parity.
- **Developer Packaging & Tooling**:
  - Modern CMake package (`CMakeLists.txt` + `cmake/apex_searchConfig.cmake.in`) supporting `FetchContent`, `add_subdirectory`, `find_package(apex_search)`, and `ctest`.
  - 4 runnable C++20 examples (`examples/01..04`) and 2 Rust examples (`rust/examples/`).
  - Interactive Native CLI Demo (`demo/apex_cli_demo.cpp`), C++20 Hardware Probe (`benchmarks/apex_probe.cpp`), and Korean Interactive Web Demo (`demo/` + standalone offline HTML).
  - Comprehensive Korean & English documentation (`README.md`, `README.en.md`, `docs/EASY_GUIDE_KO.md`, `docs/API_REFERENCE_KO.md`, `docs/BENCHMARK_REPORT_KO.md`).

### Architecture Evolution Included in `v1.0.0`
- **Gen-1**: Initial Atomic-Step Exact PLA + Q63 `MULX` + `W=16` AVX-512 leaf kernel + 3-stage MLP pipeline.
- **Gen-2**: Adaptive `W=32/64` L2/STLB-resident compression (`1.20–1.52 MB` on 76–488 MB arrays), fused 32B `Segment` 2-hop fast path, streaming zero-RunHead-alloc PLA builder, and L1-pinned `QUANTILE_DIRECT`.
- **Gen-3 (`v1.0.0`)**: 2 MiB Transparent HugePage backing, 16-way `QUANTILE_DIRECT` (`S ≤ 34,320`), verified 1→2→4 core lock-free linear scaling, and 3-tier `DynamicApexIndex`.

### Verified Hardware Benchmarks (Intel Xeon Platinum 8581C, 4 Physical Cores, AVX-512)
- **L2 200K (`Uniform`, 1T)**: `100.21 Mops/s` (`9.98 ns/op`), `0.02 MB` — **9.5×** vs `std::lower_bound`, **4.1×** vs `PGMIndex`.
- **L3 10M + 2 MiB THP (`Uniform`, 4 Cores)**: `119.21 Mops/s` Batch / `54.88 Mops/s` Stream — **1.63×** vs `STreeAVX512`, **12.4×** vs `std::lower_bound`.
- **DRAM 64M (488 MB) + 2 MiB THP**: Auxiliary index `1.52 MB (0.31%)` (`21.4×` smaller than `STreeAVX512`); Rust 4-core `52.79 Mops/s` (`4.49×`).
- **Dynamic HTAP 90/10 (`N=2M→2.21M`, `LogNormal`)**: `4.02 Mops/s` (C++) / `4.64 Mops/s` (Rust), `37.66 Mops/s` batch rank (`9.3×` vs `DynamicBTree<64>`), `17.7 MB` total RAM (`5.7×` smaller than `std::multiset`).
