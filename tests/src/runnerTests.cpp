/// @file runnerTests.cpp
/// @brief Tests of diagnosis, report and runner (Specs §9, §11, §12, §13.9).
#include "testSupport.hpp"

import srv.parser;
import LineSimulator;
import nlohmann.json;
import std;

#include "models.hpp"

namespace {

std::shared_ptr<const LS::Compilation> compiled(const LS::Model& m) {
  auto r{LS::compile(m)};
  EXPECT_TRUE(r.has_value());
  return std::make_shared<const LS::Compilation>(std::move(*r));
}

LS::Model sampleModel(std::uint32_t horizon, std::uint16_t reps) {
  auto r{Srv::parseRequest(lbtest::readFile(lbtest::dataPath("valid/sample_line.json")))};
  EXPECT_TRUE(r.has_value());
  r->run.horizon = horizon;
  r->run.warmup = horizon / 50;
  r->run.replications = reps;
  return *r;
}

std::shared_ptr<const LS::Report> runJob(std::shared_ptr<const LS::Compilation> c,
                                         std::uint16_t workers = 0) {
  LS::Runner runner{{.maxWorkers = workers}};
  EXPECT_TRUE(runner.start(std::move(c)).has_value());
  runner.wait();
  const auto st{runner.status()};
  EXPECT_EQ(st.state, LS::JobState::Completed) << st.message;
  EXPECT_EQ(st.fraction, 1.0);
  auto r{runner.result()};
  EXPECT_TRUE(r.has_value());
  return r ? *r : nullptr;
}

const LS::FindingRow* find(const LS::Report& r, std::string_view code, std::string_view id) {
  for (const auto& f : r.diagnosis.findings)
    if (f.code == code && f.subject && f.subject->id == id)
      return &f;
  return nullptr;
}

} // namespace

TEST(diagnose, ChainIsBoundByTheSlowestStation) {
  auto m{lbtest::chain3(300, 500, 400, 400000)};
  m.run.replications = 6;
  const auto rep{runJob(compiled(m))};
  ASSERT_TRUE(rep);
  ASSERT_TRUE(rep->diagnosis.top.has_value());
  EXPECT_EQ(rep->diagnosis.top->id, "s2");
  ASSERT_EQ(rep->diagnosis.joint.size(), 1u);
  EXPECT_EQ(rep->ranking.front().component.id, "s2");
  EXPECT_TRUE(rep->ranking.front().joint);
  const auto* down{find(*rep, "downstream_blocked", "s1")};
  ASSERT_NE(down, nullptr);
  EXPECT_EQ(down->trace.back().id, "s2");
  const auto* up{find(*rep, "upstream_limiting", "s3")};
  ASSERT_NE(up, nullptr);
  EXPECT_EQ(up->trace.back().id, "s2");
  EXPECT_EQ(rep->diagnosis.dominant.size(), rep->run.bucketCount);
  EXPECT_LT(rep->diagnosis.shiftIndex, 0.2);
}

TEST(diagnose, SampleLineGolden) {
  // §13.9 on a shorter horizon: s3 is the sole bottleneck.
  const auto rep{runJob(compiled(sampleModel(31536000, 8)))};
  ASSERT_TRUE(rep);
  EXPECT_FALSE(rep->deadlock);
  EXPECT_TRUE(rep->integrityOk);
  ASSERT_TRUE(rep->diagnosis.top.has_value());
  EXPECT_EQ(rep->diagnosis.top->id, "s3");
  EXPECT_EQ(rep->diagnosis.joint.size(), 1u);
  EXPECT_NE(find(*rep, "station_capacity", "s3"), nullptr);
  for (const char* s : {"s1", "s2"}) {
    const auto* f{find(*rep, "downstream_blocked", s)};
    ASSERT_NE(f, nullptr) << s;
    EXPECT_EQ(f->trace.back().id, "s3");
    const auto& row{*std::ranges::find(rep->stations, s, &LS::StationRow::id)};
    EXPECT_GT(row.blocked.mean, 0.60) << s;
  }
  for (const char* b : {"b4", "b5"}) {
    const auto& brow{*std::ranges::find(rep->belts, b, &LS::BeltRow::id)};
    EXPECT_GT(brow.full.mean, 0.50) << b;
  }
  EXPECT_FALSE(rep->warmupTooShort);
  const auto& s3{*std::ranges::find(rep->stations, "s3", &LS::StationRow::id)};
  EXPECT_GT(s3.activePeriodTicks.mean, 0.95 * rep->run.windowTicks);
  EXPECT_NEAR(rep->line.finished.mean, rep->run.windowTicks / 6000.0,
              0.002 * rep->run.windowTicks / 6000.0);
  EXPECT_EQ(rep->series.matrices.size(), 6u);
}

