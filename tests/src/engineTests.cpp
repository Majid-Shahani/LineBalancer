/// @file engineTests.cpp
/// @brief L2 and L4 tests of the engine (Specs §5 to §7, §13.3, §13.6).
#include "testSupport.hpp"

import srv.parser;
import LineSimulator;
import nlohmann.json;
import std;

#include "models.hpp"
#include "reference/modelGen.hpp"

namespace {

LS::Compilation compileOk(const LS::Model& m) {
  auto r{LS::compile(m)};
  if (!r) {
    ADD_FAILURE() << LS::codeName(r.error().issues[0].code) << " at "
                  << r.error().issues[0].path << ": " << r.error().issues[0].message;
    return {};
  }
  return std::move(*r);
}

LS::Model sampleModel(std::uint32_t horizon) {
  auto r{Srv::parseRequest(lbtest::readFile(lbtest::dataPath("valid/sample_line.json")))};
  EXPECT_TRUE(r.has_value());
  r->run.horizon = horizon;
  r->run.warmup = horizon / 50;
  return *r;
}

struct Runner1 {
  alignas(64) std::array<std::byte, LS::stackStateMax> buffer{};
  LS::RunResult run(const LS::Compilation& c, std::uint16_t rep = 0, bool heap = false) {
    auto st{LS::createRunState(c.compiled, buffer, heap)};
    EXPECT_TRUE(st.has_value());
    auto r{LS::runReplication(c.compiled, c.run, *st, rep)};
    EXPECT_TRUE(r.has_value());
    return std::move(*r);
  }
};

void expectInvariants(const LS::Compilation& c, const LS::RunResult& r) {
  EXPECT_EQ(r.conservationResidual, 0);
  for (const auto x : r.littleResidual)
    EXPECT_EQ(x, 0);
  // A run that stops before the warm-up instant never takes the snapshot,
  // so its values cover the whole run.
  const std::uint32_t window{!r.deadlock ? c.run.windowTicks
                             : r.endTime > c.run.warmupTicks ? r.endTime - c.run.warmupTicks
                                                             : r.endTime};
  for (const auto& s : r.stations) {
    std::uint64_t sum{};
    for (const auto t : s.codeTicks)
      sum += t;
    EXPECT_EQ(sum, window);
    EXPECT_EQ(s.codeTicks[LS::codeReady], 0u);
  }
  for (const auto& b : r.belts) {
    EXPECT_LE(b.transitTicks, b.fullTicks);
    EXPECT_LE(b.limitTicks, b.transitTicks);
    EXPECT_LE(b.fullTicks, window);
  }
}

std::unique_ptr<Runner1> runner() { return std::make_unique<Runner1>(); }

} // namespace

TEST(runReplication, V1DeterministicChain) {
  struct Case { std::uint32_t a, b, c; };
  for (const auto cs : {Case{300, 500, 400}, Case{500, 300, 400}, Case{300, 400, 500},
                        Case{500, 500, 500}}) {
    const auto c{compileOk(lbtest::chain3(cs.a, cs.b, cs.c))};
    const auto r{runner()->run(c)};
    const std::uint32_t mx{std::max({cs.a, cs.b, cs.c})};
    EXPECT_FALSE(r.deadlock.has_value());
    EXPECT_NEAR(static_cast<double>(r.finished), static_cast<double>(c.run.windowTicks) / mx, 1.0);
    const std::array<std::uint32_t, 3> times{cs.a, cs.b, cs.c};
    for (std::uint16_t s{}; s < 3; ++s) {
      const auto e{c.names.engineOf[3][s]};
      const double util{static_cast<double>(r.stations[e].codeTicks[LS::codeWorking]) /
                        c.run.windowTicks};
      EXPECT_NEAR(util, static_cast<double>(times[s]) / mx, 0.001) << "station " << s;
    }
    expectInvariants(c, r);
  }
}

TEST(runReplication, SampleLineIsBoundByS3) {
  const auto c{compileOk(sampleModel(31536000))};
  const auto r{runner()->run(c)};
  EXPECT_FALSE(r.deadlock.has_value());
  const double expected{static_cast<double>(c.run.windowTicks) / 6000.0};
  EXPECT_NEAR(static_cast<double>(r.finished), expected, 0.01 * expected);
  const auto& s3{r.stations[0]};
  EXPECT_GT(static_cast<double>(s3.codeTicks[LS::codeWorking]) / c.run.windowTicks, 0.99);
  expectInvariants(c, r);
  EXPECT_EQ(r.seriesRows, c.run.bucketCount);
}

