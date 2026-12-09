/// @file report.cpp
/// @brief `buildReport`: aggregate, diagnosis and names to a `Report`
///        (Specs §12).
module LineSimulator;

import std;

namespace LS {

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

constexpr u8 kSource{static_cast<u8>(NodeKind::Source)};
constexpr u8 kSplitter{static_cast<u8>(NodeKind::Splitter)};
constexpr u8 kMerger{static_cast<u8>(NodeKind::Merger)};
constexpr u8 kStation{static_cast<u8>(NodeKind::Station)};
constexpr u8 kSink{static_cast<u8>(NodeKind::Sink)};

MetricStat scaled(MetricStat m, double f) {
  m.mean *= f;
  m.sd *= f;
  m.half *= f;
  return m;
}

} // namespace

std::string_view kindName(u8 kind) noexcept {
  switch (kind) {
  case kSource: return "source";
  case kSplitter: return "splitter";
  case kMerger: return "merger";
  case kStation: return "station";
  case kSink: return "sink";
  case beltKind: return "belt";
  default: return "unknown";
  }
}

std::string stateName(u8 s) {
  if (s == codeWorking) return "working";
  if (s == codeBlocked) return "blocked";
  if (s >= codeStarved0 && s < codeStarvedMulti)
    return "starved_slot_" + std::to_string(s - codeStarved0);
  if (s == codeStarvedMulti) return "starved_multi";
  if (s == codeReady) return "ready";
  if (s == waitingForRoom) return "waiting_for_room";
  if (s == waitingForSupply) return "waiting_for_supply";
  return "unknown";
}

std::string_view policyName(OutputPolicy p) noexcept {
  switch (p) {
  case OutputPolicy::ShortestQueue: return "shortestQueue";
  case OutputPolicy::RoundRobin: return "roundRobin";
  case OutputPolicy::Random: return "random";
  case OutputPolicy::FillFirst: return "fillFirst";
  }
  return "unknown";
}

std::string_view policyName(InputPolicy p) noexcept {
  switch (p) {
  case InputPolicy::FirstBlocked: return "firstBlocked";
  case InputPolicy::OldestFirst: return "oldestFirst";
  case InputPolicy::RoundRobin: return "roundRobin";
  case InputPolicy::Priority: return "priority";
  }
  return "unknown";
}