TEST(diagnose, ShiftingBottleneckCarriesMetricObjectsAndExcludesInactive) {
  // Equal 3-station chain (500, 500, 500) -> all 3 stations are jointly the bottleneck;
  // belts have activeShare < thetaMin and must NOT enter joint.
  auto m{lbtest::chain3(500, 500, 500, 400000)};
  m.stations[0].ops[0].sd = 10;
  m.stations[1].ops[0].sd = 10;
  m.stations[2].ops[0].sd = 10;
  m.run.replications = 4;
  const auto rep{runJob(compiled(m))};
  ASSERT_TRUE(rep);
  ASSERT_GE(rep->diagnosis.joint.size(), 2u);
  for (const auto& j : rep->diagnosis.joint)
    EXPECT_EQ(j.kind, "station"); // inactive belts never leak into joint!

  const auto it{std::ranges::find(rep->diagnosis.findings, "shifting_bottleneck",
                                  &LS::FindingRow::code)};
  ASSERT_NE(it, rep->diagnosis.findings.end());
  ASSERT_EQ(it->evidence.size(), 1u);
  EXPECT_TRUE(it->evidence[0].isMetricList);
  EXPECT_EQ(it->evidence[0].metrics.size(), rep->diagnosis.joint.size());

  const auto doc{nlohmann::json::parse(Srv::reportToJson(*rep, Srv::Detail::Summary))};
  bool sawShifting{false};
  for (const auto& f : doc["diagnosis"]["findings"]) {
    if (f["code"] == "shifting_bottleneck") {
      sawShifting = true;
      ASSERT_TRUE(f["evidence"]["members"].is_array());
      ASSERT_EQ(f["evidence"]["members"].size(), rep->diagnosis.joint.size());
      EXPECT_TRUE(f["evidence"]["members"][0]["value"].contains("mean"));
      EXPECT_TRUE(f["evidence"]["members"][0]["value"].contains("sd"));
      EXPECT_TRUE(f["evidence"]["members"][0]["value"].contains("half"));
    }
  }
  EXPECT_TRUE(sawShifting);
}

TEST(diagnose, DetectsBeltLimitUnevenParallelAndMergeUnfair) {
  // 1. BeltLimit with capacity hint: fast station fed by slow capacity-1 belt.
  {
    LS::Model m;
    m.items = {{"p", {"a"}}};
    m.tags = {{"op", lbtest::req("p"), {"a"}}};
    m.sources = {{"src", "p", "b0"}};
    m.stations = {{"s1", {"b0"}, "b1", LS::InputPolicy::FirstBlocked, {{"op", 10, 0}}}};
    m.sinks = {{"out", {"b1"}, lbtest::req("p", {"a"})}};
    m.belts = {lbtest::belt("b0", "src", "s1", 100, 1), lbtest::belt("b1", "s1", "out", 1, 8)};
    m.run = lbtest::run(200000, 2);
    const auto rep{runJob(compiled(m))};
    ASSERT_TRUE(rep);
    const auto* f{find(*rep, "belt_limit", "b0")};
    ASSERT_NE(f, nullptr);
    ASSERT_TRUE(f->hintCapacity.has_value());
    EXPECT_EQ(*f->hintCapacity, 11u); // ceil(100 / 10) + 1 = 11
  }

  // 2. UnevenParallel + MergeUnfair: fillFirst splitter into 2 stations merged by priority.
  {
    LS::Model m;
    m.items = {{"p", {"a"}}};
    m.tags = {{"op", lbtest::req("p"), {"a"}}};
    m.sources = {{"src", "p", "b0"}};
    m.splitters = {{"sp", "b0", {"b1", "b2"}, LS::OutputPolicy::FillFirst}};
    m.stations = {
        {"s1", {"b1"}, "b3", LS::InputPolicy::FirstBlocked, {{"op", 20, 0}}},
        {"s2", {"b2"}, "b4", LS::InputPolicy::FirstBlocked, {{"op", 20, 0}}},
    };
    m.mergers = {{"mg", {"b3", "b4"}, "b5", LS::InputPolicy::Priority}};
    m.stations.push_back({"s3", {"b5"}, "b6", LS::InputPolicy::FirstBlocked, {{"op", 20, 0}}});
    m.sinks = {{"out", {"b6"}, lbtest::req("p", {"a"})}};
    m.belts = {
        lbtest::belt("b0", "src", "sp", 1, 4),  lbtest::belt("b1", "sp", "s1", 1, 4),
        lbtest::belt("b2", "sp", "s2", 1, 4),   lbtest::belt("b3", "s1", "mg", 1, 4),
        lbtest::belt("b4", "s2", "mg", 1, 4),   lbtest::belt("b5", "mg", "s3", 1, 4),
        lbtest::belt("b6", "s3", "out", 1, 4),
    };
    m.run = lbtest::run(200000, 2);
    const auto rep{runJob(compiled(m))};
    ASSERT_TRUE(rep);
    EXPECT_NE(find(*rep, "uneven_parallel", "sp"), nullptr);
    EXPECT_NE(find(*rep, "merge_unfair", "mg"), nullptr);
  }
}

