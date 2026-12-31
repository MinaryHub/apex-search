<p align="center">
  <img src="./assets/apex-icon.png" alt="APEX-Search 브랜드 아이콘" width="112" height="112" />
</p>

<h1 align="center">APEX-Search <code>v1.0.0</code></h1>

<p align="center">
  <strong>정렬된 대규모 데이터에서 오차 없이 100% 정확한 위치를 최대 15배 빠르게 찾고<br/>실시간 삽입·삭제까지 지원하는 차세대 다형성 라우팅 + AVX-512 벡터 탐색 엔진</strong>
</p>

<p align="center">
  <a href="https://github.com/MinaryHub/apex-search/releases/tag/v1.0.0"><img src="https://img.shields.io/badge/version-1.0.0-0ea5e9.svg" alt="Version 1.0.0" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-10b981.svg" alt="MIT License" /></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20%20Header--Only-00599C.svg" alt="C++20 Header-Only" />
  <img src="https://img.shields.io/badge/Rust-2021%20Zero--Deps-dea584.svg" alt="Rust 2021" />
  <img src="https://img.shields.io/badge/Hardware-AVX--512%20%2B%202MiB%20THP-f59e0b.svg" alt="AVX-512 + 2 MiB THP" />
  <img src="https://img.shields.io/badge/Exactness-100%25%20Parity-22c55e.svg" alt="100% Exact" />
</p>

<p align="center">
  <a href="./README.en.md">English README</a> ·
  <a href="./docs/EASY_GUIDE_KO.md">쉽게 이해하는 원리 가이드</a> ·
  <a href="./docs/API_REFERENCE_KO.md">API 레퍼런스</a> ·
  <a href="./docs/BENCHMARK_REPORT_KO.md">Xeon 실측 분석 리포트</a>
</p>

---

**APEX-Search** (*Adaptive Piecewise Entropy-Routed Vector Search*, Gen-3 아키텍처)는 시계열 DB, 로그 분석기, 금융 오더북, 벡터·컬럼 스토어, 게임·네트워크 라우팅 테이블처럼 **수십만~수억 건의 정렬된 키에서 `lower_bound` / `upper_bound` / `contains` 및 동적 순위 탐색**을 수행하는 시스템을 위해 설계된 **의존성 0(Zero-Dependency) C++20 헤더 온리 & Rust 2021 네이티브 라이브러리**입니다.

---

## 쉽게 이해하는 APEX-Search — 왜 이진 탐색보다 최대 15배 빠르면서 100% 정확할까요?

두꺼운 전화번호부(1,000만 명)에서 특정 이름을 찾는 상황을 떠올려 보세요.

- **고전 이진 탐색 (`std::lower_bound`)**: 매번 책을 정확히 절반씩 **23~27번** 접어가며 뒤적입니다. 매 단계마다 CPU 캐시가 빗나가고(`L2/L3/DRAM Miss`) 분기 예측도 실패해 한 번 찾는데 수백 나노초가 걸립니다.
- **기존 학습 인덱스 (`RadixSpline`, `PGMIndex`)**: 선형 추정으로 점프하지만, 한쪽에 데이터가 쏠린 **파레토(Pareto) 분포**나 고객 ID가 섞인 **멀티테넌트 복합 키**에서는 기수 테이블이 붕괴하거나 부동소수점(`double` 53비트) 정밀도 오차로 보정 스캔이 폭발합니다.

**APEX-Search `v1.0.0`**은 아래 **4가지 핵심 비결**을 하드웨어와 수학적으로 결합해 **단 1건의 오차도 없는 100% 정확한 결과**를 압도적인 속도로 계산합니다.

### 1. 데이터 지형에 맞는 맞춤 지도 자동 선택 (`5-Mode Polymorphic Router`)
빌드 시 데이터 분포를 분석해 가장 유리한 하드웨어 지도를 자동으로 고릅니다.
- **균등 데이터 (`FLAT_AFFINE`)**: 나눗셈 없는 128비트 정수 곱셈(`MULX`, 3사이클)으로 98% 이상을 2-홉에 직행합니다.
- **초편중 꼬리 데이터 (`FLAT_LOG`)**: `64-옥타브` 전체를 빈틈없이 펼치는 5명령어 분기 없는 `_lzcnt_u64` 로그 눈금으로 파레토/로그정규 분포 붕괴를 원천 차단합니다.
- **복합 키·적대적 데이터 (`16-Way QUANTILE_DIRECT`)**: L1 캐시(48 KiB) 안에 통째로 고정되는 **25.1 KiB 2단계 분위수 분할기(`33 × 65 = 2,145`셀)**로, 중간 빈 비트(Dead Bits)가 있어도 AVX-512 비교 2번 만에 목표 구간을 정확히 격리합니다.

