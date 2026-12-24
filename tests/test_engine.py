"""Properties of the C++ engine that have no Python counterpart."""
import random

import _otp
import fast_solver as F
import pytest
import solver as S
from conftest import random_position


def view(pos):
    st, burns = pos
    return st.hands[0], st.tables[0], st.tables[1], st.burned[0], burns[0], st.burned[1]


@pytest.mark.parametrize("algo", ["pimc", "ismcts"])
def test_fixed_work_gives_the_same_answer_on_any_thread_count(algo):
    rng = random.Random(4)
    for _ in range(5):
        pos = random_position(rng, turns=16)
        runs = [F.solve(*view(pos), trees=24, seed=9, threads=t, algo=algo)[0] for t in (1, 2, 7)]
        assert runs[0] == runs[1] == runs[2]


@pytest.mark.parametrize("algo", ["pimc", "ismcts"])
def test_only_legal_moves_and_no_lost_iterations(algo):
    rng = random.Random(5)
    for _ in range(40):
        pos = random_position(rng, turns=rng.randrange(8, 41, 2))
        st = pos[0]
        if min(map(len, st.tables[0])) == 0 and sum(map(len, st.tables[0])) < 4:
            continue  # opening rule: no search
        ranked, trees, _ = F.solve(*view(pos), trees=6, iters_per_determinization=80, algo=algo)
        assert {a for a, _, _ in ranked} <= set(S.legal_actions(st))
        assert trees == 6 and sum(v for _, _, v in ranked) == 6 * 80
        assert all(0 <= w <= 1 for _, w, _ in ranked)


@pytest.mark.parametrize("algo", ["pimc", "ismcts"])
def test_finds_the_winning_last_card(algo):
    # Two columns won, two lost, so the hidden hands decide. Our last column
    # needs the fourth 9 to beat a full house; anything else loses the game.
    mine = [[(14, 0), (14, 1), (14, 2), (13, 0), (13, 1)], [(12, 0), (12, 1), (12, 2), (11, 0), (11, 1)],
            [(2, 0), (3, 1), (4, 2), (6, 3), (7, 0)], [(9, 0), (9, 1), (9, 2), (2, 1)]]
    theirs = [[(3, 0), (4, 0), (5, 1), (7, 1), (8, 0)], [(3, 2), (4, 1), (5, 2), (7, 2), (8, 1)],
              [(10, 0), (10, 1), (10, 2), (6, 0), (6, 1)], [(13, 2), (13, 3), (12, 3), (11, 3), (8, 2)]]
    hand = [(9, 3), (2, 2), (3, 3), (4, 3), (5, 3), (7, 3)]
    ranked, _, _ = F.solve(hand, mine, theirs, True, (2, 3), True, trees=40, iters_per_determinization=50, algo=algo)
    assert ranked[0][0][0] == "play" and ranked[0][1] == 1.0


def test_a_bot_against_itself_is_exactly_even():
    c = F.config("pimc", dets=3, iters=30)
    h = F.config("heuristic")
    assert sum(_otp.play_match(h, h, 500, 4)) == 0  # seats swapped on the same deal
    assert abs(sum(_otp.play_match(c, c, 200, 4))) < 120


def test_rejects_impossible_boards():
    hand, mine, theirs, *rest = view(random_position(random.Random(6), turns=16))
    with pytest.raises(ValueError):
        F.solve(hand[:5], mine, theirs, *rest, trees=1)
    with pytest.raises(ValueError):
        F.solve(hand[:5] + (hand[0],), mine, theirs, *rest, trees=1)
    burned, _, opp_burned = rest
    with pytest.raises(ValueError):
        F.solve(hand, mine, theirs, True, None, opp_burned, trees=1)
