"""Re-tests the design decisions in PROJECT_TODO.md that were made from 8-10 games.

Writes bench/results.csv. The comparisons and sample sizes were fixed before the
first run. With this many comparisons, expect about one false "difference" in 20.
"""
import csv
import sys
import time
from pathlib import Path

from match import match

BASE = "pimc:20x100"
STUDY = [  # name, A, B, deals
    ("Search vs. heuristic alone", BASE, "heuristic", 2000),
    ("Straight bonus on (0.5) vs. shipped (0)", BASE + ",rollout_straight_w=0.5,tree_straight_w=0.5", BASE, 3000),
    ("Junk penalty off vs. shipped (1.5)", BASE + ",rollout_junk_w=0,tree_junk_w=0", BASE, 3000),
    ("Hand synergy 7 vs. shipped (2)", BASE + ",hand_synergy_w=7", BASE, 3000),
    ("Hand synergy 0 vs. shipped (2)", BASE + ",hand_synergy_w=0", BASE, 3000),
    ("Tie rule off (z=0) vs. shipped (z=2)", BASE + ",significance_z=0", BASE, 3000),
    ("Tie rule z=1.5 vs. shipped (z=2)", BASE + ",significance_z=1.5", BASE, 3000),
    ("4 deep trees (4x500) vs. 20x100", "pimc:4x500", BASE, 3000),
    ("100 shallow trees (100x20) vs. 20x100", "pimc:100x20", BASE, 3000),
    ("5x more search (100x100) vs. 20x100", "pimc:100x100", BASE, 1000),
    ("ISMCTS vs. PIMC, 2,000 iterations", "ismcts:1x2000", BASE, 3000),
    ("ISMCTS vs. PIMC, 10,000 iterations", "ismcts:1x10000", "pimc:100x100", 700),
]

if __name__ == "__main__":
    threads = int(sys.argv[1]) if len(sys.argv) > 1 else None
    out = Path(__file__).with_name("results.csv")
    with out.open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["comparison", "a", "b", "games", "a_score", "ci95_half_width"])
        for name, a, b, deals in STUDY:
            t = time.time()
            m, h = match(a, b, deals, seed=2026, threads=threads)
            w.writerow([name, a, b, 2 * deals, f"{m:.4f}", f"{h:.4f}"])
            f.flush()
            print(f"{name:42s} {m:6.1%} +/- {h:.1%}  ({time.time() - t:.0f}s)", flush=True)
