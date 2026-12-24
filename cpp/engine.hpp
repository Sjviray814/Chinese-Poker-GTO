// C++17 port of the search core in solver.py.
//
// solver.py is the reference implementation. Every function here with a Python
// counterpart returns the same answer, including tie-breaks: for a given deal
// the PIMC tree search is deterministic, and tests/test_parity.py checks that
// visit counts and values are exactly equal, not approximately equal.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace otp {

// A card is 4 * (rank - 2) + suit, so 0..51.
using Card = uint8_t;
inline int rank_of(Card c) { return (c >> 2) + 2; }
inline int suit_of(Card c) { return c & 3; }

struct Column {
  std::array<Card, 5> c{};
  uint8_t n = 0;
  uint64_t mask() const {
    uint64_t m = 0;
    for (int i = 0; i < n; ++i) m |= 1ull << c[i];
    return m;
  }
};
struct Hand {
  std::array<Card, 6> c{};
  uint8_t n = 0;
  void remove(Card x) {  // keeps order: ties are broken by position in hand
    int j = 0;
    for (int i = 0; i < n; ++i)
      if (c[i] != x) c[j++] = c[i];
    n = static_cast<uint8_t>(j);
  }
  void add(Card x) {
    if (n >= 6) throw std::logic_error("hand overflow");
    c[n++] = x;
  }
};
using Table = std::array<Column, 4>;
struct Deck {
  std::array<Card, 52> c{};
  uint8_t n = 0;
};

struct State {
  std::array<Hand, 2> hands;
  std::array<Table, 2> tables;
  std::array<bool, 2> burned{};
  uint8_t deck_pos = 0;
  uint8_t to_move = 0;
  bool done = false;
};

struct Action {
  Card card = 0;
  int8_t slot = -1;  // -1 means burn
  bool operator==(const Action& o) const { return card == o.card && slot == o.slot; }
  int key() const { return card * 5 + (slot + 1); }
};

struct Params {  // defaults are the values shipped in solver.py
  double rollout_straight_w = 0.0;
  double rollout_junk_w = 1.5;
  double tree_straight_w = 0.0;
  double tree_junk_w = 1.5;
  double hand_synergy_w = 2.0;
  double uct_c = 1.4;
  double significance_z = 2.0;
};

// ---- hand evaluation ------------------------------------------------------

// Five-card hands only. Larger is better; equal means a tie.
inline uint32_t hand_rank5(const Card* h) {
  uint8_t cnt[15] = {0};
  int suit_bits = 0;
  uint32_t rank_bits = 0;
  for (int i = 0; i < 5; ++i) {
    ++cnt[rank_of(h[i])];
    suit_bits |= 1 << suit_of(h[i]);
    rank_bits |= 1u << rank_of(h[i]);
  }
  const bool flush = (suit_bits & (suit_bits - 1)) == 0;
  // Ranks ordered by (count desc, rank desc): the comparison order for every category.
  int order[5], m = 0, top = 0, second = 0;
  for (int want = 4; want >= 1; --want)
    for (int r = 14; r >= 2; --r)
      if (cnt[r] == want) {
        if (m == 0) top = want;
        if (m == 1) second = want;
        order[m++] = r;
      }
  uint32_t kick = 0;
  for (int i = 0; i < 5; ++i) kick = (kick << 4) | static_cast<uint32_t>(i < m ? order[i] : 0);
  int straight = 0;
  if (m == 5) {
    if (order[0] - order[4] == 4) straight = order[0];
    else if (rank_bits == ((1u << 14) | (1u << 5) | (1u << 4) | (1u << 3) | (1u << 2))) straight = 5;
  }
  auto pack = [](uint32_t cat, uint32_t k) { return (cat << 20) | k; };
  if (straight && flush) return pack(8, static_cast<uint32_t>(straight));
  if (top == 4) return pack(7, kick);
  if (top == 3 && second == 2) return pack(6, kick);
  if (flush) return pack(5, kick);
  if (straight) return pack(4, static_cast<uint32_t>(straight));
  if (top == 3) return pack(3, kick);
  if (top == 2 && second == 2) return pack(2, kick);
  if (top == 2) return pack(1, kick);
  return pack(0, kick);
}

