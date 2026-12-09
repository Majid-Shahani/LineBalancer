/// @file models.hpp
/// @brief Hand-built `LS::Model`s for the engine and statistics tests
///        (Specs §13.3). Include after `import LineSimulator;`.
#pragma once

namespace lbtest {

inline LS::Requirement req(std::string item, std::vector<std::string> tags = {}) {
  return {std::move(item), std::move(tags)};
}

inline LS::Belt belt(std::string id, std::string from, std::string to,
                     std::uint32_t travel = 1, std::uint8_t cap = 8) {
  return {std::move(id), std::move(from), std::move(to), travel, cap};
}

inline LS::RunSettings run(std::uint32_t horizon, std::uint16_t reps = 1,
                           std::uint64_t seed = 7) {
  return {.seed = seed, .replications = reps, .horizon = horizon,
          .warmup = horizon / 50, .confidence = 95};
}

/// V1: source, three stations in series with constant durations, sink.
inline LS::Model chain3(std::uint32_t a, std::uint32_t b, std::uint32_t c,
                        std::uint32_t horizon = 1000000) {
  LS::Model m;
  m.items = {{"part", {"t1", "t2", "t3"}}};
  m.tags = {{"op1", req("part"), {"t1"}}, {"op2", req("part"), {"t2"}},
            {"op3", req("part"), {"t3"}}};
  m.sources = {{"src", "part", "b0"}};
  m.stations = {{"s1", {"b0"}, "b1", LS::InputPolicy::FirstBlocked, {{"op1", a, 0}}},
                {"s2", {"b1"}, "b2", LS::InputPolicy::FirstBlocked, {{"op2", b, 0}}},
                {"s3", {"b2"}, "b3", LS::InputPolicy::FirstBlocked, {{"op3", c, 0}}}};
  m.sinks = {{"out", {"b3"}, req("part")}};
  m.belts = {belt("b0", "src", "s1"), belt("b1", "s1", "s2"), belt("b2", "s2", "s3"),
             belt("b3", "s3", "out")};
  m.run = run(horizon);
  return m;
}

/// The mixed-belt jam of V6 (Specs §13.3). With `healthy`, a disconnected
/// healthy chain is added (V7).
inline LS::Model jam(bool healthy = false, std::uint32_t horizon = 1000000) {
  LS::Model m;
  m.items = {{"part", {"drilled", "bolted", "joined"}}, {"product", {}}};
  m.transforms = {{"finish", req("part", {"drilled", "joined"}), "product", {}}};
  m.tags = {{"drill", req("part"), {"drilled"}}, {"mark", req("part"), {"bolted"}}};
  m.attaches = {{"join", req("part", {"drilled"}), {req("part", {"bolted"})}, {"joined"}}};
  m.sources = {{"P", "part", "bP"}, {"Q", "part", "bQ"}};
  m.stations = {
      {"D", {"bP"}, "bD", LS::InputPolicy::FirstBlocked, {{"drill", 10000, 0}}},
      {"M", {"bD", "bQ"}, "bM", LS::InputPolicy::FirstBlocked, {{"mark", 100, 0}}},
      {"S", {"bM"}, "bS", LS::InputPolicy::FirstBlocked, {{"join", 200, 0}, {"finish", 200, 0}}}};
  m.sinks = {{"out", {"bS"}, req("product")}};
  m.belts = {belt("bP", "P", "D"), belt("bQ", "Q", "M"), belt("bD", "D", "M"),
             belt("bM", "M", "S", 1, 2), belt("bS", "S", "out")};
  if (healthy) {
    m.items.push_back({"raw", {}});
    m.transforms.push_back({"make", req("raw"), "product", {}});
    m.sources.push_back({"R", "raw", "bR"});
    m.stations.push_back({"H", {"bR"}, "bH", LS::InputPolicy::FirstBlocked, {{"make", 300, 0}}});
    m.sinks.push_back({"out2", {"bH"}, req("product")});
    m.belts.push_back(belt("bR", "R", "H"));
    m.belts.push_back(belt("bH", "H", "out2"));
  }
  m.run = run(horizon, 3);
  return m;
}

/// V2: source, M1, buffer belt of capacity C, M2, sink; both Exponential mean 1000
/// (Specs §13.3). Effective buffer N = C + 1 (§7.7), exact throughput = mu * (N+2)/(N+3).
inline LS::Model twoStationsExp(std::uint8_t cap, std::uint32_t horizon = 2000000,
                                std::uint16_t reps = 20, std::uint64_t seed = 101) {
  LS::Model m;
  m.items = {{"part", {"a", "b"}}};
  m.tags = {{"op1", req("part"), {"a"}}, {"op2", req("part", {"a"}), {"b"}}};
  m.sources = {{"src", "part", "b0"}};
  m.stations = {
      {"m1", {"b0"}, "b1", LS::InputPolicy::FirstBlocked, {{"op1", 1000, 0, LS::Dist::Exponential}}},
      {"m2", {"b1"}, "b2", LS::InputPolicy::FirstBlocked, {{"op2", 1000, 0, LS::Dist::Exponential}}},
  };
  m.sinks = {{"out", {"b2"}, req("part", {"a", "b"})}};
  m.belts = {belt("b0", "src", "m1", 1, 8), belt("b1", "m1", "m2", 1, cap),
             belt("b2", "m2", "out", 1, 8)};
  m.run = run(horizon, reps, seed);
  return m;
}

} // namespace lbtest
