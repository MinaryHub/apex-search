"""100% Pure Python 3.9+ fallback engine (Exact PLA + FLAT_AFFINE/FLAT_LOG + 3-tier dynamic)."""

from __future__ import annotations

import bisect
import struct
from typing import Iterable, List, Sequence, Tuple

_WINDOW = 32
_EPS = (_WINDOW // 2) - 2  # 14
_U64_MAX = (1 << 64) - 1
_SIGN_BIT = 1 << 63


def to_u64(val, dtype: str) -> int:
    if dtype == "uint64":
        return int(val)
    if dtype == "int64":
        return (int(val) & _U64_MAX) ^ _SIGN_BIT
    # float64 (IEEE-754 order-preserving bijection, normalizing -0.0 -> +0.0)
    bits = struct.unpack("<Q", struct.pack("<d", float(val)))[0]
    if bits == _SIGN_BIT:
        bits = 0
    sign_mask = _U64_MAX if (bits >> 63) else 0
    return bits ^ (sign_mask | _SIGN_BIT)


class PureStaticIndex:
    def __init__(self, sorted_data: Sequence, dtype: str) -> None:
        self.dtype = dtype
        self.ukeys = [to_u64(x, dtype) for x in sorted_data]
        self.n = len(self.ukeys)
        self.seg_keys: List[int] = []
        self.seg_slopes: List[int] = []
        self.seg_bases: List[int] = []
        self.router_mode = "PURE_PY_DIRECT"
        self.affine_lo = 0
        self.affine_span = 1
        self.affine_mul = 0
        self.router: List[int] = []

        if self.n <= 64:
            self.min_key = self.ukeys[0] if self.n else 0
            self.max_key = self.ukeys[-1] if self.n else 0
            self.max_leaf_start = 0
            return

        self.min_key = self.ukeys[0]
        self.max_key = self.ukeys[-1]
        self.max_leaf_start = self.n - _WINDOW
        self._build_pla()
        self._build_router()

    @staticmethod
    def _try_intersect(x: int, y: int, x0: int, y0: int, lo_n: int, lo_d: int, hi_n: int, hi_d: int):
        dx = x - x0
        if dx == 0:
            diff = y - y0
            return (True, lo_n, lo_d, hi_n, hi_d) if (-_EPS <= diff <= _EPS) else (False, lo_n, lo_d, hi_n, hi_d)
        dy = y - y0
        c_lo_n = dy - _EPS
        c_hi_n = dy + _EPS
        if c_hi_n < 0:
            return (False, lo_n, lo_d, hi_n, hi_d)
        n_lo_n, n_lo_d = lo_n, lo_d
        if c_lo_n > 0 and c_lo_n * lo_d > lo_n * dx:
            n_lo_n, n_lo_d = c_lo_n, dx
        n_hi_n, n_hi_d = hi_n, hi_d
        if c_hi_n * hi_d < hi_n * dx:
            n_hi_n, n_hi_d = c_hi_n, dx
        if n_lo_n * n_hi_d > n_hi_n * n_lo_d:
            return (False, lo_n, lo_d, hi_n, hi_d)
        return (True, n_lo_n, n_lo_d, n_hi_n, n_hi_d)

    def _emit_verified(self, runs: List[Tuple[int, int]], r_start: int, r_end: int, x0: int,
                       lo_n: int, lo_d: int, hi_n: int, hi_d: int) -> None:
        slope_q63 = 0
        if r_start < r_end:
            q_lo = 0 if lo_n <= 0 else min(_U64_MAX, (lo_n << 63) // lo_d)
            q_hi = 0 if hi_n <= 0 else min(_U64_MAX, (hi_n << 63) // hi_d)
            if q_lo > q_hi:
                q_lo = q_hi
            slope_q63 = (q_lo + q_hi) >> 1

        min_err = 1 << 62
        max_err = -(1 << 62)
        for j in range(r_start, r_end + 1):
            xr, p = runs[j]
            xl = x0 if j == r_start else (runs[j - 1][0] + 1)
            e1 = p - (((xl - x0) * slope_q63) >> 63)
            if e1 < min_err:
                min_err = e1
            if e1 > max_err:
                max_err = e1
            if xr != xl:
                e2 = p - (((xr - x0) * slope_q63) >> 63)
                if e2 < min_err:
                    min_err = e2
                if e2 > max_err:
                    max_err = e2

        if max_err - min_err <= _WINDOW:
            self.seg_keys.append(x0)
            self.seg_slopes.append(slope_q63)
            self.seg_bases.append(min_err)
            return

        mid = r_start + (r_end - r_start) // 2
        self._rebuild_slice(runs, r_start, mid, x0)
        self._rebuild_slice(runs, mid + 1, r_end, runs[mid][0] + 1)

    def _rebuild_slice(self, runs: List[Tuple[int, int]], begin: int, end: int, first_x0: int) -> None:
        r_start = begin
        cur_x0 = first_x0
        while r_start <= end:
            y0 = runs[r_start][1]
            lo_n, lo_d, hi_n, hi_d = 0, 1, 2, 1
            if runs[r_start][0] > cur_x0:
                _, lo_n, lo_d, hi_n, hi_d = self._try_intersect(runs[r_start][0], y0, cur_x0, y0, lo_n, lo_d, hi_n, hi_d)
            r_end = r_start
            for j in range(r_start + 1, end + 1):
                xl = runs[j - 1][0] + 1
                xr, yj = runs[j]
                ok, t_ln, t_ld, t_hn, t_hd = self._try_intersect(xl, yj, cur_x0, y0, lo_n, lo_d, hi_n, hi_d)
                if ok and xr != xl:
                    ok, t_ln, t_ld, t_hn, t_hd = self._try_intersect(xr, yj, cur_x0, y0, t_ln, t_ld, t_hn, t_hd)
                if not ok:
                    break
                lo_n, lo_d, hi_n, hi_d = t_ln, t_ld, t_hn, t_hd
                r_end = j
            self._emit_verified(runs, r_start, r_end, cur_x0, lo_n, lo_d, hi_n, hi_d)
            cur_x0 = runs[r_end][0] + 1
            r_start = r_end + 1

    def _build_pla(self) -> None:
        ukeys = self.ukeys
        prev_v = ukeys[0]
        prev_pos = 0
        runs: List[Tuple[int, int]] = [(prev_v, 0)]
        x0, y0 = prev_v, 0
        lo_n, lo_d, hi_n, hi_d = 0, 1, 2, 1

        for i in range(1, self.n):
            cur_v = ukeys[i]
            if cur_v == prev_v:
                continue
            xl = prev_v + 1
            ok = True
            t_ln, t_ld, t_hn, t_hd = lo_n, lo_d, hi_n, hi_d
            if i > prev_pos + 1 and cur_v != xl:
                ok, t_ln, t_ld, t_hn, t_hd = self._try_intersect(xl, i, x0, y0, t_ln, t_ld, t_hn, t_hd)
            if ok:
                ok, t_ln, t_ld, t_hn, t_hd = self._try_intersect(cur_v, i, x0, y0, t_ln, t_ld, t_hn, t_hd)
            if ok:
                lo_n, lo_d, hi_n, hi_d = t_ln, t_ld, t_hn, t_hd
                runs.append((cur_v, i))
            else:
                self._emit_verified(runs, 0, len(runs) - 1, x0, lo_n, lo_d, hi_n, hi_d)
                runs = [(cur_v, i)]
                x0, y0 = xl, i
                lo_n, lo_d, hi_n, hi_d = 0, 1, 2, 1
                if cur_v != x0:
                    _, lo_n, lo_d, hi_n, hi_d = self._try_intersect(cur_v, y0, x0, y0, lo_n, lo_d, hi_n, hi_d)
            prev_v = cur_v
            prev_pos = i
        self._emit_verified(runs, 0, len(runs) - 1, x0, lo_n, lo_d, hi_n, hi_d)

    def _build_router(self) -> None:
        s_cnt = len(self.seg_keys)
        if s_cnt <= 32:
            self.router_mode = "PURE_PY_DIRECT"
            return
        b_cnt = 256
        while b_cnt < s_cnt * 4 and b_cnt < 65536:
            b_cnt <<= 1
        lo = self.seg_keys[0]
        hi = self.seg_keys[-1]
        span = (hi - lo) if hi > lo else 1
        mul = min(_U64_MAX, ((b_cnt - 1) << 64) // span)
        tbl = [s_cnt - 1] * (b_cnt + 1)
        si = 0
        for b in range(b_cnt):
            while si < s_cnt:
                u = self.seg_keys[si] - lo
                if u > span:
                    u = span
                if ((u * mul) >> 64) < b:
                    si += 1
                else:
                    break
            tbl[b] = 0 if si == 0 else (si - 1)
        tbl[b_cnt] = s_cnt - 1
        self.affine_lo = lo
        self.affine_span = span
        self.affine_mul = mul
        self.router = tbl
        self.router_mode = "PURE_PY_FLAT_AFFINE"

    def memory_bytes(self) -> int:
        return 128 + len(self.seg_keys) * 24 + len(self.router) * 4

    def lower_bound(self, key) -> int:
        if self.n == 0:
            return 0
        u = to_u64(key, self.dtype)
        if u > self.max_key:
            return self.n
        if self.n <= 64:
            return bisect.bisect_left(self.ukeys, u)
        ck = self.min_key if u < self.min_key else u
        if self.router:
            du = 0 if ck <= self.affine_lo else (ck - self.affine_lo)
            if du > self.affine_span:
                du = self.affine_span
            b = (du * self.affine_mul) >> 64
            s_lo = self.router[b]
            s_hi = self.router[b + 1]
            s = bisect.bisect_right(self.seg_keys, ck, s_lo, s_hi + 1) - 1
            if s < s_lo:
                s = s_lo
        else:
            s = bisect.bisect_right(self.seg_keys, ck) - 1
            if s < 0:
                s = 0
        dy = ((ck - self.seg_keys[s]) * self.seg_slopes[s]) >> 63
        L = self.seg_bases[s] + dy
        if L < 0:
            L = 0
        elif L > self.max_leaf_start:
            L = self.max_leaf_start
        return bisect.bisect_left(self.ukeys, u, L, L + _WINDOW)

    def upper_bound(self, key) -> int:
        if self.n == 0:
            return 0
        u = to_u64(key, self.dtype)
        if u >= self.max_key:
            return self.n
        return self.lower_bound_u64(u + 1)

    def lower_bound_u64(self, u: int) -> int:
        if u > self.max_key:
            return self.n
        if self.n <= 64:
            return bisect.bisect_left(self.ukeys, u)
        ck = self.min_key if u < self.min_key else u
        if self.router:
            du = 0 if ck <= self.affine_lo else (ck - self.affine_lo)
            if du > self.affine_span:
                du = self.affine_span
            b = (du * self.affine_mul) >> 64
            s_lo = self.router[b]
            s_hi = self.router[b + 1]
            s = bisect.bisect_right(self.seg_keys, ck, s_lo, s_hi + 1) - 1
            if s < s_lo:
                s = s_lo
        else:
            s = bisect.bisect_right(self.seg_keys, ck) - 1
            if s < 0:
                s = 0
        dy = ((ck - self.seg_keys[s]) * self.seg_slopes[s]) >> 63
        L = self.seg_bases[s] + dy
        if L < 0:
            L = 0
        elif L > self.max_leaf_start:
            L = self.max_leaf_start
        return bisect.bisect_left(self.ukeys, u, L, L + _WINDOW)

    def contains(self, key) -> bool:
        p = self.lower_bound(key)
        return p < self.n and self.ukeys[p] == to_u64(key, self.dtype)


class PureDynamicIndex:
    _L0_CAP = 2048

    def __init__(self, sorted_data: Sequence, dtype: str) -> None:
        self.dtype = dtype
        self._l2: List[int] = [to_u64(x, dtype) for x in sorted_data]
        self._add: List[int] = []
        self._del: List[int] = []
        self._live = len(self._l2)

    def insert(self, key) -> None:
        u = to_u64(key, self.dtype)
        p = bisect.bisect_left(self._del, u)
        if p < len(self._del) and self._del[p] == u:
            self._del.pop(p)
            self._live += 1
            return
        bisect.insort(self._add, u)
        self._live += 1
        if len(self._add) >= self._L0_CAP:
            self.compact()

    def erase_one(self, key) -> bool:
        if self._live == 0:
            return False
        u = to_u64(key, self.dtype)
        p = bisect.bisect_left(self._add, u)
        if p < len(self._add) and self._add[p] == u:
            self._add.pop(p)
            self._live -= 1
            return True
        avail = bisect.bisect_right(self._l2, u) - bisect.bisect_left(self._l2, u)
        if avail == 0:
            return False
        del_cnt = bisect.bisect_right(self._del, u) - bisect.bisect_left(self._del, u)
        if del_cnt >= avail:
            return False
        bisect.insort(self._del, u)
        self._live -= 1
        if len(self._del) >= self._L0_CAP:
            self.compact()
        return True

    def lower_bound(self, key) -> int:
        u = to_u64(key, self.dtype)
        return bisect.bisect_left(self._l2, u) + bisect.bisect_left(self._add, u) - bisect.bisect_left(self._del, u)

    def upper_bound(self, key) -> int:
        u = to_u64(key, self.dtype)
        return bisect.bisect_right(self._l2, u) + bisect.bisect_right(self._add, u) - bisect.bisect_right(self._del, u)

    def count(self, key) -> int:
        return self.upper_bound(key) - self.lower_bound(key)

    def contains(self, key) -> bool:
        return self.count(key) > 0

    def compact(self) -> None:
        if not self._add and not self._del:
            return
        merged = sorted(self._l2 + self._add)
        out: List[int] = []
        id_idx = 0
        dlen = len(self._del)
        for v in merged:
            if id_idx < dlen and self._del[id_idx] == v:
                id_idx += 1
            else:
                out.append(v)
        self._l2 = out
        self._add.clear()
        self._del.clear()

    def size(self) -> int:
        return self._live

    def memory_bytes(self) -> int:
        return (len(self._l2) + len(self._add) + len(self._del)) * 8