inline int partial_strength(const Column& col) {
  if (col.n == 0) return -1;
  int equal_pairs = 0;  // matching pairs of cards: 1 pair->1, two pair->2, trips->3, full house->4, quads->6
  for (int i = 0; i < col.n; ++i)
    for (int j = i + 1; j < col.n; ++j) equal_pairs += rank_of(col.c[i]) == rank_of(col.c[j]);
  switch (equal_pairs) {
    case 0: return 0;
    case 1: return 1;
    case 2: return 2;
    case 6: return 7;
    default: return 3;  // trips; the reference also scores a full house as 3 here
  }
}

// fit_score and fit_score_hand_aware from solver.py. hand_matches = 0 and
// synergy = 0 gives the rollout version. Built with -ffp-contract=off so
// rounding, and therefore ties, match CPython.
inline double fit_score(Card card, const Column& col, int hand_matches, double synergy,
                        double straight_w, double junk_w) {
  const int n = col.n, r = rank_of(card), s = suit_of(card);
  if (n >= 5) return -999;
  if (n == 0) return r * 0.05 + hand_matches * synergy;
  int rm = 0, sm = 0, mind = 99;
  bool pair = false;
  for (int i = 0; i < n; ++i) {
    const int rr = rank_of(col.c[i]);
    rm += rr == r;
    sm += suit_of(col.c[i]) == s;
    mind = std::min(mind, std::abs(r - rr));
    for (int j = 0; j < i; ++j) pair |= rank_of(col.c[j]) == rr;
  }
  double score = rm * 12 + sm + hand_matches * synergy;
  if (mind <= 4) score += (5 - mind) * straight_w;
  score += r * 0.05;
  if (rm == 0 && !pair) score -= n * junk_w;
  return score;
}

// ---- rules ----------------------------------------------------------------

inline State step(const State& st, Action a, const Deck& deck) {
  State n = st;
  const int p = st.to_move, q = 1 - p;
  n.hands[p].remove(a.card);
  if (a.slot < 0) {
    n.burned[p] = true;
  } else {
    Column& col = n.tables[p][a.slot];
    if (col.n >= 5) throw std::logic_error("column overflow");
    col.c[col.n++] = a.card;
  }
  if (st.deck_pos < deck.n) {
    n.hands[q].add(deck.c[st.deck_pos]);
    ++n.deck_pos;
  } else {
    n.done = true;
  }
  n.to_move = static_cast<uint8_t>(q);
  return n;
}

struct ActionList {
  std::array<Action, 30> a;
  int n = 0;
  void push(Action x) { a[n++] = x; }
};

inline ActionList legal_actions(const State& st) {
  const int p = st.to_move;
  const Table &mine = st.tables[p], &theirs = st.tables[1 - p];
  int slots[4], ns = 0;
  uint64_t seen_a[4], seen_b[4];
  for (int i = 0; i < 4; ++i) {
    if (mine[i].n >= 5) continue;
    const uint64_t a = mine[i].mask(), b = theirs[i].mask();
    bool dup = false;  // only two empty-v-empty columns can really be equal
    for (int k = 0; k < ns; ++k) dup |= seen_a[k] == a && seen_b[k] == b;
    if (dup) continue;
    seen_a[ns] = a; seen_b[ns] = b;
    slots[ns++] = i;
  }
  ActionList out;
  const Hand& h = st.hands[p];
  for (int i = 0; i < h.n; ++i)
    for (int k = 0; k < ns; ++k) out.push({h.c[i], static_cast<int8_t>(slots[k])});
  if (!st.burned[p])
    for (int i = 0; i < h.n; ++i) out.push({h.c[i], -1});
  return out;
}