### 2. 오차 ±16~32칸 절대 보장의 정수 직선 점프 (`Atomic-Step Exact PLA + Q63 MULX`)
각 구간을 64비트 정수 고정소수점(`Q63`) 기울기로 모델링하고 빌드 시점에 모든 경계 오차를 128비트 정수로 전수 검증합니다. 덕분에 중복 키가 백만 개 이어지는 계단 분포에서도 **부동소수점 오차 없이** 목표 바로 앞 창(Window)에 100% 착지합니다.

### 3. `if` 분기 없는 32~64칸 동시 벡터 스캔 (`One-Shot AVX-512` + `2 MiB THP`)
착지한 창에서는 이진 탐색 대신 **512비트 벡터 레지스터(AVX-512)**로 32~64개 숫자를 동시에 비교하고 `popcnt`로 정확한 `lower_bound`를 단번에 구합니다. 대형 배열은 `2 MiB Transparent HugePages`로 묶어 페이지 워크(TLB Miss)까지 제거해 처리량을 **최대 +68%** 끌어올립니다.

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

## 내 프로젝트에는 어떤 엔진을 쓰면 될까요?

| 워크로드 유형 | 추천 클래스 (C++20 / Rust) | 특징 및 장점 |
|---|---|---|
| **읽기 위주 정렬 배열** (`< 100 MB` L2/L3) | `apex::ApexIndex<T>` / `apex_search::ApexIndex` | Zero-Copy, 추가 메모리 0.3~1.9%, L2에서 **100.21 Mops/s** |
| **초대형 정렬 데이터 & 멀티스레드 조회** (`>= 10 MB` L3/DRAM) | `apex::HugePageBuffer<T>` + `ApexIndex<T>` / `HugePageVec` | 2 MiB THP 자동 매핑(+68%), 락프리 4코어 **119.21 Mops/s** |
| **실시간 삽입·삭제 + 동적 순위 조회 (HTAP)** | `apex::DynamicApexIndex<T>` / `dynamic::DynamicApexIndex` | L1d 툼스톤 즉시 상쇄, B+Tree 대비 배치 순위 **9.3×**, RAM **5.7×** 절감 |

---

## 설치 및 빠른 시작 (개발자 가이드)

### 방법 A — C++20 단일 헤더 1개 복사 (가장 빠른 도입)

