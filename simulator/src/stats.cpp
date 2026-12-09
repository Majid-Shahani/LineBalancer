/// @file stats.cpp
/// @brief Implementation of `LineSimulator:stats`.
module LineSimulator;

import std;

namespace LS {

namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr double nan{std::numeric_limits<double>::quiet_NaN()};

double ratio(double a, double b) { return b == 0.0 ? nan : a / b; }

/// 64 x 64 -> 128-bit product as (lo, hi).
std::pair<u64, u64> mul128(u64 a, u64 b) noexcept {
  const u64 aLo{a & 0xFFFFFFFFu}, aHi{a >> 32}, bLo{b & 0xFFFFFFFFu}, bHi{b >> 32};
  const u64 ll{aLo * bLo}, lh{aLo * bHi}, hl{aHi * bLo}, hh{aHi * bHi};
  const u64 mid{(ll >> 32) + (lh & 0xFFFFFFFFu) + (hl & 0xFFFFFFFFu)};
  const u64 lo{(mid << 32) | (ll & 0xFFFFFFFFu)};
  const u64 hi{hh + (lh >> 32) + (hl >> 32) + (mid >> 32)};
  return {lo, hi};
}

void add128(u64& lo, u64& hi, u64 addLo, u64 addHi) noexcept {
  const u64 old{lo};
  lo += addLo;
  hi += addHi + (lo < old ? 1u : 0u);
}

double toDouble(u64 lo, u64 hi) noexcept {
  return static_cast<double>(hi) * 0x1.0p64 + static_cast<double>(lo);
}

struct TRow {
  u32 df;
  double t[3];
};

constexpr std::array<TRow, 34> tTable{{
    {1, {6.314, 12.706, 63.657}}, {2, {2.920, 4.303, 9.925}},
    {3, {2.353, 3.182, 5.841}},   {4, {2.132, 2.776, 4.604}},
    {5, {2.015, 2.571, 4.032}},   {6, {1.943, 2.447, 3.707}},
    {7, {1.895, 2.365, 3.499}},   {8, {1.860, 2.306, 3.355}},
    {9, {1.833, 2.262, 3.250}},   {10, {1.812, 2.228, 3.169}},
    {11, {1.796, 2.201, 3.106}},  {12, {1.782, 2.179, 3.055}},
    {13, {1.771, 2.160, 3.012}},  {14, {1.761, 2.145, 2.977}},
    {15, {1.753, 2.131, 2.947}},  {16, {1.746, 2.120, 2.921}},
    {17, {1.740, 2.110, 2.898}},  {18, {1.734, 2.101, 2.878}},
    {19, {1.729, 2.093, 2.861}},  {20, {1.725, 2.086, 2.845}},
    {21, {1.721, 2.080, 2.831}},  {22, {1.717, 2.074, 2.819}},
    {23, {1.714, 2.069, 2.807}},  {24, {1.711, 2.064, 2.797}},
    {25, {1.708, 2.060, 2.787}},  {26, {1.706, 2.056, 2.779}},
    {27, {1.703, 2.052, 2.771}},  {28, {1.701, 2.048, 2.763}},
    {29, {1.699, 2.045, 2.756}},  {30, {1.697, 2.042, 2.750}},
    {40, {1.684, 2.021, 2.704}},  {60, {1.671, 2.000, 2.660}},
    {120, {1.658, 1.980, 2.617}}, {0, {1.645, 1.960, 2.576}}, // df 0 = infinity
}};

} // namespace

// ---------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------