inline int evaluate_terminal(const State& st) {  // from player 0's side
  int w0 = 0, w1 = 0;
  auto cmp = [&](const Card* a, const Card* b) {
    const uint32_t x = hand_rank5(a), y = hand_rank5(b);
    w0 += x > y;
    w1 += y > x;
  };
  for (int i = 0; i < 4; ++i) cmp(st.tables[0][i].c.data(), st.tables[1][i].c.data());
  cmp(st.hands[0].c.data(), st.hands[1].c.data());
  return w0 >= 3 ? 1 : w1 >= 3 ? -1 : 0;
}

// ---- policies -------------------------------------------------------------

inline Action heuristic_action(const Hand& hand, const Table& mine, const Table& theirs,
                               bool burned, const Params& P) {
  int plays = 0, first_open = -1, first_empty = -1;
  for (int i = 3; i >= 0; --i) {
    plays += mine[i].n;
    if (mine[i].n < 5) first_open = i;
    if (mine[i].n == 0) first_empty = i;
  }
  if (first_open < 0) return {hand.c[0], -1};
  if (plays < 4 && first_empty >= 0) {
    uint8_t cnt[15] = {0};
    for (int i = 0; i < hand.n; ++i) ++cnt[rank_of(hand.c[i])];
    int pair_rank = 0;
    bool trips = false, non_trip = false;
    for (int r = 2; r <= 14; ++r) {
      if (cnt[r] == 2) pair_rank = r;
      if (cnt[r] >= 3) trips = true;
      else if (cnt[r] > 0) non_trip = true;
    }
    int pick = -1;
    if (trips && non_trip) {
      for (int i = 0; i < hand.n; ++i)
        if (cnt[rank_of(hand.c[i])] < 3 &&
            (pick < 0 || rank_of(hand.c[i]) < rank_of(hand.c[pick]))) pick = i;
    } else if (pair_rank) {
      for (int i = hand.n - 1; i >= 0; --i)
        if (rank_of(hand.c[i]) == pair_rank) pick = i;
    } else {
      for (int i = 0; i < hand.n; ++i)
        if (pick < 0 || rank_of(hand.c[i]) < rank_of(hand.c[pick])) pick = i;
    }
    const Card c = hand.c[pick];
    for (int i = 0; i < 4; ++i)
      if (mine[i].n < 5)
        for (int k = 0; k < mine[i].n; ++k)
          if (rank_of(mine[i].c[k]) == rank_of(c)) return {c, static_cast<int8_t>(i)};
    return {c, static_cast<int8_t>(first_empty)};
  }
  double weak[4];
  for (int i = 0; i < 4; ++i) weak[i] = mine[i].n < 5 ? -partial_strength(theirs[i]) * 3 : 0;
  double hi = -1e18, lo = 1e18;
  Action best{}, worst{};
  for (int k = 0; k < hand.n; ++k) {
    double b = -1e18;
    int slot = -1;
    for (int i = 0; i < 4; ++i) {
      if (mine[i].n >= 5) continue;
      const double v = fit_score(hand.c[k], mine[i], 0, 0.0, P.rollout_straight_w, P.rollout_junk_w) + weak[i];
      if (v >= b) { b = v; slot = i; }  // >= because the reference breaks ties to the higher slot
    }
    if (b > hi) { hi = b; best = {hand.c[k], static_cast<int8_t>(slot)}; }
    if (b < lo) { lo = b; worst = {hand.c[k], -1}; }
  }
  if (!burned && lo < 1.5 && hi < 1.5) return worst;
  return best;
}

inline double action_priority(Action a, const State& st, const Params& P) {
  const int p = st.to_move;
  const Hand& h = st.hands[p];
  int hm = 0;
  for (int i = 0; i < h.n; ++i) hm += h.c[i] != a.card && rank_of(h.c[i]) == rank_of(a.card);
  auto fit = [&](int i) {
    return fit_score(a.card, st.tables[p][i], hm, P.hand_synergy_w, P.tree_straight_w, P.tree_junk_w);
  };
  if (a.slot < 0) {
    bool any = false;
    double best = 0;
    for (int i = 0; i < 4; ++i) {
      if (st.tables[p][i].n >= 5) continue;
      const double v = fit(i);
      if (!any || v > best) best = v;
      any = true;
    }
    return -best;
  }
  return fit(a.slot) + -partial_strength(st.tables[1 - p][a.slot]) * 3;
}

