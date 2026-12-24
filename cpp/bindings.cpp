// Python bindings. Cards and actions use solver.py's formats: (rank, suit),
// ('play', card, column) and ('burn', card).
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <optional>

#include "engine.hpp"

namespace py = pybind11;
using namespace otp;
using PyCard = std::pair<int, int>;
using PyCards = std::vector<PyCard>;

static Card to_card(const PyCard& c) {
  if (c.first < 2 || c.first > 14 || c.second < 0 || c.second > 3) throw std::invalid_argument("bad card");
  return static_cast<Card>((c.first - 2) * 4 + c.second);
}
static PyCard from_card(Card c) { return {rank_of(c), suit_of(c)}; }
static py::tuple from_action(Action a) {
  if (a.slot < 0) return py::make_tuple("burn", from_card(a.card));
  return py::make_tuple("play", from_card(a.card), int(a.slot));
}
static Hand to_hand(const PyCards& v) {
  if (v.size() > 6) throw std::invalid_argument("a hand holds at most 6 cards");
  Hand h;
  for (auto& c : v) h.add(to_card(c));
  return h;
}
static Table to_table(const std::vector<PyCards>& t) {
  if (t.size() != 4) throw std::invalid_argument("a table has 4 columns");
  Table out{};
  for (size_t i = 0; i < 4; ++i) {
    if (t[i].size() > 5) throw std::invalid_argument("a column holds at most 5 cards");
    for (auto& c : t[i]) out[i].c[out[i].n++] = to_card(c);
  }
  return out;
}
static View to_view(const PyCards& hand, const std::vector<PyCards>& mine, const std::vector<PyCards>& theirs,
                    bool burned, const std::optional<PyCard>& burn_card, bool opp_burned) {
  View v;
  v.hand = to_hand(hand);
  v.mine = to_table(mine);
  v.theirs = to_table(theirs);
  v.burned = burned;
  v.opp_burned = opp_burned;
  if (burn_card) v.burn_card = to_card(*burn_card);
  uint64_t seen = 0;
  auto once = [&](Card c) {
    if (seen >> c & 1) throw std::invalid_argument("the same card appears twice");
    seen |= 1ull << c;
  };
  for (int i = 0; i < v.hand.n; ++i) once(v.hand.c[i]);
  for (const Table* t : {&v.mine, &v.theirs})
    for (const Column& col : *t)
      for (int i = 0; i < col.n; ++i) once(col.c[i]);
  if (burned && v.burn_card >= 0) once(static_cast<Card>(v.burn_card));
  return v;
}

PYBIND11_MODULE(_otp, m) {
  m.doc() = "Fast search core for 2-player open-tableau poker";
  py::enum_<Algo>(m, "Algo")
      .value("HEURISTIC", Algo::Heuristic).value("PIMC", Algo::Pimc).value("ISMCTS", Algo::Ismcts);
  py::class_<Params>(m, "Params")
      .def(py::init<>())
      .def_readwrite("rollout_straight_w", &Params::rollout_straight_w)
      .def_readwrite("rollout_junk_w", &Params::rollout_junk_w)
      .def_readwrite("tree_straight_w", &Params::tree_straight_w)
      .def_readwrite("tree_junk_w", &Params::tree_junk_w)
      .def_readwrite("hand_synergy_w", &Params::hand_synergy_w)
      .def_readwrite("uct_c", &Params::uct_c)
      .def_readwrite("significance_z", &Params::significance_z);
  py::class_<Config>(m, "Config")
      .def(py::init<>())
      .def_readwrite("algo", &Config::algo).def_readwrite("dets", &Config::dets)
      .def_readwrite("iters", &Config::iters).def_readwrite("p", &Config::p);

  m.def("hand_rank5", [](const PyCards& h) {
    if (h.size() != 5) throw std::invalid_argument("needs 5 cards");
    return hand_rank5(to_hand(h).c.data());
  });
  m.def("partial_strength", [](const PyCards& c) { return partial_strength(to_table({c, {}, {}, {}})[0]); });
  m.def("heuristic_action", [](const PyCards& h, const std::vector<PyCards>& a, const std::vector<PyCards>& b,
                               bool burned, const Params& P) {
    return from_action(heuristic_action(to_hand(h), to_table(a), to_table(b), burned, P));
  }, py::arg("hand"), py::arg("mine"), py::arg("theirs"), py::arg("burned"), py::arg("params") = Params{});

  // One fixed, fully dealt position: [(action, visits, value)] in expansion order.
  m.def("pimc_tree", [](const PyCards& hand, const PyCards& opp_hand, const std::vector<PyCards>& a,
                        const std::vector<PyCards>& b, bool burned, bool opp_burned, const PyCards& deck, int iters,
                        const Params& P) {
    State s;
    s.hands = {to_hand(hand), to_hand(opp_hand)};
    s.tables = {to_table(a), to_table(b)};
    s.burned = {burned, opp_burned};
    if (deck.size() > 52) throw std::invalid_argument("deck too large");
    Deck d;
    for (auto& c : deck) d.c[d.n++] = to_card(c);
    py::list out;
    for (auto& x : PimcTree(d, P).run(s, iters)) out.append(py::make_tuple(from_action(x.a), x.visits, x.value));
    return out;
  }, py::arg("hand"), py::arg("opp_hand"), py::arg("mine"), py::arg("theirs"), py::arg("burned"),
     py::arg("opp_burned"), py::arg("deck"), py::arg("iters"), py::arg("params") = Params{});

  m.def("solve", [](const PyCards& hand, const std::vector<PyCards>& mine, const std::vector<PyCards>& theirs,
                    bool burned, const std::optional<PyCard>& burn_card, bool opp_burned, const Config& c,
                    double budget, int threads, uint64_t seed) {
    const View v = to_view(hand, mine, theirs, burned, burn_card, opp_burned);
    SolveResult r;
    {
      py::gil_scoped_release release;
      r = solve(v, c, budget, threads, seed);
    }
    py::list ranked;
    for (auto& x : r.ranked) ranked.append(py::make_tuple(from_action(x.a), x.win_rate, x.visits));
    return py::make_tuple(ranked, r.trees, r.seconds);
  });
  m.def("play_match", [](const Config& a, const Config& b, int deals, int threads, uint64_t seed) {
    py::gil_scoped_release release;
    return play_match(a, b, deals, threads, seed);
  }, py::arg("a"), py::arg("b"), py::arg("deals"), py::arg("threads"), py::arg("seed") = 1);
}
