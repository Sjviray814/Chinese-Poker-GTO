"""Drop-in replacement for solver.solve backed by the C++ engine in cpp/.

    cmake -S . -B build -Dpybind11_DIR="$(python -m pybind11 --cmakedir)"
    cmake --build build -j

solver.py stays the readable reference; tests/test_parity.py keeps the two equal.
"""
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "build"))
import _otp  # noqa: E402

ALGOS = {"pimc": _otp.Algo.PIMC, "ismcts": _otp.Algo.ISMCTS, "heuristic": _otp.Algo.HEURISTIC}


def config(algo="pimc", dets=40, iters=100, **params):
    """dets = independent trees, iters = iterations in each, params = fields of _otp.Params."""
    c = _otp.Config()
    c.algo, c.dets, c.iters = ALGOS[algo], dets, iters
    p = _otp.Params()
    for name, value in params.items():
        if not hasattr(p, name):
            raise TypeError(f"unknown parameter {name!r}")
        setattr(p, name, value)
    c.p = p
    return c


def solve(root_hand, root_table, opp_table, root_burned, root_burn_card, opp_burned,
          time_budget=1.0, iters_per_determinization=150, seed=0, algo="pimc",
          trees=None, threads=None, **params):
    """Same arguments and return value as solver.solve: (ranked, trees_run, seconds).

    Give `trees` to run a fixed amount of work instead of a time budget. The
    result then depends only on `seed`, not on the number of threads.
    """
    c = config(algo, trees or 1, iters_per_determinization, **params)
    return _otp.solve([tuple(x) for x in root_hand], root_table, opp_table, root_burned, root_burn_card,
                      opp_burned, c, 0.0 if trees else time_budget, threads or os.cpu_count(), seed)
