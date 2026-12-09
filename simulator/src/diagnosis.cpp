/// @file diagnosis.cpp
/// @brief Bottleneck rating, joint set, findings and traces (Specs §11).
module LineSimulator;

import std;

namespace LS {

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

constexpr u8 stationKind{static_cast<u8>(NodeKind::Station)};

/// Reads metric means; NaN (no contribution) reads as 0 in comparisons.
class View {
public:
  View(const Aggregate& a, const Compiled& k, const Names& n) : a_{a}, k_{k}, n_{n} {}

  [[nodiscard]] double m(u32 idx) const noexcept {
    const double v{a_.metrics[idx].mean};
    return std::isnan(v) ? 0.0 : v;
  }
  [[nodiscard]] double st(u16 e, StationMetric x) const noexcept { return m(a_.layout.at(e, x)); }
  [[nodiscard]] double bt(u16 b, BeltMetric x) const noexcept { return m(a_.layout.at(b, x)); }
  [[nodiscard]] double sx(u16 e, u8 k) const noexcept { return m(a_.layout.slot(e, k, false)); }
  [[nodiscard]] double sany(u16 e, u8 k) const noexcept { return m(a_.layout.slot(e, k, true)); }

  /// Candidate belts of station slot k, ascending engine index.
  [[nodiscard]] std::vector<u16> candidates(u16 e, u8 k) const {
    std::vector<u16> out;
    for (u16 c{k_.stSlotCand[std::size_t{e} * 8 + k]}; c; c &= static_cast<u16>(c - 1))
      out.push_back(static_cast<u16>(k_.stFirstIn[e] + std::countr_zero(c)));
    return out;
  }
  /// Belt with the highest metric among `belts`; ties take the lowest index.
  [[nodiscard]] u16 argmax(std::span<const u16> belts, BeltMetric x) const {
    u16 best{noIndex};
    double v{-1.0};
    for (u16 b : belts)
      if (bt(b, x) > v || (bt(b, x) == v && b < best)) {
        v = bt(b, x);
        best = b;
      }
    return best;
  }
  /// Model array position, for tie-breaks.
  [[nodiscard]] u16 model(Ref r) const noexcept { return n_.modelOf[r.kind][r.index]; }

  const Aggregate& a_;
  const Compiled& k_;
  const Names& n_;
};

/// Order key of step 1: mean descending, stations before belts, model order.
bool rankedBefore(const View& v, Ref x, double ax, Ref y, double ay) {
  if (ax != ay)
    return ax > ay;
  if (x.kind != y.kind)
    return x.kind == stationKind;
  return v.model(x) < v.model(y);
}

std::vector<Ref> traceDown(const View& v, u16 s) {
  const Compiled& k{v.k_};
  std::vector<Ref> t;
  u16 b{k.stOutBelt[s]};
  t.push_back({beltKind, b});
  for (std::size_t guard{}; guard <= std::size_t{k.nNodes} + k.nBelts; ++guard) {
    if (v.bt(b, BeltMetric::Limit) >= thetaLimit)
      break;
    const Ref c{k.beltConsumer[b]};
    switch (static_cast<NodeKind>(c.kind)) {
    case NodeKind::Splitter: {
      t.push_back(c);
      const std::span<const u16> outs{&k.spOutBelts[k.spOutFirst[c.index]], k.spOutCount[c.index]};
      b = v.argmax(outs, BeltMetric::Full);
      t.push_back({beltKind, b});
      continue;
    }
    case NodeKind::Merger:
      t.push_back(c);
      b = k.mgOutBelt[c.index];
      t.push_back({beltKind, b});
      continue;
    case NodeKind::Station:
      t.push_back(c);
      if (v.st(c.index, StationMetric::Blocked) >= thetaBlock) {
        b = k.stOutBelt[c.index];
        t.push_back({beltKind, b});
        continue;
      }
      break;
    default: // sink (a source never consumes)
      break;
    }
    break;
  }
  return t;
}

std::vector<Ref> traceUp(const View& v, u16 s, u8 slot) {
  const Compiled& k{v.k_};
  std::vector<Ref> t;
  u16 b{v.argmax(v.candidates(s, slot), BeltMetric::Empty)};
  t.push_back({beltKind, b});
  for (std::size_t guard{}; guard <= std::size_t{k.nNodes} + k.nBelts; ++guard) {
    if (v.bt(b, BeltMetric::Limit) >= thetaLimit)
      break;
    const Ref p{k.beltProducer[b]};
    t.push_back(p);
    switch (static_cast<NodeKind>(p.kind)) {
    case NodeKind::Splitter:
      b = k.spInBelt[p.index];
      t.push_back({beltKind, b});
      continue;
    case NodeKind::Merger: {
      std::vector<u16> ins(k.mgInCount[p.index]);
      std::iota(ins.begin(), ins.end(), k.mgFirstIn[p.index]);
      b = v.argmax(ins, BeltMetric::Empty);
      t.push_back({beltKind, b});
      continue;
    }
    case NodeKind::Station: {
      if (v.st(p.index, StationMetric::Starved) < thetaStarve)
        break;
      u8 best{};
      for (u8 q{1}; q < k.stSlotCount[p.index]; ++q)
        if (v.sx(p.index, q) > v.sx(p.index, best))
          best = q;
      b = v.argmax(v.candidates(p.index, best), BeltMetric::Empty);
      t.push_back({beltKind, b});
      continue;
    }
    default: // source
      break;
    }
    break;
  }
  return t;
}

Evidence num(std::string name, double value) { return {std::move(name), value, {}, {}}; }

} // namespace