TEST(runReplication, V6TotalDeadlock) {
  const auto c{compileOk(lbtest::jam())};
  const auto r{runner()->run(c)};
  ASSERT_TRUE(r.deadlock.has_value());
  EXPECT_LT(r.deadlock->at, 100000u);
  EXPECT_TRUE(r.deadlock->cycle);
  auto has{[&](const std::vector<LS::WaitVertex>& v, std::string_view id) {
    return std::ranges::any_of(v, [&](const auto& w) {
      return w.node.kind == static_cast<std::uint8_t>(LS::NodeKind::Station) &&
             c.names.ids[3][w.node.index] == id;
    });
  }};
  EXPECT_TRUE(has(r.deadlock->path, "S"));
  EXPECT_TRUE(has(r.deadlock->path, "M"));
  expectInvariants(c, r);
}

TEST(runReplication, V7PartialDeadlock) {
  const auto c{compileOk(lbtest::jam(true))};
  const auto r{runner()->run(c)};
  ASSERT_TRUE(r.deadlock.has_value());
  // Detected at a sample time, because the healthy sub-line keeps timers.
  EXPECT_EQ(r.deadlock->at % c.run.bucketWidth, 0u);
  for (const auto& w : r.deadlock->stuck) {
    const auto& id{c.names.id(w.node)};
    EXPECT_NE(id, "H");
    EXPECT_NE(id, "R");
    EXPECT_NE(id, "out2");
  }
  expectInvariants(c, r);
}

TEST(runReplication, IsDeterministicAcrossRunsAndPlacement) {
  const auto c{compileOk(sampleModel(3153600))};
  auto r1{runner()};
  const auto a{r1->run(c, 2)};
  const auto b{r1->run(c, 2)};
  const auto heap{runner()->run(c, 2, true)};
  EXPECT_EQ(a, b);
  EXPECT_EQ(a, heap);
  const auto other{r1->run(c, 3)};
  EXPECT_NE(a.finished == other.finished && a.stations == other.stations, true);
}

TEST(runReplication, ReplicationDoesNotDependOnCount) {
  auto m{sampleModel(3153600)};
  const auto c1{compileOk(m)};
  m.run.replications = 7;
  const auto c2{compileOk(m)};
  EXPECT_EQ(runner()->run(c1, 1), runner()->run(c2, 1));
}

TEST(reset, EqualsFreshStateByteForByte) {
  const auto c{compileOk(sampleModel(3153600))};
  auto ra{runner()};
  auto rb{runner()};
  auto a{LS::createRunState(c.compiled, ra->buffer)};
  auto b{LS::createRunState(c.compiled, rb->buffer)};
  ASSERT_TRUE(a && b);
  ASSERT_TRUE(LS::runReplication(c.compiled, c.run, *a, 0).has_value());
  LS::reset(*a, c.compiled, c.run, 5);
  LS::reset(*b, c.compiled, c.run, 5);
  ASSERT_EQ(a->bytes().size(), b->bytes().size());
  EXPECT_TRUE(std::ranges::equal(a->bytes(), b->bytes()));
}

TEST(createRunState, PlacesSmallStatesOnTheStack) {
  const auto c{compileOk(sampleModel(3153600))};
  auto r{runner()};
  auto st{LS::createRunState(c.compiled, r->buffer)};
  ASSERT_TRUE(st);
  EXPECT_FALSE(st->onHeap());
  auto forced{LS::createRunState(c.compiled, r->buffer, true)};
  ASSERT_TRUE(forced);
  EXPECT_TRUE(forced->onHeap());
  auto none{LS::createRunState(c.compiled, {})};
  ASSERT_TRUE(none);
  EXPECT_TRUE(none->onHeap());
}

TEST(runReplication, HonoursCancel) {
  const auto c{compileOk(sampleModel(31536000))};
  auto r{runner()};
  auto st{LS::createRunState(c.compiled, r->buffer)};
  std::atomic<bool> cancel{true};
  std::atomic<std::uint32_t> progress{};
  const auto res{LS::runReplication(c.compiled, c.run, *st, 0, {&cancel, &progress})};
  ASSERT_FALSE(res.has_value());
  EXPECT_EQ(res.error(), LS::RunError::Cancelled);
  EXPECT_GT(progress.load(), 0u);
}