inline int rollout(State s, const Deck& deck, const Params& P) {
  while (!s.done) {
    const int p = s.to_move;
    s = step(s, heuristic_action(s.hands[p], s.tables[p], s.tables[1 - p], s.burned[p], P), deck);
  }
  return evaluate_terminal(s);
}

// ---- random numbers and dealing -------------------------------------------

struct Rng {  // splitmix64: tiny, and any (seed, index) pair gives an independent stream
  uint64_t s;
  explicit Rng(uint64_t seed, uint64_t stream = 0) : s(seed) {
    s = next() ^ (stream * 0xD1342543DE82EF95ull);
    next();
  }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) {  // unbiased
    const uint64_t lim = UINT64_MAX - UINT64_MAX % n;
    uint64_t x;
    do x = next(); while (x >= lim);
    return static_cast<uint32_t>(x % n);
  }
  void shuffle(Card* c, int n) {
    for (int i = n - 1; i > 0; --i) std::swap(c[i], c[below(static_cast<uint32_t>(i + 1))]);
  }
};

// What the player to move can see. They are always player 0.
struct View {
  Hand hand;  // six cards
  Table mine{}, theirs{};
  bool burned = false, opp_burned = false;
  int burn_card = -1;
};

// Every remaining turn uses exactly one card, so the unseen cards must match
// the turns left. Catches a wrong burn flag or a missing card before searching.
inline void check(const View& v) {
  if (v.hand.n != 6) throw std::invalid_argument("the player to move must hold 6 cards (draw first, then decide)");
  if (v.burned != (v.burn_card >= 0)) throw std::invalid_argument("give your burned card if, and only if, you have burned");
  int mine = v.burned, theirs = v.opp_burned;
  for (int i = 0; i < 4; ++i) { mine += v.mine[i].n; theirs += v.theirs[i].n; }
  // Player A is level with B before moving; player B is one turn behind.
  if (theirs != mine && theirs != mine + 1) throw std::invalid_argument("the two sides have taken an impossible number of turns");
  if (mine >= 21) throw std::invalid_argument("the game is already over");
}

inline void determinize(const View& v, Rng& rng, State& st, Deck& deck) {
  uint64_t known = 0;
  for (int i = 0; i < 6; ++i) known |= 1ull << v.hand.c[i];
  for (int i = 0; i < 4; ++i) known |= v.mine[i].mask() | v.theirs[i].mask();
  if (v.burned && v.burn_card >= 0) known |= 1ull << v.burn_card;
  Card unseen[52];
  int n = 0;
  for (int c = 0; c < 52; ++c)
    if (!(known >> c & 1)) unseen[n++] = static_cast<Card>(c);
  rng.shuffle(unseen, n);
  st = State{};
  st.hands[0] = v.hand;
  int i = 0;
  while (i < 5) st.hands[1].add(unseen[i++]);
  if (v.opp_burned) ++i;
  deck.n = 0;
  while (i < n) deck.c[deck.n++] = unseen[i++];
  st.tables = {v.mine, v.theirs};
  st.burned = {v.burned, v.opp_burned};
}

// ---- search ---------------------------------------------------------------

struct Stat {
  Action a;
  int64_t visits = 0;
  int64_t value = 0;  // sum of +1 / 0 / -1 results, so exact and order-independent
};

inline void merge(std::vector<Stat>& into, const std::vector<Stat>& from) {
  for (const Stat& s : from) {
    auto it = std::find_if(into.begin(), into.end(), [&](const Stat& t) { return t.a == s.a; });
    if (it == into.end()) into.push_back(s);
    else { it->visits += s.visits; it->value += s.value; }
  }
}

inline void sort_by_priority(ActionList& acts, const State& st, const Params& P) {
  std::array<std::pair<double, Action>, 30> k;
  for (int i = 0; i < acts.n; ++i) k[i] = {action_priority(acts.a[i], st, P), acts.a[i]};
  std::stable_sort(k.begin(), k.begin() + acts.n,
                   [](const auto& x, const auto& y) { return x.first < y.first; });
  for (int i = 0; i < acts.n; ++i) acts.a[i] = k[i].second;
}

