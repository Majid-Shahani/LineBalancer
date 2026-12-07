/// @file compileTests.cpp
/// @brief L1 tests of `LS::compile` (Specs §4): the Appendix B facts and one
///        fault injector per compile issue code.
#include "testSupport.hpp"

import srv.parser;
import LineSimulator;
import nlohmann.json;
import std;

namespace {

using json = nlohmann::json;
using LS::IssueCode;

json sample() { return json::parse(lbtest::readFile(lbtest::dataPath("valid/sample_line.json"))); }

LS::Model toModel(const json& doc) {
  auto r{Srv::parseRequest(doc.dump())};
  EXPECT_TRUE(r.has_value()) << (r ? "" : r.error().diagnostics.issues[0].path);
  return r ? *r : LS::Model{};
}

void expectCompileIssue(const json& doc, IssueCode code, std::string_view path) {
  const auto r{LS::compile(toModel(doc))};
  ASSERT_FALSE(r.has_value()) << "expected " << LS::codeName(code);
  const auto& issues{r.error().issues};
  const bool found{std::ranges::any_of(issues, [&](const auto& i) {
    return i.code == code && i.path == path;
  })};
  EXPECT_TRUE(found) << "expected " << LS::codeName(code) << " at " << path
                     << ", first was " << LS::codeName(issues[0].code) << " at "
                     << issues[0].path << ": " << issues[0].message;
}

std::uint16_t engine(const LS::Compilation& c, std::uint8_t kind, std::string_view id) {
  const auto& ids{c.names.ids[kind]};
  return static_cast<std::uint16_t>(std::ranges::find(ids, id) - ids.begin());
}

} // namespace

TEST(compile, SampleLineMatchesAppendixB) {
  const auto r{LS::compile(toModel(sample()))};
  ASSERT_TRUE(r.has_value());
  const auto& c{*r};
  const auto& k{c.compiled};
  // Engine indices.
  EXPECT_EQ(c.names.ids[3], (std::vector<std::string>{"s3", "s1", "s2"}));
  EXPECT_EQ(c.names.ids[5],
            (std::vector<std::string>{"b7", "b4", "b5", "b6", "b2", "b3", "b1"}));
  EXPECT_EQ(c.names.ids[0], (std::vector<std::string>{"src", "bolts"}));
  // Drain order: out, s3, s1, s2, sp1, src, bolts.
  const std::vector<std::uint16_t> drain{
      (4 << 12) | 0, (3 << 12) | 0, (3 << 12) | 1, (3 << 12) | 2, (1 << 12) | 0,
      (0 << 12) | 0, (0 << 12) | 1};
  EXPECT_EQ(k.nodeOfPos, drain);
  EXPECT_EQ(k.levelOfPos, (std::vector<std::uint16_t>{4, 3, 2, 2, 1, 0, 0}));
  // States raw 0, bolt 1, part 2, product 3.
  ASSERT_EQ(k.nStates, 4);
  EXPECT_EQ(k.stateType, (std::vector<std::uint8_t>{1, 3, 2, 4}));
  EXPECT_EQ(k.finalState, (std::vector<std::uint8_t>{0, 0, 0, 1}));
  // s3: input range = belts 1..3, slot candidates 0b011 and 0b100.
  EXPECT_EQ(k.stFirstIn[0], 1);
  EXPECT_EQ(k.stInCount[0], 3);
  EXPECT_EQ(k.stSlotCount[0], 2);
  EXPECT_EQ(k.stSlotCand[0 * 8 + 0], 0b011);
  EXPECT_EQ(k.stSlotCand[0 * 8 + 1], 0b100);
  EXPECT_EQ(k.stAccept[0 * k.nStates + 2], 0b01); // part: slot 0
  EXPECT_EQ(k.stAccept[0 * k.nStates + 1], 0b10); // bolt: slot 1
  EXPECT_EQ(k.stOutState[0 * k.nStates + 2], 3);  // part -> product
  // sp1 sends raw to both outputs.
  EXPECT_EQ(k.spValidOut[0 * k.nStates + 0], 0b11);
  // Drain invariant: consumer before producer on every belt.
  for (std::uint16_t b{}; b < k.nBelts; ++b)
    EXPECT_LT(k.beltConsumerDrain[b], k.beltProducerDrain[b]);
  // The run state fits the stack buffer.
  EXPECT_LE(c.memory.runStateBytes, LS::stackStateMax);
  EXPECT_GT(c.memory.runStateBytes, 93184u);
  // Run config.
  EXPECT_EQ(c.run.windowTicks, 3090528000u);
  EXPECT_EQ(c.run.bucketCount, 256);
  EXPECT_EQ(c.run.confidenceIndex, 1);
  EXPECT_EQ(engine(c, 3, "s3"), 0);
  EXPECT_TRUE(c.warnings.empty());
}

TEST(compile, IsDeterministicOnRepeatedCalls) {
  const auto m{toModel(sample())};
  const auto a{LS::compile(m)};
  const auto b{LS::compile(m)};
  ASSERT_TRUE(a && b);
  EXPECT_EQ(a->compiled.stAccept, b->compiled.stAccept);
  EXPECT_EQ(a->compiled.nodeOfPos, b->compiled.nodeOfPos);
  EXPECT_EQ(a->memory.runStateBytes, b->memory.runStateBytes);
}

