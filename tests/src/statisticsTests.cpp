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

TEST(mserTruncation, IsNumericallyStableOnLargeOffset) {
  // Large baseline 1e9 with tiny oscillation +-0.01 would cancel catastrophically
  // under unshifted E[X^2] - E[X]^2; reverse Welford handles it cleanly.
  std::vector<double> y(200, 1e9);
  for (int j{}; j < 200; ++j)
    y[j] += (j % 2 == 0) ? 0.01 : -0.01;
  EXPECT_EQ(LS::mserTruncation(y), 0);
  for (int j{}; j < 12; ++j)
    y[j] = 1e9 - 5.0;
  EXPECT_EQ(LS::mserTruncation(y), 12);
}

TEST(sampleDuration, TruncatedSdMatchesNumericalIntegration) {
  // Specs §13.7: compare empirical sd against numerical integration of the
  // truncated density for Normal, Lognormal, and Exponential (including extreme case).
  auto simpson{[](auto fn, double a, double b, int steps) {
    const double h{(b - a) / steps};
    double s{fn(a) + fn(b)};
    for (int i{1}; i < steps; ++i)
      s += (i % 2 == 0 ? 2.0 : 4.0) * fn(a + i * h);
    return s * h / 3.0;
  }};
  const double a{0.5};
  const double b{static_cast<double>(LS::maxDuration) + 0.5};

  struct Case {
    LS::Dist dist;
    std::uint32_t mean, sd;
    double upperInt;
    double relTol;
  };
  const std::array<Case, 4> cases{{
      {LS::Dist::Normal, 1000, 200, 3000.0, 0.02},
      {LS::Dist::Normal, 100, 100, 1000.0, 0.02},
      {LS::Dist::Lognormal, 1000, 500, 15000.0, 0.03},
      {LS::Dist::Exponential, 1000, 0, 20000.0, 0.02},
  }};
  for (const auto& cs : cases) {
    const auto d{LS::makeDuration(cs.dist, cs.mean, cs.sd)};
    const double norm{d.cdfHi - d.cdfLo};
    auto pdf{[&](double x) -> double {
      if (cs.dist == LS::Dist::Normal) {
        const double z{(x - d.p1) / d.p2};
        return std::exp(-0.5 * z * z) / (d.p2 * std::sqrt(2.0 * std::numbers::pi) * norm);
      }
      if (cs.dist == LS::Dist::Lognormal) {
        const double z{(std::log(x) - d.p1) / d.p2};
        return std::exp(-0.5 * z * z) / (x * d.p2 * std::sqrt(2.0 * std::numbers::pi) * norm);
      }
      return std::exp(-x / d.p1) / (d.p1 * norm);
    }};
    const double hi{std::min(b, cs.upperInt)};
    const double eff{LS::effectiveMean(d)};
    const double exactVar{simpson([&](double x) { return (x - eff) * (x - eff) * pdf(x); }, a, hi, 4000)};
    const double exactSd{std::sqrt(exactVar)};

    LS::Welford w;
    constexpr int n{200000};
    for (int k{}; k < n; ++k)
      w.add(LS::sampleDuration(d, LS::uniform(13, 77, static_cast<std::uint64_t>(k))));
    EXPECT_NEAR(w.mean, eff, cs.relTol * eff + 1.0);
    EXPECT_NEAR(w.sd(), exactSd, cs.relTol * exactSd + 1.0);
  }
}