Report buildReport(const Aggregate& a, const Diagnosis& dg, const Compiled& k,
                   const Names& n, std::span<const Warning> warnings) {
  Report R;
  const MetricLayout& L{a.layout};
  const auto M{[&](u32 i) { return a.metrics[i]; }};
  const auto kid{[&](Ref r) { return KindId{kindName(r.kind), n.id(r)}; }};
  const auto beltId{[&](u16 b) { return n.id(Ref{beltKind, b}); }};
  const auto engine{[&](u8 kind, std::size_t modelIdx) { return n.engineOf[kind][modelIdx]; }};
  const auto count{[&](u8 kind) { return n.ids[kind].size(); }};

  R.deadlock = a.deadlocked > 0;
  R.run = a.run;
  R.used = a.nUsed;
  R.deadlocked = a.deadlocked;
  R.bucketTicks = a.bucketTicks;
  R.warnings.assign(warnings.begin(), warnings.end());
  for (const auto& [rep, info] : a.deadlocks) {
    R.deadlockReplications.push_back(rep);
    if (R.deadlockDetails.size() >= deadlockDetailsMax)
      continue;
    DeadlockDetail d{rep, info.at, {}, {}, info.cycle};
    for (const WaitVertex& w : info.stuck)
      d.stuck.push_back({kid(w.node), stateName(w.state)});
    for (const WaitVertex& w : info.path)
      d.path.push_back({kid(w.node), stateName(w.state)});
    R.deadlockDetails.push_back(std::move(d));
  }
  R.integrityOk = a.integrityOk;
  R.firstBadReplication = a.firstBadReplication;
  R.moreReplications = a.moreReplications;
  R.suggestedReplications = a.suggestedReplications;
  R.warmupTooShort = a.warmupTooShort;
  R.horizonTooShort = a.horizonTooShort;
  R.suggestedWarmupTicks = a.suggestedWarmupTicks;
  R.finished = a.finishedPerReplication;
  R.stats = a.nUsed > 0;

  // Component ids and structure are always present; metrics are count 0
  // (null) when no replication was used.
  for (std::size_t mi{}; mi < count(kSource); ++mi) {
    const u16 e{engine(kSource, mi)};
    R.sources.push_back({n.id({kSource, e}), M(L.source[e])});
  }
  for (std::size_t mi{}; mi < count(kSplitter); ++mi) {
    const u16 e{engine(kSplitter, mi)};
    SplitterRow s{n.id({kSplitter, e}), policyName(static_cast<OutputPolicy>(k.spPolicy[e])),
                  {}, {}};
    for (u8 j{}; j < k.spOutCount[e]; ++j) {
      s.outputs.push_back(beltId(k.spOutBelts[k.spOutFirst[e] + j]));
      s.share.push_back(M(L.splitter[e] + j));
    }
    R.splitters.push_back(std::move(s));
  }
  for (std::size_t mi{}; mi < count(kMerger); ++mi) {
    const u16 e{engine(kMerger, mi)};
    MergerRow g{n.id({kMerger, e}), policyName(static_cast<InputPolicy>(k.mgPolicy[e])), {},
                beltId(k.mgOutBelt[e]), {}};
    for (u8 p{}; p < k.mgInCount[e]; ++p) {
      g.inputs.push_back(beltId(static_cast<u16>(k.mgFirstIn[e] + p)));
      g.share.push_back(M(L.merger[e] + p));
    }
    R.mergers.push_back(std::move(g));
  }
  for (std::size_t mi{}; mi < count(kStation); ++mi) {
    const u16 e{engine(kStation, mi)};
    StationRow s;
    s.id = n.id({kStation, e});
    s.level = k.levelOfPos[k.drainOf({kStation, e})];
    for (u8 p{}; p < k.stInCount[e]; ++p)
      s.inputs.push_back(beltId(static_cast<u16>(k.stFirstIn[e] + p)));
    s.output = beltId(k.stOutBelt[e]);
    for (u8 sl{}; sl < k.stSlotCount[e]; ++sl) {
      SlotRow row;
      const u8 type{k.stSlotType[std::size_t{e} * 8 + sl]};
      const std::uint64_t tags{k.stSlotTags[std::size_t{e} * 8 + sl]};
      if (type > 0 && type <= n.items.size()) {
        row.itemId = n.items[type - 1];
        for (u32 bit{}; bit < 64; ++bit)
          if (((tags >> bit) & 1) && bit < n.tags[type - 1].size())
            row.tags.push_back(n.tags[type - 1][bit]);
      }
      for (u16 c{k.stSlotCand[std::size_t{e} * 8 + sl]}; c; c &= static_cast<u16>(c - 1))
        row.candidates.push_back(beltId(static_cast<u16>(k.stFirstIn[e] + std::countr_zero(c))));
      s.slots.push_back(std::move(row));
      s.starvedExclusive.push_back(M(L.slot(e, sl, false)));
      s.starvedAny.push_back(M(L.slot(e, sl, true)));
    }
    s.utilization = M(L.at(e, StationMetric::Utilization));
    s.blocked = M(L.at(e, StationMetric::Blocked));
    s.starved = M(L.at(e, StationMetric::Starved));
    s.jobRate = M(L.at(e, StationMetric::JobRate));
    s.meanJobTicks = M(L.at(e, StationMetric::MeanJobTicks));
    for (u32 i{}; i < k.stDurCount[e]; ++i)
      s.nominalJobTicks += k.durations[k.stDurFirst[e] + i].effectiveMean;
    s.activePeriodTicks = M(L.at(e, StationMetric::ActivePeriodTicks));
    R.stations.push_back(std::move(s));
  }
  for (std::size_t mi{}; mi < count(kSink); ++mi) {
    const u16 e{engine(kSink, mi)};
    R.sinks.push_back({n.id({kSink, e}), M(L.sink[e])});
  }
  for (std::size_t mi{}; mi < count(beltKind); ++mi) {
    const u16 b{engine(beltKind, mi)};
    BeltRow r;
    r.id = beltId(b);
    r.from = n.id(k.beltProducer[b]);
    r.to = n.id(k.beltConsumer[b]);
    r.capacity = k.beltCap[b];
    r.travelTicks = k.beltTravel[b];
    r.occupancy = M(L.at(b, BeltMetric::Occupancy));
    r.fillRatio = scaled(r.occupancy, 1.0 / k.beltCap[b]);
    r.available = M(L.at(b, BeltMetric::Available));
    r.full = M(L.at(b, BeltMetric::Full));
    r.empty = M(L.at(b, BeltMetric::Empty));
    r.backlog = M(L.at(b, BeltMetric::Backlog));
    r.transitLimited = M(L.at(b, BeltMetric::TransitLimited));
    r.limit = M(L.at(b, BeltMetric::Limit));
    r.flow = M(L.at(b, BeltMetric::Flow));
    r.saturation = M(L.at(b, BeltMetric::Saturation));
    r.sojournTicks = M(L.at(b, BeltMetric::SojournTicks));
    r.activePeriodTicks = M(L.at(b, BeltMetric::ActivePeriodTicks));
    R.belts.push_back(std::move(r));
  }
  if (!R.stats)
    return R;

  R.line = {M(MetricLayout::line(LineMetric::Finished)),
            M(MetricLayout::line(LineMetric::Throughput)),
            M(MetricLayout::line(LineMetric::Wip)),
            M(MetricLayout::line(LineMetric::LeadTicks)),
            M(MetricLayout::line(LineMetric::LeadMaxTicks)),
            a.finishedMin,
            a.finishedMax,
            a.relHalfWidth};
  for (const RankEntry& e : dg.ranking)
    R.ranking.push_back({e.rank, kid(e.ref), e.activePeriod, e.activeShare, e.joint});

  // Diagnosis with ids.
  DiagnosisBlock& D{R.diagnosis};
  if (dg.top)
    D.top = kid(*dg.top);
  for (Ref r : dg.joint)
    D.joint.push_back(kid(r));
  for (const Finding& f : dg.findings) {
    FindingRow row{codeName(f.code), std::nullopt, f.slot, {}, {}, f.hintCapacity};
    if (f.subject.index != noIndex)
      row.subject = kid(f.subject);
    for (const Evidence& ev : f.evidence) {
      EvidenceRow er{ev.name, ev.value, {}, {}, !ev.list.empty(), !ev.metrics.empty()};
      for (const auto& [ref, value] : ev.list)
        er.list.emplace_back(n.id(ref), value);
      for (const auto& [ref, stat] : ev.metrics)
        er.metrics.emplace_back(kid(ref), stat);
      row.evidence.push_back(std::move(er));
    }
    for (Ref r : f.trace)
      row.trace.push_back(kid(r));
    D.findings.push_back(std::move(row));
  }
  for (const auto& d : dg.dominant)
    D.dominant.push_back(d ? std::optional<KindId>{kid(*d)} : std::nullopt);
  D.dominantValue = dg.dominantValue;
  D.shiftIndex = dg.shiftIndex;

  // Heatmaps (Specs §12.5) from the exact series accumulators.
  const SeriesAccumulator& S{a.series};
  const u32 B{S.buckets()};
  for (u32 j{}; j < B; ++j)
    R.series.bucketEndTicks.push_back(a.run.bucketEnd(j));
  const u32 beltBase{lineSeriesCount + stationSeriesCount * k.nStations};
  const auto stQ{[&](u16 e, u32 i) { return lineSeriesCount + stationSeriesCount * e + i; }};
  const auto btQ{[&](u16 b, u32 i) { return beltBase + beltSeriesCount * b + i; }};
  std::vector<u16> stModel, btModel;
  for (std::size_t mi{}; mi < count(kStation); ++mi)
    stModel.push_back(engine(kStation, mi));
  for (std::size_t mi{}; mi < count(beltKind); ++mi)
    btModel.push_back(engine(beltKind, mi));
  // Appends one row of B cells: value = mean(q) * scale(j) (or a ratio).
  const auto rowOf{[&](Heatmap& h, u32 q, auto scale) {
    for (u32 j{}; j < B; ++j) {
      const double f{scale(j)};
      h.data.push_back(S.mean(q, j) * f);
      h.sd.push_back(S.sd(q, j) * f);
      h.max = std::max(h.max, h.data.back());
    }
  }};
  const auto perTick{[&](u32 j) { return 1.0 / a.bucketTicks[j]; }};
  const auto one{[](u32) { return 1.0; }};

  Heatmap h1{"H1", {"working", "blocked", "starved"}, {}, {}, {}, 0};
  for (u16 e : stModel)
    h1.rows.push_back(kid({kStation, e}));
  for (u32 layer{}; layer < 3; ++layer)
    for (u16 e : stModel)
      rowOf(h1, stQ(e, layer), perTick);
  Heatmap h2{"H2", {}, {}, {}, {}, 0};
  for (u16 e : stModel) {
    h2.rows.push_back(kid({kStation, e}));
    for (u32 j{}; j < B; ++j) {
      const double per{1.0 / std::max(1.0, S.mean(stQ(e, 4), j))};
      h2.data.push_back(S.mean(stQ(e, 0), j) * per);
      h2.sd.push_back(S.sd(stQ(e, 0), j) * per);
    }
  }
  for (u16 b : btModel) {
    h2.rows.push_back(kid({beltKind, b}));
    for (u32 j{}; j < B; ++j) {
      const double per{1.0 / std::max(1.0, S.mean(btQ(b, 6), j))};
      h2.data.push_back(S.mean(btQ(b, 4), j) * per);
      h2.sd.push_back(S.sd(btQ(b, 4), j) * per);
    }
  }
  Heatmap h3{"H3", {}, {}, {}, {}, 0};
  Heatmap h4{"H4", {}, {}, {}, {}, 0};
  for (u16 b : btModel) {
    h3.rows.push_back(kid({beltKind, b}));
    h4.rows.push_back(kid({beltKind, b}));
    rowOf(h3, btQ(b, 0), [&](u32 j) { return 1.0 / (static_cast<double>(k.beltCap[b]) * a.bucketTicks[j]); });
    rowOf(h4, btQ(b, 2), perTick);
  }
  Heatmap h5{"H5", {}, {}, {}, {}, 0};
  for (u16 b : btModel) {
    h5.rows.push_back(kid({beltKind, b}));
    rowOf(h5, btQ(b, 5), one);
  }
  for (u16 e : stModel) {
    h5.rows.push_back(kid({kStation, e}));
    rowOf(h5, stQ(e, 3), one);
  }
  Heatmap h6{"H6", {}, {{"line", "completed"}, {"line", "wip"}}, {}, {}, 0};
  rowOf(h6, 0, one);
  rowOf(h6, 1, perTick);
  R.series.matrices = {std::move(h1), std::move(h2), std::move(h3),
                       std::move(h4), std::move(h5), std::move(h6)};
  return R;
}

} // namespace LS
