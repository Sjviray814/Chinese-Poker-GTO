import random
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT), str(ROOT / "build")]

import solver as S  # noqa: E402


def random_position(rng, turns=None):
    """(state, burned cards). A real position: deal a game and play some turns, mostly sensible, sometimes random."""
    deck = S.make_deck()
    rng.shuffle(deck)
    st = S.State(hands=(tuple(deck[:6]), tuple(deck[6:11])), tables=(((),) * 4, ((),) * 4),
                 burned=(False, False), deck_cards=tuple(deck[11:]), deck_pos=0, to_move=0)
    burns = [None, None]
    for _ in range(rng.randrange(0, 41, 2) if turns is None else turns):
        p = st.to_move
        if rng.random() < 0.3:
            a = rng.choice(S.legal_actions(st))
        else:
            a = S.heuristic_action(st.hands[p], st.tables[p], st.tables[1 - p], st.burned[p])
        if a[0] == 'burn':
            burns[p] = a[1]
        st = S.step(st, a)
    return st, burns


def random_state(rng, turns=None):
    return random_position(rng, turns)[0]
