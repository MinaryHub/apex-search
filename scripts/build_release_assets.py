#!/usr/bin/env python3
"""Build self-contained APEX-Search v1.1.0 multi-language release assets + RELEASE_NOTES.md + SHA256SUMS."""

from pathlib import Path
import argparse
import base64
import hashlib
import io
import shutil
import subprocess
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parent.parent
VERSION = (ROOT / "VERSION").read_text("utf-8").strip()


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_b64url(data: bytes) -> str:
    digest = hashlib.sha256(data).digest()
    return base64.urlsafe_b64encode(digest).rstrip(b"=").decode("ascii")


def build_offline_web_demo(dst: Path) -> None:
    html = (ROOT / "demo" / "index.html").read_text("utf-8")
    css = (ROOT / "demo" / "styles.css").read_text("utf-8")
    app_js = (ROOT / "demo" / "app.js").read_text("utf-8")
    icon_png_b64 = base64.b64encode((ROOT / "assets" / "apex-icon.png").read_bytes()).decode("ascii")
    icon_svg_b64 = base64.b64encode((ROOT / "assets" / "apex-icon.svg").read_bytes()).decode("ascii")

    for svg_ref in ('href="./apex-icon.svg"', 'href="/assets/apex-icon.svg"'):
        html = html.replace(
            f'<link rel="icon" type="image/svg+xml" {svg_ref} />',
            f'<link rel="icon" type="image/svg+xml" href="data:image/svg+xml;base64,{icon_svg_b64}" />',
        )
    for css_ref in ('href="./styles.css"', 'href="/styles.css"'):
        html = html.replace(
            f'<link rel="stylesheet" {css_ref} />',
            f"<style>\n{css}\n</style>",
        )
    for png_ref in ('src="./apex-icon.png"', 'src="/assets/apex-icon.png"'):
        html = html.replace(
            png_ref,
            f'src="data:image/png;base64,{icon_png_b64}"',
        )
    for js_ref in ('src="./app.js"', 'src="/app.js"'):
        html = html.replace(
            f'<script {js_ref}></script>',
            f"<script>\n{app_js}\n</script>",
        )
    dst.write_text(html, encoding="utf-8")


def add_path(tar: tarfile.TarFile, src: Path, arcname: str) -> None:
    def _filter(ti: tarfile.TarInfo):
        parts = Path(ti.name).parts
        if any(p in {"__pycache__", "target", ".git", "_lib", "bin", "obj"} for p in parts):
            # Allow explicit top-level bin/ inside our release prefix
            if parts[1:2] == ("bin",):
                return ti
            return None
        return ti

    tar.add(src, arcname=arcname, filter=_filter)


def add_bytes_to_tar(tar: tarfile.TarFile, arcname: str, data: bytes, mode: int = 0o644) -> None:
    ti = tarfile.TarInfo(name=arcname)
    ti.size = len(data)
    ti.mode = mode
    tar.addfile(ti, io.BytesIO(data))


def build_c_cpp_linux_sdk(dst: Path) -> None:
    prefix = f"apex-search-{VERSION}-c-cpp-linux-x86_64"
    required = [
        ROOT / "build" / "libapex_search.so",
        ROOT / "build" / "libapex_search.a",
        ROOT / "build" / "apex_cli_demo",
        ROOT / "build" / "apex_probe",
    ]
    for req in required:
        if not req.is_file():
            raise FileNotFoundError(f"Missing build artifact: {req} (run `make all c_lib` first)")

    pc_content = f"""prefix=/usr/local
exec_prefix=${{prefix}}
libdir=${{exec_prefix}}/lib
includedir=${{prefix}}/include

Name: apex_search
Description: APEX-Search v{VERSION} Adaptive Piecewise Entropy-Routed Vector Search & Dynamic LSM Engine (C++20 / C99)
Version: {VERSION}
Libs: -L${{libdir}} -lapex_search -lpthread
Cflags: -I${{includedir}}
""".encode("utf-8")

    with tarfile.open(dst, "w:gz") as tar:
        add_path(tar, ROOT / "build" / "libapex_search.so", f"{prefix}/lib/libapex_search.so")
        add_path(tar, ROOT / "build" / "libapex_search.a", f"{prefix}/lib/libapex_search.a")
        add_bytes_to_tar(tar, f"{prefix}/lib/pkgconfig/apex_search.pc", pc_content, mode=0o644)

        for bin_name in ["apex_cli_demo", "apex_probe"]:
            add_path(tar, ROOT / "build" / bin_name, f"{prefix}/bin/{bin_name}")

        for rel in [
            "include",
            "single_include",
            "src",
            "cmake",
            "examples",
            "demo",
            "docs",
            "results",
            "assets",
            "screenshots",
            "CMakeLists.txt",
            "Makefile",
            "README.md",
            "README.en.md",
            "LICENSE",
            "CHANGELOG.md",
            "VERSION",
        ]:
            p = ROOT / rel
            if p.exists():
                add_path(tar, p, f"{prefix}/{rel}")