TEST(uniform, PassesChiSquareAndSerialCorrelation) {
  // Specs §13.7: uniformity (chi-square) and near-zero serial correlation across k and stream keys.
  constexpr int bins{20};
  constexpr int n{200000};
  std::array<int, bins> counts{};
  const std::uint64_t seed{LS::replicationSeed(2026, 0)};
  const std::uint64_t key{LS::streamKey(1, 0, 0)};
  double prev{}, sumX{}, sumY{}, sumXY{}, sumX2{}, sumY2{};
  for (int k{}; k < n; ++k) {
    const double u{LS::uniform(seed, key, static_cast<std::uint64_t>(k))};
    ++counts[static_cast<std::size_t>(std::min(bins - 1, static_cast<int>(u * bins)))];
    if (k > 0) {
      sumX += prev; sumY += u; sumXY += prev * u; sumX2 += prev * prev; sumY2 += u * u;
    }
    prev = u;
  }
  const double expected{static_cast<double>(n) / bins};
  double chi2{};
  for (int c : counts)
    chi2 += (c - expected) * (c - expected) / expected;
  // df = 19, 99.9% critical value is 43.82.
  EXPECT_LT(chi2, 43.82);

  const double m{static_cast<double>(n - 1)};
  const double corr{(m * sumXY - sumX * sumY) /
                    std::sqrt((m * sumX2 - sumX * sumX) * (m * sumY2 - sumY * sumY))};
  EXPECT_LT(std::abs(corr), 0.015);

  // Cross-stream correlation between two adjacent stream keys.
  const std::uint64_t key2{LS::streamKey(1, 1, 0)};
  double sx{}, sy{}, sxy{}, sx2{}, sy2{};
  for (int k{}; k < 50000; ++k) {
    const double u1{LS::uniform(seed, key, static_cast<std::uint64_t>(k))};
    const double u2{LS::uniform(seed, key2, static_cast<std::uint64_t>(k))};
    sx += u1; sy += u2; sxy += u1 * u2; sx2 += u1 * u1; sy2 += u2 * u2;
  }
  const double c2{(50000.0 * sxy - sx * sy) /
                  std::sqrt((50000.0 * sx2 - sx * sx) * (50000.0 * sy2 - sy * sy))};
  EXPECT_LT(std::abs(c2), 0.02);
}

TEST(Statistics, CommonRandomNumbersReducesDifferenceVariance) {
  // Specs §13.7: comparing two lines differing in one belt capacity with the same seed (CRN)
  // produces smaller sample variance of (finishedA - finishedB) than independent seeds.
  auto mA{lbtest::twoStationsExp(1, 500000, 30, 777)};
  auto mB{lbtest::twoStationsExp(4, 500000, 30, 777)};
  auto mBindep{lbtest::twoStationsExp(4, 500000, 30, 99999)};
  const auto rA{runAll(*LS::compile(mA))};
  const auto rB{runAll(*LS::compile(mB))};
  const auto rBi{runAll(*LS::compile(mBindep))};
  LS::Welford diffCrn, diffIndep;
  for (std::size_t i{}; i < rA.size(); ++i) {
    diffCrn.add(static_cast<double>(rB[i].finished) - static_cast<double>(rA[i].finished));
    diffIndep.add(static_cast<double>(rBi[i].finished) - static_cast<double>(rA[i].finished));
  }
  EXPECT_LT(diffCrn.sd(), diffIndep.sd());
}

TEST(Statistics_Slow, V2IntervalCoverage) {
  // Specs §13.7: 200 experiments x 20 replications at 95% CI on V2 (C = 2);
  // coverage share must lie in [0.90, 0.99].
  const double mu{1.0 / LS::effectiveMean(LS::makeDuration(LS::Dist::Exponential, 1000, 0))};
  const double exact{mu * (3.0 + 2.0) / (3.0 + 3.0)}; // N = C + 1 = 3
  constexpr int experiments{200};
  int covered{};
  for (int e{}; e < experiments; ++e) {
    const auto c{std::make_shared<const LS::Compilation>(
        *LS::compile(lbtest::twoStationsExp(2, 2000000, 20, 10000ull + e)))};
    LS::Runner run;
    ASSERT_TRUE(run.start(c).has_value());
    run.wait();
    const auto rep{run.result()};
    ASSERT_TRUE(rep.has_value());
    const auto& tp{(*rep)->line.throughput};
    if (std::abs(tp.mean - exact) <= tp.half)
      ++covered;
  }
  const double rate{static_cast<double>(covered) / experiments};
  EXPECT_GE(rate, 0.90);
  EXPECT_LE(rate, 0.99);
}
