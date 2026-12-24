"""The C++ engine must agree with solver.py exactly, not approximately."""
import random

import _otp
import pytest
import solver as S
from conftest import random_state


def test_hand_ranking_orders_every_pair_the_same_way():
    rng = random.Random(1)
    deck = S.make_deck()
    hands = [rng.sample(deck, 5) for _ in range(6000)]
    # Random hands almost never contain these.
    hands += [[(r, 0) for r in rs] for rs in ([14, 13, 12, 11, 10], [14, 5, 4, 3, 2], [9, 8, 7, 6, 5], [14, 9, 7, 3, 2])]
    hands += [[(14, 0), (5, 1), (4, 0), (3, 0), (2, 0)], [(14, 0), (13, 1), (12, 0), (11, 0), (10, 0)]]
    hands += [[(r, s) for s in range(4)] + [(k, 0)] for r in (2, 9, 14) for k in (3, 10)]
    hands += [[(r, 0), (r, 1), (r, 2), (k, 0), (k, 1)] for r in (2, 9, 14) for k in (3, 10)]
    py = [S.hand_rank(h) for h in hands]
    cc = [_otp.hand_rank5(h) for h in hands]
    # Sorting by one key must sort the other, with ties in the same places.
    order = sorted(range(len(hands)), key=lambda i: py[i])
    for a, b in zip(order, order[1:]):
        assert (py[a] < py[b]) == (cc[a] < cc[b]) and (py[a] == py[b]) == (cc[a] == cc[b])


def test_partial_strength():
    rng = random.Random(2)
    deck = [(r, s) for r in range(2, 6) for s in range(4)]  # few ranks, so many pairs
    for _ in range(5000):
        col = rng.sample(deck, rng.randrange(6))
        assert _otp.partial_strength(col) == S.partial_strength(col)


def test_heuristic_picks_the_same_move():
    rng = random.Random(3)
    for _ in range(4000):
        st = random_state(rng)
        args = (st.hands[0], st.tables[0], st.tables[1], st.burned[0])
        assert _otp.heuristic_action(*args) == S.heuristic_action(*args)


@pytest.mark.parametrize("iters,positions", [(60, 60), (400, 12)])
def test_tree_search_is_identical(iters, positions):
    rng = random.Random(iters)
    for _ in range(positions):
        st = random_state(rng)
        want = S.mcts_search(st, 0, iters)
        got = _otp.pimc_tree(st.hands[0], st.hands[1], st.tables[0], st.tables[1], *st.burned,
                             st.deck_cards[st.deck_pos:], iters)
        assert {a: (v, float(x)) for a, v, x in got} == want
        assert [a for a, _, _ in got] == list(want)  # same expansion order too