[GitHub Release](https://github.com/MinaryHub/apex-search/releases/tag/v1.0.0)에서 `apex-search-1.0.0-single-header.hpp` 또는 저장소의 [`single_include/apex_search_all.hpp`](./single_include/apex_search_all.hpp) 파일 1개만 프로젝트에 복사하면 바로 사용할 수 있습니다.

```cpp
#include "apex_search_all.hpp"
#include <cstdio>
#include <vector>

int main() {
    std::vector<uint64_t> keys = {10, 20, 20, 35, 50, 80, 120};
    // 1. 정적 초고속 인덱스 (uint64_t, int64_t, uint32_t, int32_t, double 지원)
    apex::ApexIndex<uint64_t> idx(keys);
    size_t pos = idx.lower_bound(20);  // -> 1 (100% std::lower_bound 동일)

    // 2. 실시간 삽입·삭제 동적 인덱스
    apex::DynamicApexIndex<uint64_t> dyn(keys);
    dyn.insert(25);
    dyn.erase_one(20);
    std::printf("static=%zu, dynamic_lb(25)=%zu, live=%zu\n",
                pos, dyn.lower_bound(25), dyn.size());
}
```

```bash
g++ -std=c++20 -O3 -march=native -pthread -Isingle_include app.cpp -o app && ./app
```

### 방법 B — CMake (`FetchContent` / `add_subdirectory` / `find_package`)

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

또는 로컬 빌드 및 시스템 설치:

```bash
cmake -S . -B build_cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_cmake -j
ctest --test-dir build_cmake --output-on-failure
# sudo cmake --install build_cmake   # 이후 find_package(apex_search 1.0 REQUIRED) 사용 가능
```

### 방법 C — Rust 2021 크레이트 (의존성 0)

`Cargo.toml`에 Git 의존성을 추가합니다:

```toml
[dependencies]
apex_search = { git = "https://github.com/MinaryHub/apex-search.git", tag = "v1.0.0" }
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

```bash
cd rust
RUSTFLAGS="-C target-cpu=native" cargo test --release
```

---

## 예제 파일 & 데모 프로그램 실행하기

### 1. 인터랙티브 네이티브 CLI 데모 (내 CPU에서 즉시 속도·트레이스 체험)

```bash
make demo
# 또는 특정 분포 지정 실행:
./build/apex_cli_demo --dist Pareto --n 2000000
```

### 2. 인터랙티브 웹 데모 서버 (실시간 C++20 Xeon 프로브 연동)

```bash
make all
python3 demo/server.py 8765
# 브라우저에서 http://127.0.0.1:8765 접속
```
> 별도 서버 없이 바로 열고 싶다면 릴리즈에 포함된 오프라인 단일 파일 `apex-search-1.0.0-web-demo.html`을 브라우저로 열기만 하면 됩니다.

### 3. 개발자 예제 파일 실행 (C++20 4종 · Rust 2종)

| 예제 파일 | 내용 | 실행 명령 |
|---|---|---|
| [`examples/01_quickstart_static.cpp`](./examples/01_quickstart_static.cpp) | `uint64_t` · `int64_t` · `double` 정적 탐색, 배치, 트레이스 | `make examples && ./build/01_quickstart_static` |
| [`examples/02_hugepage_multithread.cpp`](./examples/02_hugepage_multithread.cpp) | 2 MiB `HugePageBuffer` + 락프리 멀티스레드 배치 탐색 | `./build/02_hugepage_multithread` |
| [`examples/03_dynamic_lsm_htap.cpp`](./examples/03_dynamic_lsm_htap.cpp) | 3-계층 `DynamicApexIndex` 삽입·삭제·L0 상쇄·5-Way 컴팩션 | `./build/03_dynamic_lsm_htap` |
| [`examples/04_single_header_minimal.cpp`](./examples/04_single_header_minimal.cpp) | 단일 헤더 `single_include/apex_search_all.hpp` 최소 연동 | `./build/04_single_header_minimal` |
| [`rust/examples/quickstart.rs`](./rust/examples/quickstart.rs) | Rust `HugePageVec` + `ApexIndex` 정적 & 배치 탐색 | `cd rust && RUSTFLAGS="-C target-cpu=native" cargo run --release --example quickstart` |
| [`rust/examples/dynamic_htap.rs`](./rust/examples/dynamic_htap.rs) | Rust 3-계층 `DynamicApexIndex` 동적 순위 & 컴팩션 | `cd rust && RUSTFLAGS="-C target-cpu=native" cargo run --release --example dynamic_htap` |

### 4. 전체 정확성·ASan·SOTA 벤치마크 재현

```bash
make test_asan                             # AddressSanitizer + UBSan 정적·THP·동적 퍼즈 검증
make test                                  # -O3 -march=native 100% 패리티 테스트
make bench && ./build/bench_apex           # 8개 SOTA 알고리즘 × 16개 분포 (L2/L3/DRAM)
make bench_ext && ./build/bench_extensions # 2 MiB THP A/B, 1→2→4코어 확장성, 동적 HTAP 비교
```

---

## Intel Xeon Platinum 8581C 실측 성능 요약

> 측정 환경: Intel Xeon Platinum 8581C (Emerald Rapids, 4 물리 코어, AVX-512, L1d 48 KiB, L2 2 MiB/코어, L3 260 MiB, Linux 2 MiB THP), `g++ 13.3.0 -O3 -march=native`, `rustc 1.100.0`, 전 항목 `std::lower_bound` 대비 **100% Exact Parity 검증 완료**.

| 실험 구간 | 엔진 | 핵심 실측 결과 | 주요 SOTA 대비 우위 |
|---|---|---|---|
| **L2 200K** (`Uniform`, 1코어) | **APEX-Search (C++20)** | **100.21 Mops/s** (`9.98 ns/op`), `0.02 MB` | `std::lower_bound` 대비 **9.5×**, `PGMIndex` 대비 **4.1×** |
| **L3 10M + 2 MiB THP** (`Uniform`, 1코어) | **APEX-Search (C++20)** | **37.85 Mops/s** (`26.4 ns/op`), `1.20 MB` | 4KB 대비 **+58.7%**, `STree` **1.29×**, `PGM` **4.46×**, `std` **15.1×** |
| **L3 10M + 2 MiB THP** (`LogNormal`, 1코어) | **APEX-Search (Rust)** | **37.72 Mops/s** (`26.5 ns/op`), 직렬 `295.1 ns` | 4KB `Vec` 대비 **+45.0%** |
| **L3 10M + 2 MiB THP** (`Uniform`, **4코어**) | **APEX-Search (C++20)** | **119.21 Mops/s** 배치 (`3.69×`), **54.88 Mops/s** 스트림 (`4.00×`) | 4코어 `STree` **1.63×**, `PGM` **3.58×**, `std` **12.4×** |
| **DRAM 64M (488 MB) + THP** (1코어 / 4코어) | **APEX-Search (Rust)** | **18.26 Mops/s** (+67.7%) / **52.79 Mops/s** (`4.49×`) | 보조 인덱스 단 **1.52 MB (0.31%)** (`STree` 대비 **21.4×** 소형) |
| **동적 HTAP 90/10** (`N=200만→221만`, `LogNormal`) | **DynamicApexIndex (C++/Rust)** | **4.02 / 4.64 Mops/s** HTAP, **35.9~37.7 Mops/s** 배치, `17.7 MB` | `DynamicBTree<64>` 대비 배치 **9.3×**, `std::multiset` 대비 RAM **5.7×** 절감 |

---

## 저장소 디렉터리 구조

```text
apex-search/
├── VERSION                          # 시맨틱 버전 (1.0.0)
├── LICENSE                          # MIT License
├── CHANGELOG.md                     # 버전별 변경 이력
├── CMakeLists.txt                   # 모던 CMake 패키지 (FetchContent / find_package / CTest)
├── Makefile                         # 원커맨드 빌드·테스트·예제·데모·벤치마크
├── include/apex/
│   ├── apex_search.hpp              # C++20 헤더 온리 APEX-Search 코어 + HugePageBuffer<T>
│   └── dynamic_apex.hpp             # 3-계층 DynamicApexIndex<T> + L1d SimdSortedBuffer
├── single_include/
│   └── apex_search_all.hpp          # 파일 1개 복사 즉시 사용 가능한 통합 단일 헤더
├── cmake/
│   └── apex_searchConfig.cmake.in   # find_package(apex_search) 설정 템플릿
├── examples/                        # C++20 개발자 예제 4종 (01..04)
├── demo/
│   ├── apex_cli_demo.cpp            # 네이티브 C++20 인터랙티브 CLI 데모
│   ├── server.py                    # 의존성 0 웹 데모 서버 (C++20 /api/probe 연동)
│   └── {index.html,styles.css,app.js}
├── rust/
│   ├── Cargo.toml                   # Rust 2021 제로-의존성 크레이트 (v1.0.0)
│   ├── src/{lib.rs,dynamic.rs}      # 네이티브 Rust AVX-512 + HugePageVec + DynamicApexIndex
│   ├── src/bin/                     # Rust 벤치마크 바이너리
│   └── examples/                    # Rust 개발자 예제 2종 (quickstart, dynamic_htap)
├── tests/test_correctness.cpp       # 정적·THP·동적 무작위 퍼즈 100% 패리티 테스트
├── benchmarks/                      # 8개 SOTA 베이스라인 + 8종 분포 생성기 + apex_probe
├── results/                         # Intel Xeon 8581C 실측 JSON 데이터셋
├── docs/                            # 쉬운 원리 가이드, API 레퍼런스, 심층 벤치마크 리포트
├── assets/                          # 브랜드 아이콘(PNG/SVG) 및 실측 데모 스크린샷 3종
└── scripts/                         # 단일 헤더 생성 및 릴리즈 번들 빌더
```

---

## 라이선스

[MIT License](./LICENSE) © 2026 [MinaryHub](https://github.com/MinaryHub)