MetricLayout makeMetricLayout(const Compiled& k) {
  MetricLayout L;
  u32 next{lineMetricCount};
  for (std::uint16_t e{}; e < k.nSources; ++e)
    L.source.push_back(next++);
  for (std::uint16_t e{}; e < k.nSplitters; ++e) {
    L.splitter.push_back(next);
    next += k.spOutCount[e];
  }
  for (std::uint16_t e{}; e < k.nMergers; ++e) {
    L.merger.push_back(next);
    next += k.mgInCount[e];
  }
  for (std::uint16_t e{}; e < k.nStations; ++e) {
    L.station.push_back(next);
    next += stationMetricCount + 2u * k.stSlotCount[e];
  }
  for (std::uint16_t e{}; e < k.nSinks; ++e)
    L.sink.push_back(next++);
  for (std::uint16_t b{}; b < k.nBelts; ++b) {
    L.belt.push_back(next);
    next += beltMetricCount;
  }
  L.count = next;
  return L;
}

std::vector<double> deriveMetrics(const Compiled& k, const MetricLayout& L, const RunResult& r) {
  std::vector<double> m(L.count, nan);
  const double W{static_cast<double>(r.windowTicks)};
  const double fin{static_cast<double>(r.finished)};
  m[MetricLayout::line(LineMetric::Finished)] = fin;
  m[MetricLayout::line(LineMetric::Throughput)] = fin / W;
  m[MetricLayout::line(LineMetric::Wip)] = static_cast<double>(r.wipInt) / W;
  m[MetricLayout::line(LineMetric::LeadTicks)] = ratio(static_cast<double>(r.leadSum), fin);
  m[MetricLayout::line(LineMetric::LeadMaxTicks)] =
      r.finished == 0 ? nan : static_cast<double>(r.leadMax);
  for (std::uint16_t e{}; e < k.nSources; ++e)
    m[L.source[e]] = static_cast<double>(r.srcCreated[e]) / W;
  for (std::uint16_t e{}; e < k.nSplitters; ++e) {
    u64 total{};
    for (std::uint8_t j{}; j < k.spOutCount[e]; ++j)
      total += r.routed[e][j];
    for (std::uint8_t j{}; j < k.spOutCount[e]; ++j)
      m[L.splitter[e] + j] = ratio(static_cast<double>(r.routed[e][j]), static_cast<double>(total));
  }
  for (std::uint16_t e{}; e < k.nMergers; ++e) {
    u64 total{};
    for (std::uint8_t p{}; p < k.mgInCount[e]; ++p)
      total += r.belts[k.mgFirstIn[e] + p].taken;
    for (std::uint8_t p{}; p < k.mgInCount[e]; ++p)
      m[L.merger[e] + p] = ratio(static_cast<double>(r.belts[k.mgFirstIn[e] + p].taken),
                                 static_cast<double>(total));
  }
  for (std::uint16_t e{}; e < k.nStations; ++e) {
    const StationStats& s{r.stations[e]};
    double starved{};
    for (int c{codeStarved0}; c <= codeStarvedMulti; ++c)
      starved += s.codeTicks[c];
    const double work{static_cast<double>(s.codeTicks[codeWorking])};
    m[L.at(e, StationMetric::Utilization)] = work / W;
    m[L.at(e, StationMetric::Blocked)] = s.codeTicks[codeBlocked] / W;
    m[L.at(e, StationMetric::Starved)] = starved / W;
    m[L.at(e, StationMetric::JobRate)] = static_cast<double>(s.jobsDone) / W;
    m[L.at(e, StationMetric::MeanJobTicks)] = ratio(work, static_cast<double>(s.jobsDone));
    m[L.at(e, StationMetric::ActivePeriodTicks)] = work / std::max<u32>(1, s.periods);
    for (std::uint8_t sl{}; sl < k.stSlotCount[e]; ++sl) {
      m[L.slot(e, sl, false)] = s.codeTicks[codeStarved0 + sl] / W;
      m[L.slot(e, sl, true)] = s.starvedSlotTicks[sl] / W;
    }
  }
  for (std::uint16_t e{}; e < k.nSinks; ++e)
    m[L.sink[e]] = static_cast<double>(r.sinkCompleted[e]) / W;
  for (std::uint16_t b{}; b < k.nBelts; ++b) {
    const BeltStats& s{r.belts[b]};
    const double flow{static_cast<double>(s.taken) / W};
    m[L.at(b, BeltMetric::Occupancy)] = static_cast<double>(s.occInt) / W;
    m[L.at(b, BeltMetric::Available)] = static_cast<double>(s.waitInt) / W;
    m[L.at(b, BeltMetric::Full)] = s.fullTicks / W;
    m[L.at(b, BeltMetric::Empty)] = s.emptyTicks / W;
    m[L.at(b, BeltMetric::Backlog)] = s.backlogTicks / W;
    m[L.at(b, BeltMetric::TransitLimited)] = s.transitTicks / W;
    m[L.at(b, BeltMetric::Limit)] = s.limitTicks / W;
    m[L.at(b, BeltMetric::Flow)] = flow;
    m[L.at(b, BeltMetric::Saturation)] = flow * k.beltTravel[b] / k.beltCap[b];
    m[L.at(b, BeltMetric::SojournTicks)] =
        ratio(static_cast<double>(s.sojourn), static_cast<double>(s.taken));
    m[L.at(b, BeltMetric::ActivePeriodTicks)] =
        static_cast<double>(s.transitTicks) / std::max<u32>(1, s.periods);
  }
  return m;
}