TEST(Runner, ResultsDoNotDependOnWorkerCount) {
  const auto c{compiled(sampleModel(3153600, 9))};
  const auto one{runJob(c, 1)};
  const auto many{runJob(c, 4)};
  ASSERT_TRUE(one && many);
  EXPECT_EQ(Srv::reportToJson(*one, Srv::Detail::Full),
            Srv::reportToJson(*many, Srv::Detail::Full));
}

TEST(Runner, ReportsStateErrors) {
  LS::Runner runner;
  EXPECT_EQ(runner.status().state, LS::JobState::Idle);
  EXPECT_EQ(runner.cancel().error(), LS::CancelError::NoJob);
  EXPECT_EQ(runner.result().error(), LS::ResultError::NoJob);

  auto m{sampleModel(1500000000, 64)};
  ASSERT_TRUE(runner.start(compiled(m)).has_value());
  EXPECT_EQ(runner.start(compiled(m)).error(), LS::StartError::Busy);
  EXPECT_EQ(runner.result().error(), LS::ResultError::NotFinished);
  EXPECT_TRUE(runner.cancel().has_value());
  runner.wait();
  EXPECT_EQ(runner.status().state, LS::JobState::Cancelled);
  EXPECT_EQ(runner.result().error(), LS::ResultError::Cancelled);
  EXPECT_EQ(runner.cancel().error(), LS::CancelError::NotRunning);

  // A finished job is replaced by the next one.
  auto small{lbtest::chain3(300, 500, 400, 100000)};
  ASSERT_TRUE(runner.start(compiled(small)).has_value());
  runner.wait();
  EXPECT_EQ(runner.status().state, LS::JobState::Completed);
}

TEST(Runner, RejectsJobsOverTheMemoryBudget) {
  LS::Runner runner{{.maxJobBytes = 1024}};
  EXPECT_EQ(runner.start(compiled(lbtest::chain3(300, 500, 400))).error(),
            LS::StartError::ResourceExhausted);
  EXPECT_EQ(runner.status().state, LS::JobState::Idle);
}

TEST(Runner, DeadlockedJobCompletesWithAnError) {
  const auto rep{runJob(compiled(lbtest::jam()))};
  ASSERT_TRUE(rep);
  EXPECT_TRUE(rep->deadlock);
  EXPECT_FALSE(rep->stats);
  EXPECT_EQ(rep->deadlockReplications, (std::vector<std::uint16_t>{0, 1, 2}));
  ASSERT_EQ(rep->deadlockDetails.size(), 3u);
  EXPECT_FALSE(rep->deadlockDetails[0].stuck.empty());
  const auto json{Srv::reportToJson(*rep, Srv::Detail::Summary)};
  EXPECT_NE(json.find(R"("status":"deadlock")"), std::string::npos);
  EXPECT_NE(json.find(R"("line":null)"), std::string::npos);
}

TEST(Runner, FractionNeverDecreases) {
  LS::Runner runner{{.maxWorkers = 2}};
  ASSERT_TRUE(runner.start(compiled(sampleModel(31536000, 6))).has_value());
  double last{};
  for (int i{}; i < 2000; ++i) {
    const auto s{runner.status()};
    EXPECT_GE(s.fraction, last);
    last = s.fraction;
    if (s.state != LS::JobState::Running)
      break;
    if (s.state == LS::JobState::Running)
      EXPECT_LT(s.fraction, 1.0);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  runner.wait();
}
