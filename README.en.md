<p align="center">
  <img src="./screenshots/app-icon-rounded-512x512.png" alt="APEX-Search App Icon" width="112" height="112" />
</p>

# APEX-Search `v1.1.0`

**Adaptive Piecewise Entropy-Routed Vector Search & 3-Tier Dynamic LSM Engine** — Ready-to-use, zero-dependency drop-in libraries for **C++20 / C99, Rust, Java, C# (.NET 8+), and Python** delivering 100% exact sorted search up to 15× faster than `std::lower_bound`.

[![Version](https://img.shields.io/badge/version-1.1.0-0ea5e9.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![License: MIT](https://img.shields.io/badge/License-MIT-10b981.svg)](LICENSE)
[![C++20 / C99](https://img.shields.io/badge/C%2B%2B20%20%7C%20C99-.hpp%20%2F%20.so%20%2F%20.a-00599C.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Rust 2021](https://img.shields.io/badge/Rust-2021%20.crate-dea584.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Java 11+](https://img.shields.io/badge/Java-11%2B%20.jar%20(JNI)-ED8B00.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![C# .NET 8+](https://img.shields.io/badge/C%23-.NET%208%2B%20.nupkg%20%2F%20.dll-512BD4.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Python 3.9+](https://img.shields.io/badge/Python-3.9%2B%20.whl-3776AB.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)

[한국어 README](./README.md) · [Multi-Language Guide (KO)](./docs/MULTI_LANGUAGE_GUIDE_KO.md) · [Easy Guide (KO)](./docs/EASY_GUIDE_KO.md) · [API Reference (KO)](./docs/API_REFERENCE_KO.md) · [Xeon Benchmark Report (KO)](./docs/BENCHMARK_REPORT_KO.md)

---

## Drop-In Library Downloads (`v1.1.0`)

Download ready-to-use library files directly from [GitHub Release `v1.1.0`](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0):

| Language | Release Assets | Highlights |
|---|---|---|
| **C++20** | `apex-search-1.1.0-single-header.hpp` | Single-file drop-in header (`#include "apex_search_all.hpp"`), AVX-512 / AVX2 / ARM64 NEON |
| **C99 / C++ SDK** | `apex-search-1.1.0-c-cpp-linux-x86_64.tar.gz` | `libapex_search.so`, `libapex_search.a`, `apex_search_c.h`, CMake, `pkg-config`, CLI binaries |
| **Rust 2021** | `apex_search-1.1.0.crate` | Zero-dependency crate with automatic x86_64 runtime AVX-512 / AVX2 dispatch |
| **Java 11+** | `apex-search-1.1.0.jar` · `apex-search-1.1.0-java-sdk.zip` | Bundled Linux x86_64 JNI `.so` + Pure Java 11+ cross-OS fallback + runnable CLI |
| **C# / .NET 8+** | `MinaryHub.ApexSearch.1.1.0.nupkg` · `apex-search-1.1.0-csharp-dotnet.zip` | NuGet `.nupkg` & `.dll` + XML docs + native P/Invoke + Pure Managed .NET fallback |
| **Python 3.9+** | `apex_search-1.1.0-py3-none-any.whl` · `apex-search-1.1.0-python-sdist.tar.gz` | Zero-dep PEP 427 Wheel with bundled `libapex_search.so` + Pure Python fallback |

---

## Quick Start in All 5 Languages

### C++20 Single-Header & C99 ABI
```cpp
#include "apex_search_all.hpp"

auto hp = apex::HugePageBuffer<uint64_t>::from_vector(sorted_keys);
apex::ApexIndex<uint64_t> idx(hp.span());
size_t pos = idx.lower_bound(target);
idx.upper_bound_batch(queries.data(), queries.size(), out.data());

apex::DynamicApexIndex<uint64_t> dyn(sorted_keys);
dyn.insert(42);
dyn.erase_one(100);
size_t dyn_rank = dyn.lower_bound(42);
```

### Rust 2021
```bash
cargo add --git https://github.com/MinaryHub/apex-search --tag v1.1.0 apex_search
```
```rust
use apex_search::{ApexIndex, HugePageVec};
let keys = HugePageVec::from_slice(&[10, 20, 20, 35, 50]);
let idx = ApexIndex::build(&keys);
assert_eq!(idx.lower_bound(20), 1);
```

### Java 11+
```java
try (ApexIndexLong idx = new ApexIndexLong(keys);
     DynamicApexIndexLong dyn = new DynamicApexIndexLong(keys)) {
    int pos = idx.lowerBound(20L);
    dyn.insert(25L);
    dyn.eraseOne(20L);
}
```

### C# / .NET 8+
```csharp
using MinaryHub.ApexSearch;
using var idx = new ApexIndexUInt64(keys);
nuint pos = idx.LowerBound(20);
using var dyn = new DynamicApexIndexUInt64(keys);
dyn.Insert(25);
```

### Python 3.9+
```bash
pip install https://github.com/MinaryHub/apex-search/releases/download/v1.1.0/apex_search-1.1.0-py3-none-any.whl
```
```python
from apex_search import ApexIndex, DynamicApexIndex
with ApexIndex([10, 20, 20, 35, 50], dtype="uint64") as idx:
    pos = idx.lower_bound(20)
```

---

## Highlights (v1.1.0)

1. **Multi-Architecture SIMD Kernels**: Native AVX-512, AVX2, and ARM64 NEON leaf kernels (`lower_bound` and `upper_bound` + `upper_bound_batch`), plus runtime x86_64 AVX-512/AVX2 auto-dispatch in Rust.
2. **5-Mode Build-Time Cost-Selected Router**: `DIRECT_SIMD`, `FLAT_AFFINE`, `FLAT_LOG`, 16-way `QUANTILE_DIRECT`, and `QUANTILE_ZOOM`.
3. **100% Exact Parity**: Atomic-Step Exact PLA + Q63 `MULX` predictor verified against `std::lower_bound` / `std::upper_bound`.
4. **2 MiB Transparent HugePages & Lock-Free Scaling**: Up to **119.21 Mops/s** on 4 Xeon cores (`L3_10M`) with `0.31%` auxiliary memory on 488 MB DRAM arrays.
5. **3-Tier Dynamic LSM (`DynamicApexIndex`)**: Real-time `insert`, `erase_one` (L1d tombstone cancellation), dynamic rank queries, and `O(N)` 5-way HugePage compaction across all 5 languages.

## License

[MIT License](./LICENSE) © 2026–2027 MinaryHub
