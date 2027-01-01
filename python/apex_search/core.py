"""High-level Python API for APEX-Search v1.1.0 (static & 3-tier dynamic indices)."""

from __future__ import annotations

from array import array
import ctypes
from typing import Iterable, List, Optional, Sequence, Tuple, Union

from ._native import load_native
from ._pure import PureDynamicIndex, PureStaticIndex

_DTYPE_SPECS = {
    "uint64": ("u64", ctypes.c_uint64, "Q"),
    "int64": ("i64", ctypes.c_int64, "q"),
    "float64": ("f64", ctypes.c_double, "d"),
}


def is_native_available() -> bool:
    return load_native() is not None


def _infer_dtype(data, dtype: Optional[str]) -> str:
    if dtype is not None:
        d = str(dtype).lower()
        if d in ("u64", "uint64"):
            return "uint64"
        if d in ("i64", "int64", "int"):
            return "int64"
        if d in ("f64", "float64", "float", "double"):
            return "float64"
        raise ValueError(f"Unsupported dtype: {dtype!r} (expected 'uint64', 'int64', or 'float64')")

    # Check NumPy dtype or array.array typecode
    np_dtype = getattr(data, "dtype", None)
    if np_dtype is not None:
        name = str(np_dtype)
        if "uint" in name:
            return "uint64"
        if "float" in name:
            return "float64"
        return "int64"
    tc = getattr(data, "typecode", None)
    if tc == "Q":
        return "uint64"
    if tc in ("d", "f"):
        return "float64"
    if tc in ("q", "l", "i"):
        return "int64"

    # Inspect Python sequence
    if len(data) > 0:
        first = data[0]
        if isinstance(first, float):
            return "float64"
        if isinstance(first, int):
            if first < 0:
                return "int64"
            last = data[-1]
            if isinstance(last, float):
                return "float64"
            if last >= (1 << 63):
                return "uint64"
    return "int64"


def _to_c_buffer(data, ctype, typecode: str):
    """Returns (ctypes_ptr, length, keepalive_obj) with zero-copy for contiguous NumPy/array buffers."""
    n = len(data)
    if n == 0:
        return None, 0, None

    # Zero-copy path for contiguous NumPy arrays with matching dtype
    ai = getattr(data, "__array_interface__", None)
    if ai is not None and ai.get("strides") is None and ai.get("typestr", "")[1:] in ("u8", "i8", "f8"):
        want_kind = {"Q": "u8", "q": "i8", "d": "f8"}[typecode]
        if ai["typestr"][1:] == want_kind:
            addr = ai["data"][0]
            return ctypes.cast(addr, ctypes.POINTER(ctype)), n, data

    # Zero-copy path for matching array.array
    if isinstance(data, array) and data.typecode == typecode:
        addr, count = data.buffer_info()
        return ctypes.cast(addr, ctypes.POINTER(ctype)), count, data

    # Convert general Python sequence to compact array.array
    buf = array(typecode, data)
    addr, count = buf.buffer_info()
    return ctypes.cast(addr, ctypes.POINTER(ctype)), count, buf


class ApexIndex:
    """Static 100% exact sorted search index (uint64 / int64 / float64)."""

    def __init__(self, sorted_data: Sequence, dtype: Optional[str] = None, *, _force_pure: bool = False) -> None:
        self.dtype = _infer_dtype(sorted_data, dtype)
        self._tag, self._ctype, self._tc = _DTYPE_SPECS[self.dtype]
        self._lib = None if _force_pure else load_native()
        self._handle = None
        self._pure: Optional[PureStaticIndex] = None

        if self._lib is not None:
            ptr, n, _keep = _to_c_buffer(sorted_data, self._ctype, self._tc)
            fn_new = getattr(self._lib, f"apex_{self._tag}_new")
            self._handle = fn_new(ptr, n)
            if self._handle:
                self._fn_free = getattr(self._lib, f"apex_{self._tag}_free")
                self._fn_size = getattr(self._lib, f"apex_{self._tag}_size")
                self._fn_mem = getattr(self._lib, f"apex_{self._tag}_memory_bytes")
                self._fn_router = getattr(self._lib, f"apex_{self._tag}_router_mode")
                self._fn_lb = getattr(self._lib, f"apex_{self._tag}_lower_bound")
                self._fn_ub = getattr(self._lib, f"apex_{self._tag}_upper_bound")
                self._fn_contains = getattr(self._lib, f"apex_{self._tag}_contains")
                self._fn_lb_batch = getattr(self._lib, f"apex_{self._tag}_lower_bound_batch")
                self._fn_ub_batch = getattr(self._lib, f"apex_{self._tag}_upper_bound_batch")
                return
        self._pure = PureStaticIndex(sorted_data, self.dtype)

    @property
    def is_native(self) -> bool:
        return self._handle is not None

    @property
    def router_mode(self) -> str:
        if self._handle is not None:
            return self._fn_router(self._handle).decode("utf-8")
        return self._pure.router_mode

    @property
    def memory_bytes(self) -> int:
        if self._handle is not None:
            return int(self._fn_mem(self._handle))
        return self._pure.memory_bytes()

    def __len__(self) -> int:
        if self._handle is not None:
            return int(self._fn_size(self._handle))
        return self._pure.n

    def lower_bound(self, key) -> int:
        if self._handle is not None:
            return int(self._fn_lb(self._handle, key))
        return self._pure.lower_bound(key)

    def upper_bound(self, key) -> int:
        if self._handle is not None:
            return int(self._fn_ub(self._handle, key))
        return self._pure.upper_bound(key)

    def contains(self, key) -> bool:
        if self._handle is not None:
            return bool(self._fn_contains(self._handle, key))
        return self._pure.contains(key)

    def __contains__(self, key) -> bool:
        return self.contains(key)

    def lower_bound_batch(self, keys: Sequence) -> List[int]:
        if len(keys) == 0:
            return []
        if self._handle is not None:
            ptr, n, _keep = _to_c_buffer(keys, self._ctype, self._tc)
            out = (ctypes.c_size_t * n)()
            self._fn_lb_batch(self._handle, ptr, n, out)
            return list(out)
        return [self._pure.lower_bound(k) for k in keys]

    def upper_bound_batch(self, keys: Sequence) -> List[int]:
        if len(keys) == 0:
            return []
        if self._handle is not None:
            ptr, n, _keep = _to_c_buffer(keys, self._ctype, self._tc)
            out = (ctypes.c_size_t * n)()
            self._fn_ub_batch(self._handle, ptr, n, out)
            return list(out)
        return [self._pure.upper_bound(k) for k in keys]

    def close(self) -> None:
        if self._handle is not None:
            self._fn_free(self._handle)
            self._handle = None

    def __enter__(self) -> "ApexIndex":
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()


