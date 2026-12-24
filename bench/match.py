"""Head-to-head matches with a confidence interval.

Each deal is played twice with the seats swapped, and the interval is computed
over deals, not games, because the two games of a deal are not independent.

    python bench/match.py 'pimc:40x100' 'heuristic' --deals 2000
    python bench/match.py 'pimc:40x100,rollout_straight_w=0.5' 'pimc:40x100'
"""
import argparse
import math
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import fast_solver as F  # noqa: E402
from fast_solver import _otp  # noqa: E402


def parse(spec):
    """'algo:TREESxITERS,param=value,...'"""
    head, *params = spec.split(",")
    algo, _, size = head.partition(":")
    dets, iters = map(int, size.split("x")) if size else (1, 1)
    return F.config(algo, dets, iters, **{k: float(v) for k, v in (p.split("=") for p in params)})


def match(a, b, deals, seed=1, threads=None):
    """A's score per game (win = 1, no majority = 0.5) and its 95% half-width."""
    pairs = _otp.play_match(parse(a), parse(b), deals, threads or os.cpu_count(), seed)
    scores = [0.5 + x / 4 for x in pairs]
    mean = sum(scores) / deals
    sd = math.sqrt(sum((x - mean) ** 2 for x in scores) / (deals - 1))
    return mean, 1.96 * sd / math.sqrt(deals)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--deals", type=int, default=2000)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    t = time.time()
    m, h = match(args.a, args.b, args.deals, args.seed)
    verdict = "A is stronger" if m - h > 0.5 else "B is stronger" if m + h < 0.5 else "no difference shown"
    print(f"A = {args.a}\nB = {args.b}")
    print(f"A scores {m:.1%} +/- {h:.1%} over {2 * args.deals:,} games ({time.time() - t:.0f}s): {verdict}")
