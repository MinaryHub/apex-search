#!/usr/bin/env python3
"""Build self-contained APEX-Search release assets under /tmp/apex-release-<version>/."""

from pathlib import Path
import base64
import hashlib
import json
import shutil
import tarfile

ROOT = Path(__file__).resolve().parent.parent
VERSION = (ROOT / "VERSION").read_text("utf-8").strip()
OUT_DIR = Path(f"/tmp/apex-release-{VERSION}")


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


def main() -> None:
    if OUT_DIR.exists():
        shutil.rmtree(OUT_DIR)
    OUT_DIR.mkdir(parents=True)

    a_single = OUT_DIR / f"apex-search-{VERSION}-single-header.hpp"
    a_web = OUT_DIR / f"apex-search-{VERSION}-web-demo.html"
    a_sdk = OUT_DIR / f"apex-search-{VERSION}-linux-x86_64-sdk.tar.gz"
    a_rust = OUT_DIR / f"apex-search-{VERSION}-rust-crate.tar.gz"

    shutil.copy2(ROOT / "single_include" / "apex_search_all.hpp", a_single)
    build_offline_web_demo(a_web)
    build_linux_sdk(a_sdk)
    build_rust_crate(a_rust)

    assets = [a_single, a_sdk, a_rust, a_web]
    sums_lines = [f"{sha256_file(p)}  {p.name}\n" for p in assets]
    (OUT_DIR / "SHA256SUMS").write_text("".join(sums_lines), encoding="utf-8")

    print(f"Release assets built in {OUT_DIR}:")
    for p in assets + [OUT_DIR / "SHA256SUMS"]:
        print(f"  {p.name:44s} {p.stat().st_size:>10,d} bytes")


if __name__ == "__main__":
    main()