def build_rust_crate_file(dst: Path) -> None:
    crate_path = ROOT / "rust" / "target" / "package" / f"apex_search-{VERSION}.crate"
    if not crate_path.is_file():
        subprocess.run(
            ["cargo", "package", "--allow-dirty", "--no-verify"],
            cwd=ROOT / "rust",
            check=True,
        )
    if not crate_path.is_file():
        raise FileNotFoundError(f"Expected Cargo package not found: {crate_path}")
    shutil.copy2(crate_path, dst)


def build_java_assets(jar_dst: Path, sdk_zip_dst: Path) -> None:
    jar_src = ROOT / "build" / "java" / f"apex-search-{VERSION}.jar"
    src_jar = ROOT / "build" / "java" / f"apex-search-{VERSION}-sources.jar"
    if not jar_src.is_file() or not src_jar.is_file():
        raise FileNotFoundError(f"Missing Java JAR artifacts in {ROOT / 'build' / 'java'} (run `bash scripts/build_java.sh`)")

    shutil.copy2(jar_src, jar_dst)

    prefix = f"apex-search-{VERSION}-java-sdk"
    with zipfile.ZipFile(sdk_zip_dst, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.write(jar_src, f"{prefix}/{jar_src.name}")
        zf.write(src_jar, f"{prefix}/{src_jar.name}")
        zf.write(ROOT / "java" / "pom.xml", f"{prefix}/pom.xml")
        zf.write(ROOT / "java" / "examples" / "JavaQuickstart.java", f"{prefix}/examples/JavaQuickstart.java")
        zf.write(ROOT / "LICENSE", f"{prefix}/LICENSE")
        zf.write(ROOT / "README.md", f"{prefix}/README.md")
        guide = ROOT / "docs" / "MULTI_LANGUAGE_GUIDE_KO.md"
        if guide.is_file():
            zf.write(guide, f"{prefix}/docs/MULTI_LANGUAGE_GUIDE_KO.md")


def build_csharp_assets(nupkg_dst: Path, dotnet_zip_dst: Path) -> None:
    nupkg_src = ROOT / "build" / "csharp" / f"MinaryHub.ApexSearch.{VERSION}.nupkg"
    dll_dir = ROOT / "build" / "csharp" / "dll"
    dll_src = dll_dir / "MinaryHub.ApexSearch.dll"
    xml_src = dll_dir / "MinaryHub.ApexSearch.xml"
    so_src = dll_dir / "runtimes" / "linux-x64" / "native" / "libapex_search.so"

    for req in (nupkg_src, dll_src, xml_src, so_src):
        if not req.is_file():
            raise FileNotFoundError(f"Missing C# artifact: {req} (run `bash scripts/build_csharp.sh`)")

    shutil.copy2(nupkg_src, nupkg_dst)

    prefix = f"apex-search-{VERSION}-csharp-dotnet"
    with zipfile.ZipFile(dotnet_zip_dst, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.write(dll_src, f"{prefix}/MinaryHub.ApexSearch.dll")
        zf.write(xml_src, f"{prefix}/MinaryHub.ApexSearch.xml")
        zf.write(so_src, f"{prefix}/runtimes/linux-x64/native/libapex_search.so")
        zf.write(ROOT / "csharp" / "Examples" / "ApexSearch.Example.csproj", f"{prefix}/Examples/ApexSearch.Example.csproj")
        zf.write(ROOT / "csharp" / "Examples" / "Program.cs", f"{prefix}/Examples/Program.cs")
        zf.write(ROOT / "LICENSE", f"{prefix}/LICENSE")
        zf.write(ROOT / "README.md", f"{prefix}/README.md")
        guide = ROOT / "docs" / "MULTI_LANGUAGE_GUIDE_KO.md"
        if guide.is_file():
            zf.write(guide, f"{prefix}/docs/MULTI_LANGUAGE_GUIDE_KO.md")


def build_python_wheel(whl_dst: Path) -> None:
    """Build a PEP 427 py3-none-any wheel with bundled Linux x86_64 libapex_search.so + Pure Python fallback."""
    so_src = ROOT / "build" / "libapex_search.so"
    if not so_src.is_file():
        raise FileNotFoundError(f"Missing shared library: {so_src} (run `make c_lib` first)")

    pkg_dir = ROOT / "python" / "apex_search"
    dist_info = f"apex_search-{VERSION}.dist-info"
    readme_text = (ROOT / "README.md").read_text("utf-8")
    license_bytes = (ROOT / "LICENSE").read_bytes()

    metadata_text = (
        "Metadata-Version: 2.1\n"
        "Name: apex-search\n"
        f"Version: {VERSION}\n"
        f"Summary: APEX-Search v{VERSION}: Adaptive Piecewise Entropy-Routed Vector Search & 3-Tier Dynamic LSM Engine for Python\n"
        "Home-page: https://github.com/MinaryHub/apex-search\n"
        "Author: MinaryHub\n"
        "License: MIT\n"
        "Keywords: search,simd,avx512,learned-index,lsm,binary-search\n"
        "Classifier: Development Status :: 5 - Production/Stable\n"
        "Classifier: Intended Audience :: Developers\n"
        "Classifier: License :: OSI Approved :: MIT License\n"
        "Classifier: Programming Language :: Python :: 3\n"
        "Classifier: Programming Language :: Python :: 3.9\n"
        "Classifier: Programming Language :: Python :: 3.10\n"
        "Classifier: Programming Language :: Python :: 3.11\n"
        "Classifier: Programming Language :: Python :: 3.12\n"
        "Requires-Python: >=3.9\n"
        "Description-Content-Type: text/markdown\n"
        "\n"
        + readme_text
    )

    wheel_text = (
        "Wheel-Version: 1.0\n"
        f"Generator: apex-search-release-builder ({VERSION})\n"
        "Root-Is-Purelib: true\n"
        "Tag: py3-none-any\n"
    )

    records: list[tuple[str, str, int]] = []

    def _write_entry(zf: zipfile.ZipFile, arcname: str, data: bytes, mode: int = 0o644) -> None:
        zi = zipfile.ZipInfo(arcname)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = (mode & 0xFFFF) << 16
        zf.writestr(zi, data)
        records.append((arcname, f"sha256={sha256_b64url(data)}", len(data)))

    with zipfile.ZipFile(whl_dst, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for py_file in sorted(pkg_dir.glob("*.py")):
            _write_entry(zf, f"apex_search/{py_file.name}", py_file.read_bytes(), mode=0o644)

        _write_entry(zf, "apex_search/_lib/libapex_search.so", so_src.read_bytes(), mode=0o755)
        _write_entry(zf, f"{dist_info}/METADATA", metadata_text.encode("utf-8"), mode=0o644)
        _write_entry(zf, f"{dist_info}/WHEEL", wheel_text.encode("utf-8"), mode=0o644)
        _write_entry(zf, f"{dist_info}/LICENSE", license_bytes, mode=0o644)

        record_arcname = f"{dist_info}/RECORD"
        record_lines = [f"{name},{digest},{size}\n" for name, digest, size in records]
        record_lines.append(f"{record_arcname},,\n")
        zi = zipfile.ZipInfo(record_arcname)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = (0o644 & 0xFFFF) << 16
        zf.writestr(zi, "".join(record_lines).encode("utf-8"))


def build_python_sdist(dst: Path) -> None:
    prefix = f"apex-search-{VERSION}-python-sdist"
    with tarfile.open(dst, "w:gz") as tar:
        for rel in ["pyproject.toml", "python", "LICENSE", "README.md", "VERSION"]:
            add_path(tar, ROOT / rel, f"{prefix}/{rel}")


def write_release_notes(dst: Path, ver: str) -> None:
    notes = f"""## APEX-Search v{ver} — Multi-Language Drop-In Library Release (C++ · Rust · Java · C# · Python)

**APEX-Search** (*Adaptive Piecewise Entropy-Routed Vector Search*) `v{ver}`는 이제 **C++/C99, Rust, Java, C#(.NET), Python** 5개 언어 모두에서 **바로 다운로드해 프로젝트에 가져다 쓸 수 있는 드롭인(Drop-in) 라이브러리 파일**을 제공합니다.

모든 언어에서 정적 초고속 인덱스(`ApexIndex`)와 실시간 삽입·삭제 동적 인덱스(`DynamicApexIndex`), `lower_bound` / `upper_bound` / `contains` / `lower_bound_batch` / `upper_bound_batch`를 **100% Exact Parity**로 지원합니다.

---

### 언어별 다운로드 파일 (Release Assets — 11 Files)

| 언어 | 다운로드 파일 | 포함 내용 |
|---|---|---|
| **C++20 (단일 헤더)** | `apex-search-{ver}-single-header.hpp` | 파일 1개 복사(`#include "apex_search_all.hpp"`), 헤더 온리, AVX-512 / AVX2 / ARM64 NEON |
| **C99 / C++20 SDK** | `apex-search-{ver}-c-cpp-linux-x86_64.tar.gz` | `libapex_search.so`, `libapex_search.a`, `apex_search_c.h`, C++20 헤더, CMake, `pkg-config`, 예제, CLI 데모 |
| **Rust 2021** | `apex_search-{ver}.crate` | 공식 Cargo `.crate` 패키지 (제로 의존성 + x86_64 런타임 AVX-512/AVX2 자동 디스패치) |
| **Java 11+** | `apex-search-{ver}.jar` | 자체 완결형 JAR (`libapex_search_jni.so` 내장 + Pure Java 11+ 폴백 + `java -jar` CLI) |
| **Java 11+ SDK** | `apex-search-{ver}-java-sdk.zip` | `.jar` + `-sources.jar` + `pom.xml` + `JavaQuickstart.java` + 가이드 |
| **C# / .NET 8+ (NuGet)** | `MinaryHub.ApexSearch.{ver}.nupkg` | 공식 NuGet 패키지 (`runtimes/linux-x64/native/libapex_search.so` 내장 + Pure Managed 폴백) |
| **C# / .NET 8+ (DLL)** | `apex-search-{ver}-csharp-dotnet.zip` | `MinaryHub.ApexSearch.dll` + XML 문서 + 네이티브 `.so` + `Examples/` + 가이드 |
| **Python 3.9+ (Wheel)** | `apex_search-{ver}-py3-none-any.whl` | `pip install` 1줄 설치 PEP 427 Wheel (`libapex_search.so` 내장 + Pure Python 폴백, `numpy` 불필요) |
| **Python 3.9+ (Source)** | `apex-search-{ver}-python-sdist.tar.gz` | `pyproject.toml`, `python/apex_search/`, 예제, 테스트 소스 번들 |
| **웹 데모** | `apex-search-{ver}-web-demo.html` | 외부 CDN 의존성 0 독립형 오프라인 인터랙티브 웹 데모 |
| **체크섬** | `SHA256SUMS` | 전체 10개 배포 파일 SHA-256 무결성 검증 해시 |

---

### `v{ver}` 주요 업그레이드

1. **5개 언어 드롭인 라이브러리 패키지 정식 배포**: C++20/C99, Rust, Java(JNI + Pure Java), C#(P/Invoke + Pure Managed), Python(`ctypes` + Pure Python).
2. **멀티-아키텍처 SIMD 커널 확장**: C++20 코어에 **AVX-512 + AVX2 + ARM64 NEON** 커널 통합, `upper_bound` 벡터화(`leaf_count_le`) 및 `upper_bound_batch` 추가, GCC 13 `-Wall -Wextra -Werror` 경고 0 달성.
3. **Rust 런타임 SIMD 자동 디스패치**: `RUSTFLAGS` 없이 일반 `cargo build --release`만으로 x86_64 AVX-512/AVX2 커널 자동 활성화.
4. **크로스-OS 무중단 폴백**: Linux x86_64에서는 번들된 C++20 네이티브 SIMD 라이브러리를 자동 로드하고, Windows/macOS/ARM 등 타 환경에서는 내장 Pure 언어 엔진으로 동일 API로 동작.

---

### 언어별 5줄 빠른 시작 (Quick Start)

#### C++20 (단일 헤더)
```cpp
#include "apex_search_all.hpp"
std::vector<uint64_t> keys = {{10, 20, 20, 35, 50}};
apex::ApexIndex<uint64_t> idx(keys);
size_t pos = idx.lower_bound(20); // -> 1
```

#### Rust 2021
```bash
cargo add --git https://github.com/MinaryHub/apex-search --tag v{ver} apex_search
```
```rust
let idx = apex_search::ApexIndex::build(&[10u64, 20, 20, 35, 50]);
assert_eq!(idx.lower_bound(20), 1);
```

#### Java 11+
```bash
java -jar apex-search-{ver}.jar
```
```java
try (var idx = new io.minaryhub.apexsearch.ApexIndexLong(new long[]{{10, 20, 20, 35, 50}})) {{
    int pos = idx.lowerBound(20L); // -> 1
}}
```

#### C# / .NET 8+
```bash
dotnet add package MinaryHub.ApexSearch --version {ver} --source ./local-nuget
```
```csharp
using var idx = new MinaryHub.ApexSearch.ApexIndexUInt64(new ulong[] {{ 10, 20, 20, 35, 50 }});
nuint pos = idx.LowerBound(20); // -> 1
```

#### Python 3.9+
```bash
pip install https://github.com/MinaryHub/apex-search/releases/download/v{ver}/apex_search-{ver}-py3-none-any.whl
python3 -m apex_search
```
```python
from apex_search import ApexIndex
with ApexIndex([10, 20, 20, 35, 50], dtype="uint64") as idx:
    pos = idx.lower_bound(20)  # -> 1
```
"""
    dst.write_text(notes, encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description="Build APEX-Search multi-language release assets.")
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
    a_ccpp = out_dir / f"apex-search-{VERSION}-c-cpp-linux-x86_64.tar.gz"
    a_rust = out_dir / f"apex_search-{VERSION}.crate"
    a_jar = out_dir / f"apex-search-{VERSION}.jar"
    a_java_sdk = out_dir / f"apex-search-{VERSION}-java-sdk.zip"
    a_nupkg = out_dir / f"MinaryHub.ApexSearch.{VERSION}.nupkg"
    a_csharp_zip = out_dir / f"apex-search-{VERSION}-csharp-dotnet.zip"
    a_whl = out_dir / f"apex_search-{VERSION}-py3-none-any.whl"
    a_py_sdist = out_dir / f"apex-search-{VERSION}-python-sdist.tar.gz"
    a_web = out_dir / f"apex-search-{VERSION}-web-demo.html"

    shutil.copy2(ROOT / "single_include" / "apex_search_all.hpp", a_single)
    build_c_cpp_linux_sdk(a_ccpp)
    build_rust_crate_file(a_rust)
    build_java_assets(a_jar, a_java_sdk)
    build_csharp_assets(a_nupkg, a_csharp_zip)
    build_python_wheel(a_whl)
    build_python_sdist(a_py_sdist)
    build_offline_web_demo(a_web)

    assets = [
        a_single,
        a_ccpp,
        a_rust,
        a_jar,
        a_java_sdk,
        a_nupkg,
        a_csharp_zip,
        a_whl,
        a_py_sdist,
        a_web,
    ]
    sums_lines = [f"{sha256_file(p)}  {p.name}\n" for p in assets]
    (out_dir / "SHA256SUMS").write_text("".join(sums_lines), encoding="utf-8")
    write_release_notes(out_dir / "RELEASE_NOTES.md", VERSION)

    print(f"Release assets built in {out_dir} ({len(assets) + 1} publishable assets):")
    for p in assets + [out_dir / "SHA256SUMS", out_dir / "RELEASE_NOTES.md"]:
        print(f"  {p.name:48s} {p.stat().st_size:>10,d} bytes")


if __name__ == "__main__":
    main()
