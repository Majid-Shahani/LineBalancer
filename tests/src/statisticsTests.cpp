/// @file statisticsTests.cpp
/// @brief Tests of `LineSimulator:stats` (Specs §10, §13.7).
#include "testSupport.hpp"

import LineSimulator;
import std;

#include "models.hpp"

namespace {

struct Buf {
  alignas(64) std::array<std::byte, LS::stackStateMax> b{};
};

std::vector<LS::RunResult> runAll(const LS::Compilation& c) {
  auto buf{std::make_unique<Buf>()};
  auto st{LS::createRunState(c.compiled, buf->b)};
  std::vector<LS::RunResult> out;
  for (std::uint16_t r{}; r < c.run.replications; ++r)
    out.push_back(*LS::runReplication(c.compiled, c.run, *st, r));
  return out;
}

LS::Aggregate aggregate(const LS::Compilation& c, const std::vector<LS::RunResult>& rs) {
  LS::AggregateBuilder b{c.compiled, c.run};
  const auto layout{LS::makeMetricLayout(c.compiled)};
  for (const auto& r : rs) {
    b.fold(LS::reduce(c.compiled, layout, r));
    if (!r.deadlock)
      b.addSeries(r);
  }
  return std::move(b).finish();
}

} // namespace

TEST(tValue, MatchesGridAndInterpolates) {
  EXPECT_DOUBLE_EQ(LS::tValue(19, 1), 2.093);
  EXPECT_DOUBLE_EQ(LS::tValue(1, 2), 63.657);
  EXPECT_DOUBLE_EQ(LS::tValue(1000000000, 1), LS::tValue(1000000000, 1));
  EXPECT_NEAR(LS::tValue(1000000000, 1), 1.960, 1e-6);
  // Exact values: df 35 -> 2.0301, 50 -> 2.0086, 100 -> 1.9840, 500 -> 1.9647.
  EXPECT_NEAR(LS::tValue(35, 1), 2.0301, 0.001);
  EXPECT_NEAR(LS::tValue(50, 1), 2.0086, 0.001);
  EXPECT_NEAR(LS::tValue(100, 1), 1.9840, 0.001);
  EXPECT_NEAR(LS::tValue(500, 1), 1.9647, 0.001);
  EXPECT_NEAR(LS::tValue(35, 2), 2.7238, 0.001);
  EXPECT_NEAR(LS::tValue(500, 0), 1.6479, 0.001);
}

TEST(Welford, MatchesTwoPass) {
  std::vector<double> xs;
  for (int i{}; i < 1000; ++i)
    xs.push_back(1e6 + std::sin(i) * 37.0);
  LS::Welford w;
  for (const double x : xs)
    w.add(x);
  w.add(std::numeric_limits<double>::quiet_NaN());
  const double mean{std::accumulate(xs.begin(), xs.end(), 0.0) / xs.size()};
  double ss{};
  for (const double x : xs)
    ss += (x - mean) * (x - mean);
  EXPECT_EQ(w.count, 1000u);
  EXPECT_NEAR(w.mean, mean, 1e-6);
  EXPECT_NEAR(w.sd(), std::sqrt(ss / 999.0), 1e-9);
}

TEST(mserTruncation, FindsKnownTransient) {
  // Every stationary point deviates equally, so dropping one more point
  // never lowers MSER.
  std::vector<double> y(200, 10.0);
  for (int j{}; j < 200; ++j)
    y[j] += (j % 2 == 0) ? 0.01 : -0.01;
  EXPECT_EQ(LS::mserTruncation(y), 0);
  for (int j{}; j < 12; ++j)
    y[j] = 2.0;
  EXPECT_EQ(LS::mserTruncation(y), 12);
}

TEST(SeriesAccumulator, IsIndependentOfOrder) {
  auto m{lbtest::chain3(300, 500, 400, 200000)};
  m.stations[1].ops[0].sd = 80;
  m.run.replications = 6;
  const auto c{*LS::compile(m)};
  const auto rs{runAll(c)};
  LS::SeriesAccumulator a{c.compiled, c.run}, b{c.compiled, c.run};
  for (const auto& r : rs)
    a.add(r);
  for (auto it{rs.rbegin()}; it != rs.rend(); ++it)
    b.add(*it);
  EXPECT_EQ(a.sums(), b.sums());
  EXPECT_EQ(a.squares(), b.squares());
  EXPECT_EQ(a.count(), 6u);
  // sd from exact sums matches a direct computation on one cell.
  std::vector<double> col;
  const std::size_t w{rs[0].seriesWidth()};
  for (const auto& r : rs)
    col.push_back(static_cast<double>(r.series[10 * w + 1] - r.series[9 * w + 1]));
  LS::Welford ref;
  for (const double x : col)
    ref.add(x);
  EXPECT_NEAR(a.mean(0, 10), ref.mean, 1e-9);
  EXPECT_NEAR(a.sd(0, 10), ref.sd(), 1e-9);
}

TEST(AggregateBuilder, ProducesIntervalsAndHints) {
  auto m{lbtest::chain3(300, 500, 400, 400000)};
  m.stations[1].ops[0].sd = 100;
  m.run.replications = 8;
  const auto c{*LS::compile(m)};
  const auto agg{aggregate(c, runAll(c))};
  EXPECT_EQ(agg.nUsed, 8);
  EXPECT_EQ(agg.deadlocked, 0);
  const auto& fin{agg.metrics[LS::MetricLayout::line(LS::LineMetric::Finished)]};
  EXPECT_EQ(fin.count, 8u);
  EXPECT_GT(fin.half, 0.0);
  EXPECT_NEAR(fin.mean, c.run.windowTicks / 500.0, 0.02 * c.run.windowTicks / 500.0);
  EXPECT_LE(agg.finishedMin, agg.finishedMax);
  EXPECT_TRUE(agg.integrityOk);
  EXPECT_FALSE(agg.moreReplications);
  EXPECT_EQ(agg.ranking.size(), 8u * (3 + 4));
}

TEST(AggregateBuilder, ExcludesDeadlockedReplications) {
  const auto c{*LS::compile(lbtest::jam())};
  const auto agg{aggregate(c, runAll(c))};
  EXPECT_EQ(agg.nUsed, 0);
  EXPECT_EQ(agg.deadlocked, 3);
  EXPECT_EQ(agg.deadlocks.size(), 3u);
  EXPECT_TRUE(std::isnan(agg.metrics[0].mean));
  EXPECT_FALSE(agg.finishedPerReplication[0].has_value());
}
