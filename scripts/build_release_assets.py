#!/usr/bin/env python3
"""Build self-contained APEX-Search release assets + RELEASE_NOTES.md + SHA256SUMS."""

from pathlib import Path
import argparse
import base64
import hashlib
import json
import shutil
import tarfile

ROOT = Path(__file__).resolve().parent.parent
VERSION = (ROOT / "VERSION").read_text("utf-8").strip()


def build_offline_web_demo(dst: Path) -> None:
    html = (ROOT / "demo" / "index.html").read_text("utf-8")
    css = (ROOT / "demo" / "styles.css").read_text("utf-8")
    app_js = (ROOT / "demo" / "app.js").read_text("utf-8")
    icon_png_b64 = base64.b64encode((ROOT / "assets" / "apex-icon.png").read_bytes()).decode("ascii")
    icon_svg_b64 = base64.b64encode((ROOT / "assets" / "apex-icon.svg").read_bytes()).decode("ascii")

    static_data = json.loads((ROOT / "results" / "benchmark_results.json").read_text("utf-8"))
    ext_data = json.loads((ROOT / "results" / "benchmark_extensions.json").read_text("utf-8"))
    bench_payload = json.dumps({"static": static_data, "extensions": ext_data}, separators=(",", ":"))

    html = html.replace(
        '<link rel="icon" type="image/svg+xml" href="/assets/apex-icon.svg" />',
        f'<link rel="icon" type="image/svg+xml" href="data:image/svg+xml;base64,{icon_svg_b64}" />',
    )
    html = html.replace(
        '<link rel="stylesheet" href="/styles.css" />',
        f"<style>\n{css}\n</style>",
    )
    html = html.replace(
        'src="/assets/apex-icon.png"',
        f'src="data:image/png;base64,{icon_png_b64}"',
    )
    html = html.replace(
        '<script src="/app.js"></script>',
        f"<script>window.__APEX_BENCH_DATA__ = {bench_payload};</script>\n<script>\n{app_js}\n</script>",
    )
    dst.write_text(html, encoding="utf-8")


def add_path(tar: tarfile.TarFile, src: Path, arcname: str) -> None:
    def _filter(ti: tarfile.TarInfo):
        parts = Path(ti.name).parts
        if any(p in {"__pycache__", "target", ".git"} for p in parts):
            return None
        return ti

    tar.add(src, arcname=arcname, filter=_filter)


def build_linux_sdk(dst: Path) -> None:
    prefix = f"apex-search-{VERSION}-linux-x86_64-sdk"
    with tarfile.open(dst, "w:gz") as tar:
        for bin_name in ["apex_cli_demo", "apex_probe"]:
            bin_path = ROOT / "build" / bin_name
            if not bin_path.is_file():
                raise FileNotFoundError(f"Missing binary: {bin_path} (run `make all` first)")
            add_path(tar, bin_path, f"{prefix}/bin/{bin_name}")

        for rel in [
            "include",
            "single_include",
            "cmake",
            "examples",
            "demo",
            "docs",
            "results",
            "assets",
            "CMakeLists.txt",
            "Makefile",
            "README.md",
            "README.en.md",
            "LICENSE",
            "CHANGELOG.md",
            "VERSION",
        ]:
            add_path(tar, ROOT / rel, f"{prefix}/{rel}")


