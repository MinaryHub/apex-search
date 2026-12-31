<p align="center">
  <img src="./assets/apex-icon.png" alt="APEX-Search Brand Icon" width="112" height="112" />
</p>

<h1 align="center">APEX-Search <code>v1.0.0</code></h1>

<p align="center">
  <strong>Adaptive Piecewise Entropy-Routed Vector Search &amp; 3-Tier Dynamic LSM Engine</strong><br/>
  Zero-dependency C++20 header-only &amp; Rust 2021 library delivering 100% exact sorted search up to 15× faster than <code>std::lower_bound</code>.
</p>

<p align="center">
  <a href="https://github.com/MinaryHub/apex-search/releases/tag/v1.0.0"><img src="https://img.shields.io/badge/version-1.0.0-0ea5e9.svg" alt="Version 1.0.0" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-10b981.svg" alt="MIT License" /></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20%20Header--Only-00599C.svg" alt="C++20 Header-Only" />
  <img src="https://img.shields.io/badge/Rust-2021%20Zero--Deps-dea584.svg" alt="Rust 2021" />
  <img src="https://img.shields.io/badge/Hardware-AVX--512%20%2B%202MiB%20THP-f59e0b.svg" alt="AVX-512 + 2 MiB THP" />
</p>

<p align="center">
  <a href="./README.md">한국어 README</a> ·
  <a href="./docs/EASY_GUIDE_KO.md">Easy Guide (KO)</a> ·
  <a href="./docs/API_REFERENCE_KO.md">API Reference (KO)</a> ·
  <a href="./docs/BENCHMARK_REPORT_KO.md">Xeon Benchmark Report (KO)</a>
</p>

---

## Highlights (v1.0.0 — Gen-3 Architecture)

1. **5-Mode Build-Time Cost-Selected Hardware Router**:
   - `DIRECT_SIMD`: Zero-table AVX-512 scan for tiny segment counts (`S <= 32`).
   - `FLAT_AFFINE`: Outlier-trimmed 128-bit `MULX` fixed-point radix router (3 cycles, branchless) with `>98%` 2-hop resolution.
   - `FLAT_LOG`: 5-instruction branchless **Subnormal-Continuous Log-Mantissa Transform** (`_lzcnt_u64`) eliminating heavy-tail bucket collapse on `LogNormal` and `Pareto` workloads.
   - **16-Way `QUANTILE_DIRECT` & `QUANTILE_ZOOM`**: 25.1 KiB L1-pinned `33 × 65 = 2,145`-cell AVX-512 splitter defeating multi-tenant composite dead-bits and adversarial piecewise polynomials.
2. **Streaming Single-Pass Atomic-Step Exact PLA + Q63 `MULX` Predictor**:
   - Exact 128-bit integer slope cones with zero IEEE-754 FP53 drift, guaranteeing 100% parity with `std::lower_bound` even across million-element duplicate plateaus (`uint64_t`, `int64_t`, `uint32_t`, `int32_t`, non-NaN `double`).
3. **2 MiB Transparent HugePages (`MADV_HUGEPAGE`) + Adaptive AVX-512 Leaf Micro-Kernel (`W = 16/32/64`)**:
   - `apex::HugePageBuffer<T>` (C++20) and `apex_search::HugePageVec` (Rust) boost L3/DRAM throughput by up to **+68%** while keeping auxiliary index memory at **0.31% (1.52 MB on a 488 MB DRAM array)**.
4. **3-Stage Ring-Buffered MLP Batch Pipeline & Lock-Free Multi-Core Scaling**:
   - Scales linearly across physical cores up to **119.21 Mops/s** on 4 Xeon cores (`L3_10M`).
5. **3-Tier Algebraic Rank-Decomposed Dynamic LSM Index (`DynamicApexIndex`)**:
   - Supports `insert`, `erase_one` (with L1d in-cache tombstone cancellation), exact dynamic rank `lower_bound` / `upper_bound` / `contains`, MLP `lower_bound_batch`, and `O(N)` 5-way HugePage `compact()`.