TEST(compile, RejectsLimitsOnHandBuiltModels) {
  auto m{toModel(sample())};
  m.belts[0].capacity = 65;
  const auto r{LS::compile(m)};
  ASSERT_FALSE(r);
  EXPECT_EQ(r.error().issues[0].code, IssueCode::OutOfRange);
  EXPECT_EQ(r.error().issues[0].path, "/nodes/belt/0/capacity");
}

TEST(compile, ReportsDuplicateId) {
  auto d{sample()};
  d["nodes"]["belt"][1]["id"] = "s1";
  expectCompileIssue(d, IssueCode::DuplicateId, "/nodes/belt/1/id");
  auto o{sample()};
  o["operations"]["tag"][0]["id"] = "cut";
  expectCompileIssue(o, IssueCode::DuplicateId, "/operations/tag/0/id");
}

TEST(compile, ReportsWiringErrors) {
  auto u{sample()};
  u["nodes"]["belt"][0]["from"] = "nowhere";
  expectCompileIssue(u, IssueCode::UnknownReference, "/nodes/belt/0/from");
  auto w{sample()};
  w["nodes"]["belt"][0]["to"] = "src";
  expectCompileIssue(w, IssueCode::WrongKindReference, "/nodes/belt/0/to");
  auto s{sample()};
  s["nodes"]["belt"][0]["to"] = "src";
  s["nodes"]["belt"][0]["from"] = "sp1";
  s["nodes"]["belt"][0]["to"] = "sp1";
  expectCompileIssue(s, IssueCode::BeltSelfLoop, "/nodes/belt/0");
  auto t{sample()};
  t["nodes"]["station"][1]["inputs"] = json::array({"b2"});
  expectCompileIssue(t, IssueCode::BeltClaimedTwice, "/nodes/station/1/inputs/0");
  auto p{sample()};
  p["nodes"]["belt"][3]["from"] = "s2";
  expectCompileIssue(p, IssueCode::BeltEndpointMismatch, "/nodes/belt/3/from");
  auto n{sample()};
  n["nodes"]["station"][0]["output"] = "b5";
  n["nodes"]["station"][1]["output"] = "b4";
  n["nodes"]["belt"][3]["from"] = "s2";
  n["nodes"]["belt"][4]["from"] = "s1";
  // swapping outputs on both sides is consistent again
  EXPECT_TRUE(LS::compile(toModel(n)).has_value());
  auto np{sample()};
  np["nodes"]["source"][1]["output"] = "b6x";
  np["nodes"]["belt"].push_back(json{{"id", "b6x"}, {"from", "bolts"}, {"to", "s3"},
                                     {"travelTime", 1}, {"capacity", 1}});
  expectCompileIssue(np, IssueCode::BeltNotListedByProducer, "/nodes/belt/5/from");
  expectCompileIssue(np, IssueCode::BeltNotListedByConsumer, "/nodes/belt/7/to");
}

TEST(compile, ReportsSimpleGraphCycle) {
  const json d{
      {"version", 2},
      {"items", {{{"id", "a"}}}},
      {"operations", {{"transform", json::array()}, {"tag", json::array()}, {"attach", json::array()}}},
      {"nodes",
       {{"source", {{{"id", "src"}, {"itemId", "a"}, {"output", "b0"}}}},
        {"splitter", {{{"id", "sp"}, {"input", "b2"}, {"outputs", {"b3", "b4"}}}}},
        {"merger", {{{"id", "mg"}, {"inputs", {"b0", "b3"}}, {"output", "b2"}}}},
        {"station", json::array()},
        {"sink", {{{"id", "out"}, {"inputs", {"b4"}}, {"needs", {{"itemId", "a"}}}}}},
        {"belt",
         {{{"id", "b0"}, {"from", "src"}, {"to", "mg"}, {"travelTime", 1}, {"capacity", 1}},
          {{"id", "b2"}, {"from", "mg"}, {"to", "sp"}, {"travelTime", 1}, {"capacity", 1}},
          {{"id", "b3"}, {"from", "sp"}, {"to", "mg"}, {"travelTime", 1}, {"capacity", 1}},
          {{"id", "b4"}, {"from", "sp"}, {"to", "out"}, {"travelTime", 1}, {"capacity", 1}}}}}},
      {"run", {{"seed", 1}, {"replications", 1}, {"horizon", 100}, {"warmup", 0}, {"confidence", 95}}}};
  expectCompileIssue(d, IssueCode::GraphCycle, "/nodes/splitter/0");
}

