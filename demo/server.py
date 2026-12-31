#!/usr/bin/env python3
"""Zero-dependency HTTP server for the APEX-Search v3 Interactive Demo."""

from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse
import json
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
DEMO_DIR = ROOT / "demo"
ASSETS_DIR = ROOT / "assets"
RESULTS_DIR = ROOT / "results"
PROBE_BIN = ROOT / "build" / "apex_probe"

ALLOWED_DISTS = {
    "Uniform",
    "Normal",
    "LogNormal",
    "Pareto",
    "MultiTenant_Composite",
    "Bursty_ServerLogs",
    "StepPlateau_Duplicates",
    "Adversarial_PiecewisePoly",
}
ALLOWED_PRESETS = {"mid", "dense", "tail", "gap"}


class ApexDemoHandler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(DEMO_DIR), **kwargs)

    def log_message(self, fmt, *args):
        # Quiet clean request logging
        sys.stdout.write(f"[demo] {self.address_string()} - {fmt % args}\n")
        sys.stdout.flush()

    def _send_json(self, payload, status=200):
        body = payload.encode("utf-8") if isinstance(payload, str) else json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _send_file(self, path: Path, content_type: str):
        if not path.is_file():
            self.send_error(404, "File not found")
            return
        data = path.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urlparse(self.path)
        path = parsed.path

        if path.startswith("/assets/"):
            rel = path[len("/assets/"):]
            target = (ASSETS_DIR / rel).resolve()
            if not str(target).startswith(str(ASSETS_DIR.resolve())):
                self.send_error(403, "Forbidden")
                return
            ext = target.suffix.lower()
            ctype = {
                ".png": "image/png",
                ".jpg": "image/jpeg",
                ".svg": "image/svg+xml",
            }.get(ext, "application/octet-stream")
            self._send_file(target, ctype)
            return

        if path == "/api/benchmarks":
            static_path = RESULTS_DIR / "benchmark_results.json"
            ext_path = RESULTS_DIR / "benchmark_extensions.json"
            static_data = json.loads(static_path.read_text("utf-8")) if static_path.is_file() else []
            ext_data = (
                json.loads(ext_path.read_text("utf-8"))
                if ext_path.is_file()
                else {"hugepage_ab": [], "multicore_scaling": [], "dynamic_index": []}
            )
            self._send_json({"static": static_data, "extensions": ext_data})
            return

        if path == "/api/probe":
            qs = parse_qs(parsed.query)
            dist = qs.get("dist", ["Pareto"])[0]
            preset = qs.get("preset", ["tail"])[0]
            try:
                n = int(qs.get("n", ["2000000"])[0])
            except ValueError:
                n = 2_000_000
            n = max(1024, min(n, 5_000_000))
            if dist not in ALLOWED_DISTS:
                dist = "Uniform"
            if preset not in ALLOWED_PRESETS:
                preset = "mid"
            if not PROBE_BIN.is_file():
                self._send_json({"error": "apex_probe binary not built"}, status=500)
                return
            try:
                res = subprocess.run(
                    [str(PROBE_BIN), "--dist", dist, "--n", str(n), "--preset", preset],
                    capture_output=True,
                    text=True,
                    timeout=15,
                    check=True,
                )
                self._send_json(res.stdout)
            except Exception as exc:
                self._send_json({"error": str(exc)}, status=500)
            return

        return super().do_GET()


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    server = ThreadingHTTPServer(("127.0.0.1", port), ApexDemoHandler)
    print(f"APEX-Search v3 Demo Server listening on http://127.0.0.1:{port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
