/// @file simulatorTests.cpp
/// @brief L1 tests of the exported functions of `LineSimulator` (Specs §13.2).
#include <gmock/gmock.h>

import LineSimulator;
import std;

TEST(codeName, CoversEveryIssueCodeUniquely) {
  std::set<std::string_view> names;
  for (const auto c : LS::allIssueCodes()) {
    const auto n{LS::codeName(c)};
    EXPECT_FALSE(n.empty());
    EXPECT_TRUE(names.insert(n).second) << n;
  }
  EXPECT_EQ(names.size(), LS::issueCodeCount);
  EXPECT_EQ(LS::codeName(LS::IssueCode::WarmupTooLong), "warmup_too_long");
}

TEST(codeName, CoversEveryWarningCode) {
  EXPECT_EQ(LS::allWarningCodes().size(), LS::warningCodeCount);
  EXPECT_EQ(LS::codeName(LS::WarningCode::MeanShift), "mean_shift");
  EXPECT_EQ(LS::codeName(LS::WarningCode::HighCvNormal), "high_cv_normal");
}

TEST(Diagnostics, TruncatesAtMaxIssues) {
  LS::Diagnostics d;
  for (std::size_t i{}; i < LS::maxIssues + 3; ++i)
    d.add(LS::IssueCode::TooMany, "/x", "m");
  EXPECT_EQ(d.issues.size(), LS::maxIssues);
  EXPECT_TRUE(d.truncated);
}

// ---------------------------------------------------------------------------
// :rng (Specs §8)
// ---------------------------------------------------------------------------

TEST(normalQuantile, MatchesTables) {
  EXPECT_NEAR(LS::normalQuantile(0.5), 0.0, 1e-15);
  EXPECT_NEAR(LS::normalQuantile(0.975), 1.959963984540054, 1e-12);
  EXPECT_NEAR(LS::normalQuantile(0.999), 3.090232306167813, 1e-12);
  EXPECT_NEAR(LS::normalQuantile(1e-10), -6.361340902404056, 1e-10);
}

TEST(normalCdf, InvertsQuantile) {
  for (const double p : {1e-8, 0.01, 0.3, 0.5, 0.77, 0.999999})
    EXPECT_NEAR(LS::normalCdf(LS::normalQuantile(p)), p, 1e-12 + p * 1e-10);
}

TEST(uniform, IsStrictlyInsideUnitIntervalAndDeterministic) {
  for (std::uint64_t k{}; k < 10000; ++k) {
    const double u{LS::uniform(42, 7, k)};
    EXPECT_GT(u, 0.0);
    EXPECT_LT(u, 1.0);
    EXPECT_EQ(u, LS::uniform(42, 7, k));
  }
  EXPECT_NE(LS::uniform(42, 7, 0), LS::uniform(43, 7, 0));
  EXPECT_NE(LS::uniform(42, 7, 0), LS::uniform(42, 8, 0));
}

TEST(replicationSeed, DependsOnlyOnMasterAndIndex) {
  EXPECT_EQ(LS::replicationSeed(42, 3), LS::replicationSeed(42, 3));
  EXPECT_NE(LS::replicationSeed(42, 3), LS::replicationSeed(42, 4));
  EXPECT_EQ(LS::replicationSeed(42, 0),
            LS::mix(LS::mix(42) + LS::rngGamma));
}

TEST(makeDuration, ZeroSdIsConstant) {
  const auto d{LS::makeDuration(LS::Dist::Normal, 300, 0)};
  EXPECT_EQ(d.kind, LS::DurKind::Constant);
  EXPECT_EQ(LS::sampleDuration(d, 0.123), 300u);
  EXPECT_EQ(LS::effectiveMean(d), 300.0);
}

TEST(sampleDuration, ClampsToValidRangeAtExtremeUniforms) {
  for (const auto dist : {LS::Dist::Normal, LS::Dist::Lognormal, LS::Dist::Exponential}) {
    const auto d{LS::makeDuration(dist, 1, LS::maxDuration)};
    for (const double u : {0x1.0p-60, 1e-12, 0.5, 1.0 - 1e-12, 1.0 - 0x1.0p-53}) {
      const auto x{LS::sampleDuration(d, u)};
      EXPECT_GE(x, 1u);
      EXPECT_LE(x, LS::maxDuration);
    }
  }
}

TEST(sampleDuration, MeanMatchesEffectiveMean) {
  struct Case { LS::Dist dist; std::uint32_t mean, sd; };
  for (const auto c : {Case{LS::Dist::Normal, 1000, 100}, Case{LS::Dist::Normal, 100, 100},
                       Case{LS::Dist::Lognormal, 1000, 500}, Case{LS::Dist::Exponential, 1000, 0}}) {
    const auto d{LS::makeDuration(c.dist, c.mean, c.sd)};
    constexpr int n{200000};
    double sum{};
    for (int k{}; k < n; ++k)
      sum += LS::sampleDuration(d, LS::uniform(1, 99, static_cast<std::uint64_t>(k)));
    const double eff{LS::effectiveMean(d)};
    // Rounding to ticks shifts the mean by well under one tick.
    EXPECT_NEAR(sum / n, eff, 0.01 * eff + 1.0) << static_cast<int>(c.dist);
  }
}

TEST(effectiveMean, ShowsTruncationShift) {
  // mean 100, sd 100: truncation at 0.5 moves the mean to about 129.
  const auto d{LS::makeDuration(LS::Dist::Normal, 100, 100)};
  EXPECT_NEAR(LS::effectiveMean(d), 129.0, 1.5);
}
