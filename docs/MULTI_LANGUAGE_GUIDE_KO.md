# APEX-Search `v1.1.0` — 5개 언어 라이브러리 설치 및 1분 사용 가이드

**APEX-Search `v1.1.0`**은 **C++/C99, Rust, Java, C#(.NET), Python** 5개 언어 모두에서 GitHub Release 파일을 다운로드해 **별도 의존성 없이 즉시 가져다 쓸 수 있는 드롭인(Drop-in) 라이브러리**를 제공합니다.

모든 언어 바인딩은 정적 초고속 인덱스(`ApexIndex`)와 실시간 삽입·삭제 동적 인덱스(`DynamicApexIndex`)를 지원하며, 각 언어의 네이티브 C++20/AVX-512/AVX2 엔진이 자동 로드되고 다른 OS/아키텍처에서는 내장 Pure Fallback 엔진으로 무중단 동작합니다.

---

## 릴리즈 다운로드 파일 한눈에 보기 (`v1.1.0`)

| 언어 | 다운로드 파일 | 포함 내용 | 최소 요구사항 |
|---|---|---|---|
| **C++20 (단일 헤더)** | `apex-search-1.1.0-single-header.hpp` | 파일 1개 복사(`#include "apex_search_all.hpp"`)로 정적+동적 전체 엔진 사용 | GCC 11+ / Clang 14+ / MSVC 2022 (`-std=c++20`) |
| **C++20 / C99 SDK** | `apex-search-1.1.0-c-cpp-linux-x86_64.tar.gz` | `libapex_search.so`, `libapex_search.a`, `apex_search_c.h`, C++20 헤더, CMake, `pkg-config`, CLI 데모 | Linux x86_64 (AVX2/AVX-512 자동 최적화) |
| **Rust 2021** | `apex_search-1.1.0.crate` (또는 `cargo add --git`) | 제로-의존성 네이티브 크레이트 + 런타임 AVX-512/AVX2 자동 디스패치 | Rust 1.70+ (Edition 2021) |
| **Java 11+** | `apex-search-1.1.0.jar` / `apex-search-1.1.0-java-sdk.zip` | Linux x86_64 JNI `.so` 내장 + Pure Java 11+ 폴백 + 실행 가능 CLI | JDK 11 이상 (Zero Dependencies) |
| **C# / .NET 8+** | `MinaryHub.ApexSearch.1.1.0.nupkg` / `apex-search-1.1.0-csharp-dotnet.zip` | NuGet 패키지 / `.dll` + `.xml` 문서 + `runtimes/linux-x64/native/libapex_search.so` + Pure Managed 폴백 | .NET 8.0 이상 |
| **Python 3.9+** | `apex_search-1.1.0-py3-none-any.whl` / `apex-search-1.1.0-python-sdist.tar.gz` | PEP 427 Wheel (`libapex_search.so` 내장) + Pure Python 폴백 (`numpy` 불필요) | Python 3.9 이상 |

---

## 1. C++20 & C99

### 설치 방법 A: 단일 헤더 1개 복사 (가장 빠름)
```bash
curl -LO https://github.com/MinaryHub/apex-search/releases/download/v1.1.0/apex-search-1.1.0-single-header.hpp
mv apex-search-1.1.0-single-header.hpp apex_search_all.hpp
```

```cpp
#include "apex_search_all.hpp"
#include <cstdio>
#include <vector>

int main() {
    std::vector<uint64_t> keys = {10, 20, 20, 35, 50, 80, 120};
    apex::ApexIndex<uint64_t> idx(keys);
    std::printf("lb(20)=%zu ub(20)=%zu in=%d\n",
                idx.lower_bound(20), idx.upper_bound(20), idx.contains(35));

    apex::DynamicApexIndex<uint64_t> dyn(keys);
    dyn.insert(25);
    dyn.erase_one(20);
    std::printf("dyn lb(25)=%zu live=%zu\n", dyn.lower_bound(25), dyn.size());
}
```
```bash
g++ -std=c++20 -O3 -march=native -pthread app.cpp -o app && ./app
```

### 설치 방법 B: C99 공유/정적 라이브러리 (`libapex_search.so` / `.a`)
```bash
tar -xzf apex-search-1.1.0-c-cpp-linux-x86_64.tar.gz
cd apex-search-1.1.0-c-cpp-linux-x86_64
gcc -O3 -Iinclude examples/05_c_abi_example.c -Llib -Wl,-rpath,'$ORIGIN/lib' -lapex_search -o c_app
./c_app
```