def build_rust_crate(dst: Path) -> None:
    prefix = f"apex-search-{VERSION}-rust-crate"
    with tarfile.open(dst, "w:gz") as tar:
        for rel in ["Cargo.toml", "Cargo.lock", "src", "examples"]:
            add_path(tar, ROOT / "rust" / rel, f"{prefix}/{rel}")
        for rel in ["LICENSE", "README.md", "README.en.md", "VERSION"]:
            add_path(tar, ROOT / rel, f"{prefix}/{rel}")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_release_notes(dst: Path, ver: str) -> None:
    notes = f"""## APEX-Search v{ver} — Initial Production Release (Gen-3 Architecture)

**APEX-Search** (*Adaptive Piecewise Entropy-Routed Vector Search*)는 대규모 정렬 데이터(`uint64_t`, `int64_t`, `uint32_t`, `int32_t`, `double`)에서 **단 1건의 오차도 없이(100% Exact Parity)** `lower_bound` / `upper_bound` / `contains`를 고전 이진 탐색 대비 **최대 15배** 빠르게 수행하고, 실시간 삽입·삭제(`DynamicApexIndex`)까지 지원하는 **의존성 0 C++20 헤더 온리 & Rust 2021 네이티브 라이브러리**입니다.

---

### 포함 배포 파일 (Release Assets)

| 파일 | 용도 |
|---|---|
| `apex-search-{ver}-single-header.hpp` | **C++20 단일 헤더 라이브러리** — 파일 1개 복사(`#include "apex_search_all.hpp"`)로 정적 + 동적 엔진 즉시 사용 |
| `apex-search-{ver}-linux-x86_64-sdk.tar.gz` | **Linux x86_64 풀 SDK** — `bin/apex_cli_demo`, `bin/apex_probe`, C++20 헤더, CMake 패키지, 예제 4종, 웹 데모, 문서, 실측 결과 |
| `apex-search-{ver}-rust-crate.tar.gz` | **Rust 2021 제로-의존성 크레이트 소스** (`Cargo.toml`, `src/`, `examples/quickstart.rs`, `examples/dynamic_htap.rs`) |
| `apex-search-{ver}-web-demo.html` | **독립형 오프라인 인터랙티브 웹 데모** (외부 CDN 의존성 0 — 브라우저로 바로 열기) |
| `SHA256SUMS` | 무결성 검증 해시 (`sha256sum -c SHA256SUMS --ignore-missing`) |

---

### 핵심 아키텍처 (Gen-3)

1. **5-모드 다형성 비용 선택 라우터**: `DIRECT_SIMD`, `FLAT_AFFINE` (128비트 `MULX` 2-홉), `FLAT_LOG` (`_lzcnt_u64` 64-옥타브 로그 눈금), **16-way `QUANTILE_DIRECT`** (L1 25.1 KiB 고정 `2,145`셀 AVX-512 분할기), `QUANTILE_ZOOM`.
2. **스트리밍 Atomic-Step Exact PLA + Q63 정수 직선 예측**: 부동소수점(`FP53`) 오차 없이 중복 플래토까지 `std::lower_bound`와 100% 동일 보장.
3. **2 MiB Transparent HugePages (`MADV_HUGEPAGE`) + 원샷 AVX-512 리프 (`W = 16/32/64`)**: L3/DRAM 배치 처리량 **+58.7% ~ +67.7%** 향상, 보조 인덱스 메모리 단 **0.31% (488 MB 배열당 1.52 MB)**.
4. **락프리 멀티코어 병렬화 & 3-계층 동적 LSM (`DynamicApexIndex`)**: 4코어 **119.21 Mops/s**, L1d 툼스톤 즉시 상쇄 및 `O(N)` 5-Way HugePage 컴팩션.

---

### Intel Xeon Platinum 8581C 실측 성능 요약 (100% Parity Verified)

| 실험 구간 | 엔진 | 핵심 실측 결과 | 주요 SOTA 대비 우위 |
|---|---|---|---|
| **L2 200K** (`Uniform`, 1T) | **APEX-Search (C++20)** | **100.21 Mops/s** (`9.98 ns/op`), `0.02 MB` | `std::lower_bound` **9.5×**, `PGMIndex` **4.1×** |
| **L3 10M + 2 MiB THP** (`Uniform`, 1T) | **APEX-Search (C++20)** | **37.85 Mops/s** (`26.4 ns/op`), `1.20 MB` | 4KB 대비 **+58.7%**, `STree` **1.29×**, `std` **15.1×** |
| **L3 10M + 2 MiB THP** (`Uniform`, **4T**) | **APEX-Search (C++20)** | **119.21 Mops/s** 배치 (`3.69×`) / **54.88 Mops/s** 스트림 (`4.00×`) | 4T `STree` **1.63×**, `PGM` **3.58×**, `std` **12.4×** |
| **DRAM 64M (488 MB) + THP** (1T / 4T) | **APEX-Search (Rust)** | **18.26 Mops/s** (+67.7%) / **52.79 Mops/s** (`4.49×`) | 보조 인덱스 **1.52 MB (0.31%)** (`STree` 대비 **21.4×** 소형) |
| **동적 HTAP 90/10** (`N=2M→2.21M`, `LogNormal`) | **DynamicApexIndex (C++/Rust)** | **4.02 / 4.64 Mops/s** HTAP, **37.7 Mops/s** 배치, `17.7 MB` | `DynamicBTree<64>` 대비 배치 **9.3×**, `std::multiset` 대비 RAM **5.7×** 절감 |

---

### 빠른 시작 (Quick Start)

#### C++20 단일 헤더
```bash
g++ -std=c++20 -O3 -march=native -pthread -Isingle_include your_app.cpp -o your_app
```

#### CMake (`FetchContent`)
```cmake
include(FetchContent)
FetchContent_Declare(apex_search GIT_REPOSITORY https://github.com/MinaryHub/apex-search.git GIT_TAG v{ver})
FetchContent_MakeAvailable(apex_search)
target_link_libraries(my_app PRIVATE apex_search::apex_search)
```

#### Rust 2021
```toml
[dependencies]
apex_search = {{ git = "https://github.com/MinaryHub/apex-search.git", tag = "v{ver}" }}
```

#### CLI & 웹 데모 실행
```bash
make demo                                 # 내 CPU에서 라우터 트레이스 + 실시간 속도 레이스 + 동적 LSM 체험
make all && python3 demo/server.py 8765   # 인터랙티브 웹 데모 서버 실행
```
"""
    dst.write_text(notes, encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description="Build APEX-Search release assets.")
    parser.add_argument(
        "--out-dir",
        default=f"/tmp/apex-release-{VERSION}",
        help="Destination directory for release assets",
    )
    args = parser.parse_args()
    out_dir = Path(args.out_dir).resolve()

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True)

    a_single = out_dir / f"apex-search-{VERSION}-single-header.hpp"
    a_web = out_dir / f"apex-search-{VERSION}-web-demo.html"
    a_sdk = out_dir / f"apex-search-{VERSION}-linux-x86_64-sdk.tar.gz"
    a_rust = out_dir / f"apex-search-{VERSION}-rust-crate.tar.gz"

    shutil.copy2(ROOT / "single_include" / "apex_search_all.hpp", a_single)
    build_offline_web_demo(a_web)
    build_linux_sdk(a_sdk)
    build_rust_crate(a_rust)

    assets = [a_single, a_sdk, a_rust, a_web]
    sums_lines = [f"{sha256_file(p)}  {p.name}\n" for p in assets]
    (out_dir / "SHA256SUMS").write_text("".join(sums_lines), encoding="utf-8")
    write_release_notes(out_dir / "RELEASE_NOTES.md", VERSION)

    print(f"Release assets built in {out_dir}:")
    for p in assets + [out_dir / "SHA256SUMS", out_dir / "RELEASE_NOTES.md"]:
        print(f"  {p.name:44s} {p.stat().st_size:>10,d} bytes")


if __name__ == "__main__":
    main()
