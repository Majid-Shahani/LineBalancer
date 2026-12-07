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