TEST(runReplication, AllPoliciesKeepInvariants) {
  for (int pol{}; pol < 4; ++pol) {
    auto m{sampleModel(3153600)};
    m.splitters[0].policy = static_cast<LS::OutputPolicy>(pol);
    m.stations[2].policy = static_cast<LS::InputPolicy>(pol);
    const auto c{compileOk(m)};
    const auto r{runner()->run(c)};
    EXPECT_FALSE(r.deadlock.has_value()) << pol;
    EXPECT_GT(r.finished, 0u);
    expectInvariants(c, r);
  }
}

TEST(runReplication, ArrayAndHeapTimersAreByteIdentical) {
  auto compare{[](const LS::Model& m, std::uint16_t rep = 0) {
    const auto c{compileOk(m)};
    alignas(64) std::array<std::byte, LS::stackStateMax> bA{}, bB{};
    auto stA{LS::createRunState(c.compiled, bA)};
    auto stB{LS::createRunState(c.compiled, bB)};
    ASSERT_TRUE(stA && stB);
    const auto a{LS::runReplication(c.compiled, c.run, *stA, rep, {}, LS::TimerVariant::Array)};
    const auto h{LS::runReplication(c.compiled, c.run, *stB, rep, {}, LS::TimerVariant::Heap)};
    ASSERT_TRUE(a && h);
    EXPECT_EQ(*a, *h);
  }};
  compare(sampleModel(3153600), 2);
  compare(lbtest::chain3(300, 500, 400, 200000), 0);
  compare(lbtest::jam(false, 200000), 0);
  compare(lbtest::jam(true, 200000), 0);
  // Larger than heapTimerThreshold (64 nodes) so Auto selects Heap as well.
  const auto big{lbgen::generateSizedLine(77, 80, 30000)};
  compare(big, 0);
}

TEST(runReplication, RenamingIdsPreservesAllNumbers) {
  const auto orig{sampleModel(3153600)};
  const auto renamed{lbgen::renameModelIds(orig, "renamed_")};
  const auto c1{compileOk(orig)};
  const auto c2{compileOk(renamed)};
  const auto r1{runner()->run(c1, 1)};
  const auto r2{runner()->run(c2, 1)};
  EXPECT_EQ(r1, r2);
}

TEST(runReplication, V2TwoStationsWithBuffer) {
  // Fast V2 check (§13.3): C in {1, 2, 4, 8}, N = C + 1, exact throughput = mu * (N+2)/(N+3).
  const double mu{1.0 / LS::effectiveMean(LS::makeDuration(LS::Dist::Exponential, 1000, 0))};
  for (const std::uint8_t cap : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{4}, std::uint8_t{8}}) {
    const auto c{std::make_shared<const LS::Compilation>(
        compileOk(lbtest::twoStationsExp(cap, 4000000, 20, 100 + cap)))};
    LS::Runner run;
    ASSERT_TRUE(run.start(c).has_value());
    run.wait();
    const auto rep{run.result()};
    ASSERT_TRUE(rep.has_value());
    const double N{static_cast<double>(cap) + 1.0};
    const double exact{mu * (N + 2.0) / (N + 3.0)};
    const auto& tp{(*rep)->line.throughput};
    const double tol{0.002 * exact};
    EXPECT_LE(std::abs(tp.mean - exact), tp.half + tol)
        << "cap=" << int{cap} << " mean=" << tp.mean << " half=" << tp.half << " exact=" << exact;
  }
}

TEST(runReplication_Slow, V2TwoStationsWithBufferFullHorizon) {
  const double mu{1.0 / LS::effectiveMean(LS::makeDuration(LS::Dist::Exponential, 1000, 0))};
  for (const std::uint8_t cap : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{4}, std::uint8_t{8}}) {
    const auto c{std::make_shared<const LS::Compilation>(
        compileOk(lbtest::twoStationsExp(cap, 200000000, 30, 500 + cap)))};
    LS::Runner run;
    ASSERT_TRUE(run.start(c).has_value());
    run.wait();
    const auto rep{run.result()};
    ASSERT_TRUE(rep.has_value());
    const double N{static_cast<double>(cap) + 1.0};
    const double exact{mu * (N + 2.0) / (N + 3.0)};
    const auto& tp{(*rep)->line.throughput};
    const double tol{0.002 * exact};
    EXPECT_LE(std::abs(tp.mean - exact), tp.half + tol)
        << "cap=" << int{cap} << " mean=" << tp.mean << " half=" << tp.half << " exact=" << exact;
  }
}