Folded reduce(const Compiled& k, const MetricLayout& L, const RunResult& r) {
  Folded f;
  f.replication = r.replication;
  f.deadlock = r.deadlock;
  f.integrityOk = r.conservationResidual == 0 &&
                  std::ranges::all_of(r.littleResidual, [](auto x) { return x == 0; });
  f.finished = r.finished;
  if (!r.deadlock)
    f.metrics = deriveMetrics(k, L, r);
  return f;
}

// ---------------------------------------------------------------------------
// t values and MSER
// ---------------------------------------------------------------------------

double tValue(std::uint64_t df, std::uint8_t ci) noexcept {
  if (df == 0)
    df = 1;
  if (df <= 30)
    return tTable[df - 1].t[ci];
  // Find grid points g1 < df <= g2 among 30, 40, 60, 120, infinity.
  for (std::size_t i{29}; i + 1 < tTable.size(); ++i) {
    const TRow& lo{tTable[i]};
    const TRow& hi{tTable[i + 1]};
    const double invHi{hi.df == 0 ? 0.0 : 1.0 / hi.df};
    if (hi.df == 0 || df <= hi.df) {
      const double invLo{1.0 / lo.df};
      const double x{1.0 / static_cast<double>(df)};
      return hi.t[ci] + (lo.t[ci] - hi.t[ci]) * (x - invHi) / (invLo - invHi);
    }
  }
  return tTable.back().t[ci];
}

std::uint16_t mserTruncation(std::span<const double> y) noexcept {
  const std::size_t n{y.size()};
  if (n < 2)
    return 0;
  // Reverse Welford: O(n) time, O(1) space (no allocation, genuinely noexcept),
  // and numerically stable against large offsets.
  Welford w;
  const std::size_t maxD{n / 2};
  for (std::size_t j{n}; j-- > maxD + 1;)
    w.add(y[j]);
  std::uint16_t best{static_cast<std::uint16_t>(maxD)};
  double bestVal{std::numeric_limits<double>::infinity()};
  for (std::size_t d{maxD + 1}; d-- > 0;) {
    w.add(y[d]);
    const double m{static_cast<double>(n - d)};
    const double val{w.m2 / (m * m)};
    // Ties (within rounding) keep the smaller d; since d decreases, <= updates best.
    if (d == maxD || val < bestVal - 1e-15 * bestVal) {
      bestVal = val;
      best = static_cast<std::uint16_t>(d);
    } else if (val <= bestVal + 1e-15 * bestVal) {
      bestVal = std::min(bestVal, val);
      best = static_cast<std::uint16_t>(d);
    }
  }
  return best;
}

// ---------------------------------------------------------------------------
// Series accumulator
// ---------------------------------------------------------------------------

