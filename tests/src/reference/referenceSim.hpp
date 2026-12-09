/// @file referenceSim.hpp
/// @brief Independent reference discrete-event simulator written directly from
///        Specs §4 to §8 and §13.4. Uses explicit unit objects with operation
///        histories, string types/tags, std::priority_queue, repeated drain
///        sweeps (verifying single-pass completeness) and interval-based trace
///        accounting (verifying lazy flushing).
///        Include after `import LineSimulator;` and `import std;`.
#pragma once

namespace lbref {

// ---------------------------------------------------------------------------
// Independent §8 RNG and duration sampler (tested against LS::sampleDuration)
// ---------------------------------------------------------------------------

inline constexpr std::uint64_t kGamma{0x9E3779B97F4A7C15ull};

inline constexpr std::uint64_t refMix(std::uint64_t x) noexcept {
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}

inline constexpr std::uint64_t refRepSeed(std::uint64_t master,
                                          std::uint16_t rep) noexcept {
  return refMix(refMix(master) + (std::uint64_t{rep} + 1) * kGamma);
}

inline constexpr std::uint64_t refStreamKey(std::uint64_t kind,
                                            std::uint64_t modelIdx,
                                            std::uint64_t listPos) noexcept {
  return refMix((kind << 48) | (modelIdx << 16) | listPos);
}

inline constexpr double refUniform(std::uint64_t seed, std::uint64_t key,
                                   std::uint64_t k) noexcept {
  const std::uint64_t x{refMix(refMix(seed ^ key) + k * kGamma)};
  return (static_cast<double>(x >> 11) + 0.5) * 0x1.0p-53;
}

inline double refNormalCdf(double t) noexcept {
  return 0.5 * std::erfc(-t / std::numbers::sqrt2);
}

// Wichura AS241 PPND16, written independently for §13.4 preliminary comparison.
inline double refNormalQuantile(double p) noexcept {
  const double q{p - 0.5};
  if (std::abs(q) <= 0.425) {
    const double r{0.180625 - q * q};
    const double num{
        ((((((r * 2509.0809287301226727 + 33430.575583588128105) * r +
             67265.770927008700853) * r + 45921.953931549871457) * r +
           13731.693765509461125) * r + 1971.5909503065514427) * r +
         133.14166789178437745) * r + 3.387132872796366608};
    const double den{
        ((((((r * 5226.495278852545925 + 28729.085735721942674) * r +
             39307.89580009271061) * r + 21213.794301586595867) * r +
           5394.1960214247511077) * r + 687.1870074920579083) * r +
         42.313330701600911252) * r + 1.0};
    return q * num / den;
  }
  double r{std::sqrt(-std::log(q < 0 ? p : 1.0 - p))};
  double val{};
  if (r <= 5.0) {
    r -= 1.6;
    const double num{
        ((((((r * 7.7454501427834140764e-4 + 0.0227238449892691845833) * r +
             0.24178072517745061177) * r + 1.27045825245236838258) * r +
           3.64784832476320460504) * r + 5.7694972214606914055) * r +
         4.6303378461565452959) * r + 1.42343711074968357734};
    const double den{
        ((((((r * 1.05075007164441684324e-9 + 5.475938084995344946e-4) * r +
             0.0151986665636164571966) * r + 0.14810397642748007459) * r +
           0.68976733498510000455) * r + 1.6763848301838038494) * r +
         2.05319162663775882187) * r + 1.0};
    val = num / den;
  } else {
    r -= 5.0;
    const double num{
        ((((((r * 2.01033439929228813265e-7 + 2.71155556874348757815e-5) * r +
             0.0012426609473880784386) * r + 0.026532189526576123093) * r +
           0.29656057182850489123) * r + 1.7848265399172913358) * r +
         5.4637849111641143699) * r + 6.6579046435011037772};
    const double den{
        ((((((r * 2.04426310338993978564e-15 + 1.4215117583164458887e-7) * r +
             1.8463183175100546818e-5) * r + 7.868691311456132591e-4) * r +
           0.0148753612908506148525) * r + 0.13692988092273580531) * r +
         0.59983220655588793769) * r + 1.0};
    val = num / den;
  }
  return q < 0 ? -val : val;
}

inline std::uint32_t refSampleDuration(LS::Dist dist, std::uint32_t mean,
                                       std::uint32_t sd, double u) noexcept {
  constexpr double lo{0.5};
  constexpr double hi{static_cast<double>(LS::maxDuration) + 0.5};
  constexpr double pLo{0x1.0p-53};
  constexpr double pHi{1.0 - 0x1.0p-53};
  if (dist != LS::Dist::Exponential && sd == 0)
    return mean;
  const double m{static_cast<double>(mean)};
  const double s{static_cast<double>(sd)};
  double cdfLo{}, cdfHi{}, x{};
  if (dist == LS::Dist::Normal) {
    cdfLo = refNormalCdf((lo - m) / s);
    cdfHi = refNormalCdf((hi - m) / s);
    const double p{std::clamp(cdfLo + u * (cdfHi - cdfLo), pLo, pHi)};
    x = m + s * refNormalQuantile(p);
  } else if (dist == LS::Dist::Lognormal) {
    const double cv{s / m};
    const double var{std::log1p(cv * cv)};
    const double sig{std::sqrt(var)};
    const double mu{std::log(m) - var / 2.0};
    cdfLo = refNormalCdf((std::log(lo) - mu) / sig);
    cdfHi = refNormalCdf((std::log(hi) - mu) / sig);
    const double p{std::clamp(cdfLo + u * (cdfHi - cdfLo), pLo, pHi)};
    x = std::exp(mu + sig * refNormalQuantile(p));
  } else {
    cdfLo = -std::expm1(-lo / m);
    cdfHi = -std::expm1(-hi / m);
    const double p{std::clamp(cdfLo + u * (cdfHi - cdfLo), pLo, pHi)};
    x = -m * std::log1p(-p);
  }
  const double rounded{std::floor(x + 0.5)};
  if (!(rounded >= 1.0))
    return 1;
  if (rounded >= static_cast<double>(LS::maxDuration))
    return LS::maxDuration;
  return static_cast<std::uint32_t>(rounded);
}

// ---------------------------------------------------------------------------
// Reference simulator data types (Specs §13.4)
// ---------------------------------------------------------------------------

struct ItemState {
  std::string type;
  std::set<std::string> tags;
  auto operator<=>(const ItemState&) const = default;
};

struct Unit {
  std::uint64_t uid{};
  std::uint32_t age{};
  ItemState state;
  std::vector<std::string> history; ///< operations performed on this unit (V5)
};

struct RefBeltLane {
  Unit unit;
  std::uint32_t availAt{};
  std::uint32_t enteredAt{};
};

struct RefResult {
  std::uint16_t replication{};
  std::uint64_t repSeed{};
  std::uint32_t endTime{};
  bool deadlocked{};
  std::uint32_t deadlockAt{LS::timeInf};
  std::vector<LS::Ref> stuck;          ///< engine refs in drain order
  std::vector<LS::Ref> bruteForceStuck; ///< brute-force forward check (§13.4)
  bool singlePassOk{true};             ///< 2nd sweep never changed anything
  bool opValidityOk{true};             ///< V5: every op & sink check passed
  std::uint64_t finished{};
  std::uint64_t wipInt{};
  std::uint64_t leadSum{};
  std::uint32_t leadMax{};
  std::vector<std::uint64_t> srcCreated;
  std::vector<std::uint64_t> sinkCompleted;
  std::vector<LS::StationStats> stations; ///< engine order
  std::vector<LS::BeltStats> belts;       ///< engine order
  std::vector<std::array<std::uint64_t, 16>> routed;
  std::uint16_t seriesRows{};
  std::vector<std::uint64_t> series;
};

namespace detail {

inline bool reqMatches(const LS::Requirement& r, const ItemState& s) {
  if (s.type != r.itemId)
    return false;
  for (const auto& t : r.tags)
    if (!s.tags.contains(t))
      return false;
  return true;
}

struct RefOp {
  enum class Kind { Transform, Tag, Attach } kind;
  std::string id;
  LS::Requirement needs;
  std::string output;
  std::vector<LS::Requirement> consumes;
  std::vector<std::string> adds;
};

struct RefStationRecipe {
  std::vector<RefOp> steps;
  std::vector<LS::Requirement> slots; ///< slot 0 = base, 1.. = consumed
  ItemState apply(ItemState base) const {
    for (const auto& op : steps) {
      if (op.kind == RefOp::Kind::Transform) {
        base.type = op.output;
        base.tags.clear();
      } else {
        for (const auto& a : op.adds)
          base.tags.insert(a);
      }
    }
    return base;
  }
  bool executeAndValidate(Unit& base, const std::vector<Unit>& consumed) const {
    std::size_t ci{};
    for (const auto& op : steps) {
      if (!reqMatches(op.needs, base.state))
        return false;
      for (const auto& cr : op.consumes) {
        if (ci >= consumed.size() || !reqMatches(cr, consumed[ci].state))
          return false;
        base.age = std::min(base.age, consumed[ci].age);
        ++ci;
      }
      if (op.kind == RefOp::Kind::Transform) {
        base.state.type = op.output;
        base.state.tags.clear();
      } else {
        for (const auto& a : op.adds)
          base.state.tags.insert(a);
      }
      base.history.push_back(op.id);
    }
    return ci == consumed.size();
  }
};

struct RefEvent {
  std::uint32_t time;
  std::uint8_t kind; // 0 station, 1 belt
  std::uint16_t idx; // engine index
  bool operator>(const RefEvent& o) const noexcept {
    if (time != o.time)
      return time > o.time;
    if (kind != o.kind)
      return kind > o.kind;
    return idx > o.idx;
  }
};

} // namespace detail

/// @brief Run the independent reference simulator on a valid `LS::Model`.
inline RefResult runReference(const LS::Model& m, std::uint16_t replication,
                              bool runBruteForceDeadlock = false) {
  using u8 = std::uint8_t;
  using u16 = std::uint16_t;
  using u32 = std::uint32_t;
  using u64 = std::uint64_t;

  // 1. Build lookup tables from Model directly (no Compiled dependency).
  std::map<std::string, detail::RefOp> opById;
  for (const auto& t : m.transforms)
    opById[t.id] = {detail::RefOp::Kind::Transform, t.id, t.needs, t.output, t.consumes, {}};
  for (const auto& t : m.tags)
    opById[t.id] = {detail::RefOp::Kind::Tag, t.id, t.needs, {}, {}, t.adds};
  for (const auto& t : m.attaches)
    opById[t.id] = {detail::RefOp::Kind::Attach, t.id, t.needs, {}, t.consumes, t.adds};

  std::array<u16, 6> off{};
  off[0] = 0;
  off[1] = static_cast<u16>(m.sources.size());
  off[2] = static_cast<u16>(off[1] + m.splitters.size());
  off[3] = static_cast<u16>(off[2] + m.mergers.size());
  off[4] = static_cast<u16>(off[3] + m.stations.size());
  const u16 nNodes{static_cast<u16>(off[4] + m.sinks.size())};
  off[5] = nNodes;

  auto kindOf{[&](u16 g) -> u8 {
    for (u8 k{4};; --k)
      if (g >= off[k])
        return k;
  }};
  auto modelOf{[&](u16 g) -> u16 { return static_cast<u16>(g - off[kindOf(g)]); }};

  std::map<std::string, u16> beltModelById;
  for (u16 i{}; i < m.belts.size(); ++i)
    beltModelById[m.belts[i].id] = i;

  const std::size_t nBelts{m.belts.size()};
  std::vector<u16> prodOf(nBelts), consOf(nBelts);
  std::vector<std::vector<u16>> inB(nNodes), outB(nNodes);
  for (u16 i{}; i < m.sources.size(); ++i) {
    const u16 b{beltModelById.at(m.sources[i].output)};
    outB[off[0] + i].push_back(b);
    prodOf[b] = static_cast<u16>(off[0] + i);
  }
  for (u16 i{}; i < m.splitters.size(); ++i) {
    const u16 g{static_cast<u16>(off[1] + i)};
    const u16 ib{beltModelById.at(m.splitters[i].input)};
    inB[g].push_back(ib);
    consOf[ib] = g;
    for (const auto& id : m.splitters[i].outputs) {
      const u16 ob{beltModelById.at(id)};
      outB[g].push_back(ob);
      prodOf[ob] = g;
    }
  }
  for (u16 i{}; i < m.mergers.size(); ++i) {
    const u16 g{static_cast<u16>(off[2] + i)};
    for (const auto& id : m.mergers[i].inputs) {
      const u16 ib{beltModelById.at(id)};
      inB[g].push_back(ib);
      consOf[ib] = g;
    }
    const u16 ob{beltModelById.at(m.mergers[i].output)};
    outB[g].push_back(ob);
    prodOf[ob] = g;
  }
  for (u16 i{}; i < m.stations.size(); ++i) {
    const u16 g{static_cast<u16>(off[3] + i)};
    for (const auto& id : m.stations[i].inputs) {
      const u16 ib{beltModelById.at(id)};
      inB[g].push_back(ib);
      consOf[ib] = g;
    }
    const u16 ob{beltModelById.at(m.stations[i].output)};
    outB[g].push_back(ob);
    prodOf[ob] = g;
  }
  for (u16 i{}; i < m.sinks.size(); ++i) {
    const u16 g{static_cast<u16>(off[4] + i)};
    for (const auto& id : m.sinks[i].inputs) {
      const u16 ib{beltModelById.at(id)};
      inB[g].push_back(ib);
      consOf[ib] = g;
    }
  }

  // Topological order & levels (§4.4).
  std::vector<u16> indeg(nNodes), level(nNodes, 0), topo;
  std::deque<u16> q;
  for (u16 g{}; g < nNodes; ++g) {
    indeg[g] = static_cast<u16>(inB[g].size());
    if (indeg[g] == 0)
      q.push_back(g);
  }
  while (!q.empty()) {
    const u16 g{q.front()};
    q.pop_front();
    topo.push_back(g);
    for (const u16 b : outB[g]) {
      const u16 c{consOf[b]};
      level[c] = std::max<u16>(level[c], static_cast<u16>(level[g] + 1));
      if (--indeg[c] == 0)
        q.push_back(c);
    }
  }

  // Drain order & engine indices (§4.4).
  std::vector<u16> drainSeq;
  for (u16 i{}; i < m.sinks.size(); ++i)
    drainSeq.push_back(static_cast<u16>(off[4] + i));
  u16 maxLv{};
  for (u16 lv : level)
    maxLv = std::max(maxLv, lv);
  for (int lv{maxLv}; lv >= 0; --lv)
    for (const u8 k : {u8{3}, u8{2}, u8{1}})
      for (u16 g{off[k]}; g < off[k + 1]; ++g)
        if (level[g] == lv)
          drainSeq.push_back(g);
  for (u16 i{}; i < m.sources.size(); ++i)
    drainSeq.push_back(static_cast<u16>(off[0] + i));

  std::vector<u16> drainPos(nNodes), engIdx(nNodes);
  std::array<u16, 5> ctr{};
  for (u16 pos{}; pos < nNodes; ++pos) {
    const u16 g{drainSeq[pos]};
    drainPos[g] = pos;
    const u8 k{kindOf(g)};
    engIdx[g] = (k == 0 || k == 4) ? modelOf(g) : ctr[k]++;
  }

  std::vector<u16> beltEng(nBelts), beltMod;
  for (const u16 g : drainSeq)
    for (const u16 b : inB[g]) {
      beltEng[b] = static_cast<u16>(beltMod.size());
      beltMod.push_back(b);
    }

  // Station recipes (in model order).
  std::vector<detail::RefStationRecipe> recipes(m.stations.size());
  for (std::size_t s{}; s < m.stations.size(); ++s) {
    auto& rc{recipes[s]};
    std::set<std::string> guar, reqTags;
    bool transformed{false};
    std::string startType;
    std::vector<LS::Requirement> consumed;
    for (std::size_t i{}; i < m.stations[s].ops.size(); ++i) {
      const auto& op{opById.at(m.stations[s].ops[i].opId)};
      rc.steps.push_back(op);
      if (i == 0)
        startType = op.needs.itemId;
      for (const auto& tg : op.needs.tags)
        if (!guar.contains(tg) && !transformed)
          reqTags.insert(tg);
      for (const auto& cr : op.consumes)
        consumed.push_back(cr);
      if (op.kind == detail::RefOp::Kind::Transform) {
        guar.clear();
        transformed = true;
      } else {
        for (const auto& a : op.adds)
          guar.insert(a);
      }
    }
    rc.slots.push_back({startType, {reqTags.begin(), reqTags.end()}});
    for (const auto& cr : consumed)
      rc.slots.push_back(cr);
  }

  // Over-approximation, usefulness and arrival sets using string ItemState (§4.7).
  std::vector<std::set<ItemState>> over(nBelts), useful(nBelts), arrive(nBelts);
  for (const u16 g : topo) {
    const u8 k{kindOf(g)};
    std::set<ItemState> in;
    for (const u16 b : inB[g])
      in.insert(over[b].begin(), over[b].end());
    if (k == 0) {
      over[outB[g][0]].insert({m.sources[modelOf(g)].itemId, {}});
    } else if (k == 1 || k == 2) {
      for (const u16 b : outB[g])
        over[b].insert(in.begin(), in.end());
    } else if (k == 3) {
      const auto& rc{recipes[modelOf(g)]};
      for (const auto& st : in)
        if (detail::reqMatches(rc.slots[0], st))
          over[outB[g][0]].insert(rc.apply(st));
    }
  }
  std::set<ItemState> universe;
  for (const auto& s : over)
    universe.insert(s.begin(), s.end());

  const LS::Requirement& finalReq{m.sinks[0].needs};
  for (auto it{topo.rbegin()}; it != topo.rend(); ++it) {
    const u16 g{*it};
    const u8 k{kindOf(g)};
    if (k == 4) {
      for (const u16 b : inB[g])
        for (const auto& st : universe)
          if (detail::reqMatches(finalReq, st))
            useful[b].insert(st);
    } else if (k == 1) {
      for (const u16 ob : outB[g])
        useful[inB[g][0]].insert(useful[ob].begin(), useful[ob].end());
    } else if (k == 2) {
      for (const u16 ib : inB[g])
        useful[ib] = useful[outB[g][0]];
    } else if (k == 3) {
      const auto& rc{recipes[modelOf(g)]};
      const auto& outU{useful[outB[g][0]]};
      std::set<ItemState> acc;
      for (const auto& st : universe) {
        bool ok{false};
        for (std::size_t sl{1}; sl < rc.slots.size(); ++sl)
          if (detail::reqMatches(rc.slots[sl], st))
            ok = true;
        if (!ok && detail::reqMatches(rc.slots[0], st) && outU.contains(rc.apply(st)))
          ok = true;
        if (ok)
          acc.insert(st);
      }
      for (const u16 ib : inB[g])
        useful[ib] = acc;
    }
  }
  for (const u16 g : topo) {
    const u8 k{kindOf(g)};
    std::set<ItemState> in;
    for (const u16 b : inB[g])
      in.insert(arrive[b].begin(), arrive[b].end());
    if (k == 0) {
      arrive[outB[g][0]].insert({m.sources[modelOf(g)].itemId, {}});
    } else if (k == 1 || k == 2) {
      for (const u16 ob : outB[g])
        for (const auto& st : in)
          if (useful[ob].contains(st))
            arrive[ob].insert(st);
    } else if (k == 3) {
      const auto& rc{recipes[modelOf(g)]};
      const u16 ob{outB[g][0]};
      for (const auto& st : in)
        if (detail::reqMatches(rc.slots[0], st)) {
          const auto mapped{rc.apply(st)};
          if (useful[ob].contains(mapped))
            arrive[ob].insert(mapped);
        }
    }
  }

  // Map engine indices back to model indices.
  const std::size_t nSrc{m.sources.size()}, nSp{m.splitters.size()},
      nMg{m.mergers.size()}, nSt{m.stations.size()}, nSk{m.sinks.size()};
  std::vector<u16> stModel(nSt), spModel(nSp), mgModel(nMg);
  for (u16 i{}; i < nSt; ++i) stModel[engIdx[off[3] + i]] = i;
  for (u16 i{}; i < nSp; ++i) spModel[engIdx[off[1] + i]] = i;
  for (u16 i{}; i < nMg; ++i) mgModel[engIdx[off[2] + i]] = i;

  // Per-station slot candidate positions & belt feedSlots (in engine order).
  auto stAcceptSlot{[&](u16 stEng, std::size_t sl, const ItemState& st) -> bool {
    const u16 mi{stModel[stEng]};
    const auto& rc{recipes[mi]};
    if (!detail::reqMatches(rc.slots[sl], st))
      return false;
    if (sl == 0)
      return useful[outB[off[3] + mi][0]].contains(rc.apply(st));
    return true;
  }};
  std::vector<std::vector<std::vector<u8>>> stSlotCand(nSt);
  for (u16 e{}; e < nSt; ++e) {
    const u16 mi{stModel[e]};
    const u16 g{static_cast<u16>(off[3] + mi)};
    const auto& rc{recipes[mi]};
    stSlotCand[e].resize(rc.slots.size());
    for (u8 p{}; p < inB[g].size(); ++p) {
      for (std::size_t sl{}; sl < rc.slots.size(); ++sl) {
        bool hit{false};
        for (const auto& st : arrive[inB[g][p]])
          if (stAcceptSlot(e, sl, st)) {
            hit = true;
            break;
          }
        if (hit)
          stSlotCand[e][sl].push_back(p);
      }
    }
  }

  // Runtime state (indexed in engine order).
  struct Runtime {
    std::vector<std::vector<std::optional<RefBeltLane>>> beltLanes;
    std::vector<std::vector<std::optional<Unit>>> stSlots;
    std::vector<std::optional<Unit>> stOut;
    std::vector<bool> stWorking, stHolding;
    std::vector<u32> stFinishAt;
    std::vector<std::vector<u8>> stRR;
    std::vector<u8> spRR, mgRR;
    std::vector<u64> spDraw;
    std::vector<std::array<u64, 16>> spRouted;
    std::vector<u64> srcCreated, sinkCompleted;
    std::vector<LS::StationStats> ss;
    std::vector<LS::BeltStats> bs;
    u64 wip{}, wipInt{}, leadSum{}, nextUid{1};
    u32 leadMax{};
    std::priority_queue<detail::RefEvent, std::vector<detail::RefEvent>,
                        std::greater<detail::RefEvent>>
        pq;
    std::vector<u32> beltNextTimer; // exact earliest lane availAt > now
  };

  Runtime rt;
  rt.beltLanes.resize(nBelts);
  for (u16 b{}; b < nBelts; ++b)
    rt.beltLanes[b].resize(m.belts[beltMod[b]].capacity);
  rt.stSlots.resize(nSt);
  rt.stRR.resize(nSt);
  for (u16 e{}; e < nSt; ++e) {
    const std::size_t sc{recipes[stModel[e]].slots.size()};
    rt.stSlots[e].resize(sc);
    rt.stRR[e].assign(sc, 0);
  }
  rt.stOut.resize(nSt);
  rt.stWorking.assign(nSt, false);
  rt.stHolding.assign(nSt, false);
  rt.stFinishAt.assign(nSt, LS::timeInf);
  rt.spRR.assign(nSp, 0);
  rt.spDraw.assign(nSp, 0);
  rt.spRouted.assign(nSp, {});
  rt.mgRR.assign(nMg, 0);
  rt.srcCreated.assign(nSrc, 0);
  rt.sinkCompleted.assign(nSk, 0);
  rt.ss.assign(nSt, {});
  rt.bs.assign(nBelts, {});
  rt.beltNextTimer.assign(nBelts, LS::timeInf);

  const u32 horizon{m.run.horizon};
  const u32 warmup{m.run.warmup};
  const u32 bucketWidth{(horizon + LS::maxBuckets - 1u) / LS::maxBuckets};
  const u64 repSeed{refRepSeed(m.run.seed, replication)};

  auto beltOcc{[&](const Runtime& R, u16 b) -> u32 {
    u32 c{};
    for (const auto& l : R.beltLanes[b])
      if (l)
        ++c;
    return c;
  }};
  auto beltFull{[&](const Runtime& R, u16 b) -> bool {
    return beltOcc(R, b) == R.beltLanes[b].size();
  }};
  auto beltAvailCount{[&](const Runtime& R, u16 b, u32 t) -> u32 {
    u32 c{};
    for (const auto& l : R.beltLanes[b])
      if (l && l->availAt <= t)
        ++c;
    return c;
  }};
  auto stationCode{[&](const Runtime& R, u16 e) -> u8 {
    if (R.stWorking[e]) return LS::codeWorking;
    if (R.stHolding[e]) return LS::codeBlocked;
    u8 missCnt{}, firstMiss{};
    for (u8 sl{}; sl < R.stSlots[e].size(); ++sl)
      if (!R.stSlots[e][sl]) {
        if (missCnt == 0) firstMiss = sl;
        ++missCnt;
      }
    if (missCnt == 0) return LS::codeReady;
    if (missCnt == 1) return static_cast<u8>(LS::codeStarved0 + firstMiss);
    return LS::codeStarvedMulti;
  }};
  auto beltPush{[&](Runtime& R, u16 b, Unit u, u32 now) {
    const u32 travel{m.belts[beltMod[b]].travelTime};
    const u32 av{now + travel};
    for (auto& lane : R.beltLanes[b])
      if (!lane) {
        lane = RefBeltLane{std::move(u), av, now};
        break;
      }
    ++R.bs[b].entered;
    if (av < R.beltNextTimer[b]) {
      R.beltNextTimer[b] = av;
      R.pq.push({av, 1, b});
    }
  }};
  auto beltTake{[&](Runtime& R, u16 b, std::size_t laneIdx, u32 now) -> Unit {
    auto l{std::move(*R.beltLanes[b][laneIdx])};
    R.beltLanes[b][laneIdx].reset();
    ++R.bs[b].taken;
    R.bs[b].sojourn += now - l.enteredAt;
    return l.unit;
  }};
  auto selKey{[](LS::InputPolicy pol, u32 p, u8 rr, u8 inCnt, u32 laneTime, u32 age) -> u64 {
    switch (pol) {
    case LS::InputPolicy::FirstBlocked: return (u64{laneTime} << 32) | age;
    case LS::InputPolicy::OldestFirst: return (u64{age} << 32) | laneTime;
    case LS::InputPolicy::Priority: return (u64{p} << 32) | laneTime;
    case LS::InputPolicy::RoundRobin: return (u64{(p + inCnt - rr) % inCnt} << 32) | laneTime;
    }
    return 0;
  }};

  // One full drain-order sweep; returns true if ANY state changed.
  // If `acted` is non-null, marks each drainPos that performed an action.
  auto sweep{[&](Runtime& R, u32 now, bool& opValid, std::vector<bool>* acted = nullptr) -> bool {
    bool anyChange{false};
    auto mark{[&](u16 pos) {
      anyChange = true;
      if (acted)
        (*acted)[pos] = true;
    }};
    for (u16 pos{}; pos < nNodes; ++pos) {
      const u16 g{drainSeq[pos]};
      const u8 k{kindOf(g)};
      const u16 mi{modelOf(g)};
      const u16 e{engIdx[g]};
      if (k == 4) { // Sink
        for (const u16 bm : inB[g]) {
          const u16 b{beltEng[bm]};
          for (std::size_t li{}; li < R.beltLanes[b].size(); ++li) {
            if (!R.beltLanes[b][li] || R.beltLanes[b][li]->availAt > now)
              continue;
            if (!detail::reqMatches(finalReq, R.beltLanes[b][li]->unit.state)) {
              opValid = false;
              continue;
            }
            Unit u{beltTake(R, b, li, now)};
            --R.wip;
            if (now >= warmup) {
              const u32 lead{now - u.age};
              R.leadSum += lead;
              R.leadMax = std::max(R.leadMax, lead);
            }
            ++R.sinkCompleted[e];
            mark(pos);
          }
        }
      } else if (k == 3) { // Station
        const auto& stDecl{m.stations[mi]};
        const auto& rc{recipes[mi]};
        const u16 ob{beltEng[outB[g][0]]};
        auto doPull{[&] {
          for (u8 sl{}; sl < rc.slots.size(); ++sl) {
            if (R.stSlots[e][sl])
              continue;
            u64 bestKey{~u64{0}};
            u16 bestB{LS::noIndex};
            std::size_t bestL{};
            u8 bestP{};
            const u8 inCnt{static_cast<u8>(inB[g].size())};
            for (const u8 p : stSlotCand[e][sl]) {
              const u16 b{beltEng[inB[g][p]]};
              for (std::size_t li{}; li < R.beltLanes[b].size(); ++li) {
                const auto& lane{R.beltLanes[b][li]};
                if (!lane || lane->availAt > now)
                  continue;
                if (!stAcceptSlot(e, sl, lane->unit.state))
                  continue;
                const u64 key{selKey(stDecl.policy, p, R.stRR[e][sl], inCnt, lane->availAt,
                                     lane->unit.age)};
                if (key < bestKey) {
                  bestKey = key;
                  bestB = b;
                  bestL = li;
                  bestP = p;
                }
              }
            }
            if (bestB == LS::noIndex)
              continue;
            R.stSlots[e][sl] = beltTake(R, bestB, bestL, now);
            if (stDecl.policy == LS::InputPolicy::RoundRobin)
              R.stRR[e][sl] = static_cast<u8>((bestP + 1) % inCnt);
            mark(pos);
          }
        }};
        // 1. Finish
        if (R.stWorking[e] && R.stFinishAt[e] <= now) {
          R.stWorking[e] = false;
          R.stHolding[e] = true;
          R.stFinishAt[e] = LS::timeInf;
          ++R.ss[e].jobsDone;
          mark(pos);
        }
        // 2. Push
        if (R.stHolding[e] && !beltFull(R, ob)) {
          beltPush(R, ob, std::move(*R.stOut[e]), now);
          R.stOut[e].reset();
          R.stHolding[e] = false;
          mark(pos);
        }
        // 3. Pull
        doPull();
        // 4. Start
        const bool allFilled{std::ranges::all_of(R.stSlots[e], [](const auto& s) { return s.has_value(); })};
        if (!R.stWorking[e] && !R.stHolding[e] && allFilled) {
          Unit base{std::move(*R.stSlots[e][0])};
          R.stSlots[e][0].reset();
          std::vector<Unit> cons;
          for (std::size_t sl{1}; sl < rc.slots.size(); ++sl) {
            cons.push_back(std::move(*R.stSlots[e][sl]));
            R.stSlots[e][sl].reset();
          }
          if (!rc.executeAndValidate(base, cons))
            opValid = false;
          R.stOut[e] = std::move(base);
          u32 total{};
          const u64 counter{R.ss[e].jobsStarted};
          for (std::size_t j{}; j < stDecl.ops.size(); ++j) {
            const auto& op{stDecl.ops[j]};
            const double u{refUniform(repSeed, refStreamKey(1, mi, j), counter)};
            total += refSampleDuration(op.dist, op.mean, op.sd, u);
          }
          R.stFinishAt[e] = now + total;
          R.pq.push({R.stFinishAt[e], 0, e});
          R.stWorking[e] = true;
          ++R.ss[e].jobsStarted;
          R.wip -= rc.slots.size() - 1;
          mark(pos);
          doPull();
        }
      } else if (k == 2) { // Merger
        const auto& mgDecl{m.mergers[mi]};
        const u16 ob{beltEng[outB[g][0]]};
        const u8 inCnt{static_cast<u8>(inB[g].size())};
        while (!beltFull(R, ob)) {
          u64 bestKey{~u64{0}};
          u16 bestB{LS::noIndex};
          std::size_t bestL{};
          u8 bestP{};
          for (u8 p{}; p < inCnt; ++p) {
            const u16 b{beltEng[inB[g][p]]};
            for (std::size_t li{}; li < R.beltLanes[b].size(); ++li) {
              const auto& lane{R.beltLanes[b][li]};
              if (!lane || lane->availAt > now)
                continue;
              const u64 key{selKey(mgDecl.policy, p, R.mgRR[e], inCnt, lane->availAt, lane->unit.age)};
              if (key < bestKey) {
                bestKey = key;
                bestB = b;
                bestL = li;
                bestP = p;
              }
            }
          }
          if (bestB == LS::noIndex)
            break;
          beltPush(R, ob, beltTake(R, bestB, bestL, now), now);
          if (mgDecl.policy == LS::InputPolicy::RoundRobin)
            R.mgRR[e] = static_cast<u8>((bestP + 1) % inCnt);
          mark(pos);
        }
      } else if (k == 1) { // Splitter
        const auto& spDecl{m.splitters[mi]};
        const u16 ib{beltEng[inB[g][0]]};
        const u8 outCnt{static_cast<u8>(outB[g].size())};
        std::vector<bool> tried(R.beltLanes[ib].size(), false);
        for (;;) {
          int bestLi{-1};
          u32 bestT{LS::timeInf};
          for (std::size_t li{}; li < R.beltLanes[ib].size(); ++li) {
            const auto& lane{R.beltLanes[ib][li]};
            if (!lane || tried[li] || lane->availAt > now)
              continue;
            if (lane->availAt < bestT) {
              bestT = lane->availAt;
              bestLi = static_cast<int>(li);
            }
          }
          if (bestLi < 0)
            break;
          tried[bestLi] = true;
          const auto& st{R.beltLanes[ib][bestLi]->unit.state};
          std::vector<u8> cand;
          for (u8 j{}; j < outCnt; ++j) {
            const u16 obMod{outB[g][j]};
            const u16 obEng{beltEng[obMod]};
            if (useful[obMod].contains(st) && !beltFull(R, obEng))
              cand.push_back(j);
          }
          if (cand.empty())
            continue;
          u8 chosen{};
          if (spDecl.policy == LS::OutputPolicy::ShortestQueue) {
            u32 bestOcc{~0u};
            for (const u8 j : cand) {
              const u32 o{beltOcc(R, beltEng[outB[g][j]])};
              if (o < bestOcc) {
                bestOcc = o;
                chosen = j;
              }
            }
          } else if (spDecl.policy == LS::OutputPolicy::RoundRobin) {
            const u8 start{R.spRR[e]};
            for (u8 step{}; step < outCnt; ++step) {
              const u8 jj{static_cast<u8>((start + step) % outCnt)};
              if (std::ranges::find(cand, jj) != cand.end()) {
                chosen = jj;
                break;
              }
            }
            R.spRR[e] = static_cast<u8>((chosen + 1) % outCnt);
          } else if (spDecl.policy == LS::OutputPolicy::Random) {
            const double u{refUniform(repSeed, refStreamKey(2, mi, 0), R.spDraw[e]++)};
            chosen = cand[static_cast<std::size_t>(u * static_cast<double>(cand.size()))];
          } else { // FillFirst
            chosen = cand.front();
          }
          beltPush(R, beltEng[outB[g][chosen]], beltTake(R, ib, static_cast<std::size_t>(bestLi), now), now);
          ++R.spRouted[e][chosen];
          mark(pos);
        }
      } else { // Source
        const u16 ob{beltEng[outB[g][0]]};
        const u32 room{static_cast<u32>(R.beltLanes[ob].size()) - beltOcc(R, ob)};
        if (room > 0) {
          for (u32 i{}; i < room; ++i)
            beltPush(R, ob, Unit{R.nextUid++, now, {m.sources[mi].itemId, {}}, {}}, now);
          R.srcCreated[e] += room;
          R.wip += room;
          mark(pos);
        }
      }
    }
    return anyChange;
  }};

  // Independent liveness fixed point (§6.6)
  auto findStuck{[&](const Runtime& R, u32 now) -> std::vector<LS::Ref> {
    std::vector<bool> live(nNodes, false);
    auto hasTransit{[&](u16 b) { return beltOcc(R, b) != beltAvailCount(R, b, now); }};
    auto isLiveNode{[&](u16 pos) -> bool {
      const u16 g{drainSeq[pos]};
      const u8 k{kindOf(g)};
      const u16 mi{modelOf(g)};
      const u16 e{engIdx[g]};
      if (k == 4) return true;
      if (k == 0) {
        const u16 b{beltEng[outB[g][0]]};
        return !beltFull(R, b) || live[drainPos[consOf[outB[g][0]]]];
      }
      if (k == 3) {
        const u8 code{stationCode(R, e)};
        if (code == LS::codeWorking || code == LS::codeReady) return true;
        if (code == LS::codeBlocked) {
          const u16 b{beltEng[outB[g][0]]};
          return !beltFull(R, b) || live[drainPos[consOf[outB[g][0]]]];
        }
        for (u8 sl{}; sl < R.stSlots[e].size(); ++sl) {
          if (R.stSlots[e][sl]) continue;
          bool ok{false};
          for (const u8 p : stSlotCand[e][sl]) {
            const u16 bm{inB[g][p]};
            const u16 b{beltEng[bm]};
            bool holds{false};
            for (const auto& l : R.beltLanes[b])
              if (l && stAcceptSlot(e, sl, l->unit.state)) holds = true;
            if (holds || (!beltFull(R, b) && live[drainPos[prodOf[bm]]])) {
              ok = true;
              break;
            }
          }
          if (!ok) return false;
        }
        return true;
      }
      if (k == 1) {
        const u16 bm{inB[g][0]};
        const u16 a{beltEng[bm]};
        if (hasTransit(a)) return true;
        for (const auto& l : R.beltLanes[a]) {
          if (!l || l->availAt > now) continue;
          for (const u16 obm : outB[g])
            if (useful[obm].contains(l->unit.state) &&
                (!beltFull(R, beltEng[obm]) || live[drainPos[consOf[obm]]]))
              return true;
        }
        return !beltFull(R, a) && live[drainPos[prodOf[bm]]];
      }
      // Merger
      const u16 obm{outB[g][0]};
      const bool outOk{!beltFull(R, beltEng[obm]) || live[drainPos[consOf[obm]]]};
      for (const u16 bm : inB[g]) {
        const u16 b{beltEng[bm]};
        if (hasTransit(b)) return true;
        if (beltAvailCount(R, b, now) > 0 && outOk) return true;
        if (!beltFull(R, b) && live[drainPos[prodOf[bm]]]) return true;
      }
      return false;
    }};
    bool changed{true};
    while (changed) {
      changed = false;
      for (u16 pos{}; pos < nNodes; ++pos)
        if (!live[pos] && isLiveNode(pos)) {
          live[pos] = true;
          changed = true;
        }
    }
    std::vector<LS::Ref> stuck;
    for (u16 pos{}; pos < nNodes; ++pos)
      if (!live[pos])
        stuck.push_back({kindOf(drainSeq[pos]), engIdx[drainSeq[pos]]});
    return stuck;
  }};

  // Brute-force forward simulation from a snapshot (§13.4).
  auto bruteForceStuckAt{[&](Runtime clone, u32 startNow) -> std::vector<LS::Ref> {
    std::vector<bool> acted(nNodes, false);
    bool dummyOp{true};
    u32 t{startNow};
    for (int step{}; step < 200000 && t < horizon; ++step) {
      while (!clone.pq.empty() && clone.pq.top().time <= t) {
        const auto ev{clone.pq.top()};
        clone.pq.pop();
        if (ev.kind == 1 && ev.time == clone.beltNextTimer[ev.idx]) {
          u32 nxt{LS::timeInf};
          for (const auto& l : clone.beltLanes[ev.idx])
            if (l && l->availAt > t) nxt = std::min(nxt, l->availAt);
          clone.beltNextTimer[ev.idx] = nxt;
          if (nxt != LS::timeInf) clone.pq.push({nxt, 1, ev.idx});
        }
      }
      sweep(clone, t, dummyOp, &acted);
      u32 nextT{LS::timeInf};
      while (!clone.pq.empty()) {
        const auto ev{clone.pq.top()};
        const bool valid{ev.kind == 0 ? (clone.stFinishAt[ev.idx] == ev.time)
                                      : (clone.beltNextTimer[ev.idx] == ev.time)};
        if (valid) {
          nextT = ev.time;
          break;
        }
        clone.pq.pop();
      }
      if (nextT == LS::timeInf || nextT >= horizon)
        break;
      t = nextT;
    }
    std::vector<LS::Ref> out;
    for (u16 pos{}; pos < nNodes; ++pos) {
      const u16 g{drainSeq[pos]};
      if (kindOf(g) != 4 && !acted[pos]) // Sinks are always live (§6.6)
        out.push_back({kindOf(g), engIdx[g]});
    }
    return out;
  }};

  // Eager interval accounting over [now, now + dt), independent of lazy flushing.
  auto recordInterval{[&](u32 now, u32 dt) {
    if (dt == 0)
      return;
    rt.wipInt += rt.wip * dt;
    for (u16 e{}; e < nSt; ++e) {
      auto& s{rt.ss[e]};
      const u8 code{stationCode(rt, e)};
      s.codeTicks[code] += dt;
      if (code >= LS::codeStarved0 && code <= LS::codeStarvedMulti)
        for (u8 sl{}; sl < rt.stSlots[e].size(); ++sl)
          if (!rt.stSlots[e][sl])
            s.starvedSlotTicks[sl] += dt;
      if (code == LS::codeWorking)
        s.active = 1;
      else if (s.active) {
        ++s.periods;
        s.active = 0;
      }
    }
    for (u16 b{}; b < nBelts; ++b) {
      auto& s{rt.bs[b]};
      const u32 o{beltOcc(rt, b)};
      const u32 av{beltAvailCount(rt, b, now)};
      s.occInt += u64{o} * dt;
      s.waitInt += u64{av} * dt;
      const bool isFull{o == rt.beltLanes[b].size()};
      if (isFull) s.fullTicks += dt;
      if (o == 0) s.emptyTicks += dt;
      if (av > 0) s.backlogTicks += dt;
      const bool act{isFull && av == 0};
      if (act) {
        s.transitTicks += dt;
        const u16 cg{consOf[beltMod[b]]};
        bool limited{true};
        if (kindOf(cg) == 3) {
          const u16 cs{engIdx[cg]};
          if (rt.stWorking[cs] || rt.stHolding[cs]) {
            limited = false;
          } else {
            const u8 posInSt{static_cast<u8>(
                std::ranges::find(inB[cg], beltMod[b]) - inB[cg].begin())};
            limited = false;
            for (u8 sl{}; sl < rt.stSlots[cs].size(); ++sl)
              if (!rt.stSlots[cs][sl] &&
                  std::ranges::find(stSlotCand[cs][sl], posInSt) != stSlotCand[cs][sl].end())
                limited = true;
          }
        }
        if (limited) s.limitTicks += dt;
        s.active = 1;
      } else if (s.active) {
        ++s.periods;
        s.active = 0;
      }
    }
  }};

  // Warm-up snapshot & series buffers.
  std::vector<LS::StationStats> snapS(nSt);
  std::vector<LS::BeltStats> snapB(nBelts);
  std::vector<std::array<u64, 16>> snapRouted(nSp);
  std::vector<u64> snapSrc(nSrc), snapSink(nSk);
  u64 snapWipInt{};

  RefResult res;
  res.replication = replication;
  res.repSeed = repSeed;

  auto appendSeries{[&](u32 now) {
    u64 comp{};
    for (u64 x : rt.sinkCompleted) comp += x;
    res.series.push_back(now);
    res.series.push_back(comp);
    res.series.push_back(rt.wipInt);
    for (u16 e{}; e < nSt; ++e) {
      const auto& s{rt.ss[e]};
      u32 stv{};
      for (int c{LS::codeStarved0}; c <= LS::codeStarvedMulti; ++c) stv += s.codeTicks[c];
      res.series.push_back(s.codeTicks[LS::codeWorking]);
      res.series.push_back(s.codeTicks[LS::codeBlocked]);
      res.series.push_back(stv);
      res.series.push_back(static_cast<u32>(s.jobsDone));
      res.series.push_back(s.periods);
    }
    for (u16 b{}; b < nBelts; ++b) {
      const auto& s{rt.bs[b]};
      res.series.push_back(s.occInt);
      res.series.push_back(s.taken);
      res.series.push_back(s.fullTicks);
      res.series.push_back(s.limitTicks);
      res.series.push_back(s.backlogTicks);
      res.series.push_back(s.transitTicks);
      res.series.push_back(s.periods);
    }
    ++res.seriesRows;
  }};

  u32 now{};
  u32 warmAt{warmup};
  u32 nextBucket{bucketWidth};

  for (;;) {
    // I1 samples (state before this instant's events).
    if (now == warmAt) {
      snapS = rt.ss;
      snapB = rt.bs;
      snapRouted = rt.spRouted;
      snapSrc = rt.srcCreated;
      snapSink = rt.sinkCompleted;
      snapWipInt = rt.wipInt;
      warmAt = LS::timeInf;
    }
    if (now == nextBucket) {
      appendSeries(now);
      if (!res.deadlocked) {
        auto st{findStuck(rt, now)};
        if (!st.empty()) {
          res.deadlocked = true;
          res.deadlockAt = now;
          res.stuck = std::move(st);
          if (runBruteForceDeadlock && now + bucketWidth <= horizon)
            res.bruteForceStuck = bruteForceStuckAt(rt, now);
        }
      }
      nextBucket = now < horizon
                       ? static_cast<u32>(std::min<u64>(u64{now} + bucketWidth, horizon))
                       : LS::timeInf;
    }
    // I2 stop.
    if (res.deadlocked || now >= horizon) {
      for (auto& s : rt.ss)
        if (s.active) { ++s.periods; s.active = 0; }
      for (auto& s : rt.bs)
        if (s.active) { ++s.periods; s.active = 0; }
      break;
    }
    // I3 fire due events from priority queue.
    while (!rt.pq.empty() && rt.pq.top().time <= now) {
      const auto ev{rt.pq.top()};
      rt.pq.pop();
      if (ev.kind == 1 && ev.time == rt.beltNextTimer[ev.idx]) {
        u32 nxt{LS::timeInf};
        for (const auto& l : rt.beltLanes[ev.idx])
          if (l && l->availAt > now) nxt = std::min(nxt, l->availAt);
        rt.beltNextTimer[ev.idx] = nxt;
        if (nxt != LS::timeInf)
          rt.pq.push({nxt, 1, ev.idx});
      }
    }
    // I4 drain: Sweep 1, then verify Sweep 2 changes NOTHING (§13.4).
    sweep(rt, now, res.opValidityOk);
    if (sweep(rt, now, res.opValidityOk)) {
      res.singlePassOk = false;
      while (sweep(rt, now, res.opValidityOk)) {}
    }
    // I5 quiet.
    u32 minTimer{LS::timeInf};
    while (!rt.pq.empty()) {
      const auto ev{rt.pq.top()};
      const bool valid{ev.kind == 0 ? (rt.stFinishAt[ev.idx] == ev.time)
                                    : (rt.beltNextTimer[ev.idx] == ev.time)};
      if (valid) {
        minTimer = ev.time;
        break;
      }
      rt.pq.pop();
    }
    if (minTimer == LS::timeInf) {
      auto st{findStuck(rt, now)};
      if (!st.empty()) {
        res.deadlocked = true;
        res.deadlockAt = now;
        res.stuck = std::move(st);
        if (runBruteForceDeadlock)
          res.bruteForceStuck = bruteForceStuckAt(rt, now);
        continue;
      }
    }
    // I6 advance, recording the constant interval [now, next).
    const u32 next{std::min({minTimer, nextBucket, warmAt, horizon})};
    recordInterval(now, next - now);
    now = next;
  }

  res.endTime = now;
  res.wipInt = rt.wipInt - snapWipInt;
  res.leadSum = rt.leadSum;
  res.leadMax = rt.leadMax;
  res.srcCreated.resize(nSrc);
  for (std::size_t i{}; i < nSrc; ++i)
    res.srcCreated[i] = rt.srcCreated[i] - snapSrc[i];
  res.sinkCompleted.resize(nSk);
  for (std::size_t i{}; i < nSk; ++i) {
    res.sinkCompleted[i] = rt.sinkCompleted[i] - snapSink[i];
    res.finished += res.sinkCompleted[i];
  }
  res.stations.resize(nSt);
  for (std::size_t i{}; i < nSt; ++i) {
    LS::StationStats o{};
    for (int c{}; c < 16; ++c) o.codeTicks[c] = rt.ss[i].codeTicks[c] - snapS[i].codeTicks[c];
    for (int sl{}; sl < 8; ++sl)
      o.starvedSlotTicks[sl] = rt.ss[i].starvedSlotTicks[sl] - snapS[i].starvedSlotTicks[sl];
    o.jobsStarted = rt.ss[i].jobsStarted - snapS[i].jobsStarted;
    o.jobsDone = rt.ss[i].jobsDone - snapS[i].jobsDone;
    o.periods = rt.ss[i].periods - snapS[i].periods;
    res.stations[i] = o;
  }
  res.belts.resize(nBelts);
  for (std::size_t i{}; i < nBelts; ++i) {
    LS::BeltStats o{};
    o.occInt = rt.bs[i].occInt - snapB[i].occInt;
    o.waitInt = rt.bs[i].waitInt - snapB[i].waitInt;
    o.entered = rt.bs[i].entered - snapB[i].entered;
    o.taken = rt.bs[i].taken - snapB[i].taken;
    o.sojourn = rt.bs[i].sojourn - snapB[i].sojourn;
    o.fullTicks = rt.bs[i].fullTicks - snapB[i].fullTicks;
    o.emptyTicks = rt.bs[i].emptyTicks - snapB[i].emptyTicks;
    o.backlogTicks = rt.bs[i].backlogTicks - snapB[i].backlogTicks;
    o.transitTicks = rt.bs[i].transitTicks - snapB[i].transitTicks;
    o.limitTicks = rt.bs[i].limitTicks - snapB[i].limitTicks;
    o.periods = rt.bs[i].periods - snapB[i].periods;
    res.belts[i] = o;
  }
  res.routed.resize(nSp);
  for (std::size_t i{}; i < nSp; ++i)
    for (int j{}; j < 16; ++j)
      res.routed[i][j] = rt.spRouted[i][j] - snapRouted[i][j];
  return res;
}

} // namespace lbref