TEST(compile, ReportsItemTagAndOperationErrors) {
  auto i{sample()};
  i["nodes"]["source"][0]["itemId"] = "nothing";
  expectCompileIssue(i, IssueCode::UnknownItem, "/nodes/source/0/itemId");
  auto t{sample()};
  t["operations"]["tag"][0]["adds"] = json::array({"shiny"});
  expectCompileIssue(t, IssueCode::UnknownTag, "/operations/tag/0/adds/0");
  auto o{sample()};
  o["nodes"]["station"][0]["ops"][0]["opId"] = "weld";
  expectCompileIssue(o, IssueCode::UnknownOperation, "/nodes/station/0/ops/0/opId");
  auto s{sample()};
  s["operations"]["transform"][0]["output"] = "raw";
  expectCompileIssue(s, IssueCode::TransformSameType, "/operations/transform/0/output");
  auto k{sample()};
  k["nodes"]["source"].push_back(json{{"id", "src2"}, {"itemId", "part"}, {"output", "b9"}});
  k["nodes"]["sink"].push_back(json{{"id", "out2"}, {"inputs", {"b9"}}, {"needs", {{"itemId", "part"}}}});
  k["nodes"]["belt"].push_back(json{{"id", "b9"}, {"from", "src2"}, {"to", "out2"},
                                    {"travelTime", 1}, {"capacity", 1}});
  expectCompileIssue(k, IssueCode::SinkMismatch, "/nodes/sink/1/needs");
}

TEST(compile, ReportsRecipeErrors) {
  auto m{sample()};
  m["nodes"]["station"][2]["ops"][1]["opId"] = "cut";
  expectCompileIssue(m, IssueCode::RecipeTypeMismatch, "/nodes/station/2/ops/1");
  auto u{sample()};
  // paint transforms to product; drill needs a part afterwards.
  u["operations"]["tag"].push_back(json{{"id", "gloss"}, {"needs", {{"itemId", "product"}, {"tags", {"shiny"}}}}, {"adds", {"shiny"}}});
  u["items"][3]["tags"] = json::array({"shiny"});
  u["nodes"]["station"][2]["ops"].push_back(json{{"opId", "gloss"}, {"mean", 1}, {"sd", 0}});
  expectCompileIssue(u, IssueCode::RecipeUnsatisfiable, "/nodes/station/2/ops/3");
  auto s{sample()};
  json att{{"id", "many"}, {"needs", {{"itemId", "part"}}},
           {"consumes", json::array()}, {"adds", {"bolted"}}};
  for (int i{}; i < 7; ++i)
    att["consumes"].push_back(json{{"itemId", "bolt"}});
  s["operations"]["attach"].push_back(att);
  s["nodes"]["station"][2]["ops"].push_back(json{{"opId", "many"}, {"mean", 1}, {"sd", 0}});
  s["nodes"]["station"][2]["ops"][2]["opId"] = "drill";
  expectCompileIssue(s, IssueCode::TooManySlots, "/nodes/station/2/ops");
}

TEST(compile, ReportsRoutingErrors) {
  auto u{sample()};
  // bolts arrive at s1, which cannot use them.
  u["nodes"]["station"][0]["inputs"] = json::array({"b2", "b6"});
  u["nodes"]["station"][2]["inputs"] = json::array({"b4", "b5"});
  u["nodes"]["belt"][5]["to"] = "s1";
  expectCompileIssue(u, IssueCode::UnroutableState, "/nodes/belt/5");
  auto sl{sample()};
  // s3 loses its bolt input: slot 1 cannot be supplied.
  sl["nodes"]["station"][2]["inputs"] = json::array({"b4", "b5"});
  sl["nodes"]["sink"][0]["inputs"] = json::array({"b7", "b6"});
  sl["nodes"]["belt"][5]["to"] = "out";
  const auto r{LS::compile(toModel(sl))};
  ASSERT_FALSE(r);
  EXPECT_TRUE(std::ranges::any_of(r.error().issues, [](const auto& i) {
    return i.code == IssueCode::SlotUnsatisfiable && i.path == "/nodes/station/2/inputs";
  }));
  auto sk{sample()};
  sk["nodes"]["sink"][0]["needs"]["tags"] = json::array();
  sk["items"][3]["tags"] = json::array({"gold"});
  sk["nodes"]["sink"][0]["needs"]["tags"] = json::array({"gold"});
  // Nothing upstream is useful any more; the first belt reports it.
  expectCompileIssue(sk, IssueCode::UnroutableState, "/nodes/belt/0");
}

TEST(compile, ReportsWarmupTooLong) {
  auto d{sample()};
  d["run"]["horizon"] = 1000;
  d["run"]["warmup"] = 501;
  expectCompileIssue(d, IssueCode::WarmupTooLong, "/run/warmup");
  d["run"]["warmup"] = 500;
  EXPECT_TRUE(LS::compile(toModel(d)).has_value());
}

TEST(compile, EmitsWarnings) {
  auto d{sample()};
  d["nodes"]["station"][0]["ops"][0]["mean"] = 100;
  d["nodes"]["station"][0]["ops"][0]["sd"] = 100;
  const auto r{LS::compile(toModel(d))};
  ASSERT_TRUE(r);
  ASSERT_EQ(r->warnings.size(), 2u);
  EXPECT_EQ(r->warnings[0].code, LS::WarningCode::MeanShift);
  EXPECT_EQ(r->warnings[0].path, "/nodes/station/0/ops/0");
  EXPECT_EQ(r->warnings[1].code, LS::WarningCode::HighCvNormal);
}
