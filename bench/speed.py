"""Search throughput: solver.py against the C++ engine on the same positions."""
import argparse
import os
import random
import statistics
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT), str(ROOT / "tests")]

import fast_solver as F  # noqa: E402
import solver as S  # noqa: E402
from conftest import random_position  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--seconds", type=float, default=0.5, help="per position, per engine")
ap.add_argument("--positions", type=int, default=12)
ap.add_argument("--iters", type=int, default=150)
a = ap.parse_args()

rng = random.Random(0)
cores = os.cpu_count()
rates = {"solver.py": [], "C++ 1 thread": [], f"C++ {cores} threads": []}
for i in range(a.positions):
    st, burns = random_position(rng, turns=8 + 2 * (i % 12))
    args = (st.hands[0], st.tables[0], st.tables[1], st.burned[0], burns[0], st.burned[1], a.seconds, a.iters)
    if F.solve(*args[:6], trees=1)[1] == 0:
        continue  # opening rule, nothing to time
    for name, fn in (("solver.py", lambda: S.solve(*args, seed=1)),
                     ("C++ 1 thread", lambda: F.solve(*args, threads=1)),
                     (f"C++ {cores} threads", lambda: F.solve(*args, threads=cores))):
        t = time.perf_counter()
        _, trees, _ = fn()
        rates[name].append(trees * a.iters / (time.perf_counter() - t))
base = statistics.geometric_mean(rates["solver.py"])
print(f"{len(rates['solver.py'])} positions, {a.seconds}s each, {a.iters} iterations per tree")
for name, r in rates.items():
    g = statistics.geometric_mean(r)
    print(f"{name:16s} {g:12,.0f} iterations/s  {g / base:7.1f}x")
