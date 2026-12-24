# 2-Player Open-Tableau Poker — AI Bot

A Monte Carlo tree search engine and heuristic policy for a custom 2-player,
52-card exhaustion poker variant, plus two browser-based tools for using
and playing against it. `solver.py` is the readable reference; a C++17
engine returns identical answers about 140x faster on one thread.

**On the name of the algorithm:** `solver.py` is Perfect Information Monte
Carlo (PIMC): it deals the hidden cards at random, searches a separate tree
for each deal, and adds up the results. Older notes here call it ISMCTS. The
C++ engine has both PIMC and a true information-set MCTS, which shares one
tree across all deals.

See **[PROJECT_TODO.md](PROJECT_TODO.md)** for the full project writeup:
game rules, architecture, everything validated this session (with real
numbers), things tried and abandoned (with reasons), and a prioritized
roadmap. That document is the best starting point for understanding this
project in depth — this README just covers what's in the repo and how to
run it.

## Contents

- **`solver.py`** — the core engine: hand evaluation, game state machine,
  the heuristic policy, and the ISMCTS/PIMC search. This is the
  authoritative implementation; everything else builds on it.
- **`cpp/`** — the C++17 engine (PIMC and ISMCTS, multithreaded), with
  pybind11 bindings. **`fast_solver.py`** wraps it with the same arguments
  and return value as `solver.solve`.
- **`tests/`** — checks the C++ engine against `solver.py`, move by move.
- **`bench/`** — throughput, head-to-head matches with confidence
  intervals, and the study below.
- **`board_solver.html`** — enter any board/hand state manually and get
  the engine's move recommendation. Self-contained (JS port of the
  engine embedded inline), runs entirely in the browser.
- **`play_vs_bot.html`** — play a full interactive game against the bot
  in the browser, including a post-game reveal of the bot's hidden hand.
- **`research/`** — reusable analysis tooling from the validation work
  behind this project (column win-probability estimation, matchup
  scenario harnesses, the probability-informed scoring experiments,
  etc.), referenced by name throughout PROJECT_TODO.md. Not wired into
  the live bot — kept for anyone continuing the research documented
  there.

## Running it

Both `.html` files are fully self-contained — just open them in a
browser, no build step or server needed.

For the Python engine:

```bash
python3 solver.py       # demo / sanity check, if __main__ block is present
```

Or import and use directly:

```python
import solver as S

ranked, dets, elapsed = S.solve(
    hand, own_table, opp_table,
    own_burned=False, own_burn_card=None, opp_burned=False,
    time_budget=8.0, iters_per_determinization=100,
)
```

### C++ engine

```bash
python3 -m venv .venv && . .venv/bin/activate && pip install pybind11 pytest
cmake -S . -B build -Dpybind11_DIR="$(python -m pybind11 --cmakedir)"
cmake --build build -j
python -m pytest -q tests
python bench/speed.py
python bench/match.py ismcts:1x2000 pimc:20x100 --deals 1000
```

Given the same dealt cards, the C++ tree search matches `solver.py` exactly:
same visit counts, same values. Results depend only on the seed, not on the
number of threads.

| Engine (Apple M6, 12 positions) | Iterations/s | vs. `solver.py` |
|---|---:|---:|
| `solver.py` | 3,665 | 1x |
| C++, 1 thread | 513,948 | 140x |
| C++, 12 threads | 3,660,040 | 999x |

## What the match study found

Several design choices were made from 8 to 10 games. `bench/study.py` replays
them over thousands. Each deal is played twice with seats swapped, and the
interval is 95% over deals. Scores are for the first player named; 50% means no
difference. "20x100" is 20 deals searched for 100 iterations each.

| Comparison | Games | Score |
|---|---:|---:|
| Search vs. heuristic alone | 4,000 | 89.9% ± 0.9% |
| Straight bonus on (0.5) vs. shipped (0) | 6,000 | 51.3% ± 1.2% |
| Junk penalty off vs. shipped (1.5) | 6,000 | 51.6% ± 1.2% |
| Hand synergy 7 vs. shipped (2) | 6,000 | 51.1% ± 1.2% |
| Hand synergy 0 vs. shipped (2) | 6,000 | 51.1% ± 1.2% |
| Tie rule off (z=0) vs. shipped (z=2) | 6,000 | 27.1% ± 1.1% |
| Tie rule z=1.5 vs. shipped (z=2) | 6,000 | 44.4% ± 1.2% |
| 4 deep trees (4x500) vs. 20x100 | 6,000 | 29.8% ± 1.1% |
| 100 shallow trees (100x20) vs. 20x100 | 6,000 | 56.9% ± 1.2% |
| 5x more search (100x100) vs. 20x100 | 2,000 | 56.1% ± 2.1% |
| ISMCTS vs. PIMC, 2,000 iterations | 6,000 | 61.1% ± 1.1% |
| ISMCTS vs. PIMC, 10,000 iterations | 1,400 | 62.8% ± 2.4% |

- **The tie rule matters most.** When the top moves are statistically tied, the
  bot plays the heuristic's choice. The shipped threshold (z=2) looks right: on
  separate deals z=3 scored 49.0% ± 2.1%, and z=4, 6 and 10 fell to 42%, 29%
  and 17%.
- **More deals beat deeper trees** for the same work, and one shared tree
  (ISMCTS) beats both. On new deals, 100x20 scored 55.2% ± 2.5% and ISMCTS
  64.5% ± 2.7%.
- **The two scoring fixes were not the 8-2 wins they looked like.** Turning
  either one off made no clear difference (51-52%); the junk penalty scored
  50.7% ± 2.4% on new deals. They may still make play look more sensible.

These are self-play results at small, fixed budgets (2,000 iterations a move
unless shown). They measure strength against this bot, not against people, and
may differ at larger budgets.

**Applied to the browser tools.** They were still on z=1.5 and 100-120
iterations per deal. At what the 4-second setting manages in JavaScript (about
8,500 iterations a move), z=2 with 20 iterations per deal scored 62.5% ± 3.1%
against the old settings over 800 games, so both pages now use that. They still
run PIMC, not ISMCTS.

## Status

Under active development — see PROJECT_TODO.md's TODO sections for
what's next. The bot has been iteratively refined against real observed
play (not just aggregate win-rate benchmarks), with each change validated
at the actual MCTS search level before being deployed, since this
project found repeatedly that raw self-play performance doesn't always
predict search-level performance.
