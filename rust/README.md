<p align="center">
  <img src="./screenshots/app-icon-rounded-512x512.png" alt="APEX-Search 앱 아이콘" width="112" height="112" />
</p>

# APEX-Search `v1.1.0`

**정렬된 대규모 데이터에서 오차 없이 100% 정확한 위치를 최대 15배 빠르게 찾고, 실시간 삽입·삭제까지 지원하는 차세대 다형성 라우팅 + SIMD 벡터 탐색 라이브러리 (C++ · Rust · Java · C# · Python)**

[![Version](https://img.shields.io/badge/version-1.1.0-0ea5e9.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![License: MIT](https://img.shields.io/badge/License-MIT-10b981.svg)](LICENSE)
[![C++20 / C99](https://img.shields.io/badge/C%2B%2B20%20%7C%20C99-.hpp%20%2F%20.so%20%2F%20.a-00599C.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Rust 2021](https://img.shields.io/badge/Rust-2021%20.crate-dea584.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Java 11+](https://img.shields.io/badge/Java-11%2B%20.jar%20(JNI)-ED8B00.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![C# .NET 8+](https://img.shields.io/badge/C%23-.NET%208%2B%20.nupkg%20%2F%20.dll-512BD4.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Python 3.9+](https://img.shields.io/badge/Python-3.9%2B%20.whl-3776AB.svg)](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)
[![Exactness](https://img.shields.io/badge/Exactness-100%25%20Parity-22c55e.svg)]()

[English README](./README.en.md) · [**5개 언어 라이브러리 가이드**](./docs/MULTI_LANGUAGE_GUIDE_KO.md) · [쉽게 이해하는 원리 가이드](./docs/EASY_GUIDE_KO.md) · [API 레퍼런스](./docs/API_REFERENCE_KO.md) · [Xeon 실측 분석 리포트](./docs/BENCHMARK_REPORT_KO.md)

---

**APEX-Search** (*Adaptive Piecewise Entropy-Routed Vector Search*, Gen-3+ 아키텍처)는 시계열 DB, 로그 분석기, 금융 오더북, 벡터·컬럼 스토어, 게임·네트워크 라우팅 테이블처럼 **수십만~수억 건의 정렬된 키에서 `lower_bound` / `upper_bound` / `contains` 및 동적 순위 탐색**을 수행하는 시스템을 위해 설계된 **의존성 0(Zero-Dependency) 멀티-언어 네이티브 라이브러리**입니다.

`v1.1.0`에서는 **C++/C99, Rust, Java, C#(.NET), Python** 5개 언어용 **즉시 다운로드·드롭인 라이브러리 파일**과 **AVX-512 / AVX2 / ARM64 NEON** 멀티-아키텍처 SIMD 커널을 함께 제공합니다.

---

## 언어별 라이브러리 파일 다운로드 & 1분 사용법 (C++ · Rust · Java · C# · Python)

[GitHub Release `v1.1.0`](https://github.com/MinaryHub/apex-search/releases/tag/v1.1.0)에서 내 프로젝트 언어에 맞는 라이브러리 파일 1개만 내려받아 바로 사용할 수 있습니다.

| 언어 | 바로 가져다 쓰는 배포 파일 (`v1.1.0`) | 특징 |
|---|---|---|
| **C++20** | `apex-search-1.1.0-single-header.hpp` | 파일 1개 복사(`#include "apex_search_all.hpp"`), 헤더 온리, AVX-512/AVX2/NEON |
| **C99 / C++ SDK** | `apex-search-1.1.0-c-cpp-linux-x86_64.tar.gz` | `libapex_search.so` + `.a` + `apex_search_c.h` + CMake + `pkg-config` + CLI |
| **Rust 2021** | `apex_search-1.1.0.crate` | 제로-의존성 크레이트 + 런타임 AVX-512/AVX2 자동 디스패치 |
| **Java 11+** | `apex-search-1.1.0.jar` · `apex-search-1.1.0-java-sdk.zip` | Linux x86_64 JNI `.so` 내장 + Pure Java 11+ 크로스-OS 폴백 + `java -jar` CLI |
| **C# (.NET 8+)** | `MinaryHub.ApexSearch.1.1.0.nupkg` · `apex-search-1.1.0-csharp-dotnet.zip` | NuGet / `.dll` + `.xml` 문서 + `libapex_search.so` P/Invoke + Pure Managed 폴백 |
| **Python 3.9+** | `apex_search-1.1.0-py3-none-any.whl` · `apex-search-1.1.0-python-sdist.tar.gz` | `pip install` 1줄 설치, `libapex_search.so` 내장 + Pure Python 폴백 (`numpy` 불필요) |

> 각 언어별 전체 API 표와 상세 예제는 [`docs/MULTI_LANGUAGE_GUIDE_KO.md`](./docs/MULTI_LANGUAGE_GUIDE_KO.md)를 참고하세요.

### 1) C++20 (단일 헤더 1개 복사) / C99 (`.so` · `.a`)
```cpp
#include "apex_search_all.hpp"

std::vector<uint64_t> keys = {10, 20, 20, 35, 50, 80, 120};
apex::ApexIndex<uint64_t> idx(keys);
size_t pos = idx.lower_bound(20);  // -> 1 (100% std::lower_bound 동일)

apex::DynamicApexIndex<uint64_t> dyn(keys);
dyn.insert(25);
dyn.erase_one(20);
size_t dpos = dyn.lower_bound(25); // -> 2
```
```bash
g++ -std=c++20 -O3 -march=native -pthread -Isingle_include app.cpp -o app && ./app
# 또는 C99 ABI 링크:
gcc -O3 -Iinclude examples/05_c_abi_example.c -Lbuild -Wl,-rpath,'$ORIGIN/build' -lapex_search -o c_app
```

### 2) Rust 2021 (의존성 0, 런타임 SIMD 자동 디스패치)
```bash
cargo add --git https://github.com/MinaryHub/apex-search --tag v1.1.0 apex_search
```
```rust
use apex_search::{ApexIndex, HugePageVec};
use apex_search::dynamic::{DynamicApexIndex, DynamicConfig};

let keys = HugePageVec::from_slice(&[10, 20, 20, 35, 50, 80, 120]);
let idx = ApexIndex::build(&keys);
assert_eq!(idx.lower_bound(20), 1);

let mut dyn_idx = DynamicApexIndex::from_sorted(&keys, DynamicConfig::default());
dyn_idx.insert(25);
dyn_idx.erase_one(20);
assert_eq!(dyn_idx.lower_bound(25), 2);
```

### 3) Java 11+ (`.jar` — JNI + Pure Java 자동 폴백)
```bash
java -jar apex-search-1.1.0.jar   # 내장 JNI + Pure Java 셀프 테스트 즉시 실행
```
```java
import io.minaryhub.apexsearch.*;

long[] keys = {10L, 20L, 20L, 35L, 50L, 80L, 120L};
try (ApexIndexLong idx = new ApexIndexLong(keys);
     DynamicApexIndexLong dyn = new DynamicApexIndexLong(keys)) {
    int pos = idx.lowerBound(20L);  // 1
    dyn.insert(25L);
    dyn.eraseOne(20L);
    int dpos = dyn.lowerBound(25L); // 2
}
```

### 4) C# / .NET 8+ (`.nupkg` / `.dll` — P/Invoke + Pure Managed 자동 폴백)
```bash
dotnet add package MinaryHub.ApexSearch --version 1.1.0 --source ./local-nuget
```
```csharp
using MinaryHub.ApexSearch;

ulong[] keys = { 10, 20, 20, 35, 50, 80, 120 };
using var idx = new ApexIndexUInt64(keys);
nuint pos = idx.LowerBound(20);   // 1

using var dyn = new DynamicApexIndexUInt64(keys);
dyn.Insert(25);
dyn.EraseOne(20);
nuint dpos = dyn.LowerBound(25);  // 2
```

### 5) Python 3.9+ (`.whl` — `ctypes` 네이티브 C++20 + Pure Python 자동 폴백)
```bash
pip install https://github.com/MinaryHub/apex-search/releases/download/v1.1.0/apex_search-1.1.0-py3-none-any.whl
python3 -m apex_search
```
```python
from apex_search import ApexIndex, DynamicApexIndex

keys = [10, 20, 20, 35, 50, 80, 120]
with ApexIndex(keys, dtype="uint64") as idx:
    pos = idx.lower_bound(20)     # 1
    batch = idx.lower_bound_batch([10, 20, 50])

with DynamicApexIndex(keys, dtype="int64") as dyn:
    dyn.insert(25)
    dyn.erase_one(20)
    dpos = dyn.lower_bound(25)    # 2
```

---

## 쉽게 이해하는 APEX-Search — 왜 이진 탐색보다 최대 15배 빠르면서 100% 정확할까요?

두꺼운 전화번호부(1,000만 명)에서 특정 이름을 찾는 상황을 떠올려 보세요.

- **고전 이진 탐색 (`std::lower_bound`)**: 매번 책을 정확히 절반씩 **23~27번** 접어가며 뒤적입니다. 매 단계마다 CPU 캐시가 빗나가고(`L2/L3/DRAM Miss`) 분기 예측도 실패해 한 번 찾는데 수백 나노초가 걸립니다.
- **기존 학습 인덱스 (`RadixSpline`, `PGMIndex`)**: 선형 추정으로 점프하지만, 한쪽에 데이터가 쏠린 **파레토(Pareto) 분포**나 고객 ID가 섞인 **멀티테넌트 복합 키**에서는 기수 테이블이 붕괴하거나 부동소수점(`double` 53비트) 정밀도 오차로 보정 스캔이 폭발합니다.

**APEX-Search `v1.1.0`**은 아래 **4가지 핵심 비결**을 하드웨어와 수학적으로 결합해 **단 1건의 오차도 없는 100% 정확한 결과**를 압도적인 속도로 계산합니다.

### 1. 데이터 지형에 맞는 맞춤 지도 자동 선택 (`5-Mode Polymorphic Router`)
빌드 시 데이터 분포를 분석해 가장 유리한 하드웨어 지도를 자동으로 고릅니다.
- **균등 데이터 (`FLAT_AFFINE`)**: 나눗셈 없는 128비트 정수 곱셈(`MULX`, 3사이클)으로 98% 이상을 2-홉에 직행합니다.
- **초편중 꼬리 데이터 (`FLAT_LOG`)**: `64-옥타브` 전체를 빈틈없이 펼치는 5명령어 분기 없는 `_lzcnt_u64` 로그 눈금으로 파레토/로그정규 분포 붕괴를 원천 차단합니다.
- **복합 키·적대적 데이터 (`16-Way QUANTILE_DIRECT`)**: L1 캐시(48 KiB) 안에 통째로 고정되는 **25.1 KiB 2단계 분위수 분할기(`33 × 65 = 2,145`셀)**로, 중간 빈 비트(Dead Bits)가 있어도 SIMD 비교 2번 만에 목표 구간을 정확히 격리합니다.

### 2. 오차 ±16~32칸 절대 보장의 정수 직선 점프 (`Atomic-Step Exact PLA + Q63 MULX`)
각 구간을 64비트 정수 고정소수점(`Q63`) 기울기로 모델링하고 빌드 시점에 모든 경계 오차를 128비트 정수로 전수 검증합니다. 덕분에 중복 키가 백만 개 이어지는 계단 분포에서도 **부동소수점 오차 없이** 목표 바로 앞 창(Window)에 100% 착지합니다.

### 3. `if` 분기 없는 32~64칸 동시 벡터 스캔 (`AVX-512 / AVX2 / ARM64 NEON` + `2 MiB THP`)
착지한 창에서는 이진 탐색 대신 **AVX-512 / AVX2 / ARM64 NEON 벡터 커널**로 32~64개 숫자를 동시에 비교하고 `popcnt`로 정확한 `lower_bound` 및 `upper_bound`를 단번에 구합니다. 대형 배열은 `2 MiB Transparent HugePages`로 묶어 페이지 워크(TLB Miss)까지 제거해 처리량을 **최대 +68%** 끌어올립니다.

### 4. 실시간 삽입·삭제도 100% 정확한 3-계층 대수 순위 공식 (`DynamicApexIndex`)
실시간으로 데이터가 추가·삭제되어도 거대한 배열을 매번 밀어내지 않습니다. L1 캐시에 상주하는 초소형 SIMD 버퍼(`L0_Add`, `L0_Del`)가 최근 삽입·삭제를 즉시 상쇄하고, 동적 순위는 단순한 덧셈·뺄셈 공식으로 계산합니다.

$$\text{lower\_bound}(M, k) = \big(\text{lb}(L_2, k) + \text{lb}(L_{1,\text{add}}, k) + \text{lb}(L_{0,\text{add}}, k)\big) - \big(\text{lb}(L_{1,\text{del}}, k) + \text{lb}(L_{0,\text{del}}, k)\big)$$

> 더 자세한 도식과 비유는 [`docs/EASY_GUIDE_KO.md`](./docs/EASY_GUIDE_KO.md)에서 3분 만에 확인하실 수 있습니다.

---

## 데모 스크린샷 미리보기 (`assets/screenshots/`)

| 1. 눈으로 보는 탐색 레이스 (`std::lower_bound` vs `RadixSpline` vs `APEX-Search`) | 2. 3-계층 동적 인덱스 플레이그라운드 & Intel Xeon C++20 실측 트레이스 |
| :---: | :---: |
| ![눈으로 보는 탐색 레이스](./assets/screenshots/demo_race.png) | ![동적 인덱스 및 실시간 Xeon C++20 엔진](./assets/screenshots/demo_live_engine.png) |

<p align="center">
  <strong>3. 실측 하드웨어 벤치마크 탐색기 (Intel Xeon Platinum 8581C · 8종 SOTA 알고리즘 · THP · 멀티코어 · 동적 HTAP)</strong><br/>
  <img src="./assets/screenshots/demo_benchmarks.png" alt="실측 하드웨어 벤치마크 탐색기" width="90%" />
</p>

---

## 로컬 전체 빌드·테스트 & 데모 실행

```bash
# 5개 언어 전체 빌드 + 정확성 검증 원커맨드
make all_langs

# 개별 언어 빌드/테스트
make all && make test && make test_asan     # C++20 + C99 (.so/.a) + ASan/UBSan
cd rust && cargo test --release             # Rust 2021 (런타임 SIMD 자동 감지)
bash scripts/build_java.sh                  # Java 11+ JAR + JNI + Pure Java 테스트
bash scripts/build_csharp.sh                # C# .NET 8+ .nupkg + .dll + P/Invoke 테스트
PYTHONPATH=python python3 -m unittest discover -s python/tests -v  # Python 테스트

# 인터랙티브 CLI & 웹 데모
make demo                                   # 네이티브 CLI 데모
python3 demo/server.py 8765                 # 인터랙티브 웹 데모 서버
```
> 별도 서버 없이 바로 열고 싶다면 릴리즈의 오프라인 단일 파일 `apex-search-1.1.0-web-demo.html`을 브라우저로 열기만 하면 됩니다.

---

## Intel Xeon Platinum 8581C 실측 성능 요약

> 측정 환경: Intel Xeon Platinum 8581C (Emerald Rapids, 4 물리 코어, AVX-512, L1d 48 KiB, L2 2 MiB/코어, L3 260 MiB, Linux 2 MiB THP), `g++ 13.3.0`, `rustc 1.100.0`, OpenJDK 21, .NET 8/10, Python 3.12 — 전 항목 `std::lower_bound` 대비 **100% Exact Parity 검증 완료**.

| 실험 구간 | 엔진 | 핵심 실측 결과 | 주요 SOTA 대비 우위 |
|---|---|---|---|
| **L2 200K** (`Uniform`, 1코어) | **APEX-Search (C++20)** | **100.21 Mops/s** (`9.98 ns/op`), `0.02 MB` | `std::lower_bound` 대비 **9.5×**, `PGMIndex` 대비 **4.1×** |
| **L3 10M + 2 MiB THP** (`Uniform`, 1코어) | **APEX-Search (C++20)** | **37.85 Mops/s** (`26.4 ns/op`), `1.20 MB` | 4KB 대비 **+58.7%**, `STree` **1.29×**, `PGM` **4.46×**, `std` **15.1×** |
| **L3 10M + 2 MiB THP** (`Uniform`, **4코어**) | **APEX-Search (C++20)** | **119.21 Mops/s** 배치 (`3.69×`), **54.88 Mops/s** 스트림 (`4.00×`) | 4코어 `STree` **1.63×**, `PGM` **3.58×**, `std` **12.4×** |
| **DRAM 64M (488 MB) + THP** (1코어 / 4코어) | **APEX-Search (Rust)** | **18.26 Mops/s** (+67.7%) / **52.79 Mops/s** (`4.49×`) | 보조 인덱스 단 **1.52 MB (0.31%)** (`STree` 대비 **21.4×** 소형) |
| **동적 HTAP 90/10** (`N=200만→221만`) | **DynamicApexIndex (C++/Rust)** | **4.02 / 4.64 Mops/s** HTAP, **35.9~37.7 Mops/s** 배치, `17.7 MB` | `DynamicBTree<64>` 대비 배치 **9.3×**, `std::multiset` 대비 RAM **5.7×** 절감 |
| **멀티 언어 배치 조회** (`N=500K`, 1코어) | **Java JNI / C# P/Invoke / Python `ctypes`** | **28.54 Mops/s** (Java) / **25.50 Mops/s** (C#) / **5.91 Mops/s** (Python) | 각 언어 표준 `Arrays.binarySearch` / `Array.BinarySearch` / `bisect_left` 대비 압도적 처리량 |

---

## 저장소 디렉터리 구조

```text
apex-search/
├── VERSION                          # 시맨틱 버전 (1.1.0)
├── LICENSE / CHANGELOG.md           # MIT License & 변경 이력
├── CMakeLists.txt / Makefile        # C++20/C99 + 5개 언어 통합 빌드
├── pyproject.toml                   # Python 3.9+ 패키지 메타데이터
├── include/apex/
│   ├── apex_search.hpp              # C++20 헤더 온리 코어 (AVX-512 / AVX2 / NEON)
│   ├── dynamic_apex.hpp             # 3-계층 DynamicApexIndex<T>
│   └── apex_search_c.h              # C99 Stable FFI ABI 헤더
├── src/apex_search_c.cpp            # C99 공유/정적 라이브러리 구현
├── single_include/apex_search_all.hpp # 파일 1개 복사 통합 단일 헤더
├── rust/                            # Rust 2021 제로-의존성 크레이트 (.crate)
├── java/                            # Java 11+ 라이브러리 + JNI C++20 브리지 (.jar)
├── csharp/                          # C# .NET 8+ NuGet 라이브러리 + P/Invoke (.nupkg / .dll)
├── python/                          # Python 3.9+ 패키지 + ctypes 브리지 (.whl)
├── examples/                        # C++20 / C99 개발자 예제 5종 (01..05)
├── demo/                            # CLI 데모 + 의존성 0 웹 데모 서버
├── tests/ & benchmarks/ & results/  # 정확성 퍼즈 테스트, SOTA 벤치마크, 실측 JSON
├── docs/                            # 5개 언어 가이드, 쉬운 원리 가이드, API 레퍼런스, 리포트
└── scripts/                         # 단일 헤더, Java/C# 빌더, 11종 릴리즈 자산 빌더
```

---

## 라이선스

[MIT License](./LICENSE) © 2026–2027 [MinaryHub](https://github.com/MinaryHub)