// One tree for one deal: the "perfect information" half of PIMC.
class PimcTree {
  struct Node {
    State st;
    ActionList untried;
    std::vector<int> kids;
    int parent;
    Action a;
    int64_t visits = 0, value = 0;
  };
  std::vector<Node> t;
  const Deck& deck;
  const Params& P;

  void add(const State& s, int parent, Action a) {
    Node n;
    n.st = s; n.parent = parent; n.a = a;
    if (!s.done) {
      n.untried = legal_actions(s);
      sort_by_priority(n.untried, s, P);
    }
    t.push_back(std::move(n));
  }

 public:
  PimcTree(const Deck& d, const Params& p) : deck(d), P(p) {}
  std::vector<Stat> run(const State& root, int iters) {
    t.clear();
    t.reserve(static_cast<size_t>(iters) + 1);
    add(root, -1, {});
    for (int it = 0; it < iters; ++it) {
      int n = 0;
      while (t[n].untried.n == 0 && !t[n].kids.empty()) {
        const double sign = t[n].st.to_move == 0 ? 1.0 : -1.0;
        const double lg = std::log(static_cast<double>(t[n].visits));
        double bs = -1e18;
        int b = -1;
        for (int k : t[n].kids) {
          const double v = static_cast<double>(t[k].visits);
          const double sc = sign * (static_cast<double>(t[k].value) / v) + P.uct_c * std::sqrt(lg / v);
          if (sc > bs) { bs = sc; b = k; }
        }
        n = b;
      }
      if (t[n].untried.n > 0) {
        const Action a = t[n].untried.a[--t[n].untried.n];
        const int id = static_cast<int>(t.size());
        add(step(t[n].st, a, deck), n, a);
        t[n].kids.push_back(id);
        n = id;
      }
      const int r = rollout(t[n].st, deck, P);
      for (; n >= 0; n = t[n].parent) { ++t[n].visits; t[n].value += r; }
    }
    std::vector<Stat> out;
    for (int k : t[0].kids) out.push_back({t[k].a, t[k].visits, t[k].value});
    return out;
  }
};

// Single-observer information-set MCTS (Cowling, Powley & Whitehouse, 2012).
// One tree is shared by every deal: each iteration samples a new deal and only
// follows the branches legal in it. UCT uses how often a branch was available
// rather than how often its parent was visited.
class IsmctsTree {
  struct Node {
    std::vector<int> kids;
    Action a;
    int64_t visits = 0, value = 0, avail = 0;
  };
  std::vector<Node> t;
  const Params& P;

 public:
  explicit IsmctsTree(const Params& p) : P(p) {}
  std::vector<Stat> run(const View& v, int iters, Rng& rng) {
    t.clear();
    t.reserve(static_cast<size_t>(iters) + 1);
    t.emplace_back();
    std::vector<int> path;
    for (int it = 0; it < iters; ++it) {
      State s;
      Deck deck;
      determinize(v, rng, s, deck);
      int n = 0;
      path.assign(1, 0);
      while (!s.done) {
        const ActionList acts = legal_actions(s);
        int child_of[260];
        std::fill(std::begin(child_of), std::end(child_of), -1);
        for (int k : t[n].kids) child_of[t[k].a.key()] = k;
        const double sign = s.to_move == 0 ? 1.0 : -1.0;
        double bs = -1e18, bp = -1e18;
        int b = -1;
        Action fresh{};
        bool have_fresh = false;
        for (int i = 0; i < acts.n; ++i) {
          const int k = child_of[acts.a[i].key()];
          if (k < 0) {  // untried here: best heuristic priority goes first, as in PIMC
            const double pr = action_priority(acts.a[i], s, P);
            if (!have_fresh || pr >= bp) { bp = pr; fresh = acts.a[i]; have_fresh = true; }
            continue;
          }
          ++t[k].avail;
          if (have_fresh) continue;
          const double vis = static_cast<double>(t[k].visits);
          const double sc = sign * (static_cast<double>(t[k].value) / vis) +
                            P.uct_c * std::sqrt(std::log(static_cast<double>(t[k].avail)) / vis);
          if (sc > bs) { bs = sc; b = k; }
        }
        if (have_fresh) {
          const int id = static_cast<int>(t.size());
          t.emplace_back();
          t[id].a = fresh;
          t[id].avail = 1;
          t[n].kids.push_back(id);
          s = step(s, fresh, deck);
          path.push_back(id);
          break;
        }
        s = step(s, t[b].a, deck);
        n = b;
        path.push_back(n);
      }
      const int r = rollout(s, deck, P);
      for (int k : path) { ++t[k].visits; t[k].value += r; }
    }
    std::vector<Stat> out;
    for (int k : t[0].kids) out.push_back({t[k].a, t[k].visits, t[k].value});
    return out;
  }
};