SeriesAccumulator::SeriesAccumulator(const Compiled& k, const RunConfig& run)
    : q_{lineSeriesCount + stationSeriesCount * k.nStations + beltSeriesCount * k.nBelts},
      buckets_{run.bucketCount}, stations_{k.nStations}, belts_{k.nBelts},
      sum_(std::size_t{q_} * buckets_, 0), sq_(2 * std::size_t{q_} * buckets_, 0) {}

void SeriesAccumulator::add(const RunResult& r) {
  if (r.seriesRows < buckets_)
    return;
  ++n_;
  const std::size_t width{r.seriesWidth()};
  // Map from series row position to quantity order (Specs §10.6).
  auto cellAdd{[&](u32 quantity, u32 bucket, u64 value) {
    const std::size_t c{std::size_t{quantity} * buckets_ + bucket};
    sum_[c] += value;
    const auto [lo, hi]{mul128(value, value)};
    add128(sq_[2 * c], sq_[2 * c + 1], lo, hi);
  }};
  for (u32 j{}; j < buckets_; ++j) {
    const u64* row{&r.series[j * width]};
    const u64* prev{j == 0 ? nullptr : &r.series[(j - 1) * width]};
    auto diff{[&](std::size_t i) { return row[i] - (prev ? prev[i] : 0); }};
    cellAdd(0, j, diff(1));
    cellAdd(1, j, diff(2));
    for (u32 s{}; s < stations_; ++s)
      for (u32 i{}; i < stationSeriesCount; ++i)
        cellAdd(lineSeriesCount + s * stationSeriesCount + i, j, diff(3 + 5 * s + i));
    const u32 beltBase{lineSeriesCount + stationSeriesCount * stations_};
    const std::size_t rowBelt{3 + 5 * std::size_t{stations_}};
    // Row order: occInt, taken, full, limit, backlog, transit, periods.
    // Quantity order: occInt, full, limit, backlog, transit, taken, periods.
    constexpr std::array<u32, 7> fromRow{0, 2, 3, 4, 5, 1, 6};
    for (u32 b{}; b < belts_; ++b)
      for (u32 i{}; i < beltSeriesCount; ++i)
        cellAdd(beltBase + b * beltSeriesCount + i, j, diff(rowBelt + 7 * b + fromRow[i]));
  }
}

double SeriesAccumulator::mean(u32 quantity, u32 bucket) const noexcept {
  if (n_ == 0)
    return nan;
  return static_cast<double>(sum_[std::size_t{quantity} * buckets_ + bucket]) /
         static_cast<double>(n_);
}

double SeriesAccumulator::sd(u32 quantity, u32 bucket) const noexcept {
  if (n_ < 2)
    return 0.0;
  const std::size_t c{std::size_t{quantity} * buckets_ + bucket};
  // n * sumSq - sum^2, exactly in 128 bits.
  const auto [aLo, aHi0]{mul128(sq_[2 * c], n_)};
  const auto [bLo, bHi]{mul128(sq_[2 * c + 1], n_)};
  const u64 aHi{aHi0 + bLo}; // n x sumSq < 2^102, so bHi is 0
  const auto [sLo, sHi]{mul128(sum_[c], sum_[c])};
  u64 lo{aLo - sLo};
  u64 hi{aHi - sHi - (aLo < sLo ? 1u : 0u)};
  if (hi >> 63) // rounding cannot make it negative, but guard anyway
    lo = hi = 0;
  const double var{toDouble(lo, hi) /
                   (static_cast<double>(n_) * static_cast<double>(n_ - 1))};
  (void)bHi;
  return std::sqrt(var);
}

// ---------------------------------------------------------------------------
// Aggregate
// ---------------------------------------------------------------------------