std::string_view codeName(FindingCode c) noexcept {
  switch (c) {
  case FindingCode::StationCapacity: return "station_capacity";
  case FindingCode::UpstreamLimiting: return "upstream_limiting";
  case FindingCode::DownstreamBlocked: return "downstream_blocked";
  case FindingCode::BeltLimit: return "belt_limit";
  case FindingCode::UnevenParallel: return "uneven_parallel";
  case FindingCode::MergeUnfair: return "merge_unfair";
  case FindingCode::ShiftingBottleneck: return "shifting_bottleneck";
  }
  return "unknown";
}

Diagnosis diagnose(const Aggregate& a, const Compiled& k, const Names& names) {
  Diagnosis d;
  if (a.nUsed == 0)
    return d;
  const View v{a, k, names};
  const std::size_t K{a.rankedCount()};
  const auto refOf{[&](std::size_t i) {
    return i < k.nStations ? Ref{stationKind, static_cast<u16>(i)}
                           : Ref{beltKind, static_cast<u16>(i - k.nStations)};
  }};
  const auto metricOf{[&](std::size_t i) -> const MetricStat& {
    return i < k.nStations
               ? a.metrics[a.layout.at(static_cast<u16>(i), StationMetric::ActivePeriodTicks)]
               : a.metrics[a.layout.at(static_cast<u16>(i - k.nStations),
                                       BeltMetric::ActivePeriodTicks)];
  }};
  const auto shareOf{[&](std::size_t i) {
    return i < k.nStations ? v.st(static_cast<u16>(i), StationMetric::Utilization)
                           : v.bt(static_cast<u16>(i - k.nStations), BeltMetric::TransitLimited);
  }};
  const auto meanOf{[&](std::size_t i) {
    const double m{metricOf(i).mean};
    return std::isnan(m) ? 0.0 : m;
  }};

  // §11.3 step 1 & 3: order components with activeShare >= thetaMin;
  // components below thetaMin are never the constraint and are left out.
  std::vector<std::size_t> order;
  order.reserve(K);
  for (std::size_t i{}; i < K; ++i)
    if (shareOf(i) >= thetaMin)
      order.push_back(i);
  std::ranges::sort(order, [&](std::size_t x, std::size_t y) {
    return rankedBefore(v, refOf(x), meanOf(x), refOf(y), meanOf(y));
  });
  std::vector<char> joint(K, 0);
  std::vector<u32> rankOf(K, 0);
  if (!order.empty()) {
    const std::size_t top{order.front()};
    d.top = refOf(top);

    // Step 2: paired differences over the used replications (eligible components only).
    joint[top] = 1;
    for (std::size_t c : order) {
      if (c == top)
        continue;
      if (a.nUsed < 2) {
        joint[c] = meanOf(c) == meanOf(top);
        continue;
      }
      Welford w;
      for (std::size_t r{}; r < a.replications; ++r) {
        const double at{a.ranking[r * K + top]};
        const double ac{a.ranking[r * K + c]};
        if (!std::isnan(at) && !std::isnan(ac))
          w.add(at - ac);
      }
      if (w.count < 2) {
        joint[c] = w.mean == 0.0;
        continue;
      }
      const double half{tValue(w.count - 1, a.run.confidenceIndex) * w.sd() /
                        std::sqrt(static_cast<double>(w.count))};
      joint[c] = w.mean - half <= 0.0;
    }
    for (std::size_t i : order) {
      if (joint[i])
        d.joint.push_back(refOf(i));
      RankEntry e{refOf(i), static_cast<u32>(d.ranking.size() + 1), metricOf(i), shareOf(i),
                  joint[i] != 0};
      rankOf[i] = e.rank;
      d.ranking.push_back(e);
    }
  }

  // §11.5 findings, generated in (code, kind, index, slot) order.
  auto& F{d.findings};
  for (u16 e{}; e < k.nStations; ++e) { // StationCapacity
    double qmax{};
    for (u16 b : v.candidates(e, 0))
      qmax = std::max(qmax, v.bt(b, BeltMetric::Full));
    const double U{v.st(e, StationMetric::Utilization)};
    if (U >= thetaUtil && qmax >= thetaFull)
      F.push_back({FindingCode::StationCapacity, {stationKind, e}, std::nullopt,
                   {num("utilization", U), num("qmax", qmax),
                    num("activePeriodTicks", v.st(e, StationMetric::ActivePeriodTicks)),
                    num("rank", rankOf[e])},
                   {}, std::nullopt});
  }
  for (u16 e{}; e < k.nStations; ++e) // UpstreamLimiting
    for (u8 s{}; s < k.stSlotCount[e]; ++s)
      if (v.sx(e, s) >= thetaStarve)
        F.push_back({FindingCode::UpstreamLimiting, {stationKind, e}, s,
                     {num("starvedExclusive", v.sx(e, s)), num("starvedAny", v.sany(e, s))},
                     traceUp(v, e, s), std::nullopt});
  for (u16 e{}; e < k.nStations; ++e) // DownstreamBlocked
    if (const double Bk{v.st(e, StationMetric::Blocked)}; Bk >= thetaBlock)
      F.push_back({FindingCode::DownstreamBlocked, {stationKind, e}, std::nullopt,
                   {num("blocked", Bk)}, traceDown(v, e), std::nullopt});
  for (u16 b{}; b < k.nBelts; ++b) { // BeltLimit
    const double L{v.bt(b, BeltMetric::Limit)};
    const double sat{v.bt(b, BeltMetric::Saturation)};
    const u16 cs{k.beltConsumerStation[b]};
    const bool starvedConsumer{cs != noIndex && v.st(cs, StationMetric::Starved) >= thetaStarve};
    if (!(L >= thetaLimit || (sat >= thetaSat && starvedConsumer)))
      continue;
    Finding f{FindingCode::BeltLimit, {beltKind, b}, std::nullopt,
              {num("limit", L), num("saturation", sat),
               num("activePeriodTicks", v.bt(b, BeltMetric::ActivePeriodTicks))},
              {}, std::nullopt};
    if (cs != noIndex) { // §11.7
      double J{};
      for (u32 i{}; i < k.stDurCount[cs]; ++i)
        J += k.durations[k.stDurFirst[cs] + i].effectiveMean;
      if (J > 0) {
        const auto hint{static_cast<u32>(std::ceil(k.beltTravel[b] / J)) + 1u};
        if (hint > k.beltCap[b])
          f.hintCapacity = hint;
      }
    }
    F.push_back(std::move(f));
  }
  for (u16 e{}; e < k.nSplitters; ++e) { // UnevenParallel
    Evidence util{"utilization", 0, {}, {}};
    Evidence share{"share", 0, {}, {}};
    double lo{2}, hi{-1};
    for (u8 j{}; j < k.spOutCount[e]; ++j) {
      const u16 ob{k.spOutBelts[k.spOutFirst[e] + j]};
      share.list.emplace_back(Ref{beltKind, ob}, v.m(a.layout.splitter[e] + j));
      const u16 cs{k.beltConsumerStation[ob]};
      if (cs == noIndex || std::ranges::any_of(util.list, [&](auto& p) { return p.first.index == cs; }))
        continue;
      const double U{v.st(cs, StationMetric::Utilization)};
      util.list.emplace_back(Ref{stationKind, cs}, U);
      lo = std::min(lo, U);
      hi = std::max(hi, U);
    }
    if (util.list.size() >= 2 && hi - lo >= thetaImbalance)
      F.push_back({FindingCode::UnevenParallel, {static_cast<u8>(NodeKind::Splitter), e},
                   std::nullopt, {std::move(util), std::move(share)}, {}, std::nullopt});
  }
  const auto unfair{[&](std::span<const u16> belts, Ref subject, std::optional<u8> slot) {
    if (belts.size() < 2)
      return;
    double total{};
    for (u16 b : belts)
      total += v.bt(b, BeltMetric::Flow);
    if (total <= 0)
      return;
    bool hit{};
    for (u16 x : belts)
      if (v.bt(x, BeltMetric::Flow) / total >= thetaShare)
        for (u16 y : belts)
          hit |= y != x && v.bt(y, BeltMetric::Full) >= thetaFull;
    if (!hit)
      return;
    Evidence share{"share", 0, {}, {}};
    Evidence full{"full", 0, {}, {}};
    for (u16 b : belts) {
      share.list.emplace_back(Ref{beltKind, b}, v.bt(b, BeltMetric::Flow) / total);
      full.list.emplace_back(Ref{beltKind, b}, v.bt(b, BeltMetric::Full));
    }
    F.push_back({FindingCode::MergeUnfair, subject, slot, {std::move(share), std::move(full)}, {},
                 std::nullopt});
  }};
  for (u16 e{}; e < k.nMergers; ++e) { // MergeUnfair: mergers, then station slots
    std::vector<u16> ins(k.mgInCount[e]);
    std::iota(ins.begin(), ins.end(), k.mgFirstIn[e]);
    unfair(ins, {static_cast<u8>(NodeKind::Merger), e}, std::nullopt);
  }
  for (u16 e{}; e < k.nStations; ++e)
    for (u8 s{}; s < k.stSlotCount[e]; ++s)
      unfair(v.candidates(e, s), {stationKind, e}, s);
  if (d.joint.size() >= 2) { // ShiftingBottleneck (Specs §11.5: members with metric objects)
    Evidence members{"members", 0, {}, {}};
    for (std::size_t i : order)
      if (joint[i])
        members.metrics.emplace_back(refOf(i), metricOf(i));
    F.push_back({FindingCode::ShiftingBottleneck, {0, noIndex}, std::nullopt,
                 {std::move(members)}, {}, std::nullopt});
  }

  // §11.6 time-resolved bottleneck from the series means.
  const SeriesAccumulator& S{a.series};
  std::vector<std::size_t> tieOrder(K);
  std::iota(tieOrder.begin(), tieOrder.end(), std::size_t{});
  std::ranges::sort(tieOrder, [&](std::size_t x, std::size_t y) {
    return rankedBefore(v, refOf(x), 0.0, refOf(y), 0.0);
  });
  const u32 beltBase{lineSeriesCount + stationSeriesCount * k.nStations};
  u32 measured{}, shifted{};
  for (u32 j{}; j < S.buckets(); ++j) {
    std::optional<Ref> best;
    double bestVal{0.0};
    if (S.count() > 0)
      for (std::size_t i : tieOrder) {
        double active, periods;
        if (i < k.nStations) {
          const u32 q{lineSeriesCount + stationSeriesCount * static_cast<u32>(i)};
          active = S.mean(q + 0, j);
          periods = S.mean(q + 4, j);
        } else {
          const u32 q{beltBase + beltSeriesCount * static_cast<u32>(i - k.nStations)};
          active = S.mean(q + 4, j);
          periods = S.mean(q + 6, j);
        }
        const double val{active / std::max(1.0, periods)};
        if (val > bestVal) {
          bestVal = val;
          best = refOf(i);
        }
      }
    d.dominant.push_back(best);
    d.dominantValue.push_back(bestVal);
    if (j >= a.run.firstMeasuredBucket) {
      ++measured;
      if (best != d.top)
        ++shifted;
    }
  }
  d.shiftIndex = measured ? static_cast<double>(shifted) / measured : 0.0;
  return d;
}

} // namespace LS
