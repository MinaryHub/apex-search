"""ctypes loader for libapex_search (C99 ABI) with zero-copy NumPy/array/buffer support."""

from __future__ import annotations

import ctypes
import os
import platform
from pathlib import Path
from typing import Optional

_LIB: Optional[ctypes.CDLL] = None
_TRIED = False


def _candidate_paths() -> list[Path]:
    paths: list[Path] = []
    env_p = os.environ.get("APEX_SEARCH_LIB")
    if env_p:
        paths.append(Path(env_p))

    pkg_dir = Path(__file__).resolve().parent
    sys_name = platform.system().lower()
    if sys_name == "linux":
        names = ["libapex_search.so"]
    elif sys_name == "darwin":
        names = ["libapex_search.dylib"]
    elif sys_name == "windows":
        names = ["apex_search.dll", "libapex_search.dll"]
    else:
        names = ["libapex_search.so"]

    for name in names:
        paths.append(pkg_dir / "_lib" / name)
        paths.append(pkg_dir / name)
        # Repo checkout fallback: <repo>/build/libapex_search.so
        paths.append(pkg_dir.parent.parent / "build" / name)
    return paths


def _configure_signatures(lib: ctypes.CDLL) -> None:
    vp = ctypes.c_void_p
    sz = ctypes.c_size_t
    bl = ctypes.c_bool

    lib.apex_version.argtypes = []
    lib.apex_version.restype = ctypes.c_char_p

    for tag, ctype in (("u64", ctypes.c_uint64), ("i64", ctypes.c_int64), ("f64", ctypes.c_double)):
        ptr_t = ctypes.POINTER(ctype)
        sz_ptr = ctypes.POINTER(sz)

        getattr(lib, f"apex_{tag}_new").argtypes = [ptr_t, sz]
        getattr(lib, f"apex_{tag}_new").restype = vp
        getattr(lib, f"apex_{tag}_free").argtypes = [vp]
        getattr(lib, f"apex_{tag}_free").restype = None
        getattr(lib, f"apex_{tag}_size").argtypes = [vp]
        getattr(lib, f"apex_{tag}_size").restype = sz
        getattr(lib, f"apex_{tag}_memory_bytes").argtypes = [vp]
        getattr(lib, f"apex_{tag}_memory_bytes").restype = sz
        getattr(lib, f"apex_{tag}_router_mode").argtypes = [vp]
        getattr(lib, f"apex_{tag}_router_mode").restype = ctypes.c_char_p
        getattr(lib, f"apex_{tag}_lower_bound").argtypes = [vp, ctype]
        getattr(lib, f"apex_{tag}_lower_bound").restype = sz
        getattr(lib, f"apex_{tag}_upper_bound").argtypes = [vp, ctype]
        getattr(lib, f"apex_{tag}_upper_bound").restype = sz
        getattr(lib, f"apex_{tag}_contains").argtypes = [vp, ctype]
        getattr(lib, f"apex_{tag}_contains").restype = bl
        getattr(lib, f"apex_{tag}_lower_bound_batch").argtypes = [vp, ptr_t, sz, sz_ptr]
        getattr(lib, f"apex_{tag}_lower_bound_batch").restype = None
        getattr(lib, f"apex_{tag}_upper_bound_batch").argtypes = [vp, ptr_t, sz, sz_ptr]
        getattr(lib, f"apex_{tag}_upper_bound_batch").restype = None

        getattr(lib, f"apex_dyn_{tag}_new").argtypes = []
        getattr(lib, f"apex_dyn_{tag}_new").restype = vp
        getattr(lib, f"apex_dyn_{tag}_from_sorted").argtypes = [ptr_t, sz]
        getattr(lib, f"apex_dyn_{tag}_from_sorted").restype = vp
        getattr(lib, f"apex_dyn_{tag}_free").argtypes = [vp]
        getattr(lib, f"apex_dyn_{tag}_free").restype = None
        getattr(lib, f"apex_dyn_{tag}_insert").argtypes = [vp, ctype]
        getattr(lib, f"apex_dyn_{tag}_insert").restype = None
        getattr(lib, f"apex_dyn_{tag}_erase_one").argtypes = [vp, ctype]
        getattr(lib, f"apex_dyn_{tag}_erase_one").restype = bl
        getattr(lib, f"apex_dyn_{tag}_compact").argtypes = [vp]
        getattr(lib, f"apex_dyn_{tag}_compact").restype = None
        getattr(lib, f"apex_dyn_{tag}_lower_bound").argtypes = [vp, ctype]
        getattr(lib, f"apex_dyn_{tag}_lower_bound").restype = sz
        getattr(lib, f"apex_dyn_{tag}_upper_bound").argtypes = [vp, ctype]
        getattr(lib, f"apex_dyn_{tag}_upper_bound").restype = sz
        getattr(lib, f"apex_dyn_{tag}_count").argtypes = [vp, ctype]
        getattr(lib, f"apex_dyn_{tag}_count").restype = sz
        getattr(lib, f"apex_dyn_{tag}_contains").argtypes = [vp, ctype]
        getattr(lib, f"apex_dyn_{tag}_contains").restype = bl
        getattr(lib, f"apex_dyn_{tag}_lower_bound_batch").argtypes = [vp, ptr_t, sz, sz_ptr]
        getattr(lib, f"apex_dyn_{tag}_lower_bound_batch").restype = None
        getattr(lib, f"apex_dyn_{tag}_size").argtypes = [vp]
        getattr(lib, f"apex_dyn_{tag}_size").restype = sz
        getattr(lib, f"apex_dyn_{tag}_memory_bytes").argtypes = [vp]
        getattr(lib, f"apex_dyn_{tag}_memory_bytes").restype = sz


def load_native() -> Optional[ctypes.CDLL]:
    global _LIB, _TRIED
    if _TRIED:
        return _LIB
    _TRIED = True
    if os.environ.get("APEX_SEARCH_DISABLE_NATIVE") == "1":
        return None
    for path in _candidate_paths():
        if path.is_file():
            try:
                lib = ctypes.CDLL(str(path))
                _configure_signatures(lib)
                _LIB = lib
                return _LIB
            except OSError:
                continue
    for fallback_name in ("libapex_search.so", "libapex_search.dylib", "apex_search.dll"):
        try:
            lib = ctypes.CDLL(fallback_name)
            _configure_signatures(lib)
            _LIB = lib
            return _LIB
        except OSError:
            continue
    return None