```c
#include "apex/apex_search_c.h"
#include <stdio.h>

int main(void) {
    uint64_t keys[] = {10, 20, 20, 35, 50};
    apex_index_u64_t* idx = apex_u64_create(keys, 5);
    printf("lb(20)=%zu contains(35)=%d\n",
           apex_u64_lower_bound(idx, 20), apex_u64_contains(idx, 35));
    apex_u64_destroy(idx);
}
```

### 설치 방법 C: CMake (`FetchContent`)
```cmake
include(FetchContent)
FetchContent_Declare(apex_search
  GIT_REPOSITORY https://github.com/MinaryHub/apex-search.git
  GIT_TAG        v1.1.0)
FetchContent_MakeAvailable(apex_search)
target_link_libraries(my_app PRIVATE apex_search::apex_search)
```

---

## 2. Rust (Edition 2021, Zero Dependencies)

`v1.1.0`부터 x86_64에서 `RUSTFLAGS`를 주지 않고 일반 `cargo build --release`만 실행해도 런타임에 AVX-512 / AVX2 SIMD 커널이 자동 활성화됩니다.

### 설치
```bash
cargo add --git https://github.com/MinaryHub/apex-search --tag v1.1.0 apex_search
```
또는 `Cargo.toml`:
```toml
[dependencies]
apex_search = { git = "https://github.com/MinaryHub/apex-search.git", tag = "v1.1.0" }
```

### 사용 예제
```rust
use apex_search::{ApexIndex, HugePageVec};
use apex_search::dynamic::{DynamicApexIndex, DynamicConfig};

fn main() {
    let keys = HugePageVec::from_slice(&[10u64, 20, 20, 35, 50, 80, 120]);
    let idx = ApexIndex::build(&keys);
    assert_eq!(idx.lower_bound(20), 1);
    assert_eq!(idx.upper_bound(20), 3);

    let mut out = vec![0usize; 3];
    idx.upper_bound_batch(&[20, 35, 999], &mut out);

    let mut dyn_idx = DynamicApexIndex::from_sorted(&keys, DynamicConfig::default());
    dyn_idx.insert(25);
    dyn_idx.erase_one(20);
    assert_eq!(dyn_idx.lower_bound(25), 2);
}
```

---

## 3. Java (Java 11+, Self-Contained `.jar`)

`apex-search-1.1.0.jar` 안에 `META-INF/native/linux-x86_64/libapex_search_jni.so`가 내장되어 있어 Linux x86_64에서는 C++20 JNI로 자동 실행되고, macOS/Windows/ARM 등에서는 내장 Pure Java 11+ PLA 엔진으로 자동 폴백됩니다.

### 설치 & 즉시 CLI 셀프 테스트
```bash
curl -LO https://github.com/MinaryHub/apex-search/releases/download/v1.1.0/apex-search-1.1.0.jar
java -jar apex-search-1.1.0.jar
```

### Java 코드 예제 (`try-with-resources`)
```java
import io.minaryhub.apexsearch.ApexIndexLong;
import io.minaryhub.apexsearch.ApexIndexDouble;
import io.minaryhub.apexsearch.DynamicApexIndexLong;

public class Main {
    public static void main(String[] args) {
        long[] keys = {10L, 20L, 20L, 35L, 50L, 80L, 120L};
        try (ApexIndexLong idx = new ApexIndexLong(keys)) {
            int lb = idx.lowerBound(20L);        // 1
            int ub = idx.upperBound(20L);        // 3
            boolean has = idx.contains(35L);     // true
            int[] batch = idx.lowerBoundBatch(new long[]{10L, 20L, 50L});
            System.out.printf("native=%s router=%s lb=%d ub=%d has=%s%n",
                    idx.isNative(), idx.routerName(), lb, ub, has);
        }

        try (DynamicApexIndexLong dyn = new DynamicApexIndexLong(keys)) {
            dyn.insert(25L);
            dyn.eraseOne(20L);
            System.out.println("dynamic lb(25) = " + dyn.lowerBound(25L)); // 2
        }
    }
}
```
```bash
javac -cp apex-search-1.1.0.jar Main.java
java -cp .:apex-search-1.1.0.jar Main
```

---

## 4. C# / .NET 8+ (`.nupkg` & `.dll`)

### 설치 방법 A: 로컬 NuGet 패키지(`.nupkg`) 설치
```bash
mkdir -p ./local-nuget
curl -L -o ./local-nuget/MinaryHub.ApexSearch.1.1.0.nupkg \
  https://github.com/MinaryHub/apex-search/releases/download/v1.1.0/MinaryHub.ApexSearch.1.1.0.nupkg
dotnet add package MinaryHub.ApexSearch --version 1.1.0 --source ./local-nuget
```

