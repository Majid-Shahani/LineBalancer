/// @file differentialTests.cpp
/// @brief L3 Differential tests: engine (Array and Heap) versus the independent
///        reference simulator on hand-built and generated models (Specs §13.4, §13.5).
#include "testSupport.hpp"

import srv.parser;
import LineSimulator;
import nlohmann.json;
import std;

#include "models.hpp"
#include "reference/modelGen.hpp"
#include "reference/referenceSim.hpp"

namespace {

std::uint64_t baseSeed() {
  if (const char* env{std::getenv("LB_TEST_SEED")}; env && *env) {
    try {
      return std::stoull(env);
    } catch (...) {
    }
  }
  return 20261207ull;
}

void assertExactMatch(const LS::Model& m, std::uint16_t rep, std::uint64_t modelSeed,
                      bool checkBruteForce = false) {
  const auto compiled{LS::compile(m)};
  ASSERT_TRUE(compiled.has_value())
      << "seed=" << modelSeed << " failed compile: "
      << LS::codeName(compiled.error().issues[0].code) << " at "
      << compiled.error().issues[0].path << ": "
      << compiled.error().issues[0].message;

  const auto& c{*compiled};
  alignas(64) std::array<std::byte, LS::stackStateMax> buf{};
  auto stA{LS::createRunState(c.compiled, buf)};
  auto stB{LS::createRunState(c.compiled, buf)};
  ASSERT_TRUE(stA && stB) << "seed=" << modelSeed;

  const auto rArr{LS::runReplication(c.compiled, c.run, *stA, rep, {}, LS::TimerVariant::Array)};
  const auto rHeap{LS::runReplication(c.compiled, c.run, *stB, rep, {}, LS::TimerVariant::Heap)};
  ASSERT_TRUE(rArr && rHeap) << "seed=" << modelSeed;

  // L4 #3: Timer Variant A (Array) vs Variant B (Heap) must be identical.
  EXPECT_EQ(*rArr, *rHeap) << "Array vs Heap mismatch, seed=" << modelSeed << " rep=" << rep;

  // Independent reference simulator (§13.4).
  const auto ref{lbref::runReference(m, rep, checkBruteForce)};

  // Single-pass completeness (§13.4) and V5 operation validity (§13.3).
  EXPECT_TRUE(ref.singlePassOk) << "2nd drain sweep changed state! seed=" << modelSeed;
  EXPECT_TRUE(ref.opValidityOk) << "V5 operation validity failed! seed=" << modelSeed;

  // Conservation & Little's identity (V3, V4).
  EXPECT_EQ(rArr->conservationResidual, 0) << "seed=" << modelSeed;
  for (const auto x : rArr->littleResidual)
    EXPECT_EQ(x, 0) << "seed=" << modelSeed;

  // Exact engine-vs-reference comparison (§13.4).
  EXPECT_EQ(rArr->deadlock.has_value(), ref.deadlocked) << "seed=" << modelSeed;
  if (rArr->deadlock && ref.deadlocked) {
    EXPECT_EQ(rArr->deadlock->at, ref.deadlockAt) << "seed=" << modelSeed;
    std::vector<LS::Ref> engStuck;
    for (const auto& v : rArr->deadlock->stuck)
      engStuck.push_back(v.node);
    EXPECT_EQ(engStuck, ref.stuck) << "seed=" << modelSeed;
    if (checkBruteForce && !ref.bruteForceStuck.empty())
      EXPECT_EQ(engStuck, ref.bruteForceStuck) << "brute-force deadlock mismatch, seed=" << modelSeed;
  }

  EXPECT_EQ(rArr->endTime, ref.endTime) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->finished, ref.finished) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->wipInt, ref.wipInt) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->leadSum, ref.leadSum) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->leadMax, ref.leadMax) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->srcCreated, ref.srcCreated) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->sinkCompleted, ref.sinkCompleted) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->stations, ref.stations) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->belts, ref.belts) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->routed, ref.routed) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->seriesRows, ref.seriesRows) << "seed=" << modelSeed;
  EXPECT_EQ(rArr->series, ref.series) << "seed=" << modelSeed;
}

} // namespace