enum class Algo { Heuristic, Pimc, Ismcts };

struct Config {
  Algo algo = Algo::Pimc;
  int dets = 40;    // independent trees
  int iters = 100;  // iterations in each
  Params p;
};

struct Ranked {
  Action a;
  double win_rate;
  int64_t visits;
};

// Sort by estimated win share; if the leader is not clearly ahead, defer to the
// heuristic among the tied moves (same rule as solver.solve).
inline std::vector<Ranked> rank_moves(const std::vector<Stat>& st, const View& v, const Params& P) {
  std::vector<Ranked> r;
  for (const Stat& s : st)
    r.push_back({s.a, (static_cast<double>(s.value) / static_cast<double>(s.visits) + 1) / 2, s.visits});
  std::stable_sort(r.begin(), r.end(), [](const Ranked& x, const Ranked& y) { return x.win_rate > y.win_rate; });
  if (r.size() < 2) return r;
  auto tied = [&](const Ranked& x) {
    auto var = [](const Ranked& q) { return q.win_rate * (1 - q.win_rate) / static_cast<double>(q.visits); };
    return r[0].win_rate - x.win_rate < P.significance_z * std::sqrt(var(r[0]) + var(x));
  };
  if (!tied(r[1])) return r;
  const Action h = heuristic_action(v.hand, v.mine, v.theirs, v.burned, P);
  for (size_t i = 0; i < r.size() && (i == 0 || tied(r[i])); ++i)
    if (r[i].a == h) {
      std::rotate(r.begin(), r.begin() + static_cast<long>(i), r.begin() + static_cast<long>(i) + 1);
      break;
    }
  return r;
}

inline bool in_opening(const View& v) {
  int plays = 0;
  bool empty = false;
  for (const Column& c : v.mine) { plays += c.n; empty |= c.n == 0; }
  return plays < 4 && empty;
}

// Tree number `index`. Its random stream depends only on (seed, index), so a
// fixed number of trees gives the same answer on any number of threads.
inline std::vector<Stat> search_one(const View& v, const Config& c, uint64_t seed, uint64_t index) {
  Rng rng(seed, index);
  if (c.algo == Algo::Ismcts) return IsmctsTree(c.p).run(v, c.iters, rng);
  State s;
  Deck d;
  determinize(v, rng, s, d);
  return PimcTree(d, c.p).run(s, c.iters);
}

inline Action choose(const View& v, const Config& c, uint64_t seed) {
  if (c.algo == Algo::Heuristic || in_opening(v))
    return heuristic_action(v.hand, v.mine, v.theirs, v.burned, c.p);
  std::vector<Stat> st;
  for (int i = 0; i < c.dets; ++i) merge(st, search_one(v, c, seed, static_cast<uint64_t>(i)));
  return rank_moves(st, v, c.p)[0].a;
}

struct SolveResult {
  std::vector<Ranked> ranked;
  int64_t trees = 0;
  double seconds = 0;
};

