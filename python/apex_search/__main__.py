"""Run `python3 -m apex_search` for an instant self-check & speed demo."""

from array import array
import time

from . import ApexIndex, DynamicApexIndex, __version__, is_native_available


def main() -> None:
    print(f"=== APEX-Search v{__version__} for Python (Native C++20: {is_native_available()}) ===")

    n = 500_000
    keys = array("Q", (i * 11 + 100 for i in range(n)))
    with ApexIndex(keys, dtype="uint64") as idx:
        q = array("Q", (keys[(i * 7919) % n] + (i & 1) for i in range(100_000)))
        t0 = time.perf_counter()
        out = idx.lower_bound_batch(q)
        dt = time.perf_counter() - t0
        mops = (len(q) / dt) / 1e6
        assert out[0] == 0 and idx.contains(keys[12345])
        print(f"Static  uint64[{len(idx)}]: router={idx.router_mode} | aux={idx.memory_bytes / 1024:.2f} KB | batch {mops:.2f} Mops/s")

    with DynamicApexIndex([10, 20, 30, 40, 50], dtype="int64") as dyn:
        dyn.insert(25)
        assert dyn.erase_one(30)
        assert dyn.lower_bound(25) == 2 and (30 not in dyn) and (25 in dyn)
        dyn.compact()
        print(f"Dynamic int64[{len(dyn)}]: lb(25)={dyn.lower_bound(25)} | contains(25)={25 in dyn}")

    print("PASS: Python APEX-Search self-check succeeded.")


if __name__ == "__main__":
    main()