### 설치 방법 B: DLL 직접 참조 (`apex-search-1.1.0-csharp-dotnet.zip`)
압축 해제 후 `.csproj`에 `<Reference Include="MinaryHub.ApexSearch.dll" />`을 추가하고 `runtimes/linux-x64/native/libapex_search.so`를 출력 폴더에 함께 둡니다.

### C# 코드 예제 (`using` 패턴)
```csharp
using MinaryHub.ApexSearch;

ulong[] keys = { 10, 20, 20, 35, 50, 80, 120 };
using var idx = new ApexIndexUInt64(keys);
Console.WriteLine($"Native={idx.IsNative}, Router={idx.RouterName}");
Console.WriteLine($"lb(20)={idx.LowerBound(20)}, ub(20)={idx.UpperBound(20)}, in={idx.Contains(35)}");

ulong[] queries = { 10, 20, 50, 999 };
nuint[] outIdx = new nuint[queries.Length];
idx.LowerBoundBatch(queries, outIdx);

using var dyn = new DynamicApexIndexUInt64(keys);
dyn.Insert(25);
dyn.EraseOne(20);
Console.WriteLine($"Dynamic lb(25)={dyn.LowerBound(25)}, live={dyn.Count}");
```

---

## 5. Python 3.9+ (`.whl` Wheel — Zero Dependencies)

`numpy` 등 외부 패키지 없이 `pip install` 한 줄로 설치됩니다. Linux x86_64에서는 Wheel 내부 `apex_search/_lib/libapex_search.so`가 자동 로드되어 C++20 SIMD 속도로 동작하며, `array.array` / `memoryview` / `list` / `numpy.ndarray` 모두 그대로 입력할 수 있습니다.

### 설치 & 셀프 테스트
```bash
pip install https://github.com/MinaryHub/apex-search/releases/download/v1.1.0/apex_search-1.1.0-py3-none-any.whl
python3 -m apex_search
```

### Python 코드 예제
```python
from apex_search import ApexIndex, DynamicApexIndex, is_native_available

print("Native C++20 active:", is_native_available())

keys = [10, 20, 20, 35, 50, 80, 120]
with ApexIndex(keys, dtype="uint64") as idx:
    print(idx.router_name, idx.lower_bound(20), idx.upper_bound(20), idx.contains(35))
    print("batch:", idx.lower_bound_batch([10, 20, 50, 999]))

with DynamicApexIndex(keys, dtype="int64") as dyn:
    dyn.insert(25)
    dyn.erase_one(20)
    print("dynamic lb(25):", dyn.lower_bound(25), "live:", len(dyn))
```

---

## 공통 API 대응표

| 기능 | C++20 | C99 ABI | Rust | Java | C# (.NET) | Python |
|---|---|---|---|---|---|---|
| 정적 인덱스 생성 | `ApexIndex<T>(keys)` | `apex_u64_create(...)` | `ApexIndex::build(&keys)` | `new ApexIndexLong(keys)` | `new ApexIndexUInt64(keys)` | `ApexIndex(keys, dtype="uint64")` |
| Lower Bound | `lower_bound(k)` | `apex_u64_lower_bound` | `lower_bound(k)` | `lowerBound(k)` | `LowerBound(k)` | `lower_bound(k)` |
| Upper Bound | `upper_bound(k)` | `apex_u64_upper_bound` | `upper_bound(k)` | `upperBound(k)` | `UpperBound(k)` | `upper_bound(k)` |
| 존재 여부 | `contains(k)` | `apex_u64_contains` | `contains(k)` | `contains(k)` | `Contains(k)` | `contains(k)` |
| 배치 탐색 | `lower_bound_batch` / `upper_bound_batch` | `apex_u64_lower_bound_batch` / `upper_bound_batch` | `lower_bound_batch` / `upper_bound_batch` | `lowerBoundBatch` / `upperBoundBatch` | `LowerBoundBatch` / `UpperBoundBatch` | `lower_bound_batch` / `upper_bound_batch` |
| 동적 인덱스 | `DynamicApexIndex<T>` | `apex_dyn_u64_*` / `i64` | `DynamicApexIndex` | `DynamicApexIndexLong` | `DynamicApexIndexUInt64` / `Int64` | `DynamicApexIndex` |
| 삽입 / 삭제 / 컴팩션 | `insert` / `erase_one` / `compact` | `*_insert` / `*_erase_one` / `*_compact` | `insert` / `erase_one` / `compact` | `insert` / `eraseOne` / `compact` | `Insert` / `EraseOne` / `Compact` | `insert` / `erase_one` / `compact` |
| Pure 폴백 강제 테스트 | - | - | - | `ApexIndexLong(keys, true)` | `new ApexIndexUInt64(keys, forceManaged: true)` | `ApexIndex(keys, force_pure=True)` |
