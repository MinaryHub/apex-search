# APEX-Search `v1.0.0` API 레퍼런스 (C++20 & Rust)

---

## 1. C++20 API (`namespace apex`)

### 헤더 포함 방법
- **모듈형 헤더**: `#include "apex/apex_search.hpp"` (정적 엔진 + `HugePageBuffer`), `#include "apex/dynamic_apex.hpp"` (동적 엔진 포함)
- **단일 헤더**: `#include "apex_search_all.hpp"` (`single_include/` 경로, 정적 + 동적 전체 포함)

### 버전 매크로 및 상수
```cpp
#define APEX_SEARCH_VERSION_MAJOR 1
#define APEX_SEARCH_VERSION_MINOR 0
#define APEX_SEARCH_VERSION_PATCH 0
#define APEX_SEARCH_VERSION "1.0.0"

apex::kVersion // constexpr const char* = "1.0.0"
```

### 지원 키 타입 (`KeyTraits<T>`)
`uint64_t`, `int64_t`, `uint32_t`, `int32_t`, `double` (비-NaN IEEE-754 부동소수점, `-0.0 == +0.0` 정규화 포함).

---

### `apex::HugePageBuffer<T>`
대형 정렬 배열(`>= 512 KiB`)을 Linux에서 2 MiB 정렬 + `madvise(MADV_HUGEPAGE)`로 동기 할당하는 RAII 컨테이너입니다.

| 메서드 | 설명 |
|---|---|
| `HugePageBuffer(size_t count)` | `count`개 원소를 2 MiB 정렬(비-Linux/소형은 64B 정렬)로 할당 |
| `static from_span(std::span<const T>)` | 기존 정렬 구간을 2 MiB HugePage 버퍼로 복사 생성 |
| `static from_vector(const std::vector<T>&)` | `std::vector<T>`를 HugePage 버퍼로 복사 생성 |
| `data()`, `size()`, `bytes()`, `empty()` | 원시 포인터 및 크기 조회 |
| `span()` | `std::span<const T>` 반환 (`ApexIndex` 생성자에 바로 전달) |

---

### `apex::BuildConfig` & `apex::RouterMode`
```cpp
enum class RouterMode : uint8_t {
    DIRECT_SIMD     = 0,
    FLAT_AFFINE     = 1,
    FLAT_LOG        = 2,
    QUANTILE_DIRECT = 3,
    QUANTILE_ZOOM   = 4,
    AUTO            = 255
};

struct BuildConfig {
    RouterMode force_router = RouterMode::AUTO; // 기본값: 빌드 시 비용 기반 자동 선택
    uint32_t   force_window = 0;                // 0=자동 (기본 32, N>=32M & S>48k 시 64), 또는 16/32/64
};
```

---

### `apex::ApexIndex<T>` (정적 Zero-Copy 인덱스)
> **주의**: `ApexIndex<T>`는 원본 정렬 배열을 복사하지 않고 참조합니다. 인덱스 사용 중 원본 배열의 수명이 유지되어야 하며, 배열은 오름차순으로 정렬되어 있어야 합니다. 빌드 이후 모든 읽기 메서드는 **완전 락프리(Thread-Safe Read-Only)**입니다.

| 메서드 | 반환 | 설명 |
|---|---|---|
| `ApexIndex(std::span<const T> data, BuildConfig cfg = {})` | — | 정렬 배열로부터 인덱스 구축 |
| `build(const T* data, size_t n, BuildConfig cfg = {})` | `void` | 기존 인스턴스에 새 배열로 인덱스 재구축 |
| `lower_bound(T key) const noexcept` | `size_t` | `data[i] >= key`인 첫 인덱스 (`std::lower_bound` 100% 동일) |
| `upper_bound(T key) const noexcept` | `size_t` | `data[i] > key`인 첫 인덱스 (`std::upper_bound` 100% 동일) |
| `contains(T key) const noexcept` | `bool` | 키 존재 여부 (`O(1)` 2~3홉) |
| `lower_bound_batch(const T* keys, size_t count, size_t* out) const noexcept` | `void` | 3단계 링 버퍼(`P=16`) MLP 파이프라인 배치 `lower_bound` |
| `trace_lower_bound(T key) const noexcept` | `TraceResult` | 선택 라우터, 브래킷 `[s_lo..s_hi]`, 확정 세그먼트, 예측 `L`, AVX-512 오프셋, 홉 수 반환 |
| `size()`, `num_segments()`, `window_size()` | `size_t` / `uint32_t` | 인덱스 메타데이터 조회 |
| `router_mode()`, `router_mode_name()` | `RouterMode` / `const char*` | 자동 선택된 하드웨어 라우터 조회 |
| `memory_bytes()` | `size_t` | 보조 인덱스 메모리 총 바이트 (원본 배열 제외) |

---

