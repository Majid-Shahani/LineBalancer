/// @file benchTests.cpp
/// @brief L7 performance benchmarks comparing Array vs Binary Heap timers
///        across the sample line, a 50-node line, and a 200-node line (Specs §6.8, §13.1).
///        Run with: `--gtest_also_run_disabled_tests --gtest_filter=*Bench*`.
#include "testSupport.hpp"

import srv.parser;
import LineSimulator;
import nlohmann.json;
import std;

#include "reference/modelGen.hpp"

namespace {

struct BenchOutcome {
  double ms{};
  std::uint64_t events{};
  double mevPerSec{};
  LS::RunResult result;
};

BenchOutcome benchVariant(const LS::Compilation& c, LS::TimerVariant variant) {
  auto st{LS::createRunState(c.compiled, {})};
  EXPECT_TRUE(st.has_value());
  const auto t0{std::chrono::steady_clock::now()};
  auto res{LS::runReplication(c.compiled, c.run, *st, 0, {}, variant)};
  const auto t1{std::chrono::steady_clock::now()};
  EXPECT_TRUE(res.has_value());
  const double ms{std::chrono::duration<double, std::milli>(t1 - t0).count()};
  const double mevPerSec{ms > 0.0 ? (static_cast<double>(res->events) / (ms * 1e3)) : 0.0};
  return {ms, res->events, mevPerSec, std::move(*res)};
}

void runAndCompare(std::string_view label, const LS::Model& m) {
  auto c{LS::compile(m)};
  ASSERT_TRUE(c.has_value()) << label << ": compile failed";

  const auto arr{benchVariant(*c, LS::TimerVariant::Array)};
  const auto heap{benchVariant(*c, LS::TimerVariant::Heap)};

  // Parity check: Array and Heap must be byte-identical on every output field.
  EXPECT_EQ(arr.result, heap.result) << label;

  const std::size_t timers{m.stations.size() + m.belts.size()};
  std::cout << "[BENCH] " << label << " (timers=" << timers << ", events=" << arr.events << ")\n"
            << "        Array: " << std::fixed << std::setprecision(2) << arr.ms << " ms ("
            << arr.mevPerSec << " M ev/s)\n"
            << "        Heap : " << heap.ms << " ms (" << heap.mevPerSec << " M ev/s)\n"
            << "        Ratio (Array/Heap): " << std::setprecision(3)
            << (heap.ms > 0.0 ? arr.ms / heap.ms : 0.0) << "x\n";
}

} // namespace

TEST(DISABLED_BenchTimers, ArrayVsHeapAcrossLineSizes) {
  // 1. Sample line (10 timers: 3 stations + 7 belts), scaled horizon for ~1s run.
  {
    auto parsed{Srv::parseRequest(lbtest::readFile(lbtest::dataPath("valid/sample_line.json")))};
    ASSERT_TRUE(parsed.has_value());
    parsed->run.horizon = 300000000u; // 3e8 ticks (~100k+ jobs)
    parsed->run.warmup = 6000000u;
    parsed->run.replications = 1;
    runAndCompare("SampleLine(10 timers)", *parsed);
  }

  // 2. 50-node line (~50 timers).
  {
    auto m{lbgen::generateSizedLine(42, 50, 2000000u)};
    runAndCompare("SizedLine50", m);
  }

  // 3. 100-node line (~100 timers, around crossover).
  {
    auto m{lbgen::generateSizedLine(42, 100, 1000000u)};
    runAndCompare("SizedLine100", m);
  }

  // 4. 200-node line (~200 timers).
  {
    auto m{lbgen::generateSizedLine(42, 200, 1000000u)};
    runAndCompare("SizedLine200", m);
  }
}