TEST(Differential, SamplerMatchesReferenceOnOneMillionDraws) {
  struct Case {
    LS::Dist dist;
    std::uint32_t mean, sd;
  };
  constexpr std::array<Case, 5> cases{{
      {LS::Dist::Normal, 3000, 300},
      {LS::Dist::Normal, 100, 100},
      {LS::Dist::Lognormal, 1500, 600},
      {LS::Dist::Exponential, 1000, 0},
      {LS::Dist::Normal, 500, 0},
  }};
  constexpr std::uint64_t perCase{200000}; // 1,000,000 total draws (fast suite)
  const std::uint64_t seed{LS::replicationSeed(42, 0)};
  for (std::size_t ci{}; ci < cases.size(); ++ci) {
    const auto c{cases[ci]};
    const auto params{LS::makeDuration(c.dist, c.mean, c.sd)};
    const std::uint64_t key{LS::streamKey(1, ci, 0)};
    ASSERT_EQ(key, lbref::refStreamKey(1, ci, 0));
    for (std::uint64_t k{}; k < perCase; ++k) {
      const double uEng{LS::uniform(seed, key, k)};
      const double uRef{lbref::refUniform(seed, key, k)};
      ASSERT_EQ(uEng, uRef);
      ASSERT_EQ(LS::sampleDuration(params, uEng),
                lbref::refSampleDuration(c.dist, c.mean, c.sd, uRef))
          << "case=" << ci << " k=" << k;
    }
  }
}

TEST(Differential, MatchesReferenceOnSampleLineAndDeadlocks) {
  // Sample line (shortened horizon for fast run).
  auto sample{Srv::parseRequest(lbtest::readFile(lbtest::dataPath("valid/sample_line.json")))};
  ASSERT_TRUE(sample.has_value());
  sample->run.horizon = 300000;
  sample->run.warmup = 6000;
  assertExactMatch(*sample, 0, 0);
  assertExactMatch(*sample, 3, 0);

  // V6 total deadlock & V7 partial deadlock with brute-force check (§13.4).
  assertExactMatch(lbtest::jam(false, 200000), 0, 1, true);
  assertExactMatch(lbtest::jam(true, 200000), 0, 2, true);
}

TEST(Differential, GeneratedModelsMatchReferenceAndJsonRoundTrip) {
  const std::uint64_t root{baseSeed()};
  constexpr int nModels{60};
  for (int i{}; i < nModels; ++i) {
    const std::uint64_t seed{root + static_cast<std::uint64_t>(i) * 7919ull};
    const bool allowExp{(i % 5) == 4};
    lbgen::GenOptions opt{.minStages = 1,
                          .maxStages = 4,
                          .horizon = 25000,
                          .replications = 2,
                          .allowExponential = allowExp,
                          .shuffleArrays = true};
    const LS::Model m{lbgen::generateModel(seed, opt)};

    // JSON v2 round-trip for non-Exponential models (§13.5).
    if (!allowExp) {
      const auto parsed{Srv::parseRequest(lbgen::modelToJson(m).dump())};
      ASSERT_TRUE(parsed.has_value())
          << "JSON round-trip failed on seed=" << seed << ": "
          << LS::codeName(parsed.error().diagnostics.issues[0].code) << " at "
          << parsed.error().diagnostics.issues[0].path;
      assertExactMatch(*parsed, 0, seed);
    } else {
      assertExactMatch(m, 0, seed);
    }
  }
}

TEST(Differential_Slow, CorpusThreeHundredModelsTimesThreeSeeds) {
  const std::uint64_t root{baseSeed() + 99991ull};
  constexpr int nModels{300};
  for (int i{}; i < nModels; ++i) {
    const std::uint64_t seed{root + static_cast<std::uint64_t>(i) * 104729ull};
    lbgen::GenOptions opt{.minStages = 1,
                          .maxStages = 5,
                          .horizon = 20000,
                          .replications = 3,
                          .allowExponential = (i % 6 == 0),
                          .shuffleArrays = true};
    const LS::Model m{lbgen::generateModel(seed, opt)};
    for (std::uint16_t rep{}; rep < 3; ++rep)
      assertExactMatch(m, rep, seed);
  }
}
