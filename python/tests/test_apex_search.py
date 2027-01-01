"""Exhaustive parity tests verifying BOTH Native C++20 ctypes mode AND Pure Python fallback."""

from array import array
import bisect
import random
import unittest

from apex_search import ApexIndex, DynamicApexIndex, is_native_available


class TestApexSearchPython(unittest.TestCase):
    def _run_static_suite(self, force_pure: bool) -> None:
        rng = random.Random(42)
        u_vals = sorted(
            int((max(1e-9, rng.random()) ** -0.85) * 1000.0) if (i % 6 != 0) else 5000
            for i in range(25_000)
        )
        u_arr = array("Q", u_vals)

        with ApexIndex(u_arr, dtype="uint64", _force_pure=force_pure) as idx:
            if not force_pure and is_native_available():
                self.assertTrue(idx.is_native)
            self.assertEqual(len(idx), len(u_vals))
            qs = [0, (1 << 64) - 1, 5000, 5001]
            for _ in range(1500):
                k = u_vals[rng.randrange(len(u_vals))] + rng.choice((-1, 0, 1))
                qs.append(max(0, k))
            for q in qs:
                rlb = bisect.bisect_left(u_vals, q)
                rub = bisect.bisect_right(u_vals, q)
                self.assertEqual(idx.lower_bound(q), rlb)
                self.assertEqual(idx.upper_bound(q), rub)
                self.assertEqual(q in idx, rub > rlb)
            batch_lb = idx.lower_bound_batch(qs)
            batch_ub = idx.upper_bound_batch(qs)
            for q, lb, ub in zip(qs, batch_lb, batch_ub):
                self.assertEqual(lb, bisect.bisect_left(u_vals, q))
                self.assertEqual(ub, bisect.bisect_right(u_vals, q))

        # Signed int64
        i_vals = [i * 7 - 35_000 for i in range(10_000)]
        with ApexIndex(i_vals, dtype="int64", _force_pure=force_pure) as iidx:
            for q in (-(1 << 62), -40_000, -35_000, -7, 0, 12345, (1 << 62)):
                self.assertEqual(iidx.lower_bound(q), bisect.bisect_left(i_vals, q))
                self.assertEqual(iidx.upper_bound(q), bisect.bisect_right(i_vals, q))

        # IEEE-754 float64
        f_vals = [-100.0 + (i // 3) * 0.03125 for i in range(10_000)]
        with ApexIndex(f_vals, dtype="float64", _force_pure=force_pure) as fidx:
            for q in (-999.0, -100.0, -0.0, 0.0, 12.5, 12.51, 999.0):
                self.assertEqual(fidx.lower_bound(q), bisect.bisect_left(f_vals, q))
                self.assertEqual(fidx.upper_bound(q), bisect.bisect_right(f_vals, q))

    def _run_dynamic_suite(self, force_pure: bool) -> None:
        init = [i * 5 - 2500 for i in range(800)]
        oracle = list(init)
        rng = random.Random(0xBEEF)
        with DynamicApexIndex(init, dtype="int64", _force_pure=force_pure) as dyn:
            for step in range(3000):
                op = rng.randrange(10)
                if op < 5:
                    k = rng.randrange(-4000, 4000)
                    dyn.insert(k)
                    bisect.insort(oracle, k)
                elif op < 8:
                    k = oracle[rng.randrange(len(oracle))] if (oracle and rng.randrange(2) == 0) else rng.randrange(-4500, 4500)
                    got = dyn.erase_one(k)
                    p = bisect.bisect_left(oracle, k)
                    ref = p < len(oracle) and oracle[p] == k
                    if ref:
                        oracle.pop(p)
                    self.assertEqual(got, ref)
                else:
                    if step % 600 == 0:
                        dyn.compact()
                    k = rng.randrange(-4500, 4500)
                    rlb = bisect.bisect_left(oracle, k)
                    rub = bisect.bisect_right(oracle, k)
                    self.assertEqual(dyn.lower_bound(k), rlb)
                    self.assertEqual(dyn.upper_bound(k), rub)
                    self.assertEqual(dyn.count(k), rub - rlb)
                    self.assertEqual(k in dyn, rub > rlb)
                self.assertEqual(len(dyn), len(oracle))
            dyn.compact()
            self.assertEqual(len(dyn), len(oracle))

    def test_native_mode(self) -> None:
        self._run_static_suite(force_pure=False)
        self._run_dynamic_suite(force_pure=False)

    def test_pure_python_fallback(self) -> None:
        self._run_static_suite(force_pure=True)
        self._run_dynamic_suite(force_pure=True)


if __name__ == "__main__":
    unittest.main()
