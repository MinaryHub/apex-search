"""APEX-Search v1.1.0 Python Quickstart Example."""

from array import array
from apex_search import ApexIndex, DynamicApexIndex, __version__, is_native_available

print(f"APEX-Search Python v{__version__} | native={is_native_available()}")

# 1. Static uint64 index (accepts list, array('Q'), or contiguous NumPy ndarray)
timestamps = array("Q", (1_700_000_000 + i * 10 for i in range(100_000)))
with ApexIndex(timestamps, dtype="uint64") as idx:
    target = timestamps[42_000]
    print(f"[Static u64] router={idx.router_mode} lb={idx.lower_bound(target)} ub={idx.upper_bound(target)} in={target in idx}")
    print("[Batch]     ", idx.lower_bound_batch([0, target, target + 1, 9_999_999_999]))

# 2. Signed int64 & IEEE-754 float64
with ApexIndex([-10.5, -0.0, 1.25, 3.5, 9.0], dtype="float64") as fidx:
    print(f"[Static f64] lb(0.0)={fidx.lower_bound(0.0)} contains(1.25)={1.25 in fidx}")

# 3. 3-Tier Dynamic LSM Index
with DynamicApexIndex(timestamps, dtype="uint64") as dyn:
    dyn.insert(timestamps[42_000] + 5)
    dyn.erase_one(timestamps[42_000])
    dyn.compact()
    print(f"[Dynamic]    live={len(dyn)} lb={dyn.lower_bound(timestamps[42_000] + 5)}")