### `apex::DynamicApexIndex<T, L0Cap = 4096>` (3-계층 동적 LSM 인덱스)
> **주의**: `DynamicApexIndex`는 내부에 2 MiB HugePage `L2` 데이터를 직접 소유합니다. 멀티스레드 환경에서는 외부 동기화(RWLock 등)와 함께 사용하세요.

```cpp
struct DynamicConfig {
    size_t l1_compaction_min = 65'536; // 최소 L1 델타 임계치
    size_t l1_ratio_denom    = 16;     // |L1_Add|+|L1_Del| >= max(min, |L2|/denom) 시 자동 compact()
};
```

| 메서드 | 반환 | 설명 |
|---|---|---|
| `DynamicApexIndex(std::span<const T> sorted_data, DynamicConfig cfg = {})` | — | 초기 정렬 배열로 2 MiB HugePage `L2` 기반 동적 인덱스 생성 |
| `insert(T key)` | `void` | 멀티셋 키 삽입 (`L0_Del`에 툼스톤 존재 시 L1d 캐시에서 즉시 상쇄) |
| `erase_one(T key)` | `bool` | 키 1건 삭제 (존재하지 않으면 `false`; `L0_Add` 존재 시 즉시 취소) |
| `lower_bound(T key) const noexcept` | `size_t` | 실시간 동적 멀티셋의 정확한 `lower_bound` 순위 |
| `upper_bound(T key) const noexcept` | `size_t` | 실시간 동적 멀티셋의 정확한 `upper_bound` 순위 |
| `count(T key) const noexcept` | `size_t` | 키 중복 개수 (`upper_bound - lower_bound`) |
| `contains(T key) const noexcept` | `bool` | 실시간 키 존재 여부 |
| `lower_bound_batch(const T* keys, size_t count, size_t* out) const noexcept` | `void` | 계층별 MLP 배치 동적 `lower_bound` |
| `compact()` | `void` | `O(N)` 5-Way 스트리밍 병합으로 새 2 MiB HugePage `L2` 베이스 재구축 |
| `size()`, `empty()`, `memory_bytes()`, `index_overhead_bytes()`, `stats()` | 메타데이터 | 실시간 라이브 원소 수, 총 RAM, 계층별 크기·상쇄·컴팩션 통계 조회 |

---

## 2. Rust 2021 API (`crate apex_search`)

### 주요 타입 및 Export
- `apex_search::VERSION: &str` (`"1.0.0"`)
- `apex_search::HugePageVec` — `alloc_uninit(len)`, `alloc_zeroed(len)`, `from_slice(&[u64])`, `Deref<Target=[u64]>`, `DerefMut`
- `apex_search::RouterMode` — `DirectSimd`, `FlatAffine`, `FlatLog`, `QuantileDirect`, `QuantileZoom`, `Auto`
- `apex_search::BuildConfig` — `{ force_router: RouterMode, force_window: u32 }`
- `apex_search::ApexIndex<'a>`:
  - `ApexIndex::build(data: &'a [u64]) -> Self`
  - `ApexIndex::build_with_config(data: &'a [u64], cfg: BuildConfig) -> Self`
  - `lower_bound(&self, key: u64) -> usize`, `upper_bound(&self, key: u64) -> usize`, `contains(&self, key: u64) -> bool`
  - `lower_bound_batch(&self, keys: &[u64], out: &mut [usize])`
  - `len()`, `num_segments()`, `window_size()`, `router_mode()`, `router_mode_name()`, `memory_bytes()`
- `apex_search::dynamic::DynamicApexIndex`:
  - `DynamicApexIndex::new(cfg: DynamicConfig)`, `DynamicApexIndex::from_sorted(sorted: &[u64], cfg: DynamicConfig)`
  - `insert(&mut self, key: u64)`, `erase_one(&mut self, key: u64) -> bool`, `compact(&mut self)`
  - `lower_bound(&self, key: u64) -> usize`, `upper_bound(&self, key: u64) -> usize`, `count(&self, key: u64) -> usize`, `contains(&self, key: u64) -> bool`
  - `lower_bound_batch(&self, keys: &[u64], out: &mut [usize])`
  - `len()`, `is_empty()`, `memory_bytes()`, `stats() -> DynamicStats`

---

## 3. 권장 컴파일러 플래그 & 하드웨어 가이드

- **C++20 (GCC 12+ / Clang 16+)**: `-std=c++20 -O3 -march=native -DNDEBUG -pthread`
  - AVX-512가 없는 CPU(예: AVX2, Apple Silicon ARM64)에서도 포터블 스칼라/벡터 폴백으로 자동 컴파일되어 100% 동일하게 동작합니다.
- **Rust (`rustc 1.75+`)**: `RUSTFLAGS="-C target-cpu=native" cargo build --release`
- **Linux 2 MiB Transparent HugePages 확인**:
  ```bash
  cat /sys/kernel/mm/transparent_hugepage/enabled
  # [always] 또는 [madvise] 상태면 HugePageBuffer / HugePageVec가 자동으로 2 MiB AnonHugePages를 사용합니다.
  ```