class DynamicApexIndex:
    """3-Tier Algebraic Rank-Decomposed Dynamic LSM Sorted Multiset Index."""

    def __init__(
        self,
        sorted_initial: Sequence = (),
        dtype: Optional[str] = None,
        *,
        _force_pure: bool = False,
    ) -> None:
        self.dtype = _infer_dtype(sorted_initial, dtype)
        self._tag, self._ctype, self._tc = _DTYPE_SPECS[self.dtype]
        self._lib = None if _force_pure else load_native()
        self._handle = None
        self._pure: Optional[PureDynamicIndex] = None

        if self._lib is not None:
            if len(sorted_initial) == 0:
                self._handle = getattr(self._lib, f"apex_dyn_{self._tag}_new")()
            else:
                ptr, n, _keep = _to_c_buffer(sorted_initial, self._ctype, self._tc)
                self._handle = getattr(self._lib, f"apex_dyn_{self._tag}_from_sorted")(ptr, n)
            if self._handle:
                self._fn_free = getattr(self._lib, f"apex_dyn_{self._tag}_free")
                self._fn_insert = getattr(self._lib, f"apex_dyn_{self._tag}_insert")
                self._fn_erase = getattr(self._lib, f"apex_dyn_{self._tag}_erase_one")
                self._fn_compact = getattr(self._lib, f"apex_dyn_{self._tag}_compact")
                self._fn_lb = getattr(self._lib, f"apex_dyn_{self._tag}_lower_bound")
                self._fn_ub = getattr(self._lib, f"apex_dyn_{self._tag}_upper_bound")
                self._fn_count = getattr(self._lib, f"apex_dyn_{self._tag}_count")
                self._fn_contains = getattr(self._lib, f"apex_dyn_{self._tag}_contains")
                self._fn_lb_batch = getattr(self._lib, f"apex_dyn_{self._tag}_lower_bound_batch")
                self._fn_size = getattr(self._lib, f"apex_dyn_{self._tag}_size")
                self._fn_mem = getattr(self._lib, f"apex_dyn_{self._tag}_memory_bytes")
                return
        self._pure = PureDynamicIndex(sorted_initial, self.dtype)

    @property
    def is_native(self) -> bool:
        return self._handle is not None

    @property
    def memory_bytes(self) -> int:
        if self._handle is not None:
            return int(self._fn_mem(self._handle))
        return self._pure.memory_bytes()

    def __len__(self) -> int:
        if self._handle is not None:
            return int(self._fn_size(self._handle))
        return self._pure.size()

    def insert(self, key) -> None:
        if self._handle is not None:
            self._fn_insert(self._handle, key)
        else:
            self._pure.insert(key)

    def erase_one(self, key) -> bool:
        if self._handle is not None:
            return bool(self._fn_erase(self._handle, key))
        return self._pure.erase_one(key)

    def compact(self) -> None:
        if self._handle is not None:
            self._fn_compact(self._handle)
        else:
            self._pure.compact()

    def lower_bound(self, key) -> int:
        if self._handle is not None:
            return int(self._fn_lb(self._handle, key))
        return self._pure.lower_bound(key)

    def upper_bound(self, key) -> int:
        if self._handle is not None:
            return int(self._fn_ub(self._handle, key))
        return self._pure.upper_bound(key)

    def count(self, key) -> int:
        if self._handle is not None:
            return int(self._fn_count(self._handle, key))
        return self._pure.count(key)

    def contains(self, key) -> bool:
        if self._handle is not None:
            return bool(self._fn_contains(self._handle, key))
        return self._pure.contains(key)

    def __contains__(self, key) -> bool:
        return self.contains(key)

    def lower_bound_batch(self, keys: Sequence) -> List[int]:
        if len(keys) == 0:
            return []
        if self._handle is not None:
            ptr, n, _keep = _to_c_buffer(keys, self._ctype, self._tc)
            out = (ctypes.c_size_t * n)()
            self._fn_lb_batch(self._handle, ptr, n, out)
            return list(out)
        return [self._pure.lower_bound(k) for k in keys]

    def close(self) -> None:
        if self._handle is not None:
            self._fn_free(self._handle)
            self._handle = None

    def __enter__(self) -> "DynamicApexIndex":
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()