AggregateBuilder::AggregateBuilder(const Compiled& k, const RunConfig& run) : compiled_{&k} {
  agg_.run = run;
  agg_.replications = run.replications;
  agg_.layout = makeMetricLayout(k);
  agg_.series = SeriesAccumulator{k, run};
  acc_.assign(agg_.layout.count, Welford{});
  agg_.ranking.assign(std::size_t{run.replications} * (k.nStations + k.nBelts), nan);
  agg_.finishedPerReplication.assign(run.replications, std::nullopt);
  for (u32 j{}; j < run.bucketCount; ++j)
    agg_.bucketTicks.push_back(run.bucketEnd(j) - (j == 0 ? 0u : run.bucketEnd(j - 1)));
}

void AggregateBuilder::fold(const Folded& f) {
  if (f.deadlock) {
    ++agg_.deadlocked;
    agg_.deadlocks.emplace_back(f.replication, *f.deadlock);
    return;
  }
  ++agg_.nUsed;
  if (!f.integrityOk && agg_.integrityOk) {
    agg_.integrityOk = false;
    agg_.firstBadReplication = f.replication;
  }
  for (u32 i{}; i < agg_.layout.count; ++i)
    acc_[i].add(f.metrics[i]);
  agg_.finishedPerReplication[f.replication] = f.finished;
  if (agg_.nUsed == 1) {
    agg_.finishedMin = agg_.finishedMax = f.finished;
  } else {
    agg_.finishedMin = std::min(agg_.finishedMin, f.finished);
    agg_.finishedMax = std::max(agg_.finishedMax, f.finished);
  }
  const Compiled& k{*compiled_};
  const std::size_t K{std::size_t{k.nStations} + k.nBelts};
  double* row{&agg_.ranking[f.replication * K]};
  for (std::uint16_t e{}; e < k.nStations; ++e)
    row[e] = f.metrics[agg_.layout.at(e, StationMetric::ActivePeriodTicks)];
  for (std::uint16_t b{}; b < k.nBelts; ++b)
    row[k.nStations + b] = f.metrics[agg_.layout.at(b, BeltMetric::ActivePeriodTicks)];
}

Aggregate AggregateBuilder::finish() && {
  const std::uint8_t ci{agg_.run.confidenceIndex};
  agg_.metrics.resize(acc_.size());
  for (std::size_t i{}; i < acc_.size(); ++i) {
    const Welford& w{acc_[i]};
    MetricStat& m{agg_.metrics[i]};
    m.count = w.count;
    if (w.count == 0)
      continue;
    m.mean = w.mean;
    if (w.count >= 2) {
      m.sd = w.sd();
      m.half = tValue(w.count - 1, ci) * m.sd / std::sqrt(static_cast<double>(w.count));
    }
  }
  if (agg_.nUsed >= 2) {
    const MetricStat& fin{agg_.metrics[MetricLayout::line(LineMetric::Finished)]};
    agg_.relHalfWidth = fin.mean > 0 ? fin.half / fin.mean : 0.0;
    if (agg_.relHalfWidth > relHalfWidthHint) {
      agg_.moreReplications = true;
      const double ratio{agg_.relHalfWidth / relHalfWidthHint};
      agg_.suggestedReplications =
          static_cast<u32>(std::ceil(agg_.nUsed * ratio * ratio));
    }
  }
  // MSER on the replication-mean throughput per bucket.
  if (agg_.nUsed > 0) {
    std::vector<double> y;
    const u32 buckets{agg_.run.bucketCount};
    for (u32 j{}; j < buckets; ++j) {
      if (j + 1 == buckets && buckets > 1 && agg_.bucketTicks[j] < agg_.run.bucketWidth)
        break;
      y.push_back(agg_.series.mean(0, j) / agg_.bucketTicks[j]);
    }
    const std::uint16_t d{mserTruncation(y)};
    agg_.suggestedWarmupTicks = d == 0 ? 0 : agg_.run.bucketEnd(d - 1u);
    agg_.warmupTooShort = agg_.suggestedWarmupTicks > agg_.run.warmupTicks;
    agg_.horizonTooShort = y.size() >= 2 && d == y.size() / 2;
  }
  return std::move(agg_);
}

} // namespace LS