---

## Quick Installation

### C++20 Single-Header Drop-In

Copy [`single_include/apex_search_all.hpp`](./single_include/apex_search_all.hpp) into your project:

```cpp
#include "apex_search_all.hpp"

auto hp = apex::HugePageBuffer<uint64_t>::from_vector(sorted_keys);
apex::ApexIndex<uint64_t> idx(hp.span());
size_t pos = idx.lower_bound(target);
idx.lower_bound_batch(queries.data(), queries.size(), out.data());

apex::DynamicApexIndex<uint64_t> dyn(sorted_keys);
dyn.insert(42);
dyn.erase_one(100);
size_t dyn_rank = dyn.lower_bound(42);
dyn.compact();
```

### CMake (`FetchContent` or `find_package`)

```cmake
include(FetchContent)
FetchContent_Declare(
  apex_search
  GIT_REPOSITORY https://github.com/MinaryHub/apex-search.git
  GIT_TAG        v1.0.0
)
FetchContent_MakeAvailable(apex_search)
target_link_libraries(my_app PRIVATE apex_search::apex_search)
```

### Rust 2021 Crate

```toml
[dependencies]
apex_search = { git = "https://github.com/MinaryHub/apex-search.git", tag = "v1.0.0" }
```

---

## Running Demos, Examples & Tests

```bash
# Native CLI guided tour (router trace + live speed race + 3-tier dynamic LSM)
make demo

# Interactive web demo (http://127.0.0.1:8765)
make all && python3 demo/server.py 8765

# C++20 examples & verification
make examples
./build/01_quickstart_static
./build/02_hugepage_multithread
./build/03_dynamic_lsm_htap
./build/04_single_header_minimal
make test && make test_asan

# CMake build & CTest
cmake -S . -B build_cmake -DCMAKE_BUILD_TYPE=Release && cmake --build build_cmake -j && ctest --test-dir build_cmake --output-on-failure

# Rust tests & examples
cd rust
RUSTFLAGS="-C target-cpu=native" cargo test --release
RUSTFLAGS="-C target-cpu=native" cargo run --release --example quickstart
RUSTFLAGS="-C target-cpu=native" cargo run --release --example dynamic_htap
```

---

## Measured Performance (Intel Xeon Platinum 8581C, 4 Physical Cores)

| Regime | Engine | Result | Speedup / Memory vs SOTA |
|---|---|---|---|
| **L2 200K** (`Uniform`, 1T) | **APEX-Search (C++)** | **100.21 Mops/s** (`9.98 ns/op`), `0.02 MB` | **9.5×** vs `std::lower_bound`, **4.1×** vs `PGMIndex` |
| **L3 10M + THP** (`Uniform`, 1T) | **APEX-Search (C++)** | **37.85 Mops/s** (`26.4 ns/op`), `1.20 MB` | **+58.7%** vs 4KB, **1.29×** vs `STree`, **15.1×** vs `std` |
| **L3 10M + THP** (`Uniform`, 4T) | **APEX-Search (C++)** | **119.21 Mops/s** Batch (`3.69×`), **54.88 Mops/s** Stream (`4.00×`) | **1.63×** vs `STree`, **3.58×** vs `PGM`, **12.4×** vs `std` |
| **DRAM 64M (488 MB) + THP** | **APEX-Search (Rust)** | **18.26 Mops/s** (1T) / **52.79 Mops/s** (4T) | **1.52 MB (0.31%)** aux memory (**21.4×** smaller than `STree`) |
| **Dynamic HTAP 90/10** (`N=2M→2.21M`) | **DynamicApexIndex (C++/Rust)** | **4.02 / 4.64 Mops/s** HTAP, **37.7 Mops/s** Batch, `17.7 MB` | **9.3×** Batch vs `DynamicBTree<64>`, **5.7×** less RAM vs `std::multiset` |

## License

[MIT License](./LICENSE) © 2026 MinaryHub