// Runs c.dets trees, or as many as fit in `budget` seconds when budget > 0.
inline SolveResult solve(const View& v, const Config& c, double budget, int threads, uint64_t seed) {
  using Clock = std::chrono::steady_clock;
  SolveResult out;
  check(v);
  if (c.algo == Algo::Heuristic || in_opening(v)) {
    out.ranked = {{heuristic_action(v.hand, v.mine, v.theirs, v.burned, c.p), 1.0, 1}};
    return out;
  }
  threads = std::max(1, threads);
  const auto t0 = Clock::now();
  auto elapsed = [&] { return std::chrono::duration<double>(Clock::now() - t0).count(); };
  std::atomic<int64_t> next{0}, finished{0};
  std::vector<std::vector<std::pair<int64_t, std::vector<Stat>>>> parts(static_cast<size_t>(threads));
  auto work = [&](size_t id) {
    for (;;) {
      const int64_t i = next++;
      if (budget > 0 ? (i > 0 && elapsed() >= budget) : i >= c.dets) return;
      parts[id].push_back({i, search_one(v, c, seed, static_cast<uint64_t>(i))});
      ++finished;
    }
  };
  std::vector<std::thread> pool;
  for (int i = 1; i < threads; ++i) pool.emplace_back(work, static_cast<size_t>(i));
  work(0);
  for (auto& th : pool) th.join();
  // Merge in tree order so ties sort the same way however the work was split.
  std::vector<std::pair<int64_t, std::vector<Stat>>> all;
  for (auto& p : parts) for (auto& x : p) all.push_back(std::move(x));
  std::sort(all.begin(), all.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
  std::vector<Stat> total;
  for (auto& x : all) merge(total, x.second);
  out.ranked = rank_moves(total, v, c.p);
  out.trees = finished;
  out.seconds = elapsed();
  return out;
}

// ---- self-play ------------------------------------------------------------

// Plays one full game and returns +1 / 0 / -1 for `first`. Each bot sees only
// what a real player would: the opponent's hand and burned card stay hidden.
inline int play_game(const std::array<Card, 52>& cards, const Config& first, const Config& second, uint64_t seed) {
  State s;
  Deck deck;
  int pos = 0;
  for (int i = 0; i < 5; ++i) { s.hands[0].add(cards[pos++]); s.hands[1].add(cards[pos++]); }
  s.hands[0].add(cards[pos++]);
  while (pos < 52) deck.c[deck.n++] = cards[pos++];
  int burn[2] = {-1, -1};
  for (uint64_t turn = 0; !s.done; ++turn) {
    const int p = s.to_move;
    View v;
    v.hand = s.hands[p];
    v.mine = s.tables[p];
    v.theirs = s.tables[1 - p];
    v.burned = s.burned[p];
    v.opp_burned = s.burned[1 - p];
    v.burn_card = burn[p];
    const Action a = choose(v, p == 0 ? first : second, seed * 1000003ull + turn);
    if (a.slot < 0) burn[p] = a.card;
    s = step(s, a, deck);
  }
  return evaluate_terminal(s);
}

// Every deal is played twice with the seats swapped, which cancels the luck of
// the cards. Returns A's total over each pair, from -2 to +2.
inline std::vector<int> play_match(const Config& A, const Config& B, int deals, int threads, uint64_t seed) {
  std::vector<int> out(static_cast<size_t>(deals));
  std::atomic<int> next{0};
  auto work = [&] {
    for (int i; (i = next++) < deals;) {
      std::array<Card, 52> cards;
      for (int c = 0; c < 52; ++c) cards[static_cast<size_t>(c)] = static_cast<Card>(c);
      Rng rng(seed, static_cast<uint64_t>(i));
      rng.shuffle(cards.data(), 52);
      const uint64_t g = rng.next();
      out[static_cast<size_t>(i)] = play_game(cards, A, B, g) - play_game(cards, B, A, g + 1);
    }
  };
  std::vector<std::thread> pool;
  for (int i = 1; i < std::max(1, threads); ++i) pool.emplace_back(work);
  work();
  for (auto& th : pool) th.join();
  return out;
}

}  // namespace otp
